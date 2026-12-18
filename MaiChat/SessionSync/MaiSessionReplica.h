// Shared delivery adapter. All state and disk I/O belong to the socket worker.
// Directory sync and subscriptions share a socket. Transcript reads stay on this device.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include "MaiSessionTimeline.h"
#include "MaiSessionWire.h"
#include "MaiSessionActions.h"
#include <algorithm>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

class MaiSessionReplica {
    using Json = nlohmann::json;
    using Sink = std::function<void(const std::string&)>;
    using Rows = std::map<std::string, Json>;
    MaiSessionTimeline timeline;
    std::map<std::string,std::pair<std::string,std::string>> follows;
    std::map<std::string,std::string> following;
    Rows runtime;
    std::map<std::string,std::set<std::string>> activeQuestions;
    std::map<std::string, Json> presences;
    std::set<std::string> beats;
    Rows directory;
    Json fragments = Json::array(), lastPresence, grant;
    std::string revision, login, watch, watchedEpoch, origin;
    bool active = false;
    unsigned long long serial = 0;
    Sink send, deliver;
    std::shared_ptr<MaiSessionWire> wire;
    std::shared_ptr<MaiSessionActions> actions;
    static std::string field(const Json& value, const char* name) {
        const auto found = value.find(name);
        return found != value.end() && found->is_string() ? found->get<std::string>() : "";
    }
    static std::string roomKey(const Json& row) {
        return field(row,"device_slot") + "/" + field(row,"id");
    }
    static std::string epochOf(const Json& row) {
        auto epoch=field(row,"session_epoch");
        return epoch.empty()?field(row,"invoke_epoch"):epoch;
    }
    std::string partition(const Json& owner) const {
        const auto scope=field(grant,"timeline_scope");
        return MaiSessionTimeline::partition(origin,scope.empty()?login:scope,owner);
    }
    void respond(const std::string& id,const Json& body,int status=200) {
        deliver(Json{{"type","response"},{"id",id},{"status",status},{"body",body}}.dump());
    }
    void follow() {
        if (watch.empty() || !directory.count(watch) || watchedEpoch.empty() ||
            grant.value("maiim_local",0)!=1) return;
        const auto& owner=directory.at(watch);
        if (epochOf(owner)!=watchedEpoch || following[watch]==watchedEpoch) return;
        following[watch]=watchedEpoch;
        const auto id="follow_"+std::to_string(++serial);
        follows[id]={watch,watchedEpoch};
        send(Json{{"op","room.follow"},{"id",id},{"body",{{"owner_slot",owner.at("device_slot")},
            {"owner_login",owner.at("login_session_id")},{"session_id",owner.at("id")},
            {"session_epoch",watchedEpoch}}}}.dump());
    }
    // A host snapshot may also contain completed questions from previous
    // sessions. Forward only pending questions and their final transitions.
    void filterQuestions(Json& body) {
        auto& tracked=activeQuestions[field(body,"session_id")];
        std::set<std::string> pending;
        if (body.contains("questions")) for (const auto& item:body.at("questions")) {
            const auto id=field(item,"messageId");
            if (!id.empty()) pending.insert(id);
        }
        Json live=Json::array();
        if (body.contains("questionMessages")) for (const auto& item:body.at("questionMessages")) {
            const auto id=field(item,"id");
            if (pending.count(id) || tracked.count(id)) live.push_back(item);
            if (!pending.count(id)) tracked.erase(id);
        }
        tracked.insert(pending.begin(),pending.end());
        if (tracked.empty()) activeQuestions.erase(field(body,"session_id"));
        body["questionMessages"]=std::move(live);
    }
    void receiveLive(const std::string& room,const std::string& epoch,Json update) {
        if (!directory.count(room) || epoch.empty() || epochOf(directory.at(room))!=epoch ||
            following[room]!=epoch || !update.is_object()) return;
        const auto& owner=directory.at(room);
        if (!update.contains("messages")) update["messages"]=Json::array();
        const auto scope=partition(owner);
        if (!timeline.apply(scope,update) || !timeline.mergeQuestions(scope,update))
            deliver(Json{{"type","room.storage_error"},{"session_id",owner.at("id")}}.dump());
        update["mode"]="delta";
        update["session_epoch"]=epoch;
        auto& state=runtime.try_emplace(room,Json::object()).first->second;
        for (auto key:{"busy","turnId","permissions","questions","questionMessages"})
            if (update.contains(key)) state[key]=update.at(key);
        if (room==watch && epoch==watchedEpoch)
            deliver(Json{{"type","room.update"},{"owner",owner},{"body",update}}.dump());
    }
    void readLocal(const std::string& id,const Json& body) {
        const auto room=field(body,"owner_slot")+"/"+field(body,"session_id");
        if (login.empty() || !directory.count(room) || epochOf(directory.at(room)).empty())
            return respond(id,{{"error","Session unavailable"}},409);
        const auto& owner=directory.at(room);
        const auto before=field(body,"before");
        Json page=timeline.page(partition(owner),before,body.value("limit",8));
        if (!page.is_object()) return respond(id,{{"error","Local history unavailable"}},500);
        page["session_epoch"]=epochOf(owner);
        page["busy"]=owner.value("busy",false);
        page["turnId"]=field(owner,"turnId");
        for (auto key:{"permissions","questions","questionMessages"}) page[key]=Json::array();
        if (runtime.count(room)) page.update(runtime.at(room));
        else if (!timeline.mergeQuestions(partition(owner),page))
            return respond(id,{{"error","Local questions unavailable"}},500);
        respond(id,page);
        if (before.empty()) {
            watch=room;
            watchedEpoch=epochOf(owner);
            follow();
        }
    }
    void catalog(const Json& frame) {
        const bool delta = field(frame,"type")=="catalog.delta";
        if (delta && field(frame,"base")!=revision) { revision.clear(); return; }
        Rows next = delta ? directory : Rows{};
        if (delta) for (const auto& key : frame.at("removed")) next.erase(key.get<std::string>());
        for (const auto& row : frame.at("sessions")) next[roomKey(row)] = row;
        // A revoked route must never display its previous owner's rows.
        for (const auto& old:directory) {
            if (!next.count(old.first) || epochOf(next.at(old.first))!=epochOf(old.second) ||
                field(next.at(old.first),"login_session_id")!=field(old.second,"login_session_id")) {
                following.erase(old.first);
                runtime.erase(old.first);
            }
        }
        directory = std::move(next);
        revision = field(frame,"revision");
        Json sessions=Json::array();
        for (const auto& row : directory) sessions.push_back(row.second);
        std::stable_sort(sessions.begin(),sessions.end(),[](const Json& a,const Json& b) {
            return a.value("updated_at",0LL)>b.value("updated_at",0LL);
        });
        deliver(Json{{"type","catalog"},{"sessions",sessions},{"devices",frame.at("devices")}}.dump());
        follow();
    }
public:
    MaiSessionReplica(std::string url,std::string path,Sink network,Sink platform,
                      std::shared_ptr<MaiSessionWire> framing = {},
                      std::shared_ptr<MaiSessionActions> calls = std::make_shared<MaiSessionActions>())
        : timeline(std::move(path)), origin(std::move(url)), send(std::move(network)), deliver(std::move(platform)), wire(std::move(framing)), actions(std::move(calls)) {}
    MaiSessionReplica(const MaiSessionReplica&)=delete;
    MaiSessionReplica& operator=(const MaiSessionReplica&)=delete;

    std::pair<std::string,std::string> selection() const { return {watch,watchedEpoch}; }
    void restoreSelection(const std::pair<std::string,std::string>& last) {
        watch=last.first;
        watchedEpoch=last.second;
    }

    // No unknown operation is sent before explicit server negotiation.
    void outgoing(const std::string& bytes) {
        auto frame = Json::parse(bytes,nullptr,false);
        if (!frame.is_object() || !frame.contains("body")) return send(bytes);
        const auto op=field(frame,"op"), id=field(frame,"id");
        auto& body=frame["body"];
        // Subscribe once per room. A late hide
        // from another panel must not unset the newly selected room.
        if (op=="local.watch") {
            const auto key=roomKey(body), epoch=field(body,"session_epoch");
            if (body.value("visible",false)) {
                if (!epoch.empty() && directory.count(key) && field(directory.at(key),"session_epoch")==epoch) {
                    watch=key;
                    watchedEpoch=epoch;
                    follow();
                }
            } else if (key==watch && epoch==watchedEpoch) {
                watch.clear();
                watchedEpoch.clear();
            }
            return respond(id,Json::object());
        }
        if (op=="session.invoke" || op=="session.resolve") {
            if (!grant.is_object() || grant.value("maiim_actions",0)!=1) return respond(id,{{"error","Session actions unavailable"}},409);
            return actions->outgoing(frame,send);
        }
        if (op=="presence" && body.value("maiim_version",0)==1) {
            if (active && body.contains("sessions") && body==lastPresence) {
                beats.insert(id);
                send(Json{{"op","heartbeat"},{"id",id},{"body",{{"device_id",body.at("device_id")},{"revision",revision}}}}.dump());
                return;
            }
            if (!body.contains("page") || body.value("final",false)) presences[id]=body;
            body["maiim_sync"]=1;
            body["maiim_local"]=1;
            if (wire) body["maiim_wire"]=1;
            if (frame.dump().size()<=96*1024) return send(frame.dump());
        }
        if (op=="history") return readLocal(id,body);
        if (op=="publish") {
            if (!grant.is_object() || grant.value("maiim_local",0)!=1)
                return respond(id,{{"error","Update the Session relay"}},409);
            filterQuestions(body);
            frame["op"]="room.live";
            return send(frame.dump());
        }
        send(bytes);
    }
    bool receiveBinary(const std::string& frame) {
        return wire && wire->receive(frame,[this](const std::string& bytes) { incoming(bytes); });
    }
    void incoming(const std::string& bytes) {
        auto frame=Json::parse(bytes,nullptr,false);
        if (!frame.is_object()) return deliver(bytes);
        const auto type=field(frame,"type"), id=field(frame,"id");
        if (type=="room.live") {
            auto room=field(frame,"owner_slot")+"/"+field(frame,"session_id");
            if (directory.count(room) && field(frame,"owner_login")==field(directory.at(room),"login_session_id"))
                receiveLive(room,field(frame,"session_epoch"),frame["body"]);
            return;
        }
        if (type=="inbox" && actions->inbox(frame,send)) return deliver(frame.dump());
        if (type=="response") {
            if (actions->response(frame,deliver)) return;
            if (presences.count(id)) {
                if (frame.value("status",0)==200) {
                    grant=frame.at("body");
                    active=grant.value("maiim_sync",0)==1;
                    if (wire) wire->negotiate(active && grant.value("maiim_wire",0)==1);
                    login=field(grant,"login_session_id");
                    lastPresence=std::move(presences.at(id));
                    actions->registered(login,grant.value("maiim_actions",0)==1,send);
                }
                presences.erase(id);
            } else if (beats.erase(id)) {
                if (frame.value("status",0)==200) {
                    follow();
                    return respond(id,grant);
                }
                lastPresence=nullptr;
            } else if (follows.count(id)) {
                auto target=follows.at(id);
                follows.erase(id);
                if (frame.value("status",0)==200) {
                    // An event can precede the initial control state response.
                    if (!runtime.count(target.first)) receiveLive(target.first,target.second,frame.at("body"));
                } else if (following[target.first]==target.second) following.erase(target.first);
                return;
            }
        }
        if (active && type=="directory" && id.empty()) {
            if (frame.value("offset",-1)!=int(fragments.size())) { fragments=Json::array(); revision.clear(); return; }
            for (const auto& row : frame.at("sessions")) fragments.push_back(row);
            return;
        }
        if (active && (type=="catalog" || type=="catalog.delta")) {
            if (frame.contains("directorySize")) {
                if (frame.at("directorySize")!=fragments.size()) { fragments=Json::array(); revision.clear(); return; }
                frame["sessions"]=std::move(fragments);
                fragments=Json::array();
            }
            catalog(frame);
            return;
        }
        deliver(bytes);
    }
};
