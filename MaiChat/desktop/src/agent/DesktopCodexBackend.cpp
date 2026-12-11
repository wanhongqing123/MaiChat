#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopCodexConversationSource.h"
#include <QFutureWatcher>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <QtConcurrent>

struct DesktopCodexBackend::Metadata {
    QString kind, request, thread, error, cursor, eventType, model, title;
    std::vector<MaiConversationSessionInfo> sessions;
};
namespace {
QString requestId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}
}  // namespace
DesktopCodexBackend::DesktopCodexBackend(Configuration configuration, QObject* parent)
    : QObject(parent), configuration_(std::move(configuration)) {}
DesktopCodexBackend::~DesktopCodexBackend() = default;
bool DesktopCodexBackend::isReady() const {
    return ready_ && !failed_;
}
bool DesktopCodexBackend::hasFailed() const {
    return failed_;
}
bool DesktopCodexBackend::canRetryStart() const {
    return failed_ && !everReady_;
}
QString DesktopCodexBackend::account() const {
    return configuration_.account;
}
QString DesktopCodexBackend::configuredModel() const {
    return configuration_.options.value("model").toObject().value("id").toString();
}
const std::vector<MaiConversationSessionInfo>& DesktopCodexBackend::sessions() const {
    return sessions_;
}
void DesktopCodexBackend::fail(const QString& code) {
    if (failed_) return;
    failed_ = true;
    ready_ = false;
    pending_.clear();
    pendingBytes_ = 0;
    QPointer<DesktopCodexBackend> guard(this);
    emit readyChanged(false);
    if (guard) emit failed(code);
}
void DesktopCodexBackend::start() {
    if (loading_ || runtime_ || failed_) return;
    if ((!configuration_.credentials && configuration_.credentialRoutes.empty()) || configuration_.account.isEmpty()) {
        fail(QStringLiteral("codex_host_account_unavailable"));
        return;
    }
    loading_ = true;
    auto* watcher = new QFutureWatcher<std::pair<std::shared_ptr<DesktopCodexModule>, QString>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        auto loaded = watcher->result();
        watcher->deleteLater();
        loading_ = false;
        if (failed_) return;
        if (!loaded.first) {
            fail(loaded.second);
            return;
        }
        runtime_ = std::make_unique<DesktopCodexRuntime>(std::move(loaded.first));
        connect(runtime_.get(), &DesktopCodexRuntime::eventReady, this, &DesktopCodexBackend::enqueue);
        connect(runtime_.get(), &DesktopCodexRuntime::errorCode, this, &DesktopCodexBackend::fail);
        const bool started = configuration_.credentialRoutes.empty()
                                 ? runtime_->start(configuration_.options, configuration_.credentials)
                                 : runtime_->startRouted(configuration_.options, configuration_.credentialRoutes);
        if (!started) fail(QStringLiteral("codex_start_not_queued"));
    });
    const auto path = configuration_.libraryPath;
    const auto storage = configuration_.options.value("storage_directory").toString();
    const auto workspace = configuration_.options.value("workspace").toString();
    watcher->setFuture(QtConcurrent::run([path, storage, workspace] {
        if (!QDir::isAbsolutePath(storage) || !QDir::isAbsolutePath(workspace) || !QDir().mkpath(storage) ||
            !QDir().mkpath(workspace))
            return std::make_pair(std::shared_ptr<DesktopCodexModule>{}, QStringLiteral("codex_storage_unavailable"));
        QString error;
        auto module = DesktopCodexModule::load(path, &error);
        return std::make_pair(std::move(module), std::move(error));
    }));
}
bool DesktopCodexBackend::createSession(const QString& model) {
    if (!isReady() || !pendingSessionRequest_.isEmpty()) return false;
    pendingSessionRequest_ = requestId();
    QJsonObject request{{"command", "start"}, {"request_id", pendingSessionRequest_}};
    if (!model.isEmpty()) request.insert("model_route", model);
    if (runtime_->dispatch(request)) return true;
    pendingSessionRequest_.clear();
    return false;
}
bool DesktopCodexBackend::resumeSession(const QString& thread) {
    if (!isReady() || thread.isEmpty() || !pendingSessionRequest_.isEmpty()) return false;
    pendingSessionRequest_ = requestId();
    if (runtime_->dispatch({{"command", "resume"}, {"request_id", pendingSessionRequest_}, {"thread_id", thread}}))
        return true;
    pendingSessionRequest_.clear();
    return false;
}
void DesktopCodexBackend::refreshCatalog() {
    if (!isReady()) return;
    if (!catalogRequest_.isEmpty()) {
        catalogDirty_ = true;
        return;
    }
    catalogDirty_ = false;
    appendCatalog_ = false;
    catalogCursor_.clear();
    catalogRequest_ = requestId();
    if (!runtime_->dispatch({{"command", "catalog"}, {"request_id", catalogRequest_}, {"cursor", QJsonValue::Null}})) {
        catalogRequest_.clear();
        emit failed(QStringLiteral("codex_catalog_not_queued"));
    }
}
bool DesktopCodexBackend::hasMoreSessions() const {
    return !catalogCursor_.isEmpty();
}
void DesktopCodexBackend::loadMoreSessions() {
    if (!isReady() || !catalogRequest_.isEmpty() || catalogCursor_.isEmpty()) return;
    appendCatalog_ = true;
    catalogRequest_ = requestId();
    if (!runtime_->dispatch({{"command", "catalog"}, {"request_id", catalogRequest_}, {"cursor", catalogCursor_}})) {
        catalogRequest_.clear();
        emit failed(QStringLiteral("codex_catalog_not_queued"));
    }
}
std::shared_ptr<MaiConversationSource> DesktopCodexBackend::source(const QString& thread) {
    if (!isReady() || thread.isEmpty()) return {};
    return std::make_shared<DesktopCodexConversationSource>(*runtime_, configuration_.account.toStdString(),
                                                            thread.toStdString());
}
void DesktopCodexBackend::enqueue(const QByteArray& event) {
    if (failed_) return;
    if (pending_.size() >= 128 || pendingBytes_ + std::size_t(event.size()) > 8 * 1024 * 1024) {
        fail(QStringLiteral("codex_catalog_resync_required"));
        return;
    }
    pendingBytes_ += std::size_t(event.size());
    pending_.push_back(event);
    parseNext();
}
void DesktopCodexBackend::parseNext() {
    if (parsing_ || pending_.empty() || failed_) return;
    parsing_ = true;
    auto event = std::move(pending_.front());
    pending_.pop_front();
    pendingBytes_ -= std::size_t(event.size());
    auto* watcher = new QFutureWatcher<Metadata>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        auto metadata = watcher->result();
        watcher->deleteLater();
        parsing_ = false;
        QPointer<DesktopCodexBackend> guard(this);
        if (!failed_) apply(std::move(metadata));
        if (guard) parseNext();
    });
    watcher->setFuture(QtConcurrent::run([event = std::move(event)] {
        Metadata result;
        const auto value = QJsonDocument::fromJson(event).object();
        result.kind = value.value("kind").toString();
        result.request = value.value("request_id").toString();
        result.thread = value.value("thread_id").toString();
        if (result.kind == "session_started") {
            const auto payload = value.value("payload").toObject();
            result.model = payload.value("model").toString();
            result.title = payload.value("thread_name").toString();
        }
        if (result.kind == "core_event")
            result.eventType = value.value("payload").toObject().value("msg").toObject().value("type").toString();
        if (result.kind == "error") result.error = value.value("payload").toString();
        if (result.kind == "catalog") {
            const auto payload = value.value("payload").toObject();
            result.cursor = payload.value("next_cursor").toString();
            const auto rows = payload.value("items").toArray();
            for (const auto& row : rows) {
                const auto entry = row.toObject();
                result.sessions.push_back({entry.value("id").toString().toStdString(),
                                           entry.value("title").toString().toStdString(),
                                           entry.value("model").toString().toStdString()});
            }
        }
        return result;
    }));
}
void DesktopCodexBackend::apply(Metadata value) {
    if (value.kind == "ready") {
        everReady_ = true;
        ready_ = true;
        QPointer<DesktopCodexBackend> guard(this);
        emit readyChanged(true);
        if (guard) refreshCatalog();
    } else if (value.kind == "session_started" && value.request == pendingSessionRequest_) {
        pendingSessionRequest_.clear();
        bool known = false;
        for (const auto& session : liveSessions_) known |= session.id == value.thread.toStdString();
        if (!known)
            liveSessions_.push_back({value.thread.toStdString(), value.title.toStdString(), value.model.toStdString()});
        QPointer<DesktopCodexBackend> guard(this);
        emit sessionReady(value.thread);
        if (guard) refreshCatalog();
    } else if (value.kind == "catalog" && value.request == catalogRequest_) {
        // Uncommitted empty threads still exist in the real manager. Keep their
        // actual configured IDs in this process's catalog, never a fake history
        // row. Durable metadata takes precedence once the original store has it.
        if (!appendCatalog_) sessions_.clear();
        for (auto& session : value.sessions) {
            bool known = false;
            for (auto& previous : sessions_)
                if (previous.id == session.id) {
                    previous = session;
                    known = true;
                    break;
                }
            if (!known) sessions_.push_back(std::move(session));
        }
        for (const auto& session : liveSessions_) {
            bool known = false;
            for (const auto& previous : sessions_) known |= previous.id == session.id;
            if (!known) sessions_.push_back(session);
        }
        catalogCursor_ = value.cursor;
        catalogRequest_.clear();
        QPointer<DesktopCodexBackend> guard(this);
        emit sessionsChanged();
        if (guard && catalogDirty_) refreshCatalog();
    } else if (value.kind == "core_event") {
        // Transcript events go directly to sources, never another history store.
        if (value.eventType == "task_complete" || value.eventType == "turn_aborted") refreshCatalog();
    } else if (value.kind == "error") {
        if (!everReady_ && value.request.isEmpty()) {
            fail(value.error.isEmpty() ? QStringLiteral("codex_start_failed") : value.error);
            return;
        }
        const bool sessionRequest = !pendingSessionRequest_.isEmpty() && value.request == pendingSessionRequest_;
        const bool catalogRequest = !catalogRequest_.isEmpty() && value.request == catalogRequest_;
        if (!sessionRequest && !catalogRequest) return;  // The original source reports its own scoped error.
        if (sessionRequest) pendingSessionRequest_.clear();
        if (catalogRequest) catalogRequest_.clear();
        emit failed(value.error.isEmpty() ? QStringLiteral("codex_backend_unavailable") : value.error);
    }
}
