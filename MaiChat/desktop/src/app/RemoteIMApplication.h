// 文件作用：桌面端应用启动和窗口装配；RemoteIMApplication 负责应用生命周期和全局服务装配，本文件给出其声明。
// 类型关系：RemoteIMApplication final : public QObject；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 RemoteIMApplication 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：im/RemoteIMClient.h、model/ChatState.h、storage/LocalMessageDatabase.h；实现与这些接口协作。
#pragma once

#include <QHash>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QSet>
#include <memory>
#include <atomic>
#include <vector>

#include "im/RemoteIMClient.h"
#include "im/DesktopIMBindings.h"
#include "model/ChatState.h"
#include "storage/LocalMessageDatabase.h"

class MaiRemoteToolEvents;
class RemoteIMToolPersistenceState;
struct RemoteIMToolWorkResult;
class QTimer;
class QThreadPool;

class RemoteIMApplication final : public QObject {
    Q_OBJECT

public:
    // 公开资料快照不携带鉴权响应；访问凭据由独立的上传 provider 提供。
    struct AccountProfile {
        bool loggedIn = false;
        QString accountId;
        QString imUserId;
        QString nickname;
        QString phoneMasked;
        QString avatarUrl;
    };
    struct AvatarAccess {
        QString accountId;
        QString imUserId;
        QString sessionIdentity;
        QString mediaBaseUrl;
        QString accountToken;
    };
    struct AvatarUpdateResult {
        bool updated = false;
        QString avatarUrl;
        // 固定错误码，不返回供应商响应、签名地址或凭据。
        QString errorCode;
    };
    using AvatarCompletion = std::function<void(const AvatarUpdateResult &)>;
    struct AccountFriend {
        QString accountId;
        QString nickname;
        QString imUserId;
    };
    struct AccountFriendRequest {
        QString id;
        QString accountId;
        QString nickname;
        QString imUserId;
    };
    struct AccountFriendOperations {
        std::function<void(std::function<void(const QList<AccountFriend>&, const QString&)>)> list;
        std::function<void(std::function<void(const QList<AccountFriendRequest>&, const QString&)>)>
            requests;
        std::function<void(const QString&, RemoteIMCompletion)> send;
        std::function<void(const QString&, bool, RemoteIMCompletion)> decide;
        std::function<void(const QString&, RemoteIMCompletion)> remove;
    };
    // database 可空：不带本地库的宿主仅保留内存中已投递的消息，不补拉 SDK 历史。
    // 普通消息查询与 Agent 查询始终要求本地库，不带库时显式返回不可用。
    // An already prepared database is handed in; startup previews load on the
    // existing I/O pool. Incoming publication follows durable write receipts.
    RemoteIMApplication(QString ownerUserId,
                        std::unique_ptr<RemoteIMClient> client,
                        std::unique_ptr<LocalMessageDatabase> database = nullptr,
                        QObject* parent = nullptr, DesktopIMBindings bindings = {});
    ~RemoteIMApplication() override;

    const ChatState& chatState() const;
    ChatState& chatState();
    // Empty caches are provisional until the first independent-reader snapshot
    // succeeds. Storage failures use the existing errorMessage channel.
    bool localMetadataReady() const { return !database_ || localMetadataReady_; }
    RemoteIMClient& client();
    IM::IIMClient& imClient() { return *im_; }
    // Only the foreground conversation may advance its account read cursor.
    void markVisibleConversationRead(const QString& peer, const QString& group);
    // Receivers validate the share, claim it durably and only then return true.
    // With no registered receiver, a custom packet cannot trigger execution.
    using CustomReceiver = std::function<void(const QString&, const QByteArray&, std::function<void(bool)>)>;
    void setCustomReceiver(CustomReceiver receiver) { customReceiver_ = std::move(receiver); }
    // Optional owner-approved text relay. The host supplies only account POST;
    // both legs use the existing ordinary message manager for C2C delivery.
    using RelayReply = std::function<void(int,QJsonObject)>;
    using RelayService = std::function<void(QString,QJsonObject,RelayReply)>;
    void installSessionRelay(RelayService service);
    bool hasSessionRelay() const { return bool(relay_); }
    void sessionGrants(const QString& peer, RelayReply done);
    void shareSession(const QString& peer, const QJsonObject& room, const QString& label, RelayReply done);
    void revokeSession(const QString& peer, const QString& share, RelayReply done);
    void sendSessionInput(const QString& peer, const QString& share, const QString& text,
                          const QString& sourceSession, RemoteIMCompletion done);
    void sendCustomMessage(const QString& peer, const QString& operation, const QByteArray& bytes,
                           RemoteIMSendCompletion done);
    bool isConnected() const;
    // Automatic input/delivery must stop when logout begins, before the SDK's
    // asynchronous disconnected signal. A generation never grants authority.
    void sendGroupAttachment(const QString& group,const QString& path);
    bool usesMaiIM() const { return nativeChat_; }
    bool pinned(const QString& room) const { return pinnedRooms_.contains(room); }
    bool muted(const QString& room) const { return mutedRooms_.contains(room); }
    void changePreference(const QString& id, bool group, bool pin);
    bool canRecall(const RemoteIMMessage& row) const;
    bool canRecall(const RemoteIMGroupMessage& row) const;
    void recallMessage(const QString& id, const QString& peer, const QString& group);
    void recallNative(const QString& id, const QString& group = {});
    bool connectionReady() const { return connected_ && !disconnecting_; }
    quint64 connectionGeneration() const { return connectionGeneration_; }
    struct IMHistorySource {
        QString databasePath;
        RemoteDiagnostics::AccountTag account;
        quint64 connectionGeneration = 0;
        quint64 rawGeneration = 0;
        // Captured account/profile authority, independent of the SDK account.
        // Zero is uninitialized and is rejected like every other stale epoch.
        quint64 queryGeneration = 0;
    };
    using IMHistoryFenceCompletion = std::function<void(bool, const QString&)>;
    // Call on the application thread. This only captures attached writer/owner
    // identity; all history SELECT/open/close work belongs to preparation I/O.
    std::optional<IMHistorySource> imHistorySource(const QString& peerId, QString* error = nullptr) const;
    void awaitIMHistoryMetadataFence(const IMHistorySource& source,
        std::shared_ptr<std::atomic_bool> canceled, IMHistoryFenceCompletion completion);
    RemoteIMContact selfProfile() const;
    void setAccountProfileProvider(std::function<AccountProfile()> provider);
    AccountProfile currentAccountProfile() const;
    void setAvatarAccessProvider(std::function<AvatarAccess()> provider);
    // 普通页面和 Agent 共用：方向修正、中心裁切 512 JPEG，再上传并等待 IM 回执。
    // 账号切换、取消或超时不发送迟到的 SDK 修改，也不发布旧账号资料。
    void updateAvatar(const QString &path, std::shared_ptr<std::atomic_bool> canceled,
                      AvatarCompletion completion);
    // 普通头像预览可复用上传采用的同一裁切和编码；空字节表示不可安全解码。
    static QByteArray prepareAvatarJpeg(const QString &path);
    RemoteIMActivitySignal activityForPeer(const QString& peerId) const;

    // 会话是否还有未加载进内存的更早消息（分页启动只载每会话最近一页）。
    bool hasEarlierMessages(const QString& peerId) const;
    // Connection opening, indexed reads and DTO decoding run on preparation I/O;
    // the owning thread only merges a bounded page. Completion runs on this
    // object's thread (immediate for rejected requests), reporting cursor rows,
    // not unique insertions. Destruction suppresses completion; cancellation,
    // clear/account changes and deadlines never revive the old page.
    using HistoryPageCompletion = std::function<void(int, const QString&)>;
    void loadEarlierMessages(const QString& peerId, HistoryPageCompletion completion,
                             std::shared_ptr<std::atomic_bool> canceled = {});
    // Ordinary asynchronous database query used by both Agent message tools and
    // other clients. Call on this object's thread; the database scan runs on a
    // worker without reading/hydrating ChatState history. No database is an error.
    // Callers that queue a handoff supply the original absolute deadline; it is
    // never restarted when the UI receives the request or the SQL worker starts.
    // Completion runs on this object's thread, unless it is destroyed.
    using MessageSearchCompletion = std::function<void(const LocalMessageSearchResult&)>;
    void queryLocalMessages(const LocalMessageSearchRequest& request,
                             std::shared_ptr<std::atomic_bool> canceled,
                             MessageSearchCompletion completion,
                             QDeadlineTimer deadline = QDeadlineTimer(5000));
    // Copy on the application thread. Tool workers may then read this owned
    // generation lease without touching QObject/account state before dispatch.
    std::shared_ptr<const std::atomic<quint64>> messageQueryGeneration() const {
        return messageQueryGeneration_;
    }

    QList<RemoteIMGroup> groups() const;
    QList<RemoteIMGroupMessage> groupMessages(const QString& groupId) const;
    int groupUnreadCount(const QString& groupId) const;
    bool hasEarlierGroupMessages(const QString& groupId) const;
    bool hasLoadedGroupHistory(const QString& groupId) const;
    void ensureGroupHistory(const QString& groupId);
    void selectGroup(const QString& groupId);
    void clearSelectedGroup();
    QString selectedGroupId() const { return selectedGroupId_; }
    void refreshGroups();
    void createGroup(const QString& name, const QStringList& memberIds,
                     RemoteIMGroupCompletion completion);
    bool sendGroupText(const QString& groupId, const QString& text);
    void loadEarlierGroupMessages(const QString& groupId, HistoryPageCompletion completion = {},
                                  std::shared_ptr<std::atomic_bool> canceled = {});
    bool isGroupHistoryLoading(const QString& groupId) const {
        return pendingGroupHistory_.contains(groupId.trimmed());
    }

    void connectToService(int sdkAppId, const QString& userSig);
    void disconnectFromService(RemoteIMCompletion completion = {});
    void addContact(const QString& userId, const QString& displayName);
    void requestFriend(const QString& userId, const QString& displayName);
    using FriendAccountResolution = std::function<void(const QString&, const QString&)>;
    using FriendAccountResolver =
        std::function<void(const QString&, FriendAccountResolution)>;
    void setFriendAccountResolver(FriendAccountResolver resolver);
    void setAccountFriendOperations(AccountFriendOperations operations);
    void setNicknameUpdater(
        std::function<void(const QString&, RemoteIMCompletion)> updater);
    bool updateNickname(const QString& nickname, RemoteIMCompletion completion);
    // 只传 open/status 和请求 ID；安全表单普通入口不接收任何密码参数。
    void setPasswordChangeHandler(std::function<QJsonObject(const QJsonObject&)> handler);
    QJsonObject requestPasswordChange(const QJsonObject& arguments);
    const QSet<QString>& acceptedFriendIds() const { return acceptedFriendIds_; }
    bool isAcceptedFriend(const QString& imUserId) const {
        return !accountFriendOperations_.list || acceptedFriendIds_.contains(imUserId);
    }
    bool acceptedFriendsReady() const { return !accountFriendOperations_.list || acceptedFriendsLoaded_; }
    QString maiChatAccountForImId(const QString& imUserId) const {
        return friendAccountByImId_.value(imUserId);
    }
    void refreshFriendList(bool changesOnly = false);
    void friendRequests(RemoteIMFriendRequestsCompletion completion);
    void decideFriendRequest(const QString& userId, bool accept, RemoteIMCompletion completion);
    void deleteContact(const QString& userId);

    // ---- 联系人分组 ----
    // 库与内存一起改，成功后发 stateChanged()。名字不合法或重名返回 false。
    bool createContactGroup(const QString& name);
    bool renameContactGroup(const QString& from, const QString& to);
    // 成员回到未分组，联系人本身保留。
    void deleteContactGroup(const QString& name);
    void setContactGroup(const QString& userId, const QString& groupName);
    // 清空与该 peer 的聊天记录（内存 + 本地库），好友保留。纯本地操作，不走远端。
    void clearMessagesWith(const QString& userId);
    void selectPeer(const QString& userId);
    // quote 为可选引用：hasQuote 为假时与原来完全一致。
    void sendText(const QString& text,
                  const RemoteIMQuote& quote = RemoteIMQuote(),
                  bool hasQuote = false);
    // 向指定联系人发送而不切换当前会话。目标或文本无效时返回 false；
    // 返回成功只表示消息已排队，尚不代表送达。
    bool sendTextTo(const QString& peerId, const QString& text, const RemoteIMQuote& quote = RemoteIMQuote(),
                    bool hasQuote = false);
    // Automatic Session replies reuse the MultiAiCode machine-origin envelope.
    // Queue into the named conversation, then report the SDK receipt; a stale
    // account/connection callback cannot mutate the current account's history.
    bool sendMachineTextTo(const QString& peerId, const QString& text, RemoteIMSendCompletion completion = {},
                           std::function<bool()> canSend = {}, const RemoteIMQuote& quote = RemoteIMQuote(),
                           bool hasQuote = false);
    // Existing v2 interactions follow the same named-peer persistence and final
    // account/route guard as ordinary machine replies; they never add a quote.
    bool sendMachineApprovalRequestTo(const QString& peerId, const QString& text,
                                      const RemoteIMApprovalRequest& request, RemoteIMSendCompletion completion = {},
                                      std::function<bool()> canSend = {});
    bool sendMachineApprovalResolvedTo(const QString& peerId, const QString& text,
                                       const RemoteIMApprovalDecision& resolution,
                                       RemoteIMSendCompletion completion = {}, std::function<bool()> canSend = {});
    // Reuses ordinary cached-file/video-cover preparation and existing Tencent
    // image/file/video elements. Audio is sent as a file, never a fake voice.
    // Video returns preparation admission; onDispatched reports the guarded SDK
    // handoff separately from the eventual delivery receipt in completion.
    bool sendMachineMediaTo(const QString& peerId, const QString& path, const QString& type,
                            const QString& caption = {}, RemoteIMSendCompletion completion = {},
                            std::function<bool()> canSend = {}, const RemoteIMQuote& quote = RemoteIMQuote(),
                            bool hasQuote = false, std::function<void(bool)> onDispatched = {});
    void setHumanTypingActive(bool active);
    // 用户确认的远程诊断流程使用明确且持久化的目标地址。
    // 发送后台报告时绝不能修改 selectedPeerId。
    void sendDiagnosticTextTo(const QString& peerId, const QString& text, std::function<void(bool)> completion);
    void sendDiagnosticReportTo(const QString& peerId, const QString& path, std::function<void(bool)> completion);
    // 群发：给每个收件人各发一条独立消息，进各自的会话——不是一条"群消息"。
    // 这样每个人的聊天记录都是完整的，收件人那边看到的也和平时的私聊消息毫无区别。
    // 返回实际发出的人数（去重、去空之后）。
    int broadcastText(const QStringList& peerIds, const QString& text);
    // 把一条既有消息作为全新的普通消息转发给指定联系人。不继承引用、审批和
    // 原消息 id；附件必须仍有可读的本地缓存。成功入队返回 true。
    bool forwardMessage(const RemoteIMMessage& source, const QString& peerId);
    void sendApprovalDecision(const QString& token,
                              RemoteIMApprovalAction action,
                              std::function<void(bool)> completion = {});
    // text 非空时，图片/文件与配文合并成「一条」消息发送（气泡内图上文下）。
    // captionAbove：配文在附件上方（用户在输入框里就是这么排的）还是下方。
    void sendImage(const QString& localPath, const QString& text = QString(), bool captionAbove = false);
    void sendFile(const QString& localPath, const QString& text = QString(), bool captionAbove = false);
    bool sendImageTo(const QString& peerId, const QString& localPath,
                     const QString& text = QString(), bool captionAbove = false);
    bool sendFileTo(const QString& peerId, const QString& localPath,
                    const QString& text = QString(), bool captionAbove = false);
    // 发送视频（mp4/mov）。时长/尺寸从容器里解，封面在这里生成——IM SDK 两样都要，
    // 且都不会自己算。
    void sendVideo(const QString& localPath, const QString& text = QString(), bool captionAbove = false);
    bool sendVideoTo(const QString& peerId, const QString& localPath,
                     const QString& text = QString(), bool captionAbove = false);
    bool sendVoiceTo(const QString& peerId, const QString& path, int seconds);

signals:
    void selfProfileChanged();
    void stateChanged();
    // 群发全部回执到齐后发出一次。failedPeerIds 为发送失败的人，
    // 部分失败必须让用户看见是"谁"没收到——只报一句"部分失败"没法补救。
    void broadcastFinished(int total, const QStringList& failedPeerIds);
    // 实时收到的、之前没入过库的入站消息。UI 据此弹系统通知。
    //
    // 应用层只判断「这是不是一条值得通知的新消息」，不判断「现在该不该打扰用户」——
    // 后者取决于窗口是否激活、当前开着谁的会话，那是 UI 才知道的事。
    void incomingMessageArrived(const QString& peerId, const RemoteIMMessage& message);
    void sessionImMessageAnnounced(quint64 ingressId, const RemoteIMMessage& message,
                                   quint64 rawSequence = 0, quint64 rawGeneration = 0);
    void sessionImMessageReady(quint64 ingressId, const RemoteIMMessage& message);
    void sessionImMessageFailed(quint64 ingressId, const QString& error);
    void sessionImMessagePersisted(quint64 ingressId, bool ok, bool inserted,
                                   const QString& rowId, const QString& error);
    void acceptedFriendsChanged();
    // 纯会话切换只更新当前会话区域，避免重建通讯录、设置页和整个会话列表。
    void selectionChanged(const QString& peerId);
    void connectionChanged(bool connected);
    void errorMessage(const QString& message);
    void friendRequestSent();
    void groupsChanged();
    void groupHistoryFinished(const QString& groupId, bool ok);
    // Initial local readiness serves ordinary group tools; every local page
    // completion also releases a busy upward UI intent, including cancellation.
    void groupLocalHistoryFinished(const QString& groupId, bool ok);
    // 远程桌面信令：借道 IM 文本通道，但不入库、不进消息列表、不计未读。
    // 由 UI 层转交给 RemoteDesktopController 处理。
    void remoteDesktopSignalReceived(const QString& fromUserId, const QString& text);
    void activityChanged(const QString& peerId);

private:
    struct MetadataReceipt;
    struct IMHistoryFence;
    QHash<quint64, std::shared_ptr<MetadataReceipt>> metadataReceipts_;
    QList<std::shared_ptr<IMHistoryFence>> historyFences_;
    quint64 metadataCompletedSequence_ = 0;
    QSet<quint64> completedMetadataBatches_;
    QString metadataPersistenceError_;
    QHash<quint64, int> pendingMetadataBatches_;
    QHash<QString, std::shared_ptr<std::atomic_bool>> metadataInsertionClaims_;
    // A later ready/visible callback retains the peer epoch of its original raw
    // announcement, even after that ingress receipt has been retired.
    QHash<QString, QPair<QString, quint64>> announcedMessageEpochs_;
    QHash<QString, int> pendingPrivateDeliveries_;
    void announceIMMetadata(quint64 ingressId, const RemoteIMMessage& message,
                             quint64 rawSequence = 0, quint64 rawGeneration = 0);
    void readyIMMetadata(quint64 ingressId, const RemoteIMMessage& message);
    void failIMMetadata(quint64 ingressId, const QString& error);
    void drainIMHistoryFences();
    void completeReadyIMMetadata(quint64 ingressId, const std::shared_ptr<MetadataReceipt>& receipt);
    void finishIMMetadataBatch(quint64 sequence, bool parsed, quint64 generation);
    std::function<AccountProfile()> accountProfileProvider_;
    std::function<AvatarAccess()> avatarAccessProvider_;
    bool recallEligible(const QString& id, const QString& text, qint64 created) const;
    void applyRecall(const QString& id, const QString& group, std::function<void(bool)> saved,
                     const QString& peer = {});
    void refreshNativePreferences();
    void refreshNativeUnread(quint64 generation, std::string cursor = {});
    QElapsedTimer unreadRefresh_;
    QSet<QString> unreadCursors_;
    QSet<QString> pinnedRooms_, mutedRooms_;
    quint64 preferenceGeneration_ = 0;
    QSet<QString> onlinePeers_;
    void syncNativeGroup(const QString& group, bool earlier, HistoryPageCompletion done = {},
                         std::shared_ptr<std::atomic_bool> canceled = {});
    QHash<QString,QString> nativeBefore_;
    QSet<QString> nativeLoading_;
    DesktopChatPost nativePost_;
    bool nativeChat_ = false;
    int nativeRetry_ = 0;
    void watchNativeProfiles(quint64 generation, std::string cursor = {});
    quint64 connectionGeneration_ = 0;
    quint64 immediateLiveIngressId_ = 0;
    quint64 avatarUpdateGeneration_ = 0;
    bool avatarUpdateInFlight_ = false;
    void requestFriendById(const QString& userId, const QString& displayName);
    FriendAccountResolver friendAccountResolver_;
    AccountFriendOperations accountFriendOperations_;
    std::function<void(const QString&, RemoteIMCompletion)> nicknameUpdater_;
    std::function<QJsonObject(const QJsonObject&)> passwordChangeHandler_;
    QSet<QString> acceptedFriendIds_;
    bool acceptedFriendsLoaded_ = false;
    quint64 friendListRevision_ = 0;
    QHash<QString, QString> friendAccountByImId_;
    QHash<QString, QString> friendDisplayByImId_;
    QHash<QString, QString> requestIdByImId_;
    void sendDiagnosticTo(const QString& peerId, const QString& text, const QString& path,
                          std::function<void(bool)> completion);
    bool sendMachineMessageTo(const QString& peerId, RemoteIMMessage message,
                              std::function<void(RemoteIMSendCompletion)> dispatch,
                              RemoteIMSendCompletion completion, std::function<bool()> canSend);
    bool prepareMachineVideoTo(const QString& peerId, const QString& path, const QString& caption,
                               RemoteIMSendCompletion completion, std::function<bool()> canSend,
                               const RemoteIMQuote& quote, bool hasQuote, std::function<void(bool)> onDispatched);
    void markMessage(const QString& messageId, RemoteIMMessageStatus status);
    void updateMessageTime(const QString& messageId, qint64 createdAtMillis);
    struct PrivateMessageOwner {
        quint64 connection = 0;
        quint64 query = 0;
        quint64 peerEpoch = 0;
        QString peer;
        AccountProfile profile;
        std::shared_ptr<std::atomic_bool> storageFailed;
    };
    QHash<QString, PrivateMessageOwner> privateMessageOwners_;
    bool isPrivateMessageCurrent(const QString& messageId) const;
    void persistContact(const RemoteIMContact& contact);
    void requestLocalMetadata();
    void bindClientSignals();
    // 不计红点的投递（live=false）与实时推送（live=true，新入站消息计红点）
    // 的统一入库入口：upsert 联系人、按 id 去重落库、并入内存。
    CustomReceiver customReceiver_;
    RelayService relay_;
    void flushSessionReplies();
    void relayCall(const QString& action, QJsonObject body, RelayReply done);
    void receiveSessionPacket(const QString& peer, const QByteArray& data, DesktopIMSink::Commit done);
    QSet<QString> pendingRelaySends_;
    bool relayRefreshing_ = false;
    QHash<QString, QString> visibleReadThrough_;
    void ingestMessages(const QList<RemoteIMMessage>& messages, bool live,
                        std::shared_ptr<const QHash<QString, quint64>> peerEpochs = {},
                        std::function<void(bool)> committed = {});
    QString currentToolScope() const;
    bool isToolContextCurrent(quint64 generation, const QString& scope) const;
    // Completion is false for failed restore or stale connection authority;
    // local tool-storage failure never becomes an SDK login failure.
    void restoreToolEvents(const QString& scope, std::function<void(bool)> completion = {});
    void resetToolState();
    void queueToolWork(std::function<LocalMessagePersistenceResult(LocalMessageDatabase*)> work,
                       std::function<void(const LocalMessagePersistenceResult&)> completion);
    bool publishToolResult(const RemoteIMToolWorkResult& result, const LocalMessagePersistenceResult& receipt,
                           quint64 generation, quint64 query, const AccountProfile& profile, const QString& scope,
                           const QHash<QString, quint64>& peerEpochs);
    void ingestToolFrame(const RemoteIMMessage& message, bool live, std::function<void()> completion = {});
    void mergeGroup(const RemoteIMGroup& group);
    void ingestGroupMessages(const QList<RemoteIMGroupMessage>& messages, bool live,
                             std::function<void(bool)> completion = {},
                             std::shared_ptr<std::atomic_bool> canceled = {});
    // Accepted writes retain the original database and execute in arrival order.
    // GUI publication still belongs to the captured account/group generation.
    void queueGroupPersistence(std::function<LocalMessagePersistenceResult(LocalMessageDatabase&)> write,
                               std::function<void(const LocalMessagePersistenceResult&)> completion = {});
    // Both ordinary private and group jobs use this one ordered persistence
    // executor. Each job opens its own existing-file session on I/O.
    void queuePersistence(std::function<LocalMessagePersistenceResult(LocalMessageDatabase&)> write,
                          std::function<void(const LocalMessagePersistenceResult&)> completion,
                          const QString& failureMessage,
                          std::shared_ptr<std::atomic_bool> failureState = {});
    void queuePrivateMutation(std::function<bool(LocalMessageDatabase&)> write,
                              std::function<void(const LocalMessagePersistenceResult&)> completion = {},
                              std::shared_ptr<std::atomic_bool> failureState = {});
    void persistMessage(const RemoteIMMessage& message);
    // 发送成功后用 SDK 稳定 id 替换本地临时 UUID（内存+库），返回生效的 id。
    QString adoptRemoteMessageId(const QString& localId, const QString& remoteMessageId);
    void applyActivity(const QString& peerId, const RemoteIMActivitySignal& signal);
    void clearActivity(const QString& peerId);

    ChatState state_;
    RemoteIMContact selfProfile_;
    QHash<QString, bool> hasEarlierMessages_;
    // Preview-only conversations are hydrated once when opened; switching reuses the page.
    QSet<QString> recentHistoryLoadedPeers_;
    // Only contiguous database pages advance this cursor. Roaming can add older
    // isolated records without making the intervening local history unreachable.
    QHash<QString, QPair<qint64, QString>> historyPageCursors_;
    // A non-null token identifies a speculative request. Only these can be
    // superseded on selection. Foreground requests retain their own callbacks.
    using PendingHistory = QHash<QString, std::shared_ptr<std::atomic_bool>>;
    PendingHistory pendingHistoryPeers_;
    bool supersedePreparation(PendingHistory& pending, const QString& id);
    int pendingHistoryCount() const;
    int supersededHistoryReads_ = 0;
    QHash<QString, quint64> historyPeerEpochs_;
    QSet<QString> contactGroupEdits_;
    QSet<QString> contactGroupPeerEdits_;
    QSet<QString> deletedContactIds_;
    bool localMetadataInFlight_ = false;
    bool localMetadataRefreshPending_ = false;
    quint64 localMetadataRefreshQuery_ = 0;
    quint64 localMetadataRefreshConnection_ = 0;
    bool localMetadataReady_ = false;
    bool loadRecentPeerHistory(const QString& peerId);
    void scheduleRecentPeerPreparation();
    void prepareNextHistory();
    void scheduleGroupPreparation(const QString& group);
    void readGroupHistory(const QString& group, HistoryPageCompletion completion,
                          std::shared_ptr<std::atomic_bool> canceled, bool prepare);
    struct PreparedGroup;
    void discardGroupPreparation(const QString& group);
    void resetHistoryPreparation();
    QStringList historyPreparationGroups_;
    QHash<QString, std::shared_ptr<PreparedGroup>> preparedGroups_;
    void readPeerHistory(const QString& peerId, HistoryPageCompletion completion,
                         std::shared_ptr<std::atomic_bool> canceled, int pageSize);
    QStringList historyPreparationPeers_;
    int historyPreparationInFlight_ = 0;
    QList<RemoteIMGroup> groups_;
    QHash<QString, QList<RemoteIMGroupMessage>> groupMessages_;
    QHash<QString, RemoteIMGroupMessage> pendingGroupPreviews_;
    QHash<QString, int> groupUnreadCounts_;
    QSet<QString> groupUnreadFromConversation_;
    QHash<QString, bool> groupHasEarlierLocal_;
    // Database keyset progress is independent of SDK sequence/display order and
    // isolated roaming arrivals, exactly like private historyPageCursors_.
    QHash<QString, QPair<qint64, QString>> groupHistoryCursors_;
    PendingHistory pendingGroupHistory_;
    QSet<QString> recentGroupHistoryLoaded_;
    QHash<QString, quint64> groupHistoryEpochs_;
    void loadRecentGroupHistory(const QString& groupId);
    bool groupRefreshInFlight_ = false;
    bool joinedGroupIdsReady_ = false;
    QSet<QString> joinedGroupIds_;
    QString selectedGroupId_;
    std::unique_ptr<RemoteIMClient> client_;
    IM::MessageEvents events_;
    std::unique_ptr<IM::IIMClient> im_;
    // Workers retain the original FULLMUTEX connection only to open an independent
    // reader. Destruction cannot turn a queued request into a reopen of a new path.
    std::shared_ptr<LocalMessageDatabase> database_;
    // Keep the shared reducer private; UI consumers need only the Qt message DTO.
    std::shared_ptr<RemoteIMToolPersistenceState> toolPersistence_;
    QString displayedToolScope_;
    // Dedicated bounded pool: unrelated avatar/media jobs cannot starve queries.
    QThreadPool* messageQueryPool_ = nullptr;
    QThreadPool* messagePersistencePool_ = nullptr;
    int pendingMessageQueries_ = 0;
    bool connected_ = false;
    bool disconnecting_ = false;
    std::vector<RemoteIMCompletion> disconnectCallbacks_;
    QHash<QString, RemoteIMActivitySignal> activityByPeer_;
    QHash<QString, QTimer*> activityExpiryTimers_;
    QTimer* typingHeartbeat_ = nullptr;
    QTimer* typingIdle_ = nullptr;
    qint64 typingSequence_ = 0;
    QStringList closedActivities_;
    QHash<QString, qint64> activitySequences_;
    void rememberClosedActivity(const QString& identity);
    QString typingPeerId_;
    QString typingActivityId_;
    std::shared_ptr<std::atomic<quint64>> messageQueryGeneration_ =
        std::make_shared<std::atomic<quint64>>(1);
};
