#pragma once

#include "../IM/IIMClient.h"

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
using IM::RoomPreference;
using IM::ProfilePage;

using ChatReply = std::function<void(int, std::string)>;
using ChatPost = std::function<void(std::string, std::string, ChatReply)>;

// The host sends method, relative path and body to the account service.
// This transport must have the same login lifetime as the chat transport.
using AccountRequest = std::function<void(std::string, std::string, std::string, ChatReply)>;
class FriendshipManager final : public IM::IFriendshipManager {
public:
    void SetSelfAvatar(const std::string& url,ValueCallback<bool> cb) const override;
    void WatchProfiles(const std::vector<std::string>& users,const std::string& cursor,ValueCallback<ProfilePage> cb) const override;
    using List = std::vector<IM::FriendInfo>;
    explicit FriendshipManager(AccountRequest request, ValueCallback<List> observer = {}, ChatPost chat = {})
        : request_(std::move(request)), observer_(std::move(observer)), chat_(std::move(chat)) {}
    void GetBlackList(ValueCallback<std::vector<std::string>> cb) const override;
    void SetBlocked(const std::string& peer,bool blocked,ValueCallback<bool> cb) const override;
    void GetUserStatus(const std::vector<std::string>& ids,ValueCallback<std::vector<IM::UserStatus>> cb) const override;
    void RefreshFriendList() const override { GetFriendList(observer_); }
    void GetFriendList(ValueCallback<List> cb) const override;
    void AddFriend(const std::string& account, ValueCallback<bool> cb) const override;
    void DeleteFriend(const std::string& account, ValueCallback<bool> cb) const override;
    void GetFriendApplicationList(ValueCallback<std::vector<IM::FriendApplication>> cb) const override;
    void DecideApplication(const std::string& requestID, bool accept, ValueCallback<bool> cb) const override;
private:
    AccountRequest request_;
    ValueCallback<List> observer_;
    ChatPost chat_;
};

class MessageManager final : public IM::MessageManager {
public:
    void RevokeMessage(const std::string& id,ValueCallback<bool> cb) const override;
    explicit MessageManager(Transport transport, ChatPost queries = {})
        : IM::MessageManager(std::move(transport)), queries_(std::move(queries)) {}
    bool SupportsReadReceiptsFor(const std::string& id) const override { return id.rfind("mi_",0)==0; }
    void GetHistoryMessageList(const HistoryOption& option, ValueCallback<Page<ReceivedMessage>> callback) const override;
    void FindMessages(const std::vector<std::string>& ids,ValueCallback<std::vector<ReceivedMessage>> cb) const override;
    void SendMessageReadReceipts(const std::string& receiver, const std::string& groupID,
                                 const std::string& through, ValueCallback<bool> callback) const override;
    void GetMessageReadReceipts(const std::vector<std::string>& ids,
                                ValueCallback<std::vector<MessageReadReceipt>> callback) const override;
    void GetGroupMessageReaders(const std::string& id, ValueCallback<IM::GroupMessageReaders> cb) const override;
    void ClearHistory(const std::string& peer, const std::string& group, const std::string& operation,
                      ValueCallback<bool> cb) const override;

private:
    ChatPost queries_;
};

class GroupManager final : public IM::IGroupManager {
public:
    void InviteGroupMember(const std::string& group,const std::vector<std::string>& members,ValueCallback<bool> cb) const override;
    void DismissGroup(const std::string& group,ValueCallback<bool> cb) const override;
    void MuteGroupMember(const std::string& group,const std::string& peer,std::uint32_t seconds,ValueCallback<bool> cb) const override;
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
    void SetPreferences(const std::string& peer,const std::string& group,std::optional<bool> pinned,std::optional<bool> muted,ValueCallback<bool> cb) const override;
    void GetPreferences(ValueCallback<std::vector<RoomPreference>> cb) const override;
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

// One provider per login, usable without a vendor SDK. The host owns its
// event registry and publishes after a durable insert, never on a raw poll.
class ChatClient final : public IM::IIMClient {
public:
    void Connect(const std::string& owner,ValueCallback<bool> cb) const override;
    void Disconnect(ValueCallback<bool> cb) const override;
    struct Delivery {
        std::string ticket;
        ReceivedMessage message;
        // Validated file envelope for DownloadFile. No URL or host path.
        std::string media;
    };
    using SessionFactory = std::function<std::unique_ptr<IM::SessionTransport>(IM::SessionTransport::Handler)>;
    ChatClient(IM::MessageEvents& events, ChatPost post, AccountRequest account,
               MessageManager::Transport send, SessionFactory sessions = {},
               ValueCallback<FriendshipManager::List> observer = {})
        : events_(events), post_(post), messages_(std::move(send),post), groups_(post), conversations_(post),
          friends_(std::move(account),std::move(observer),std::move(post)), sessions_(std::move(sessions)) {}
    // Polling alone never confirms storage, fires a listener or marks read.
    void Poll(const std::string& owner, const std::string& after, ValueCallback<Page<Delivery>> cb) const;
    void SettleDelivery(const std::string& ticket, bool stored, ValueCallback<bool> cb = {}) const;
    IM::IMessageManager& Messages() override { return messages_; }
    IM::IGroupManager& Groups() override { return groups_; }
    IM::IConversationManager& Conversations() override { return conversations_; }
    IM::IFriendshipManager& Friends() override { return friends_; }
    IM::IIMEvents& Events() override { return events_; }
    std::unique_ptr<IM::SessionTransport> CreateSessionTransport(IM::SessionTransport::Handler handler) override {
        return sessions_ ? sessions_(std::move(handler)) : nullptr;
    }
private:
    IM::MessageEvents& events_;
    ChatPost post_;
    MessageManager messages_;
    GroupManager groups_;
    ConversationManager conversations_;
    FriendshipManager friends_;
    SessionFactory sessions_;
};
}
