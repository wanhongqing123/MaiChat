#include "agent/DesktopCodexRuntime.h"
#include "MaiCodexConversationProjection.h"
#include <mutex>
#include "MaiConversationProtocol.h"
#include <QJsonArray>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QFileInfo>
#include <QLibrary>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <functional>
#include <mutex>
#include <utility>
#include <vector>

struct DesktopCodexModule::Data {
    std::shared_ptr<QLibrary> library;
    Api api;
    std::uint64_t capabilities = 3;  // ABI3 baseline: text send and session interrupt.
};
DesktopCodexModule::DesktopCodexModule() : data_(std::make_unique<Data>()) {}
DesktopCodexModule::~DesktopCodexModule() = default;
const DesktopCodexModule::Api& DesktopCodexModule::api() const {
    return data_->api;
}
std::uint64_t DesktopCodexModule::capabilities() const {
    return data_->capabilities;
}

std::shared_ptr<DesktopCodexModule> DesktopCodexModule::load(const QString& path, QString* error) {
    if (error) error->clear();
    auto* app = QCoreApplication::instance();
    if (!app) {
        if (error) *error = QStringLiteral("codex_host_loop_unavailable");
        return {};
    }
    if (QThread::currentThread() == app->thread()) {
        if (error) *error = QStringLiteral("codex_load_requires_worker");
        return {};
    }
    if (!QFileInfo(path).isAbsolute()) {
        if (error) *error = QStringLiteral("codex_library_path_invalid");
        return {};
    }
    auto* hostThread = app->thread();
    auto module = std::shared_ptr<DesktopCodexModule>(new DesktopCodexModule);
    module->data_->library = std::shared_ptr<QLibrary>(new QLibrary(path), [](QLibrary* library) {
        if (library->thread() == QThread::currentThread())
            delete library;
        else
            library->deleteLater();
    });
    auto& library = *module->data_->library;
    library.setLoadHints(QLibrary::PreventUnloadHint);
    if (!library.load()) {
        if (error) *error = QStringLiteral("codex_library_load_failed");
        return {};
    }
    const auto version = reinterpret_cast<std::uint32_t (*)()>(library.resolve("maichat_codex_abi_version"));
    if (!version || version() != 3) {
        if (error) *error = QStringLiteral("codex_library_abi_mismatch");
        return {};
    }
    auto& api = module->data_->api;
    api.create = reinterpret_cast<decltype(api.create)>(library.resolve("maichat_codex_engine_create"));
    api.dispatch = reinterpret_cast<decltype(api.dispatch)>(library.resolve("maichat_codex_engine_dispatch"));
    api.destroy = reinterpret_cast<decltype(api.destroy)>(library.resolve("maichat_codex_engine_destroy"));
    api.createRouted =
        reinterpret_cast<decltype(api.createRouted)>(library.resolve("maichat_codex_engine_create_routed"));
    if (!api.create || !api.dispatch || !api.destroy) {
        if (error) *error = QStringLiteral("codex_library_exports_missing");
        return {};
    }
    const auto capabilities = reinterpret_cast<std::uint64_t (*)()>(library.resolve("maichat_codex_capabilities"));
    if (capabilities) module->data_->capabilities = capabilities();
    // Publication transfers only after loader work is finished. Deferred Qt
    // deletion then belongs to the host loop, including abandoned load results.
    library.moveToThread(hostThread);
    return module;
}

namespace {
class ShutdownQueue final : public QObject {
public:
    struct Pending {
        std::function<bool()> poll;
        std::function<void()> done;
    };
    explicit ShutdownQueue(QObject* parent) : QObject(parent) {
        timer_.setInterval(40);
        connect(&timer_, &QTimer::timeout, this, [this] { drain(); });
    }
    ~ShutdownQueue() override {
        // Only process teardown reaches this fallback. An incomplete native
        // shutdown is never treated as success or allowed to free its contexts.
        for (auto& job : jobs_)
            if (!job.poll()) resident().push_back(std::move(job));
    }
    void add(Pending job) {
        jobs_.push_back(std::move(job));
        timer_.start();
    }
    static void retain(Pending job) {
        resident().push_back(std::move(job));
    }
    std::size_t size() const {
        return jobs_.size();
    }

private:
    static std::vector<Pending>& resident() {
        static auto* pending = new std::vector<Pending>;
        return *pending;  // Process lifetime: a hung third-party runtime cannot cause UAF on exit.
    }
    void drain() {
        auto current = std::move(jobs_);
        jobs_.clear();
        for (auto& job : current) {
            if (job.poll()) {
                if (job.done) job.done();
            } else
                jobs_.push_back(std::move(job));
        }
        if (jobs_.empty()) timer_.stop();
    }
    QTimer timer_;
    std::vector<Pending> jobs_;
};
QPointer<ShutdownQueue> shutdownQueue;
ShutdownQueue* queue() {
    if (!shutdownQueue && QCoreApplication::instance()) shutdownQueue = new ShutdownQueue(QCoreApplication::instance());
    return shutdownQueue;
}
}  // namespace

struct DesktopCodexRuntime::State {
    // Only delivery scheduling touches Qt. Engine ownership, credentials and
    // ordered delivery are shared with non-Qt hosts in CodexAgent/cpp.
    struct Context {
        std::mutex mutex;
        DesktopCodexRuntime* owner = nullptr;
    };
    std::shared_ptr<Context> context = std::make_shared<Context>();
    std::shared_ptr<codex_agent::Runtime> runtime;
};

struct DesktopCodexFrame::Data {
    explicit Data(QByteArray value) : raw(std::move(value)) {}
    QByteArray raw;
    QJsonObject metadata;
    std::once_flag decoded, projected;
    std::vector<MaiConversationEvent> events;
};
DesktopCodexFrame::DesktopCodexFrame(QByteArray bytes) : data_(std::make_shared<Data>(std::move(bytes))) {}
qsizetype DesktopCodexFrame::size() const { return data_->raw.size(); }
QJsonObject DesktopCodexFrame::envelope() const {
    std::call_once(data_->decoded,[this] { data_->metadata=QJsonDocument::fromJson(data_->raw).object(); });
    return data_->metadata;
}
std::vector<MaiConversationEvent> DesktopCodexFrame::project(const MaiConversationScope& scope) const {
    // Inspect the thread before entering call_once. An unrelated view must
    // never consume the projection for a background owner's subscription.
    if (scope.identity.backendId!="codex" || scope.identity.conversationId.empty() ||
        envelope()["thread_id"].toString().toStdString()!=scope.identity.conversationId) return {};
    std::call_once(data_->projected,[this,&scope] {
        data_->events=maiProjectCodexConversationEvent(scope,
            std::string_view(data_->raw.constData(),std::size_t(data_->raw.size())));
    });
    auto result=data_->events;
    for (auto& event:result) {
        if (event.scope.identity.accountId!=scope.identity.accountId) return {};
        event.scope=scope;
    }
    return result;
}

DesktopCodexRuntime::DesktopCodexRuntime(std::shared_ptr<DesktopCodexModule> module, QObject* parent)
    : QObject(parent), state_(std::make_shared<State>()) {
    Q_ASSERT(QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread());
    state_->context->owner = this;
    connect(this, &DesktopCodexRuntime::eventReady, this, [this](const QByteArray& bytes) {
        emit conversationFrame(DesktopCodexFrame(bytes));
    });
    if (module) {
        const auto context = state_->context;
        state_->runtime =
            std::make_shared<codex_agent::Runtime>(module->api(), module, module->capabilities(), [context] {
                std::lock_guard<std::mutex> lock(context->mutex);
                if (auto* owner = context->owner)
                    QMetaObject::invokeMethod(owner, [owner] { owner->receive(); }, Qt::QueuedConnection);
            });
    }
}
DesktopCodexRuntime::~DesktopCodexRuntime() {
    retire(false);
}

bool DesktopCodexRuntime::start(QJsonObject options, std::shared_ptr<MaiCodexCredentialBridge> credentials) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->runtime || closing_) return false;
    const auto bytes = QJsonDocument(options).toJson(QJsonDocument::Compact);
    if (!state_->runtime->start(std::string_view(bytes.constData(), std::size_t(bytes.size())),
                                std::move(credentials))) {
        emit errorCode(QStringLiteral("codex_engine_create_rejected"));
        return false;
    }
    return true;
}

bool DesktopCodexRuntime::startRouted(QJsonObject options, CredentialRoutes credentials) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->runtime || closing_) return false;
    const auto bytes = QJsonDocument(options).toJson(QJsonDocument::Compact);
    if (!state_->runtime->startRouted(std::string_view(bytes.constData(), std::size_t(bytes.size())),
                                      std::move(credentials))) {
        emit errorCode(QStringLiteral("codex_routed_create_rejected"));
        return false;
    }
    return true;
}
bool DesktopCodexRuntime::supportsModelConfiguration() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supportsModelConfiguration();
}
bool DesktopCodexRuntime::supportsHistory() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(4);
}
bool DesktopCodexRuntime::supportsQuestions() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(16);
}
bool DesktopCodexRuntime::supportsLiveSnapshot() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(64);
}
bool DesktopCodexRuntime::supportsToolFields() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(32);
}
bool DesktopCodexRuntime::supportsSessionSync() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(1024);
}
// Older ABI3 modules can answer prompts without supporting session settings.
bool DesktopCodexRuntime::supportsPermissionSettings() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(512);
}
bool DesktopCodexRuntime::supportsApprovals() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(8);
}

bool DesktopCodexRuntime::sendInput(const QString& thread, const QString& request, const MaiConversationSend& input,
                                   Admission admission, const QString& expectedTurn, const QStringList& resolvedImages) {
    // Keep the host's atomic idle/turn checks. Transport metadata is not a
    // source of executable flags or file paths.
    if (thread.isEmpty() || request.isEmpty() || !input.attachmentIds.empty() || !input.quotedMessageId.empty() ||
        (admission == Admission::IdleOnly && !expectedTurn.isEmpty())) return false;
    QJsonObject command{{"command", "send"}, {"request_id", request}, {"thread_id", thread},
                        {"text", QString::fromStdString(input.text)}};
    if (admission == Admission::IdleOnly) command.insert("idle_only", true);
    if (!expectedTurn.isEmpty()) command.insert("expected_turn_id", expectedTurn);
    if (!resolvedImages.isEmpty()) command.insert("images", QJsonArray::fromStringList(resolvedImages));
    return dispatch(command);
}

bool DesktopCodexRuntime::dispatch(const QJsonObject& command) {
    return submit(command) == 0;
}
bool DesktopCodexRuntime::supportsHostTools() const {
    return state_ && !closing_ && state_->runtime && state_->runtime->supports(256);
}
int DesktopCodexRuntime::submit(const QJsonObject& command) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->runtime || closing_) return 1;
    const auto bytes = QJsonDocument(command).toJson(QJsonDocument::Compact);
    const auto operation = command.value("command").toString();
    const auto kind = operation == "interrupt"            ? codex_agent::Runtime::DispatchKind::Interrupt
                      : operation == "complete_host_tool" ? codex_agent::Runtime::DispatchKind::ToolResult
                                                          : codex_agent::Runtime::DispatchKind::Command;
    // An observer may retire this QObject during the synchronous Stop signal.
    // Keep the portable owner local; its closing gate then rejects new work.
    const auto runtime = state_->runtime;
    // Conditional remote Stop must pass Core's turn check before any host
    // job is cancelled. Successful native cancellation closes its live waiter.
    if (operation == "interrupt" && !command.contains("expected_turn_id")) emit aboutToInterrupt(command.value("thread_id").toString());
    return runtime->submitJson(std::string_view(bytes.constData(), std::size_t(bytes.size())), kind);
}

void DesktopCodexRuntime::receive() {
    if (closing_ || !state_ || !state_->runtime) return;
    const auto batch = state_->runtime->takeEvents();
    if (batch.overflow) {
        qWarning("[codex] native callback data lost");
        emit errorCode(QStringLiteral("codex_callback_data_lost"));
        return;
    }
    const QPointer<DesktopCodexRuntime> owner(this);
    for (const auto& bytes : batch.json) {
        emit eventReady(QByteArray::fromStdString(bytes));
        // A consumer may close or delete the runtime inside its signal handler.
        // Do not continue a copied batch into another owner or activation.
        if (!owner || owner->closing_) return;
    }
}
void DesktopCodexRuntime::close() {
    retire(true);
}
void DesktopCodexRuntime::retire(bool notify) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (closing_) return;
    closing_ = true;
    const auto state = std::exchange(state_, {});
    if (!state) return;
    {
        std::lock_guard<std::mutex> lock(state->context->mutex);
        state->context->owner = nullptr;
    }
    if (!state->runtime) return;
    state->runtime->beginShutdown();
    if (state->runtime->pollShutdown()) {
        if (notify) QTimer::singleShot(0, this, [this] { emit closed(); });
        return;
    }
    const QPointer<DesktopCodexRuntime> owner(this);
    ShutdownQueue::Pending pending{[runtime = state->runtime] { return runtime->pollShutdown(); },
                                   [owner, notify] {
                                       if (owner && notify) emit owner->closed();
                                   }};
    if (auto* reaper = queue())
        reaper->add(std::move(pending));
    else
        ShutdownQueue::retain(std::move(pending));
}
std::size_t DesktopCodexRuntime::pendingShutdownCount() {
    return shutdownQueue ? shutdownQueue->size() : 0;
}
