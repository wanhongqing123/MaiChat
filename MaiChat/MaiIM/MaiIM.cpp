// One delivery state machine for all Studio clients. Each operation emits an
// HTTP description; the host supplies authenticated HTTP or a raw object I/O
// completion. Neither a bearer nor a file path is part of the wire payload.
#include "MaiIM.h"
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <set>
#include <utility>
#include <string_view>

extern "C" MaiIMRoute maiim_resolve_route(const char* scope, const char* transport,
                                           const char* kind, int legacy) {
    if (!scope || !transport || !kind) return MaiIMUnsupported;
    const std::string_view domain(scope), channel(transport), type(kind);
    const bool basic = type=="text" || type=="custom" || type=="image" || type=="file";
    if (domain=="direct" && (basic || type=="voice" || type=="video") && channel=="tencent")
        return MaiIMTencent;
    if (domain=="group" && type=="text" && channel=="tencent") return MaiIMTencent;
    // Cross-account forwarding uses custom C2C. Only the application
    // validates a share and dispatches into an owner-scoped Session.
    if (domain=="direct" && channel=="maiim" && (type=="text" || type=="custom")) return MaiIMNative;
    if (domain=="group" && channel=="maiim" && type=="text") return MaiIMNative;
    if (domain=="session" && basic && channel=="maiim") return MaiIMNative;
    if (domain=="session-sync" && channel=="maiim" && type=="sync") return MaiIMNative;
    if (domain!="studio" || !basic) return MaiIMUnsupported;
    if (channel=="maiim" && !legacy) return MaiIMNative;
    if (channel=="tencent" || (legacy && channel.empty())) return MaiIMTencent;
    return MaiIMUnsupported;
}

namespace {
using J = nlohmann::json;
using Clock = std::chrono::steady_clock;
using Id = unsigned long long;
long long now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}
std::string str(const J& v, const char* k) {
    auto i = v.find(k);
    return i != v.end() && i->is_string() ? i->get<std::string>() : "";
}
bool key(const std::string& value) {
    static const std::regex pattern("[A-Za-z0-9_:@.-]{1,96}");
    return value != "." && value != ".." && value != "__proto__" && value != "prototype" &&
           value != "constructor" && std::regex_match(value, pattern);
}
bool validAddress(const J& a) {
    const auto d = str(a,"device"), s = str(a,"session");
    return a.is_object() && a.size()==2 && key(d) && key(s) && d!="catalog" && d!="inbox" &&
           (d!="owner" || s=="inbox");
}
bool fileInfo(const J& a) {
    const auto name = str(a,"name"), kind = str(a,"kind");
    static const std::regex image(".*[.](jpe?g|png|gif|webp)",std::regex::icase);
    static const std::regex reserved("(con|aux|nul|prn|com[1-9]|lpt[1-9])([.].*)?",std::regex::icase);
    if (!a.is_object() || a.size()!=3 || !a.contains("size") || !a.at("size").is_number_integer() ||
        a.at("size")<1 || a.at("size")>20*1024*1024 || name.empty() || name.size()>180 ||
        name.find_first_of("/\\:*?\"<>|")!=std::string::npos || name.back()=='.' ||
        name.front()==' ' || name.back()==' ' || std::regex_match(name,reserved)) return false;
    for (unsigned char c:name) if (c<32 || c==127) return false;
    return kind=="file" || (kind=="image" && std::regex_match(name,image));
}
bool validMessage(const J& m) {
    if (!m.is_object() || !m.contains("frame")) return false;
    const auto& f=m["frame"];
    if (!f.is_object() || str(f,"ns")!="maistudio.session" || f.value("v",0)!=1 ||
        !key(str(f,"id")) || !f.contains("from") || !validAddress(f["from"]) ||
        !f.contains("to") || !validAddress(f["to"]) || f["from"]["device"]==f["to"]["device"] ||
        f.dump().size()>10000 || (f.contains("replyTo") && !key(str(f,"replyTo")))) return false;
    const auto text=str(f,"text"), kind=str(f,"kind");
    const bool file=m.contains("attachment");
    if (file && (!fileInfo(m["attachment"]) || (kind!="input" && kind!="attachment"))) return false;
    if (text.size()>8000 || text.find_first_not_of(" \t\n\r")==std::string::npos) return false;
    if (kind=="list" || kind=="input")
        return !f.contains("replyTo") && f["to"]["device"]!="owner" && (kind=="list")== (f["to"]["session"]=="catalog");
    if (f["from"]["device"]=="owner") return false;
    const bool catalog=f["from"]["session"]=="catalog";
    if (kind=="changed") return catalog && !f.contains("replyTo");
    if (kind=="attachment") return file && !catalog;
    if (!f.contains("replyTo")) return false;
    if (kind=="end") return catalog;
    return !catalog && (kind=="session" || kind=="receipt" || kind=="progress" || kind=="result" || kind=="error");
}
J failure(const char* reason) { return {{"ok",false},{"error",reason}}; }
J success(const J& value) { return {{"ok",true},{"result",value}}; }
struct Pending {
    std::string stage;
    J message;
    Clock::time_point deadline;
    Id sequence;
};
}

struct MaiIMClient {
    std::mutex mutex;
    std::string device, self, human;
    J peers, grants;
    std::string grantId, cursor;
    Id lastPage=0;
    bool canDefer=false, syncInputs=false;
    long long expires;
    int port;
    Id serial=0, lastRoster=0;
    std::map<Id,MaiIM::Client::Listener> listeners;
    std::map<std::string, Pending> tickets;
    std::deque<std::string> acknowledged;
    std::set<std::string> delivered;
    explicit MaiIMClient(const J& config)
        : device(str(config,"device")),self(str(config,"self")),human(str(config,"human")),
          peers(config.value("peers",J::object())),grants(config.value("grants",J::object())),
          grantId(str(config,"grant_id")),expires(config.at("expires").get<long long>()),
          port(config.value("loopback_port",0)) {
        syncInputs=device=="owner" && config.value("sync_inputs",false);
        if (!key(device)||!key(self)||!key(human)||!peers.is_object()||!grants.is_object()||port<0||port>65535 ||
            (device=="owner")!=(self==human) || expires<=now()) throw std::invalid_argument("identity");
    }
    bool route(const J& m,bool incoming) const {
        const auto& f=m.at("frame");
        // Copies are outbound history for a second authorized owner login.
        // A workstation must never receive them as an execution request.
        if (incoming && m.value("projection",false)) {
            const auto target=str(f.at("to"),"device");
            const auto id=str(grants,target.c_str());
            return syncInputs && f["kind"]=="input" && f["from"]["device"]=="owner" &&
                str(m,"sender")==human && key(str(peers,target.c_str())) &&
                key(id) && str(m,"target_grant")==id;
        }
        const auto other=str(f.at(incoming?"from":"to"),"device");
        if (str(f.at(incoming?"to":"from"),"device")!=device) return false;
        if (!incoming && m.contains("target_grant") &&
            str(m,"target_grant")!=str(grants,other.c_str())) return false;
        if (incoming && m.contains("source_grant") && grants.contains(other) &&
            str(m,"source_grant")!=str(grants,other.c_str())) return false;
        const auto expected=other=="owner"?human:str(peers,other.c_str());
        return key(expected) && (!incoming || str(m,"sender")==expected);
    }
    J next(const std::string& stage,const J& value,J request) {
        if (tickets.size()>=128) return failure("busy");
        const auto id=std::to_string(++serial);
        tickets.emplace(id,Pending{stage,value,Clock::now()+std::chrono::minutes(15),serial});
        return {{"ok",true},{"ticket",id},{"request",std::move(request)}};
    }
    J post(const std::string& path,const J& body,const J& context=J::object()) {
        return next(path,context,{{"method","POST"},{"path",path},{"body",body}});
    }
    bool resource(const std::string& url,const std::string& file) const {
        if (url.empty()||url.size()>16384||url.find_first_of("\r\n#")!=std::string::npos) return false;
        if (port) {
            const auto prefix="http://127.0.0.1:"+std::to_string(port)+"/__test/object/";
            return url.compare(0,prefix.size(),prefix)==0 && std::regex_match(url.substr(prefix.size()),std::regex("[A-Za-z0-9_-]{43}"));
        }
        static const std::regex prefix(R"(^https://[a-z0-9-]{3,63}\.oss-[a-z0-9-]{1,48}\.aliyuncs\.com/studio-mail/[a-z0-9_-]{3,32}/[0-9a-f-]{36}\.bin\?)");
        return std::regex_search(url,prefix) && url.find("/"+file+".bin?")!=std::string::npos;
    }
    J complete(const J& call) {
        const auto it=tickets.find(str(call,"ticket"));
        if(it==tickets.end()) return failure("unknown_ticket");
        auto pending=std::move(it->second);
        tickets.erase(it);
        const auto& op=pending.stage;
        auto& m=pending.message;
        const int status=call.value("status",0);
        if (status==401) return failure("unauthorized");
        if (status==403) return failure("forbidden");
        if (status==409) return failure("conflict");
        if (status==429) return failure("throttled");
        // Only the final submit can have reached the host. Keep the error
        // code for existing bridges and expose ambiguity separately.
        const auto failed = [&](const char* reason) {
            auto error = failure(reason);
            if (op == "send") error["outcome_unknown"] = true;
            return error;
        };
        if (status<200||status>=300) return failed("transport");
        if (op=="PUT" || op=="GET") {
            if (call.value("size",-1LL)!=m.at("attachment").at("size")) return failure("size_mismatch");
            if (!route(m,op=="GET")) return failure("refresh_roster");
            return op=="PUT"?post("send",m):success({{"file_id",m["file_id"]},{"attachment",m["attachment"]}});
        }
        auto body=call.at("body");
        if (!body.is_object()) return failed("invalid_response");
        if (op=="roster") {
            if (body.at("self")!=self || body.at("human")!=human || !body.at("peers").is_object() ||
                !body.at("devices").is_array()) return failure("identity_mismatch");
            if (pending.sequence<lastRoster) return failure("stale_roster");
            lastRoster=pending.sequence;
            if (!grantId.empty() && str(body,"grant_id")!=grantId) return failure("expired");
            auto fresh=body.value("grants",J::object());
            if (!fresh.is_object() || (!grants.empty() && !body.contains("grants")))
                return failure("invalid_response");
            grants=std::move(fresh);
            peers=body["peers"];
            canDefer=body.value("delivery_version",0)>=2;
            return success(body);
        }
        if (op=="poll") {
            // A late response cannot rewind a newer scan, even with parallel tickets.
            if (pending.sequence<lastPage) return failure("stale_page");
            const auto nextCursor=str(body,"next_cursor");
            if (body.contains("next_cursor") && !key(nextCursor)) return failure("invalid_response");
            auto out=J::array();
            if (!body.at("messages").is_array() || body["messages"].size()>32) return failure("invalid_response");
            bool stale=false;
            for (auto& item:body["messages"]) {
                const auto id=str(item,"id");
                if (!key(id)||!validMessage(item)||item.contains("attachment")!=key(str(item,"file_id")))
                    return failure("invalid_message");
                if (!route(item,true)) { stale=true; continue; }
                if (std::find(acknowledged.begin(),acknowledged.end(),id)!=acknowledged.end()) continue;
                if (delivered.size()>=4096 && !delivered.count(id)) return failure("busy");
                delivered.insert(id);
                out.push_back(std::move(item));
            }
            body["messages"]=std::move(out);
            body["needs_roster"]=stale;
            lastPage=pending.sequence;
            cursor=nextCursor;
            canDefer=body.value("delivery_version",0)>=2;
            return success(body);
        }
        if (body.find("ok")==body.end() || body.at("ok")!=true) return failed("invalid_response");
        if (op=="ack") {
            for (auto& id:m.at("ids")) {
                const auto s=id.get<std::string>();
                delivered.erase(s);acknowledged.push_back(s);
                if (acknowledged.size()>512) acknowledged.pop_front();
            }
        } else if (op=="defer") {
            for (const auto& id:m.at("ids")) delivered.erase(id.get<std::string>());
        } else if (op=="send") {
            if (!key(str(body,"id"))) return failed("invalid_response");
        } else if (op=="upload" || op=="download") {
            const bool put=op=="upload";
            if (put && body.contains("accepted_id")) {
                const auto prior=str(body,"accepted_id");
                if (!key(prior)) return failure("invalid_response");
                return success({{"ok",true},{"id",prior}});
            }
            if (put) m["file_id"]=body.at("file_id");
            const auto url=str(body,put?"upload_url":"read_url");
            if (!key(str(m,"file_id")) || !resource(url,str(m,"file_id"))) return failure("invalid_url");
            if (!put && body.at("attachment")!=m.at("attachment")) return failure("invalid_attachment");
            const auto size=m["attachment"]["size"].get<long long>();
            J headers=J::object();
            if (put) {
                headers={{"Content-Length",std::to_string(size)},{"Content-Type","application/octet-stream"},
                         {"x-oss-forbid-overwrite","true"}};
                if (headers!=body.at("upload_headers")) return failure("invalid_headers");
            }
            return next(put?"PUT":"GET",m,{{"method",put?"PUT":"GET"},{"url",url},{"headers",headers},{"size",size}});
        }
        return success(body);
    }
    // Resolve a typed input once. Both the public C++ method and the JSON
    // bindings share the legacy frame encoder and the same send validation.
    J createInput(const J& in) {
        const auto& route=in.at("sessionRoute");
        const auto& to=route.at("to");
        const auto target=str(to,"device"), room=str(to,"session");
        const MaiIM::SessionAddress address{target,room,str(to,"epoch")};
        if (to.size()!=3 || !key(room) || room=="catalog" ||
            !address.matches({target,room,str(grants,target.c_str())})) return failure("refresh_roster");
        const auto source=str(route,"source_session");
        if ((device=="owner" && !source.empty()) ||
            (device!="owner" && (!key(source) || source=="catalog"))) return failure("invalid_route");
        J frame={{"ns","maistudio.session"},{"v",1},{"kind","input"},{"id",str(in,"id")},
            {"text",str(in,"text")},{"from",{{"device",device},{"session",device=="owner"?"inbox":source}}},
            {"to",{{"device",target},{"session",room}}}};
        J request={{"op","create"},{"frame",std::move(frame)}};
        if (in.contains("attachment")) request["attachment"]=in["attachment"];
        return call(request);
    }
    J call(const J& in) {
        if (now()>=expires) return failure("expired");
        for(auto it=tickets.begin();it!=tickets.end();)
            if (it->second.deadline<Clock::now()) it=tickets.erase(it); else ++it;
        const auto op=str(in,"op");
        if(op=="complete") return complete(in);
        if(op=="create" && in.contains("sessionRoute")) return createInput(in);
        if(op=="roster") return post(op,J::object());
        if(op=="poll") {
            J body=J::object();
            if (syncInputs && !grants.empty()) body["sync_inputs"]=true;
            if (!cursor.empty()) body["after"]=cursor;
            return post(op,body);
        }
        if(op=="ack"||op=="defer") {
            const auto& ids=in.at("ids");
            if(!ids.is_array()||ids.size()>32) return failure("invalid_ack");
            for(const auto& id:ids) if(!id.is_string()||!delivered.count(id.get<std::string>())) return failure("invalid_ack");
            J body={{"ids",ids}};
            if(op=="defer") {
                if (!canDefer) return failure("unsupported");
                const int delay=in.value("delay_ms",3000);
                if (delay<1000 || delay>60000) return failure("invalid_delay");
                body["delay_ms"]=delay;
            }
            return post(op,body,body);
        }
        if(op=="create"||op=="send"||op=="download") {
            const auto& item=op=="create"?in:in.at("message");
            J message={{"frame",item.at("frame")}};
            if(item.contains("attachment")) message["attachment"]=item.at("attachment");
            if(!validMessage(message)) return failure("invalid_message");
            if(op=="download") {
                if (!message.contains("attachment") || !route(item,true) ||
                    !delivered.count(str(item,"id")) || !key(str(item,"file_id"))) return failure("invalid_attachment");
                return post("download",{{"file_id",item["file_id"]}},item);
            }
            // Pin the grant at creation, not at the end of an attachment PUT.
            const auto target=str(message["frame"]["to"],"device");
            if(item.contains("target_grant")) message["target_grant"]=item["target_grant"];
            else if(grants.contains(target)) message["target_grant"]=grants[target];
            if(!route(message,false)) return failure("refresh_roster");
            if(op=="create") return {{"ok",true},{"message",message}};
            if(message.contains("attachment")) {
                J request={{"attachment",message["attachment"]}};
                if (!grants.empty() || !grantId.empty() || canDefer) {
                    request["frame"]=message["frame"];
                    if (message.contains("target_grant")) request["target_grant"]=message["target_grant"];
                }
                return post("upload",request,message);
            }
            return post("send",message);
        }
        return failure("invalid_operation");
    }
};

namespace {
J run(MaiIMClient* c,const J& call) {
    if (!c) return failure("invalid_client");
    std::unique_lock<std::mutex> lock(c->mutex);
    auto out=c->call(call);
    if (out.contains("result") && out["result"].contains("messages") && !c->listeners.empty()) {
        const auto listeners=c->listeners;
        lock.unlock();
        for (const auto& message:out["result"]["messages"])
            for (const auto& entry:listeners) entry.second({message.dump()});
    }
    return out;
}
char* copyString(const std::string& s) {
    auto* result=new char[s.size()+1];
    std::memcpy(result,s.c_str(),s.size()+1);
    return result;
}
}
extern "C" MaiIMClient* maiim_create(const char* config) {
    try { return config?new MaiIMClient(J::parse(config)):nullptr; } catch(...) { return nullptr; }
}
extern "C" void maiim_destroy(MaiIMClient* client) { delete client; }
extern "C" char* maiim_call(MaiIMClient* client,const char* request) {
    try { return copyString(run(client,J::parse(request?request:"")).dump()); }
    catch(...) { return copyString(R"({"ok":false,"error":"invalid_json"})"); }
}
extern "C" void maiim_free(char* result) { delete[] result; }

namespace MaiIM {
Client::Client(const std::string& c):state_(maiim_create(c.c_str())) {}
Client::~Client()=default;
bool Client::IsLoggedIn() const { return state_ && now()<state_->expires; }
static Message create(MaiIMClient* client,const std::string& frame,const std::string& attachment) {
    auto f=J::parse(frame,nullptr,false);
    if (f.is_discarded()) return {};
    J op={{"op","create"},{"frame",f}};
    if (!attachment.empty()) {
        auto a=J::parse(attachment,nullptr,false);
        if(a.is_discarded()) return {};
        op["attachment"]=std::move(a);
    }
    try {auto reply=run(client,op);return {reply.contains("message")?reply["message"].dump():""};}
    catch(...) {return {};}
}
Message Client::CreateTextMessage(const SessionRoute& route,const std::string& text,const std::string& id) {
    const auto& to=route.to;
    const J address={{"device",to.installation},{"session",to.session},{"epoch",to.epoch}};
    const J target={{"to",address},{"source_session",route.sourceSession}};
    const auto result=run(state_.get(),{{"op","create"},{"sessionRoute",target},{"text",text},{"id",id}});
    return {result.contains("message")?result.at("message").dump():""};
}
Message Client::CreateCustomMessage(const std::string& frame){return create(state_.get(),frame,{});}
Message Client::CreateFileMessage(const std::string& frame,const std::string& info){return create(state_.get(),frame,info);}
Step Client::SendMessage(const Message& m){return {run(state_.get(),{{"op","send"},{"message",J::parse(m.json,nullptr,false)}}).dump()};}
Step Client::DownloadFile(const Message& m){return {run(state_.get(),{{"op","download"},{"message",J::parse(m.json,nullptr,false)}}).dump()};}
Step Client::GetDeviceList(){return {run(state_.get(),{{"op","roster"}}).dump()};}
Step Client::Poll(){return {run(state_.get(),{{"op","poll"}}).dump()};}
Step Client::Ack(const std::vector<std::string>& ids){return {run(state_.get(),{{"op","ack"},{"ids",ids}}).dump()};}
Step Client::Defer(const std::vector<std::string>& ids,int delayMs) {
    return {run(state_.get(),{{"op","defer"},{"ids",ids},{"delay_ms",delayMs}}).dump()};
}
Step Client::Complete(const std::string& ticket,int status,const std::string& body,long long size){
    try {return {run(state_.get(),{{"op","complete"},{"ticket",ticket},{"status",status},{"size",size},{"body",J::parse(body,nullptr,false)}}).dump()};}
    catch(...) {return {failure("invalid_response").dump()};}
}
Id Client::AddAdvancedMsgListener(Listener listener){
    if(!state_ || !listener) return 0;
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto id=++state_->serial;state_->listeners.emplace(id,std::move(listener));return id;
}
void Client::RemoveAdvancedMsgListener(Id id){
    if(!state_) return;
    std::lock_guard<std::mutex> lock(state_->mutex);state_->listeners.erase(id);
}
}

extern "C" char* maiim_chat_create(const char* operation, const char* receiver, const char* group,
                                    const char* kind, const char* content) {
    if (!operation || !receiver || !group || !kind || !content) return nullptr;
    try {
        static const std::regex id("[A-Za-z0-9_@.:-]{1,128}");
        if (!std::regex_match(operation, id) || (!!*receiver == !!*group) ||
            !std::regex_match(*receiver ? receiver : group, id) || !*content || std::strlen(content) > 10000 ||
            maiim_resolve_route(*receiver ? "direct" : "group", "maiim", kind, 0) != MaiIMNative)
            return nullptr;
        return copyString(J{{"operation", operation}, {"receiver", receiver}, {"group_id", group},
                            {"kind", kind}, {"content", content}}.dump());
    } catch (...) { return nullptr; }
}

MaiIM::MessageManager::Transport MaiIM::ChatTransport(ChatPost post) {
    if (!post) return {};
    return [post=std::move(post)](const OutgoingMessage& item, SendCallback done) {
        const auto& m = item.message;
        if (m.kind != MessageKind::Text && m.kind != MessageKind::Custom)
            return done.OnError(SendError::Unsupported, "unsupported");
        const bool custom = m.kind == MessageKind::Custom;
        const auto& value = custom ? m.data : m.text;
        // This JSON endpoint carries UTF-8 protocol data. Never truncate
        // binary custom elements or addresses at a C string boundary.
        for (const auto* field : {&value, &m.clientID, &item.receiver, &item.groupID})
            if (field->find('\0') != std::string::npos)
                return done.OnError(SendError::InvalidArgument, "invalid_message");
        std::unique_ptr<char[], decltype(&maiim_free)> body(maiim_chat_create(m.clientID.c_str(),
            item.receiver.c_str(), item.groupID.c_str(), custom ? "custom" : "text", value.c_str()), maiim_free);
        if (!body) return done.OnError(SendError::InvalidArgument, "invalid_message");
        post("send", body.get(), [done](int status, std::string response) {
            if (status >= 400 && status < 500 && status != 408)
                return done.OnError(SendError::Rejected, "message_rejected");
            const auto data = J::parse(response, nullptr, false);
            if (status != 200 || !data.is_object() || !data.contains("ok") || data["ok"] != true ||
                !key(str(data,"id")) || !data.contains("created") || !data["created"].is_number_integer() ||
                data["created"] <= 0 || data["created"] > 253402300799999LL)
                return done.OnError(SendError::OutcomeUnknown, "outcome_unknown");
            done.OnSuccess({str(data, "id"), data["created"].get<std::int64_t>()});
        });
    };
}
