// 文件作用：定义 Agent 工具接口、参数和执行结果。
// 主要实现：approvalKey、approvalKeys、requiresApproval；对应公开接口中的状态和错误处理。
#include "MaiTool.h"

#include <algorithm>
#include <exception>

#include "MaiFilePath.h"
#include "MaiFileSystem.h"
#include "MaiProcess.h"
#include "MaiCurlTools.h"
#include "MaiFileTools.h"
#include "MaiApplyPatchTool.h"
#include "MaiAgentSendFileTool.h"
#include "MaiLlamaTools.h"
#include "MaiOpenSslTool.h"
#include "MaiOpenSslCliTool.h"
#include "MaiSystemResourcesTool.h"
#include "MaiNetworkIpTool.h"
#include "MaiQuestionTool.h"
#include "MaiSessionTools.h"
#include "MaiScreenshot.h"
#include "MaiScreenshotTool.h"
#include "MaiExecCommandTool.h"
#include "MaiToolOutputTool.h"
#include "MaiToolHelp.h"
#include "MaiSubAgentTools.h"
#include "MaiTimeTool.h"
#include "MaiTodoWriteTool.h"
#include "MaiViewImageTool.h"
#include "MaiZlibTool.h"

// ── MaiToolContext ──────────────────────────────────────────────

bool MaiToolContext::isCanceled() const {
    return cancel != nullptr && cancel->load(std::memory_order_relaxed);
}

std::string MaiToolContext::resolvePath(const std::string& candidate) const {
    if (root.empty() || candidate.empty()) return {};
    const MaiFilePath rootPath = MaiFilePath::fromUtf8(root);
    MaiFilePath target = MaiFilePath::fromUtf8(candidate);
    if (!target.isAbsolute()) target = rootPath.append(target);
    if (allowOutsideWorkingDirectory) return MaiFileSystem::resolve(target).toUtf8();
    const std::string& boundary = fileAccessRoot.empty() ? root : fileAccessRoot;
    return maiResolvePathWithinRoot(boundary, target.toUtf8());
}

// ── MaiToolResult ───────────────────────────────────────────────

MaiToolResult MaiToolResult::success(std::string output, bool truncated) {
    MaiToolResult result;
    result.mOutput = std::move(output);
    result.mTruncated = truncated;
    return result;
}

MaiToolResult MaiToolResult::successWithImages(std::string output,
                                               std::vector<MaiToolImage> images) {
    MaiToolResult result;
    result.mOutput = std::move(output);
    result.mImages = std::move(images);
    return result;
}

MaiToolResult MaiToolResult::failure(MaiErrorCode code, std::string message, bool truncated) {
    MaiToolResult result;
    result.mError = MaiError::make(code, std::move(message));
    result.mTruncated = truncated;
    return result;
}

const std::string& MaiToolResult::output() const {
    return mOutput;
}

const std::vector<MaiToolImage>& MaiToolResult::images() const {
    return mImages;
}

const MaiError& MaiToolResult::error() const {
    return mError;
}

const std::optional<MaiToolExecution>& MaiToolResult::execution() const {
    return mExecution;
}

MaiToolResult& MaiToolResult::withExecution(MaiToolExecution execution) {
    mExecution = std::move(execution);
    return *this;
}

bool MaiToolResult::isTruncated() const {
    return mTruncated;
}

bool MaiToolResult::hasError() const {
    return mError.hasError();
}

// ── MaiTool ─────────────────────────────────────────────────────

std::string MaiTool::approvalKey(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return name();
}

std::vector<std::string> MaiTool::approvalKeys(const std::string& argumentsJson,
                                               const MaiToolContext& context) const {
    (void)context;
    return {approvalKey(argumentsJson)};
}

bool MaiTool::requiresWorkingDirectory(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return true;
}

bool MaiTool::requiresApproval(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return false;
}

bool MaiTool::requiresPerCallApproval(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return false;
}

bool MaiTool::requiresMandatoryApproval(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return false;
}

bool MaiTool::requiresPaidApproval(const std::string& argumentsJson) const {
    (void)argumentsJson;
    return false;
}

std::optional<MaiSpecialistInfo> MaiTool::specialistInfo() const {
    return std::nullopt;
}

bool MaiTool::isAvailableForModel(const std::string& model) const {
    (void)model;
    return true;
}

MaiError MaiTool::onTurnFinished(const std::string& sessionId, const std::string& turnId) {
    (void)sessionId;
    (void)turnId;
    return {};
}
MaiError MaiTool::onSessionClosed(const std::string&) {
    return {};
}
MaiError MaiTool::onAgentShutdown() {
    return {};
}

const char* maiSpecialistCapabilityStatusToString(MaiSpecialistCapabilityStatus status) {
    // 能力状态是给主模型的可执行性信号：available 已验证可用；
    // implemented_unverified 已接线待实测；not_configured 缺账号配置；
    // not_implemented 没有工具路径；upload_not_configured 只缺上传通道；
    // temporarily_disabled 是产品策略暂停，不能靠重试或补配置恢复。
    // 不得把“模型理论上支持”直接翻译成 available。
    switch (status) {
        case MaiSpecialistCapabilityStatus::Available: return "available";
        case MaiSpecialistCapabilityStatus::ImplementedUnverified: return "implemented_unverified";
        case MaiSpecialistCapabilityStatus::NotConfigured: return "not_configured";
        case MaiSpecialistCapabilityStatus::NotImplemented: return "not_implemented";
        case MaiSpecialistCapabilityStatus::UploadNotConfigured: return "upload_not_configured";
        case MaiSpecialistCapabilityStatus::TemporarilyDisabled: return "temporarily_disabled";
    }
    return "not_implemented";
}

// ── MaiToolRegistry ─────────────────────────────────────────────

MaiToolSpec MaiTool::specForModel(const std::string&) const {
    return {name(), description(), parametersSchema()};
}

MaiToolExecutionMode MaiTool::executionMode() const {
    return MaiToolExecutionMode::Exclusive;
}

void MaiToolRegistry::add(std::unique_ptr<MaiTool> tool) {
    if (!tool) return;
    const std::string name = tool->name();
    mInternalNames.erase(name);
    // 同名覆盖：注册表里不该出现两个同名工具，模型按名字调，撞了就不确定跑哪个。
    auto existing = std::find_if(
        mTools.begin(), mTools.end(),
        [&](const std::unique_ptr<MaiTool>& candidate) { return candidate->name() == name; });
    if (existing != mTools.end()) {
        *existing = std::move(tool);
        return;
    }
    mTools.push_back(std::move(tool));
}

void MaiToolRegistry::addInternal(std::unique_ptr<MaiTool> tool) {
    if (!tool) return;
    const std::string name = tool->name();
    add(std::move(tool));
    mInternalNames.insert(name);
}

MaiTool* MaiToolRegistry::find(const std::string& name) const {
    auto hit = std::find_if(
        mTools.begin(), mTools.end(),
        [&](const std::unique_ptr<MaiTool>& candidate) { return candidate->name() == name; });
    return hit == mTools.end() ? nullptr : hit->get();
}

MaiTool* MaiToolRegistry::findForModel(const std::string& name, const std::string& model) const {
    MaiTool* tool = mInternalNames.count(name) == 0 ? find(name) : nullptr;
    return tool && tool->isAvailableForModel(model) ? tool : nullptr;
}

bool MaiToolRegistry::isEmpty() const {
    return mTools.size() == mInternalNames.size();
}

std::vector<MaiToolSpec> MaiToolRegistry::specs(const std::string& model) const {
    std::vector<MaiToolSpec> out;
    out.reserve(mTools.size());
    for (const auto& tool : mTools) {
        if (mInternalNames.count(tool->name()) > 0 || !tool->isAvailableForModel(model)) continue;
        out.push_back(tool->specForModel(model));
    }
    return out;
}

std::vector<MaiToolMetadata> MaiToolRegistry::metadata(const std::string& model) const {
    std::vector<MaiToolMetadata> out;
    for (const auto& tool : mTools) {
        if (mInternalNames.count(tool->name()) > 0 || !tool->isAvailableForModel(model)) continue;
        out.push_back({tool->name(), tool->description()});
    }
    return out;
}

std::vector<MaiSpecialistInfo> MaiToolRegistry::specialists() const {
    std::vector<MaiSpecialistInfo> out;
    for (const auto& tool : mTools) {
        if (mInternalNames.count(tool->name()) > 0) continue;
        if (auto info = tool->specialistInfo()) out.push_back(std::move(*info));
    }
    return out;
}

MaiError MaiToolRegistry::finishTurn(const std::string& sessionId,
                                     const std::string& turnId) const {
    MaiError firstError;
    for (const auto& tool : mTools) {
        try {
            const MaiError error = tool->onTurnFinished(sessionId, turnId);
            if (error && !firstError) firstError = error;
        } catch (const std::exception& error) {
            if (!firstError)
                firstError = {MaiErrorCode::Internal,
                              std::string("tool turn cleanup exception: ") + error.what()};
        } catch (...) {
            if (!firstError)
                firstError = {MaiErrorCode::Internal, "unknown tool turn cleanup exception"};
        }
    }
    return firstError;
}

void registerMaiBuiltinTools(MaiToolRegistry& registry, bool includeFileTools) {
    // 分组帮助只读取注册完成后的元数据；完整声明仍经现有按需目录加载。
    registry.add(makeMaiToolHelpTool(registry));
    // 文件能力保留在共享核心；只有桌面宿主选择不暴露重复的 file_* 模型入口。
    if (includeFileTools)
        registerMaiFileTools(registry);
    else
        registry.add(makeMaiApplyPatchTool());
    registry.add(makeMaiAgentSendFileTool());
    registry.add(makeMaiTodoWriteTool());
    registerMaiCurlTools(registry);
    // 仅注册本地推理入口；不在注册阶段加载模型或访问网络。
    registerMaiLlamaTools(registry);
    registry.add(makeMaiZlibCompressTool());
    registry.add(makeMaiZlibDecompressTool());
    registry.add(makeMaiSystemResourcesTool());
    registry.add(makeMaiNetworkIpTool());
#if MAI_HAS_OPENSSL_CLI
    registry.add(makeMaiOpenSslCliTool());
#else
    registry.add(makeMaiOpenSslDigestTool());
    registry.add(makeMaiOpenSslCertificateTool());
#endif
    registry.add(makeMaiQuestionTool());
    registerMaiSessionTools(registry);
    registry.add(makeMaiToolOutputReadTool());
    registry.add(makeMaiSpawnAgentTool());
    registry.add(makeMaiWaitAgentTool());
    registry.add(makeMaiSendInputTool());
    registry.add(makeMaiListAgentsTool());
    registry.add(makeMaiCloseAgentTool());
    registry.add(makeMaiViewImageTool());
    // 模型只通过 screenshot 读取屏幕；窗口枚举的普通工厂仍可由非模型宿主显式使用。
    if (maiIsScreenshotSupported()) registry.add(makeMaiScreenshotTool());
    // shell 只在跑得了外部进程的平台上摆出来。
    //
    // **不支持就根本不注册，而不是注册一个总是失败的。** 摆出来的话模型会反复试，
    // 而它收到的「失败」听起来像临时故障，于是它换个写法再试一遍，一轮对话就耗在这上面了。
    // iOS 的沙箱不允许 exec，这是 App Store 的硬规矩（见 MaiProcess.h）。
    if (maiIsProcessExecutionSupported()) registerMaiExecTools(registry);
    registry.add(makeMaiCurrentTimeTool());
}

MaiError MaiToolRegistry::closeSession(const std::string& sessionId) const {
    MaiError firstError;
    for (const auto& tool : mTools) {
        try {
            const auto error = tool->onSessionClosed(sessionId);
            if (error && !firstError) firstError = error;
        } catch (...) {
            if (!firstError) firstError = {MaiErrorCode::Internal, "tool session cleanup failed"};
        }
    }
    return firstError;
}
MaiError MaiToolRegistry::shutdown() const {
    MaiError firstError;
    for (const auto& tool : mTools) {
        try {
            const auto error = tool->onAgentShutdown();
            if (error && !firstError) firstError = error;
        } catch (...) {
            if (!firstError) firstError = {MaiErrorCode::Internal, "tool shutdown cleanup failed"};
        }
    }
    return firstError;
}
