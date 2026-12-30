// Deterministic worker test. Pass a temporary SQLite path to exercise a cold reopen.
#include "../MaiSessionReplica.h"
#include <cassert>
#include <cstdio>
#include <vector>

using Json = nlohmann::json;
int main(int argc, char** argv) {
    assert(argc==2);
    std::vector<Json> sent, received;
    auto send=[&](auto& text) { sent.push_back(Json::parse(text)); };
    auto deliver=[&](auto& text) { received.push_back(Json::parse(text)); };
    auto row=[](std::string id, int revision) {
        return Json{{"device_slot","mac"},{"login_session_id","host"},{"id",id},
                    {"session_epoch",id+"-epoch"},{"change_seq",std::to_string(revision)}};
    };
    const Json presence={{"id","p"},{"op","presence"},{"body",{{"device_id","test"},{"sessions",Json::array()},
                                                              {"maiim_version",1}}}};
    auto start=[&](MaiSessionReplica& client,const char* login) {
        client.outgoing(presence.dump());
        assert(sent.back()["body"]["maiim_sync"]==1);
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"login_session_id",login}}}}.dump());
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({row("A",1),row("B",1)})}}.dump());
    };
    {
        // A late registration or mute change must send presence even when
        // the room list is unchanged. Idle heartbeats carry no push data.
        MaiSessionReplica client("push",argv[1],send,deliver);
        start(client,"phone");
        auto update=presence;
        update["body"]["session_push"]={{"enabled",true},{"mode","sandbox"},{"token","test-only"}};
        client.outgoing(update.dump());
        assert(sent.back()["op"]=="presence");
        assert(sent.back()["body"]["session_push"]==update["body"]["session_push"]);
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"login_session_id","phone"}}}}.dump());
        client.outgoing(update.dump());
        assert(sent.back()["op"]=="heartbeat" && !sent.back()["body"].contains("session_push"));
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},{"body",Json::object()}}.dump());
        update["body"]["session_push"]={{"enabled",false}};
        client.outgoing(update.dump());
        assert(sent.back()["op"]=="presence" && sent.back()["body"]["session_push"]==update["body"]["session_push"]);
        sent.clear();
        received.clear();
    }
    auto select=[](MaiSessionReplica& client,std::string room,int id) {
        client.outgoing(Json{{"op","history"},{"id",std::to_string(id)},{"body",
            {{"owner_slot","mac"},{"session_id",room},{"limit",8},{"before",""}}}}.dump());
    };
    auto event=[&](MaiSessionReplica& client,std::string id,std::string text,std::string login="host") {
        client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login",login},
            {"session_id","A"},{"session_epoch","A-epoch"},{"body",{{"messages",Json::array({
                {{"id",id},{"role","assistant"},{"text",text}}})}}}}.dump());
    };
    {
        MaiSessionReplica client("fixture",argv[1],send,deliver);
        start(client,"viewer");
        // A stale input must not go to a reused slot, even before the
        // service performs its independent authorization check.
        Json submit={{"op","session.submit"},{"id","bound-input"},{"body",{
            {"session_id","A"},{"session_epoch","old"},{"to_slot","mac"},
            {"to_login_session_id","host"},{"request_id","one"},{"text","hello"}}}};
        const auto beforeSend=sent.size();
        client.outgoing(submit.dump());
        assert(sent.size()==beforeSend && received.back()["status"]==409);
        submit["body"]["session_epoch"]="A-epoch";
        client.outgoing(submit.dump());
        assert(sent.size()==beforeSend+1 && sent.back()==submit);
        select(client,"A",1);
        assert(sent.back()["op"]=="room.follow" && received.back()["body"]["messages"].empty());
        auto count=sent.size();
        for (int n=10;n<28;++n) event(client,std::to_string(n),"original");
        event(client,"27","final");
        event(client,"27","wrong login","another");
        select(client,"A",2);
        assert(received.back()["body"]["messages"].size()==8);
        assert(received.back()["body"]["messages"][0]["text"]=="final");
        assert(received.back()["body"]["next_before"]=="20");
        client.outgoing(Json{{"op","history"},{"id","old"},{"body",{{"owner_slot","mac"},
            {"session_id","A"},{"before","20"},{"limit",8}}}}.dump());
        assert(received.back()["body"]["messages"].front()["id"]=="19");
        assert(received.back()["body"]["next_before"]=="12");
        for(int n=0;n<40;++n) select(client,"A",3+n);
        assert(sent.size()==count);
        select(client,"B",44);
        auto before=received.size();
        event(client,"28","background");
        assert(received.size()==before);
        client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login","host"},
            {"session_id","A"},{"session_epoch","A-epoch"},{"body",{{"deleted",Json::array({"27"})}}}}.dump());
        client.outgoing(presence.dump());
        assert(sent.back()["op"]=="heartbeat");
        for (const auto& frame:sent) assert(frame["op"]!="room.sync" && frame["op"]!="history");
    }
    {
        MaiSessionReplica cold("fixture",argv[1],send,deliver);
        start(cold,"viewer");
        select(cold,"A",45);
        auto rows=received.back()["body"]["messages"];
        assert(rows[0]["text"]=="background" && rows[1]["id"]=="26");
    }
    {
        MaiSessionReplica replacement("fixture",argv[1],send,deliver);
        start(replacement,"different");
        select(replacement,"A",46);
        assert(received.back()["body"]["messages"].empty());
    }
    {
        // The last part may arrive first, the app may restart between parts,
        // and unrelated logins must never complete each other's replies.
        const auto piece=[](int index, int rev, const char* text) {
            const std::string key=index?"reply_s01":"reply";
            Json info={{"id","reply"},{"index",index},{"count",2},
                {"sha256","ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"}};
            Json row={{"id",key},{"role","assistant"},{"textChunk",info},
                {"parts",Json::array({{{"id",key},{"kind","text"},{"text",text}}})}};
            return Json{{"delivery",{{"through",rev}}},{"messages",Json::array({row})}};
        };
        {
            MaiSessionTimeline first(argv[1]);
            auto last=piece(1,12,"bc");
            assert(first.apply("primary",last,false,true) && last["messages"].empty());
            assert(first.unread("primary")==0 && first.page("primary","",8)["messages"].empty());
        }
        MaiSessionTimeline disk(argv[1]);
        auto foreign=piece(0,11,"a");
        assert(disk.apply("other",foreign,false,true) && foreign["messages"].empty());
        auto wrong=piece(0,11,"z");
        assert(!disk.apply("primary",wrong,false,true));
        auto start=piece(0,11,"a");
        assert(disk.apply("primary",start,false,true) && start["messages"].size()==1);
        const auto& assembled=start["messages"][0];
        assert(assembled["id"]=="reply" && !assembled.contains("textChunk"));
        assert(assembled["parts"][0]["text"]=="abc" && assembled["parts"][0]["id"]=="reply");
        assert(disk.unread("primary")==1 && disk.read("primary"));
        auto duplicate=piece(1,12,"bc");
        assert(disk.apply("primary",duplicate,false,true) && duplicate["messages"].empty());
        assert(disk.unread("primary")==0 && disk.page("primary","",8)["messages"]==start["messages"]);
        auto invalid=piece(1,13,"bc");
        invalid["messages"][0]["textChunk"]["count"]=1000000;
        assert(!disk.apply("primary",invalid,false,true));
    }
    {
        // Simulate a viewer that accumulated three legacy login partitions.
        // Only message rows migrate. A newer edit wins and a later delete
        // cannot be undone by retrying a previously completed recovery.
        MaiSessionTimeline disk(argv[1]);
        const auto owner=Json{{"device_slot","mac"},{"device_id","device"},{"id","room"}};
        const auto history=MaiSessionTimeline::historyPartition("local","viewer",owner);
        const auto source=[&](const char* login) {
            auto route=owner;
            route["login_session_id"]=login;
            route["session_epoch"]=std::string(login)+"-epoch";
            return MaiSessionTimeline::partition("local","viewer",route);
        };
        for (const auto* name:{"third","second","first"}) {
            auto key=source(name);
            Json rows={{"messages",Json::array({{{"id",name},{"role","user"}},
                {{"id","shared"},{"role","user"},{"text",name}}})}};
            assert(disk.apply(key,rows));
            assert(disk.importHistory(history,key));
            assert(disk.importHistory(history,key));
            assert(disk.page(key,"",8)["messages"].size()==2);
            assert(disk.cursor(history)==-2 && disk.unread(history)==0);
        }
        auto first=disk.page(history,"",2);
        assert(first["messages"].size()==2 && first["messages"][1]["text"]=="third");
        assert(disk.page(history,first["next_before"],2)["messages"].size()==2);
        Json deleted={{"messages",Json::array()},{"deleted",Json::array({"shared"})}};
        assert(disk.apply(source("third"),deleted,true,true,history));
        assert(disk.importHistory(history,source("first")));
        assert(disk.page(history,"",8)["messages"].size()==3);
        auto other=MaiSessionTimeline::historyPartition("local","another",owner);
        assert(!disk.importHistory(other,source("first")));
        assert(disk.page(other,"",8)["messages"].empty());
    }
    // A newly announced connector room has mail even though no view has
    // opened it. A normal room can receive a live row without a view too.
    {
        MaiSessionReplica client("all-rooms",argv[1],send,deliver);
        client.outgoing(presence.dump());
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"maiim_mailbox",1},{"maiim_resume",1},
                {"maiim_all_rooms",1},{"owner_slot","ios_phone"},{"login_session_id","ios"},
                {"timeline_scope","viewer-installation"}}}}.dump());
        auto connector=row("hcx_owned",1);
        connector.erase("session_epoch");
        connector["invoke_epoch"]="connector-epoch";
        connector["pending_mail"]=true;
        auto a=row("A",1);
        a["device_id"]=connector["device_id"]="host-device";
        const auto before=sent.size();
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({a,connector})}}.dump());
        assert(sent.size()==before+1 && sent.back()["op"]=="room.follow");
        assert(sent.back()["body"]["session_id"]=="hcx_owned" && sent.back()["body"]["mailbox"]==1);
        const auto ticket=sent.back()["id"];
        Json msg={{"id","one"},{"role","assistant"},{"parts",Json::array({{{"kind","text"},{"text","owned"}}})}};
        Json mail={{"messages",Json::array({msg})},{"receipts",{"receipt"}},{"more",false},
                   {"delivery",{{"replay",true},{"through",1}}}};
        client.incoming(Json{{"type","response"},{"id",ticket},{"status",200},{"body",{{"mail",mail}}}}.dump());
        assert(sent.back()["body"]["received"]==mail["receipts"]);
        assert(received.back()["type"]=="room.unread" && received.back()["count"]==1 && !received.back()["notify"]);
        assert(client.selection().first.empty());
        client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login","host"},
            {"session_id","A"},{"session_epoch","A-epoch"},{"body",{{"receipts",{"live-receipt"}},
            {"messages",Json::array({{{"id","two"},{"role","assistant"},{"text","live"}}})}}}}.dump());
        select(client,"A",40);
        assert(received.back()["body"]["messages"].at(0)["text"]=="live");
        select(client,"hcx_owned",41);
        assert(received.back()["body"]["messages"]==mail["messages"]);
        // Only a server-confirmed final reply can raise a local alert.
        // Intermediate messages and replay still update the unread badge.
        for (bool final : {false,true}) {
            msg["id"]=final?"answer":"progress";
            Json body={{"messages",Json::array({msg})},{"receipts",{"fresh"}},{"finalReply",final}};
            client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login","host"},
                {"session_id","A"},{"session_epoch","A-epoch"},{"body",body}}.dump());
            assert(received.back()["type"]=="room.unread" && received.back()["notify"]==final);
        }
        assert(sent[before-1]["body"]["maiim_all_rooms"]==1);
    }
    // A cold device should recover silent display history even when the
    // owner is offline. Sender confirmations reuse the original content.
    {
        MaiSessionReplica client("display-history",argv[1],send,deliver);
        client.outgoing(presence.dump());
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"maiim_mailbox",1},{"maiim_resume",1},
                {"maiim_all_rooms",1},{"owner_slot","ios_phone"},{"login_session_id","phone"}}}}.dump());
        auto a=row("A",1);
        a["online"]=false;
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({a})}}.dump());
        select(client,"A",90);
        assert(sent.back()["body"]["history"]==1 && sent.back()["body"]["local_inputs"]==1);
        Json mail={{"receipts",{"first"}},{"more",true},{"historyAfter","one"},
            {"delivery",{{"replay",true},{"archive",true}}},
            {"messages",Json::array({{{"id","one"},{"role","assistant"},
                {"parts",Json::array({{{"kind","text"},{"text","saved"}}})}}})}};
        client.incoming(Json{{"type","response"},{"id",sent.back()["id"]},{"status",200},
            {"body",{{"mail",mail}}}}.dump());
        assert(sent.back()["body"]["historyAfter"]=="one");
        Json submit={{"op","session.submit"},{"id","submit"},{"body",{
            {"session_id","A"},{"session_epoch","A-epoch"},{"to_slot","mac"},
            {"to_login_session_id","host"},{"request_id","input"},{"text","hello"},
            {"attachments",Json::array({{{"attachment_id","img"}}})}}}};
        client.outgoing(submit.dump());
        Json body={{"messages",Json::array({{{"id","two"},{"role","user"},
             {"parts",Json::array({{{"kind","text"}},{{"kind","image"},{"name","file.png"}}})}}})},
             {"receipts",{"confirmed"}},{"inputRefs",Json::array({{{"index",0},{"request","input"}}})}};
        client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login","host"},
            {"session_id","A"},{"session_epoch","A-epoch"},{"body",body}}.dump());
        select(client,"A",91);
        const auto items=received.back()["body"]["messages"];
        assert(items.size()==2 && items[1]["parts"][0]["text"]=="saved");
        assert(items[0]["parts"][0]["text"]=="hello" && items[0]["parts"][1]["attachment_id"]=="img");
    }
    // Legacy mailbox hosts do not advertise an account inbox. Follow both
    // types in bounded batches, including a room that is currently offline.
    {
        MaiSessionReplica client("fallback",argv[1],send,deliver);
        client.outgoing(presence.dump());
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"maiim_mailbox",1},{"maiim_resume",1},
                {"owner_slot","ios_phone"},{"login_session_id","ios"}}}}.dump());
        auto rows=Json::array();
        auto offline=row("hcx_offline",1);
        offline.erase("session_epoch");
        offline["invoke_epoch"]="offline-epoch";
        offline["online"]=false;
        rows.push_back(offline);
        auto own=row("ignored",1);
        own["device_slot"]="ios_phone";
        rows.push_back(own);
        for (int n=0;n<17;++n) rows.push_back(row("room"+std::to_string(n),1));
        const auto first=sent.size();
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},{"sessions",rows}}.dump());
        assert(sent.size()==first+16 && client.selection().first.empty());
        client.outgoing(presence.dump());
        assert(sent.back()["op"]=="heartbeat");
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},{"body",Json::object()}}.dump());
        assert(sent.size()==first+19);
        for (size_t i=first;i<sent.size();++i)
            if (sent[i]["op"]=="room.follow") assert(sent[i]["body"]["owner_slot"]=="mac");
    }
    // Cold starts after a host sign-in must keep the viewer’s local messages.
    // The replacement grant still owns all control and delivery state.
    auto reopen=[&](const char* viewer,const char* device,const char* host,const char* epoch,
                    int expected,const char* add,std::string room="A") {
        MaiSessionReplica client("local-history",argv[1],send,deliver);
        client.outgoing(presence.dump());
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"owner_slot","ios_phone"},
                {"login_session_id","viewer-login"},{"timeline_scope",viewer}}}}.dump());
        auto owner=row(room,1);
        owner["device_id"]=device;
        owner["login_session_id"]=host;
        if (room.rfind("hcx_",0)==0) {
            owner.erase("session_epoch");
            owner["invoke_epoch"]=epoch;
        } else owner["session_epoch"]=epoch;
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({owner})}}.dump());
        select(client,room,70);
        assert(received.back()["body"]["messages"].size()==size_t(expected));
        assert(received.back()["body"]["session_epoch"]==epoch);
        assert(received.back()["body"]["permissions"].empty());
        if (add) {
            client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login",host},
                {"session_id",room},{"session_epoch",epoch},{"body",{{"messages",Json::array({
                    {{"id",add},{"role","assistant"},{"text","example"}}})}}}}.dump());
        }
    };
    reopen("first","mac-device","host-1","first-epoch",0,"01");
    reopen("first","mac-device","host-2","next-epoch",1,"02");
    reopen("first","mac-device","host-2","next-epoch",2,nullptr);
    reopen("second","mac-device","host-2","next-epoch",0,nullptr);
    reopen("first","different-mac","host-3","new-device",0,nullptr);

    // A connector reissues its opaque route on every share. Only an exact
    // history identity from the same installation can reopen received rows.
    const std::string connector="hcx_v2_"+std::string(32,'a')+"_";
    const auto firstGrant=connector+std::string(32,'b'), nextGrant=connector+std::string(32,'c');
    reopen("first","pc","sender","a",0,"01",firstGrant);
    reopen("first","pc","sender","a",1,nullptr,firstGrant);
    reopen("first","pc","new-sender","b",1,"02",nextGrant);
    reopen("first","pc","new-sender","b",2,nullptr,nextGrant);
    reopen("first","other-pc","another-sender","another-grant",0,nullptr,nextGrant);
    reopen("other","pc","new-sender","b",0,nullptr,nextGrant);
    reopen("first","pc","new-sender","b",0,nullptr,"hcx_v2_"+std::string(32,'d')+"_"+std::string(32,'c'));
    reopen("first","pc","new-sender","b",0,nullptr,connector+"short");
    reopen("first","pc","new-sender","b",0,nullptr,"hcx_legacy");

    {
        // Reconnect while a command is outstanding. Only its route and
        // stable request ID may be queried. The operation must not be replayed.
        auto calls=std::make_shared<MaiSessionActions>();
        auto ready=[&](MaiSessionReplica& worker,const std::string& login) {
            worker.outgoing(presence.dump());
            worker.incoming(Json{{"type","response"},{"id","p"},{"status",200},
                {"body",{{"maiim_actions",1},{"login_session_id",login}}}}.dump());
        };
        MaiSessionReplica first("fixture","",send,deliver,{},calls);
        ready(first,"viewer");
        Json request={{"to_slot","mac"},{"to_login_session_id","host"},{"invoke_epoch","epoch"},
                      {"session_id","a"},{"request_id","stable"},{"callback_id","attempt"},
                      {"operation",{{"action","steer"},{"text","private"},{"turnId","turn"}}}};
        first.outgoing(Json{{"op","session.invoke"},{"id","req"},{"body",request}}.dump());
        assert(!sent.back()["body"].contains("callback_id"));
        Json item={{"id",8},{"kind","session.result"},{"from_slot","mac"},{"from_login_session_id","other"},
            {"session_id","a"},{"payload",{{"action","steer"},{"request_id","stable"},
            {"invoke_epoch","epoch"},{"result",{{"ok",true}}}}}};
        first.incoming(Json{{"type","inbox"},{"messages",Json::array({item})}}.dump());
        assert(received.back()["messages"].empty());
        MaiSessionReplica back("fixture","",send,deliver,{},calls);
        ready(back,"viewer");
        const auto lookup=sent.back();
        assert(lookup["op"]=="session.lookup" && !lookup["body"].contains("operation"));
        assert(lookup.dump().find("private")==std::string::npos);
        back.incoming(Json{{"type","response"},{"id",lookup.at("id")},{"status",200},
            {"body",item.at("payload")}}.dump());
        const auto event=received.back()["messages"][0]["payload"];
        assert(event["command_id"]=="attempt" && event["request_id"]=="stable");
        // Large UTF-8 output stays intact across bounded network frames.
        std::string text;
        for (int n=0;n<48000;++n) text+="测试";
        const Json result={{"id","ack"},{"op","session.resolve"},{"body",{{"input_id",1},
            {"request_id","r"},{"invoke_epoch","epoch"},{"result",{{"ok",true},{"text",text}}}}}};
        sent.clear();
        back.outgoing(result.dump());
        assert(sent.size()>2);
        std::string joined;
        for (const auto& part : sent) {
            assert(part.dump().size()<=96*1024);
            joined+=part.at("body").at("chunk").get<std::string>();
        }
        assert(Json::parse(joined)==result);
        sent.clear();
        MaiSessionReplica replacement("fixture","",send,deliver,{},calls);
        ready(replacement,"newLogin");
        assert(sent.size()==1 && sent.back()["op"]=="presence");
    }
    std::puts("PASS: 40 local selections, no remote reads, paging, live updates, reopen and login isolation");
}
