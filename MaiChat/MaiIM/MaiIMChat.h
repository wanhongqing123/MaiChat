#pragma once

#include "../IM/IMessageManager.h"
#include "../IM/IConversationManager.h"
#include "../IM/IGroupManager.h"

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
