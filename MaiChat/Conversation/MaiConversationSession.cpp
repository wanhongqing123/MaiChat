#include "MaiConversationSession.h"
#include <algorithm>
#include <deque>
#include <map>
#include <utility>

namespace {
bool same(const MaiConversationIdentity& a, const MaiConversationIdentity& b) {
    return a.backendId == b.backendId && a.accountId == b.accountId && a.conversationId == b.conversationId;
}
bool sameInput(const MaiConversationSend& a, const MaiConversationSend& b) {
    return a.text == b.text && a.attachmentIds == b.attachmentIds && a.quotedMessageId == b.quotedMessageId;
}
} // namespace

struct MaiConversationSession::Port final : MaiConversationSource, std::enable_shared_from_this<Port> {
    std::weak_ptr<State> owner;
    Access access;
    MaiConversationScope scope;
    EventHandler handler;
    std::uint64_t key = 0, sequence = 0;

    Port(const std::shared_ptr<State>& state, Access grant) : owner(state), access(grant) {}
    ~Port() override { close(); }
    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand command) override;
    void close() override;
    bool connectorRelay() const {
        return access == Access::OwnerRelay && scope.identity.backendId == "host-codex";
    }
    void deliver(MaiConversationEventBody body) {
        // Even a read-only subscriber must not gain a live approval handle.
        if (access == Access::ReadOnly && (std::holds_alternative<MaiConversationApproval>(body) ||
                                           std::holds_alternative<MaiConversationQuestion>(body) ||
                                           std::holds_alternative<MaiConversationApprovalRemoved>(body) ||
                                           std::holds_alternative<MaiConversationQuestionRemoved>(body)))
            return;
        if (access != Access::Local) {
            // Only the authenticated connector adapter receives the short
            // command label. Actual fields are routed to the requesting port.
            const auto redact = [this](MaiConversationMessage& message) {
                for (auto& part : message.parts)
                    if (part.kind == MaiConversationPartKind::Tool &&
                        !(connectorRelay() && part.toolName == "commandExecution")) part.text.clear();
            };
            if (auto* row = std::get_if<MaiConversationMessage>(&body)) redact(*row);
            if (auto* page = std::get_if<MaiConversationHistoryResult>(&body))
                for (auto& row : page->messages) redact(row);
            if (auto* live = std::get_if<MaiConversationLiveSnapshot>(&body))
                for (auto& row : live->messages) redact(row);
            if (auto* q = std::get_if<MaiConversationQuestion>(&body))
                for (const auto& field : q->fields)
                    if (field.secret) return;
            if ((access != Access::OwnerRelay && std::holds_alternative<MaiConversationPermissionState>(body)) ||
                (!connectorRelay() && std::holds_alternative<MaiConversationToolPage>(body)))
                return;
        }
        auto callback = handler;
        if (callback) callback({scope, ++sequence, std::move(body)});
    }
};

struct MaiConversationSession::State : std::enable_shared_from_this<State> {
    MaiConversationBinding binding;
    MaiConversationScope scope;
    std::shared_ptr<MaiConversationSource> source;
    Post post;
    bool opened = false;
    std::uint64_t next = 0;
    std::map<std::uint64_t, std::weak_ptr<Port>> clients;
    // History and tool pages are private responses. Never give a second
    // consumer a cursor, raw output or an input receipt meant for the first.
    std::map<std::string, std::uint64_t> pending;
    std::map<std::string, std::uint64_t> controls;
    std::deque<std::string> controlOrder;
    struct Input {
        MaiConversationSend body;
        std::optional<MaiConversationInputReceipt> receipt;
        bool unconfirmed = false;
        size_t bytes() const {
            size_t count = body.text.size() + body.quotedMessageId.size();
            for (const auto& id : body.attachmentIds)
                count += id.size();
            return count;
        }
    };
    std::map<std::string, Input> inputs;
    std::deque<std::string> completed;
    size_t completedBytes = 0;
    void remember(const std::string& id, const Input& input) {
        completed.push_back(id);
        completedBytes += input.bytes();
        while (completed.size() > 128 || (completed.size() > 1 && completedBytes > 4 * 1024 * 1024)) {
            auto it = inputs.find(completed.front());
            completedBytes -= it->second.bytes();
            inputs.erase(it);
            completed.pop_front();
        }
    }
    std::optional<MaiConversationModelState> model;
    std::optional<MaiConversationUsage> usage;
    std::optional<MaiConversationPermissionState> policy;
    std::optional<MaiConversationActivity> activity;
    std::map<std::string, MaiConversationApproval> approvals;
    std::map<std::string, MaiConversationQuestion> questions;

    void start() {
        opened = true;
        auto keep = source;
        keep->open(scope, [weak = weak_from_this(), queue = post](MaiConversationEvent event) {
            auto deliver = [weak, event = std::move(event)]() mutable {
                if (auto s = weak.lock(); s && s->source && s->binding.deliver(event))
                    s->receive(std::move(event.body));
            };
            if (queue)
                queue(std::move(deliver));
            else
                deliver();
        });
    }

    void receive(MaiConversationEventBody body) {
        // Uncorrelated private responses cannot be treated as broadcasts.
        if (auto* page = std::get_if<MaiConversationHistoryResult>(&body); page && page->requestId.empty()) return;
        if (auto* tool = std::get_if<MaiConversationToolPage>(&body); tool && tool->requestId.empty()) return;
        if (auto* receipt = std::get_if<MaiConversationInputReceipt>(&body); receipt && receipt->requestId.empty())
            return;
        if (auto* turn = std::get_if<MaiConversationInputTurn>(&body); turn && turn->requestId.empty()) return;
        std::string target;
        bool terminal = true;
        if (auto* page = std::get_if<MaiConversationHistoryResult>(&body))
            target = page->requestId;
        else if (auto* tool = std::get_if<MaiConversationToolPage>(&body))
            target = tool->requestId;
        else if (auto* turn = std::get_if<MaiConversationInputTurn>(&body)) {
            target = turn->requestId;
            terminal = false;
        } else if (auto* receipt = std::get_if<MaiConversationInputReceipt>(&body)) {
            target = receipt->requestId;
            if (auto it = inputs.find(target); it != inputs.end() && !it->second.receipt && !it->second.unconfirmed) {
                it->second.receipt = *receipt;
                remember(target, it->second);
            }
        } else if (auto* error = std::get_if<MaiConversationFailure>(&body)) {
            target = error->requestId;
            const auto control = controls.find(target);
            if (control != controls.end()) {
                const auto recipient = clients.find(control->second);
                if (recipient != clients.end())
                    if (auto port = recipient->second.lock()) port->deliver(std::move(body));
                return;
            }
            if (auto it = inputs.find(target); it != inputs.end() && !it->second.receipt && !it->second.unconfirmed) {
                // A missing receipt cannot prove that the host did not execute.
                it->second.unconfirmed = true;
                remember(target, it->second);
            }
        } else if (auto* state = std::get_if<MaiConversationModelState>(&body)) {
            model = *state;
            model->requestId.clear();
        } else if (auto* measured = std::get_if<MaiConversationUsage>(&body)) {
            usage = *measured;
        } else if (auto* permissions = std::get_if<MaiConversationPermissionState>(&body)) {
            policy = *permissions;
            policy->requestId.clear();
        } else if (auto* running = std::get_if<MaiConversationActivity>(&body)) {
            if (running->running)
                activity = *running;
            else if (activity && activity->turnId == running->turnId)
                activity.reset();
        } else if (auto* a = std::get_if<MaiConversationApproval>(&body))
            approvals[a->permissionId] = *a;
        else if (auto* a = std::get_if<MaiConversationApprovalRemoved>(&body))
            approvals.erase(a->permissionId);
        else if (auto* q = std::get_if<MaiConversationQuestion>(&body))
            questions[q->questionId] = *q;
        else if (auto* q = std::get_if<MaiConversationQuestionRemoved>(&body))
            questions.erase(q->questionId);

        if (!target.empty()) {
            const auto found = pending.find(target);
            if (found == pending.end()) return;
            const auto key = found->second;
            if (terminal) pending.erase(found);
            const auto peer = clients.find(key);
            if (peer != clients.end())
                if (auto port = peer->second.lock()) port->deliver(std::move(body));
            return;
        }
        // A callback may synchronously close itself or another port.
        const auto snapshot = clients;
        for (const auto& entry : snapshot) {
            auto port = entry.second.lock();
            if (!port || entry.first != port->key || !source) continue;
            if (std::holds_alternative<MaiConversationCapabilities>(body))
                port->deliver(port->capabilities());
            else
                port->deliver(body);
        }
    }
};

MaiConversationSession::MaiConversationSession(MaiConversationIdentity identity,
                                               std::shared_ptr<MaiConversationSource> source, Post post)
    : state_(std::make_shared<State>()) {
    state_->scope = state_->binding.activate(std::move(identity));
    if (state_->scope.generation) state_->source = std::move(source);
    state_->post = std::move(post);
}
MaiConversationSession::~MaiConversationSession() { shutdown(); }
const MaiConversationIdentity& MaiConversationSession::identity() const { return state_->scope.identity; }
std::shared_ptr<MaiConversationSource> MaiConversationSession::port(Access access) {
    return std::make_shared<Port>(state_, access);
}
bool MaiConversationSession::hasRemotePorts() const {
    for (const auto& entry : state_->clients)
        if (auto port = entry.second.lock(); port && port->access != Access::Local) return true;
    return false;
}
void MaiConversationSession::shutdown() {
    auto state = state_;
    state->binding.invalidate();
    auto source = std::exchange(state->source, {});
    state->clients.clear();
    if (source && state->opened) source->close();
}
MaiConversationCapabilities MaiConversationSession::Port::capabilities() const {
    auto s = owner.lock();
    if (!s || !s->source) return {};
    auto caps = s->source->capabilities();
    if (access != Access::Local && !connectorRelay()) caps.toolDetails = false;
    if (access != Access::Local && access != Access::OwnerRelay) caps.permissionSettings = false;
    if (access == Access::ReadOnly)
        caps.send = caps.interrupt = caps.approvals = caps.questions = caps.modelSelection = false;
    return caps;
}
void MaiConversationSession::Port::open(const MaiConversationScope& incoming, EventHandler callback) {
    close();
    auto s = owner.lock();
    if (!s || !s->source || !callback || !incoming.generation ||
        (access != Access::Local && incoming.identity.accountId.empty()) || !same(incoming.identity, s->scope.identity))
        return;
    scope = incoming;
    handler = std::move(callback);
    sequence = 0;
    key = ++s->next;
    s->clients.emplace(key, weak_from_this());
    if (!s->opened) return s->start();
    const auto active = key;
    const auto keep = shared_from_this();
    deliver(capabilities());
    if (active == key && s->source && s->model) deliver(*s->model);
    // A catalog observer may have opened the host before the local tab.
    if (active == key && s->source && s->usage) deliver(*s->usage);
    if (active == key && s->source && s->policy) deliver(*s->policy);
    if (active == key && s->source && s->activity) deliver(*s->activity);
    const auto approvals = s->approvals;
    const auto questions = s->questions;
    for (const auto& entry : approvals)
        if (active == key && s->source) deliver(entry.second);
    for (const auto& entry : questions)
        if (active == key && s->source) deliver(entry.second);
}
void MaiConversationSession::Port::close() {
    if (auto s = owner.lock()) s->clients.erase(key);
    key = 0;
    handler = {};
}
void MaiConversationSession::Port::dispatch(MaiConversationCommand command) {
    auto s = owner.lock();
    if (!s || !s->source || !key || command.scope.generation != scope.generation ||
        !same(command.scope.identity, scope.identity) || command.requestId.empty())
        return;
    const auto id = command.requestId;
    const auto fail = [&](const char* code) { deliver(MaiConversationFailure{id, code, {}}); };
    const auto* send = std::get_if<MaiConversationSend>(&command.body);
    const bool history = std::holds_alternative<MaiConversationHistoryRead>(command.body);
    const bool tool = std::holds_alternative<MaiConversationToolRead>(command.body);
    if (access != Access::Local && ((tool && !connectorRelay()) || (access != Access::OwnerRelay && std::holds_alternative<MaiConversationPermissionSelect>(command.body)) ||
                                    (access == Access::ReadOnly && !history)))
        return fail("permission_denied");
    if (access != Access::Local) {
        if (const auto* stop = std::get_if<MaiConversationInterrupt>(&command.body);
            stop && (!s->activity || stop->turnId.empty() || stop->turnId != s->activity->turnId))
            return fail("stale_turn");
        if (const auto* choice = std::get_if<MaiConversationPermissionDecision>(&command.body)) {
            const auto approval = s->approvals.find(choice->permissionId);
            if (approval == s->approvals.end() ||
                std::none_of(approval->second.choices.begin(), approval->second.choices.end(), [&](const auto& item) {
                    return item.key == choice->choiceKey && (access == Access::OwnerRelay || item.kind != MaiConversationPermissionChoiceKind::Remember);
                }))
                return fail("stale_approval");
        }
        if (const auto* answer = std::get_if<MaiConversationQuestionAnswer>(&command.body)) {
            const auto q = s->questions.find(answer->questionId);
            if (q == s->questions.end() || std::any_of(q->second.fields.begin(), q->second.fields.end(),
                                                       [](const auto& field) { return field.secret; }))
                return fail("stale_question");
        }
    }
    if (auto it = s->inputs.find(id); it != s->inputs.end()) {
        if (!send || !sameInput(*send, it->second.body)) return fail("request_conflict");
        if (it->second.receipt) return deliver(*it->second.receipt);
        return fail(it->second.unconfirmed ? "input_unconfirmed" : "input_pending");
    }
    if (s->pending.count(id) || s->controls.count(id)) return fail("request_conflict");
    if (send || history || tool) {
        if (s->pending.size() >= 128) return fail("too_many_requests");
        s->pending.emplace(id, key);
        if (send) s->inputs.emplace(id, State::Input{*send, {}});
    } else {
        // Controls complete by native state transitions. Keep their failure
        // routing separate from requests expecting explicit result pages.
        s->controls.emplace(id, key);
        s->controlOrder.push_back(id);
        if (s->controlOrder.size() > 256) {
            s->controls.erase(s->controlOrder.front());
            s->controlOrder.pop_front();
        }
    }
    command.scope = s->scope;
    auto source = s->source;
    source->dispatch(std::move(command));
}
