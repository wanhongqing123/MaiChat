// 文件作用：桌面端IM 会话、消息与登录；RemoteIMClient 负责外部接口请求与结果转换，本文件给出其声明。
// 类型关系：RemoteIMClient : public QObject；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 RemoteIMClient 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：model/RemoteIMContact.h、model/RemoteIMMessage.h、model/RemoteIMVideoPayload.h、
// diagnostics/RemoteDiagnosticsEvidence.h；实现与这些接口协作。
#pragma once

#include <QObject>
#include <QList>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <functional>

#include "../../../IM/Conversation.h"
#include "model/RemoteIMContact.h"
#include "model/RemoteIMGroup.h"
#include "model/RemoteIMMessage.h"
#include "model/RemoteIMVideoPayload.h"
#include "diagnostics/RemoteDiagnosticsEvidence.h"

using RemoteIMCompletion = std::function<void(bool ok, const QString& error)>;
struct RemoteIMFriendRequest {
    QString userId;
    QString displayName;
    QString avatarUrl;
    QString message;
};
using RemoteIMFriendRequestsCompletion =
    std::function<void(bool ok, const QString& error, const QList<RemoteIMFriendRequest>& requests)>;
using RemoteIMGroupsCompletion =
    std::function<void(bool ok, const QString& error, const QList<RemoteIMGroup>& groups)>;
using RemoteIMGroupCompletion =
    std::function<void(bool ok, const QString& error, const RemoteIMGroup& group)>;
using RemoteIMGroupHistoryCompletion =
    std::function<void(bool ok, const QString& error, const RemoteIMGroupHistoryPage& page)>;
struct RemoteIMSendReceipt {
    QString remoteMessageId;
    qint64 createdAtMillis = 0;
};

enum class RemoteIMActivityKind {
    HumanTyping,
    MachineWorking,
    MachineThinking,
    MachineTool,
    MachineWaiting,
};

struct RemoteIMActivitySignal {
    QString activityId;
    RemoteIMActivityKind kind = RemoteIMActivityKind::HumanTyping;
    bool active = false;
    int ttlMs = 12000;
    qint64 sequence = 0;
    qint64 startedAtMs = 0;
    qint64 taskStartedAtMs = 0;
};

// 发送类操作的回执：成功时带 SDK 确认的消息 id 和规范化时间。本地库据此
// 替换临时 UUID，并与漫游/实时消息使用同一排序键。
using RemoteIMSendCompletion =
    std::function<void(bool ok, const QString& error, const RemoteIMSendReceipt& receipt)>;

class RemoteIMClient : public QObject {
    Q_OBJECT

public:
    explicit RemoteIMClient(QObject* parent = nullptr) : QObject(parent) {}
    ~RemoteIMClient() override = default;

    // 排障现场记录。放在基类是因为它要被**下载路径**写、被排障控制器读，
    // 两边都不该去碰具体实现类。条目自带账号归属，导出时按账号+好友筛。
    const RemoteDiagnostics::EvidenceLog& diagnosticsEvidence() const { return evidence_; }

    // 当前登录身份。无效（未登录）时排障不该开始，也不该导出任何记录。
    virtual RemoteDiagnostics::AccountTag currentAccount() const { return {}; }

    // Explicit queries only. A history read must never invoke live-message
    // callbacks, update read state or execute a custom application frame.
    virtual void queryHistory(const IM::HistoryOption&, IM::ValueCallback<IM::Page<IM::ReceivedMessage>> cb) {
        IM::unsupported(cb);
    }
    // Only a transport that can resolve a confirmed SDK ID can offer ordinary recall.
    virtual bool supportsRecall() const { return false; }
    virtual void recallMessage(const QString&, const QString&, const QString&, RemoteIMCompletion done) {
        if (done) done(false, QStringLiteral("当前通道不支持撤回"));
    }
    virtual bool supportsReadReceipt(const std::string&) const { return false; }
    virtual void sendReadReceipts(const std::string&, const std::string&, const std::string&,
                                  IM::ValueCallback<bool> cb) { IM::unsupported(cb); }
    virtual void queryReadReceipts(const std::vector<std::string>&,
                                   IM::ValueCallback<std::vector<IM::MessageReadReceipt>> cb) { IM::unsupported(cb); }
    virtual void queryConversations(const std::string&, std::uint32_t, IM::ValueCallback<IM::Page<IM::Conversation>> cb) {
        IM::unsupported(cb);
    }
    virtual void queryTotalUnread(IM::ValueCallback<std::uint64_t> cb) { IM::unsupported(cb); }

    virtual void connectToService(int sdkAppId, const QString& userId, const QString& userSig,
                                  RemoteIMCompletion completion) = 0;
    virtual void disconnectFromService(RemoteIMCompletion completion) = 0;
    virtual void deleteContact(const QString& userId, RemoteIMCompletion completion) = 0;
    virtual void requestFriend(const QString& userId, RemoteIMCompletion completion) {
        Q_UNUSED(userId);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持好友申请"));
    }
    virtual void refreshFriendList() {}
    // 普通资料刷新不要求目标是 TIM 好友，不改变好友关系；失败继续使用现有元数据。
    // 调用方传入当前授权联系人，具体客户端负责去重、分批及登录/请求代际检查。
    virtual void refreshUserProfiles(const QStringList& userIds) {
        Q_UNUSED(userIds);
    }
    // 普通资料更新入口；成功必须来自 SDK 回执，不能把排队当作已修改。
    // canCommit 在 SDK 派发前及发布回执前检查原账号代际，不持有工具上下文裸指针。
    virtual void setSelfAvatar(const QString &avatarUrl, RemoteIMCompletion completion,
                               std::function<bool()> canCommit = {}) {
        Q_UNUSED(avatarUrl);
        Q_UNUSED(canCommit);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持修改头像"));
    }
    virtual void joinedGroups(RemoteIMGroupsCompletion completion) {
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持群聊"), {});
    }
    virtual void createGroup(const QString& name, const QStringList& memberIds,
                             RemoteIMGroupCompletion completion) {
        Q_UNUSED(name); Q_UNUSED(memberIds);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持群聊"), {});
    }
    virtual void sendGroupText(const QString& groupId, const QString& text,
                               RemoteIMSendCompletion completion) {
        Q_UNUSED(groupId); Q_UNUSED(text);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持群聊"), {});
    }
    virtual void markGroupRead(const QString& groupId, RemoteIMCompletion completion) {
        Q_UNUSED(groupId);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持群消息已读上报"));
    }
    virtual void friendRequests(RemoteIMFriendRequestsCompletion completion) {
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持好友申请"), {});
    }
    virtual void decideFriendRequest(const QString& userId, bool accept,
                                     RemoteIMCompletion completion) {
        Q_UNUSED(userId);
        Q_UNUSED(accept);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持好友申请"));
    }
    // Studio envelopes never share the ordinary text/file fallbacks.
    // Custom C2C bytes are never downgraded to ordinary human text.
    virtual void sendCustomMessage(const QString&, const QByteArray&, RemoteIMSendCompletion done) {
        if (done) done(false, QStringLiteral("当前线路不支持自定义消息"), {});
    }
    virtual void sendStudio(const QString&, const QByteArray&, const QString&, const QString&, RemoteIMCompletion done) {
        done(false, tr("当前 IM 不支持 MaiStudio"));
    }
    virtual void downloadStudio(const QString&, const QString&, qint64, RemoteIMCompletion done) {
        done(false, tr("当前 IM 不支持附件下载"));
    }
    virtual void sendText(const QString& peerId, const QString& text, RemoteIMSendCompletion completion) = 0;
    virtual void sendActivity(const QString& peerId, const RemoteIMActivitySignal& signal,
                              RemoteIMCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(signal);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持活动状态"));
    }

    // 引用属于原消息语义，适配器不支持时禁止丢弃引用后继续投递。
    virtual void sendTextWithQuote(const QString& peerId, const QString& text,
                                   const RemoteIMQuote& quote, bool hasQuote,
                                   RemoteIMSendCompletion completion) {
        Q_UNUSED(quote);
        if (hasQuote) {
            if (completion) completion(false, QStringLiteral("当前客户端不支持引用消息"), {});
            return;
        }
        sendText(peerId, text, std::move(completion));
    }
    virtual void sendApprovalDecision(const QString& peerId,
                                      const QString& token,
                                      RemoteIMApprovalAction action,
                                      RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(token);
        Q_UNUSED(action);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持审批按钮"), {});
    }
    // 机器审批卡复用持久文本和既有 v2 interaction；调用方先核对准确绑定/轮次授权。
    // 不支持时必须失败，不能丢掉审批元数据或回退成人类文本；不附带聊天引用。
    virtual void sendMachineApprovalRequest(const QString& peerId, const QString& text,
                                            const RemoteIMApprovalRequest& request, RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(text);
        Q_UNUSED(request);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器审批请求"), {});
    }
    // 仅接受 Resolved/AutoDeclined 结束状态；用户决定仍走 sendApprovalDecision。
    virtual void sendMachineApprovalResolved(const QString& peerId, const QString& text,
                                             const RemoteIMApprovalDecision& resolution,
                                             RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(text);
        Q_UNUSED(resolution);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器审批结束状态"), {});
    }
    // 协议与控制帧即使复用腾讯文本接口，来源仍是机器。
    // 普通聊天界面继续调用 sendText()，不能把控制帧当成人类消息。
    virtual void sendMachineText(const QString& peerId, const QString& text, RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(text);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器来源消息"), {});
    }
    virtual void sendMachineTextWithQuote(const QString& peerId, const QString& text,
                                          const RemoteIMQuote& quote, bool hasQuote,
                                          RemoteIMSendCompletion completion) {
        Q_UNUSED(quote);
        Q_UNUSED(hasQuote);
        sendMachineText(peerId, text, std::move(completion));
    }
    // Machine replies must never fall back to ordinary Human media methods.
    // An unsupported transport reports failure instead of creating a relay loop.
    virtual void sendMachineImageWithText(const QString& peerId, const QString& path, const QString& text,
                                          bool captionAbove, const RemoteIMQuote& quote, bool hasQuote,
                                          RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId); Q_UNUSED(path); Q_UNUSED(text); Q_UNUSED(captionAbove); Q_UNUSED(quote); Q_UNUSED(hasQuote);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器来源图片消息"), {});
    }
    virtual void sendMachineFileWithText(const QString& peerId, const QString& path, const QString& fileName,
                                         const QString& text, bool captionAbove, const RemoteIMQuote& quote,
                                         bool hasQuote, RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId); Q_UNUSED(path); Q_UNUSED(fileName); Q_UNUSED(text);
        Q_UNUSED(captionAbove); Q_UNUSED(quote); Q_UNUSED(hasQuote);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器来源文件消息"), {});
    }
    virtual void sendMachineVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video,
                                          const QString& text, bool captionAbove, const RemoteIMQuote& quote,
                                          bool hasQuote, RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId); Q_UNUSED(video); Q_UNUSED(text); Q_UNUSED(captionAbove); Q_UNUSED(quote); Q_UNUSED(hasQuote);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持机器来源视频消息"), {});
    }
    virtual void sendImage(const QString& peerId, const QString& localPath, RemoteIMSendCompletion completion) = 0;
    virtual void sendVoice(const QString& peerId, const QString& localPath, int durationSeconds,
                           RemoteIMSendCompletion completion) = 0;
    // 发送任意文件。默认不支持（Fake/Unsupported 客户端据此优雅降级），仅 TimSdk 真正实现。
    virtual void sendFile(const QString& peerId, const QString& localPath, const QString& fileName,
                          RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(localPath);
        Q_UNUSED(fileName);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持发送文件"), {});
    }
    // 带配文的附件必须由适配器原子发送。拆为两次发送会使回执、重试与未读失去对应关系。
    virtual void sendImageWithText(const QString& peerId, const QString& imagePath, const QString& text,
                                   bool captionAbove, RemoteIMSendCompletion completion) {
        if (text.trimmed().isEmpty()) { sendImage(peerId, imagePath, std::move(completion)); return; }
        Q_UNUSED(captionAbove);
        if (completion) completion(false, QStringLiteral("当前客户端不支持带配文的附件"), {});
    }
    virtual void sendFileWithText(const QString& peerId, const QString& localPath, const QString& fileName,
                                  const QString& text, bool captionAbove, RemoteIMSendCompletion completion) {
        if (text.trimmed().isEmpty()) { sendFile(peerId, localPath, fileName, std::move(completion)); return; }
        Q_UNUSED(captionAbove);
        if (completion) completion(false, QStringLiteral("当前客户端不支持带配文的附件"), {});
    }
    // 发送视频。payload 里的时长/尺寸/封面必须由应用层备齐（见 RemoteIMVideoPayload），
    // 与 sendFile 一样默认不支持，只有 TimSdk 客户端真正实现。
    virtual void sendVideo(const QString& peerId, const RemoteIMVideoPayload& video,
                           RemoteIMSendCompletion completion) {
        Q_UNUSED(peerId);
        Q_UNUSED(video);
        if (completion) completion(false, QStringLiteral("当前 IM 客户端不支持发送视频"), {});
    }
    virtual void sendVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video, const QString& text,
                                   bool captionAbove, RemoteIMSendCompletion completion) {
        if (text.trimmed().isEmpty()) { sendVideo(peerId, video, std::move(completion)); return; }
        Q_UNUSED(captionAbove);
        if (completion) completion(false, QStringLiteral("当前客户端不支持带配文的附件"), {});
    }

signals:
    void selfProfileReceived(const QString& userId, const QString& displayName, const QString& avatarUrl);
    void contactsReceived(const QList<RemoteIMContact>& contacts);
    void groupsReceived(const QList<RemoteIMGroup>& groups);
    void groupUnreadReceived(const QString& groupId, int unreadCount);
    void messageRecalled(const QString& messageId, const QString& peerId, const QString& groupId);
    void groupMessagesReceived(const QList<RemoteIMGroupMessage>& messages, bool live);
    void groupMembershipChanged();
    // 漫游/历史恢复通道：消息并入内存与本地库（按 id 去重），不产生未读红点。
    void messagesReceived(const QList<RemoteIMMessage>& messages);
    // 实时推送通道（RecvNewMsg）：与 messagesReceived 同构（携带稳定 SDK 消息 id
    // 供落库去重），区别是真正的新入站消息会累计会话未读红点。
    void liveMessagesReceived(const QList<RemoteIMMessage>& messages);
    // Live C2C metadata is announced before an attachment download. Readiness
    // carries the same opaque ingress id; history never uses this channel.
    void liveMessageAnnounced(quint64 ingressId, const RemoteIMMessage& message,
                               quint64 rawSequence = 0, quint64 rawGeneration = 0);
    void liveMessageReady(quint64 ingressId, const RemoteIMMessage& message);
    void liveMessageFailed(quint64 ingressId, const QString& error);
    // Captured at raw SDK callback ingress, before queued Main parsing. A batch
    // completes only after every supported element's metadata signal returned.
    void liveMetadataBatchFinished(quint64 sequence, bool parsed, quint64 rawGeneration = 0);
    void activityReceived(const QString& fromUserId, const RemoteIMActivitySignal& signal);
    void customMessageReceived(const QString& sender, const QByteArray& data);
    void studioReceived(const QString& login, const QString& sender, const QByteArray& frame,
                        const QString& url, const QString& fileName, qint64 size);
    void incomingText(const QString& fromUserId, const QString& text);
    void incomingImage(const QString& fromUserId, const QString& localPath, int width, int height, qint64 sizeBytes);
    void incomingVoice(const QString& fromUserId, const QString& localPath, int durationSeconds);
    void incomingFile(const QString& fromUserId, const QString& localPath, const QString& fileName,
                      const QString& mimeType, qint64 sizeBytes);
    void disconnected();

protected:
    RemoteDiagnostics::EvidenceLog evidence_;

public:
    struct LiveMetadataBoundary { quint64 generation = 0; quint64 sequence = 0; };
    // Immediate transports use the application's synchronous announce/ready
    // adapter. SDK transports override this when media becomes ready later.
    virtual bool hasExplicitLiveReadiness() const { return false; }
    virtual quint64 liveMetadataSequence() const { return 0; }
    // Transport provenance only. SDK implementations share their tiny raw
    // receipt/post mutex with publication; callbacks must do no SQL/signals/I/O.
    virtual void withLiveMetadataBoundary(const std::function<void(LiveMetadataBoundary)>& publish) {
        publish({0, liveMetadataSequence()});
    }
};
