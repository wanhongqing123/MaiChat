// Deliberately builds with the public directory alone and no SDK libraries.
#include "IIMClient.h"
#include <stdexcept>
#define CHECK(x) do { if (!(x)) throw std::runtime_error(#x); } while(false)

class TestClient final : public IM::IIMClient, public IM::IGroupManager,
                         public IM::IConversationManager, public IM::IFriendshipManager {
public:
    explicit TestClient(IM::MessageManager::Transport send) : messages(std::move(send)) {}
    IM::IMessageManager& Messages() override { return messages; }
    IM::IGroupManager& Groups() override { return *this; }
    IM::IConversationManager& Conversations() override { return *this; }
    IM::IFriendshipManager& Friends() override { return *this; }
    IM::IIMEvents& Events() override { return events; }
    std::unique_ptr<IM::SessionTransport> CreateSessionTransport(IM::SessionTransport::Handler) override { return {}; }
    void GetConversationList(const std::string&,std::uint32_t,IM::ValueCallback<IM::Page<IM::Conversation>> cb) const override { IM::unsupported(cb); }
    void GetTotalUnreadMessageCount(IM::ValueCallback<std::uint64_t> cb) const override { IM::unsupported(cb); }
    void GetJoinedGroupList(IM::ValueCallback<std::vector<IM::GroupInfo>> cb) const override { IM::unsupported(cb); }
    void CreateGroup(const std::string&, const std::vector<std::string>&, const std::string&,
                     IM::ValueCallback<IM::GroupInfo> cb) const override { IM::unsupported(cb); }
    void RefreshFriendList() const override {}
    void AddFriend(const std::string&, IM::ValueCallback<bool> cb) const override { IM::unsupported(cb); }
    void DeleteFriend(const std::string&, IM::ValueCallback<bool> cb) const override { IM::unsupported(cb); }
    void GetFriendApplicationList(IM::ValueCallback<std::vector<IM::FriendApplication>> cb) const override { IM::unsupported(cb); }
    void DecideApplication(const std::string&,bool,IM::ValueCallback<bool> cb) const override { IM::unsupported(cb); }
    IM::MessageEvents events;
private:
    IM::MessageManager messages;
};

static void business(IM::IIMClient& client) {
    auto& im=client.Messages();
    auto draft=im.CreateTextMessage("hello");
    int callbacks=0;
    auto id=im.SendMessage(draft,"peer","",{[&](const IM::SendReceipt&){++callbacks;},{}});
    CHECK(!id.empty() && callbacks==1);
    im.GetHistoryMessageList({},{{},[&](auto error,const auto&){CHECK(error==IM::SendError::Unsupported);++callbacks;}});
    CHECK(callbacks==2);
}

int main() {
    int sends=0,events=0;
    TestClient a([&](const auto& request,auto result){
        CHECK(request.receiver=="peer" && request.message.text=="hello");
        ++sends;
        result.OnSuccess({});
        result.OnError(IM::SendError::OutcomeUnknown,"late");
    });
    TestClient b([&](const auto&,auto result){ ++sends;result.OnSuccess({}); });
    business(a);
    business(b);
    CHECK(sends==2);
    IM::IIMEvents::Subscription id=0;
    id=a.Events().AddAdvancedMsgListener([&](const auto&){++events;a.Events().RemoveAdvancedMsgListener(id);});
    a.events.OnRecvNewMessage({});
    a.events.OnRecvNewMessage({});
    b.events.OnRecvNewMessage({});
    CHECK(events==1);
}
