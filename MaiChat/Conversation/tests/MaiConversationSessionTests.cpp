#include "MaiConversationSession.h"
#include <cstdio>
#include <deque>
#include <utility>

// No network, Qt or SDK. A channel gets only a scoped client port. Use
// identical request IDs deliberately across clients and unrelated backends.
namespace {
struct Source final : MaiConversationSource {
    int opens = 0, closes = 0;
    std::uint64_t sequence = 0;
    MaiConversationScope scope;
    EventHandler handler;
    std::vector<MaiConversationCommand> commands;
    MaiConversationCapabilities capabilities() const override {
        return {true, true, true, true, true, true, true, true};
    }
    void open(const MaiConversationScope& s, EventHandler h) override {
        ++opens;
        scope = s;
        handler = std::move(h);
        emitEvent(capabilities());
    }
    void dispatch(MaiConversationCommand c) override { commands.push_back(std::move(c)); }
    void close() override { ++closes; }
    void emitEvent(MaiConversationEventBody b) { handler({scope, ++sequence, std::move(b)}); }
};
struct Receiver {
    MaiConversationBinding binding;
    MaiConversationScope scope;
    std::shared_ptr<MaiConversationSource> port;
    std::vector<MaiConversationEventBody> events;
    Receiver(MaiConversationSession& owner, MaiConversationSession::Access access) : port(owner.port(access)) {
        scope = binding.activate(owner.identity());
        port->open(scope, [this](MaiConversationEvent e) {
            if (binding.deliver(e)) events.push_back(std::move(e.body));
        });
    }
    void issue(std::string id, MaiConversationCommandBody body) {
        port->dispatch({scope, std::move(id), std::move(body)});
    }
    template <class T> size_t count() const {
        size_t n = 0;
        for (auto& e : events)
            if (std::holds_alternative<T>(e)) ++n;
        return n;
    }
};
#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            std::fprintf(stderr, "line %d failed: %s\n", __LINE__, #x);                                                \
            return false;                                                                                              \
        }                                                                                                              \
    } while (false)
bool exercise(const std::string& backend) {
    using Access = MaiConversationSession::Access;
    std::deque<std::function<void()>> queue;
    auto flush = [&] {
        while (!queue.empty()) {
            auto job = std::move(queue.front());
            queue.pop_front();
            job();
        }
    };
    auto source = std::make_shared<Source>();
    MaiConversationSession session({backend, "account", "thread"}, source,
                                   [&](auto job) { queue.push_back(std::move(job)); });
    Receiver local(session, Access::Local), sync(session, Access::SameAccount), reader(session, Access::ReadOnly);
    flush();
    CHECK(source->opens == 1 && session.hasRemotePorts());
    CHECK(!reader.port->capabilities().send && !sync.port->capabilities().permissionSettings);
    const MaiConversationSend text{"hello", {}, {}};
    auto stale = sync.scope;
    ++stale.generation;
    sync.port->dispatch({stale, "ignored", text});
    stale = sync.scope;
    stale.identity.accountId = "other";
    sync.port->dispatch({stale, "wrong-account", text});
    stale = sync.scope;
    stale.identity.conversationId = "other";
    sync.port->dispatch({stale, "wrong-thread", text});
    reader.issue("blocked", text);
    sync.issue("no-policy", MaiConversationPermissionSelect{});
    CHECK(source->commands.empty());
    sync.issue("one", text);
    local.issue("one", text);
    CHECK(source->commands.size() == 1 && source->commands[0].scope.generation == source->scope.generation);
    source->emitEvent(MaiConversationMessage{});
    source->emitEvent(MaiConversationInputReceipt{"one", "original-user"});
    flush();
    CHECK(local.count<MaiConversationMessage>() == 1 && sync.count<MaiConversationMessage>() == 1);
    CHECK(local.count<MaiConversationInputReceipt>() == 0 && sync.count<MaiConversationInputReceipt>() == 1);
    local.issue("one", text);
    CHECK(local.count<MaiConversationInputReceipt>() == 1 && source->commands.size() == 1);
    local.issue("one", MaiConversationSend{"other", {}, {}});
    CHECK(std::get<MaiConversationFailure>(local.events.back()).code == "request_conflict");
    reader.issue("read", MaiConversationHistoryRead{});
    source->emitEvent(MaiConversationHistoryResult{"read", {}, "", false});
    source->emitEvent(MaiConversationActivity{"turn", true, 500});
    MaiConversationApproval approval;
    approval.permissionId = "ticket";
    approval.turnId = "turn";
    source->emitEvent(approval);
    flush();
    CHECK(reader.count<MaiConversationHistoryResult>() == 1 && sync.count<MaiConversationHistoryResult>() == 0);
    CHECK(reader.count<MaiConversationApproval>() == 0 && sync.count<MaiConversationApproval>() == 1);
    Receiver late(session, Access::SameAccount);
    CHECK(late.count<MaiConversationApproval>() == 1 && late.count<MaiConversationActivity>() == 1);
    source->emitEvent(MaiConversationApprovalRemoved{"ticket"});
    source->emitEvent(MaiConversationActivity{"turn", false});
    flush();
    Receiver rejoined(session, Access::SameAccount);
    CHECK(!rejoined.count<MaiConversationApproval>() && !rejoined.count<MaiConversationActivity>());
    local.issue("lost", text);
    source->emitEvent(MaiConversationFailure{"lost", "unknown", "no receipt"});
    flush();
    const auto sent = source->commands.size();
    sync.issue("lost", text);
    CHECK(source->commands.size() == sent);
    const auto previous = sync.events.size();
    sync.port->close();
    source->emitEvent(MaiConversationMessage{});
    flush();
    CHECK(sync.events.size() == previous && local.count<MaiConversationMessage>() == 2 && !source->closes);
    source->emitEvent(MaiConversationMessage{});
    session.shutdown();
    flush();
    CHECK(source->closes == 1 && local.count<MaiConversationMessage>() == 2 && !local.port->capabilities().send);
    return true;
}
} // namespace
int main() {
    for (const auto& name : {"maiagent", "codex", "host-codex", "multi-ai-code"})
        if (!exercise(name)) return 1;
    std::puts("session ownership, delivery, deduplication and revocation passed");
}
