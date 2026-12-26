#pragma once

#include "Conversation.h"

namespace IM {
struct FriendApplication {
    std::string userID, displayName, avatarURL, message;
};

// Account-backed providers still own friendship authorization. A successful
// IM connection alone never means that a peer is an accepted friend.
class IFriendshipManager {
public:
    virtual ~IFriendshipManager() = default;
    virtual void RefreshFriendList() const = 0;
    virtual void AddFriend(const std::string& userID, ValueCallback<bool> callback) const = 0;
    virtual void DeleteFriend(const std::string& userID, ValueCallback<bool> callback) const = 0;
    virtual void GetFriendApplicationList(ValueCallback<std::vector<FriendApplication>> callback) const = 0;
    virtual void DecideApplication(const std::string& userID, bool accept, ValueCallback<bool> callback) const = 0;
};
}
