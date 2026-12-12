#include "MaiMobileCodex.h"
#include "MaiMobileCodexProjection.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <dlfcn.h>
#include <json.hpp>

#include "CodexAgent/Runtime.h"
#include "MaiMobileToolHostState.h"
#include "MaiThread.h"
#include "MaiCloudModelCatalog.h"

namespace {
using Json = nlohmann::json;

char* owned(const Json& value) {
    const auto text = value.dump();
    auto* bytes = static_cast<char*>(std::malloc(text.size() + 1));
    if (bytes) std::memcpy(bytes, text.c_str(), text.size() + 1);
    return bytes;
}
Json failed(const char* code) {
    return {{"ok", false}, {"errorCode", code}};
}

struct ToolCall {
    std::string id, thread;
    std::shared_ptr<std::atomic<bool>> canceled;
    std::thread worker;
    std::atomic<bool> finished{false};
    Json result;
};
struct Result {
    std::string thread;
    std::shared_ptr<std::atomic<bool>> canceled;
    std::string bytes;
    unsigned attempts = 0;
};

// One existing native library per process. It is deliberately not unloaded:
// code pointers may remain borrowed until the original runtime retires.
struct Module {
    void* library = nullptr;
    codex_agent::NativeApi api;
    std::uint64_t capabilities = 0;
};
std::shared_ptr<Module> load(const std::string& path) {
    if (path.empty() || path.front() != '/') return {};
    auto module = std::make_shared<Module>();
    module->library = dlopen(path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!module->library) return {};
    const auto symbol = [&](const char* name) { return dlsym(module->library, name); };
    const auto version = reinterpret_cast<std::uint32_t (*)()>(symbol("maichat_codex_abi_version"));
    const auto capabilities = reinterpret_cast<std::uint64_t (*)()>(symbol("maichat_codex_capabilities"));
    module->api.create = reinterpret_cast<decltype(module->api.create)>(symbol("maichat_codex_engine_create"));
    module->api.createRouted =
        reinterpret_cast<decltype(module->api.createRouted)>(symbol("maichat_codex_engine_create_routed"));
    module->api.dispatch = reinterpret_cast<decltype(module->api.dispatch)>(symbol("maichat_codex_engine_dispatch"));
    module->api.destroy = reinterpret_cast<decltype(module->api.destroy)>(symbol("maichat_codex_engine_destroy"));
    if (!version || version() != 3 || !capabilities || !module->api.createRouted || !module->api.dispatch ||
        !module->api.destroy)
        return {};
    module->capabilities = capabilities();
    if (!(module->capabilities & 256)) return {};
    return module;
}

class MobileCodex {
public:
    MobileCodex(std::shared_ptr<MaiMobileToolHostState> host, std::string path, void* context,
                maichat_codex_routed_credential_callback resolver)
        : mHost(std::move(host)), mPath(std::move(path)), mCredentialContext(context), mResolver(resolver) {
        mThread = std::thread([this] { run(); });
    }
    ~MobileCodex() {
        if (mThread.joinable()) mThread.join();
    }
    Json request(const char* bytes) {
        if (!bytes || std::strlen(bytes) > 65536) return failed("invalid_input");
        Json command = Json::parse(bytes, nullptr, false);
        if (!command.is_object() || !command.value("command", Json{}).is_string()) return failed("invalid_input");
        if (command["command"] == "interrupt") cancel(command.value("thread_id", ""));
        std::lock_guard<std::mutex> lock(mMutex);
        if (mClosing.load() || !mHost->service->isActive()) return failed("canceled");
        if (mCommands.size() >= 64) return failed("busy");
        mCommands.push_back(std::move(command));
        signal();
        return {{"ok", true}, {"queued", true}};
    }
    Json poll() {
        std::lock_guard<std::mutex> lock(mMutex);
        if (mOverflow) return failed("source_resync_required");
        Json events = Json::array();
        for (auto& event : mEvents) events.push_back(std::move(event));
        mEvents.clear();
        mEventBytes = 0;
        return {{"ok", true}, {"events", std::move(events)}};
    }
    void revoke() {
        mClosing.store(true);
        cancel({});
        signal();
    }
    bool finish(std::uint32_t wait) {
        revoke();
        std::unique_lock<std::mutex> lock(mMutex);
        if (wait) mWake.wait_for(lock, std::chrono::milliseconds(wait), [this] { return mDone.load(); });
        return mDone.load();
    }

private:
    void signal() {
        mWorkPending.store(true);
        mWake.notify_all();
    }
    void cancel(const std::string& thread) {
        std::lock_guard<std::mutex> lock(mMutex);
        for (const auto& call : mCalls)
            if (thread.empty() || call->thread == thread) call->canceled->store(true);
        for (const auto& result : mResults)
            if (thread.empty() || result.thread == thread) result.canceled->store(true);
    }
    void publish(Json event) {
        const auto thread = event.value("thread_id", "");
        if (!thread.empty() && !mAccount.empty() && mGeneration) {
            event["display"] = Json::parse(maiMobileCodexDisplayEvents(mAccount, mGeneration, thread, event.dump()));
            const auto kind = event.value("kind", "");
            if (kind == "core_event" || kind == "history_page" || kind == "live_snapshot") event.erase("payload");
        }
        const auto size = event.dump().size();
        std::lock_guard<std::mutex> lock(mMutex);
        if (mOverflow || mClosing.load()) return;
        if (mEvents.size() >= 128 || size > 8 * 1024 * 1024 - mEventBytes) {
            mEvents.clear();
            mEventBytes = 0;
            mOverflow = true;
            for (const auto& call : mCalls) call->canceled->store(true);
            return;
        }
        mEventBytes += size;
        mEvents.push_back(std::move(event));
    }
    void error(const Json& command, const char* code) {
        publish({{"kind", "adapter_error"},
                 {"request_id", command.value("request_id", "")},
                 {"thread_id", command.value("thread_id", "")},
                 {"payload", code}});
    }
    bool configure(const Json& command) {
        if (mRuntime || !mHost->service->isActive() || !command.contains("options") || !command["options"].is_object())
            return false;
        auto module = load(mPath);
        if (!module) return false;
        auto options = command["options"];
        mAccount = command.value("account_id", "");
        mGeneration = options.value("account_generation", std::uint64_t(0));
        if (mAccount.empty() || !mGeneration) return false;
        mWorkspace = options.value("workspace", "");
        mModel = options.value("model", Json::object()).value("id", "");
        Json tools = Json::array();
        for (const auto& spec : mHost->service->codexSpecs()) {
            auto schema = Json::parse(spec.tool.parametersJson, nullptr, false);
            if (!schema.is_object()) return false;
            tools.push_back({{"name", spec.tool.name},
                             {"description", spec.tool.description},
                             {"input_schema", std::move(schema)},
                             {"requires_approval", spec.requiresApproval}});
        }
        if (tools.size() != 14) return false;
        options["host_tools"] = std::move(tools);
        mRuntime =
            std::make_unique<codex_agent::Runtime>(module->api, module, module->capabilities, [this] { signal(); });
        return mRuntime->startRouted(
            options.dump(),
            [this](std::uint64_t generation, std::string_view binding, std::uint32_t refresh, std::uint8_t* output,
                   std::size_t capacity, std::size_t* written) {
                if (written) *written = 0;
                if (mClosing.load() || !mHost->service->isActive()) return std::int32_t(2);
                return mResolver(generation, reinterpret_cast<const std::uint8_t*>(binding.data()), binding.size(),
                                 refresh, output, capacity, written, mCredentialContext);
            },
            [] {});
    }
    void startTool(const Json& event) {
        const auto& request = event.at("payload");
        const auto id = request.value("id", "");
        const auto thread = event.value("thread_id", "");
        if (id.empty() || thread.empty() || !request.value("arguments", Json{}).is_object()) return;
        auto call = std::make_shared<ToolCall>();
        call->id = id;
        call->thread = thread;
        call->canceled = mHost->service->createCancellation();
        {
            std::lock_guard<std::mutex> lock(mMutex);
            if (mCalls.size() >= 8 || mClosing.load()) {
                if (mResults.size() >= 64) {
                    mOverflow = true;
                    return;
                }
                mResults.push_back({thread, call->canceled,
                                    Json{{"command", "complete_host_tool"},
                                         {"request_id", id},
                                         {"thread_id", thread},
                                         {"tool_id", id},
                                         {"output", "Host tool worker budget exceeded; no tool was started."},
                                         {"success", false}}
                                        .dump()});
                return;
            }
            mCalls.push_back(call);
        }
        MaiToolContext context;
        context.root = mWorkspace;
        context.model = mModel;
        context.sessionId = thread;
        context.turnId = request.value("turn_id", "");
        context.callId = request.value("call_id", "");
        context.partId = context.callId;
        context.messageId = context.callId;
        context.cancel = call->canceled.get();
        const auto name = request.value("tool", "");
        const auto args = request["arguments"].dump();
        const bool approved = request.value("approval_granted", false);
        auto host = mHost;
        try {
            call->worker = std::thread([this, host, call, context, name, args, approved] {
                MaiThread::setCurrentName("codex-host-tool");
                try {
                    const auto result =
                        host->service->executeCodex(name, args, context, [approved] { return approved; });
                    const auto& raw = result.hasError() ? result.error().message() : result.output();
                    std::string output = raw;
                    if (raw.size() > 32768) {
                        std::size_t end = 8192;
                        while (end && (static_cast<unsigned char>(raw[end]) & 0xc0) == 0x80) --end;
                        output = Json{{"output_truncated", true},
                                      {"original_bytes", raw.size()},
                                      {"result_prefix", raw.substr(0, end)},
                                      {"notice",
                                       "Output truncated. Query fewer records; do not repeat a write just to obtain "
                                       "its output."}}
                                     .dump();
                    }
                    call->result = {{"command", "complete_host_tool"}, {"request_id", call->id},
                                    {"thread_id", call->thread},       {"tool_id", call->id},
                                    {"success", !result.hasError()},   {"output", std::move(output)}};
                } catch (...) {
                    // Exceptions cannot unwind a platform worker or strand an
                    // unjoinable entry during account shutdown. No tool is retried.
                    try {
                        call->result = {{"command", "complete_host_tool"},
                                        {"request_id", call->id},
                                        {"thread_id", call->thread},
                                        {"tool_id", call->id},
                                        {"success", false},
                                        {"output", "Host execution failed; inspect state before repeating any write."}};
                    } catch (...) {
                        call->canceled->store(true);
                        mClosing.store(true);
                    }
                }
                call->finished.store(true);
                signal();
            });
        } catch (...) {
            call->canceled->store(true);
            call->finished.store(true);
            signal();
            throw;
        }
    }
    void collect() {
        std::vector<std::shared_ptr<ToolCall>> finished;
        {
            std::lock_guard<std::mutex> lock(mMutex);
            for (auto it = mCalls.begin(); it != mCalls.end();) {
                if ((*it)->finished.load()) {
                    finished.push_back(*it);
                    it = mCalls.erase(it);
                } else
                    ++it;
            }
        }
        for (const auto& call : finished) {
            if (call->worker.joinable()) call->worker.join();
            if (!call->canceled->load() && !mClosing.load()) {
                std::lock_guard<std::mutex> lock(mMutex);
                if (mResults.size() < 64)
                    mResults.push_back({call->thread, call->canceled, call->result.dump()});
                else
                    mOverflow = true;
            }
        }
        std::lock_guard<std::mutex> lock(mMutex);
        for (auto it = mResults.begin(); it != mResults.end();) {
            if (it->canceled->load() || mClosing.load() || !mHost->service->isActive()) {
                it = mResults.erase(it);
                continue;
            }
            const auto status = mRuntime->submitJson(it->bytes, codex_agent::Runtime::DispatchKind::ToolResult);
            if (status == 2 && it->attempts++ < 1500)
                ++it;
            else
                it = mResults.erase(it);
        }
    }
    void run() {
        MaiThread::setCurrentName("mobile-codex");
        try {
            while (!mClosing.load()) {
                mWorkPending.store(false);
                std::deque<Json> commands;
                {
                    std::lock_guard<std::mutex> lock(mMutex);
                    commands.swap(mCommands);
                }
                for (const auto& command : commands) {
                    if (command["command"] == "configure") {
                        if (!configure(command)) error(command, "configure_failed");
                    } else if (!mRuntime || !mRuntime->dispatchJson(command.dump(),
                                                                    command["command"] == "interrupt"
                                                                        ? codex_agent::Runtime::DispatchKind::Interrupt
                                                                        : codex_agent::Runtime::DispatchKind::Command))
                        error(command, "command_not_queued");
                }
                if (mRuntime) {
                    const auto batch = mRuntime->takeEvents();
                    if (batch.overflow) {
                        std::lock_guard<std::mutex> lock(mMutex);
                        mOverflow = true;
                    }
                    for (const auto& bytes : batch.json) {
                        auto event = Json::parse(bytes, nullptr, false);
                        if (!event.is_object()) continue;
                        const auto kind = event.value("kind", "");
                        if (kind == "host_tool_request")
                            startTool(event);
                        else if (kind == "host_tool_closed") {
                            const auto id = event.value("payload", "");
                            std::lock_guard<std::mutex> lock(mMutex);
                            for (const auto& call : mCalls)
                                if (call->id == id) call->canceled->store(true);
                        } else
                            publish(std::move(event));
                    }
                    collect();
                }
                std::unique_lock<std::mutex> lock(mMutex);
                if (mResults.empty())
                    mWake.wait(lock, [this] { return mClosing.load() || mWorkPending.load(); });
                else
                    mWake.wait_for(lock, std::chrono::milliseconds(20),
                                   [this] { return mClosing.load() || mWorkPending.load(); });
            }
        } catch (...) {
            publish({{"kind", "adapter_error"}, {"payload", "native_host_failed"}});
        }
        mClosing.store(true);
        cancel({});
        if (mRuntime) {
            mRuntime->beginShutdown();
            while (!mRuntime->pollShutdown()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        for (;;) {
            collect();
            {
                std::lock_guard<std::mutex> lock(mMutex);
                if (mCalls.empty()) break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        mRuntime.reset();
        mDone.store(true);
        mWake.notify_all();
    }
    std::shared_ptr<MaiMobileToolHostState> mHost;
    std::string mPath, mWorkspace, mModel, mAccount;
    std::uint64_t mGeneration = 0;
    void* mCredentialContext;
    maichat_codex_routed_credential_callback mResolver;
    std::mutex mMutex;
    std::condition_variable mWake;
    std::deque<Json> mCommands;
    std::vector<Json> mEvents;
    std::vector<std::shared_ptr<ToolCall>> mCalls;
    std::deque<Result> mResults;
    std::size_t mEventBytes = 0;
    bool mOverflow = false;
    std::atomic<bool> mClosing{false}, mDone{false}, mWorkPending{false};
    std::unique_ptr<codex_agent::Runtime> mRuntime;
    std::thread mThread;
};
}  // namespace

extern "C" void* maiMobileCodexCreate(void* host, const char* path, void* context,
                                      maichat_codex_routed_credential_callback resolver) {
    try {
        auto state = maiMobileToolHostState(host);
        if (!state || !state->service->isActive() || !path || !resolver) return nullptr;
        return new MobileCodex(std::move(state), path, context, resolver);
    } catch (...) {
        return nullptr;
    }
}
extern "C" char* maiMobileCodexRequest(void* handle, const char* request) {
    try {
        return owned(handle ? static_cast<MobileCodex*>(handle)->request(request) : failed("invalid_handle"));
    } catch (...) {
        return owned(failed("invalid_input"));
    }
}
extern "C" char* maiMobileCodexPoll(void* handle) {
    try {
        return owned(handle ? static_cast<MobileCodex*>(handle)->poll() : failed("invalid_handle"));
    } catch (...) {
        return owned(failed("internal"));
    }
}
extern "C" void maiMobileCodexFree(char* value) {
    std::free(value);
}
extern "C" char* maiMobileCodexModelCatalog(void) {
    try {
        Json choices = Json::array();
        for (const auto& id :
             {"deepseek-flash", "deepseek-v4-pro", "glm-5.4", "glm-5.3-flash", "anthropic/claude-fable-5.2",
              "anthropic/claude-opus-5.5", "particle-ai/particle-1:free", "gpt-6.1-sol"}) {
            const auto info = maiCloudModelInfo(id);
            if (!info || info->wire != MaiWireApi::Responses) continue;
            choices.push_back({{"id", info->model},
                               {"provider", info->provider},
                               {"context_window", info->contextLimits.contextWindowTokens},
                               {"supports_images", info->supportsImages},
                               {"reasoning_efforts", maiReasoningEffortsForModel(info->model)}});
        }
        return owned({{"ok", true}, {"models", std::move(choices)}});
    } catch (...) {
        return owned(failed("internal"));
    }
}
extern "C" void maiMobileCodexRevoke(void* handle) {
    if (handle) static_cast<MobileCodex*>(handle)->revoke();
}
extern "C" int maiMobileCodexDestroy(void* handle, std::uint32_t wait) {
    if (!handle) return 0;
    if (wait > 30000) return 1;
    auto* owner = static_cast<MobileCodex*>(handle);
    if (!owner->finish(wait)) return 2;
    delete owner;
    return 0;
}
