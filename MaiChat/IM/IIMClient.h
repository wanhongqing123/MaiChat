#pragma once

#include "IMessageManager.h"
#include "IConversationManager.h"
#include "IFriendshipManager.h"
#include "IGroupManager.h"
#include "IIMEvents.h"
#include "SessionTransport.h"

namespace IM {
// Business code is given one client, never a provider selector, ticket or
// vendor handle. Each getter borrows a manager for this client's lifetime.
// Separate session capability lets an account use one provider for chat and
// another for owner-only sessions without changing an in-flight message.
class IIMClient {
public:
    virtual ~IIMClient() = default;
    virtual void Connect(const std::string& owner,ValueCallback<bool> cb) const { unsupported(cb); }
    virtual void Disconnect(ValueCallback<bool> cb) const { unsupported(cb); }
    virtual IMessageManager& Messages() = 0;
    virtual IGroupManager& Groups() = 0;
    virtual IConversationManager& Conversations() = 0;
    virtual IFriendshipManager& Friends() = 0;
    virtual IIMEvents& Events() = 0;
    virtual std::unique_ptr<SessionTransport> CreateSessionTransport(SessionTransport::Handler handler) = 0;
};
}
