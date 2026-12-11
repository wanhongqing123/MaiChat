#include "agent/DesktopCodexRuntime.h"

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
    struct Context {
        std::mutex mutex;
        DesktopCodexRuntime* owner = nullptr;
        std::weak_ptr<State> lifetime;
        std::size_t queuedBytes = 0;
        unsigned queuedCount = 0;
        bool overloaded = false;
    } context;
    std::shared_ptr<DesktopCodexModule> module;
    std::shared_ptr<MaiCodexCredentialBridge> credentials;
    CredentialRoutes credentialRoutes;  // Immutable after create, retained through successful destroy.
    std::uint64_t handle = 0;
};

DesktopCodexRuntime::DesktopCodexRuntime(std::shared_ptr<DesktopCodexModule> module, QObject* parent)
    : QObject(parent), state_(std::make_shared<State>()) {
    Q_ASSERT(QCoreApplication::instance() && QThread::currentThread() == QCoreApplication::instance()->thread());
    state_->module = std::move(module);
    state_->context.owner = this;
    state_->context.lifetime = state_;
}
DesktopCodexRuntime::~DesktopCodexRuntime() {
    retire(false);
}

bool DesktopCodexRuntime::start(QJsonObject options, std::shared_ptr<MaiCodexCredentialBridge> credentials) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->module || !credentials || state_->handle || closing_) return false;
    state_->credentials = std::move(credentials);
    const auto bytes = QJsonDocument(options).toJson(QJsonDocument::Compact);
    const auto status = state_->module->api().create(
        reinterpret_cast<const std::uint8_t*>(bytes.constData()), std::size_t(bytes.size()), nativeEvent,
        &state_->context, MaiCodexCredentialBridge::nativeCallback(), state_->credentials.get(), &state_->handle);
    if (status != 0) {
        emit errorCode(QStringLiteral("codex_engine_create_rejected"));
        return false;
    }
    return true;
}

bool DesktopCodexRuntime::startRouted(QJsonObject options, CredentialRoutes credentials) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->module || state_->handle || closing_ || credentials.empty() ||
        !state_->module->api().createRouted || !(state_->module->capabilities() & 128))
        return false;
    for (const auto& route : credentials)
        if (route.first.empty() || !route.second) return false;
    state_->credentialRoutes = std::move(credentials);
    const auto bytes = QJsonDocument(options).toJson(QJsonDocument::Compact);
    const auto result = state_->module->api().createRouted(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                                           std::size_t(bytes.size()), nativeEvent, &state_->context,
                                                           routedCredential, state_.get(), &state_->handle);
    if (result != 0) {
        emit errorCode(QStringLiteral("codex_routed_create_rejected"));
        return false;
    }
    return true;
}
bool DesktopCodexRuntime::supportsModelConfiguration() const {
    return state_ && !closing_ && !state_->credentialRoutes.empty() && state_->module &&
           (state_->module->capabilities() & 128) && state_->module->api().createRouted;
}
std::int32_t DesktopCodexRuntime::routedCredential(std::uint64_t generation, const std::uint8_t* name,
                                                   std::size_t length, std::uint32_t refresh, std::uint8_t* output,
                                                   std::size_t capacity, std::size_t* written, void* context) noexcept {
    try {
        if (!context || !name || !length || length > 128 || !output || !written) return 2;
        const auto* state = static_cast<const State*>(context);
        const std::string binding(reinterpret_cast<const char*>(name), length);
        const auto route = state->credentialRoutes.find(binding);
        if (route == state->credentialRoutes.end() || !route->second) return 2;
        return route->second->provide(generation, refresh, output, capacity, written);
    } catch (...) {
        return 2;
    }
}

bool DesktopCodexRuntime::supportsHistory() const {
    return state_ && state_->module && (state_->module->capabilities() & 4) != 0 && !closing_;
}

bool DesktopCodexRuntime::supportsQuestions() const {
    return state_ && state_->module && (state_->module->capabilities() & 16) != 0 && !closing_;
}
bool DesktopCodexRuntime::supportsLiveSnapshot() const {
    return state_ && state_->module && (state_->module->capabilities() & 64) != 0 && !closing_;
}
bool DesktopCodexRuntime::supportsToolFields() const {
    return state_ && state_->module && (state_->module->capabilities() & 32) != 0 && !closing_;
}
bool DesktopCodexRuntime::supportsApprovals() const {
    return state_ && state_->module && (state_->module->capabilities() & 8) != 0 && !closing_;
}

bool DesktopCodexRuntime::dispatch(const QJsonObject& command) {
    Q_ASSERT(thread() == QThread::currentThread());
    if (!state_ || !state_->handle || closing_) return false;
    {
        std::lock_guard<std::mutex> lock(state_->context.mutex);
        // Cancellation cannot depend on transcript delivery keeping up. Native
        // still validates the owned thread; all new work remains blocked.
        if (state_->context.overloaded && command.value("command").toString() != "interrupt") return false;
    }
    const auto bytes = QJsonDocument(command).toJson(QJsonDocument::Compact);
    return state_->module->api().dispatch(state_->handle, reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                                          std::size_t(bytes.size())) == 0;
}

void DesktopCodexRuntime::nativeEvent(const std::uint8_t* bytes, std::size_t length, void* context) noexcept {
    if (!context || !bytes || length > 8 * 1024 * 1024) return;
    try {
        auto& target = *static_cast<State::Context*>(context);
        auto state = target.lifetime.lock();
        if (!state) return;
        struct Delivery {
            std::shared_ptr<State> state;
            std::size_t length = 0;
            bool reserved = false;
            ~Delivery() {
                if (!reserved) return;
                std::lock_guard<std::mutex> lock(state->context.mutex);
                state->context.queuedBytes -= length;
                --state->context.queuedCount;
            }
        };
        auto delivery = std::make_shared<Delivery>();
        delivery->state = state;
        delivery->length = length;
        {
            std::lock_guard<std::mutex> lock(target.mutex);
            if (!target.owner || target.overloaded) return;
            if (target.queuedCount >= 128 || length > 8 * 1024 * 1024 - target.queuedBytes) {
                // A dropped delta requires resynchronization. Do not keep an
                // unbounded Qt event queue or continue a corrupted transcript.
                target.overloaded = true;
                auto* owner = target.owner;
                QMetaObject::invokeMethod(
                    owner, [owner] { emit owner->errorCode(QStringLiteral("codex_delivery_budget_exceeded")); },
                    Qt::QueuedConnection);
                return;
            }
            target.queuedBytes += length;
            ++target.queuedCount;
            delivery->reserved = true;
        }
        QByteArray copy(reinterpret_cast<const char*>(bytes), qsizetype(length));
        std::lock_guard<std::mutex> lock(target.mutex);
        auto* owner = target.owner;
        if (!owner || target.overloaded) return;
        QMetaObject::invokeMethod(
            owner,
            [owner, copy = std::move(copy), delivery]() mutable {
                bool overloaded;
                {
                    std::lock_guard<std::mutex> lock(delivery->state->context.mutex);
                    overloaded = delivery->state->context.overloaded;
                }
                if (!overloaded) owner->receive(std::move(copy));
            },
            Qt::QueuedConnection);
    } catch (...) {
        // No exception may cross the native callback ABI. No payload is logged.
    }
}
void DesktopCodexRuntime::receive(QByteArray bytes) {
    if (!closing_) emit eventReady(bytes);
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
        std::lock_guard<std::mutex> lock(state->context.mutex);
        state->context.owner = nullptr;
    }
    if (state->credentials) state->credentials->cancel();
    for (const auto& route : state->credentialRoutes)
        if (route.second) route.second->cancel();
    if (!state->handle) {
        if (notify) QTimer::singleShot(0, this, [this] { emit closed(); });
        return;
    }
    const QPointer<DesktopCodexRuntime> owner(this);
    ShutdownQueue::Pending pending{[state] {
                                       const auto result = state->module->api().destroy(state->handle, 0);
                                       if (result == 0 || result == 1) {
                                           state->handle = 0;
                                           return true;
                                       }
                                       return false;
                                   },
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
