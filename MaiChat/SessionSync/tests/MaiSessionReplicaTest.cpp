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
    // Cold starts after a host sign-in must keep the viewer’s local messages.
    // The replacement grant still owns all control and delivery state.
    auto reopen=[&](const char* viewer,const char* device,const char* host,const char* epoch,
                    int expected,const char* add) {
        MaiSessionReplica client("local-history",argv[1],send,deliver);
        client.outgoing(presence.dump());
        client.incoming(Json{{"type","response"},{"id","p"},{"status",200},
            {"body",{{"maiim_sync",1},{"maiim_local",1},{"owner_slot","ios_phone"},
                {"login_session_id","viewer-login"},{"timeline_scope",viewer}}}}.dump());
        auto owner=row("A",1);
        owner["device_id"]=device;
        owner["login_session_id"]=host;
        owner["session_epoch"]=epoch;
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({owner})}}.dump());
        select(client,"A",70);
        assert(received.back()["body"]["messages"].size()==size_t(expected));
        assert(received.back()["body"]["session_epoch"]==epoch);
        assert(received.back()["body"]["permissions"].empty());
        if (add) {
            client.incoming(Json{{"type","room.live"},{"owner_slot","mac"},{"owner_login",host},
                {"session_id","A"},{"session_epoch",epoch},{"body",{{"messages",Json::array({
                    {{"id",add},{"role","assistant"},{"text","example"}}})}}}}.dump());
        }
    };
    reopen("first","mac-device","host-1","first-epoch",0,"01");
    reopen("first","mac-device","host-2","next-epoch",1,"02");
    reopen("first","mac-device","host-2","next-epoch",2,nullptr);
    reopen("second","mac-device","host-2","next-epoch",0,nullptr);
    reopen("first","different-mac","host-3","new-device",0,nullptr);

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
