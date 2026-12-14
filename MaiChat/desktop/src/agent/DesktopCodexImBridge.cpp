#include "agent/DesktopCodexImBridge.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "app/RemoteIMApplication.h"
#include "MaiChatTools/DesktopRemoteSessionTools.h"
#include "MaiChatTools/DesktopSessionImBindingTools.h"
#include <QTimer>
#include <QUuid>
#include <algorithm>

namespace {
QString text(const std::string& s) {
    return QString::fromStdString(s);
}
}  // namespace

DesktopCodexImBridge::DesktopCodexImBridge(RemoteIMApplication& app, DesktopCodexBackend& backend,
                                           std::function<DesktopSessionSyncCoordinator*()> coordinator)
    : QObject(&backend), app_(&app), backend_(backend) {
    // The ordinary tool implementations marshal their own calls to the GUI
    // thread. Register only these five operations, without a second engine.
    const QPointer<DesktopCodexImBridge> guard(this);
    auto registry = std::make_shared<MaiToolRegistry>();
    registerDesktopRemoteSessionTools(*registry, this, [guard, coordinator] {
        return guard && guard->valid() && coordinator ? coordinator() : nullptr;
    });
    registerDesktopCodexImBindingTools(*registry, this,
                                       [guard] { return guard && guard->valid() ? guard.data() : nullptr; });
    if (backend.configuration_.sharedTools) {
        // The attachment tool already checks the calling thread and login
        // before materializing a file in its own current workspace.
        backend.configuration_.sharedTools->addProxies(
            *registry, [](const std::string& name) { return name == "maichat_session_attachment_open"; });
    }
    backend.configuration_.sessionTools = std::move(registry);
    reset();
    connect(&app, &RemoteIMApplication::connectionChanged, this, [this](bool) { reset(); });
    connect(&app, &RemoteIMApplication::acceptedFriendsChanged, this, [this] {
        for (const auto& peer : bindings().keys())
            if (!eligible(peer)) unbind(peer);
    });
    connect(&backend, &DesktopCodexBackend::syncEvent, this, &DesktopCodexImBridge::observe);
    connect(&app, &RemoteIMApplication::sessionImMessageAnnounced, this,
            [this](quint64 ingress, const RemoteIMMessage& m) {
                if (!valid() || !eligible(m.fromUserId) || m.direction != RemoteIMMessageDirection::Incoming ||
                    m.origin != RemoteIMMessageOrigin::Human || m.hasApprovalRequest || m.hasApprovalDecision ||
                    m.hasToolFrame || m.hasToolCard || m.text.trimmed().isEmpty() || m.text.toUtf8().size() > 16384)
                    return;
                const auto peer = m.fromUserId.toStdString();
                const auto binding = router_.bindingForPeer(scope_, peer);
                if (!binding) return;
                Router::Incoming input;
                input.account = scope_;
                input.peerId = input.senderUserId = peer;
                input.recipientUserId = m.toUserId.toStdString();
                input.messageId = m.id.toStdString();
                input.expectedBindingEpoch = binding->epoch;
                input.expectedSessionId = binding->sessionId;
                input.origin = Router::Origin::Human;
                input.live = input.hasContent = input.requirePersistence = true;
                const auto admitted = router_.accept(input);
                if (admitted.input)
                    ingress_.insert(ingress, {admitted.input->inputId, text(binding->sessionId), m.fromUserId, m.text});
            });
    connect(&app, &RemoteIMApplication::sessionImMessagePersisted, this,
            [this](quint64 ingress, bool ok, bool inserted, const QString& row, const QString&) {
                if (!ingress_.contains(ingress)) return;
                const auto input = ingress_.take(ingress);
                if (!valid() || !eligible(input.peer) || !ok || !inserted ||
                    router_.confirmPersisted(scope_, input.input, true, row.toStdString()) != Router::Status::Ok) {
                    router_.discardInput(scope_, input.input);
                    return;
                }
                texts_.insert(input.input, input.text);
                pump(input.thread);
            });
    connect(&app, &RemoteIMApplication::sessionImMessageFailed, this, [this](quint64 ingress, const QString&) {
        if (ingress_.contains(ingress)) router_.discardInput(scope_, ingress_.take(ingress).input);
    });
}

void DesktopCodexImBridge::reset() {
    router_.logout(scope_);
    ingress_.clear();
    texts_.clear();
    active_.clear();
    if (!app_ || !app_->connectionReady()) return;
    const auto account = app_->client().currentAccount();
    scope_ = {account.sdkAppId, account.ownerUserId.toStdString(), app_->connectionGeneration(),
              quint64(backend_.configuration_.options.value("account_generation").toInteger())};
    router_.activate(scope_);
}
bool DesktopCodexImBridge::valid() const {
    if (!app_ || !app_->connectionReady() || !backend_.isReady() || !backend_.configuration_.hostToolsOwnerValid ||
        !backend_.configuration_.hostToolsOwnerValid() || !backend_.configuration_.sharedTools ||
        !backend_.configuration_.sharedTools->isActive())
        return false;
    const auto account = app_->client().currentAccount();
    return account.isValid() && account.ownerUserId == backend_.account() &&
           account.ownerUserId == app_->chatState().ownerUserId() &&
           account.ownerUserId.toStdString() == scope_.ownerUserId && account.sdkAppId == scope_.sdkAppId &&
           app_->connectionGeneration() == scope_.authGeneration;
}
bool DesktopCodexImBridge::eligible(const QString& peer) const {
    if (!app_ || !app_->acceptedFriendsReady() || !app_->isAcceptedFriend(peer)) return false;
    for (const auto& contact : app_->chatState().contacts())
        if (contact.userId == peer) return true;
    return false;
}
bool DesktopCodexImBridge::bind(const QString& peer, const QString& thread, QString* error) {
    const bool root = std::any_of(backend_.sessions().begin(), backend_.sessions().end(),
                                  [&](const auto& row) { return row.id == thread.toStdString(); });
    if (!valid() || !root || !eligible(peer) || !backend_.workspaces_.contains(thread)) {
        if (error) *error = tr("请确认好友关系并先打开本机目标会话");
        return false;
    }
    const auto previous = boundSession(peer);
    const auto result = router_.bind(scope_, peer.toStdString(), thread.toStdString(),
                                     backend_.workspaceFor(thread).toStdString(), true, true);
    if (result != Router::Status::Ok) {
        if (error) *error = tr("该会话已绑定其他好友或不可用");
        return false;
    }
    if (!previous.isEmpty() && previous != thread) active_.remove(previous);
    return true;
}
void DesktopCodexImBridge::unbind(const QString& peer) {
    const auto session = boundSession(peer);
    if (router_.unbind(scope_, peer.toStdString()) != Router::Status::Ok) return;
    active_.remove(session);
    ingress_.removeIf([&](auto entry) { return entry.value().peer == peer; });
    const auto snapshot = router_.snapshot(scope_);
    texts_.removeIf([&](auto entry) {
        return std::none_of(snapshot.pending.begin(), snapshot.pending.end(),
                            [&](const auto& item) { return item.inputId == entry.key(); });
    });
}
QString DesktopCodexImBridge::boundSession(const QString& peer) const {
    const auto binding = router_.bindingForPeer(scope_, peer.toStdString());
    return binding ? text(binding->sessionId) : QString();
}
QHash<QString, QString> DesktopCodexImBridge::bindings() const {
    QHash<QString, QString> result;
    if (valid())
        for (const auto& b : router_.snapshot(scope_).bindings) result.insert(text(b.peerId), text(b.sessionId));
    return result;
}
void DesktopCodexImBridge::pump(const QString& thread) {
    if (!valid() || active_.contains(thread) || backend_.turns_.contains(thread)) return;
    const auto workspace = backend_.workspaceFor(thread).toStdString();
    const auto next = router_.reserveNext(scope_, thread.toStdString(), workspace, true);
    if (!next.reservation) return;
    const auto& lease = *next.reservation;
    const auto content = texts_.take(lease.input.inputId);
    const auto request = "im-bound-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!eligible(text(lease.input.binding.peerId)) || content.isEmpty() ||
        !backend_.runtime_->dispatch({{"command", "send"},
                                      {"request_id", request},
                                      {"thread_id", thread},
                                      {"idle_only", true},
                                      {"text", content}})) {
        router_.releaseReservation(lease.token, scope_, workspace, false);
        return;
    }
    active_.insert(thread, Run{lease, request});
}
void DesktopCodexImBridge::observe(const QString& thread, const QString& kind, const QString& request,
                                   const std::vector<MaiConversationEvent>& events, const QString&) {
    if (!valid() || thread.isEmpty()) return;
    if (kind == "session_deleted" || kind == "session_cleared" || kind == "session_settings") {
        for (const auto& binding : router_.snapshot(scope_).bindings)
            if (binding.sessionId == thread.toStdString() &&
                (kind != "session_settings" || binding.workspaceKey != backend_.workspaceFor(thread).toStdString()))
                unbind(text(binding.peerId));
    }
    if (kind == "error" && active_.contains(thread) && active_.value(thread).request == request)
        return finish(thread, false);
    if (kind != "core_event") return;
    for (const auto& event : events) {
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
            if (active_.contains(thread) && active_.value(thread).turn == text(outcome->turnId))
                finish(thread, outcome->state == MaiConversationTurnState::Completed);
            else
                pump(thread);
            continue;
        }
        auto run = active_.find(thread);
        if (run == active_.end()) continue;
        if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
            if (text(receipt->requestId) != run->request) {
                finish(thread, false);
                continue;
            }
            run->user = text(receipt->messageId);
        }
        if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
            if (message->role == MaiConversationRole::User && message->id == run->user.toStdString())
                run->turn = text(message->turnId);
            if (message->role != MaiConversationRole::Assistant || run->turn.isEmpty() ||
                text(message->turnId) != run->turn || message->completedMillis <= 0)
                continue;
            QString body;
            for (const auto& part : message->parts)
                if (part.kind == MaiConversationPartKind::Text) body += text(part.text);
            if (!body.trimmed().isEmpty()) {
                run->assistant = text(message->id);
                run->output = body;
            }
        }
    }
}
void DesktopCodexImBridge::finish(const QString& thread, bool success) {
    const auto run = active_.take(thread);
    const auto& binding = run.lease.input.binding;
    const auto& workspace = binding.workspaceKey;
    const auto token = run.lease.token;
    const auto peer = text(binding.peerId);
    const Router::TurnReceipt receipt{run.user.toStdString(), run.assistant.toStdString(), run.turn.toStdString()};
    if (!success || run.output.isEmpty() || !valid() || !eligible(peer) ||
        router_.bindReceipt(token, receipt, scope_, workspace) != Router::Status::Ok) {
        router_.releaseReservation(token, scope_, workspace, false);
    } else if (router_.beginOutput(token, receipt, scope_, workspace, 1) == Router::Status::Ok) {
        const QPointer<DesktopCodexImBridge> guard(this);
        const auto current = [guard, peer, binding] {
            if (!guard || !guard->valid() || !guard->eligible(peer)) return false;
            const auto now = guard->router_.bindingForPeer(binding.account, binding.peerId);
            return now && now->epoch == binding.epoch && now->sessionId == binding.sessionId &&
                   guard->backend_.workspaceFor(text(binding.sessionId)).toStdString() == binding.workspaceKey;
        };
        if (current()) app_->sendMachineTextTo(peer, run.output, {}, current);
        if (!guard) return;
        router_.acknowledgeDispatch(token, receipt, scope_, workspace, 0);
    }
    QTimer::singleShot(0, this, [this, thread] { pump(thread); });
}
