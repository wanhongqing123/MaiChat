// 文件作用：桌面端IM 会话、消息与登录；TimSdkRemoteIMClient 负责外部接口请求与结果转换，本文件给出其声明。
// 类型关系：TimSdkRemoteIMClient : public RemoteIMClient；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 TimSdkRemoteIMClient 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 公开入口：complete、compactJson。
// 直接依赖：im/RemoteIMClient.h、im/TimSdkApi.h；实现与这些接口协作。
#pragma once

#include <QCache>
#include <QHash>
#include <QJsonObject>
#include <functional>
#include <memory>

#include "im/DesktopCurlAttachmentDownload.h"
#include "im/RemoteIMClient.h"
#include "im/TimSdkApi.h"

class TimSdkRemoteIMClient : public RemoteIMClient {
    Q_OBJECT

public:
    explicit TimSdkRemoteIMClient(QObject* parent = nullptr);
    explicit TimSdkRemoteIMClient(std::unique_ptr<TimSdkApi> api, QObject* parent = nullptr,
                                  QByteArray attachmentCaPem = {});
    ~TimSdkRemoteIMClient() override;

    void connectToService(int sdkAppId, const QString& userId, const QString& userSig,
                          RemoteIMCompletion completion) override;
    void disconnectFromService(RemoteIMCompletion completion) override;
    void deleteContact(const QString& userId, RemoteIMCompletion completion) override;
    void requestFriend(const QString& userId, RemoteIMCompletion completion) override;
    void refreshFriendList() override;
    void refreshUserProfiles(const QStringList& userIds) override;
    void setSelfAvatar(const QString &avatarUrl, RemoteIMCompletion completion,
                       std::function<bool()> canCommit = {}) override;
    void joinedGroups(RemoteIMGroupsCompletion completion) override;
    void createGroup(const QString& name, const QStringList& memberIds,
                     RemoteIMGroupCompletion completion) override;
    void queryHistory(const IM::HistoryOption&, IM::ValueCallback<IM::Page<IM::ReceivedMessage>>) override;
    bool supportsRecall() const override;
    void recallMessage(const QString& peer, const QString& group, const QString& id,
                       RemoteIMCompletion done) override;
    bool supportsReadReceipt(const std::string&) const override;
    void sendReadReceipts(const std::string&, const std::string&, const std::string&, IM::ValueCallback<bool>) override;
    void queryReadReceipts(const std::vector<std::string>&,
                           IM::ValueCallback<std::vector<IM::MessageReadReceipt>>) override;
    void queryConversations(const std::string&, std::uint32_t, IM::ValueCallback<IM::Page<IM::Conversation>>) override;
    void queryTotalUnread(IM::ValueCallback<std::uint64_t>) override;
    void sendGroupText(const QString& groupId, const QString& text,
                       RemoteIMSendCompletion completion) override;
    void markGroupRead(const QString& groupId, RemoteIMCompletion completion) override;
    void friendRequests(RemoteIMFriendRequestsCompletion completion) override;
    void decideFriendRequest(const QString& userId, bool accept,
                             RemoteIMCompletion completion) override;
    void sendText(const QString& peerId, const QString& text, RemoteIMSendCompletion completion) override;
    void sendActivity(const QString& peerId, const RemoteIMActivitySignal& signal,
                      RemoteIMCompletion completion) override;
    void sendTextWithQuote(const QString& peerId, const QString& text,
                           const RemoteIMQuote& quote, bool hasQuote,
                           RemoteIMSendCompletion completion) override;
    void sendApprovalDecision(const QString& peerId,
                              const QString& token,
                              RemoteIMApprovalAction action,
                              RemoteIMSendCompletion completion) override;
    void sendMachineApprovalRequest(const QString& peerId, const QString& text, const RemoteIMApprovalRequest& request,
                                    RemoteIMSendCompletion completion) override;
    void sendMachineApprovalResolved(const QString& peerId, const QString& text,
                                     const RemoteIMApprovalDecision& resolution,
                                     RemoteIMSendCompletion completion) override;
    void sendMachineText(const QString& peerId, const QString& text, RemoteIMSendCompletion completion) override;
    void sendMachineTextWithQuote(const QString& peerId, const QString& text,
                                  const RemoteIMQuote& quote, bool hasQuote,
                                  RemoteIMSendCompletion completion) override;
    void sendMachineImageWithText(const QString& peerId, const QString& path, const QString& text,
                                  bool captionAbove, const RemoteIMQuote& quote, bool hasQuote,
                                  RemoteIMSendCompletion completion) override;
    void sendMachineFileWithText(const QString& peerId, const QString& path, const QString& fileName,
                                 const QString& text, bool captionAbove, const RemoteIMQuote& quote,
                                 bool hasQuote, RemoteIMSendCompletion completion) override;
    void sendMachineVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video,
                                  const QString& text, bool captionAbove, const RemoteIMQuote& quote,
                                  bool hasQuote, RemoteIMSendCompletion completion) override;
    void sendImage(const QString& peerId, const QString& localPath, RemoteIMSendCompletion completion) override;
    void sendVoice(const QString& peerId, const QString& localPath, int durationSeconds,
                   RemoteIMSendCompletion completion) override;
    void sendCustomMessage(const QString&, const QByteArray&, RemoteIMSendCompletion) override;
    void sendStudio(const QString&, const QByteArray&, const QString&, const QString&, RemoteIMCompletion) override;
    void downloadStudio(const QString&, const QString&, qint64, RemoteIMCompletion) override;
    void sendFile(const QString& peerId, const QString& localPath, const QString& fileName,
                  RemoteIMSendCompletion completion) override;
    void sendImageWithText(const QString& peerId, const QString& imagePath, const QString& text, bool captionAbove,
                           RemoteIMSendCompletion completion) override;
    void sendFileWithText(const QString& peerId, const QString& localPath, const QString& fileName, const QString& text,
                          bool captionAbove, RemoteIMSendCompletion completion) override;
    void sendVideo(const QString& peerId, const RemoteIMVideoPayload& video,
                   RemoteIMSendCompletion completion) override;
    void sendVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video, const QString& text,
                           bool captionAbove, RemoteIMSendCompletion completion) override;

private:
    void sendTextWithOrigin(const QString& peerId,
                            const QString& text,
                            RemoteIMMessageOrigin origin,
                            RemoteIMSendCompletion completion,
                            const QJsonObject& interaction = QJsonObject(),
                            const RemoteIMQuote& quote = RemoteIMQuote(),
                            bool hasQuote = false);
    void sendImageWithOrigin(const QString& peerId, const QString& path, const QString& text, bool captionAbove,
                              RemoteIMMessageOrigin origin, const RemoteIMQuote& quote, bool hasQuote,
                              RemoteIMSendCompletion completion);
    void sendFileWithOrigin(const QString& peerId, const QString& path, const QString& fileName,
                             const QString& text, bool captionAbove, RemoteIMMessageOrigin origin,
                             const RemoteIMQuote& quote, bool hasQuote, RemoteIMSendCompletion completion);
    void sendVideoWithOrigin(const QString& peerId, const RemoteIMVideoPayload& video, const QString& text,
                              bool captionAbove, RemoteIMMessageOrigin origin, const RemoteIMQuote& quote,
                              bool hasQuote, RemoteIMSendCompletion completion);
    void syncInitialData();
    void handleSelfProfilePayload(const QString& payload, quint64 requestRevision);
    void fetchFriendList();
    void fetchConversationList();
    void handleFriendListPayload(const QString& jsonPayload);
    void handleConversationListPayload(const QString& jsonPayload, bool includeDirectChats = true);
    qint64 orderedMessageTime(const QString& peerId, qint64 sdkTimeMillis);
    QString sdkConfigJson() const;
    void locateRecalledMessages(const QString& payload);
    void notifyRecalled(const QJsonObject& message);
    bool handleIncomingMessages(const QString& jsonMessages);
    void handleIncomingMessage(const QJsonObject& message);
    static RemoteIMGroupMessage groupTextMessage(const QJsonObject& message, const QString& groupId,
                                                 const QString& ownerUserId);
    void handleGroupHistoryPayload(const QString& groupId, const QString& payload, bool live);
    // message 需预填 id/方向/时间等字段（附件 localPath 由下载完成后补上），
    // 下载完经 messagesReceived 通道送出，保持稳定 id 供本地库去重。
    // live=true 表示来自实时推送（RecvNewMsg），送 liveMessagesReceived（计未读红点）；
    // false 表示不计未读的投递，送 messagesReceived；下载完成必须透传原投递语义。
    void handleIncomingImageUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId = 0);
    void handleIncomingFileUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId = 0);
    // 视频要下两个文件（视频本体 + 封面）。封面失败不阻塞：气泡会退化成深色底 +
    // 播放角标，仍然能点开播放。
    // 语音：SDK 给的是 HTTPS URL，本端下载后才有本地文件可播。
    void handleIncomingVoiceUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId = 0);
    void handleIncomingVideoUrls(RemoteIMMessage message, const QString& videoUrl,
                                 const QString& coverUrl, bool live, quint64 ingressId = 0);
    bool deliverIncomingMessage(const RemoteIMMessage& message, bool live,
                                const RemoteDiagnostics::AccountTag& origin,
                                quint64 ingressId, quint64 profileSession);
    void rejectLiveIngress(quint64 ingressId, quint64 profileSession);
    void fetchAttachment(const QString& url, const QString& targetPath, qint64 maximumBytes,
                         std::function<void(DesktopCurlAttachmentResult)> completion);
    // origin 有效时表示「这批消息是某次异步请求发起时那个账号的」。
    // 与当前账号不符就整批丢弃：换账号之后晚到的下载结果不能进新账号的库。
    // 同步路径不传 origin（调用期间账号不可能变）。
    // 返回是否真的把信号发出去了。调用方据此决定记 Delivered 还是
    // DroppedForAccountSwitch——「下完了」和「进了会话」是两件事。
    bool emitReceivedMessages(const QList<RemoteIMMessage>& messages, bool live,
                              const RemoteDiagnostics::AccountTag& origin = {});
    void recordAttachmentPhase(const RemoteDiagnostics::AccountTag& account,
                               const RemoteIMMessage& message,
                               RemoteDiagnostics::AttachmentPhase phase,
                               int code = 0);
    static void complete(RemoteIMCompletion completion, int code, const QString& description);
    static QString compactJson(const QJsonObject& object);

    std::unique_ptr<TimSdkApi> api_;
    // Keep only identifiers for opted-in live messages. Resolve SDK objects
    // from this login's local store when a visible conversation is read.
    struct ReceiptTarget { QString room; int type; };
    QCache<QString, ReceiptTarget> receiptTargets_{1024};
    void rememberReceiptTarget(const QJsonObject& message);
    void resolveReceiptMessages(const std::vector<std::string>& ids, bool outgoing,
                                IM::ValueCallback<QJsonArray> cb);
    struct HistoryAnchor { QString conversation; QJsonObject raw; };
    // TIM requires the raw last SDK message for C2C pagination. Only a
    // bounded opaque cursor escapes the adapter, scoped to this login.
    QHash<QString,HistoryAnchor> historyAnchors_;
    void queryDirectory(IM::ValueCallback<std::vector<IM::Conversation>> callback);
    void sendOnlineElement(const QString& peer, const QString& data, RemoteIMCompletion completion);
    struct MetadataIngress;
    std::shared_ptr<MetadataIngress> metadataIngress_;
    QByteArray attachmentCaPem_;
    std::shared_ptr<MaiDownloadCancel> downloadsCanceled_;
    QString currentUserId_;
    QString selfDisplayName_;
    QString selfAvatarUrl_;
    // QObject owner-thread only. Nonempty friend profile URLs outrank cached
    // conversation avatars within this login; empty/missing URLs do not clear.
    QHash<QString, QString> friendAvatarUrls_;
    // 显式强制查询的 peer 资料高于随后到达的好友/会话快照；空值不撤销本次登录的权威值。
    QHash<QString, QString> peerProfileAvatarUrls_;
    // AccountTag 的另一半。以前没存过——只有连接日志里出现过一次。
    quint64 sdkAppId_ = 0;
    QHash<QString, qint64> orderedSecondByPeer_;
    QHash<QString, int> nextOrderInSecondByPeer_;
    bool connected_ = false;
    quint64 profileSession_ = 0;
    quint64 liveIngressId_ = 0;
    quint64 currentRawSequence_ = 0;
    quint64 currentRawGeneration_ = 0;
    quint64 selfProfileRevision_ = 0;
    // 稀疏推送只阻断对应字段的旧回执，不使尚未收到的其它资料永久缺失。
    quint64 selfNameRevision_ = 0;
    quint64 selfAvatarRevision_ = 0;
    quint64 conversationRevision_ = 0;
    quint64 conversationFetchGeneration_ = 0;
    quint64 friendFetchGeneration_ = 0;
    quint64 peerProfileFetchGeneration_ = 0;

public:
    RemoteDiagnostics::AccountTag currentAccount() const override;
    bool hasExplicitLiveReadiness() const override { return true; }
    quint64 liveMetadataSequence() const override;
    void withLiveMetadataBoundary(const std::function<void(LiveMetadataBoundary)>& publish) override;
};
