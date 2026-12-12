// Actual public C ABI lifecycle: sharing fourteen account tools must preserve
// the ordinary model/mobile handler, and each callback context releases once.
#include "MaiMobileAgent.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
struct Owner { int releases = 0; int calls = 0; };
const char* response(Owner* owner) {
    ++owner->calls;
    return ::strdup("{\"ok\":true,\"output\":{}}");
}
const char* ordinary(void* owner, const char*, const char*) { return response(static_cast<Owner*>(owner)); }
const char* shared(void* owner, const char*, const char*, const char*) { return response(static_cast<Owner*>(owner)); }
void freeResponse(void*, const char* value) { std::free(const_cast<char*>(value)); }
void release(void* owner) { ++static_cast<Owner*>(owner)->releases; }
bool check(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "%s\n", message);
    return condition;
}
}
int main() {
    Owner original, replacement, common;
    void* agent = maiMobileAgentCreate();
    void* host = maiMobileToolHostCreateV2(&common, shared, freeResponse, release);
    bool ok = check(agent && host, "create failed");
    if (agent && host) {
        ok &= check(maiMobileAgentSetHostToolHandler(agent, &original, ordinary, freeResponse, release) == 1,
                    "ordinary registration failed");
        ok &= check(maiMobileAgentAttachToolHost(agent, host) == 1, "shared attachment failed");
        ok &= check(original.releases == 0, "ordinary callback was released by shared attachment");
        ok &= check(maiMobileAgentSetHostToolHandler(agent, &replacement, ordinary, freeResponse, release) == 1,
                    "ordinary replacement failed");
        ok &= check(original.releases == 1 && common.releases == 0,
                    "ordinary setter replaced shared callback instead of the original ordinary callback");
    }
    if (host) maiMobileToolHostDestroy(host);
    if (agent) {
        ok &= check(common.releases == 0, "shared callback freed before its agent borrower retired");
        maiMobileAgentDestroy(agent);
    }
    ok &= check(original.releases == 1 && replacement.releases == 1 && common.releases == 1,
                "callback context was leaked or released twice");
    ok &= check(original.calls + replacement.calls + common.calls == 0,
                "lifecycle probe unexpectedly executed a tool");
    std::puts(ok ? "owned mobile host borrowing: PASS" : "owned mobile host borrowing: FAIL");
    return ok ? 0 : 1;
}
