#ifndef MAICHAT_IM_CONVERSATION_H
#define MAICHAT_IM_CONVERSATION_H

#include "Message.h"
#include <vector>
#include <utility>

namespace IM {
// Returned message identity is distinct from both the outgoing operation ID
// and the inbox delivery. History reads never advance an ACK or read cursor.
struct HistoryOption {
    std::string userID, groupID, before;
    std::uint32_t count = 20;
};
struct ReceivedMessage {
    std::string messageID, sender, receiver, groupID;
    std::int64_t timestampMillis = 0;
    MessageDraft content;
    std::string fileID;
    // Metadata accepted by the same verified download step for history
    // and realtime delivery. Never a signed URL or a local path.
    std::string fileEnvelope;
    bool recalled = false;
    bool muted = false;
};
struct Conversation {
    std::string conversationID;
    ReceivedMessage lastMessage;
    std::uint64_t unreadCount = 0;
    bool pinned = false, muted = false;
};
struct RoomPreference {
    std::string room;
    bool pinned = false, muted = false;
};
struct ProfileUpdate {
    std::string userID, avatarURL;
    bool online = false;
};
struct ProfilePage {
    std::string cursor;
    std::vector<ProfileUpdate> profiles;
};
struct MessageReadReceipt {
    std::string messageID;
    std::uint64_t readCount = 0;
    std::int64_t readAtMillis = 0;
};
struct GroupMessageReaders {
    std::vector<std::string> read, unread;
};
template<class Item> struct Page {
    std::vector<Item> items;
    std::string nextCursor;
    bool isFinished = true;
};
template<class T> struct ValueCallback {
    std::function<void(const T&)> OnSuccess;
    std::function<void(SendError, const std::string&)> OnError;
};

struct GroupInfo {
    std::string groupID, name;
    std::uint32_t memberCount = 0;
    bool pendingActivation = false;
    int unreadCount = -1;
    std::string activationError;
};

template<class T> void unsupported(const ValueCallback<T>& callback) {
    if (callback.OnError) callback.OnError(SendError::Unsupported,"unsupported");
}
}

#endif
