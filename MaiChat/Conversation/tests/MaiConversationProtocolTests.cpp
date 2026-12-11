#include "MaiConversationProtocol.h"

#include <cstdio>
#include <functional>
#include <vector>

int main() {
    MaiConversationBinding view;
    std::vector<std::string> delivered;
    std::vector<std::function<void()>> queued;
    const auto post = [&](MaiConversationScope scope, std::uint64_t sequence, std::string text) {
        MaiConversationMessage message;
        message.id = std::move(text);
        MaiConversationEvent event{std::move(scope), sequence, std::move(message)};
        queued.emplace_back([&, event = std::move(event)] {
            if (view.deliver(event)) delivered.push_back(std::get<MaiConversationMessage>(event.body).id);
        });
    };
    const MaiConversationIdentity first{"codex", "owned-account-A", "owned-session"};
    const auto old = view.activate(first);
    post(old, 1, "old-before-switch");
    view.activate({"im", "owned-account-B", "owned-session"});
    const auto current = view.activate(first);
    post(old, 2, "old-after-return");
    post(current, 1, "current");
    post(current, 1, "duplicate");
    post(current, 0, "unsequenced");
    for (const auto& callback : queued) callback();
    if (delivered != std::vector<std::string>{"current"}) return 1;
    view.invalidate();
    if (view.accepts(current)) return 2;
    MaiConversationBinding replacement;
    const auto replaced = replacement.activate(first);
    if (replacement.accepts(current) || replaced.generation == current.generation) return 3;
    // 本地离线会话可以没有账号；真实宿主代际仍必须匹配。
    const auto offline = replacement.activate({"maiagent", "", "owned-offline-session"});
    if (!replacement.accepts(offline) || offline.generation == 0) return 4;
    if (replacement.accepts({offline.identity, 0})) return 5;
    std::puts("conversation queued-owner and lifecycle controls passed");
    return 0;
}
