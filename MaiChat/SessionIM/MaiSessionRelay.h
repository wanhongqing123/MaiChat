#pragma once

#include "../MaiIM/MaiIMC.h"
#include <cstdint>
#include <string>

// Application policy above ordinary custom C2C messaging. These inputs come
// from the authenticated directory and durable outbox, never from a peer's
// JSON. An empty/default policy grants nothing. No network or execution here.
namespace MaiSessionRelay {
struct Channel {
    bool senderCanSend = false;
    bool receiverCanReceive = false;
    bool authorized = false;
    bool availableForNewRequests = false;

    bool usable() const { return senderCanSend && receiverCanReceive && authorized; }
    bool ready() const { return usable() && availableForNewRequests; }
};

struct Policy {
    Channel native, tencent;
    MaiIMRoute selected = MaiIMUnsupported;
};

enum class State { New, Reserved, OutcomeUnknown, Accepted, Terminal };
enum class Action { Reject, ReserveAndSend, ResumeOriginal, QueryOriginal, Wait, Done };

struct Decision {
    Action action = Action::Reject;
    MaiIMRoute route = MaiIMUnsupported;
};

// Reserve with a compare-and-set on the logical request *before* calling
// the adapter. A process restart after handoff must resolve as unknown.
// Availability alone is never evidence that a prior attempt failed.
inline Decision plan(const Policy& policy, State state, MaiIMRoute pinned = MaiIMUnsupported) {
    if (state == State::New) {
        if (pinned != MaiIMUnsupported) return {};
        // An unavailable selected provider never picks its sibling.
        if ((policy.selected == MaiIMNative && policy.native.ready()) ||
            (policy.selected == MaiIMTencent && policy.tencent.ready()))
            return {Action::ReserveAndSend, policy.selected};
        return {};
    }
    if (state == State::Terminal) return {Action::Done, pinned};
    const auto* channel = pinned == MaiIMNative ? &policy.native :
                          pinned == MaiIMTencent ? &policy.tencent : nullptr;
    if (!channel || !channel->usable()) return {};
    if (state == State::OutcomeUnknown || state == State::Accepted)
        return {Action::QueryOriginal, pinned};
    if (state != State::Reserved) return {};
    return {channel->ready() ? Action::ResumeOriginal : Action::Wait, pinned};
}

// A share resolves on B's side only. The receiving MaiChat installation may
// forward to a different B-owned host (e.g. a MaiIM-only Studio). Other
// installations can display authorized copies but may not forward them.
struct Grant {
    std::string sender, recipient, share, generation, forwarder;
    std::int64_t expiresAt = 0;
    bool allowsInput = false;
};
struct Delivery {
    std::string authenticatedSender, localAccount, localInstallation;
    std::string share, generation, requestID;
    MaiIMRoute actual = MaiIMUnsupported;
    bool directLiveInput = false;
};
enum class Admission { Reject, ViewOnly, ClaimRequired };

// ClaimRequired only permits an atomic claim of the original request in the
// owner's ledger. It never authorizes direct execution from an IM callback.
inline Admission admit(const Grant& grant, const Delivery& item, MaiIMRoute expected, std::int64_t now) {
    if (!item.directLiveInput || !grant.allowsInput || now <= 0 || grant.expiresAt <= now ||
        (expected != MaiIMTencent && expected != MaiIMNative) || item.actual != expected ||
        grant.sender.empty() || grant.recipient.empty() || grant.sender == grant.recipient ||
        grant.share.empty() || grant.generation.empty() || grant.forwarder.empty() ||
        item.requestID.empty() || item.localInstallation.empty() ||
        grant.sender != item.authenticatedSender || grant.recipient != item.localAccount ||
        grant.share != item.share || grant.generation != item.generation)
        return Admission::Reject;
    return grant.forwarder == item.localInstallation ? Admission::ClaimRequired : Admission::ViewOnly;
}
}
