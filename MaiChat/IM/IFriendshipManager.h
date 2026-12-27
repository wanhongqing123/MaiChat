#pragma once

#include "Conversation.h"

namespace IM {
struct FriendApplication {
    std::string userID, displayName, avatarURL, message;
    // Account-backed requests have an immutable decision handle. Providers
    // that decide by peer ID can leave this empty.
    std::string requestID;
};
struct FriendInfo {
    std::string accountID, userID, displayName;
};

// Account-backed providers still own friendship authorization. A successful
// IM connection alone never means that a peer is an accepted friend.
class IFriendshipManager {
public:
    virtual ~IFriendshipManager() = default;
    virtual void RefreshFriendList() const = 0;
    virtual void GetFriendList(ValueCallback<std::vector<FriendInfo>> cb) const { unsupported(cb); }
    virtual void AddFriend(const std::string& userID, ValueCallback<bool> callback) const = 0;
    virtual void DeleteFriend(const std::string& userID, ValueCallback<bool> callback) const = 0;
    virtual void GetFriendApplicationList(ValueCallback<std::vector<FriendApplication>> callback) const = 0;
    virtual void DecideApplication(const std::string& handle, bool accept, ValueCallback<bool> callback) const = 0;
};
}
