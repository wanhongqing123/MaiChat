#pragma once

#include "../IM/IMessageManager.h"
#include "../IM/IConversationManager.h"
#include "../IM/IGroupManager.h"
#include "../IM/IFriendshipManager.h"

namespace MaiIM {
// Keep existing SDK consumers source-compatible. Public types have one
// definition in the independent application contract.
using IM::MessageDraft;
using IM::MessageKind;
using IM::Quote;
using IM::OutgoingMessage;
using IM::SendReceipt;
using IM::SendCallback;
using IM::SendError;
using IM::HistoryOption;
using IM::ReceivedMessage;
using IM::Conversation;
using IM::MessageReadReceipt;
using IM::Page;
using IM::ValueCallback;
using IM::GroupInfo;

using ChatReply = std::function<void(int, std::string)>;
using ChatPost = std::function<void(std::string, std::string, ChatReply)>;

// The host sends method, relative path and body to the account service.
// This transport must have the same login lifetime as the chat transport.
using AccountRequest = std::function<void(std::string, std::string, std::string, ChatReply)>;
class FriendshipManager final : public IM::IFriendshipManager {
public:
    using List = std::vector<IM::FriendInfo>;
    explicit FriendshipManager(AccountRequest request, ValueCallback<List> observer = {})
        : request_(std::move(request)), observer_(std::move(observer)) {}
    void RefreshFriendList() const override { GetFriendList(observer_); }
    void GetFriendList(ValueCallback<List> cb) const override;
    void AddFriend(const std::string& account, ValueCallback<bool> cb) const override;
    void DeleteFriend(const std::string& account, ValueCallback<bool> cb) const override;
    void GetFriendApplicationList(ValueCallback<std::vector<IM::FriendApplication>> cb) const override;
    void DecideApplication(const std::string& requestID, bool accept, ValueCallback<bool> cb) const override;
private:
    AccountRequest request_;
    ValueCallback<List> observer_;
};

class MessageManager final : public IM::MessageManager {
public:
    explicit MessageManager(Transport transport, ChatPost queries = {})
        : IM::MessageManager(std::move(transport)), queries_(std::move(queries)) {}
    bool SupportsReadReceiptsFor(const std::string& id) const override { return id.rfind("mi_",0)==0; }
    void GetHistoryMessageList(const HistoryOption& option, ValueCallback<Page<ReceivedMessage>> callback) const override;
    void SendMessageReadReceipts(const std::string& receiver, const std::string& groupID,
                                 const std::string& through, ValueCallback<bool> callback) const override;
    void GetMessageReadReceipts(const std::vector<std::string>& ids,
                                ValueCallback<std::vector<MessageReadReceipt>> callback) const override;
    void GetGroupMessageReaders(const std::string& id, ValueCallback<IM::GroupMessageReaders> cb) const override;

private:
    ChatPost queries_;
};

class GroupManager final : public IM::IGroupManager {
public:
    explicit GroupManager(ChatPost post) : post_(std::move(post)) {}
    bool OwnsDirectoryEntry(const std::string& id) const override { return id.rfind("mig_",0)==0; }
    void GetJoinedGroupList(ValueCallback<std::vector<GroupInfo>> callback) const override;
    void CreateGroup(const std::string& name, const std::vector<std::string>& members,
                     const std::string& operation, ValueCallback<GroupInfo> callback) const override;
    void GetGroupMemberList(const std::string& group, ValueCallback<std::vector<std::string>> cb) const override;
    void KickGroupMember(const std::string& group, const std::string& member, ValueCallback<bool> cb) const override;
    void QuitGroup(const std::string& group, ValueCallback<bool> cb) const override;
private:
    ChatPost post_;
};

class ConversationManager final : public IM::IConversationManager {
public:
    explicit ConversationManager(ChatPost post) : post_(std::move(post)) {}
    void GetConversationList(const std::string& cursor, std::uint32_t count,
                             ValueCallback<Page<Conversation>> callback) const override;
    void GetTotalUnreadMessageCount(ValueCallback<std::uint64_t> callback) const override;
private:
    ChatPost post_;
};
// The platform supplies an authenticated JSON POST, scoped to one login.
// Operation IDs come from the durable local row and never change on retry.
// The platform transfers bytes only to a URL validated by the SDK. It must
// verify the digest before completing and never forward account headers.
using ChatTransfer = std::function<void(const std::string&, const std::string&, const std::string&,
    std::uint64_t, const std::string&, std::function<void(bool)>)>;
MessageManager::Transport ChatTransport(ChatPost post);
MessageManager::Transport ChatTransport(ChatPost post, ChatTransfer transfer);
void DownloadFile(ChatPost post, ChatTransfer transfer, const std::string& messageJSON,
                  const std::string& destination, std::function<void(bool)> done);
}
