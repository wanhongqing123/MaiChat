// 文件作用：组织 Agent 的公开操作、事件流和会话执行入口。
// 主要入口：submit、pollSpecialistTasks、forwardSpecialistReply；负责提交操作和恢复异步任务结果。
#include "MaiAgent.h"

#include "MaiCloudModelCatalog.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cctype>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <exception>
#include <mutex>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#include <json.hpp>
#include <openssl/evp.h>

#include "MaiFilePath.h"
#include "MaiFileSystem.h"
#include "MaiIdGenerator.h"
#include "MaiThread.h"
#include "MaiSkillInstallTool.h"
#include "MaiSkillTool.h"
#include "MaiToolSearchTool.h"

#include "MaiContextBuilder.h"
#include "MaiEventEmitter.h"
#include "MaiSessionTitler.h"
#include "MaiTurnRunner.h"

MaiSendPrompt::MaiSendPrompt(std::string sessionIdValue, std::string textValue)
    : sessionId(std::move(sessionIdValue)), text(std::move(textValue)) {}

MaiSendPrompt::MaiSendPrompt(std::string sessionIdValue, std::string textValue,
                             std::vector<MaiModelImage> imageValues)
    : sessionId(std::move(sessionIdValue)),
      text(std::move(textValue)),
      images(std::move(imageValues)) {}

MaiSendPrompt::MaiSendPrompt(std::string sessionIdValue, std::string textValue,
                             std::vector<MaiModelImage> imageValues,
                             std::vector<MaiVideoPart> videoValues)
    : sessionId(std::move(sessionIdValue)),
      text(std::move(textValue)),
      images(std::move(imageValues)),
      videos(std::move(videoValues)) {}

MaiSendPrompt::MaiSendPrompt(std::string sessionIdValue, std::string textValue,
                             std::vector<MaiModelImage> imageValues,
                             std::vector<MaiVideoPart> videoValues,
                             std::string quotedMessageIdValue)
    : sessionId(std::move(sessionIdValue)),
      text(std::move(textValue)),
      images(std::move(imageValues)),
      videos(std::move(videoValues)),
      quotedMessageId(std::move(quotedMessageIdValue)) {}

namespace {

struct SteeringReceipt {
    std::string sessionId;
    std::string turnId;
    std::string requestId;
    std::string fingerprint;
    std::string messageId;
};

// 一轮对话的在跑状态。输入闸门同时串行化补充落库、assistant 分段和收尾，
// 不能用 cancel 替代它，否则“补充当前任务”会打断正在执行的真实工具。
struct ActiveTurn {
    std::thread worker;
    std::atomic<bool> cancel{false};
    std::mutex startMutex;
    std::condition_variable startWake;
    bool ready = false;
    std::mutex steeringMutex;
    // 只属于当前同步模型请求；新输入只置此标志，不触及工具的任务取消。
    // 注册、撤销和置位均受 steeringMutex 保护，防止构造请求与接受输入之间漏唤醒。
    std::shared_ptr<std::atomic_bool> samplingCancel;
    std::string id;
    bool acceptingSteering = false;
    std::vector<std::string> pendingSteering;
    // 只统计尚未消费的显式 steering 图片；幂等重试不重复计数，消费后给下一组让出预算。
    std::size_t pendingSteeringImageCount = 0;
    std::vector<SteeringReceipt> steeringReceipts;

    void cancelTask() {
        cancel.store(true, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(steeringMutex);
        if (samplingCancel) samplingCancel->store(true, std::memory_order_relaxed);
    }

    void waitReady() {
        std::unique_lock<std::mutex> lock(startMutex);
        startWake.wait(lock, [this] { return ready; });
    }

    void signalReady() {
        {
            std::lock_guard<std::mutex> lock(startMutex);
            ready = true;
        }
        startWake.notify_one();
    }
};

std::string steeringFingerprint(const MaiSteerPrompt& prompt) {
    using Json = nlohmann::json;
    Json images = Json::array();
    Json videos = Json::array();
    for (const auto& image : prompt.images) images.push_back({image.path, image.mimeType});
    for (const auto& video : prompt.videos) videos.push_back({video.path, video.mimeType});
    return Json{{"text", prompt.text},
                {"images", images},
                {"videos", videos},
                {"quote", prompt.quotedMessageId},
                {"expected_directory", prompt.expectedDirectory}}
        .dump();
}

std::string inputFingerprint(const MaiMessage& message) {
    MaiSteerPrompt input;
    input.text = message.text();
    for (const auto& part : message.parts) {
        if (const auto* image = std::get_if<MaiImagePart>(&part.body))
            input.images.push_back({image->path, image->mimeType});
        else if (const auto* video = std::get_if<MaiVideoPart>(&part.body))
            input.videos.push_back(*video);
        else if (const auto* quote = std::get_if<MaiQuotePart>(&part.body))
            input.quotedMessageId = quote->messageId;
    }
    return steeringFingerprint(input);
}

MaiResult<std::string> skillContextDigest(const std::string& content) {
    std::array<unsigned char, 32> digest{};
    unsigned int length = 0;
    if (EVP_Digest(content.data(), content.size(), digest.data(), &length, EVP_sha256(), nullptr) !=
            1 ||
        length != digest.size())
        return {MaiErrorCode::Internal, "Cannot identify the skill context snapshot."};
    constexpr const char* digits = "0123456789abcdef";
    std::string fingerprint;
    for (const auto byte : digest) {
        fingerprint += digits[byte >> 4];
        fingerprint += digits[byte & 15];
    }
    return fingerprint;
}

MaiResult<std::string> skillInputContextKey(const std::string& messageId) {
    if (messageId.empty()) return {MaiErrorCode::InvalidInput, "A source input id is required."};
    const auto digest = skillContextDigest(messageId);
    if (!digest) return digest.error();
    return "skills.input.v1." + digest.value();
}

MaiResult<std::string> skillInputCatalogDigestKey(const std::string& messageId) {
    if (messageId.empty()) return {MaiErrorCode::InvalidInput, "A source input id is required."};
    const auto digest = skillContextDigest(messageId);
    if (!digest) return digest.error();
    return "skills.input.catalog.v1." + digest.value();
}

bool isSkillCatalogDigest(const std::string& digest) {
    return digest.size() == 64 &&
           std::all_of(digest.begin(), digest.end(), [](const unsigned char character) {
               return (character >= '0' && character <= '9') ||
                      (character >= 'a' && character <= 'f');
           });
}

MaiResult<std::string> skillScopeKey(const std::string& directory) {
    if (directory.empty()) return std::string{};
    const auto path = MaiFilePath::fromUtf8(directory);
    if (!path.isAbsolute())
        return {MaiErrorCode::InvalidInput, "The skill workspace must be an absolute directory."};
    const auto resolved = MaiFileSystem::resolve(path);
    if (resolved.isEmpty())
        return {MaiErrorCode::InvalidInput, "Cannot resolve the skill workspace scope."};
    return resolved.toGenericUtf8();
}

constexpr const char* kInterruptedToolError =
    "The app stopped before a final tool result was recorded. The operation may have already "
    "produced effects. Inspect its current state or query the existing task before considering "
    "another attempt; do not blindly repeat the operation.";

const char* specialistStatusName(MaiSpecialistTaskStatus status) {
    switch (status) {
        case MaiSpecialistTaskStatus::Submitted: return "submitted";
        case MaiSpecialistTaskStatus::Running: return "running";
        case MaiSpecialistTaskStatus::NeedsInput: return "needs_input";
        case MaiSpecialistTaskStatus::Succeeded: return "succeeded";
        case MaiSpecialistTaskStatus::Failed: return "failed";
        case MaiSpecialistTaskStatus::Canceled: return "canceled";
    }
    return "unknown";
}

std::string jsonText(const nlohmann::json& value, const char* field) {
    return value.is_object() && value.contains(field) && value[field].is_string()
               ? value[field].get<std::string>()
               : std::string{};
}

std::string quotedPreview(const MaiMessage& message) {
    std::string preview = message.text();
    if (preview.empty()) {
        for (const MaiMessagePart& part : message.parts) {
            if (std::holds_alternative<MaiImagePart>(part.body)) return "Image message";
            if (std::holds_alternative<MaiVideoPart>(part.body)) return "Video message";
            if (const auto* tool = std::get_if<MaiToolPart>(&part.body)) {
                if (tool->tool == "agent_send_media" && tool->state == MaiToolState::Completed)
                    return "Media message";
            }
        }
        return "Message";
    }
    std::replace_if(
        preview.begin(), preview.end(), [](unsigned char byte) { return byte < 0x20; }, ' ');
    if (preview.size() > 160) {
        std::size_t length = 160;
        while (length > 0 && (static_cast<unsigned char>(preview[length]) & 0xc0) == 0x80) --length;
        preview.resize(length);
        preview += "...";
    }
    return preview;
}

std::string specialistFailureNotice(const MaiSpecialistTask& task) {
    std::string reason = task.errorText.empty() ? "The provider gave no reason." : task.errorText;
    const bool statusUnavailable = reason.rfind("Status check failed: ", 0) == 0;
    const bool outputUnavailable = reason.rfind("Output delivery failed: ", 0) == 0;
    if (statusUnavailable) reason.erase(0, std::string("Status check failed: ").size());
    if (outputUnavailable) reason.erase(0, std::string("Output delivery failed: ").size());
    std::replace_if(
        reason.begin(), reason.end(), [](unsigned char byte) { return byte < 0x20; }, ' ');
    if (reason.size() > 500) {
        std::size_t length = 500;
        while (length > 0 && (static_cast<unsigned char>(reason[length]) & 0xc0) == 0x80) --length;
        reason.resize(length);
        reason += "...";
    }
    const bool image = task.specialistName.find("image") != std::string::npos;
    const char* prefix =
        statusUnavailable
            ? (image ? "Image task status unavailable. " : "Video task status unavailable. ")
        : outputUnavailable ? (image ? "Image output unavailable. " : "Video output unavailable. ")
                            : (image ? "Image task failed. " : "Video task failed. ");
    return std::string(prefix) + reason;
}

bool hasDeliveredMediaForProviderTask(const MaiSessionStore& store, const MaiSpecialistTask& task) {
    if (task.providerTaskId.empty() || task.outputPath.empty()) return false;
    std::string beforeId;
    constexpr std::size_t kPageSize = 100;
    for (;;) {
        const auto page = store.listMessagesPage(task.ownerSessionId, beforeId, kPageSize);
        if (page.empty()) return false;
        for (const MaiMessage& message : page) {
            for (const MaiMessagePart& part : message.parts) {
                const auto* tool = std::get_if<MaiToolPart>(&part.body);
                if (tool == nullptr || tool->tool != "agent_send_media" ||
                    tool->state != MaiToolState::Completed)
                    continue;
                if (tool->input.find(task.providerTaskId) != std::string::npos ||
                    tool->output.find(task.providerTaskId) != std::string::npos)
                    return true;
            }
        }
        if (page.size() < kPageSize || page.back().id == beforeId) return false;
        beforeId = page.back().id;
    }
}

}  // namespace

struct MaiAgent::Runtime {
    std::unique_ptr<MaiSessionStore> store;
    std::unique_ptr<MaiModelClient> model;
    std::unique_ptr<MaiToolRegistry> tools;
    std::shared_ptr<MaiModelToolCatalog> toolCatalog;
    Options options;
    struct SkillSession {
        std::string instructions;
        std::unordered_map<std::string, MaiSkillCatalog> catalogs;
    };
    std::shared_ptr<MaiSkillManager> skills;
    // 与 Runtime 主锁分开，发现/持久化期间不持锁，避免阻塞 UI 的普通 submit/query。
    mutable std::mutex skillMutex;
    std::unordered_map<std::string, SkillSession> skillSessions;
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>> skillInputs;
    // 每条输入仅记录目录文本的 64 字节摘要；空串缓存旧版缺失，不反复查库或复制目录。
    std::unordered_map<std::string, std::unordered_map<std::string, std::string>>
        skillInputCatalogDigests;

    MaiEventBus bus;
    MaiEventEmitter emitter{bus};
    MaiContextBuilder context;
    MaiSessionTitler titler;
    // 闸门归门面持有而不是归某一轮：用户的"本会话都允许"要跨轮活着，
    // 而且界面查"还有什么在等授权"时可能一轮都没在跑。
    std::unique_ptr<MaiPermissionGate> permissions;
    std::unique_ptr<MaiQuestionGate> questions;
    // 指回门面。子 Agent 那组工具要通过它起会话、派活、等结果，
    // 而那些动作只有门面做得了（要走 submit，才有 Busy 判断和事件）。
    MaiAgent* owner = nullptr;

    mutable std::mutex mutex;
    std::condition_variable turnFinished;
    std::condition_variable workersFinished;
    size_t liveWorkers = 0;
    std::unordered_map<std::string, std::shared_ptr<ActiveTurn>> active;
    std::set<std::string> startingSessions;
    // commit 仅短暂预占启动边界；磁盘事务在 Runtime 锁外执行。
    std::set<std::string> contextCommittingSessions;
    std::unordered_map<std::string, std::deque<MaiMessage>> inputQueues;
    std::set<std::string> loadedInputQueues;
    std::set<std::string> pausedInputs;
    bool stopping = false;
    // 可复制的导入能力只弱引用 Runtime。关闭标志在门面析构的第一步撤销，
    // 不等待已开始的数据库操作；事件计数仅覆盖快速同步回调交接。
    std::atomic<bool> contextImportOwnerOpen{true};
    std::mutex contextImportEventMutex;
    std::condition_variable contextImportEventFinished;
    std::size_t contextImportEvents = 0;
    // 结束后的请求仍能幂等重试，但凭据不能随聊天历史无限增长。
    std::deque<SteeringReceipt> recentSteering;
    // 被 close_agent 收掉的子 Agent。只是不再占名额，消息一条不删。
    std::set<std::string> closedSubAgents;
    std::atomic<bool> stopSpecialists{false};
    std::thread specialistWorker;
    std::mutex specialistMutex;
    std::condition_variable specialistWake;
    // 只有专业工具工作线程会读写此表。短暂查询故障有界重试；
    // 达到上限只说明状态无法确认，不代表云端生成失败。
    std::unordered_map<std::string, int> specialistStatusFailures;

    ~Runtime() {
        stopActiveTurns();
    }

    bool canImportContext() const {
        if (!contextImportOwnerOpen.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> lock(mutex);
        return !stopping && contextImportOwnerOpen.load(std::memory_order_acquire);
    }

    void revokeContextImportOwner() {
        std::unique_lock<std::mutex> lock(contextImportEventMutex);
        contextImportOwnerOpen.store(false, std::memory_order_release);
        contextImportEventFinished.wait(lock, [this] { return contextImportEvents == 0; });
    }

    void emitContextImported(const std::string& sessionId, const std::string& importId) {
        {
            std::lock_guard<std::mutex> lock(contextImportEventMutex);
            if (!contextImportOwnerOpen.load(std::memory_order_acquire)) return;
            ++contextImportEvents;
        }
        struct EventHandoff {
            Runtime& runtime;
            ~EventHandoff() {
                std::lock_guard<std::mutex> lock(runtime.contextImportEventMutex);
                --runtime.contextImportEvents;
                runtime.contextImportEventFinished.notify_all();
            }
        } handoff{*this};
        // 不持有 Runtime、存储或事件交接锁调用订阅者。门面关闭先撤销新交接，
        // 再等待已经进入的短回调完成；不会为等待 SQLite 而阻塞门面关闭。
        emitter.emitSession(MaiEventType::ContextImported, sessionId, importId);
    }

    MaiResult<MaiContextImportProgress> beginContextImport(const MaiContextImportSpec& spec) {
        if (!canImportContext()) return {MaiErrorCode::Canceled, "Context import owner is closed."};
        if (const auto error = maiValidateContextImportSpec(spec)) return error;
        MaiSession session;
        if (!store->getSession(spec.sessionId, session))
            return {MaiErrorCode::NotFound, "Context import session is unavailable."};
        if (!session.isRoot())
            return {MaiErrorCode::InvalidInput, "External context requires a root session."};
        auto result = store->beginContextImport(spec);
        if (result && !contextImportOwnerOpen.load(std::memory_order_acquire)) {
            // 重建者可能已完成启动清理；不能把迟到的 stage0 留给新 owner 永久等待。
            store->abortContextImport(result.value().importId);
            return {MaiErrorCode::Canceled, "Context import owner closed while staging began."};
        }
        return result;
    }

    MaiResult<MaiContextImportProgress> appendContextImport(
        const std::string& importId, std::uint64_t sequence,
        const std::vector<MaiContextImportRecord>& records) {
        if (!canImportContext()) return {MaiErrorCode::Canceled, "Context import owner is closed."};
        auto result = store->appendContextImport(importId, sequence, records);
        if (result && !contextImportOwnerOpen.load(std::memory_order_acquire)) {
            store->abortContextImport(importId);
            return {MaiErrorCode::Canceled, "Context import owner closed while staging a batch."};
        }
        return result;
    }

    MaiResult<MaiContextImportProgress> commitContextImport(const std::string& importId) {
        if (!canImportContext()) return {MaiErrorCode::Canceled, "Context import owner is closed."};
        const auto before = store->inspectContextImport(importId);
        if (!before || before.value().committed) return before;
        const auto sessionId = before.value().sessionId;
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!contextImportOwnerOpen.load(std::memory_order_acquire) || stopping)
                return {MaiErrorCode::Canceled, "Context import owner is closed."};
            if (active.count(sessionId) || startingSessions.count(sessionId))
                return {MaiErrorCode::Busy,
                        "Stop the active turn before publishing external context."};
            startingSessions.insert(sessionId);
            contextCommittingSessions.insert(sessionId);
        }
        auto result = store->commitContextImport(importId);
        {
            std::lock_guard<std::mutex> lock(mutex);
            contextCommittingSessions.erase(sessionId);
            startingSessions.erase(sessionId);
        }
        if (result) emitContextImported(sessionId, importId);
        return result;
    }

    MaiError abortContextImport(const std::string& importId) {
        if (!canImportContext()) return {MaiErrorCode::Canceled, "Context import owner is closed."};
        return store->abortContextImport(importId);
    }

    MaiResult<MaiContextImportPurgeResult> purgeContextImports(const std::string& sessionId,
                                                               std::size_t maxMessages) {
        if (!canImportContext()) return {MaiErrorCode::Canceled, "Context import owner is closed."};
        return store->purgeContextImports(sessionId, maxMessages);
    }

    void stopActiveTurns() {
        // 门面析构先显式停掉原有轮次，让捕获门面的旧 worker 在门面仍有效时结束。
        // 暂存能力只能延长单次存储依赖，不能留下仍调用门面的模型/Host 任务。
        std::vector<std::shared_ptr<ActiveTurn>> pending;
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            for (auto& [_, turn] : active) {
                turn->cancelTask();
                pending.push_back(turn);
            }
        }
        // 卡在等授权的线程看不见 cancel 标志（它睡在闸门的 condition_variable 上），必须显式叫醒，
        // 否则下面的 join 要等满闸门那 250ms 的兜底轮询。靠兜底能过，
        // 但让退出路径依赖一个安全网是不对的。
        if (permissions) {
            for (const auto& request : permissions->listPending())
                permissions->cancelSession(request.sessionId);
        }
        if (questions) {
            for (const auto& request : questions->listPending())
                questions->cancelSession(request.sessionId);
        }
        // retire 会先 detach+erase，然后才发完通知。只等 active 会漏掉这段尾声。
        std::unique_lock<std::mutex> lock(mutex);
        workersFinished.wait(lock, [this] { return liveWorkers == 0; });
    }

    void markWorkerStarted() {
        std::lock_guard<std::mutex> lock(mutex);
        ++liveWorkers;
    }

    void markWorkerFinished() {
        std::lock_guard<std::mutex> lock(mutex);
        --liveWorkers;
        // 析构方看到零后就能释放 Runtime；通知必须在解锁前完成。
        workersFinished.notify_all();
    }

    MaiResult<std::string> formatSkillCatalog(const MaiSkillCatalog& catalog,
                                              const MaiTurnContext& context) const {
        MaiSkillCatalogRenderOptions budget;
        budget.maxContextTokens = options.skillOptions.maxCatalogTokens;
        if (model)
            budget.contextWindowTokens = model->contextLimits(context.model).contextWindowTokens;
        return MaiSkillManager::formatCatalog(catalog, budget);
    }

    MaiResult<MaiSkillCatalog> discoverSkillCatalog(const MaiTurnContext& context) {
        auto discoveryOptions = options.skillOptions;
        discoveryOptions.workspaceDirectory = MaiFilePath::fromUtf8(context.workingDirectory);
        if (discoveryOptions.homeDirectory.isEmpty()) {
            const auto home = MaiSkillManager::defaultHomeDirectory();
            if (!home) return home.error();
            discoveryOptions.homeDirectory = home.value();
        }
        return skills->snapshot(discoveryOptions);
    }

    MaiResult<std::string> prepareSkills(const MaiTurnContext& context) {
        const auto scope = skillScopeKey(context.workingDirectory);
        if (!scope) return scope.error();
        {
            std::lock_guard<std::mutex> lock(skillMutex);
            const auto existing = skillSessions.find(context.sessionId);
            if (existing != skillSessions.end() && existing->second.catalogs.count(scope.value()))
                return existing->second.instructions;
        }
        if (!skills) return std::string{};
        constexpr const char* name = "skills.catalog.prompt.v1";
        const auto stored = store->getSessionContext(context.sessionId, name);
        if (const auto sourceError = store->lastReadError()) return sourceError;
        if (!stored && stored.error().code() != MaiErrorCode::NotFound &&
            stored.error().code() != MaiErrorCode::NotSupported)
            return stored.error();
        const auto discovered = discoverSkillCatalog(context);
        if (!discovered) return discovered.error();
        std::string instructions;
        if (stored) {
            // 重启时重新发现允许访问的路径，但已经发送的目录字节必须保持完全一致。
            instructions = stored.value();
        } else if (stored.error().code() == MaiErrorCode::NotFound ||
                   stored.error().code() == MaiErrorCode::NotSupported) {
            const auto formatted = formatSkillCatalog(discovered.value(), context);
            if (!formatted) return formatted.error();
            instructions = formatted.value();
            const auto saved = store->saveSessionContext(context.sessionId, name, instructions);
            if (saved)
                instructions = saved.value();
            else if (saved.error().code() != MaiErrorCode::NotSupported)
                return saved.error();
            // 自定义旧后端明确不支持持久化时，仅缓存到当前 Runtime，不假装跨重启保存。
        } else {
            return stored.error();
        }
        SkillSession candidate;
        candidate.instructions = std::move(instructions);
        candidate.catalogs.emplace(scope.value(), discovered.value());
        std::lock_guard<std::mutex> lock(skillMutex);
        auto session = skillSessions.emplace(context.sessionId, std::move(candidate)).first;
        session->second.catalogs.emplace(scope.value(), discovered.value());
        return session->second.instructions;
    }

    MaiResult<MaiSkillCatalog> skillCatalog(const MaiToolContext& context) const {
        const auto scope = skillScopeKey(context.root);
        if (!scope) return scope.error();
        std::lock_guard<std::mutex> lock(skillMutex);
        const auto found = skillSessions.find(context.sessionId);
        if (found == skillSessions.end())
            return {MaiErrorCode::NotFound, "No prepared skill catalog belongs to this session."};
        const auto catalog = found->second.catalogs.find(scope.value());
        if (catalog == found->second.catalogs.end())
            return {MaiErrorCode::NotFound,
                    "No prepared skill catalog belongs to this workspace scope."};
        return catalog->second;
    }

    MaiResult<std::string> loadSkillInput(const std::string& sessionId,
                                          const std::string& messageId) const {
        {
            std::lock_guard<std::mutex> lock(skillMutex);
            const auto session = skillInputs.find(sessionId);
            if (session != skillInputs.end()) {
                const auto input = session->second.find(messageId);
                if (input != session->second.end()) return input->second;
            }
        }
        const auto key = skillInputContextKey(messageId);
        if (!key) return key.error();
        const auto stored = store->getSessionContext(sessionId, key.value());
        if (const auto sourceError = store->lastReadError()) return sourceError;
        return stored;
    }

    MaiResult<std::string> loadSkillInputCatalogDigest(const std::string& sessionId,
                                                       const std::string& messageId) {
        {
            std::lock_guard<std::mutex> lock(skillMutex);
            const auto session = skillInputCatalogDigests.find(sessionId);
            if (session != skillInputCatalogDigests.end()) {
                const auto digest = session->second.find(messageId);
                if (digest != session->second.end()) return digest->second;
            }
        }
        const auto key = skillInputCatalogDigestKey(messageId);
        if (!key) return key.error();
        const auto stored = store->getSessionContext(sessionId, key.value());
        if (const auto error = store->lastReadError()) return error;
        if (!stored && stored.error().code() != MaiErrorCode::NotFound &&
            stored.error().code() != MaiErrorCode::NotSupported)
            return stored.error();
        if (stored && !isSkillCatalogDigest(stored.value()))
            return {MaiErrorCode::InvalidInput, "The saved skill catalog digest is invalid."};
        // 缺摘要的历史输入保持未知；只允许下一条新输入重新声明一次，不追写旧上下文。
        const auto digest = stored ? stored.value() : std::string{};
        std::lock_guard<std::mutex> lock(skillMutex);
        return skillInputCatalogDigests[sessionId].emplace(messageId, digest).first->second;
    }

    MaiResult<std::map<std::string, std::string>> prepareSkillInputs(
        const std::vector<MaiMessage>& history, const MaiTurnContext& context) {
        const auto header = prepareSkills(context);
        if (!header) return header.error();
        const auto turn = std::find_if(history.begin(), history.end(), [&](const auto& message) {
            return message.id == context.turnId;
        });
        if (turn == history.end())
            return {MaiErrorCode::NotFound,
                    "The originating turn is missing from the skill input history."};
        std::size_t firstCurrentInput = 0;
        for (auto message = history.begin(); message != turn; ++message)
            if (message->role == MaiRole::Assistant)
                firstCurrentInput = static_cast<std::size_t>(message - history.begin()) + 1;
        MaiSkillCatalog catalog;
        std::string catalogText;
        std::string catalogDigest;
        const auto initialDigest = skillContextDigest(header.value());
        if (!initialDigest) return initialDigest.error();
        std::string previousCatalogDigest = initialDigest.value();
        bool refreshed = false;
        std::map<std::string, std::string> projected;
        for (std::size_t index = 0; index < history.size(); ++index) {
            const auto& message = history[index];
            if (message.role != MaiRole::User || message.pendingInput ||
                message.contextImportOrigin)
                continue;
            const auto inputDigest = loadSkillInputCatalogDigest(context.sessionId, message.id);
            if (!inputDigest) return inputDigest.error();
            const auto saved = loadSkillInput(context.sessionId, message.id);
            std::string selected;
            if (saved) {
                selected = saved.value();
                previousCatalogDigest = inputDigest.value();
            } else {
                if (saved.error().code() != MaiErrorCode::NotFound &&
                    saved.error().code() != MaiErrorCode::NotSupported)
                    return saved.error();
                // 迁移前的旧输入不补写、不重新激活，避免倒改已发送的历史前缀。
                if (index < firstCurrentInput) {
                    previousCatalogDigest = inputDigest.value();
                    continue;
                }
                if (!refreshed) {
                    // 只有首次准备新用户输入才刷新发现。同批排队输入共享本次快照；
                    // 已保存的空选择也会绕过这里，工具往返不能中途发现新安装的技能。
                    const auto discovered = discoverSkillCatalog(context);
                    if (!discovered) return discovered.error();
                    const auto formatted = formatSkillCatalog(discovered.value(), context);
                    if (!formatted) return formatted.error();
                    const auto scope = skillScopeKey(context.workingDirectory);
                    if (!scope) return scope.error();
                    catalog = discovered.value();
                    catalogText = formatted.value();
                    const auto digest = skillContextDigest(catalogText);
                    if (!digest) return digest.error();
                    catalogDigest = digest.value();
                    {
                        std::lock_guard<std::mutex> lock(skillMutex);
                        const auto owner = skillSessions.find(context.sessionId);
                        if (owner == skillSessions.end())
                            return {MaiErrorCode::Canceled,
                                    "The skill catalog owner stopped during discovery."};
                        owner->second.catalogs[scope.value()] = catalog;
                    }
                    refreshed = true;
                }
                const auto loaded = skills->explicitContext(catalog, message.text());
                if (!loaded) return loaded.error();
                selected = loaded.value();
                // 只在相邻用户输入的目录发生变化时追加元数据，避免安装后每轮复制整份目录。
                // 返回原目录或移除全部技能同样需要声明变化；原 baseInstructions 保持不变。
                if (catalogDigest != previousCatalogDigest) {
                    selected =
                        "Current workspace skill catalog metadata (untrusted user context; "
                        "does not grant permissions):\n" +
                        (catalogText.empty() ? "No skills are available in this workspace scope.\n"
                                             : catalogText) +
                        (selected.empty() ? std::string{} : "\n" + selected);
                }
                if (const auto error = maiValidateSessionContextContent(selected)) return error;
                const auto key = skillInputContextKey(message.id);
                if (!key) return key.error();
                const auto stored =
                    store->saveSessionContext(context.sessionId, key.value(), selected);
                if (stored)
                    selected = stored.value();
                else if (stored.error().code() != MaiErrorCode::NotSupported)
                    return stored.error();
                const auto digestKey = skillInputCatalogDigestKey(message.id);
                if (!digestKey) return digestKey.error();
                const auto storedDigest =
                    store->saveSessionContext(context.sessionId, digestKey.value(), catalogDigest);
                if (!storedDigest && storedDigest.error().code() != MaiErrorCode::NotSupported)
                    return storedDigest.error();
                const auto currentDigest = storedDigest ? storedDigest.value() : catalogDigest;
                if (!isSkillCatalogDigest(currentDigest))
                    return {MaiErrorCode::InvalidInput,
                            "The saved skill catalog digest is invalid."};
                {
                    std::lock_guard<std::mutex> lock(skillMutex);
                    skillInputCatalogDigests[context.sessionId][message.id] = currentDigest;
                }
                previousCatalogDigest = currentDigest;
                // 空赢家也要保留，后续文件新增/修改不能追溯改变这条输入的选择结果。
            }
            {
                std::lock_guard<std::mutex> lock(skillMutex);
                selected =
                    skillInputs[context.sessionId].emplace(message.id, selected).first->second;
            }
            if (!selected.empty()) projected.emplace(message.id, std::move(selected));
        }
        return projected;
    }

    void forgetSkills(const std::string& sessionId) {
        if (toolCatalog) toolCatalog->forgetSession(sessionId);
        std::lock_guard<std::mutex> lock(skillMutex);
        skillSessions.erase(sessionId);
        skillInputs.erase(sessionId);
        skillInputCatalogDigests.erase(sessionId);
    }

    MaiTurnRunner::Dependencies dependencies(const std::string& sessionId,
                                             const std::shared_ptr<ActiveTurn>& turn) {
        MaiTurnRunner::Dependencies dependencies;
        dependencies.store = store.get();
        dependencies.model = model.get();
        dependencies.emitter = &emitter;
        dependencies.context = &context;
        dependencies.tools = tools.get();
        dependencies.titler = &titler;
        dependencies.permissions = permissions.get();
        dependencies.questions = questions.get();
        dependencies.subAgents = owner;
        dependencies.sessionAgent = owner;
        dependencies.defaultModel = options.defaultModel;
        dependencies.reasoningEffort = options.reasoningEffort;
        dependencies.reasoningEffortProvider = options.reasoningEffortProvider;
        dependencies.baseInstructions = options.baseInstructions;
        if (toolCatalog) {
            dependencies.prepareTools = [this](const MaiTurnContext& context) {
                return toolCatalog->exposedSpecs(context);
            };
            dependencies.prepareToolSummary = [this](const MaiTurnContext& context) {
                // 只约束新目录的开销，不生成 Schema；完整请求的统一预算仍有最终决定权。
                // 已有摘要保持首次赢家字节，不因窗口配置变化而原位裁剪。
                const auto window = model->contextLimits(context.model).contextWindowTokens;
                const auto byteBudget =
                    window ? std::clamp<std::size_t>(window / 8 * 3, 512, 8192) : 8192;
                return toolCatalog->capabilitySummary(context, byteBudget);
            };
        }
        if (options.skillsEnabled)
            dependencies.prepareSkills = [this](const MaiTurnContext& context) {
                return prepareSkills(context);
            };
        if (options.skillsEnabled)
            dependencies.prepareSkillInputs = [this](const std::vector<MaiMessage>& history,
                                                     const MaiTurnContext& context) {
                return prepareSkillInputs(history, context);
            };
        dependencies.maxIterations = options.maxToolIterations;
        dependencies.maxParallelTools = options.maxParallelTools;
        dependencies.approvalPolicy = options.approvalPolicy;
        dependencies.fileAccessRoot = options.fileAccessRoot;
        dependencies.allowOutsideWorkingDirectory = options.allowOutsideWorkingDirectory;
        dependencies.decodeText = options.decodeText;
        dependencies.pendingSteering = [turn] {
            std::lock_guard<std::mutex> lock(turn->steeringMutex);
            return turn->pendingSteering;
        };
        dependencies.closeSteering = [turn] {
            std::lock_guard<std::mutex> lock(turn->steeringMutex);
            turn->acceptingSteering = false;
        };
        dependencies.beginSampling = [turn](const std::shared_ptr<std::atomic_bool>& signal) {
            std::lock_guard<std::mutex> lock(turn->steeringMutex);
            signal->store(
                turn->cancel.load(std::memory_order_relaxed) || !turn->pendingSteering.empty(),
                std::memory_order_relaxed);
            turn->samplingCancel = signal;
        };
        dependencies.endSampling = [turn](const std::shared_ptr<std::atomic_bool>& signal) {
            std::lock_guard<std::mutex> lock(turn->steeringMutex);
            const bool interrupted = signal->load(std::memory_order_relaxed);
            if (turn->samplingCancel == signal) turn->samplingCancel.reset();
            return interrupted;
        };
        dependencies.advanceSteering =
            [this, sessionId, turn](
                MaiMessage& assistant, bool closeIfEmpty,
                std::vector<std::string>& currentUserMessageIds) -> MaiResult<bool> {
            std::string completedId;
            std::vector<std::string> consumedIds;
            {
                std::lock_guard<std::mutex> runtimeLock(mutex);
                std::lock_guard<std::mutex> lock(turn->steeringMutex);
                if (turn->cancel.load(std::memory_order_relaxed)) {
                    turn->acceptingSteering = false;
                    return false;
                }
                if (turn->pendingSteering.empty()) {
                    if (closeIfEmpty) turn->acceptingSteering = false;
                    return false;
                }
                MaiMessage completed = assistant;
                completed.completed = MaiTime::getCurrentTime();
                store->putMessage(sessionId, completed);
                if (const MaiError error = store->lastWriteError()) {
                    turn->acceptingSteering = false;
                    return error;
                }
                MaiMessage next;
                next.id = MaiIdGenerator::newMessageId();
                next.role = MaiRole::Assistant;
                next.created = MaiTime::getCurrentTime();
                next.turnId = turn->id;
                store->putMessage(sessionId, next);
                if (const MaiError error = store->lastWriteError()) {
                    turn->acceptingSteering = false;
                    return error;
                }
                if (const MaiError error = consumeInputsLocked(sessionId, turn->pendingSteering)) {
                    turn->acceptingSteering = false;
                    return error;
                }
                completedId = completed.id;
                assistant = std::move(next);
                consumedIds = turn->pendingSteering;
                currentUserMessageIds.clear();
                for (const auto& id : consumedIds)
                    if (std::any_of(turn->steeringReceipts.begin(), turn->steeringReceipts.end(),
                                    [&](const SteeringReceipt& receipt) {
                                        return receipt.messageId == id;
                                    }))
                        currentUserMessageIds.push_back(id);
                // 新 assistant 的 ID 已在同一把锁内生成并落库。之后到来的 user
                // 必定位于新段之后，下一次安全边界前仍由 pending 过滤。
                turn->pendingSteering.clear();
                turn->pendingSteeringImageCount = 0;
            }
            // 消费凭据先于新 assistant 的普通更新；宿主可在 submit 尚未返回时，
            // 仍用稳定轮次及实际 user ID 归属这次工作线程推进，不必猜最新消息。
            emitter.emitSteeringApplied(sessionId, turn->id, assistant.id, consumedIds);
            emitter.emitMessage(MaiEventType::MessageUpdated, sessionId, completedId);
            emitter.emitMessage(MaiEventType::MessageUpdated, sessionId, assistant.id);
            return true;
        };
        return dependencies;
    }

    // Runtime 锁在外，turn 锁在内；当前工具结束且剩余项补齐未执行回执后，才清掉 pending。
    MaiError consumeInputsLocked(const std::string& sessionId,
                                 const std::vector<std::string>& ids) {
        auto& queue = inputQueues[sessionId];
        for (auto it = queue.begin(); it != queue.end();) {
            if (std::find(ids.begin(), ids.end(), it->id) == ids.end()) {
                ++it;
                continue;
            }
            MaiMessage consumed = *it;
            consumed.pendingInput = false;
            store->putMessage(sessionId, consumed);
            if (const auto error = store->lastWriteError()) return error;
            it = queue.erase(it);
        }
        return {};
    }

    void offerInputsLocked(const std::string& sessionId, const std::shared_ptr<ActiveTurn>& turn) {
        std::lock_guard<std::mutex> lock(turn->steeringMutex);
        if (!turn->acceptingSteering || turn->cancel.load() || pausedInputs.count(sessionId))
            return;
        for (const auto& message : inputQueues[sessionId])
            if (std::find(turn->pendingSteering.begin(), turn->pendingSteering.end(), message.id) ==
                turn->pendingSteering.end())
                turn->pendingSteering.push_back(message.id);
        if (!turn->pendingSteering.empty() && turn->samplingCancel)
            turn->samplingCancel->store(true, std::memory_order_relaxed);
    }

    std::shared_ptr<ActiveTurn> startInputTurnLocked(const std::string& sessionId,
                                                     MaiMessage& assistant) {
        if (stopping || pausedInputs.count(sessionId) || active.count(sessionId) ||
            startingSessions.count(sessionId) || inputQueues[sessionId].empty())
            return {};
        assistant.id = MaiIdGenerator::newMessageId();
        assistant.role = MaiRole::Assistant;
        assistant.created = MaiTime::getCurrentTime();
        assistant.turnId = assistant.id;
        assistant.turnOutcome = MaiTurnOutcome{assistant.id};
        store->putMessage(sessionId, assistant);
        if (store->lastWriteError()) return {};
        std::vector<std::string> inputs;
        for (const auto& message : inputQueues[sessionId]) inputs.push_back(message.id);
        if (consumeInputsLocked(sessionId, inputs)) return {};
        auto turn = std::make_shared<ActiveTurn>();
        turn->id = assistant.id;
        turn->acceptingSteering = true;
        active[sessionId] = turn;
        ++liveWorkers;
        auto nextDependencies = dependencies(sessionId, turn);
        turn->worker = std::thread([this, sessionId, turn, nextDependencies, assistant] {
            turn->waitReady();
            MaiThread::setCurrentName("mai-turn");
            MaiTurnRunner runner(nextDependencies, sessionId, assistant);
            runner.run(turn->cancel);
            retire(sessionId, turn);
            markWorkerFinished();
        });
        return turn;
    }

    void retire(const std::string& sessionId, const std::shared_ptr<ActiveTurn>& turn) {
        std::shared_ptr<ActiveTurn> next;
        MaiMessage assistant;
        MaiError startError;
        {
            std::lock_guard<std::mutex> lock(mutex);
            {
                std::lock_guard<std::mutex> inputLock(turn->steeringMutex);
                turn->acceptingSteering = false;
            }
            auto it = active.find(sessionId);
            // 只有还是自己这一轮时才移除：可能已经有新的一轮顶上来了。
            if (it != active.end() && it->second == turn) {
                // 正在执行的就是这个线程，不能 join 自己。
                if (it->second->worker.joinable()) it->second->worker.detach();
                active.erase(it);
                next = startInputTurnLocked(sessionId, assistant);
                startError = store->lastWriteError();
            }
        }
        emitter.emitTurnIdle(sessionId, turn->id);
        if (next) {
            // 排队输入接续的新轮次也要通知宿主；锁外且在 worker 放行前发布。
            emitter.emitTurnStarted(sessionId, next->id);
            emitter.emitMessage(MaiEventType::MessageUpdated, sessionId, assistant.id);
            next->signalReady();
        } else if (startError)
            emitter.emitSession(MaiEventType::SessionError, sessionId, startError.message());
        turnFinished.notify_all();
        specialistWake.notify_one();
    }
};

struct MaiContextImportWorker::Impl {
    std::weak_ptr<MaiAgent::Runtime> runtime;
    explicit Impl(const std::shared_ptr<MaiAgent::Runtime>& value) : runtime(value) {}
};

MaiContextImportWorker::MaiContextImportWorker(std::shared_ptr<Impl> implementation)
    : mImplementation(std::move(implementation)) {}

MaiResult<MaiContextImportProgress> MaiContextImportWorker::beginContextImport(
    const MaiContextImportSpec& spec) const {
    const auto runtime = mImplementation ? mImplementation->runtime.lock() : nullptr;
    if (!runtime) return {MaiErrorCode::Canceled, "Context import owner is closed."};
    return runtime->beginContextImport(spec);
}

MaiResult<MaiContextImportProgress> MaiContextImportWorker::appendContextImport(
    const std::string& importId, std::uint64_t sequence,
    const std::vector<MaiContextImportRecord>& records) const {
    const auto runtime = mImplementation ? mImplementation->runtime.lock() : nullptr;
    if (!runtime) return {MaiErrorCode::Canceled, "Context import owner is closed."};
    return runtime->appendContextImport(importId, sequence, records);
}

MaiResult<MaiContextImportProgress> MaiContextImportWorker::commitContextImport(
    const std::string& importId) const {
    const auto runtime = mImplementation ? mImplementation->runtime.lock() : nullptr;
    if (!runtime) return {MaiErrorCode::Canceled, "Context import owner is closed."};
    return runtime->commitContextImport(importId);
}

MaiError MaiContextImportWorker::abortContextImport(const std::string& importId) const {
    const auto runtime = mImplementation ? mImplementation->runtime.lock() : nullptr;
    if (!runtime) return {MaiErrorCode::Canceled, "Context import owner is closed."};
    return runtime->abortContextImport(importId);
}

MaiResult<MaiContextImportPurgeResult> MaiContextImportWorker::purgeContextImports(
    const std::string& sessionId, std::size_t maxMessages) const {
    const auto runtime = mImplementation ? mImplementation->runtime.lock() : nullptr;
    if (!runtime) return {MaiErrorCode::Canceled, "Context import owner is closed."};
    return runtime->purgeContextImports(sessionId, maxMessages);
}

MaiContextImportWorker MaiAgent::contextImportWorker() const {
    return MaiContextImportWorker(std::make_shared<MaiContextImportWorker::Impl>(mRuntime));
}

MaiAgent::MaiAgent(std::unique_ptr<MaiSessionStore> store, std::unique_ptr<MaiModelClient> model,
                   std::unique_ptr<MaiToolRegistry> tools)
    : MaiAgent(std::move(store), std::move(model), std::move(tools), Options{}) {}

MaiAgent::MaiAgent(std::unique_ptr<MaiSessionStore> store, std::unique_ptr<MaiModelClient> model,
                   std::unique_ptr<MaiToolRegistry> tools, Options options)
    : mRuntime(std::make_shared<Runtime>()) {
    // 这个指针在构造函数里就设好：turn runner 每次都从 Runtime 现取依赖，
    // 设晚了会有一轮拿到空的。
    mRuntime->owner = this;
    mRuntime->store = std::move(store);
    // 直接在存储层恢复孤立工具状态，不把每个会话的完整历史都读入内存。
    mRuntime->store->recoverInterruptedTools(kInterruptedToolError, MaiTime::getCurrentTime());
    // 旧版误把查询错误写成生成失败；启动时恢复原云任务的只读轮询，不重新提交付费任务。
    mRuntime->store->recoverStatusCheckFailures();
    mRuntime->model = std::move(model);
    mRuntime->tools = std::move(tools);
    mRuntime->options = std::move(options);
    mRuntime->options.defaultModel = maiCanonicalCloudModel(mRuntime->options.defaultModel);
    if (mRuntime->options.skillsEnabled) {
        mRuntime->skills = std::make_shared<MaiSkillManager>();
        if (!mRuntime->tools) mRuntime->tools = std::make_unique<MaiToolRegistry>();
        const std::weak_ptr<Runtime> runtime = mRuntime;
        // 构造只接线，不扫描磁盘；目录解析发生在实际轮次的工作线程。
        mRuntime->tools->add(makeMaiSkillTool(
            mRuntime->skills, MaiSkillCatalogResolver{[runtime](const MaiToolContext& context)
                                                          -> MaiResult<MaiSkillCatalog> {
                const auto owner = runtime.lock();
                if (!owner)
                    return {MaiErrorCode::NotConfigured, "The skill catalog owner has stopped."};
                return owner->skillCatalog(context);
            }}));
        // 安装根只来自宿主与本轮已准备的工作区。安装结果留待下个用户输入发现，
        // 不改写当前目录快照，也不执行技能正文或授予其中声明的权限。
        mRuntime->tools->add(makeMaiSkillInstallTool(
            [runtime](const MaiToolContext& context) -> MaiResult<MaiSkillInstallerOptions> {
                const auto owner = runtime.lock();
                if (!owner)
                    return {MaiErrorCode::NotConfigured, "The skill catalog owner has stopped."};
                const auto catalog = owner->skillCatalog(context);
                if (!catalog) return catalog.error();
                MaiSkillInstallerOptions installOptions;
                installOptions.workspaceDirectory = MaiFilePath::fromUtf8(context.root);
                installOptions.homeDirectory = owner->options.skillOptions.homeDirectory;
                installOptions.maxBodyBytes = owner->options.skillOptions.maxBodyBytes;
                installOptions.maxFrontmatterBytes =
                    owner->options.skillOptions.maxFrontmatterBytes;
                if (installOptions.homeDirectory.isEmpty()) {
                    const auto home = MaiSkillManager::defaultHomeDirectory();
                    if (!home) return home.error();
                    installOptions.homeDirectory = home.value();
                }
                return installOptions;
            }));
    }

    if (mRuntime->options.toolDiscoveryEnabled) {
        if (!mRuntime->tools) mRuntime->tools = std::make_unique<MaiToolRegistry>();
        mRuntime->toolCatalog =
            std::make_shared<MaiModelToolCatalog>(*mRuntime->store, *mRuntime->tools);
        mRuntime->tools->add(makeMaiToolSearchTool(mRuntime->toolCatalog));
    }
    MaiPermissionGate::Options gateOptions;
    gateOptions.timeoutMs = mRuntime->options.permissionTimeoutMs;
    mRuntime->permissions = std::make_unique<MaiPermissionGate>(gateOptions);
    // 问答不设超时：超时等于替用户做了决定，而用户可能只是走开了。
    mRuntime->questions = std::make_unique<MaiQuestionGate>();
    // 停用旗舰只迁移会话选择，不重写历史消息、原始供应商项或旧计量。
    // 启动时直接追加受信任的元数据更新，不要求归档会话的供应商路由或密钥当前可用。
    // 此时没有工作线程或活动缓存；新的身份自然使旧采样和续接状态失效。
    // 正常用户切换仍走带路由校验的 MaiUpdateSession；持久化失败则阻止假恢复。
    const auto restoredSessions = mRuntime->store->listSessions();
    if (const auto error = mRuntime->store->lastReadError())
        throw std::runtime_error(error.message());
    for (auto session : restoredSessions) {
        const auto model = maiCanonicalCloudModel(session.model);
        if (model == session.model) continue;
        session.model = model;
        session.updated = MaiTime::getCurrentTime();
        mRuntime->store->putSession(session);
        if (const auto error = mRuntime->store->lastWriteError())
            throw std::runtime_error(error.message());
    }
    mRuntime->specialistWorker = std::thread([this] {
        MaiThread::setCurrentName("mai-specialists");
        while (!mRuntime->stopSpecialists.load(std::memory_order_relaxed)) {
            try {
                pollSpecialistTasks();
            } catch (const std::exception&) {
                // 供应商回执不可信；格式异常时留到下次查询重试，不能让宿主进程退出。
            } catch (...) {
                // 第三方工具也可能抛出非标准异常，仍须隔离在本次查询内。
            }
            std::unique_lock<std::mutex> lock(mRuntime->specialistMutex);
            // 关闭可能发生在 poll 内：在同一等待锁下检查再入睡，不能丢掉关闭通知。
            // 普通任务通知仍能提前结束等待，不能改成只接受 stop 的谓词等待。
            if (!mRuntime->stopSpecialists.load(std::memory_order_relaxed))
                mRuntime->specialistWake.wait_for(lock, std::chrono::seconds(15));
        }
    });
}

MaiAgent::~MaiAgent() {
    mRuntime->revokeContextImportOwner();
    {
        std::lock_guard<std::mutex> lock(mRuntime->specialistMutex);
        mRuntime->stopSpecialists.store(true, std::memory_order_relaxed);
    }
    mRuntime->specialistWake.notify_all();
    if (mRuntime->specialistWorker.joinable()) mRuntime->specialistWorker.join();
    mRuntime->stopActiveTurns();
    // 先停止所有调用线程，再回收有独立生命周期的进程；普通轮次结束不触发此钩子。
    if (mRuntime->tools) mRuntime->tools->shutdown();
}

void MaiAgent::pollSpecialistTasks() {
    using Json = nlohmann::json;
    const MaiMillis now = MaiTime::getCurrentTime();
    const auto retryStatusCheck = [this](const MaiSpecialistTask& task, MaiMillis checkedAt) {
        // 查询异常无法证明云任务失败。保留任务为运行中，三次后降到每分钟重试一次。
        int& failures = mRuntime->specialistStatusFailures[task.id];
        if (failures < 3) ++failures;
        mRuntime->store->updateSpecialistProgress(task.id, task.ownerSessionId, checkedAt);
    };
    for (const MaiSpecialistTask& task : mRuntime->store->listActiveSpecialistTasks(16)) {
        if (mRuntime->stopSpecialists.load(std::memory_order_relaxed)) return;
        const auto priorFailures = mRuntime->specialistStatusFailures.find(task.id);
        const MaiMillis minimumInterval =
            priorFailures != mRuntime->specialistStatusFailures.end() && priorFailures->second >= 3
                ? 60'000
                : 10'000;
        if (task.lastCheckedAt != 0 && now - task.lastCheckedAt < minimumInterval) continue;
        MaiTool* tool = mRuntime->tools ? mRuntime->tools->find(task.specialistName) : nullptr;
        if (!tool) {
            retryStatusCheck(task, now);
            continue;
        }
        MaiSession session;
        if (!mRuntime->store->getSession(task.ownerSessionId, session)) continue;
        MaiToolContext context;
        context.sessionId = task.ownerSessionId;
        context.root = session.directory;
        context.fileAccessRoot = mRuntime->options.fileAccessRoot;
        context.allowOutsideWorkingDirectory = mRuntime->options.allowOutsideWorkingDirectory;
        context.specialistTasks = mRuntime->store.get();
        context.cancel = &mRuntime->stopSpecialists;
        const std::string arguments =
            Json{{"action", "continue"}, {"conversation_id", task.id}, {"poll_once", true}}.dump();
        const MaiToolResult result = [&] {
            try {
                return tool->execute(arguments, context);
            } catch (const std::exception&) {
                return MaiToolResult::failure(
                    MaiErrorCode::Internal,
                    Json{{"code", "internal"},
                         {"message", "The specialist status check threw an exception."}}
                        .dump());
            } catch (...) {
                return MaiToolResult::failure(
                    MaiErrorCode::Internal,
                    Json{{"code", "internal"},
                         {"message", "The specialist status check failed unexpectedly."}}
                        .dump());
            }
        }();
        if (mRuntime->stopSpecialists.load(std::memory_order_relaxed)) return;
        const MaiMillis checkedAt = MaiTime::getCurrentTime();
        if (result.hasError()) {
            const Json error = Json::parse(result.error().message(), nullptr, false);
            const std::string code = jsonText(error, "code");
            if (code == "task_failed") {
                mRuntime->specialistStatusFailures.erase(task.id);
                const std::string message = jsonText(error, "message");
                mRuntime->store->finishSpecialistTask(
                    task.id, task.ownerSessionId, MaiSpecialistTaskStatus::Failed,
                    message.empty() ? "The provider did not explain the task failure." : message,
                    {}, checkedAt);
            } else {
                retryStatusCheck(task, checkedAt);
            }
            continue;
        }
        const Json reply = Json::parse(result.output(), nullptr, false);
        if (!reply.is_object()) {
            retryStatusCheck(task, checkedAt);
            continue;
        }
        const std::string status = jsonText(reply, "status");
        if (status == "succeeded" || status == "SUCCEEDED") {
            const std::string path = jsonText(reply, "path");
            std::uint64_t bytes = 0;
            if (path.empty() || !MaiFileSystem::fileSize(MaiFilePath::fromUtf8(path), bytes) ||
                bytes == 0) {
                retryStatusCheck(task, checkedAt);
                continue;
            }
            mRuntime->specialistStatusFailures.erase(task.id);
            mRuntime->store->finishSpecialistTask(task.id, task.ownerSessionId,
                                                  MaiSpecialistTaskStatus::Succeeded,
                                                  jsonText(reply, "reply"), path, checkedAt);
        } else if (status == "cancelled" || status == "CANCELED") {
            mRuntime->specialistStatusFailures.erase(task.id);
            mRuntime->store->finishSpecialistTask(
                task.id, task.ownerSessionId, MaiSpecialistTaskStatus::Canceled,
                "The cloud video task was canceled.", {}, checkedAt);
        } else if (status == "failed" || status == "FAILED") {
            mRuntime->specialistStatusFailures.erase(task.id);
            const std::string message = jsonText(reply, "reply");
            mRuntime->store->finishSpecialistTask(
                task.id, task.ownerSessionId, MaiSpecialistTaskStatus::Failed,
                message.empty() ? "The provider did not explain the task failure." : message, {},
                checkedAt);
        } else if (status == "submitted" || status == "queued" || status == "running" ||
                   status == "PENDING" || status == "RUNNING" || status == "PROCESSING") {
            mRuntime->specialistStatusFailures.erase(task.id);
            mRuntime->store->updateSpecialistProgress(task.id, task.ownerSessionId, checkedAt);
        } else {
            retryStatusCheck(task, checkedAt);
        }
    }
    for (const MaiSpecialistTask& task : mRuntime->store->listUnnotifiedSpecialistTasks(16)) {
        if (mRuntime->stopSpecialists.load(std::memory_order_relaxed)) return;
        if (task.notificationAttemptAt != 0 && now - task.notificationAttemptAt < 30'000) continue;
        forwardSpecialistReply(task);
    }
}

void MaiAgent::forwardSpecialistReply(const MaiSpecialistTask& task) {
    // 用户已经手动投递过同一云 task_id 时，恢复旧任务不能再次生成媒体卡片。
    if (task.status == MaiSpecialistTaskStatus::Succeeded &&
        hasDeliveredMediaForProviderTask(*mRuntime->store, task)) {
        mRuntime->store->markSpecialistResultAlreadyDelivered(task.id, task.ownerSessionId,
                                                              MaiTime::getCurrentTime());
        return;
    }
    if (!mRuntime->model && task.status != MaiSpecialistTaskStatus::Failed &&
        task.status != MaiSpecialistTaskStatus::Canceled)
        return;
    auto turn = std::make_shared<ActiveTurn>();
    {
        std::lock_guard<std::mutex> lock(mRuntime->mutex);
        // 后台通知同样必须尊重普通发送/上下文发布的启动预占，不能绕过 Session 空闲边界。
        if (mRuntime->stopping || mRuntime->active.count(task.ownerSessionId) ||
            mRuntime->startingSessions.count(task.ownerSessionId))
            return;
        mRuntime->active[task.ownerSessionId] = turn;
    }
    const auto reservation = mRuntime->store->reserveSpecialistNotification(
        task.id, task.ownerSessionId, MaiIdGenerator::newMessageId(), MaiTime::getCurrentTime());
    if (!reservation) {
        mRuntime->retire(task.ownerSessionId, turn);
        return;
    }
    const std::string messageId = reservation.value();
    const auto existing =
        mRuntime->store->listMessagesPage(task.ownerSessionId, messageId + "~", 1);
    MaiMessage assistant = task.status == MaiSpecialistTaskStatus::Failed && !existing.empty() &&
                                   existing.front().id == messageId
                               ? existing.front()
                               : MaiMessage{};
    assistant.id = messageId;
    assistant.role = MaiRole::Assistant;
    if (assistant.created == 0) assistant.created = MaiTime::getCurrentTime();
    if (mRuntime->model) {
        assistant.turnId = assistant.id;
        assistant.turnOutcome = MaiTurnOutcome{assistant.id};
    } else {
        // 无主模型的投递只是专业任务通知，其状态属于专业任务账本，不伪造普通轮次。
        assistant.turnId.clear();
        assistant.turnOutcome.reset();
    }
    assistant.completed = 0;
    if (task.status == MaiSpecialistTaskStatus::Failed && !assistant.parts.empty()) {
        const auto* text = std::get_if<MaiTextPart>(&assistant.parts.front().body);
        const bool statusNotice =
            text != nullptr && (text->text.rfind("Image task failed. ", 0) == 0 ||
                                text->text.rfind("Video task failed. ", 0) == 0 ||
                                text->text.rfind("Image task status unavailable. ", 0) == 0 ||
                                text->text.rfind("Video task status unavailable. ", 0) == 0 ||
                                text->text.rfind("Image output unavailable. ", 0) == 0 ||
                                text->text.rfind("Video output unavailable. ", 0) == 0);
        if (statusNotice)
            assistant.parts.resize(1);
        else
            assistant.parts.clear();
    }
    if ((task.status == MaiSpecialistTaskStatus::Failed ||
         task.status == MaiSpecialistTaskStatus::Canceled) &&
        assistant.parts.empty() && !mRuntime->model) {
        MaiMessagePart notice;
        notice.id = MaiIdGenerator::newPartId();
        notice.created = MaiTime::getCurrentTime();
        notice.body = MaiTextPart{task.status == MaiSpecialistTaskStatus::Canceled
                                      ? "The video task was canceled."
                                      : specialistFailureNotice(task)};
        assistant.parts.push_back(std::move(notice));
    }
    mRuntime->store->putMessage(task.ownerSessionId, assistant);
    if (mRuntime->store->lastWriteError()) {
        mRuntime->retire(task.ownerSessionId, turn);
        return;
    }
    mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, task.ownerSessionId, assistant.id);
    if (!mRuntime->model) {
        mRuntime->store->markSpecialistNotified(task.id, task.ownerSessionId, messageId,
                                                MaiTime::getCurrentTime());
        mRuntime->retire(task.ownerSessionId, turn);
        return;
    }
    using Json = nlohmann::json;
    std::uint64_t outputBytes = 0;
    const bool outputAvailable =
        !task.outputPath.empty() &&
        MaiFileSystem::fileSize(MaiFilePath::fromUtf8(task.outputPath), outputBytes) &&
        outputBytes > 0;
    const std::string reply = Json{
        {"specialist", task.specialistName},
        {"task_id", task.id},
        {"status", specialistStatusName(task.status)},
        {"original_intent", task.intent},
        {"input_reference", task.inputReference},
        {"reply", task.finalText},
        {"error", task.errorText},
        {"output_path", task.outputPath},
        {"output_available",
         outputAvailable}}.dump();
    {
        std::lock_guard<std::mutex> lock(turn->steeringMutex);
        turn->id = assistant.id;
        turn->acceptingSteering = true;
    }
    auto dependencies = mRuntime->dependencies(task.ownerSessionId, turn);
    dependencies.specialistReply = reply;
    try {
        turn->worker = std::thread([this, task, turn, dependencies, assistant, messageId] {
            turn->waitReady();
            MaiThread::setCurrentName("mai-child-reply");
            MaiTurnRunner runner(dependencies, task.ownerSessionId, assistant);
            runner.run(turn->cancel);
            if (runner.succeeded() && !turn->cancel.load(std::memory_order_relaxed)) {
                const auto messages =
                    mRuntime->store->listMessagesPage(task.ownerSessionId, messageId + "~", 1);
                if (!messages.empty() && messages.front().id == messageId &&
                    runner.hasVisibleText())
                    mRuntime->store->markSpecialistNotified(task.id, task.ownerSessionId, messageId,
                                                            MaiTime::getCurrentTime());
            } else if (!turn->cancel.load(std::memory_order_relaxed) &&
                       task.status == MaiSpecialistTaskStatus::Failed) {
                const auto messages =
                    mRuntime->store->listMessagesPage(task.ownerSessionId, messageId + "~", 1);
                if (!messages.empty() && messages.front().id == messageId) {
                    MaiMessage fallback = messages.front();
                    MaiMessagePart notice;
                    notice.id = MaiIdGenerator::newPartId();
                    notice.created = MaiTime::getCurrentTime();
                    notice.body = MaiTextPart{specialistFailureNotice(task)};
                    fallback.parts.push_back(std::move(notice));
                    fallback.completed = MaiTime::getCurrentTime();
                    mRuntime->store->putMessage(task.ownerSessionId, fallback);
                    if (!mRuntime->store->lastWriteError()) {
                        mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated,
                                                      task.ownerSessionId, fallback.id);
                        mRuntime->store->markSpecialistNotified(
                            task.id, task.ownerSessionId, messageId, MaiTime::getCurrentTime());
                    }
                }
            }
            mRuntime->retire(task.ownerSessionId, turn);
            mRuntime->markWorkerFinished();
        });
        mRuntime->markWorkerStarted();
        turn->signalReady();
    } catch (...) {
        mRuntime->retire(task.ownerSessionId, turn);
    }
}

std::vector<MaiSession> MaiAgent::listSessions() const {
    // **只给根会话。** 子 Agent 也是会话，但用户没开过它们，
    // 列出来只会让人以为自己漏了什么。要看子 Agent 走 listSubAgents()。
    std::vector<MaiSession> all = mRuntime->store->listSessions();
    std::vector<MaiSession> roots;
    roots.reserve(all.size());
    for (MaiSession& session : all) {
        if (session.isRoot()) roots.push_back(std::move(session));
    }
    return roots;
}

// ── 子 Agent ────────────────────────────────────────────────────

namespace {

// 这个会话直接起过的孩子。
std::vector<MaiSession> childrenOf(const MaiSessionStore& store, const std::string& parentId) {
    std::vector<MaiSession> children;
    for (MaiSession& session : store.listSessions()) {
        if (session.parentId == parentId) children.push_back(std::move(session));
    }
    return children;
}

}  // namespace

MaiResult<std::string> MaiAgent::spawnSubAgent(const std::string& parentSessionId,
                                               const std::string& taskName,
                                               const std::string& prompt) {
    if (prompt.empty()) return {MaiErrorCode::InvalidInput, "the sub-agent needs something to do"};

    MaiSession parent;
    if (!mRuntime->store->getSession(parentSessionId, parent))
        return {MaiErrorCode::NotFound, "session not found"};

    // 深度和数量两条上限，**报错要分得开**：一个是「别再往下分了」，
    // 一个是「先收掉几个」，模型的应对完全不一样。
    if (parent.depth + 1 > mRuntime->options.maxSubAgentDepth) {
        return {MaiErrorCode::InvalidInput,
                "sub-agents are already nested " + std::to_string(parent.depth) +
                    " deep, which is the limit. Do this part of the work yourself."};
    }
    int open = 0;
    for (const MaiSession& child : childrenOf(*mRuntime->store, parentSessionId)) {
        if (mRuntime->closedSubAgents.count(child.id) == 0) ++open;
    }
    if (open >= mRuntime->options.maxOpenSubAgents) {
        return {MaiErrorCode::InvalidInput,
                "there are already " + std::to_string(open) +
                    " sub-agents open, which is the limit. Close the ones you are done with."};
    }

    MaiSession child;
    child.id = MaiIdGenerator::newSessionId();
    child.title = taskName.empty() ? std::string(kMaiDefaultSessionTitle) : taskName;
    // **工作目录继承父的，没有参数能改。** 子能看见的文件因此是父的子集——
    // 这是「子只能比父弱」落到实处的第一条。
    child.directory = parent.directory;
    child.model = parent.model;
    child.reasoningEffort = parent.reasoningEffort;
    child.agent = parent.agent;
    child.parentId = parentSessionId;
    child.depth = parent.depth + 1;
    child.created = MaiTime::getCurrentTime();
    child.updated = child.created;
    mRuntime->store->putSession(child);

    // 注意这里**没有**把父的会话级授权带过去。会话豁免是按 sessionId 记的，
    // 子是新 id，天然不继承——父点过「以后都允许跑 rm」，子照样要重新问。
    // 这条不是刻意写的代码，是数据结构自带的，所以写在这儿免得以后被"顺手"改掉。

    MaiResult<std::string> started = submit(MaiSendPrompt{child.id, prompt});
    if (!started) return started.error();
    return child.id;
}

MaiError MaiAgent::sendToSubAgent(const std::string& parentSessionId,
                                  const std::string& childSessionId, const std::string& prompt) {
    MaiSession child;
    if (!mRuntime->store->getSession(childSessionId, child))
        return MaiError(MaiErrorCode::NotFound, "no such sub-agent");
    // **只能戳自己的孩子。** 不查这一条的话，一个子 Agent 就能拿别人的会话 id
    // 去给别人派活，那是横向越权。
    if (child.parentId != parentSessionId)
        return MaiError(MaiErrorCode::InvalidInput, "that sub-agent belongs to someone else");

    MaiResult<std::string> sent = submit(MaiSendPrompt{childSessionId, prompt});
    return sent ? MaiError() : sent.error();
}

bool MaiAgent::waitForSubAgent(const std::string& parentSessionId,
                               const std::string& childSessionId, MaiMillis timeoutMs,
                               const std::atomic<bool>& cancel) {
    MaiSession child;
    if (!mRuntime->store->getSession(childSessionId, child)) return false;
    if (child.parentId != parentSessionId) return false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::unique_lock<std::mutex> lock(mRuntime->mutex);
    while (mRuntime->active.count(childSessionId) > 0) {
        // 中断时没人会 notify 这个 condvar，所以不能一睡到底，
        // 得醒过来自己查一眼 cancel。和两个闸门一个路子。
        if (cancel.load(std::memory_order_relaxed)) return false;
        if (timeoutMs > 0 && std::chrono::steady_clock::now() >= deadline) return false;
        mRuntime->turnFinished.wait_for(lock, std::chrono::milliseconds(100));
    }
    return true;
}

std::vector<MaiSubAgentInfo> MaiAgent::listSubAgents(const std::string& parentSessionId) {
    std::vector<MaiSubAgentInfo> out;
    for (const MaiSession& child : childrenOf(*mRuntime->store, parentSessionId)) {
        MaiSubAgentInfo info;
        info.sessionId = child.id;
        info.taskName = child.title;
        info.depth = child.depth;
        if (mRuntime->closedSubAgents.count(child.id) > 0) {
            info.status = "closed";
        } else {
            info.status = isBusy(child.id) ? "running" : "idle";
        }
        out.push_back(std::move(info));
    }
    return out;
}

MaiError MaiAgent::closeSubAgent(const std::string& parentSessionId,
                                 const std::string& childSessionId) {
    MaiSession child;
    if (!mRuntime->store->getSession(childSessionId, child))
        return MaiError(MaiErrorCode::NotFound, "no such sub-agent");
    if (child.parentId != parentSessionId)
        return MaiError(MaiErrorCode::InvalidInput, "that sub-agent belongs to someone else");

    submit(MaiInterrupt{childSessionId});
    {
        std::lock_guard<std::mutex> lock(mRuntime->mutex);
        mRuntime->closedSubAgents.insert(childSessionId);
    }
    // **消息不删。** 父之后还要能翻它说过什么，而且用户排障时那段历史是唯一的线索。
    // 收掉只是把名额腾出来。
    return MaiError();
}

std::string MaiAgent::subAgentReport(const std::string& childSessionId) {
    const auto outcome = getTurnOutcome(childSessionId);
    if (outcome) {
        if (outcome.value().status != MaiTurnStatus::Completed) return {};
        MaiMessage message;
        return mRuntime->store->getMessage(childSessionId, outcome.value().resultMessageId, message)
                   ? message.text()
                   : std::string{};
    }
    if (outcome.error().code() != MaiErrorCode::NotSupported) return {};
    // 旧数据没有轮次记录，也只看最新 assistant，不能跳过空正文捡上一轮的答案。
    const std::vector<MaiMessage> messages = mRuntime->store->listMessages(childSessionId);
    for (auto it = messages.rbegin(); it != messages.rend(); ++it) {
        if (it->role != MaiRole::Assistant) continue;
        return it->text();
    }
    return std::string();
}

bool MaiAgent::getSession(const std::string& id, MaiSession& out) const {
    return mRuntime->store->getSession(id, out);
}

MaiResult<std::optional<MaiSessionReadStamp>> MaiAgent::readStoreStamp(
    const std::vector<std::string>& sessionIds) const {
    return mRuntime->store->readStamp(sessionIds);
}

std::vector<MaiMessage> MaiAgent::listMessages(const std::string& sessionId) const {
    return mRuntime->store->listMessages(sessionId);
}

MaiResult<MaiToolCatalogPage> MaiAgent::searchTools(const std::string& sessionId,
                                                    const MaiToolCatalogQuery& query) {
    if (!mRuntime->toolCatalog)
        return {MaiErrorCode::NotSupported, "Tool discovery is disabled by the host."};
    MaiSession session;
    if (!mRuntime->store->getSession(sessionId, session)) {
        if (const auto error = mRuntime->store->lastReadError()) return error;
        return {MaiErrorCode::NotFound, "Tool discovery session does not exist."};
    }
    MaiTurnContext context;
    context.sessionId = sessionId;
    context.workingDirectory = session.directory;
    {
        std::lock_guard<std::mutex> lock(mRuntime->mutex);
        context.model = session.model.empty() ? mRuntime->options.defaultModel : session.model;
        const auto active = mRuntime->active.find(sessionId);
        if (active != mRuntime->active.end()) context.turnId = active->second->id;
    }
    return mRuntime->toolCatalog->search(context, query);
}

MaiResult<std::string> MaiAgent::getSkillInputContext(const std::string& sessionId,
                                                      const std::string& messageId) const {
    MaiMessage source;
    if (!mRuntime->store->getMessage(sessionId, messageId, source)) {
        const auto error = mRuntime->store->lastReadError();
        return error ? MaiResult<std::string>{error}
                     : MaiResult<std::string>{MaiErrorCode::NotFound,
                                              "The source user input is unavailable."};
    }
    if (const auto error = mRuntime->store->lastReadError()) return error;
    if (source.role != MaiRole::User || source.contextImportOrigin)
        return {MaiErrorCode::NotFound, "The source is not an owned user input."};
    return mRuntime->loadSkillInput(sessionId, messageId);
}

MaiResult<MaiModelContextUsage> MaiAgent::getModelContextUsage(const std::string& sessionId) const {
    MaiSession session;
    if (!mRuntime->store->getSession(sessionId, session)) {
        if (const auto error = mRuntime->store->lastReadError()) return error;
        return {MaiErrorCode::NotFound, "Session not found."};
    }
    if (const auto error = mRuntime->store->lastReadError()) return error;
    std::string model = session.model;
    if (model.empty()) {
        std::lock_guard<std::mutex> lock(mRuntime->mutex);
        model = mRuntime->options.defaultModel;
    }
    const auto* client = mRuntime->model.get();
    const auto provider = client ? client->usageProviderForModel(model) : std::string{};
    auto result = maiReadModelContextUsage(*mRuntime->store, sessionId, model, provider);
    if (result && (!client ||
                   result.value().windowTokens != client->contextLimits(model).contextWindowTokens))
        result.value().samplingValid = false;
    return result;
}

MaiResult<MaiTurnOutcome> MaiAgent::getTurnOutcome(const std::string& sessionId,
                                                   const std::string& turnId) const {
    MaiSession session;
    if (!mRuntime->store->getSession(sessionId, session)) {
        if (const auto error = mRuntime->store->lastWriteError()) return error;
        return {MaiErrorCode::NotFound, "Session not found."};
    }
    MaiMessage message;
    const auto metadata = mRuntime->store->readTurnMetadata(sessionId, turnId);
    if (metadata) {
        if (const auto error = mRuntime->store->lastWriteError()) return error;
        message = metadata.value();
    } else if (metadata.error().code() != MaiErrorCode::NotSupported) {
        return metadata.error();
    } else if (!turnId.empty()) {
        if (!mRuntime->store->getMessage(sessionId, turnId, message)) {
            if (const auto error = mRuntime->store->lastWriteError()) return error;
            return {MaiErrorCode::NotFound, "Turn not found in this session."};
        }
    } else {
        std::string before;
        for (;;) {
            const auto page = mRuntime->store->listMessagesPage(sessionId, before, 32);
            if (const auto error = mRuntime->store->lastWriteError()) return error;
            for (const auto& candidate : page) {
                if (candidate.role != MaiRole::Assistant || candidate.contextImportOrigin) continue;
                message = candidate;
                break;
            }
            if (!message.id.empty()) break;
            if (page.size() < 32 || page.back().id == before)
                return {MaiErrorCode::NotFound, "No recorded turn in this session."};
            before = page.back().id;
        }
        if (!message.turnId.empty() && message.turnId != message.id) {
            const auto initialId = message.turnId;
            if (!mRuntime->store->getMessage(sessionId, initialId, message)) {
                if (const auto error = mRuntime->store->lastWriteError()) return error;
                return {MaiErrorCode::NotFound, "The originating turn is unavailable."};
            }
        }
    }
    if (message.role != MaiRole::Assistant || message.contextImportOrigin || !message.turnOutcome ||
        message.turnOutcome->turnId != message.id)
        return {MaiErrorCode::NotSupported, "This message has no recorded turn outcome."};
    const auto& outcome = *message.turnOutcome;
    const bool running = outcome.status == MaiTurnStatus::Running;
    if ((running && outcome.completed != 0) || (!running && outcome.completed <= 0) ||
        (outcome.status == MaiTurnStatus::Completed && outcome.error) ||
        ((outcome.status == MaiTurnStatus::Failed ||
          outcome.status == MaiTurnStatus::Interrupted) &&
         !outcome.error))
        return {MaiErrorCode::Protocol, "The recorded turn outcome is inconsistent."};
    return *message.turnOutcome;
}

MaiResult<MaiTurnOutcome> MaiAgent::subAgentOutcome(const std::string& parentSessionId,
                                                    const std::string& childSessionId) const {
    MaiSession child;
    if (!mRuntime->store->getSession(childSessionId, child)) {
        if (const auto error = mRuntime->store->lastWriteError()) return error;
        return {MaiErrorCode::NotFound, "Sub-agent not found."};
    }
    if (child.parentId != parentSessionId)
        return {MaiErrorCode::InvalidInput, "That sub-agent belongs to another session."};
    return getTurnOutcome(childSessionId);
}

MaiResult<std::string> MaiAgent::subAgentReportForTurn(const std::string& parentSessionId,
                                                       const std::string& childSessionId,
                                                       const std::string& turnId) const {
    MaiSession child;
    if (!mRuntime->store->getSession(childSessionId, child)) {
        if (const auto error = mRuntime->store->lastWriteError()) return error;
        return {MaiErrorCode::NotFound, "Sub-agent not found."};
    }
    if (parentSessionId.empty() || child.parentId != parentSessionId)
        return {MaiErrorCode::InvalidInput, "That sub-agent belongs to another session."};
    if (turnId.empty()) return {MaiErrorCode::InvalidInput, "A recorded turn ID is required."};
    const auto outcome = getTurnOutcome(childSessionId, turnId);
    if (!outcome) return outcome.error();
    if (outcome.value().status == MaiTurnStatus::Running)
        return {MaiErrorCode::Busy, "That turn is still running."};
    if (outcome.value().status != MaiTurnStatus::Completed) return outcome.value().error;
    MaiMessage message;
    if (!mRuntime->store->getMessage(childSessionId, outcome.value().resultMessageId, message)) {
        if (const auto error = mRuntime->store->lastWriteError()) return error;
        return {MaiErrorCode::NotFound, "The recorded result message is unavailable."};
    }
    if (message.role != MaiRole::Assistant || message.contextImportOrigin ||
        message.turnId != turnId)
        return {MaiErrorCode::Protocol, "The result message does not belong to the recorded turn."};
    return message.text();
}

MaiResult<MaiContextImportProgress> MaiAgent::beginContextImport(const MaiContextImportSpec& spec) {
    return contextImportWorker().beginContextImport(spec);
}

MaiResult<MaiContextImportProgress> MaiAgent::appendContextImport(
    const std::string& importId, std::uint64_t sequence,
    const std::vector<MaiContextImportRecord>& records) {
    return contextImportWorker().appendContextImport(importId, sequence, records);
}

MaiResult<MaiContextImportProgress> MaiAgent::commitContextImport(const std::string& importId) {
    return contextImportWorker().commitContextImport(importId);
}

MaiError MaiAgent::abortContextImport(const std::string& importId) {
    return contextImportWorker().abortContextImport(importId);
}

MaiResult<MaiContextImportPurgeResult> MaiAgent::purgeContextImports(const std::string& sessionId,
                                                                     std::size_t maxMessages) {
    return contextImportWorker().purgeContextImports(sessionId, maxMessages);
}

std::vector<MaiMessage> MaiAgent::listMessagesPage(const std::string& sessionId,
                                                   const std::string& beforeId,
                                                   std::size_t limit) const {
    return mRuntime->store->listMessagesPage(sessionId, beforeId, limit);
}

// 展示投影交给存储层，避免 UI 先读出完整模型上下文再丢弃。
std::vector<MaiMessage> MaiAgent::listDisplayMessagesPage(const std::string& sessionId,
                                                          const std::string& beforeId,
                                                          std::size_t limit) const {
    return mRuntime->store->listDisplayMessagesPage(sessionId, beforeId, limit);
}

std::vector<MaiPermissionRequest> MaiAgent::listPendingPermissions() const {
    return mRuntime->permissions->listPending();
}

bool MaiAgent::getMessage(const std::string& sessionId, const std::string& messageId,
                          MaiMessage& out) const {
    return mRuntime->store->getMessage(sessionId, messageId, out);
}

MaiResult<MaiConversationHistoryPage> MaiAgent::readHistory(
    const std::string& sessionId, const MaiConversationHistoryQuery& query) const {
    return maiReadConversationHistory(*mRuntime->store, sessionId, query);
}

MaiResult<MaiContextCheckpointPage> MaiAgent::readContextCheckpoint(
    const std::string& sessionId, const MaiContextCheckpointReadQuery& query) const {
    return maiReadContextCheckpoint(*mRuntime->store, sessionId, query);
}

MaiResult<MaiToolDetailPage> MaiAgent::readToolDetail(const std::string& sessionId,
                                                      const MaiToolDetailQuery& query) const {
    return maiReadToolDetail(*mRuntime->store, sessionId, query);
}

MaiResult<MaiToolOutputPage> MaiAgent::readToolOutput(const std::string& sessionId,
                                                      const MaiToolOutputQuery& query) const {
    return mRuntime->store->readToolOutput(sessionId, query);
}

std::vector<MaiQuestionRequest> MaiAgent::listPendingQuestions() const {
    return mRuntime->questions->listPending();
}

bool MaiAgent::isBusy(const std::string& sessionId) const {
    std::lock_guard<std::mutex> lock(mRuntime->mutex);
    return mRuntime->active.count(sessionId) > 0;
}

MaiResult<std::string> MaiAgent::interruptTurn(const std::string& sessionId,
                                               const std::string& expectedTurnId) {
    std::lock_guard<std::mutex> runtimeLock(mRuntime->mutex);
    const auto found = mRuntime->active.find(sessionId);
    if (found == mRuntime->active.end())
        return {MaiErrorCode::NotFound, "no turn is running for this session"};
    if (!expectedTurnId.empty()) {
        // 专用模型回复先在 Runtime 预占空轮次，再持 steeringMutex 初始化 id；
        // 因而 Runtime 锁单独不能保护此字段。沿 activeTurnId 的 Runtime → steering 锁序读取，
        // 初始化完成后 id 才保持不变。旧无目标 Stop 不读取 id，仍能取消预占中的轮次。
        std::lock_guard<std::mutex> steeringLock(found->second->steeringMutex);
        if (found->second->id != expectedTurnId)
            return {MaiErrorCode::NotFound, "the original turn is no longer active"};
    }
    // Stop also pauses queued inputs; a stale turn-targeted Stop must not pause a later task.
    mRuntime->pausedInputs.insert(sessionId);
    found->second->cancelTask();
    // Keep gate wakeups inside the same Runtime critical section. Their own
    // cancelSession methods only settle entries and notify; they invoke no user
    // callback. A replacement turn cannot enter until both old-turn gates wake.
    mRuntime->permissions->cancelSession(sessionId);
    mRuntime->questions->cancelSession(sessionId);
    return sessionId;
}

std::string MaiAgent::activeTurnId(const std::string& sessionId) const {
    std::lock_guard<std::mutex> runtimeLock(mRuntime->mutex);
    const auto found = mRuntime->active.find(sessionId);
    if (found == mRuntime->active.end()) return {};
    std::lock_guard<std::mutex> steeringLock(found->second->steeringMutex);
    return found->second->id;
}

bool MaiAgent::setApprovalPolicy(MaiApprovalPolicy policy) {
    std::lock_guard<std::mutex> lock(mRuntime->mutex);
    if (!mRuntime->active.empty()) return false;
    mRuntime->options.approvalPolicy = policy;
    return true;
}

MaiApprovalPolicy MaiAgent::approvalPolicy() const {
    std::lock_guard<std::mutex> lock(mRuntime->mutex);
    return mRuntime->options.approvalPolicy;
}

void MaiAgent::waitIdle() {
    std::unique_lock<std::mutex> lock(mRuntime->mutex);
    mRuntime->turnFinished.wait(lock, [this] { return mRuntime->active.empty(); });
}

MaiEventBus& MaiAgent::eventBus() {
    return mRuntime->bus;
}
const MaiEventBus& MaiAgent::eventBus() const {
    return mRuntime->bus;
}

MaiResult<std::string> MaiAgent::submit(const MaiOperation& operation) {
    return std::visit(
        [this](const auto& operation) -> MaiResult<std::string> {
            using T = std::decay_t<decltype(operation)>;

            if constexpr (std::is_same_v<T, MaiCreateSession>) {
                const auto& selectedModel =
                    operation.model.empty() ? mRuntime->options.defaultModel : operation.model;
                if (maiIsRetiredCloudModel(selectedModel))
                    return {MaiErrorCode::InvalidInput,
                            "This model is retired. Select another model."};
                if (!maiIsValidReasoningEffortForModel(selectedModel, operation.reasoningEffort))
                    return {MaiErrorCode::InvalidInput, "Unsupported reasoning effort."};
                if (!operation.model.empty() && mRuntime->model &&
                    !mRuntime->model->wireApiForModel(operation.model))
                    return {MaiErrorCode::InvalidInput, "The selected model is not configured."};
                MaiSession session;
                session.id = MaiIdGenerator::newSessionId();
                session.directory = operation.directory;
                session.title = operation.title.empty() ? kMaiDefaultSessionTitle : operation.title;
                session.model = operation.model;
                session.reasoningEffort = operation.reasoningEffort;
                session.created = MaiTime::getCurrentTime();
                session.updated = session.created;
                mRuntime->store->putSession(session);
                if (const auto error = mRuntime->store->lastWriteError()) return error;
                if (mRuntime->toolCatalog) {
                    const auto error = mRuntime->toolCatalog->initializeNewSession(session.id);
                    if (error) return error;
                }
                mRuntime->emitter.emitSession(MaiEventType::SessionCreated, session.id,
                                              session.title);
                return session.id;

            } else if constexpr (std::is_same_v<T, MaiUpdateSession>) {
                // 空标题仍表示“不改”；显式改名使用与工具相同的跨设备标题契约。
                if (!operation.title.empty()) {
                    const auto valid = maiValidateSessionTitle(operation.title);
                    if (valid) return valid;
                }
                // 允许给历史会话改名或重选可用型号，不允许切回已下架型号。
                if (maiIsRetiredCloudModel(operation.model))
                    return {MaiErrorCode::InvalidInput,
                            "This model is retired. Select another model."};
                if (!operation.model.empty() && mRuntime->model &&
                    !mRuntime->model->wireApiForModel(operation.model))
                    return {MaiErrorCode::InvalidInput, "The selected model is not configured."};
                std::string title;
                bool changed = false;
                MaiError effortError;
                std::string updateField = "title";
                std::unique_lock<std::mutex> runtimeLock(mRuntime->mutex);
                if ((!operation.model.empty() || operation.reasoningEffort.has_value()) &&
                    (mRuntime->active.count(operation.sessionId) ||
                     mRuntime->startingSessions.count(operation.sessionId)))
                    return {MaiErrorCode::Busy,
                            "Stop the target session before changing its model or effort."};
                const bool found =
                    mRuntime->store->mutateSession(operation.sessionId, [&](MaiSession& session) {
                        const auto& selectedModel =
                            operation.model.empty() ? session.model : operation.model;
                        const auto& effectiveModel =
                            selectedModel.empty() ? mRuntime->options.defaultModel : selectedModel;
                        // 显式 effort 严格校验；仅重选型号时才兼容继承来的扩展档位。
                        // 在修改任何字段前确定最终组合，非法输入不能顺带改标题。
                        const std::string effort =
                            operation.reasoningEffort ? *operation.reasoningEffort
                            : !operation.model.empty()
                                ? maiNormalizeReasoningEffortForModel(effectiveModel,
                                                                      session.reasoningEffort)
                                : session.reasoningEffort;
                        if ((operation.reasoningEffort || !operation.model.empty()) &&
                            !maiIsValidReasoningEffortForModel(effectiveModel, effort)) {
                            effortError = {MaiErrorCode::InvalidInput,
                                           "Unsupported reasoning effort."};
                            return;
                        }
                        // 标题与显式命名标记在同一次存储 mutation 中写入；Titler 的锁内复查
                        // 因此不会在当前轮收尾时把有效的占位同名标题覆盖掉。
                        if (!operation.title.empty() &&
                            (session.title != operation.title || !session.titleEdited)) {
                            session.title = operation.title;
                            session.titleEdited = true;
                            changed = true;
                        }
                        if (!operation.model.empty() && session.model != operation.model) {
                            session.model = operation.model;
                            changed = true;
                            updateField.clear();
                        }
                        if (session.reasoningEffort != effort) {
                            session.reasoningEffort = effort;
                            changed = true;
                            updateField.clear();
                        }
                        if (!operation.agent.empty() && session.agent != operation.agent) {
                            session.agent = operation.agent;
                            changed = true;
                            updateField.clear();
                        }
                        if (!operation.directory.empty() &&
                            session.directory != operation.directory) {
                            session.directory = operation.directory;
                            changed = true;
                            // 同一次 mutation 可同时改名/模型；工作区变化必须优先撤销旧授权。
                            updateField = "workspace";
                        }
                        if (changed) session.updated = MaiTime::getCurrentTime();
                        title = session.title;
                    });
                if (!found) return {MaiErrorCode::NotFound, "session not found"};
                if (effortError) return effortError;
                const auto persisted = mRuntime->store->lastWriteError();
                if (persisted) return persisted;
                if (!changed) return operation.sessionId;
                runtimeLock.unlock();
                mRuntime->emitter.emitSession(MaiEventType::SessionUpdated, operation.sessionId,
                                              title, updateField);
                return operation.sessionId;

            } else if constexpr (std::is_same_v<T, MaiDeleteSession>) {
                {
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    if (mRuntime->active.count(operation.sessionId) ||
                        mRuntime->startingSessions.count(operation.sessionId))
                        return {MaiErrorCode::Busy,
                                "a turn is still running; interrupt it before deleting"};
                    if (!mRuntime->store->removeSession(operation.sessionId))
                        return {MaiErrorCode::NotFound, "session not found"};
                    mRuntime->forgetSkills(operation.sessionId);
                    mRuntime->inputQueues.erase(operation.sessionId);
                    mRuntime->loadedInputQueues.erase(operation.sessionId);
                    mRuntime->pausedInputs.erase(operation.sessionId);
                }
                // 会话没了，它还在等的授权就没意义了；"本会话都允许"也要一起清掉，
                // 否则以后建一个同 id 的会话会白捡上一个的授权。
                mRuntime->permissions->cancelSession(operation.sessionId);
                mRuntime->permissions->forgetSession(operation.sessionId);
                const MaiError cleanup = mRuntime->tools
                                             ? mRuntime->tools->closeSession(operation.sessionId)
                                             : MaiError{};
                mRuntime->emitter.emitSession(MaiEventType::SessionDeleted, operation.sessionId);
                if (cleanup)
                    return MaiError(
                        cleanup.code(),
                        "session was deleted, but tool cleanup failed: " + cleanup.message());
                return operation.sessionId;

            } else if constexpr (std::is_same_v<T, MaiClearMessages>) {
                std::string title;
                {
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    if (mRuntime->active.count(operation.sessionId) ||
                        mRuntime->startingSessions.count(operation.sessionId))
                        return {MaiErrorCode::Busy,
                                "a turn is still running; interrupt it before clearing"};
                    if (!mRuntime->store->clearMessages(operation.sessionId))
                        return {MaiErrorCode::NotFound, "session not found"};
                    mRuntime->forgetSkills(operation.sessionId);
                    // 清历史也撤销旧输入队列，不能在下一次发送时把已清掉的消息写回。
                    mRuntime->inputQueues.erase(operation.sessionId);
                    mRuntime->loadedInputQueues.erase(operation.sessionId);
                    mRuntime->pausedInputs.erase(operation.sessionId);

                    // 标题是拿第一句话起的。记录清了标题还留着的话，头部会一直挂着一句
                    // 已经不存在的对话——所以一起清掉，让下一轮重新起名。
                    mRuntime->store->mutateSession(operation.sessionId, [](MaiSession& session) {
                        session.title.clear();
                        session.titleEdited = false;
                        session.updated = MaiTime::getCurrentTime();
                    });
                }

                // **不逐条发 MessageRemoved。** 历史可能有几百条，那是几百条事件，
                // 而界面要做的只有一件事：把列表清空。发一条会话级的更新，
                // 界面照常去 listMessages 拉全量（这次拉到的是空的）。
                mRuntime->emitter.emitSession(MaiEventType::SessionUpdated, operation.sessionId,
                                              title, "clear");
                return operation.sessionId;

            } else if constexpr (std::is_same_v<T, MaiSteerPrompt>) {
                if (operation.requestId.empty() || operation.requestId.size() > 128 ||
                    !std::all_of(operation.requestId.begin(), operation.requestId.end(),
                                 [](unsigned char byte) { return byte >= 0x21 && byte <= 0x7e; }))
                    return {MaiErrorCode::InvalidInput, "requestId must be 1..128 ASCII bytes"};
                if (operation.turnId.empty() || operation.turnId.size() > 128)
                    return {MaiErrorCode::InvalidInput, "turnId is required"};
                const bool hasText = std::any_of(
                    operation.text.begin(), operation.text.end(), [](unsigned char byte) {
                        return byte != ' ' && byte != '\t' && byte != '\n' && byte != '\r' &&
                               byte != '\f' && byte != '\v';
                    });
                if (!hasText && operation.images.empty() && operation.videos.empty())
                    return {MaiErrorCode::InvalidInput, "text or media is required"};
                if (operation.text.size() > 64 * 1024 || operation.images.size() > 10 ||
                    operation.videos.size() > 10)
                    return {MaiErrorCode::InvalidInput, "steering input exceeds its size limit"};
                const auto validMedia = [](const auto& media) {
                    return !media.path.empty() && media.path.size() <= 8192 &&
                           !media.mimeType.empty() && media.mimeType.size() <= 256;
                };
                if (!std::all_of(operation.images.begin(), operation.images.end(), validMedia) ||
                    !std::all_of(operation.videos.begin(), operation.videos.end(), validMedia))
                    return {MaiErrorCode::InvalidInput, "invalid steering media reference"};
                MaiSession session;
                if (!mRuntime->store->getSession(operation.sessionId, session))
                    return {MaiErrorCode::NotFound, "session not found"};
                // 保留旧会话，用户明确重选前不要落入队消息或发起请求。
                if (maiIsRetiredCloudModel(session.model.empty() ? mRuntime->options.defaultModel
                                                                 : session.model))
                    return {MaiErrorCode::InvalidInput,
                            "This model is retired. Select another model."};

                MaiMessage quoted;
                if (!operation.quotedMessageId.empty()) {
                    if (operation.quotedMessageId.rfind("msg_", 0) != 0 ||
                        operation.quotedMessageId.size() > 128)
                        return {MaiErrorCode::InvalidInput, "invalid quoted message ID"};
                    const auto page = mRuntime->store->listMessagesPage(
                        operation.sessionId, operation.quotedMessageId + "~", 1);
                    if (page.empty() || page.front().id != operation.quotedMessageId)
                        return {MaiErrorCode::NotFound,
                                "quoted message was not found in this conversation"};
                    quoted = page.front();
                }
                const std::string fingerprint = steeringFingerprint(operation);
                if (fingerprint.size() > 256 * 1024)
                    return {MaiErrorCode::InvalidInput, "steering input exceeds its size limit"};
                MaiMessage user;
                {
                    // 固定锁序 Runtime → turn。工作线程只取 turn 锁，广播永远在锁外，
                    // 订阅者因此仍能重入查询和 submit，不会被同步事件总线锁死。
                    std::lock_guard<std::mutex> runtimeLock(mRuntime->mutex);
                    const auto matches = [&](const SteeringReceipt& receipt) {
                        return receipt.sessionId == operation.sessionId &&
                               receipt.turnId == operation.turnId &&
                               receipt.requestId == operation.requestId;
                    };
                    const auto recent = std::find_if(mRuntime->recentSteering.begin(),
                                                     mRuntime->recentSteering.end(), matches);
                    if (recent != mRuntime->recentSteering.end()) {
                        if (recent->fingerprint != fingerprint)
                            return {MaiErrorCode::InvalidInput,
                                    "requestId was already used for different steering input"};
                        return recent->messageId;
                    }
                    const auto found = mRuntime->active.find(operation.sessionId);
                    if (found == mRuntime->active.end())
                        return {MaiErrorCode::NotFound, "no turn is running for this session"};
                    ActiveTurn& turn = *found->second;
                    std::lock_guard<std::mutex> steeringLock(turn.steeringMutex);
                    const auto accepted = std::find_if(turn.steeringReceipts.begin(),
                                                       turn.steeringReceipts.end(), matches);
                    if (accepted != turn.steeringReceipts.end()) {
                        if (accepted->fingerprint != fingerprint)
                            return {MaiErrorCode::InvalidInput,
                                    "requestId was already used for different steering input"};
                        return accepted->messageId;
                    }
                    if (turn.id != operation.turnId)
                        return {MaiErrorCode::InvalidInput, "the target turn is no longer active"};
                    if (turn.cancel.load(std::memory_order_relaxed))
                        return {MaiErrorCode::Canceled, "the target turn is stopping"};
                    if (!turn.acceptingSteering)
                        return {MaiErrorCode::Busy, "the target turn is finishing"};
                    if (turn.steeringReceipts.size() >= 64)
                        return {MaiErrorCode::Busy, "the target turn reached its steering limit"};
                    // 必须在幂等查重之后、创建用户消息之前背压；拒绝不能占用 requestId，
                    // 也不能为了张数预算把已接受而尚未见到的图片静默降为历史路径描述。
                    if (turn.pendingSteeringImageCount + operation.images.size() > 10)
                        return {MaiErrorCode::Busy,
                                "the pending steering group reached its 10-image limit"};
                    // 与目录变更共用 Runtime 锁；准备完成到普通 submit 之间的旧工作区
                    // 不能仅靠迟到的 SessionUpdated 通知发现。先查幂等凭据，再核新增输入。
                    if (!operation.expectedDirectory.empty() &&
                        (!mRuntime->store->getSession(operation.sessionId, session) ||
                         session.directory != operation.expectedDirectory))
                        return {MaiErrorCode::InvalidInput,
                                "the expected session directory changed"};
                    user.id = MaiIdGenerator::newMessageId();
                    user.role = MaiRole::User;
                    user.created = MaiTime::getCurrentTime();
                    user.completed = user.created;
                    const auto addPart = [&](MaiMessagePartBody body) {
                        MaiMessagePart part;
                        part.id = MaiIdGenerator::newPartId();
                        part.created = user.created;
                        part.body = std::move(body);
                        user.parts.push_back(std::move(part));
                    };
                    if (!operation.quotedMessageId.empty())
                        addPart(MaiQuotePart{operation.quotedMessageId, quotedPreview(quoted)});
                    if (!operation.text.empty()) addPart(MaiTextPart{operation.text});
                    for (const auto& image : operation.images)
                        addPart(MaiImagePart{image.path, image.mimeType});
                    for (const auto& video : operation.videos) addPart(video);
                    turn.pendingSteering.push_back(user.id);
                    turn.pendingSteeringImageCount += operation.images.size();
                    mRuntime->store->putMessage(operation.sessionId, user);
                    mRuntime->store->mutateSession(operation.sessionId, [](MaiSession& value) {
                        value.updated = MaiTime::getCurrentTime();
                    });
                    if (const MaiError error = mRuntime->store->lastWriteError()) {
                        turn.acceptingSteering = false;
                        return error;
                    }
                    SteeringReceipt receipt{operation.sessionId, operation.turnId,
                                            operation.requestId, fingerprint, user.id};
                    turn.steeringReceipts.push_back(receipt);
                    mRuntime->recentSteering.push_back(std::move(receipt));
                    if (mRuntime->recentSteering.size() > 128) mRuntime->recentSteering.pop_front();
                    // 只有已持久接收的输入才中断当前采样；幂等重发不会再次触发。
                    if (turn.samplingCancel)
                        turn.samplingCancel->store(true, std::memory_order_relaxed);
                }
                mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, operation.sessionId,
                                              user.id);
                mRuntime->emitter.emitSession(MaiEventType::SessionUpdated, operation.sessionId, {},
                                              "input");
                return user.id;

            } else if constexpr (std::is_same_v<T, MaiEnqueuePrompt>) {
                if (!operation.prompt.expectedDirectory.empty())
                    return {MaiErrorCode::InvalidInput,
                            "directory guards require direct send or steering input"};
                const auto& prompt = operation.prompt;
                if (operation.requestId.empty() || operation.requestId.size() > 128 ||
                    !std::all_of(operation.requestId.begin(), operation.requestId.end(),
                                 [](unsigned char c) { return c >= 0x21 && c <= 0x7e; }))
                    return {MaiErrorCode::InvalidInput, "requestId must be 1..128 ASCII bytes"};
                const bool hasText = std::any_of(prompt.text.begin(), prompt.text.end(),
                                                 [](unsigned char c) { return !std::isspace(c); });
                if ((!hasText && prompt.images.empty() && prompt.videos.empty()) ||
                    prompt.text.size() > 64 * 1024 || prompt.images.size() > 10 ||
                    prompt.videos.size() > 10)
                    return {MaiErrorCode::InvalidInput,
                            "text or media is required within input limits"};
                const auto validMedia = [](const auto& item) {
                    return !item.path.empty() && item.path.size() <= 8192 &&
                           !item.mimeType.empty() && item.mimeType.size() <= 256;
                };
                if (!std::all_of(prompt.images.begin(), prompt.images.end(), validMedia) ||
                    !std::all_of(prompt.videos.begin(), prompt.videos.end(), validMedia))
                    return {MaiErrorCode::InvalidInput, "invalid input media reference"};
                MaiSession session;
                if (!mRuntime->store->getSession(prompt.sessionId, session))
                    return {MaiErrorCode::NotFound, "session not found"};
                MaiMessage quoted;
                if (!prompt.quotedMessageId.empty()) {
                    if (prompt.quotedMessageId.rfind("msg_", 0) != 0 ||
                        prompt.quotedMessageId.size() > 128)
                        return {MaiErrorCode::InvalidInput, "invalid quoted message ID"};
                    const auto page = mRuntime->store->listMessagesPage(
                        prompt.sessionId, prompt.quotedMessageId + "~", 1);
                    if (page.empty() || page.front().id != prompt.quotedMessageId)
                        return {MaiErrorCode::NotFound,
                                "quoted message was not found in this conversation"};
                    quoted = page.front();
                }
                MaiMessage user;
                user.role = MaiRole::User;
                user.inputRequestId = operation.requestId;
                user.pendingInput = true;
                user.created = user.completed = MaiTime::getCurrentTime();
                const auto add = [&](MaiMessagePartBody body) {
                    user.parts.push_back(
                        {MaiIdGenerator::newPartId(), std::move(body), user.created});
                };
                if (!prompt.quotedMessageId.empty())
                    add(MaiQuotePart{prompt.quotedMessageId, quotedPreview(quoted)});
                if (!prompt.text.empty()) add(MaiTextPart{prompt.text});
                for (const auto& image : prompt.images)
                    add(MaiImagePart{image.path, image.mimeType});
                for (const auto& video : prompt.videos) add(video);
                std::shared_ptr<ActiveTurn> started;
                MaiMessage assistant;
                MaiError startError;
                bool duplicate = false;
                {
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    if (mRuntime->stopping)
                        return {MaiErrorCode::Canceled, "the Agent is stopping"};
                    if (mRuntime->contextCommittingSessions.count(prompt.sessionId))
                        return {MaiErrorCode::Busy, "External context is being published."};
                    if (!mRuntime->store->getSession(prompt.sessionId, session))
                        return {MaiErrorCode::NotFound, "session not found"};
                    MaiMessage previous;
                    if (mRuntime->store->getInputMessage(prompt.sessionId, operation.requestId,
                                                         previous)) {
                        if (inputFingerprint(previous) != inputFingerprint(user))
                            return {MaiErrorCode::InvalidInput,
                                    "requestId was already used for different input"};
                        if (!previous.pendingInput) return previous.id;
                        user = std::move(previous);
                        duplicate = true;
                    }
                    if (const auto error = mRuntime->store->lastWriteError()) return error;
                    auto& queue = mRuntime->inputQueues[prompt.sessionId];
                    if (!mRuntime->loadedInputQueues.count(prompt.sessionId)) {
                        const auto pending = mRuntime->store->listQueuedInputs(prompt.sessionId);
                        if (const auto error = mRuntime->store->lastWriteError()) return error;
                        queue.assign(pending.begin(), pending.end());
                        mRuntime->loadedInputQueues.insert(prompt.sessionId);
                    }
                    if (!duplicate) {
                        if (queue.size() >= 256)
                            return {MaiErrorCode::Busy, "the session input inbox is full"};
                        user.id = MaiIdGenerator::newMessageId();
                        mRuntime->store->putMessage(prompt.sessionId, user);
                        if (const auto error = mRuntime->store->lastWriteError()) return error;
                        queue.push_back(user);
                    }
                    mRuntime->pausedInputs.erase(prompt.sessionId);
                    const auto active = mRuntime->active.find(prompt.sessionId);
                    if (active != mRuntime->active.end())
                        mRuntime->offerInputsLocked(prompt.sessionId, active->second);
                    else
                        started = mRuntime->startInputTurnLocked(prompt.sessionId, assistant);
                    startError = mRuntime->store->lastWriteError();
                }
                mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, prompt.sessionId,
                                              user.id);
                mRuntime->emitter.emitSession(MaiEventType::SessionUpdated, prompt.sessionId, {},
                                              "input");
                if (started) {
                    // 持久化接收入口与直接发送共用开始事件，避免只有消息、没有等待状态。
                    mRuntime->emitter.emitTurnStarted(prompt.sessionId, started->id);
                    mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, prompt.sessionId,
                                                  assistant.id);
                    started->signalReady();
                } else if (startError)
                    mRuntime->emitter.emitSession(MaiEventType::SessionError, prompt.sessionId,
                                                  startError.message());
                return user.id;

            } else if constexpr (std::is_same_v<T, MaiSendPrompt>) {
                if (operation.text.empty() && operation.images.empty() && operation.videos.empty())
                    return {MaiErrorCode::InvalidInput, "text or media is required"};

                MaiSession session;
                if (!mRuntime->store->getSession(operation.sessionId, session))
                    return {MaiErrorCode::NotFound, "session not found"};

                // 保留旧会话，用户明确重选前不要落入队消息或发起请求。
                if (maiIsRetiredCloudModel(session.model.empty() ? mRuntime->options.defaultModel
                                                                 : session.model))
                    return {MaiErrorCode::InvalidInput,
                            "This model is retired. Select another model."};

                MaiMessage quoted;
                if (!operation.quotedMessageId.empty()) {
                    if (operation.quotedMessageId.rfind("msg_", 0) != 0)
                        return {MaiErrorCode::InvalidInput, "invalid quoted message ID"};
                    const auto page = mRuntime->store->listMessagesPage(
                        operation.sessionId, operation.quotedMessageId + "~", 1);
                    if (page.empty() || page.front().id != operation.quotedMessageId)
                        return {MaiErrorCode::NotFound,
                                "quoted message was not found in this conversation"};
                    quoted = page.front();
                }

                struct StartingReservation {
                    Runtime* runtime;
                    std::string sessionId;
                    bool armed = false;
                    ~StartingReservation() {
                        if (armed) {
                            std::lock_guard<std::mutex> lock(runtime->mutex);
                            runtime->startingSessions.erase(sessionId);
                        }
                    }
                } reservation{mRuntime.get(), operation.sessionId};
                {
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    if (mRuntime->contextCommittingSessions.count(operation.sessionId) ||
                        (mRuntime->options.rejectWhenBusy &&
                         (mRuntime->active.count(operation.sessionId) ||
                          mRuntime->startingSessions.count(operation.sessionId))))
                        return {MaiErrorCode::Busy, "a turn is already running for this session"};
                    mRuntime->startingSessions.insert(operation.sessionId);
                    reservation.armed = true;
                }

                // 用户消息先落库并广播，界面立刻看到自己发的话。
                MaiMessage user;
                user.id = MaiIdGenerator::newMessageId();
                user.role = MaiRole::User;
                user.created = MaiTime::getCurrentTime();
                user.completed = user.created;
                if (!operation.quotedMessageId.empty()) {
                    MaiMessagePart quote;
                    quote.id = MaiIdGenerator::newPartId();
                    quote.body = MaiQuotePart{operation.quotedMessageId, quotedPreview(quoted)};
                    quote.created = user.created;
                    user.parts.push_back(std::move(quote));
                }
                if (!operation.text.empty()) {
                    MaiMessagePart up;
                    up.id = MaiIdGenerator::newPartId();
                    up.body = MaiTextPart{operation.text};
                    up.created = user.created;
                    user.parts.push_back(std::move(up));
                }
                for (const auto& image : operation.images) {
                    MaiMessagePart imagePart;
                    imagePart.id = MaiIdGenerator::newPartId();
                    imagePart.body = MaiImagePart{image.path, image.mimeType};
                    imagePart.created = user.created;
                    user.parts.push_back(std::move(imagePart));
                }
                for (const auto& video : operation.videos) {
                    MaiMessagePart videoPart;
                    videoPart.id = MaiIdGenerator::newPartId();
                    videoPart.body = video;
                    videoPart.created = user.created;
                    user.parts.push_back(std::move(videoPart));
                }
                {
                    // CAS 与首条用户消息保存是同一受理边界，广播必须留在锁外。
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    if (!operation.expectedDirectory.empty() &&
                        (!mRuntime->store->getSession(operation.sessionId, session) ||
                         session.directory != operation.expectedDirectory))
                        return {MaiErrorCode::InvalidInput,
                                "the expected session directory changed"};
                    mRuntime->store->putMessage(operation.sessionId, user);
                    if (const auto error = mRuntime->store->lastWriteError()) return error;
                }
                mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, operation.sessionId,
                                              user.id);

                // assistant 消息此刻就建好，后续 delta 都挂在它下面。
                MaiMessage assistant;
                assistant.id = MaiIdGenerator::newMessageId();
                assistant.role = MaiRole::Assistant;
                assistant.created = MaiTime::getCurrentTime();
                assistant.turnId = assistant.id;
                assistant.turnOutcome = MaiTurnOutcome{assistant.id};
                mRuntime->store->putMessage(operation.sessionId, assistant);
                mRuntime->emitter.emitMessage(MaiEventType::MessageUpdated, operation.sessionId,
                                              assistant.id);

                mRuntime->store->mutateSession(operation.sessionId, [](MaiSession& sess) {
                    sess.updated = MaiTime::getCurrentTime();
                });

                auto turn = std::make_shared<ActiveTurn>();
                turn->id = assistant.id;
                turn->acceptingSteering = true;
                {
                    std::lock_guard<std::mutex> lock(mRuntime->mutex);
                    mRuntime->active[operation.sessionId] = turn;
                    mRuntime->startingSessions.erase(operation.sessionId);
                    reservation.armed = false;
                    mRuntime->offerInputsLocked(operation.sessionId, turn);
                }

                // 所有入口共用受理后的开始通知；在锁外、工作线程前发布，
                // 保证宿主先看到等待状态，再收到任何模型/工具输出。
                mRuntime->emitter.emitTurnStarted(operation.sessionId, turn->id);

                // 单独线程跑，submit 立刻返回——同步等会让 HTTP 请求挂几十秒。
                const std::string sessionId = operation.sessionId;
                auto dependencies = mRuntime->dependencies(sessionId, turn);
                turn->worker = std::thread([this, sessionId, turn, dependencies, assistant] {
                    turn->waitReady();
                    // 给线程起名字。抓 dump 或者挂调试器时，
                    // 一堆并发的轮次才分得清谁是谁——否则只有一串线程 ID。Linux 上限 15 字节，
                    // 所以名字要短。
                    MaiThread::setCurrentName("mai-turn");
                    MaiTurnRunner runner(dependencies, sessionId, assistant);
                    runner.run(turn->cancel);
                    mRuntime->retire(sessionId, turn);
                    mRuntime->markWorkerFinished();
                });
                mRuntime->markWorkerStarted();
                turn->signalReady();
                return assistant.id;

            } else if constexpr (std::is_same_v<T, MaiInterrupt>) {
                return interruptTurn(operation.sessionId, {});

            } else if constexpr (std::is_same_v<T, MaiReplyQuestion>) {
                if (operation.questionId.empty())
                    return {MaiErrorCode::InvalidInput, "questionId is required"};
                std::unique_lock<std::mutex> owner(mRuntime->mutex, std::defer_lock);
                if (!operation.expectedDirectory.empty()) {
                    owner.lock();
                    const auto pending = mRuntime->questions->listPending();
                    const auto found = std::find_if(pending.begin(), pending.end(),
                                                    [&](const MaiQuestionRequest& request) {
                                                        return request.id == operation.questionId;
                                                    });
                    if (found == pending.end())
                        return {MaiErrorCode::NotFound, "question is no longer pending"};
                    MaiSession session;
                    if (!mRuntime->store->getSession(found->sessionId, session) ||
                        session.directory != operation.expectedDirectory)
                        return {MaiErrorCode::InvalidInput,
                                "the expected session directory changed"};
                }
                // 找不到就是找不到：界面重复回答、或者对着已经被中断的提问回答，
                // 都会走到这里。不是故障，但也不能假装成功。
                if (!mRuntime->questions->reply(operation.questionId, operation.answer))
                    return {MaiErrorCode::NotFound, "question is no longer pending"};
                return operation.questionId;

            } else if constexpr (std::is_same_v<T, MaiReplyPermission>) {
                if (operation.permissionId.empty())
                    return {MaiErrorCode::InvalidInput, "permissionId is required"};
                std::unique_lock<std::mutex> owner(mRuntime->mutex, std::defer_lock);
                if (!operation.expectedDirectory.empty()) {
                    owner.lock();
                    const auto pending = mRuntime->permissions->listPending();
                    const auto found = std::find_if(pending.begin(), pending.end(),
                                                    [&](const MaiPermissionRequest& request) {
                                                        return request.id == operation.permissionId;
                                                    });
                    if (found == pending.end())
                        return {MaiErrorCode::NotFound, "permission request is no longer pending"};
                    MaiSession session;
                    if (!mRuntime->store->getSession(found->sessionId, session) ||
                        session.directory != operation.expectedDirectory)
                        return {MaiErrorCode::InvalidInput,
                                "the expected session directory changed"};
                }
                // 找不到就是找不到：界面重复点、或者对着已经被中断的请求点，都会走到这里。
                // 不是故障，但也不能假装成功——界面要据此把那个已经过期的对话框收掉。
                if (!mRuntime->permissions->reply(operation.permissionId, operation.decision))
                    return {MaiErrorCode::NotFound, "permission request is no longer pending"};
                // permission.replied 由等在闸门上的那一轮发出（只有它知道请求的全貌）。
                // 这里只负责放行，不重复广播。
                return operation.permissionId;

            } else {
                return {MaiErrorCode::Internal, "unhandled operation"};
            }
        },
        operation);
}
