// Shared delivery adapter. All state and disk I/O belong to the socket worker.
// Directory sync and subscriptions share a socket. Transcript reads stay on this device.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include "MaiIM.h"
#include "MaiSessionTimeline.h"
#include "MaiSessionWire.h"
#include "MaiSessionActions.h"
#include <algorithm>
#include <functional>
#include <deque>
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
    std::set<std::string> internal;
    std::map<std::string,int> counts;
    std::set<std::string> hiddenChanges;
    std::string ownerSlot;
    std::set<std::string> subscriptionRooms;
    // An unsolicited delivery may beat the directory for a newly created
    // room. Keep only its route and fetch the unacknowledged mail once the
    // authenticated catalog has established that exact incarnation.
    std::map<std::string,std::pair<std::string,std::string>> earlyMail;
    std::map<std::string,std::set<std::string>> hiddenDeletes;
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
    // Older directories expose a slot and login instead of an installation
    // ID. Only resolve it from that directory, never from the active panel.
    static MaiIM::SessionAddress endpoint(const Json& owner) {
        auto installation=field(owner,"device_id");
        if (installation.empty()) installation=field(owner,"device_slot");
        return {installation,field(owner,"id"),epochOf(owner)};
    }
    static bool matchesEndpoint(const Json& owner, const std::string& login,
                                const std::string& session, const std::string& epoch) {
        const auto current=endpoint(owner);
        return !login.empty() && login==field(owner,"login_session_id") &&
            current.matches({current.installation,session,epoch});
    }
    std::string partition(const Json& owner) const {
        const auto scope=field(grant,"timeline_scope");
        return MaiSessionTimeline::partition(origin,scope.empty()?login:scope,owner);
    }
    // Keep legacy grants isolated unless the server established the viewer
    // scope and supplied the host installation. Only the transcript survives
    // reauthentication. The owner outbox and control state stay grant-bound.
    std::string history(const Json& owner,const std::string& source) {
        const auto viewer=field(grant,"timeline_scope");
        if (viewer.empty() || field(owner,"device_id").empty() || field(owner,"device_slot")==ownerSlot)
            return source;
        const auto key=MaiSessionTimeline::historyPartition(origin,viewer,owner);
        if (!timeline.importHistory(key,source)) return {};
        // An older viewer may already have stored this exact grant. Import
        // it once, leaving watches, receipts and controls on the full route.
        const auto connector=MaiSessionTimeline::connectorHistoryPartition(origin,viewer,owner);
        if (connector.empty()) return key;
        return timeline.importHistory(connector,key)?connector:std::string();
    }
    void respond(const std::string& id,const Json& body,int status=200) {
        deliver(Json{{"type","response"},{"id",id},{"status",status},{"body",body}}.dump());
    }
    bool mailbox() const { return grant.is_object() && grant.value("maiim_mailbox",0)==1; }
    bool recovery() const { return grant.is_object() && grant.value("maiim_resume",0)==1; }
    bool accountInbox() const {
        return mailbox() && recovery() && grant.value("maiim_all_rooms",0)==1 && !ownerSlot.empty();
    }
    void countChanged(const std::string& room,int count,bool notify) {
        if (counts[room]==count) return;
        const auto previous=counts[room];
        counts[room]=count;
        deliver(Json{{"type","room.unread"},{"owner",directory.at(room)},
            {"count",count},{"notify",notify && previous<count}}.dump());
    }
    // Only the sending socket may expand compact input confirmations.
    // The full pending version remains available until SQLite accepts it.
    struct Input {
        std::string request,room,login,epoch,text;
        Json attachments;
    };
    std::deque<Input> inputs;
    void rememberInput(const Json& body,const Json& input) {
        if (!mailbox() || field(body,"request_id").empty()) return;
        const auto room=field(body,"to_slot")+"/"+field(body,"session_id");
        const auto owner=directory.find(room);
        if (owner==directory.end()) return;
        const auto request=field(body,"request_id");
        for (auto& item:inputs) if (item.request==request) {
            // A conflicting retry cannot safely reconstruct either payload.
            if (item.room!=room || item.text!=field(input,"text") ||
                item.attachments!=input.value("attachments",Json::array())) item.attachments=nullptr;
            return;
        }
        if (inputs.size()>=128) inputs.pop_front();
        inputs.push_back({request,room,field(body,"to_login_session_id"),epochOf(owner->second),
                          field(input,"text"),input.value("attachments",Json::array())});
    }
    bool expandInputs(const std::string& room,const std::string& epoch,Json& update) {
        if (!update.contains("inputRefs")) return true;
        auto& rows=update["messages"];
        if (!rows.is_array() || !update["inputRefs"].is_array()) return false;
        for (const auto& ref:update["inputRefs"]) {
            if (!ref.is_object() || !ref.contains("index") || !ref["index"].is_number_unsigned()) return false;
            const auto index=ref["index"].get<size_t>();
            if (index>=rows.size() || field(rows[index],"role")!="user" || !rows[index]["parts"].is_array()) return false;
            const auto found=std::find_if(inputs.begin(),inputs.end(),[&](const Input& item) {
                return item.request==field(ref,"request") && item.room==room && item.epoch==epoch &&
                       item.login==field(directory.at(room),"login_session_id");
            });
            if (found==inputs.end() || !found->attachments.is_array()) return false;
            size_t file=0;
            for (auto& part:rows[index]["parts"]) {
                const auto kind=field(part,"kind");
                if (kind=="text") part["text"]=found->text;
                else if (kind=="image" || kind=="file" || kind=="audio" || kind=="video") {
                    if (file>=found->attachments.size()) return false;
                    part["attachment_id"]=field(found->attachments[file++],"attachment_id");
                }
            }
            if (file!=found->attachments.size()) return false;
        }
        update.erase("inputRefs");
        return true;
    }
    void followRoom(const std::string& room,bool resume=false) {
        if (!directory.count(room) || !grant.is_object() || grant.value("maiim_local",0)!=1) return;
        const auto& owner=directory.at(room);
        const auto epoch=epochOf(owner);
        if (epoch.empty() || (!resume && following[room]==epoch)) return;
        Json body={{"owner_slot",owner.at("device_slot")},{"owner_login",owner.at("login_session_id")},
                   {"session_id",owner.at("id")},{"session_epoch",epoch}};
        const auto id="follow_"+std::to_string(++serial);
        if (resume) {
            const auto cursor=timeline.cursor(partition(owner));
            if (cursor< -1 || !recovery()) return;
            body["after"]=cursor;
            internal.insert(id);
        } else {
            if (mailbox()) {
                body["mailbox"]=1;
                body["local_inputs"]=1;
                if (timeline.cursor(partition(owner)+"/archive")==-2) body["history"]=1;
            }
            following[room]=epoch;
            follows[id]={room,epoch};
        }
        send(Json{{"op","room.follow"},{"id",id},{"body",body}}.dump());
    }
    void follow() {
        if (!watch.empty() && directory.count(watch) && watchedEpoch==epochOf(directory.at(watch))) followRoom(watch);
    }
    // Acknowledge exact versions only after SQLite has committed. Newer
    // revisions and other installations retain independent receipt tokens.
    void acknowledge(const std::string& room,const Json& update) {
        if (!mailbox() || !update.contains("receipts") || update["receipts"].empty()) return;
        const auto& owner=directory.at(room);
        const auto id="received_"+std::to_string(++serial);
        const bool next=update.value("more",false);
        if (next) follows[id]={room,epochOf(owner)};
        else internal.insert(id);
        Json body={{"mailbox",1},{"received",update["receipts"]},{"next",next},
                   {"owner_slot",owner.at("device_slot")},{"owner_login",owner.at("login_session_id")},
                   {"session_id",owner.at("id")},{"session_epoch",epochOf(owner)}};
        if (update.contains("historyAfter")) {
            body["history"]=1;
            body["historyAfter"]=update.at("historyAfter");
        }
        send(Json{{"op","room.follow"},{"id",id},{"body",body}}.dump());
    }
    // Drain pending mail and previously opened rooms in bounded batches. A large directory
    // must not exhaust the socket's per-minute frame allowance on reconnect.
    void restoreSubscriptions() {
        if (!recovery()) return;
        int budget=16;
        // Prefer outstanding deliveries over restoring idle UI state. In
        // particular, a new connector may sort after thousands of old rooms.
        for (bool pending:{true,false}) for (const auto& room:subscriptionRooms) {
            if (following.count(room) || !directory.count(room)) continue;
            const auto& item=directory.at(room);
            if (item.value("pending_mail",false)!=pending || (!mailbox() && !item.value("online",true))) continue;
            followRoom(room);
            if (!--budget) return;
        }
    }
    // Never retrieve an Agent transcript. The local journal contains only
    // previously published changes for this authenticated room generation.
    void resumeOwner(const Json& frame) {
        if (!recovery() || field(frame,"owner_login")!=login || field(frame,"ticket").empty()) return;
        const auto room=ownerSlot+"/"+field(frame,"session_id");
        if (!directory.count(room) || field(directory.at(room),"login_session_id")!=login ||
            epochOf(directory.at(room))!=field(frame,"session_epoch")) return;
        const auto viewer=field(frame,"viewer");
        if (viewer.size()!=64) return;
        auto page=timeline.resumePage(partition(directory.at(room)),viewer,frame.value("after",int64_t(-1)));
        if (!page.is_object()) return;
        page["session_id"]=frame.at("session_id");
        page["session_epoch"]=frame.at("session_epoch");
        page["resume"]["ticket"]=frame.at("ticket");
        const auto id="resume_"+std::to_string(++serial);
        internal.insert(id);
        send(Json{{"op","room.live"},{"id",id},{"body",page}}.dump());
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
            !update.is_object()) return;
        // Only a negotiated same-account inbox may deliver before first open.
        // Do not subscribe to control events or mark the room read on receipt.
        if ((!following.count(room) || following.at(room)!=epoch) &&
            (!accountInbox() || field(directory.at(room),"device_slot")==ownerSlot ||
             !update.contains("receipts") || update["receipts"].empty())) return;
        const auto& owner=directory.at(room);
        if (!expandInputs(room,epoch,update)) {
            // Eviction or a lost local draft: request the unacknowledged full
            // mailbox version without executing the original command again.
            following.erase(room);
            followRoom(room);
            return;
        }
        if (!update.contains("messages")) update["messages"]=Json::array();
        const auto scope=partition(owner);
        const bool visible=room==watch && epoch==watchedEpoch;
        const auto version=update.value("delivery",Json::object());
        const auto local=history(owner,scope);
        if (local.empty() || !timeline.apply(scope,update,visible,true,local) || !timeline.mergeQuestions(scope,update)) {
            deliver(Json{{"type","room.storage_error"},{"session_id",owner.at("id")}}.dump());
            return;
        }
        if (update.value("historyDone",false)) timeline.read(scope+"/archive");
        acknowledge(room,update);
        update.erase("receipts");
        update.erase("historyAfter");
        update.erase("historyDone");
        // Local notification fallback follows the same verified final as
        // APNs. Unread counts still include all committed display messages.
        countChanged(room,timeline.unread(scope),!version.value("replay",false) &&
                     update.contains("finalReply") && update["finalReply"]==true);
        if (!visible && (!update["messages"].empty() || !update.value("deleted",Json::array()).empty()))
        {
            hiddenChanges.insert(room);
            auto& tombstones=hiddenDeletes[room];
            for (const auto& row:update["messages"]) tombstones.erase(field(row,"id"));
            if (update.contains("deleted")) for (const auto& id:update["deleted"]) tombstones.insert(id);
        }
        if (version.value("more",false)) followRoom(room,true);
        if (version.value("replay",false) && update["messages"].empty() && update["deleted"].empty()) return;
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
        const auto local=history(owner,partition(owner));
        Json page=local.empty()?Json(nullptr):timeline.page(local,before,body.value("limit",8));
        if (!page.is_object()) return respond(id,{{"error","Local history unavailable"}},500);
        page["session_epoch"]=epochOf(owner);
        page["busy"]=owner.value("busy",false);
        page["turnId"]=field(owner,"turnId");
        for (auto key:{"permissions","questions","questionMessages"}) page[key]=Json::array();
        if (runtime.count(room)) page.update(runtime.at(room));
        else if (!timeline.mergeQuestions(partition(owner),page))
            return respond(id,{{"error","Local questions unavailable"}},500);
        if (before.empty() && timeline.read(partition(owner))) {
            countChanged(room,0,false);
            hiddenChanges.erase(room);
            hiddenDeletes.erase(room);
            subscriptionRooms.insert(room);
        }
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
                counts.erase(old.first);
                hiddenChanges.erase(old.first);
                hiddenDeletes.erase(old.first);
                subscriptionRooms.erase(old.first);
            } else if (!old.second.value("online",true) && next.at(old.first).value("online",true)) {
                // A replaced host socket needs another resume request even
                // when the authenticated login and room epoch did not change.
                following.erase(old.first);
                runtime.erase(old.first);
            }
        }
        directory = std::move(next);
        revision = field(frame,"revision");
        Json sessions=Json::array();
        for (const auto& row : directory) {
            auto item=row.second;
            if (field(item,"device_slot")!=ownerSlot && !epochOf(item).empty()) {
                if (!counts.count(row.first)) {
                    const auto scope=partition(item);
                    counts[row.first]=timeline.unread(scope);
                    if (timeline.cursor(scope)>=-1) subscriptionRooms.insert(row.first);
                }
                if (accountInbox()) {
                    const auto early=earlyMail.find(row.first);
                    if (item.value("pending_mail",false) ||
                        (early!=earlyMail.end() && early->second.first==field(item,"login_session_id") &&
                         early->second.second==epochOf(item))) subscriptionRooms.insert(row.first);
                    if (early!=earlyMail.end()) earlyMail.erase(early);
                } else if (mailbox() && recovery() && !ownerSlot.empty()) {
                    // Older relays only register a mailbox through room.follow.
                    subscriptionRooms.insert(row.first);
                }
                if (counts.at(row.first)) item["unread_count"]=counts.at(row.first);
            }
            sessions.push_back(std::move(item));
        }
        std::stable_sort(sessions.begin(),sessions.end(),[](const Json& a,const Json& b) {
            return a.value("updated_at",0LL)>b.value("updated_at",0LL);
        });
        deliver(Json{{"type","catalog"},{"sessions",sessions},{"devices",frame.at("devices")}}.dump());
        follow();
        restoreSubscriptions();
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
                if (!epoch.empty() && directory.count(key) && epochOf(directory.at(key))==epoch) {
                    watch=key;
                    watchedEpoch=epoch;
                    const auto& owner=directory.at(key);
                    const auto scope=partition(owner);
                    if (timeline.read(scope)) {
                        subscriptionRooms.insert(key);
                        countChanged(key,0,false);
                    }
                    follow();
                    if (hiddenChanges.erase(key)) {
                        const auto local=history(owner,scope);
                        auto changes=local.empty()?Json(nullptr):timeline.page(local,"",64);
                        if (changes.is_object()) {
                            auto& rows=changes["messages"];
                            std::reverse(rows.begin(),rows.end());
                            changes["mode"]="delta";
                            changes["deleted"]=hiddenDeletes[key];
                            hiddenDeletes.erase(key);
                            changes["session_epoch"]=epoch;
                            if (runtime.count(key)) changes.update(runtime.at(key));
                            deliver(Json{{"type","room.update"},{"owner",owner},{"body",changes}}.dump());
                        }
                    }
                }
            } else if (key==watch && epoch==watchedEpoch) {
                watch.clear();
                watchedEpoch.clear();
            }
            return respond(id,Json::object());
        }
        if (op=="session.submit" || op=="session.control") {
            const auto key=field(body,"to_slot")+"/"+field(body,"session_id");
            const auto target=directory.find(key);
            if (target==directory.end() || !matchesEndpoint(target->second,field(body,"to_login_session_id"),
                    field(body,"session_id"),field(body,"session_epoch")))
                return respond(id,{{"error","Session replaced"}},409);
        }
        if (op=="session.submit") rememberInput(body,body);
        if (op=="session.invoke" || op=="session.resolve") {
            if (!grant.is_object() || grant.value("maiim_actions",0)!=1) return respond(id,{{"error","Session actions unavailable"}},409);
            if (op=="session.invoke" && body.contains("operation")) {
                const auto action=field(body["operation"],"action");
                if (action=="prompt" || action=="steer") rememberInput(body,body["operation"]);
            }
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
            body["maiim_resume"]=1;
            body["maiim_mailbox"]=1;
            body["maiim_all_rooms"]=1;
            if (wire) body["maiim_wire"]=1;
            if (frame.dump().size()<=96*1024) return send(frame.dump());
        }
        if (op=="history") return readLocal(id,body);
        if (op=="publish") {
            if (!grant.is_object() || grant.value("maiim_local",0)!=1)
                return respond(id,{{"error","Update the Session relay"}},409);
            filterQuestions(body);
            const auto room=ownerSlot+"/"+field(body,"session_id");
            if (recovery() && directory.count(room) && field(directory.at(room),"login_session_id")==login &&
                !timeline.remember(partition(directory.at(room)),body))
                deliver(Json{{"type","room.storage_error"},{"session_id",field(body,"session_id")}}.dump());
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
        if (type=="room.resume") return resumeOwner(frame);
        if (type=="room.live") {
            auto room=field(frame,"owner_slot")+"/"+field(frame,"session_id");
            if (directory.count(room) && matchesEndpoint(directory.at(room),field(frame,"owner_login"),
                    field(frame,"session_id"),field(frame,"session_epoch"))) {
                receiveLive(room,field(frame,"session_epoch"),frame["body"]);
            } else if (accountInbox() && frame["body"].contains("receipts") && earlyMail.size()<4096) {
                earlyMail[room]={field(frame,"owner_login"),field(frame,"session_epoch")};
            }
            return;
        }
        if (type=="inbox" && actions->inbox(frame,send)) return deliver(frame.dump());
        if (type=="response") {
            if (internal.erase(id)) return;
            if (actions->response(frame,deliver)) return;
            if (presences.count(id)) {
                if (frame.value("status",0)==200) {
                    grant=frame.at("body");
                    active=grant.value("maiim_sync",0)==1;
                    if (wire) wire->negotiate(active && grant.value("maiim_wire",0)==1);
                    if (login!=field(grant,"login_session_id")) inputs.clear();
                    login=field(grant,"login_session_id");
                    ownerSlot=field(grant,"owner_slot");
                    lastPresence=std::move(presences.at(id));
                    actions->registered(login,grant.value("maiim_actions",0)==1,send);
                }
                presences.erase(id);
            } else if (beats.erase(id)) {
                if (frame.value("status",0)==200) {
                    follow();
                    restoreSubscriptions();
                    return respond(id,grant);
                }
                lastPresence=nullptr;
            } else if (follows.count(id)) {
                auto target=follows.at(id);
                follows.erase(id);
                if (frame.value("status",0)==200) {
                    auto response=frame.at("body");
                    if (!directory.count(target.first) || epochOf(directory.at(target.first))!=target.second) return;
                    // A follow can contain current controls and one mailbox page.
                    // A live update may already have delivered newer controls.
                    const auto mail=response.contains("mail")?response.at("mail"):response;
                    response.erase("mail");
                    if (response.contains("busy") && !runtime.count(target.first))
                        receiveLive(target.first,target.second,response);
                    if (mail.contains("receipts") && !mail["receipts"].empty())
                        receiveLive(target.first,target.second,mail);
                    else if (mail.value("historyDone",false))
                        timeline.read(partition(directory.at(target.first))+"/archive");
                    // Owner recovery covers gaps preceding an unavailable relay.
                    if (!mail.value("more",false) && recovery() && directory.at(target.first).value("online",true))
                        followRoom(target.first,true);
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
