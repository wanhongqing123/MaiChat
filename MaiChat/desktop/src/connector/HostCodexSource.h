#pragma once
#include "connector/ConnectorStatus.h"
#include "MaiConversationSession.h"
#include "connector/HostCodexTransport.h"
#include <QHash>
#include <QCache>
#include <QJsonArray>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QTemporaryFile>
#include <memory>

class HostCodexSource;

// The connection owns the process, RPC namespace and native subscriptions.
// A tab change only selects another observer; it never interrupts a turn.
class HostCodexConnection final : public QObject {
    Q_OBJECT
  public:
    explicit HostCodexConnection(QString account, QObject* parent = nullptr);
    // Register a catalog record without opening a native writer. The host
    // can serve paged history before the first local or remote input.
    void registerThread(const QJsonObject& entry);
    std::function<void(MaiConversationUsage&)> formatUsage;
    void connectHost(const QString& program, bool attach, const QString& socket = {});
    void disconnectHost();
    // Only the local, confirmed UI calls this for a managed catalog entry.
    void deleteThread(const QString& id);
    QString defaultWorkspace() const { return HostCodexTransport::defaultWorkspace(account_); }
    // Only the local UI opens the official CLI's short-lived authorization URL.
    std::function<bool(const QUrl&)> openLoginUrl;
    bool awaitingLogin() const { return !loginId_.isEmpty(); }
    void refresh(const QString& cursor = {});
    void selectThread(const QString& id);
    using Created = std::function<void(const QString&)>;
    void createThread(const QString& directory, Created remote = {});
    bool ready() const { return ready_; }
    std::shared_ptr<HostCodexSource> source(const QString& id) const { return sources_.value(id); }
    // Each channel receives a distinct view on one native subscription.
    std::shared_ptr<MaiConversationSession> session(const QString& id) const { return sessions_.value(id); }
    bool hasActiveThreads() const;
    bool releaseIdleThread(const QString& id);
  signals:
    void connectedChanged(bool connected, const QString& status);
    void loginPending();
    void catalogFailed();
    void threadDeleted(const QString& thread);
    void remoteThreadCreated(const QJsonObject& row);
    void catalogPage(const QJsonArray& data, const QString& nextCursor, bool append);
    void selected(const QString& thread, const QString& title);
    void notice(const QString& message);
    void openingChanged(bool opening);
    void statusChanged(const QString& thread);
    void titleChanged(const QString& thread, const QString& title);

  private:
    friend class HostCodexSource;
    friend class HostCodexTools;
    // The transport only owns framing. A signed-in host supplies the catalog
    // and the dispatcher; external attached servers never get this authority.
    std::function<QJsonArray()> toolCatalog_;
    std::function<bool(const QString&, const QString&)> isHostTool_;
    std::function<void(const QString&)> toolThreadCreated_;
    std::function<void(HostCodexSource*, const QJsonObject&)> toolCall_;
    std::function<void(HostCodexSource*, const QJsonValue&)> cancelTools_;
    using Reply = std::function<void(const QJsonObject&, bool)>;
    HostCodexTransport transport_;
    QString account_, cliVersion_, loginId_;
    bool connecting_ = false;
    bool attached_ = false;
    void checkAccount(bool canStartLogin);
    void finishConnection();
    void cancelLogin();
    bool ready_ = false, selecting_ = false;
    quint64 serial_ = 0, generation_ = 0, catalog_ = 0;
    // Scope catalog admission to this connection. Never infer the creator
    // from a thread's title, working directory or a previous resume.
    QSet<QString> catalogIds_, deletedIds_;
    void retireDeletedThread(const QString& id);
    bool refreshScheduled_ = false;
    QHash<QString, Reply> requests_;
    QHash<QString, std::shared_ptr<HostCodexSource>> sources_;
    QHash<QString, std::shared_ptr<MaiConversationSession>> sessions_;
    std::vector<MaiConversationModelOption> models_;
    void rpc(const QString& method, QJsonObject params, Reply reply);
    void receive(const QJsonObject&);
    void begin(QString method, const QJsonObject& params, Created remote = {});
    void reset(const QString& reason);
};

// A source is bound to one immutable native thread, including while hidden.
// The connection routes by threadId, then this source checks turn and ticket.
class HostCodexSource final : public QObject, public MaiConversationSource {
    Q_OBJECT
  public:
    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand) override;
    void close() override;
    bool busy() const;
    // An unprompted remote creation has no persisted thread/list row yet.
    bool fresh() const { return fresh_; }
    using Status = ConnectorStatus;
    Status status() const;
    // Shared by the local composer and authenticated same-account requests.
    using CommandReply = std::function<void(QJsonObject)>;
    // Only explicit commands from the local UI or an authenticated device
    // of the same account may request subscription fields. Default to redaction.
    enum class Audience { Shared, Owner };
    void runCommand(const QString& name, const QString& argument, CommandReply reply,
                    Audience audience = Audience::Shared);
    QString workspace() const { return workspace_; }
    QString preparedImagePath(const std::string& id) const;
    QString noticeText() const { return notice_; }

  private:
    friend class HostCodexConnection;
    friend class HostCodexTools;
    QHash<QString, std::function<void(bool)>> toolDecisions_;
    QSet<QString> dispatchedTools_;
    bool interrupting_ = false;
    void cancelHostTools(const QJsonValue& request = {});
    // Per-thread temporary files are removed on eviction or source teardown.
    QCache<QString, QTemporaryFile> images_{128 * 1024 * 1024};
    QString prepareImage(const QString& url);
    std::optional<MaiConversationMessage> project(const QJsonObject& item, const QString& turn, qint64 when,
                                                   bool done, qint64 end = 0);
    HostCodexSource(HostCodexConnection* connection, QString thread, const QJsonObject& settings, bool fresh);
    QPointer<HostCodexConnection> connection_;
    const QString thread_;
    QString workspace_, collaborationMode_, provider_, threadName_, catalogTitle_, instructions_, summaries_;
    QString turn_, pendingInput_, model_, effort_, notice_;
    Status outcome_ = Status::Idle;
    // Tool-dispatched work is one hop. A user steer cannot promote its privileges.
    bool delegated_ = false;
    bool deleting_ = false;
    bool fresh_, needsTitle_;
    // A previously loaded thread on an external server can ignore resume overrides.
    bool createdHere_ = false;
    struct DeferredInput {
        QString turn;
        MaiConversationCommand command;
    };
    std::optional<DeferredInput> deferred_;
    void cancelDeferredInput();
    void applyThreadName(const QString& title);
    bool resumed_ = false, resuming_ = false, clearing_ = false, renaming_ = false;
    using Policy = MaiConversationPermissionPolicy;
    std::optional<Policy> policy_;
    std::string policyRequest_;
    std::optional<Policy> requestedPolicy_;
    std::optional<MaiConversationUsage> usage_;
    void settings(const QJsonObject& values);
    void publishSettings();
    struct Shell {
        QByteArray command, directory, output;
        bool patch = false;
        std::string revision() const;
        MaiConversationToolState state = MaiConversationToolState::Unknown;
    };
    QCache<QString, Shell> shells_{4 * 1024 * 1024};
    void rememberShell(const QJsonObject& item, MaiConversationMessage& message, bool history);
    void readShell(const std::string& request, const MaiConversationToolRead& read);
    quint64 generation_ = 0, sequence_ = 0;
    QHash<QString, QJsonValue> approvals_;
    QHash<QString, QStringList> questions_;
    // Per-turn IDs, shared by live completion and final snapshot repair.
    QSet<QString> closedItems_;
    // A final or unphased answer still needs a successful turn outcome.
    QHash<QString,QString> pendingAnswers_;
    quint64 turnRevision_ = 0;
    qint64 turnStarted_ = 0;
    QHash<QString, int> itemOrder_;
    MaiConversationScope scope_;
    EventHandler handler_;
    void rpc(const QString& method, QJsonObject params, HostCodexConnection::Reply reply);
    void receive(const QJsonObject&);
    void changed();
    void publish(MaiConversationEventBody body);
    bool selectModel(const std::string& model, const std::string& effort, const std::string& request = {});
    void publishModels(const std::string& request = {});
    void failure(const std::string& request, const QString& message);
    void updateTurn(const QString& id, qint64 started);
    void approval(const QJsonObject&);
    void history(const MaiConversationCommand&, const MaiConversationHistoryRead&);
};
