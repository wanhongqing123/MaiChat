#pragma once
#include <QObject>
#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <deque>
#include <memory>
#include "agent/DesktopCodexRuntime.h"
#include "ui/CodexStatus.h"
#include "MaiConversationProtocol.h"
#include "MaiSharedToolService.h"
#include <map>
#include <optional>
#include <QCache>
#include "MaiSessionSchedule.h"

class DesktopCodexSyncHost;

// Account/model owner for the original in-process Codex engine. Views borrow
// sources; changing transcript visibility never stops this owner. Configuration
// and credentials are supplied by the existing host account/model service.
// Public calls/signals belong to the constructing host event loop. Loading and
// metadata parsing use workers. Only account teardown closes a ready engine.
class DesktopCodexBackend final : public QObject {
    Q_OBJECT
public:
    struct Configuration {
        QString libraryPath;
        // The local store and drafts retain their existing namespace. Only
        // the authenticated cloud account identifies the owner to Session Sync.
        QString account;
        QString cloudAccountId;
        QJsonObject options;
        std::shared_ptr<MaiCodexCredentialBridge> credentials;
        DesktopCodexRuntime::CredentialRoutes credentialRoutes;
        std::shared_ptr<MaiSharedToolService> sharedTools;
        // Same-account remote devices, independent of friend messages.
        std::shared_ptr<MaiToolRegistry> sessionTools;
        // Host-loop-only check against the installed account owner. Never
        // evaluate Qt/platform account state from a tool worker.
        std::function<bool()> hostToolsOwnerValid;
        // An external connector is a separate host capability. Its callback
        // runs on the GUI thread and never selects a native Agent session.
        std::function<void(const QString&, std::function<void(QString, QString)>)> createConnector;
    };
    explicit DesktopCodexBackend(Configuration configuration, QObject* parent = nullptr);
    ~DesktopCodexBackend() override;
    void start();
    bool openingSession() const { return !pendingSessionRequest_.isEmpty(); }
    bool createSession(const QString& model = {}, const QString& workspace = {});
    bool manageSession(const QString& thread, const QString& action, const QString& title = {});
    QString workspaceFor(const QString& thread) const;
    using CommandReply = std::function<void(QJsonObject)>;
    void runSessionCommand(const QString& thread, const QString& name, const QString& argument, CommandReply reply);
    bool resumeSession(const QString& originalThreadId);
    void refreshCatalog();
    bool hasMoreSessions() const;
    void loadMoreSessions();
    std::shared_ptr<MaiConversationSource> source(const QString& originalThreadId);
    const std::vector<MaiConversationSessionInfo>& sessions() const;
    bool isReady() const;
    bool hasFailed() const;
    bool canRetryStart() const;
    QString account() const;
    QString cloudAccountId() const { return configuration_.cloudAccountId; }
    QString configuredModel() const;

signals:
    // A single ordered projection for the authenticated owner. Passive reads
    // never activate a local view or change its selected thread.
    void syncEvent(const QString& thread, const QString& kind, const QString& request,
                   const std::vector<MaiConversationEvent>& events, const QString& detail);
    void sessionActionFailed(const QString& code);
    void readyChanged(bool ready);
    void sessionsChanged();
    // Empty thread means the account's task store just became available.
    void sessionTasksChanged(const QString& thread);
    void sessionCleared(const QString& thread);
    void sessionDeleted(const QString& thread);
    void sessionReady(const QString& originalThreadId);
    void failed(const QString& code);

private:
    friend class DesktopCodexSyncHost;
    struct LimitSample {
        CodexStatus::Window primary, secondary;
        qint64 receivedAt = 0;
    };
    struct Metadata {
        std::optional<LimitSample> limits;
        QString kind, request, thread, error, cursor, eventType, model, title;
        std::vector<MaiConversationSessionInfo> sessions;
        QJsonObject tool, page, control;
        QString toolId, workspace;
        std::vector<MaiConversationEvent> events;
    };
    bool catalogLoaded_ = false;
    bool observingSync_ = false;
    Configuration configuration_;
    std::unique_ptr<DesktopCodexRuntime> runtime_;
    std::vector<MaiConversationSessionInfo> sessions_;
    std::vector<MaiConversationSessionInfo> liveSessions_;
    std::deque<DesktopCodexFrame> pending_;
    std::size_t pendingBytes_ = 0;
    bool loading_ = false, ready_ = false, parsing_ = false, failed_ = false;
    bool catalogDirty_ = false, appendCatalog_ = false;
    bool everReady_ = false;
    QString catalogCursor_;
    QString catalogRequest_;
    QString pendingSessionRequest_;
    struct Control { QString thread, name; CommandReply reply; };
    QHash<QString, Control> controls_;
    QHash<QString, QString> workspaces_;
    QHash<QString, MaiConversationUsage> usageByThread_;
    // This cache belongs to one signed-in MaiChat backend and stays local.
    QCache<QString, LimitSample> limitsByThread_{32};
    QStringList usageOrder_;
    QString managementRequest_, managementThread_, managementAction_, managementTitle_;
    // Set only while the original, already-open thread awaits its native rename receipt.
    QString renameToolId_;
    bool dispatchSessionAction();
    void enqueue(const DesktopCodexFrame& event);
    void parseNext();
    static Metadata decodeMetadata(const DesktopCodexFrame& event, bool sync, const QString& account);
    void apply(Metadata metadata);
    void fail(const QString& code);
    struct ToolJob {
        QString thread;
        std::shared_ptr<std::atomic<bool>> cancel;
        QJsonObject result;
        unsigned retries = 0;
        bool enteredExecution = false;
        bool approvalGranted = false; // Original native decision, including across an asynchronous resume.
        QString operation, target, request, inputKey;
        QJsonObject arguments;
    };
    std::map<QString, std::shared_ptr<ToolJob>> toolJobs_;
    std::shared_ptr<MaiSessionScheduleStore> scheduleStore_;
    QPointer<DesktopCodexSyncHost> taskHost_;
    QHash<QString, QString> turns_, deferredWorkspaces_;
    QCache<QString, QJsonObject> outcomes_{128}, acceptedInputs_{256};
    QHash<QString, QString> pendingInputs_;
    void appendSessionTools(std::vector<MaiSharedToolSpec>& functions);
    bool startSessionTool(const QString& id, const std::shared_ptr<ToolJob>& job, const QString& name,
                          const QJsonObject& arguments, const MaiToolContext& context);
    void sessionMetadata(const Metadata& value);
    void listSessionToolsPage(const QString& id, int offset);
    void executeSessionOperation(const QString& id, const std::shared_ptr<ToolJob>& job,
                                 const MaiToolContext& context);
    void finishSessionTool(const QString& id, const QJsonObject& result, const QString& error = {});
    void dispatchSessionTool(const QString& id, const std::shared_ptr<ToolJob>& job, QJsonObject command);
    void startHostTool(const QString& thread, const QJsonObject& payload);
    void submitHostToolResult(const QString& id, const std::shared_ptr<ToolJob>& job);
    void cancelHostTools(const QString& thread = {});
};
