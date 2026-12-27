// Test the distributed C++ API against the actual Node message service.
// Each line is a local transport operation; the harness holds the file bytes.
#include <MaiIM.h>
#include "../../../MaiAgent/third_party/nlohmann/json.hpp"
#include <iostream>
#include <stdexcept>
#include <vector>
using namespace MaiIM;
using J = nlohmann::json;
#define CHECK(c) do { if (!(c)) throw std::runtime_error(#c); } while (0)
static J call(const std::string& user, const std::string& action, const J& body) {
    std::cout << J{{"user",user},{"action",action},{"body",body}}.dump() << std::endl;
    std::string reply;
    CHECK(std::getline(std::cin,reply));
    return J::parse(reply);
}
static ChatPost as(const std::string& user) {
    return [user](std::string action,std::string data,ChatReply done) {
        const auto reply=call(user,action,J::parse(data));
        done(reply.at("statusCode"),reply.at("body").dump());
    };
}
static AccountRequest account(const std::string& user) {
    return [user](std::string method,std::string path,std::string body,ChatReply done) {
        CHECK((method=="GET")==body.empty());
        const auto result=call(user,"account",{{"path",path},{"method",method},
            {"data",body.empty()?J::object():J::parse(body)}});
        done(result.at("statusCode"),result.at("body").dump());
        done(500,"{}");
    };
}
int main() {
    const auto alice=as("alice"), bob=as("bob");
    unsigned changes=0;
    auto unexpected=[](auto,const auto& e){throw std::runtime_error(e);};
    ValueCallback<bool> changed{[&](bool ok){CHECK(ok);++changes;},unexpected};
    IM::MessageEvents aliceEvents,bobEvents,mobileEvents;
    ChatClient aliceClient(aliceEvents,alice,account("alice"),ChatTransport(alice));
    ChatClient bobClient(bobEvents,bob,account("bob"),ChatTransport(bob));
    const auto mobile=as("bob-mobile");
    ChatClient phone(mobileEvents,mobile,account("bob"),ChatTransport(mobile));
    IM::IIMClient& sender=aliceClient;
    IM::IIMClient& recipient=bobClient;
    auto& from=sender.Friends();
    auto& to=recipient.Friends();
    std::string old;
    for (bool accept:{false,true}) {
        from.AddFriend("account_bob",changed);
        std::string id;
        to.GetFriendApplicationList({[&](const auto& rows){
            CHECK(rows.size()==1 && rows.front().userID=="alice");
            id=rows.front().requestID;
        },unexpected});
        CHECK(!id.empty() && id!=old);
        to.DecideApplication(id,accept,changed);
        old=id;
    }
    from.GetFriendList({[&](const auto& rows){
        CHECK(rows.size()==1 && rows[0].userID=="bob" && rows[0].accountID=="account_bob");
        ++changes;
    },unexpected});
    CHECK(changes==5);
    unsigned puts=0,gets=0,accepted=0;
    const std::string hash(64,'a');
    ChatTransfer transfer=[&](const std::string& method,const std::string& url,const std::string& path,
                             std::uint64_t size,const std::string& sha,std::function<void(bool)> done) {
        CHECK(url.find("https://fixture.oss-test.aliyuncs.com/studio-mail/alice/")==0);
        CHECK(size==29 && sha==hash);
        if (method=="PUT") {++puts; CHECK(path=="private/input.png");}
        else {++gets; CHECK(path=="private/output.png");}
        CHECK(call("media",method,{{"url",url},{"size",size}}).at("ok"));
        done(true);
        done(false); // late completion cannot submit twice
    };
    MessageManager source(ChatTransport(alice,transfer),alice);
    MessageManager target(ChatTransport(bob,transfer),bob);
    std::string first,remote;
    std::vector<unsigned> progress;
    SendCallback cb{[&](const SendReceipt& r) {
        CHECK(r.timestampMillis>0 && r.messageID.find("mi_")==0);
        remote=r.messageID;
        ++accepted;
    }, [](auto, const auto& error){throw std::runtime_error(error);},
    [&](unsigned pct){progress.push_back(pct);}};
    auto draft=source.CreateTextMessage("hello");
    const auto clientID=source.SendMessage(draft,"bob","",cb);
    CHECK(!clientID.empty() && accepted==1);
    first=remote;
    auto reply=source.CreateQuoteMessage(source.CreateTextMessage("more"),{first,"alice","hello","text"});
    source.SendMessage(reply,"bob","",cb);
    CHECK(accepted==2);
    auto image=source.CreateImageMessage("private/input.png");
    image.text="image caption";
    image.captionAbove=true;
    image.sizeBytes=29;
    image.sha256=hash;
    image.clientID="once";
    source.SendMessage(image,"bob","",cb);
    CHECK(accepted==3 && puts==1 && progress==std::vector<unsigned>({0,100}));
    const auto imageID=remote;
    source.SendMessage(image,"bob","",cb);
    CHECK(accepted==4 && puts==1 && remote==imageID);
    const auto inbox=call("bob","poll",J::object()).at("body").at("messages");
    CHECK(inbox.size()==3);
    CHECK(inbox[2]["content"]=="image caption" && inbox[2]["caption_above"]==true);
    CHECK(inbox[2].dump().find("private/")==std::string::npos);
    unsigned downloads=0;
    DownloadFile(bob,transfer,inbox[2].dump(),"private/output.png",[&](bool ok){CHECK(ok);++downloads;});
    CHECK(gets==1 && downloads==1);
    for (const auto& item:inbox) CHECK(call("bob","ack",{{"ids",J::array({item["delivery_id"]})}})["statusCode"]==200);
    CHECK(call("bob","poll",J::object())["body"]["messages"].empty());
    unsigned queries=0;
    auto error=[](auto,const auto& e){throw std::runtime_error(e);};
    auto& chats=recipient.Conversations();
    // A desktop commit must not consume the phone's delivery. Reading on one
    // device, in contrast, affects both instances of the account.
    unsigned checks=0;
    phone.Poll("bob","",{[&](const auto& page){
        CHECK(page.items.size()==3 && page.isFinished);
        CHECK(page.items.front().message.messageID==first && page.items.back().message.messageID==imageID);
        for (const auto& item:page.items) {
            phone.SettleDelivery(item.ticket,true,{[&](bool ok){CHECK(ok);++checks;},error});
        }
    },error});
    CHECK(checks==3);
    phone.Poll("bob","",{[&](const auto& page){CHECK(page.items.empty());++checks;},error});
    auto expectRoom=[&](IM::IIMClient& client,const std::string& room,const std::string& latest,std::uint64_t unread) {
        bool seen=false;
        client.Conversations().GetConversationList("",10,{[&](const auto& page){
            for(const auto& row:page.items) if (row.conversationID==room) {
                CHECK(!seen);
                CHECK(row.lastMessage.messageID==latest);
                CHECK(row.unreadCount==unread);
                seen=true;
            }
        },error});
        CHECK(seen);
    };
    expectRoom(phone,"direct:alice",imageID,3);
    chats.GetTotalUnreadMessageCount({[&](auto n){CHECK(n==3);++queries;},error});
    chats.GetConversationList("",10,{[&](const auto& page){
        CHECK(page.isFinished && page.items.size()==1 && page.items[0].unreadCount==3);
        CHECK(page.items[0].lastMessage.messageID==imageID);
        ++queries;
    },error});
    std::string next;
    target.GetHistoryMessageList({"alice","","",2},{[&](const auto& page){
        CHECK(!page.isFinished && page.items.size()==2);
        CHECK(page.items[0].content.fileName=="input.png" && page.items[0].content.captionAbove);
        CHECK(page.items[1].content.quote && page.items[1].content.quote->messageID==first);
        next=page.nextCursor;
        ++queries;
    },error});
    target.GetHistoryMessageList({"alice","",next,2},{[&](const auto& page){
        CHECK(page.isFinished && page.items.size()==1 && page.items[0].messageID==first);
        ++queries;
    },error});
    phone.Messages().SendMessageReadReceipts("alice","",first,{[&](bool ok){CHECK(ok);++checks;},error});
    expectRoom(recipient,"direct:alice",imageID,2);
    target.SendMessageReadReceipts("alice","",imageID,{[&](bool ok){CHECK(ok);++queries;},error});
    expectRoom(phone,"direct:alice",imageID,0);
    CHECK(checks==5);
    chats.GetTotalUnreadMessageCount({[&](auto n){CHECK(n==0);++queries;},error});
    source.GetMessageReadReceipts({first,imageID},{[&](const auto& items){
        CHECK(items.size()==2 && items[0].readCount==1 && items[1].readAtMillis>0);
        ++queries;
    },error});
    CHECK(queries==7);
    // Preserve the original AAC bytes and the short voice duration through
    // admission, delivery, download and a later history read.
    const auto sample=call("media","sample",J::object());
    const auto bytes=sample.at("size").get<std::uint64_t>();
    const auto digest=sample.at("sha256").get<std::string>();
    unsigned voicePuts=0,voiceGets=0;
    ChatTransfer audio=[&](const std::string& method,const std::string& url,const std::string& path,
                            std::uint64_t size,const std::string& sha,std::function<void(bool)> done) {
        CHECK(size==bytes && sha==digest && path=="private/voice.m4a");
        CHECK(url.find("https://fixture.oss-test.aliyuncs.com/studio-mail/alice/")==0);
        if (method=="PUT") ++voicePuts;
        else { CHECK(method=="GET"); ++voiceGets; }
        done(call("media",method,{{"url",url},{"size",size},{"sha256",sha}}).at("ok"));
    };
    MessageManager speaker(ChatTransport(alice,audio),alice);
    auto recording=speaker.CreateSoundMessage("private/voice.m4a",1);
    recording.sizeBytes=bytes;
    recording.sha256=digest;
    speaker.SendMessage(recording,"bob","",cb);
    CHECK(accepted==5 && voicePuts==1);
    const auto sounds=call("bob","poll",J::object()).at("body").at("messages");
    CHECK(sounds.size()==1 && sounds[0]["kind"]=="voice" && sounds[0]["attachment"]["duration"]==1);
    unsigned pages=0;
    ChatClient::Delivery voice;
    const auto receive=[&](const auto& page) {
        CHECK(page.isFinished && page.items.size()==1);
        voice=page.items.front();
        CHECK(voice.message.messageID==remote && voice.message.receiver=="bob");
        CHECK(voice.message.content.kind==MessageKind::Sound && voice.message.content.duration==1);
        ++pages;
    };
    // A failed local save must not discard the inbox item or mark it read.
    bobClient.Poll("bob","",{receive,error});
    bobClient.SettleDelivery(voice.ticket,false,changed);
    bobClient.Poll("bob","",{[&](const auto& page){CHECK(page.items.empty());++pages;},error});
    call("clock","advance",J::object());
    bobClient.Poll("bob","",{receive,error});
    CHECK(pages==3 && voice.ticket==sounds[0]["delivery_id"]);
    DownloadFile(bob,audio,voice.media,"private/voice.m4a",[&](bool ok){CHECK(ok);++downloads;});
    CHECK(voiceGets==1 && downloads==2);
    bobClient.SettleDelivery(voice.ticket,true,changed);
    bobClient.Poll("bob","",{[&](const auto& page){CHECK(page.items.empty());++pages;},error});
    chats.GetTotalUnreadMessageCount({[&](auto n){CHECK(n==1);++pages;},error});
    CHECK(pages==5);
    target.GetHistoryMessageList({"alice","","",1},{[&](const auto& page){
        CHECK(page.items.size()==1 && page.items[0].messageID==remote);
        const auto& item=page.items[0].content;
        CHECK(item.kind==MessageKind::Sound && item.duration==1 && item.fileName=="voice.m4a");
        CHECK(item.sizeBytes==bytes && item.sha256==digest);
        ++queries;
    },error});
    CHECK(queries==8);
    auto& groups=sender.Groups();
    std::string id;
    groups.CreateGroup("My team", {"bob"}, "create-op", {[&](const auto& group){
        CHECK(group.memberCount==2 && group.name=="My team");
        id=group.groupID;
    },error});
    CHECK(id.find("mig_")==0);
    recipient.Groups().GetJoinedGroupList({[&](const auto& joined){
        CHECK(joined.size()==2 && joined.front().groupID==id);
        ++queries;
    },error});
    CHECK(queries==9);
    recipient.Groups().GetGroupsInfo({"missing",id},{[&](const auto& rows){
        CHECK(rows.size()==1 && rows.front().groupID==id);
        ++pages;
    },error});
    recipient.Messages().FindMessages({imageID,"missing",first},{[&](const auto& rows){
        CHECK(rows.size()==2 && rows[0].messageID==imageID && rows[1].messageID==first);
        ++pages;
    },error});
    CHECK(pages==7);
    sender.Messages().SendMessage(source.CreateTextMessage("team"),"",id,cb);
    CHECK(accepted==6 && call("bob","poll",J::object())["body"]["messages"][0]["group_id"]==id);
    groups.GetGroupMemberList(id,{[&](const auto& users){
        CHECK(users==std::vector<std::string>({"alice","bob"}));
        ++queries;
    },error});
    speaker.SendMessage(recording,"",id,cb);
    CHECK(accepted==7 && voicePuts==2);
    const auto audioID=remote;
    const auto room=call("bob","poll",J::object()).at("body").at("messages");
    CHECK(room.size()==2 && room[1]["group_id"]==id && room[1]["id"]==audioID);
    DownloadFile(bob,audio,room[1].dump(),"private/voice.m4a",[&](bool ok){CHECK(ok);++downloads;});
    CHECK(voiceGets==2 && downloads==3);
    target.SendMessage(target.CreateQuoteMessage(target.CreateTextMessage("ok"),{audioID,"alice","audio","voice"}),"",id,cb);
    CHECK(accepted==8);
    source.GetHistoryMessageList({"",id,"",3},{[&](const auto& page){
        CHECK(page.items.size()==3 && page.items[0].content.quote && page.items[0].content.quote->messageID==audioID);
        CHECK(page.items[1].groupID==id && page.items[1].content.sha256==digest);
        ++queries;
    },error});
    // The most recent group post is Bob's own reply, never an unread item.
    expectRoom(phone,"group:"+id,remote,2);
    phone.Messages().SendMessageReadReceipts("",id,audioID,{[&](bool ok){CHECK(ok);++queries;},error});
    expectRoom(recipient,"group:"+id,remote,0);
    expectRoom(phone,"group:"+id,remote,0);
    source.GetMessageReadReceipts({audioID},{[&](const auto& items){
        CHECK(items.size()==1 && items.front().readCount==1);
        ++queries;
    },error});
    source.GetGroupMessageReaders(audioID,{[&](const auto& readers){
        CHECK(readers.read==std::vector<std::string>({"bob"}) && readers.unread.empty());
        ++queries;
    },error});
    groups.KickGroupMember(id,"bob",{[&](bool ok){CHECK(ok);++queries;},error});
    DownloadFile(bob,audio,room[1].dump(),"private/voice.m4a",[&](bool ok){CHECK(!ok);++downloads;});
    CHECK(queries==15 && voiceGets==2 && downloads==4);
    from.GetUserStatus({"bob","unknown"},{[&](const auto& rows){
        CHECK(rows.size()==1 && rows[0].userID=="bob" && rows[0].online);
        ++changes;
    },error});
    unsigned parity=0;
    ValueCallback<bool> confirmed{[&](bool ok){CHECK(ok);++parity;},unexpected};
    sender.Connect("alice",confirmed);
    recipient.Connect("bob",confirmed);
    from.SetSelfAvatar("https://ichat.life/maichat/avatars/alice/2026-12-27/123e4567-e89b-42d3-a456-426614174000.jpg",confirmed);
    to.WatchProfiles({"alice"},"",{[&](const auto& page) {
        CHECK(!page.cursor.empty() && page.profiles.size()==1 && page.profiles[0].online);
        CHECK(!page.profiles[0].avatarURL.empty());
        ++parity;
    },unexpected});
    groups.InviteGroupMember(id,{"bob"},confirmed);
    groups.MuteGroupMember(id,"bob",10,confirmed);
    CHECK(call("bob","send",{{"group_id",id},{"operation","muted"},{"kind","text"},{"content","no"}})
          .at("statusCode")==403);
    groups.MuteGroupMember(id,"bob",0,confirmed);
    chats.SetPreferences("alice","",true,true,confirmed);
    chats.GetPreferences({[&](const auto& list){
        CHECK(list.size()==1 && list.front().room=="direct:alice" && list.front().pinned && list.front().muted);
        ++parity;
    },unexpected});
    source.RevokeMessage(audioID,confirmed);
    target.FindMessages({audioID},{[&](const auto& messages){
        CHECK(messages.size()==1 && messages[0].recalled && messages[0].fileID.empty());
        ++parity;
    },unexpected});
    groups.DismissGroup(id,confirmed);
    recipient.Disconnect(confirmed);
    CHECK(parity==13);
    to.SetBlocked("alice",true,changed);
    to.GetBlackList({[&](const auto& users){
        CHECK(users==std::vector<std::string>({"alice"}));
        ++changes;
    },error});
    CHECK(call("alice","send",{{"receiver","bob"},{"operation","blocked"},{"kind","text"},{"content","no"}})
          .at("statusCode")==403);
    to.SetBlocked("alice",false,changed);
    target.ClearHistory("alice","","clear-op",changed);
    target.GetHistoryMessageList({"alice","","",10},{[&](const auto& page){
        CHECK(page.items.empty());
        ++changes;
    },error});
    from.DeleteFriend("account_bob",changed);
    CHECK(changes==14);
    CHECK(call("alice","send",{{"receiver","bob"},{"operation","removed"},{"kind","text"},{"content","no"}})
          .at("statusCode")==403);
}
