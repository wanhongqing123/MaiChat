// 文件作用：保持桌面端会话在线，接收同账号设备的操作并回传历史与状态。
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QDeadlineTimer>

#include <functional>
#include <memory>
#include <optional>
#include <atomic>

#include "auth/DesktopVideoCircleAccess.h"

class AgentController;
class DesktopCodexBackend;
class DesktopCodexSyncHost;
class MaiConversationSession;
class DesktopSessionSyncHost;
struct DesktopSessionRoom;
struct MaiCloudDriveCancel;

class DesktopSessionSyncCoordinator final : public QObject {
public:
    using Completion = std::function<void(const QJsonObject&, const QString&)>;
    using Requester = std::function<void(const QString&, const QByteArray&, const QJsonObject&, Completion)>;
    using AgentProvider = std::function<AgentController*()>;
    using CatalogHandler = std::function<void(const QJsonArray&)>;
    using DeviceHandler = std::function<void(const QJsonArray&)>;
    using PayloadHandler = std::function<void(const QJsonObject&, const QString&, const QJsonObject&)>;
    using AttachmentAccessProvider = std::function<DesktopVideoCircleAccess()>;

    DesktopSessionSyncCoordinator(Requester requester, AgentProvider agent, QObject* parent = nullptr,
                                  QString deviceId = {}, QString deviceName = {});
    ~DesktopSessionSyncCoordinator() override;

    void setCodexBackend(DesktopCodexBackend* backend);
    using ConnectorCreate = std::function<void(const QString&, std::function<void(QString)>)>;
    using ConnectorCommand = std::function<void(QString, QString, QString, std::function<void(QJsonObject)>)>;
    using ConnectorWorkspace = std::function<QString(const QString&)>;
    void setConnectorCreateHandler(ConnectorCreate handler, ConnectorCommand commands = {}, ConnectorWorkspace workspace = {});
    void clearConnectorHistory(const QString& room, Completion done);
    // Local Agent tools share the installed connector with the account's UI.
    using ConnectorResult = std::function<void(QString room, QString error)>;
    void createLocalConnector(const QString& directory, ConnectorResult done);
    // Connection ownership is supplied by the signed-in host, never by
    // a remote client or by credentials for a particular model backend.
    struct ConversationOwner {
        QString cloudAccountId;
        QString imUserId;  // Only for addressing IM peers, never an attachment grant.
    };
    void setConversationOwner(ConversationOwner owner, std::function<bool()> current);
    // Register connected host threads without claiming a writer or resuming them.
    QString shareConversation(const std::shared_ptr<MaiConversationSession>& session, const QString& title);
    void unshareConversation(const QString& room);
    bool isShared(const QString& room) const;
    void start();
    void connectionReady();
    void connectionLost();
    void acceptCatalog(const QJsonArray& sessions);
    void acceptDevices(const QJsonArray& devices);
    void acceptInbox(const QJsonArray& messages);
    void setCatalogHandler(CatalogHandler handler);
    void setDeviceHandler(DeviceHandler handler);
    void setPayloadHandler(PayloadHandler handler);
    void setAttachmentAccessProvider(AttachmentAccessProvider provider);
    // Dedicated operation. Friend requests never enter the same-account mailbox.
    // Warm only newly accepted peers. The initial login never scans all friends.
    void updateAcceptedFriends(const QSet<QString>& peers);
    void friendRequest(const QString& peer, QJsonObject body, Completion completion);
    void sendFriendCommand(const QString& peer, const QString& room, const QJsonObject& operation, Completion done);
    void setWatchVisible(QJsonObject room, bool visible);
    void requestRemoteHistory(const QJsonObject& session, const QString& before, int limit, Completion completion);
    void sendRemoteCommand(const QJsonObject& session, const QJsonObject& payload, Completion completion);
    void sendRemoteLifecycle(const QJsonObject& device, const QJsonObject& payload, Completion completion);
    void setDefaultWorkspaceDirectory(const QString& directory);
    QJsonArray remoteDevices() const {
        return remoteDevices_;
    }
    QJsonArray remoteSessions() const {
        return remoteSessions_;
    }
    DesktopSessionRoom localRoom(const QString& sessionId) const;

private:
    struct Outgoing {
        QString recipientSlot;
        QString recipientLogin;
        QString sessionId;
        QString kind;
        QJsonObject payload;
        QString id;
    };
    struct Incoming {
        QString ownerSlot;
        QString ownerLogin;
        QString sessionId;
        QString kind;
        QString digest;
        int count = 0;
        qint64 started = 0;
        QMap<int, QByteArray> chunks;
    };
    struct PendingLifecycle {
        QString slot;
        QString login;
        Completion completion;
        bool recoverable = false;
    };

    DesktopSessionSyncHost* host();
    void publishPresence();
    void handleEnvelope(const QJsonObject& envelope);
    void respondToCommand(const QJsonObject& envelope, QJsonObject result);
    void resumeSessionReceipts(const QJsonObject& response);
    void querySessionReceipt(const QString& request);
    void receiveSessionReceipt(const QJsonObject& target, const QJsonObject& receipt);
    void commitSessionInput(int id);
    void dispatchQueuedInput(const QString& sessionId);
    void cancelQueuedInputs(const QString& sessionId, const QString& reason);
    bool isCurrentInput(const QJsonObject& envelope, quint64 generation) const;
    void startAttachmentCommand(const QJsonObject& envelope);
    void publishAttachmentHistory(const QJsonObject& body, int attempts);
    void finishDeletedRoom(const QString& sessionId);
    void acknowledge(int id);
    void deliverRemoteResult(const QJsonObject& remote, const QString& kind, QJsonObject decoded);
    void handleRemoteChunk(const QJsonObject& envelope);
    QJsonObject matchingRemote(const QString& slot, const QString& login, const QString& session) const;
    QJsonObject matchingDevice(const QJsonObject& device) const;
    void queuePayload(const QString& slot, const QString& login, const QString& sessionId, const QString& kind,
                      const QJsonObject& payload);
    void flushOutbound();
    void scheduleSnapshot(const QString& sessionId, const QString& messageId = QString());
    void publishSnapshot(const QString& sessionId);
    void publishPage(const QString& sessionId, const QJsonObject& page);
    void configureImagePublicationScope();
    void startPublishedImageUploads(const QString& sessionId, const QJsonObject& message);
    void startPrepareImageCommand(const QJsonObject& envelope, bool settledAcknowledged = false,
                                  qint64 previousGeneration = -1);
    void completePreparedImages(const QString& sessionId, const QJsonObject& message, const QString& publishError = {});
    void publishImageMessage(const QString& sessionId, const QString& messageId);
    void checkImageWork();
    void cancelImageWork();
    void restorePublishedRoomState(const QString& sessionId);
    void processBackfillPage();

    friend class DesktopCodexSyncHost;
    std::unique_ptr<DesktopCodexSyncHost> codex_;
    ConversationOwner conversationOwner_;
    DesktopVideoCircleAccess conversationAttachmentAccess() const;
    std::function<bool()> conversationCurrent_;
    bool connected_ = false;
    Requester requester_;
    AgentProvider agentProvider_;
    QPointer<AgentController> agent_;
    ConnectorCreate connectorCreate_;
    ConnectorCommand connectorCommand_;
    ConnectorWorkspace connectorWorkspace_;
    std::unique_ptr<DesktopSessionSyncHost> host_;
    QTimer presenceTimer_;
    QTimer snapshotTimer_;
    // parentId 创建后不变；每个安装实例内缓存变更来源的根房间，逐字 delta 不重复查库。
    QHash<QString, QString> snapshotRootOwners_;
    QTimer backfillTimer_;
    QString deviceId_;
    QString deviceName_;
    QString localLoginSession_;
    bool friendSessionsAvailable_ = false;
    struct FriendCommand { QString peer, room, login; Completion done; };
    QHash<QString, FriendCommand> friendCommands_;
    void receiveFriendCommand(const QJsonObject& notice);
    void receiveFriendResult(const QJsonObject& notice);
    std::optional<QSet<QString>> acceptedPeers_;
    QSet<QString> newPeers_;
    QHash<QString, QJsonObject> recentCatalogs_;
    quint64 friendsRevision_ = 0;
    void prefetchFriendCatalogs();
    QSet<QString> pendingSnapshotSessions_;
    // 已接收事件的原消息可能被 steer 挤出最新页；每次最多点取二十条，不全量重扫。
    QHash<QString, QSet<QString>> pendingMessageUpdates_;
    QSet<QString> initiallyPublishedSessions_;
    QSet<QString> pendingAttachmentCleanupRooms_;
    QQueue<QString> backfillSessions_;
    QHash<QString, QString> backfillBefore_;
    QHash<QString, QByteArray> publishedMessageDigests_;
    QHash<QString, QByteArray> publishedStateDigests_;
    // 裁过显示投影的消息帧全部确认后，再补最新完整小状态；旧回执不覆盖新代次。
    QHash<QString, QJsonObject> desiredPublishedStates_;
    QHash<QString, int> pendingMessagePublishes_;
    QHash<QString, quint64> messagePublishRevisions_;
    QSet<QString> roomStateRestoresPending_;
    QSet<QString> roomStateRestoresInFlight_;
    quint64 publishEpoch_ = 0;
    QHash<QString, Incoming> incoming_;
    // Preserve wire order through asynchronous attachment preparation. Controls
    // bypass this FIFO; accepted input execution remains in the shared Agent.
    QHash<QString, QQueue<QJsonObject>> inputCommands_;
    QSet<QString> preparingInputSessions_;
    QSet<int> pendingInputEnvelopeIds_;
    // Mailbox duplicates are retained until the asynchronous store operation
    // produces its final result; transport delivery is not a business receipt.
    QSet<int> pendingTaskEnvelopeIds_;
    quint64 inputCommandGeneration_ = 0;
    QHash<QString, QString> retryIdByFingerprint_;
    QHash<QString, QString> fingerprintByCommandId_;
    // Keep only routing metadata and owner results across a socket reconnect.
    // The panel owns drafts. Reconciliation must never submit text a second time.
    QString receiptLogin_;
    bool recoveringReceipts_ = false;
    QHash<QString, QJsonObject> waitingReceipts_;
    QHash<int, QJsonObject> pendingCommits_;
    QHash<QString, QString> inputRequestByCommandId_;
    QHash<QString, PendingLifecycle> pendingLifecycle_;
    // Read callbacks have local identities even though the history body has no
    // wire request ID. Serials never reset when a connection is replaced.
    quint64 remoteHistorySerial_ = 0;
    QHash<QString, quint64> latestRemoteHistoryRequests_;
    QJsonArray remoteSessions_;
    QJsonArray remoteDevices_;
    QString defaultWorkspaceDirectory_;
    CatalogHandler catalogHandler_;
    DeviceHandler deviceHandler_;
    PayloadHandler payloadHandler_;
    AttachmentAccessProvider attachmentAccessProvider_;
    struct ImageUpload {
        qint64 generation = 0;
        std::shared_ptr<MaiCloudDriveCancel> cancel;
        std::shared_ptr<std::atomic<bool>> active;
        std::function<bool()> canCommit;
    };
    struct ImageCommand {
        QJsonObject envelope;
        QString account, login, message, part;
        quint64 epoch = 0;
        qint64 generation = 0;
        std::function<bool()> canCommit;
        QDeadlineTimer deadline{120000};
        bool requiresSettledAck = false;
    };
    QHash<QString, std::shared_ptr<ImageUpload>> uploadingImages_;
    QHash<QString, QList<ImageCommand>> preparingImages_;
    QSet<int> preparingImageEnvelopeIds_;
    QTimer imageWorkTimer_;
    QQueue<Outgoing> outbound_;
    bool started_ = false;
    bool sending_ = false;
};
