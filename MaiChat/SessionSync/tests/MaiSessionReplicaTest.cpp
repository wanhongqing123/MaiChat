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
            {"body",{{"maiim_sync",1},{"login_session_id",login}}}}.dump());
        client.incoming(Json{{"type","catalog"},{"revision","1"},{"devices",Json::array()},
            {"sessions",Json::array({row("A",1),row("B",1)})}}.dump());
    };
    auto select=[](MaiSessionReplica& client,std::string room,int id) {
        client.outgoing(Json{{"op","history"},{"id",std::to_string(id)},{"body",
            {{"owner_slot","mac"},{"session_id",room},{"limit",8},{"before",""}}}}.dump());
    };
    auto reply=[&](MaiSessionReplica& client,std::string room,int seq,bool delta) {
        const auto id=sent.back().at("id");
        Json page={{"mode",delta?"delta":"page"},{"session_epoch",room+"-epoch"},{"ok",true},
                   {"messages",Json::array({{{"id","msg"},{"text",room+std::to_string(seq)}}})},
                   {"change_seq",std::to_string(seq)},{"deleted",Json::array()},{"after","1"}};
        client.incoming(Json{{"type","response"},{"id",id},{"status",200},{"body",page}}.dump());
    };
    {
        MaiSessionReplica client("fixture",argv[1],send,deliver);
        start(client,"viewer");
        for(int i=0;i<40;++i) {
            const std::string room=i%2?"B":"A";
            select(client,room,i);
            if (i<2) reply(client,room,1,false);
            assert(received.back()["id"]==std::to_string(i));
            assert(received.back()["body"]["messages"][0]["text"]==room+"1");
        }
        assert(sent.size()==3);
        client.outgoing(presence.dump());
        assert(sent.back()["op"]=="heartbeat");
        const auto count=sent.size();
        client.incoming(Json{{"type","catalog.delta"},{"base","1"},{"revision","2"},
            {"devices",Json::array()},{"removed",Json::array()},{"sessions",Json::array({row("A",2)})}}.dump());
        assert(sent.size()==count); // A is not watched.
        select(client,"A",42);
        assert(sent.back()["op"]=="room.sync" && sent.back()["body"]["after"]=="1");
        reply(client,"A",2,true);
        assert(received.back()["type"]=="room.update");
        select(client,"A",43);
        assert(received.back()["body"]["messages"][0]["text"]=="A2");
        // A late page from an older snapshot cannot resurrect a removed row.
        client.outgoing(Json{{"op","history"},{"id","old"},{"body",{{"owner_slot","mac"},
            {"session_id","A"},{"limit",8},{"before","msg"}}}}.dump());
        reply(client,"A",1,false);
        assert(received.back()["id"]=="old" && received.back()["status"]==409);
        // After a primary restore the authoritative reset can be behind disk.
        client.incoming(Json{{"type","catalog.delta"},{"base","2"},{"revision","3"},
            {"devices",Json::array()},{"removed",Json::array()},{"sessions",Json::array({row("A",1)})}}.dump());
        client.incoming(Json{{"type","response"},{"id",sent.back().at("id")},{"status",200},{"body",
            {{"mode","reset"},{"change_seq","1"},{"session_epoch","A-epoch"},{"messages",Json::array()}}}}.dump());
        select(client,"A",46);
        assert(received.back()["body"]["messages"].empty());
        const auto beforeHide=sent.size();
        auto hidden=row("A",1);
        hidden["visible"]=false;
        client.outgoing(Json{{"op","local.watch"},{"id","hide"},{"body",hidden}}.dump());
        client.incoming(Json{{"type","catalog.delta"},{"base","3"},{"revision","4"},
            {"devices",Json::array()},{"removed",Json::array()},{"sessions",Json::array({row("A",3)})}}.dump());
        assert(sent.size()==beforeHide);
    }
    {
        MaiSessionReplica cold("fixture",argv[1],send,deliver);
        start(cold,"viewer");
        const auto count=sent.size();
        select(cold,"B",44);
        assert(sent.size()==count);
        assert(received.back()["body"]["messages"][0]["text"]=="B1");
    }
    {
        MaiSessionReplica replacement("fixture",argv[1],send,deliver);
        start(replacement,"different");
        select(replacement,"B",45);
        assert(sent.back()["id"]=="45" && !sent.back()["body"].contains("after"));
    }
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
    std::puts("PASS: 40 selections, 2 reads, heartbeat, inactive isolation, delta, reopen and login change");
}
