// Offline contract only. No cross-account production grant or provider login.
#include "../MaiSessionRelay.h"
#include "../../MaiIM/MaiIMMessageManager.h"
#include <stdexcept>
#include <tuple>
#include <set>

#define CHECK(value) do { if (!(value)) throw std::runtime_error(#value); } while (false)
using namespace MaiSessionRelay;

int main() {
    const Channel ready{true, true, true, true};
    Policy p{ready, ready, MaiIMNative};
    CHECK(plan({}, State::New).action == Action::Reject);
    CHECK(plan(p, State::New).route == MaiIMNative);
    CHECK(plan(p, State::New, MaiIMTencent).action == Action::Reject);
    p.native.availableForNewRequests = false;
    CHECK(plan(p, State::New).action == Action::Reject);
    p.selected = MaiIMTencent;
    CHECK(plan(p, State::New).route == MaiIMTencent);
    p.selected = MaiIMUnsupported;
    CHECK(plan(p, State::New).action == Action::Reject);
    p.selected = MaiIMTencent;
    p.tencent.receiverCanReceive = false;
    CHECK(plan(p, State::New).action == Action::Reject);
    p.tencent = ready;
    CHECK(plan(p, State::Reserved, MaiIMNative).action == Action::Wait);
    for (auto state : {State::Accepted, State::OutcomeUnknown}) {
        auto decision = plan(p, state, MaiIMNative);
        CHECK(decision.route == MaiIMNative && decision.action == Action::QueryOriginal);
    }
    p.native = ready;
    CHECK(plan(p, State::Reserved, MaiIMTencent).route == MaiIMTencent);
    p.tencent.authorized = false;
    CHECK(plan(p, State::Reserved, MaiIMTencent).action == Action::Reject);
    CHECK(plan(p, State::Terminal, MaiIMNative).action == Action::Done);

    // The same business call and payload can bind either provider. Duplicate
    // callbacks, other devices and a replay via a different provider cannot
    // independently schedule another operation in the simulated owner ledger.
    const Grant grant{"A", "B", "share", "epoch", "phone", 100, true};
    Delivery d{"A", "B", "phone", "share", "epoch", "r", MaiIMNative, true};
    CHECK(admit(grant, d, MaiIMNative, 100) == Admission::Reject);
    CHECK(admit(grant, d, MaiIMTencent, 1) == Admission::Reject);
    d.authenticatedSender = "other";
    CHECK(admit(grant, d, MaiIMNative, 1) == Admission::Reject);
    d.authenticatedSender = "A";
    d.directLiveInput = false;
    CHECK(admit(grant, d, MaiIMNative, 1) == Admission::Reject);
    d.directLiveInput = true;
    d.generation = "old";
    CHECK(admit(grant, d, MaiIMNative, 1) == Admission::Reject);
    d.generation = "epoch";
    d.localInstallation = "tablet";
    CHECK(admit(grant, d, MaiIMNative, 1) == Admission::ViewOnly);
    d.localInstallation = "phone";
    std::set<std::tuple<std::string, std::string, std::string>> claimed;
    int calls = 0, accepted = 0, executions = 0;
    for (auto route : {MaiIMNative, MaiIMTencent}) {
        MaiIM::MessageManager manager([&](const MaiIM::OutgoingMessage& msg, MaiIM::SendCallback cb) {
            CHECK(msg.receiver == "B" && msg.groupID.empty() && msg.message.kind == MaiIM::MessageKind::Custom);
            ++calls;
            d.actual = route;
            d.requestID = msg.message.data;
            CHECK(admit(grant, d, route, 1) == Admission::ClaimRequired);
            if (claimed.emplace(d.localAccount, d.authenticatedSender, d.requestID).second) ++executions;
            cb.OnSuccess({});
        });
        manager.SendMessage(manager.CreateCustomMessage("r"), "B", "", {
            [&](const auto&) { ++accepted; }, [](auto, const auto&) { CHECK(false); }});
    }
    CHECK(calls == 2 && accepted == 2 && executions == 1);
}
