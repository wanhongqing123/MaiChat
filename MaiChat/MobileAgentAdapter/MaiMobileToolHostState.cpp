#include "MaiMobileToolHostState.h"

#include <algorithm>

#include "MaiCloudDriveTools.h"
#include "MaiMobileToolHost.h"

namespace {
struct Handle {
    std::shared_ptr<MaiMobileToolHostState> state;
};
}  // namespace

MaiMobileToolHostState::MaiMobileToolHostState() : dispatcher(makeMaiMobileHostDispatcher()) {
    auto tools = std::make_unique<MaiToolRegistry>();
    registerMaiChatHostTools(*tools, dispatcher);
    registerMaiCloudDriveTools(
        *tools, [host = dispatcher](const std::string& name, const std::string& args, const MaiToolContext& context) {
            return callMaiMobileHostTool(host, name, args, context);
        });
    service = std::make_shared<MaiSharedToolService>(std::move(tools));
}
MaiMobileToolHostState::~MaiMobileToolHostState() {
    service->revoke();
    clearMaiMobileHostToolHandler(dispatcher);
}
void maiMobileAddAgentToolProxies(MaiToolRegistry& destination,
                                 const std::shared_ptr<MaiMobileToolHostState>& ordinary,
                                 const std::shared_ptr<MaiMobileToolHostState>& shared) {
    if (ordinary == shared) { ordinary->service->addProxies(destination); return; }
    const auto& names = MaiSharedToolService::accountToolNames();
    const auto approved = [&names](const std::string& name) {
        return std::find(names.begin(), names.end(), name) != names.end();
    };
    ordinary->service->addProxies(destination, [&](const std::string& name) { return !approved(name); });
    shared->service->addProxies(destination, approved);
}
std::shared_ptr<MaiMobileToolHostState> maiMobileToolHostState(void* handle) {
    return handle ? static_cast<Handle*>(handle)->state : nullptr;
}
extern "C" void* maiMobileToolHostCreate(void* context, MaiMobileHostToolHandler handler,
                                         MaiMobileHostToolResponseFree responseFree,
                                         MaiMobileHostToolContextRelease contextRelease) {
    if (!handler || !responseFree || !contextRelease) return nullptr;
    try {
        auto handle = std::make_unique<Handle>();
        handle->state = std::make_shared<MaiMobileToolHostState>();
        if (!setMaiMobileHostToolHandler(handle->state->dispatcher, context, handler, responseFree, contextRelease))
            return nullptr;
        return handle.release();
    } catch (...) {
        return nullptr;
    }
}
extern "C" void maiMobileToolHostRevoke(void* host) {
    if (const auto state = maiMobileToolHostState(host)) {
        state->service->revoke();
        revokeMaiMobileHostToolHandler(state->dispatcher);
    }
}
extern "C" void maiMobileToolHostDestroy(void* host) {
    if (!host) return;
    maiMobileToolHostRevoke(host);
    delete static_cast<Handle*>(host);
}

extern "C" void* maiMobileToolHostCreateV2(void* context, MaiMobileHostToolHandlerV2 handler,
                                           MaiMobileHostToolResponseFree responseFree,
                                           MaiMobileHostToolContextRelease contextRelease) {
    if (!handler || !responseFree || !contextRelease) return nullptr;
    try {
        auto handle = std::make_unique<Handle>();
        handle->state = std::make_shared<MaiMobileToolHostState>();
        if (!setMaiMobileHostToolHandlerV2(handle->state->dispatcher, context, handler, responseFree, contextRelease))
            return nullptr;
        return handle.release();
    } catch (...) {
        return nullptr;
    }
}
