// Real production service/dispatcher calls with owned callback fixtures.
// MAI_ORIGINAL_MOBILE_PROXY_WIRING freezes the prior configure registration
// for RED comparison; the normal case calls the actual mobile binding helper.
#include "MaiMobileToolHostState.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace {
struct Calls { int ordinary = 0, contacts = 0, rejected = 0; };
const char* owned(const char* text) { return ::strdup(text); }
const char* ordinary(void* opaque, const char*, const char*) {
    ++static_cast<Calls*>(opaque)->ordinary;
    return owned("{\"ok\":true,\"output\":{\"marker\":\"owned-ordinary\"}}");
}
const char* shared(void* opaque, const char* name, const char*, const char*) {
    auto& calls = *static_cast<Calls*>(opaque);
    if (std::strcmp(name, "maichat_list_contacts") == 0) {
        ++calls.contacts;
        return owned("{\"ok\":true,\"output\":{\"marker\":\"owned-shared\"}}");
    }
    ++calls.rejected;
    return owned("{\"ok\":false,\"errorCode\":\"unsupported\",\"error\":\"not approved for Codex\"}");
}
void freeResponse(void*, const char* value) { std::free(const_cast<char*>(value)); }
void release(void*) {}
bool check(bool condition, const char* message) { if (!condition) std::fprintf(stderr, "%s\n", message); return condition; }
}
int main() {
    Calls calls;
    auto legacy = std::make_shared<MaiMobileToolHostState>();
    auto account = std::make_shared<MaiMobileToolHostState>();
    setMaiMobileHostToolHandler(legacy->dispatcher, &calls, ordinary, freeResponse, release);
    setMaiMobileHostToolHandlerV2(account->dispatcher, &calls, shared, freeResponse, release);
    MaiToolRegistry registry;
#if defined(MAI_ORIGINAL_MOBILE_PROXY_WIRING)
    account->service->addProxies(registry);
#else
    maiMobileAddAgentToolProxies(registry, legacy, account);
#endif
    MaiToolContext context;
    context.root = "/data/local/tmp/maichat-codex-20261212";
    context.sessionId = "owned-session"; context.turnId = "owned-turn";
    context.messageId = "owned-message"; context.partId = "owned-part"; context.callId = "owned-call";
    bool ok = check(registry.find("maichat_list_groups") && registry.find("maichat_list_contacts"), "ordinary/shared tools missing");
    // Exercise the actual mobile registration path against the same dynamic
    // tool contract. The mobile registry can also expose mobile-only tools.
    const auto sharedSpecs = account->service->codexSpecs();
    ok &= check(sharedSpecs.size() == 14, "unexpected shared tool count");
    for (const auto& entry : sharedSpecs) {
        const auto* tool = registry.findForModel(entry.tool.name);
        if (!tool) { ok &= check(false, "missing account tool"); continue; }
        const auto spec = tool->specForModel({});
        ok &= check(spec.name == entry.tool.name && spec.description == entry.tool.description &&
                    spec.parametersJson == entry.tool.parametersJson && spec.inputGrammar.empty() &&
                    entry.requiresApproval == tool->requiresPerCallApproval("{}"),
                    "shared tool contract differs between agents");
    }
    if (ok) {
        const auto group = registry.find("maichat_list_groups")->execute("{}", context);
        ok &= check(!group.hasError() && group.output().find("owned-ordinary") != std::string::npos,
                    "ordinary MaiAgent group query reached the Codex-only dispatcher");
        const auto contacts = registry.find("maichat_list_contacts")->execute("{}", context);
        ok &= check(!contacts.hasError() && contacts.output().find("owned-shared") != std::string::npos,
                    "approved contacts did not use the account's shared service");
    }
    const auto denied = account->service->executeCodex("maichat_list_groups", "{}", context, [] { return true; });
    ok &= check(denied.hasError(), "Codex unexpectedly acquired an unapproved group tool");
    ok &= check(calls.ordinary == 1 && calls.contacts == 1 && calls.rejected == 0,
                "wrong callback routing or unapproved Codex callback executed");
    MaiToolRegistry standalone;
#if defined(MAI_ORIGINAL_MOBILE_PROXY_WIRING)
    legacy->service->addProxies(standalone);
#else
    maiMobileAddAgentToolProxies(standalone, legacy, legacy);
#endif
    std::set<std::string> names;
    for (const auto& spec : standalone.metadata()) names.insert(spec.name);
    ok &= check(names.size() == standalone.metadata().size() && names.size() > 14
                && standalone.find("maichat_list_groups"), "standalone ordinary registry lost tools or duplicated them");
    for (const char* name : {"maichat_send_text", "maichat_send_media", "maichat_reply_message",
                             "maichat_broadcast_text", "maichat_send_group_text"}) {
        const auto* send = registry.find(name);
        ok &= check(send && send->requiresMandatoryApproval("{}") && !send->requiresPaidApproval("{}"),
                    "mobile send lost mandatory approval");
    }
    for (const char* name : {"maichat_set_nickname", "maichat_set_avatar",
                             "maichat_cloud_drive_create_folder", "maichat_cloud_drive_resume_upload"}) {
        const auto* tool = registry.find(name);
        ok &= check(tool && !tool->requiresApproval("{}") && !tool->requiresPerCallApproval("{}") &&
                    !tool->requiresMandatoryApproval("{}"), "mobile routine action unnecessarily prompted");
    }
#if defined(__ANDROID__)
    // Opening the secure form must leave the final decision to the user in that form.
    const auto* form = registry.find("maichat_request_account_deletion");
    ok &= check(form && !form->requiresApproval("{}") && !form->requiresPerCallApproval("{}") &&
                !form->requiresMandatoryApproval("{}"), "opening the secure form prompted twice");
#endif
    ok &= check(registry.find("maichat_send_text")->requiresApproval("{}")
                && registry.find("maichat_cloud_drive_delete_media")->requiresApproval("{}"),
                "proxy routing weakened original write approval policy");
    std::puts(ok ? "owned mobile proxy routing: PASS" : "owned mobile proxy routing: FAIL");
    return ok ? 0 : 1;
}
