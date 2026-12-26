// Same-account invocation correlation on the socket worker. The caller owns
// its UI timeout. A reconnect may query receipts and resend owner results,
// never repeat an operation. No request text is retained in this layer.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <functional>
#include <map>
#include <string>

class MaiSessionActions {
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;
    using Sink = std::function<void(const std::string&)>;
    struct Pending {
        Json route;
        std::string action, callback;
        Clock::time_point deadline;
    };
    struct Result { Json body; Clock::time_point deadline; };
    std::map<std::string,Pending> pending;
    std::map<long long,Result> results;
    std::map<std::string,std::string> requests;
    std::map<std::string,long long> commits;
    std::string login;
    unsigned long long serial=0;

    static std::string str(const Json& j,const char* key) {
        auto it=j.find(key);
        return it!=j.end() && it->is_string()?it->get<std::string>():"";
    }
    // The transport frame limit stays at 96 KiB. Split a large, already
    // serialized owner response only at UTF-8 boundaries. The peer commits
    // all parts together or discards the incomplete stream on disconnect.
    static void write(const Json& frame,const Sink& send) {
        const auto text=frame.dump();
        if (text.size()<=96*1024 || frame.at("op")!="session.resolve") return send(text);
        std::size_t first=0;
        unsigned part=0;
        while (first<text.size()) {
            auto end=std::min(first+32*1024,text.size());
            while (end<text.size() && (static_cast<unsigned char>(text[end])&0xc0)==0x80) --end;
            const Json body={{"part",part++},{"final",end==text.size()},{"chunk",text.substr(first,end-first)}};
            send(Json{{"id",frame.at("id")},{"op","session.resolve"},{"body",body}}.dump());
            first=end;
        }
    }
    void expire() {
        const auto now=Clock::now();
        for (auto it=pending.begin();it!=pending.end();)
            if (it->second.deadline<=now) it=pending.erase(it); else ++it;
        for (auto it=results.begin();it!=results.end();)
            if (it->second.deadline<=now) it=results.erase(it); else ++it;
    }

    // Only synthesize a local event for the original callback. All destination
    // fields have to match. The wire never accepts a client-authored event.
    bool result(Json& item) {
        const auto& packet=item.at("payload");
        const auto request=str(packet,"request_id");
        auto it=pending.find(request);
        if (it==pending.end()) return false;
        const auto& route=it->second.route;
        if (item.at("from_slot")!=route.at("to_slot") ||
            item.at("from_login_session_id")!=route.at("to_login_session_id") ||
            item.at("session_id")!=route.at("session_id") ||
            str(packet,"invoke_epoch")!=str(route,"invoke_epoch") ||
            str(packet,"action")!=it->second.action || !packet.contains("result")) return false;
        Json event={{"type","command_result"},{"request_id",request},
                    {"command_id",it->second.callback},{"result",packet.at("result")}};
        item["kind"]="event";
        item["invoke_epoch"]=route.at("invoke_epoch");
        item["payload"]=std::move(event);
        pending.erase(it);
        return true;
    }
public:
    void registered(const std::string& current,bool enabled,const Sink& send) {
        if (!enabled || current.empty() || login!=current) {
            pending.clear();
            results.clear();
        }
        login=enabled?current:"";
        requests.clear();
        commits.clear();
        expire();
        for (const auto& entry : results) {
            const auto id="resolve_"+std::to_string(++serial);
            commits[id]=entry.first;
            write(Json{{"op","session.resolve"},{"id",id},{"body",entry.second.body}},send);
        }
        for (const auto& entry : pending) {
            const auto id="lookup_"+std::to_string(++serial);
            requests[id]=entry.first;
            send(Json{{"op","session.lookup"},{"id",id},{"body",entry.second.route}}.dump());
        }
    }
    void outgoing(Json& frame,const Sink& send) {
        expire();
        auto& body=frame["body"];
        const auto id=str(frame,"id");
        if (frame["op"]=="session.resolve") {
            const auto input=body.at("input_id").get<long long>();
            commits[id]=input;
            results.insert_or_assign(input,Result{body,Clock::now()+std::chrono::minutes(10)});
        } else {
            const auto request=str(body,"request_id");
            const auto callback=body.value("callback_id",request);
            body.erase("callback_id");
            auto route=body;
            route.erase("operation");
            pending.insert_or_assign(request,Pending{route,str(body.at("operation"),"action"),callback,
                                                     Clock::now()+std::chrono::minutes(10)});
            requests[id]=request;
        }
        write(frame,send);
    }
    bool response(const Json& frame,const Sink& deliver) {
        const auto id=str(frame,"id");
        if (id.rfind("settled_",0)==0) return true;
        auto commit=commits.find(id);
        if (commit!=commits.end()) {
            if (frame.value("status",500)<500) results.erase(commit->second);
            commits.erase(commit);
            return id.rfind("resolve_",0)==0;
        }
        auto query=requests.find(id);
        if (query==requests.end()) return false;
        const auto request=query->second;
        requests.erase(query);
        const auto& body=frame.at("body");
        const auto it=pending.find(request);
        const auto status=frame.value("status",500);
        if (status>=400 && status<500) {
            pending.erase(request);
            return id.rfind("lookup_",0)==0;
        }
        if (it!=pending.end() && status==200 && body.contains("result") &&
            str(body,"request_id")==request) {
            const auto& route=it->second.route;
            auto packet=body;
            packet["invoke_epoch"]=route.at("invoke_epoch");
            Json item={{"id",0},{"client_message_id",request},{"session_id",route.at("session_id")},
                       {"from_slot",route.at("to_slot")},{"from_login_session_id",route.at("to_login_session_id")},
                       {"payload",packet}};
            if (result(item)) deliver(Json{{"type","inbox"},{"messages",Json::array({item})}}.dump());
        }
        return id.rfind("lookup_",0)==0;
    }
    bool inbox(Json& frame,const Sink& send) {
        Json keep=Json::array(),ack=Json::array();
        bool changed=false;
        for (auto& item : frame.at("messages")) {
            const auto kind=str(item,"kind");
            if (kind=="session.invoke") {
                changed=true;
                if (login.empty() || str(item,"to_login_session_id")!=login || str(item,"invoke_epoch").empty())
                    continue;
                item["kind"]="command";
            } else if (kind=="session.result") {
                changed=true;
                if (!result(item)) { ack.push_back(item.at("id"));continue; }
            }
            keep.push_back(item);
        }
        if (!ack.empty()) send(Json{{"op","ack"},{"id","settled_"+std::to_string(++serial)},
                                    {"body",{{"ids",ack}}}}.dump());
        if (changed) frame["messages"]=std::move(keep);
        return changed;
    }
};
