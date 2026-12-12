#include "MaiMobileToolInvocation.h"
#include "MaiMobileToolHost.h"

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <thread>

#include <json.hpp>

namespace {
void check(bool value, const char* message) {
    if (!value) {
        std::cerr << message << '\n';
        std::abort();
    }
}
std::string id(const std::shared_ptr<MaiMobileToolInvocation>& ticket) {
    return nlohmann::json::parse(ticket->json()).at("id").get<std::string>();
}
}  // namespace

int main() {
    auto binding = std::make_shared<std::atomic<bool>>(true);
    auto cancel = std::make_unique<std::atomic<bool>>(false);
    MaiToolContext context;
    context.sessionId = "owned-codex-thread";
    context.turnId = "owned-turn";
    context.callId = "owned-call";
    context.root = "/owned/workspace";
    context.cancel = cancel.get();
    auto ticket = MaiMobileToolInvocation::create(&context, binding);
    const auto key = id(ticket);
    const auto metadata = nlohmann::json::parse(ticket->json());
    check(metadata["workspace"] == "/owned/workspace" && metadata["callId"] == "owned-call",
          "trusted call metadata lost");
    check(maiMobileToolInvocationCurrent(key.c_str()) == 1, "live invocation rejected");
    cancel->store(true);
    check(maiMobileToolInvocationCurrent(key.c_str()) == 0, "Stop did not revoke invocation");
    cancel->store(false);
    check(maiMobileToolInvocationCurrent(key.c_str()) == 0, "observed cancellation was revived");
    ticket->finish();
    check(maiMobileToolInvocationCurrent(key.c_str()) == 0, "ended ticket replayed");
    auto other = MaiMobileToolInvocation::create(&context, binding);
    const auto otherKey = id(other);
    check(otherKey != key, "invocation IDs reused");
    binding->store(false);
    check(maiMobileToolInvocationCurrent(otherKey.c_str()) == 0, "account revoke did not retire ticket");
    other->finish();
    binding = std::make_shared<std::atomic<bool>>(true);
    auto concurrent = MaiMobileToolInvocation::create(&context, binding);
    const auto concurrentKey = id(concurrent);
    std::atomic<bool> entered{false}, stop{false};
    std::thread queuedUI([&] {
        entered.store(true);
        while (!stop.load()) (void)maiMobileToolInvocationCurrent(concurrentKey.c_str());
        for (unsigned i = 0; i < 1000; ++i)
            check(maiMobileToolInvocationCurrent(concurrentKey.c_str()) == 0,
                  "late UI ticket survived source destruction");
    });
    while (!entered.load()) std::this_thread::yield();
    concurrent->finish();
    cancel.reset();  // Checker must never dereference this original callback-local flag again.
    stop.store(true);
    queuedUI.join();
    check(maiMobileToolInvocationCurrent("not-a-live-ticket") == 0, "unknown ID authorized");
    std::cout << "Live call metadata, Stop, account revoke, replay and concurrent scope teardown PASS\n";
}
