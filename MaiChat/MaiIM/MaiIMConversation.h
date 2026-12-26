#pragma once

#include "MaiIMMessage.h"
#include <vector>
#include <utility>

namespace MaiIM {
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
};
struct Conversation {
    std::string conversationID;
    ReceivedMessage lastMessage;
    std::uint64_t unreadCount = 0;
};
struct MessageReadReceipt {
    std::string messageID;
    std::uint64_t readCount = 0;
    std::int64_t readAtMillis = 0;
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

using ChatReply = std::function<void(int, std::string)>;
using ChatPost = std::function<void(std::string, std::string, ChatReply)>;

struct GroupInfo {
    std::string groupID, name;
    std::uint32_t memberCount = 0;
};
class GroupManager {
public:
    explicit GroupManager(ChatPost post) : post_(std::move(post)) {}
    void GetJoinedGroupList(ValueCallback<std::vector<GroupInfo>> callback) const;
    void CreateGroup(const std::string& name, const std::vector<std::string>& members,
                     const std::string& operation, ValueCallback<GroupInfo> callback) const;
private:
    ChatPost post_;
};

class ConversationManager {
public:
    explicit ConversationManager(ChatPost post) : post_(std::move(post)) {}
    void GetConversationList(const std::string& cursor, std::uint32_t count,
                             ValueCallback<Page<Conversation>> callback) const;
    void GetTotalUnreadMessageCount(ValueCallback<std::uint64_t> callback) const;
private:
    ChatPost post_;
};
}
