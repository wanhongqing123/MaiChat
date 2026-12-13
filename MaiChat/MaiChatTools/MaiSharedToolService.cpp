#include "MaiSharedToolService.h"

#include <algorithm>
#include <utility>

#include "MaiToolCallValidation.h"

namespace {
class SharedToolProxy final : public MaiTool {
public:
    SharedToolProxy(std::shared_ptr<MaiSharedToolService> service, MaiTool* tool)
        : mService(std::move(service)), mTool(tool) {}
    std::string name() const override {
        return mTool->name();
    }
    std::string description() const override {
        return mTool->description();
    }
    std::string parametersSchema() const override {
        return mTool->parametersSchema();
    }
    MaiToolExecutionMode executionMode() const override {
        return mTool->executionMode();
    }
    bool requiresWorkingDirectory(const std::string& args) const override {
        return mTool->requiresWorkingDirectory(args);
    }
    bool requiresApproval(const std::string& args) const override {
        return mTool->requiresApproval(args);
    }
    bool requiresPerCallApproval(const std::string& args) const override {
        return mTool->requiresPerCallApproval(args);
    }
    bool requiresPaidApproval(const std::string& args) const override {
        return mTool->requiresPaidApproval(args);
    }
    std::string approvalKey(const std::string& args) const override {
        return mTool->approvalKey(args);
    }
    std::vector<std::string> approvalKeys(const std::string& args, const MaiToolContext& ctx) const override {
        return mTool->approvalKeys(args, ctx);
    }
    bool isAvailableForModel(const std::string& model) const override {
        return mTool->isAvailableForModel(model);
    }
    MaiToolSpec specForModel(const std::string& model) const override {
        return mTool->specForModel(model);
    }
    MaiToolResult execute(const std::string& args, const MaiToolContext& context) override {
        if (!mService->isActive() || context.isCanceled())
            return MaiToolResult::failure(MaiErrorCode::Canceled, "Shared tool account is no longer active.");
        return mTool->execute(args, context);
    }

private:
    std::shared_ptr<MaiSharedToolService> mService;
    MaiTool* mTool;
};
}  // namespace

MaiSharedToolService::MaiSharedToolService(std::unique_ptr<MaiToolRegistry> tools, std::shared_ptr<void> hostLifetime)
    : mTools(std::move(tools)), mHostLifetime(std::move(hostLifetime)) {}
MaiSharedToolService::~MaiSharedToolService() {
    revoke();
}
const std::vector<std::string>& MaiSharedToolService::accountToolNames() {
    static const std::vector<std::string> names = {"maichat_get_current_account",
                                                   "maichat_list_contacts",
                                                   "maichat_list_conversations",
                                                   "maichat_get_unread_summary",
                                                   "maichat_get_messages",
                                                   "maichat_search_messages",
                                                   "maichat_send_text",
                                                   "maichat_send_media",
                                                   "maichat_reply_message",
                                                   "maichat_cloud_drive_list_media",
                                                   "maichat_cloud_drive_search_media",
                                                   "maichat_cloud_drive_list_folders",
                                                   "maichat_cloud_drive_download_media",
                                                   "maichat_cloud_drive_upload_media"};
    return names;
}
std::vector<MaiSharedToolSpec> MaiSharedToolService::codexSpecs(const std::string& model) const {
    std::vector<MaiSharedToolSpec> result;
    if (!isActive() || !mTools) return result;
    for (const auto& name : accountToolNames()) {
        auto* tool = mTools->findForModel(name, model);
        if (!tool) continue;
        auto spec = tool->specForModel(model);
        if (name == "maichat_cloud_drive_upload_media")
            spec.description =
                "Queue an accessible workspace image or video for upload to the current MaiChat account's private "
                "cloud drive. "
                "Requires approval. Returns accepted and a task_id before completion; this does not mean uploaded. "
                "Use maichat_cloud_drive_list_media to check for ready media. Upload-task management tools are not "
                "enabled in this backend.";
        result.push_back({std::move(spec), tool->requiresApproval("{}") || tool->requiresPerCallApproval("{}") ||
                                               tool->requiresPaidApproval("{}")});
    }
    return result;
}
void MaiSharedToolService::addProxies(MaiToolRegistry& destination) {
    addProxies(destination, {});
}
void MaiSharedToolService::addProxies(MaiToolRegistry& destination,
                                    const std::function<bool(const std::string&)>& include) {
    if (!mTools) return;
    for (const auto& spec : mTools->metadata())
        if (!include || include(spec.name))
        if (auto* tool = mTools->findForModel(spec.name))
            destination.add(std::make_unique<SharedToolProxy>(shared_from_this(), tool));
}
std::shared_ptr<std::atomic<bool>> MaiSharedToolService::createCancellation() {
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    std::lock_guard<std::mutex> lock(mMutex);
    mCancellations.erase(
        std::remove_if(mCancellations.begin(), mCancellations.end(), [](const auto& c) { return c.expired(); }),
        mCancellations.end());
    if (!mActive.load())
        cancel->store(true);
    else
        mCancellations.push_back(cancel);
    return cancel;
}
void MaiSharedToolService::revoke() {
    std::lock_guard<std::mutex> lock(mMutex);
    mActive.store(false);
    for (const auto& weak : mCancellations)
        if (const auto cancel = weak.lock()) cancel->store(true);
    mCancellations.clear();
}
bool MaiSharedToolService::isActive() const {
    return mActive.load();
}
MaiToolResult MaiSharedToolService::executeCodex(const std::string& name, const std::string& arguments,
                                                 const MaiToolContext& context,
                                                 const std::function<bool()>& authorize) {
    if (!isActive() || context.isCanceled())
        return MaiToolResult::failure(MaiErrorCode::Canceled, "Shared tool account or call was canceled.");
    if (!mTools || std::find(accountToolNames().begin(), accountToolNames().end(), name) == accountToolNames().end())
        return MaiToolResult::failure(MaiErrorCode::NotSupported, "This host tool was not enabled.");
    auto* tool = mTools->findForModel(name, context.model);
    if (!tool) return MaiToolResult::failure(MaiErrorCode::NotSupported, "This host tool is unavailable.");
    if (arguments.size() > 65536 || context.callId.empty() || context.turnId.empty() || context.sessionId.empty())
        return MaiToolResult::failure(MaiErrorCode::InvalidInput, "A bounded live tool invocation is required.");
    MaiToolInvocation call;
    call.id = context.callId;
    call.name = name;
    call.arguments = arguments;
    if (const auto error = MaiToolCallValidation::validateArguments(call))
        return MaiToolResult::failure(error.code(), error.message());
    if (context.root.empty() && tool->requiresWorkingDirectory(arguments))
        return MaiToolResult::failure(MaiErrorCode::InvalidInput, "This tool requires an explicit workspace.");
    try {
        if ((tool->requiresPaidApproval(arguments) || tool->requiresPerCallApproval(arguments) ||
             tool->requiresApproval(arguments)) &&
            (!authorize || !authorize()))
            return MaiToolResult::failure(MaiErrorCode::Canceled, "This tool requires a live user approval.");
        if (!isActive() || context.isCanceled())
            return MaiToolResult::failure(MaiErrorCode::Canceled, "Shared tool call was canceled before execution.");
        return tool->execute(arguments, context);
    } catch (...) {
        return MaiToolResult::failure(MaiErrorCode::Internal, "Shared tool execution failed.");
    }
}
