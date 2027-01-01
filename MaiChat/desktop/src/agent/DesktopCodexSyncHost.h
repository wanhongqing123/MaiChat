#pragma once
#include "connector/ConnectorTaskResult.h"

#include "MaiConversationSession.h"
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QPointer>
#include <QQueue>
#include <QSet>
#include <QTimer>
#include <QThreadPool>
#include <QCache>
#include <optional>
#include "MaiSessionSchedule.h"

class DesktopCodexBackend;
class DesktopSessionSyncCoordinator;

// Authenticated desktop owner only. The existing channel owns identity and
// delivery. This adapter holds bounded in-flight projections, never a second
// conversation store or another Codex engine.
class DesktopCodexSyncHost final : public QObject {
public:
    explicit DesktopCodexSyncHost(DesktopSessionSyncCoordinator& sync);
    void attach(DesktopCodexBackend& backend);
    void revokeShares();
    ~DesktopCodexSyncHost() override;
    DesktopCodexBackend* backend() const;
    void publishPresence();
    void disconnected();
    using Receipt = std::function<void(const QJsonObject&)>;
    void manageSessionTasks(const QString& thread, const QJsonObject& request, Receipt done);
    // Only the coordinator may attach a callback, after a single-use claim.
    void handle(const QJsonObject& envelope, Receipt receipt = {});
    QString share(const std::shared_ptr<MaiConversationSession>& session, const QString& title);
    void clearHistory(const QString& room, std::function<void(const QJsonObject&, const QString&)> done);
    void unshare(const QString& room);
    bool isShared(const QString& room) const { return shared_.contains(room); }

private:
    // A new public room per grant prevents an old command from regaining
    // authority when the user later shares the same native thread again.
    struct Shared {
        QString title, model, effort, policy, threadId;
        QJsonArray models;
        qint64 updated = 0;
        std::weak_ptr<MaiConversationSession> session;
        std::shared_ptr<MaiConversationSource> port;
        MaiConversationBinding binding;
        MaiConversationScope scope;
        QCache<QString, QJsonObject> receipts{128};
        // Only resolve opaque display IDs previously published in this room.
        struct ShellTarget {
            MaiConversationToolRead read;
            QString tool;
            QString state;
        };
        QCache<QString, ShellTarget> shells{4096};
        QHash<QString,QString> inputs;
        // Revocation destroys all observations together with the grant.
        QCache<QString,ConnectorTaskResult> tasks{128};
    };
    QHash<QString,std::shared_ptr<Shared>> shared_;
    QHash<QString,QString> sharedBySession_;
    void relayEvent(const QString& room, MaiConversationEvent event);
    void relayCommand(const QString& id);
    struct Room {
        QString turn, policy;
        // The last explicit outcome is separate from the busy/idle signal.
        QJsonObject outcome;
        QHash<QString, MaiConversationApproval> approvals;
        QHash<QString, MaiConversationQuestion> questions;
        QMap<QString, QJsonObject> dirty;
        QList<QJsonObject> textChunks;  // One completed reply at a time, paced across flushes.
        QHash<QString, MaiConversationMessage> streaming;
        bool opened = false;
    };
    struct Command {
        QJsonObject envelope;
        QJsonObject operation;
        QString room, key, login;
        QByteArray fingerprint;
        bool resuming = false;
        QString createdThread;
        QString task;
        QJsonArray attachments;
        QString quote;
        QString preview;
        QString cursor;
        Receipt friendReceipt;
        std::vector<std::string> connectorMedia;
    };
    struct Result {
        QByteArray fingerprint;
        QJsonObject value;
    };
    bool valid() const;
    bool ownerActive() const;
    bool canShare() const;
    void rememberInput(const Command& command, const QString& key);
    void dispatchCommand(const QString& id);
    void resolveFiles(const QString& id, const QString& workspace);
    void manageTasks(const QString& id);
    void pollTasks();
    void deleted(const QString& thread);
    struct ScheduledRun { QString task, turn; };
    QHash<QString, ScheduledRun> scheduled_;
    QThreadPool taskWorker_;
    std::shared_ptr<MaiSessionScheduleStore> store_;
    QTimer poll_;
    bool polling_ = false;
    // Presentation references are populated only from confirmed host input,
    // never from model text. They cannot be used to resolve an attachment.
    QCache<QString, QJsonArray> inputParts_{4 * 1024 * 1024};
    // Only host-projected opaque IDs can select a stored tool. Neither the
    // native IDs nor Core continuation tokens are accepted from the viewer.
    struct ToolTarget { QString turn, item, tool, state, revision; };
    static std::optional<ToolTarget> nativeToolTarget(const MaiConversationMessage& message, QJsonObject row);
    void resolveStoredTool(const QString& request, const MaiConversationHistoryResult& page);
    QCache<QString, ToolTarget> nativeTools_{8192};
    QCache<QString, QString> toolCursors_{512};
    QCache<QString, QString> previews_{4 * 1024 * 1024};
    void flush();
    void finish(const QString& id, const QJsonObject& result);
    void observe(const QString& thread, const QString& kind, const QString& request,
                 const std::vector<MaiConversationEvent>& events, const QString& detail);
    DesktopSessionSyncCoordinator& sync_;
    QPointer<DesktopCodexBackend> backend_;
    QHash<QString, Room> rooms_;
    QSet<QString> listed_, dirtyRooms_;
    QHash<QString, Command> pending_;
    QHash<QString, Result> results_;
    QQueue<QString> resultOrder_;
    QTimer flushTimer_, directoryTimer_;
    bool publishing_ = false, refresh_ = false;
};
