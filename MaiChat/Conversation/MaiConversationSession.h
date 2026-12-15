#pragma once
#include "MaiConversationProtocol.h"
#include <memory>

// One owner-loop session per authenticated backend/account/thread. The host
// supplies trusted bindings, never constructs a route from message text. Wire
// transports authenticate their callers before receiving a port. A port is
// independently revocable; closing it does not stop another client's turn.
//
// Use on one serialized executor. A backend that produces worker callbacks
// must supply postToOwner to marshal them before touching client state.
class MaiConversationSession final {
public:
    using Post = std::function<void(std::function<void()>)>;
    // OwnerRelay is held only by the host's authenticated command adapter.
    // It may change session settings but never exports local tool pages.
    enum class Access { Local, SameAccount, ReadOnly, OwnerRelay };
    MaiConversationSession(MaiConversationIdentity identity, std::shared_ptr<MaiConversationSource> source,
                           Post postToOwner = {});
    ~MaiConversationSession();
    MaiConversationSession(const MaiConversationSession&) = delete;
    MaiConversationSession& operator=(const MaiConversationSession&) = delete;

    const MaiConversationIdentity& identity() const;
    std::shared_ptr<MaiConversationSource> port(Access access);
    bool hasRemotePorts() const;
    void shutdown();

private:
    struct State;
    struct Port;
    std::shared_ptr<State> state_;
};
