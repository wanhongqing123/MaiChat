#include "MaiMobileModelRetryState.h"

namespace {
bool validStatus(const MaiModelRetryStatus& status) {
    if (status.attempt < 1 || status.limit < 0 || status.delayMs < 0) return false;
    return status.waitingForConnection ? status.limit == 0
                                       : status.limit > 0 && status.attempt <= status.limit;
}
}  // namespace

void MaiMobileModelRetryState::observe(const MaiEvent& event) {
    if (event.sessionId.empty()) return;
    if (event.type == MaiEventType::SessionCreated) {
        mEntries.erase(event.sessionId);
        return;
    }
    if (event.type == MaiEventType::SessionDeleted) {
        auto& entry = mEntries[event.sessionId];
        entry.retry.reset();
        entry.messageIds.clear();
        entry.closed = entry.deleted = true;
        return;
    }
    if (event.type == MaiEventType::SessionStatus && event.detail == "running" && !event.turnId.empty()) {
        auto& entry = mEntries[event.sessionId];
        if (entry.deleted || entry.turnId == event.turnId) return;
        entry = Entry{};
        entry.turnId = event.turnId;
        entry.messageIds.insert(event.turnId);  // initial assistant is the turn owner
        return;
    }
    const auto found = mEntries.find(event.sessionId);
    if (found == mEntries.end()) return;
    auto& entry = found->second;
    if (entry.closed || entry.deleted) return;
    const bool ownsTurn = !event.turnId.empty() && entry.turnId == event.turnId;
    if (event.type == MaiEventType::ModelRequestRetrying) {
        // Never infer structured progress from English detail strings.
        if (ownsTurn && event.modelRetry && validStatus(*event.modelRetry)) entry.retry = event.modelRetry;
    } else if (event.type == MaiEventType::TurnSteeringApplied && ownsTurn) {
        if (!event.messageId.empty()) entry.messageIds.insert(event.messageId);
    } else if (event.type == MaiEventType::MessagePartDelta &&
               (event.field == "text" || event.field == "reasoning") && !event.delta.empty() &&
               entry.messageIds.count(event.messageId)) {
        // Delta events predate turnId. Only a known message of this exact turn
        // proves resumed model output; foreign/old deltas and tool output do not.
        entry.retry.reset();
    } else if (ownsTurn && (event.type == MaiEventType::MessageTextCommitted ||
                           (event.type == MaiEventType::TurnPhaseChanged &&
                            (event.detail == "executing_tools" || event.detail == "finalizing")))) {
        entry.retry.reset();
    } else if ((ownsTurn && (event.type == MaiEventType::SessionIdle ||
                             event.type == MaiEventType::SessionError ||
                             event.type == MaiEventType::TurnOutcomeUpdated)) ||
               (event.type == MaiEventType::SessionUpdated && event.field == "clear") ||
               (event.type == MaiEventType::MessageRemoved && event.messageId == entry.turnId)) {
        entry.retry.reset();
        entry.closed = true;
    }
}

std::optional<MaiMobileModelRetry> MaiMobileModelRetryState::current(const std::string& sessionId,
                                                                 const std::string& activeTurnId,
                                                                 bool busy) const {
    const auto found = mEntries.find(sessionId);
    if (!busy || found == mEntries.end()) return {};
    const auto& entry = found->second;
    if (entry.closed || entry.deleted || entry.turnId != activeTurnId || !entry.retry) return {};
    return MaiMobileModelRetry{sessionId, entry.turnId, *entry.retry};
}

void MaiMobileModelRetryState::clear() {
    mEntries.clear();
}
