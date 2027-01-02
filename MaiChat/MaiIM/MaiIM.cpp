// One delivery state machine for all Studio clients. Each operation emits an
// HTTP description; the host supplies authenticated HTTP or a raw object I/O
// completion. Neither a bearer nor a file path is part of the wire payload.
#include "MaiIM.h"
#include "Diagnostics.h"
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <regex>
#include <atomic>
#include <set>
#include <utility>
#include <string_view>

extern "C" MaiIMRoute maiim_chat_startup_route(const char* preference) {
    // Each host passes its startup setting before constructing the IM layer.
    // C++ local static initialization serializes concurrent startup calls.
    static const auto selected = preference && std::string_view(preference) == "maiim"
        ? MaiIMNative : MaiIMTencent;
    return selected;
}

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
    if (domain=="direct" && channel=="maiim" && (basic || type=="voice" || type=="video")) return MaiIMNative;
    // Group attachments share direct chat's media transport, never its control frames.
    if (domain=="group" && channel=="maiim" &&
        (type=="text" || type=="image" || type=="file" || type=="voice" || type=="video")) return MaiIMNative;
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
// Studio v1 represents a voice hold as a file with a reserved name.
// Ordinary MaiIM voice has a typed descriptor; other files keep the file cap.
bool fileInfo(const J& a, bool voice = false) {
    const auto name = str(a,"name"), kind = str(a,"kind");
    static const std::regex recording("studio-voice-[1-9][0-9]{0,3}s[.]m4a");
    const bool compact = voice || kind == "image" ||
                         (kind == "file" && std::regex_match(name, recording));
    const int maximum = (compact ? 28 : 100) * 1024 * 1024;
    static const std::regex image(".*[.](jpe?g|png|gif|webp)",std::regex::icase);
    static const std::regex reserved("(con|aux|nul|prn|com[1-9]|lpt[1-9])([.].*)?",std::regex::icase);
    if (!a.is_object() || a.size()!=3 || !a.contains("size") || !a.at("size").is_number_integer() ||
        a.at("size")<1 || a.at("size")>maximum || name.empty() || name.size()>180 ||
        name.find_first_of("/\\:*?\"<>|")!=std::string::npos || name.back()=='.' ||
        name.front()==' ' || name.back()==' ' || std::regex_match(name,reserved)) return false;
    for (unsigned char c:name) if (c<32 || c==127) return false;
    return kind=="file" || (kind=="image" && std::regex_match(name,image));
}
// The JSON parser already guarantees UTF-8. Reject whitespace-only text
// (including non-ASCII separators) without trimming a real caption.
bool blankText(std::string_view text) {
    constexpr std::string_view spaces = "\u0085\u00a0\u1680\u2000\u2001\u2002\u2003\u2004\u2005"
        "\u2006\u2007\u2008\u2009\u200a\u2028\u2029\u202f\u205f\u3000\ufeff";
    while (!text.empty()) {
        const auto c = static_cast<unsigned char>(text.front());
        if (c==' ' || (c>=9 && c<=13)) {
            text.remove_prefix(1);
            continue;
        }
        const size_t width = c<0xe0 ? 2 : 3;
        if (c<0xc0 || c>=0xf0 || text.size()<width ||
            spaces.find(text.substr(0,width))==std::string_view::npos) return false;
        text.remove_prefix(width);
    }
    return true;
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
    // The owner/inbox route alone can submit an original without a caption.
    // Keep text mandatory and typed, including for projected copies.
    const bool captionless = file && kind=="input" && f["from"]["device"]=="owner" && text.empty();
    if (!f.contains("text") || !f["text"].is_string() || text.size()>8000 ||
        (!captionless && blankText(text))) return false;
    // Owner-only controls share the authenticated grant route, but never
    // become model input or an attachment, including when redelivered.
    if (kind=="approval_decision") {
        static const std::regex prompt("[a-f0-9]{8}-([a-f0-9]{4}-){3}[a-f0-9]{12}");
        return !file && f.size()==9 && f["from"]["device"]=="owner" && f["from"]["session"]=="inbox" &&
            f["to"]["session"]!="catalog" && key(str(f,"replyTo")) &&
            std::regex_match(str(f,"approvalId"),prompt) && (text=="allow_once" || text=="deny");
    }
    if (f.contains("approvalId")) return false;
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
// FNV-1a is a correlation hint for opaque wire IDs only, never an identity.
// Match the server and Studio without adding fields to signed wire objects.
std::string tag(const std::string& id) {
    if (id.size()>96 || !key(id)) return {};
    uint64_t value=14695981039346656037ULL;
    for (unsigned char c:id) value=(value^c)*1099511628211ULL;
    std::string out(16,'0');
    for (int i=15;i>=0;--i,value>>=4) out[i]="0123456789abcdef"[value&15];
    return out;
}
void traceMessage(J& event,const J& message) {
    if (message.contains("frame")) {
        const auto& frame=message.at("frame");
        event["frame"]=tag(str(frame,"id"));
        if (frame.contains("replyTo")) event["group"]=tag(str(frame,"replyTo"));
    }
    if (message.contains("ids") && message.at("ids").is_array()) {
        auto items=J::array();
        for (const auto& id:message.at("ids")) {
            if (items.size()>=32) break;
            if (id.is_string()) items.push_back(tag(id.get<std::string>()));
        }
        event["items"]=std::move(items);
    }
}
struct Pending {
    std::string stage;
    J message;
    Clock::time_point start;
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
        // A final submit only needs its opaque IDs after dispatch. Do not
        // retain the text or attachment just to correlate a lost reply.
        J context;
        if (stage=="send") {
            const auto& frame=request.at("body").at("frame");
            context["frame"]["id"]=frame.at("id");
            if (frame.contains("replyTo")) context["frame"]["replyTo"]=frame.at("replyTo");
        } else context=value;
        tickets.emplace(id,Pending{stage,std::move(context),Clock::now(),serial});
        return {{"ok",true},{"ticket",id},{"request",std::move(request)}};
    }
    J post(const std::string& path,const J& body,const J& context=J::object()) {
        return next(path,context,{{"method","POST"},{"path",path},{"body",body}});
    }
    static bool resource(const std::string& url,const std::string& file,int port) {
        if (url.empty()||url.size()>16384||url.find_first_of("\r\n#")!=std::string::npos) return false;
        if (port) {
            const auto prefix="http://127.0.0.1:"+std::to_string(port)+"/__test/object/";
            return url.compare(0,prefix.size(),prefix)==0 && std::regex_match(url.substr(prefix.size()),std::regex("[A-Za-z0-9_-]{43}"));
        }
        static const std::regex prefix(R"(^https://[a-z0-9-]{3,63}\.oss-[a-z0-9-]{1,48}\.aliyuncs\.com/studio-mail/[a-z0-9_-]{3,32}/[0-9a-f-]{36}\.bin\?)");
        const auto path = url.substr(0, url.find('?'));
        const auto suffix = "/" + file + ".bin";
        return std::regex_search(url,prefix) && path.size() >= suffix.size() &&
            path.compare(path.size()-suffix.size(),suffix.size(),suffix)==0;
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
            if (!key(str(m,"file_id")) || !resource(url,str(m,"file_id"),port)) return failure("invalid_url");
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
        if (!in.contains("text") || !in["text"].is_string()) return failure("invalid_message");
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
            if (it->second.start+std::chrono::minutes(15)<Clock::now()) {
                try {
                    J event={{"op",it->second.stage},{"reason","ticket_expired"},{"ticket",it->second.sequence},
                             {"ms",MaiIM::Diagnostics::elapsed(it->second.start)}};
                    traceMessage(event,it->second.message);
                    MaiIM::Diagnostics::record(std::move(event),true);
                } catch (...) {}
                it=tickets.erase(it);
            } else ++it;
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
            if (str(message["frame"],"kind")=="approval_decision" && !key(str(message,"target_grant")))
                return failure("refresh_roster");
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
    // Capture attribution before complete() consumes its one-shot ticket.
    // Only the internal failure() result supplies a reason, never server text.
    J event;
    try {
        const auto op=str(call,"op");
        static const std::set<std::string> known={"complete","create","send","download","poll","roster","ack","defer"};
        event={{"op",known.count(op)?op:"unknown"},{"role",c->device=="owner"?"owner":"studio"}};
        if (op=="complete") {
            const auto it=c->tickets.find(str(call,"ticket"));
            if (it!=c->tickets.end()) {
                const auto& pending=it->second;
                event["op"]=pending.stage;
                event["ticket"]=pending.sequence;
                event["ms"]=MaiIM::Diagnostics::elapsed(pending.start);
                traceMessage(event,pending.message);
            }
            event["status"]=call.value("status",0);
        } else traceMessage(event,call.contains("message")?call.at("message"):call);
    } catch (...) {}
    J out;
    try { out=c->call(call); }
    catch (...) {
        try { event["reason"]="malformed_step";MaiIM::Diagnostics::record(std::move(event),true); } catch (...) {}
        throw;
    }
    try {
        const bool failed=!out.at("ok").get<bool>();
        event["pending"]=c->tickets.size();
        event["unacked"]=c->delivered.size();
        if (failed) {
            event["reason"]=str(out,"error");
            event["outcome_unknown"]=out.value("outcome_unknown",false);
        } else if (out.contains("ticket")) {
            event["next"]=c->tickets.at(str(out,"ticket")).stage;
            event["next_ticket"]=c->serial;
        }
        bool quiet=!failed && (event["op"]=="create" || event["op"]=="roster" || event["op"]=="poll");
        if (!failed && out.contains("result")) {
            const auto& result=out.at("result");
            if (event["op"]=="poll") {
                const auto& messages=result.at("messages");
                event["refresh"]=result.value("needs_roster",false);
                event["received"]=call.at("body").at("messages").size();
                auto items=J::array();
                for (const auto& m:messages) items.push_back(tag(str(m,"id")));
                event["items"]=std::move(items);
                quiet=event["received"]==0 && !result.value("more",false);
            } else if (event["op"]=="send") event["receipt"]=tag(str(result,"id"));
        }
        if (!quiet) MaiIM::Diagnostics::record(std::move(event),failed);
    } catch (...) { /* Never change an accepted send on a logging failure. */ }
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
    try { return config?new MaiIMClient(J::parse(config)):nullptr; }
    catch(...) {
        try { MaiIM::Diagnostics::record({{"op","create_client"},{"reason","invalid_config"}},true); } catch (...) {}
        return nullptr;
    }
}
extern "C" void maiim_destroy(MaiIMClient* client) { delete client; }
extern "C" char* maiim_call(MaiIMClient* client,const char* request) {
    try {
        const auto call=J::parse(request?request:"",nullptr,false);
        if (call.is_discarded()) {
            MaiIM::Diagnostics::record({{"op","call"},{"reason","invalid_json"}},true);
            return copyString(failure("invalid_json").dump());
        }
        return copyString(run(client,call).dump());
    }
    catch(...) { return copyString(R"({"ok":false,"error":"invalid_json"})"); }
}
extern "C" char* maiim_diagnostics(void) {
    try {
        auto& data=MaiIM::Diagnostics::recent();
        std::lock_guard<std::mutex> guard(data.mutex);
        std::string out="[";
        for (const auto& line:data.lines) {
            if (out.size()>1) out+=',';
            out+=line;
        }
        return copyString(out+"]");
    } catch (...) { return nullptr; }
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
    if (!operation || !receiver || !group || !kind || !content ||
        (std::strcmp(kind,"text") && std::strcmp(kind,"custom"))) return nullptr;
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


namespace {
bool chatFile(const J& info) {
    const auto kind=str(info,"kind");
    static const std::regex digest("[a-f0-9]{64}");
    if (!std::regex_match(str(info,"sha256"),digest)) return false;
    const bool timed=kind=="voice" || kind=="video";
    if (timed && (!info.contains("duration") || !info["duration"].is_number_integer() ||
        info["duration"]<0 || info["duration"]>86400)) return false;
    if (!timed && kind!="image" && kind!="file") return false;
    return info.size()==(timed?5:4) && fileInfo({{"kind",timed?"file":kind},
        {"name",str(info,"name")},{"size",info.at("size")}}, kind=="voice");
}

J chatStep(const J& step) {
    const auto action=str(step,"action");
    auto m=step.at("message");
    const auto kind=str(m,"kind");
    const bool file=kind=="image" || kind=="file" || kind=="video" || kind=="voice";
    if (file && (!chatFile(m.at("attachment")) || str(m["attachment"],"kind")!=kind))
        return failure("invalid_attachment");
    if (action=="start") {
        const auto to=str(m,"receiver"),group=str(m,"group_id"),content=str(m,"content");
        if (!key(str(m,"operation")) || to.empty()==group.empty() || !key(to.empty()?group:to) ||
            maiim_resolve_route(to.empty()?"group":"direct","maiim",kind.c_str(),0)!=MaiIMNative ||
            content.size()>10000 || (!file && content.empty()) || content.find('\0')!=std::string::npos)
            return failure("invalid_message");
        J request={{"receiver",to},{"group_id",group},{"kind",kind},{"operation",m["operation"]},{"content",content}};
        if (m.contains("quote")) {
            const auto& q=m["quote"];
            if (kind!="text" || !q.is_object() || q.size()!=4 || !q.at("messageID").is_string() ||
                !key(str(q,"senderID")) || str(q,"digest").empty() || !key(str(q,"kind"))) return failure("invalid_quote");
            request["quote"]=q;
        }
        if (file) {
            request["attachment"]=m["attachment"];
            request["caption_above"]=m.value("caption_above",false);
        }
        return {{"action",file?"upload":"send"},{"body",request}};
    }
    const auto& reply=step.at("reply");
    if (action=="send" || (action=="upload" && reply.contains("accepted_id"))) {
        const auto id=str(reply,action=="send"?"id":"accepted_id");
        if ((action=="send" && !reply.value("ok",false)) || !key(id) ||
            !reply.at("created").is_number_integer() || reply["created"]<=0 || reply["created"]>253402300799999LL)
            return failure("outcome_unknown");
        return {{"action","accepted"},{"id",id},{"created",reply["created"]}};
    }
    const bool put=action=="upload";
    if (!file || (!put && action!="download")) return failure("invalid_operation");
    const auto id=str(put?reply:m,"file_id");
    static const std::regex object("[a-f0-9-]{36}");
    if (!std::regex_match(id,object)) return failure("invalid_attachment");
    m["file_id"]=id;
    if (put && reply.value("uploaded",false)) return {{"action","send"},{"body",m}};
    const auto url=str(reply,put?"upload_url":"read_url");
    // Match the Studio transfer adapter's explicit loopback mode. Only the
    // calling host supplies this option, never the message or HTTP response.
    int port = 0;
    if (const auto local = step.find("loopback_port"); local != step.end()) {
        if (!local->is_number_unsigned() || *local < 1 || *local > 65535) return failure("invalid_url");
        port = local->get<int>();
    }
    if (!MaiIMClient::resource(url,id,port)) return failure("invalid_url");
    const auto& info=m.at("attachment");
    const auto size=info.at("size").get<long long>();
    if (put) {
        const J expected={{"Content-Length",std::to_string(size)},{"Content-Type","application/octet-stream"},
                          {"x-oss-forbid-overwrite","true"}};
        if (reply.at("upload_headers")!=expected) return failure("invalid_headers");
    } else if (reply.at("attachment")!=info) return failure("invalid_attachment");
    return {{"action",put?"PUT":"GET"},{"url",url},{"size",size},{"sha256",info.at("sha256")},{"body",m}};
}

// Ordinary IM uses the same operation fingerprint across direct and group
// retries. The reply, content, quote and any signed media URL stay private.
void traceChat(const std::string& action,const J& message,const char* reason,
               int status=-1,long long ms=-1,const J* result=nullptr) noexcept {
    try {
        static const std::set<std::string> stages={"start","send","upload","download","PUT","GET"};
        J event={{"lane","chat"},{"op",stages.count(action)?action:"unknown"},
                 {"frame",tag(str(message,"operation"))},{"reason",reason}};
        if (message.contains("file_id")) event["file"]=tag(str(message,"file_id"));
        if (status>=0) event["status"]=status;
        if (ms>=0) event["ms"]=ms;
        if (result && result->contains("action")) {
            event["next"]=str(*result,"action");
            if (event["next"]=="accepted") event["receipt"]=tag(str(*result,"id"));
        }
        MaiIM::Diagnostics::record(std::move(event),std::string_view(reason)!="ok");
    } catch (...) {}
}
J stepOrError(const J& step) {
    J result;
    try { result=chatStep(step); } catch (...) { result=failure("invalid_response"); }
    try {
        traceChat(str(step,"action"),step.at("message"),
                  result.contains("error")?str(result,"error").c_str():"ok",-1,-1,&result);
    } catch (...) {}
    return result;
}

// One callback per stage, including the case where a late uploader completion
// arrives after an error. Never submit the same object twice.
template<class F> auto onceChat(F fn) {
    return [guard=std::make_shared<std::atomic<bool>>(false),fn=std::move(fn)](auto&&... args) {
        if (!guard->exchange(true)) fn(std::forward<decltype(args)>(args)...);
    };
}
void dispatchChat(MaiIM::ChatPost post,MaiIM::ChatTransfer transfer,const std::string& path,
                  J step,MaiIM::SendCallback done) {
    using Error=MaiIM::SendError;
    const auto action=str(step,"action");
    if (action=="accepted") return done.OnSuccess({str(step,"id"),step.at("created").get<std::int64_t>()});
    if (action=="PUT") {
        if (done.OnProgress) done.OnProgress(0);
        return transfer("PUT",str(step,"url"),path,step.at("size"),str(step,"sha256"),
            onceChat([=](bool ok){
                if (!ok) {
                    traceChat("PUT",step.at("body"),"upload_failed");
                    return done.OnError(Error::Unavailable,"upload_failed");
                }
                if (done.OnProgress) done.OnProgress(100);
                dispatchChat(post,transfer,path,{{"action","send"},{"body",step["body"]}},done);
            }));
    }
    if (action!="upload" && action!="send") return done.OnError(Error::InvalidArgument,"invalid_message");
    if (action=="upload" && !transfer) return done.OnError(Error::Unsupported,"unsupported");
    const auto started=Clock::now();
    post(action,step.at("body").dump(),onceChat([=](int status,const std::string& json) {
        traceChat(action,step.at("body"),status==200?"ok":
            status>=400 && status<500 && status!=408?"rejected":
            action=="send"?"outcome_unknown":"upload_failed",status,MaiIM::Diagnostics::elapsed(started));
        if (status>=400 && status<500 && status!=408) return done.OnError(Error::Rejected,"message_rejected");
        const auto reply=J::parse(json,nullptr,false);
        const auto next=stepOrError({{"action",action},{"message",step["body"]},{"reply",reply}});
        if (status!=200 || !next.contains("action")) {
            if (action=="send") return done.OnError(Error::OutcomeUnknown,"outcome_unknown");
            return done.OnError(Error::Unavailable,"upload_failed");
        }
        dispatchChat(post,transfer,path,next,done);
    }));
}
}

extern "C" char* maiim_chat_step(const char* request) {
    try { return request ? copyString(stepOrError(J::parse(request)).dump()) : nullptr; }
    catch (...) { return nullptr; }
}

MaiIM::MessageManager::Transport MaiIM::ChatTransport(ChatPost post) {
    return ChatTransport(std::move(post),{});
}
MaiIM::MessageManager::Transport MaiIM::ChatTransport(ChatPost post,ChatTransfer transfer) {
    if (!post) return {};
    return [post=std::move(post),transfer=std::move(transfer)](const OutgoingMessage& item, SendCallback done) {
        const auto& m=item.message;
        const char* kind=m.kind==MessageKind::Text?"text":m.kind==MessageKind::Custom?"custom":
            m.kind==MessageKind::Sound?"voice":m.kind==MessageKind::Video?"video":m.kind==MessageKind::Image?"image":"file";
        J message={{"operation",m.clientID},{"receiver",item.receiver},{"group_id",item.groupID},{"kind",kind},
                   {"content",m.kind==MessageKind::Custom?m.data:m.text}};
        if (m.quote) message["quote"]={{"messageID",m.quote->messageID},{"senderID",m.quote->senderID},
            {"digest",m.quote->digest},{"kind",m.quote->kind}};
        if (!m.path.empty()) {
            if (!transfer || !m.cloudCustomData.empty())
                return done.OnError(SendError::Unsupported,"unsupported");
            const auto name=m.fileName.empty()?m.path.substr(m.path.find_last_of("/\\")+1):m.fileName;
            J info={{"kind",kind},{"name",name},{"size",m.sizeBytes},{"sha256",m.sha256}};
            if (m.kind==MessageKind::Video || m.kind==MessageKind::Sound) info["duration"]=m.duration;
            message["attachment"]=info;
            message["caption_above"]=m.captionAbove;
        }
        // Reject invalid UTF-8 without silently changing the user's bytes.
        try { (void)message.dump(); }
        catch (const J::exception&) { return done.OnError(SendError::InvalidArgument,"invalid_message"); }
        dispatchChat(post,transfer,m.path,stepOrError({{"action","start"},{"message",message}}),done);
    };
}

void MaiIM::DownloadFile(ChatPost post,ChatTransfer transfer,const std::string& json,
                         const std::string& path,std::function<void(bool)> done) {
    const auto message=J::parse(json,nullptr,false);
    if (!post || !transfer || !key(str(message,"file_id")) || path.empty()) return done(false);
    const auto started=Clock::now();
    post("download",J{{"file_id",message["file_id"]}}.dump(),onceChat([=](int status,const std::string& data) {
        traceChat("download",message,status==200?"ok":"download_failed",status,MaiIM::Diagnostics::elapsed(started));
        const auto step=stepOrError({{"action","download"},{"message",message},{"reply",J::parse(data,nullptr,false)}});
        if (status!=200 || str(step,"action")!="GET") return done(false);
        transfer("GET",str(step,"url"),path,step.at("size"),str(step,"sha256"),onceChat([=](bool ok) {
            traceChat("GET",message,ok?"ok":"download_failed");
            done(ok);
        }));
    }));
}

namespace {
using namespace MaiIM;

// Invoke application callbacks outside the decoding try block. An exception
// in a receiver must never produce a spurious second terminal event.
template<class T,class Decoder>
void queryChat(const ChatPost& post, const std::string& action, const J& body,
               ValueCallback<T> callback, Decoder decode) {
    if (!post) {
        if (callback.OnError) callback.OnError(SendError::Unsupported,"unsupported");
        return;
    }
    std::string encoded;
    try { encoded=body.dump(); }
    catch (const J::exception&) {
        if (callback.OnError) callback.OnError(SendError::InvalidArgument,"invalid_request");
        return;
    }
    post(action,std::move(encoded),onceChat([=](int status,const std::string& data) {
        std::optional<T> value;
        if (status==200) {
            try {value=decode(J::parse(data));} catch (const std::exception&) {}
        }
        if (value) {
            if (callback.OnSuccess) callback.OnSuccess(*value);
        } else if (callback.OnError) {
            auto error=status==400?SendError::InvalidArgument:status==403?SendError::Rejected:SendError::Unavailable;
            callback.OnError(error,status==200?"invalid_response":"query_failed");
        }
    }));
}
ReceivedMessage decodeChatMessage(const J& row) {
    ReceivedMessage item;
    item.messageID=row.at("id");
    item.sender=row.at("sender");
    item.receiver=row.at("receiver");
    item.groupID=row.at("group_id");
    item.timestampMillis=row.at("created");
    item.recalled=row.value("recalled",false);
    item.muted=row.value("muted",false);
    if (item.recalled && (str(row,"kind")!="text" || row.contains("attachment") || row.contains("quote")))
        throw std::invalid_argument("invalid_recall");
    if (!key(item.messageID) || !key(item.sender) || item.receiver.empty()==item.groupID.empty() ||
        item.timestampMillis<=0) throw std::invalid_argument("invalid_address");
    auto& draft=item.content;
    draft.clientID=row.at("operation");
    const auto kind=str(row,"kind");
    if (kind=="custom") {
        draft.kind=MessageKind::Custom;
        draft.data=row.at("content");
    } else {
        draft.text=row.at("content");
        if (kind!="text") {
            const auto& info=row.at("attachment");
            if (!chatFile(info) || str(info,"kind")!=kind) throw std::invalid_argument("invalid_attachment");
            draft.kind=kind=="image"?MessageKind::Image:kind=="voice"?MessageKind::Sound:
                kind=="video"?MessageKind::Video:MessageKind::File;
            draft.fileName=info.at("name");
            draft.sizeBytes=info.at("size");
            draft.sha256=info.at("sha256");
            draft.duration=info.value("duration",0);
            draft.captionAbove=row.at("caption_above");
            item.fileID=row.at("file_id");
            if (!key(item.fileID)) throw std::invalid_argument("invalid_file");
            item.fileEnvelope=J{{"kind",kind},{"file_id",item.fileID},{"attachment",info}}.dump();
        }
        if (row.contains("quote")) {
            const auto& q=row.at("quote");
            draft.quote=Quote{str(q,"messageID"),str(q,"senderID"),str(q,"digest"),str(q,"kind")};
        }
    }
    return item;
}
template<class T,class Decoder>
Page<T> decodeChatPage(const J& reply,const char* name,Decoder decode) {
    const auto& rows=reply.at(name);
    if (!rows.is_array() || rows.size()>100) throw std::invalid_argument("invalid_page");
    Page<T> page;
    page.isFinished=!reply.at("more").get<bool>();
    if (!page.isFinished) {
        page.nextCursor=reply.at("next_cursor");
        if (!key(page.nextCursor)) throw std::invalid_argument("invalid_cursor");
    }
    for (const auto& row:rows) page.items.push_back(decode(row));
    return page;
}
}

void MaiIM::MessageManager::GetHistoryMessageList(const HistoryOption& option,
                                                ValueCallback<Page<ReceivedMessage>> cb) const {
    J body={{"receiver",option.userID},{"group_id",option.groupID},{"count",option.count}};
    if (!option.before.empty()) body["before"]=option.before;
    queryChat(queries_,"history",body,cb,[](const J& reply) {
        return decodeChatPage<ReceivedMessage>(reply,"messages",decodeChatMessage);
    });
}
void MaiIM::MessageManager::FindMessages(const std::vector<std::string>& ids,
                                        ValueCallback<std::vector<ReceivedMessage>> cb) const {
    if (ids.empty() || ids.size()>100 || std::any_of(ids.begin(),ids.end(),[](const auto& id){return !key(id);})) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_ids");
        return;
    }
    queryChat(queries_,"find-messages",{{"ids",ids}},cb,[ids](const J& reply){
        const auto& rows=reply.at("messages");
        if (!rows.is_array() || rows.size()>ids.size()) throw std::invalid_argument("invalid_messages");
        std::vector<ReceivedMessage> result;
        auto next=ids.begin();
        for (const auto& row:rows) {
            auto message=decodeChatMessage(row);
            // Missing or no longer visible messages can be skipped.
            next=std::find(next,ids.end(),message.messageID);
            if (next==ids.end()) throw std::invalid_argument("unrequested_message");
            ++next;
            result.push_back(std::move(message));
        }
        return result;
    });
}
void MaiIM::MessageManager::SendMessageReadReceipts(const std::string& receiver,const std::string& group,
                                                   const std::string& through,ValueCallback<bool> cb) const {
    queryChat(queries_,"mark-read",{{"receiver",receiver},{"group_id",group},{"through",through}},cb,
        [](const J& reply) {
            if (reply.at("ok")!=true) throw std::invalid_argument("read_failed");
            return true;
        });
}
void MaiIM::MessageManager::GetMessageReadReceipts(const std::vector<std::string>& ids,
                                                   ValueCallback<std::vector<MessageReadReceipt>> cb) const {
    queryChat(queries_,"receipts",{{"ids",ids}},cb,[ids](const J& reply) {
        const auto& rows=reply.at("receipts");
        if (!rows.is_array() || rows.size()!=ids.size()) throw std::invalid_argument("invalid_receipts");
        std::vector<MessageReadReceipt> receipts;
        for (const auto& row:rows) {
            if (str(row,"id")!=ids[receipts.size()] || !row.at("read_count").is_number_unsigned())
                throw std::invalid_argument("invalid_receipt");
            receipts.push_back({str(row,"id"),row.at("read_count").get<std::uint64_t>(),
                row.at("read_at").is_null()?0:row.at("read_at").get<std::int64_t>()});
        }
        return receipts;
    });
}
void MaiIM::MessageManager::GetGroupMessageReaders(const std::string& id,ValueCallback<IM::GroupMessageReaders> cb) const {
    queryChat(queries_,"group-readers",{{"id",id}},cb,[id](const J& reply){
        if (str(reply,"id")!=id || !reply.at("read").is_array() || !reply.at("unread").is_array() ||
            reply.at("read").size()+reply.at("unread").size()>255) throw std::invalid_argument("invalid_readers");
        IM::GroupMessageReaders result{reply.at("read"),reply.at("unread")};
        std::set<std::string> seen;
        for (const auto* list:{&result.read,&result.unread})
            for (const auto& peer:*list)
                if (!key(peer) || !seen.insert(peer).second) throw std::invalid_argument("invalid_reader");
        return result;
    });
}
void MaiIM::ConversationManager::GetConversationList(const std::string& cursor,std::uint32_t count,
                                                       ValueCallback<Page<Conversation>> cb) const {
    J body={{"count",count}};
    if (!cursor.empty()) body["before"]=cursor;
    queryChat(post_,"conversations",body,cb,[](const J& reply) {
        return decodeChatPage<Conversation>(reply,"conversations",[](const J& row) {
            return Conversation{str(row,"room"),decodeChatMessage(row.at("last")),row.at("unread").get<std::uint64_t>(),
                                row.value("pinned",false),row.value("muted",false)};
        });
    });
}
void MaiIM::ConversationManager::GetTotalUnreadMessageCount(ValueCallback<std::uint64_t> cb) const {
    queryChat(post_,"unread",J::object(),cb,[](const J& reply){
        if (!reply.at("unread").is_number_unsigned()) throw std::invalid_argument("invalid_unread");
        return reply.at("unread").get<std::uint64_t>();
    });
}

namespace {
MaiIM::GroupInfo chatGroup(const J& group) {
    const auto id=str(group,"group_id"),name=str(group,"name");
    if (!key(id) || name.empty() || !group.at("member_count").is_number_unsigned() ||
        group["member_count"]<1 || group["member_count"]>256) throw std::invalid_argument("invalid_group");
    return {id,name,group["member_count"].get<std::uint32_t>()};
}
}
void MaiIM::GroupManager::GetJoinedGroupList(ValueCallback<std::vector<GroupInfo>> cb) const {
    queryChat(post_,"groups",J::object(),cb,[](const J& body) {
        if (!body.at("groups").is_array()) throw std::invalid_argument("invalid_group_list");
        std::vector<GroupInfo> result;
        for (const auto& group:body.at("groups")) result.push_back(chatGroup(group));
        return result;
    });
}
void MaiIM::GroupManager::CreateGroup(const std::string& name,const std::vector<std::string>& members,
                                     const std::string& operation,ValueCallback<GroupInfo> cb) const {
    queryChat(post_,"create-group",{{"name",name},{"members",members},{"operation",operation}},cb,chatGroup);
}

void MaiIM::GroupManager::GetGroupMemberList(const std::string& id,ValueCallback<std::vector<std::string>> cb) const {
    queryChat(post_,"group-members",{{"group_id",id}},cb,[id](const J& reply) {
        const auto& rows=reply.at("members");
        if (str(reply,"group_id")!=id || !rows.is_array() || rows.empty() || rows.size()>256)
            throw std::invalid_argument("invalid_roster");
        auto result=rows.get<std::vector<std::string>>();
        std::set<std::string> seen;
        for (const auto& member:result)
            if (!key(member) || !seen.insert(member).second) throw std::invalid_argument("invalid_member");
        return result;
    });
}
namespace {
bool mutationConfirmed(const J& reply) {
    if (reply.at("ok")!=true) throw std::invalid_argument("update_failed");
    return true;
}
}
void MaiIM::GroupManager::KickGroupMember(const std::string& id,const std::string& member,ValueCallback<bool> cb) const {
    queryChat(post_,"remove-member",{{"group_id",id},{"member",member}},cb,mutationConfirmed);
}
void MaiIM::GroupManager::QuitGroup(const std::string& id,ValueCallback<bool> cb) const {
    queryChat(post_,"leave-group",{{"group_id",id}},cb,mutationConfirmed);
}
void MaiIM::MessageManager::ClearHistory(const std::string& peer,const std::string& group,
                                        const std::string& operation,ValueCallback<bool> cb) const {
    if (peer.empty()==group.empty() || !key(peer.empty()?group:peer) || !key(operation)) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_scope");
        return;
    }
    queryChat(queries_,"clear-history",{{"receiver",peer},{"group_id",group},{"operation",operation}},cb,mutationConfirmed);
}
void MaiIM::ChatClient::Poll(const std::string& owner,const std::string& after,
                             ValueCallback<Page<Delivery>> cb) const {
    if (!key(owner) || (!after.empty() && !key(after))) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_mailbox");
        return;
    }
    J request=J::object();
    if (!after.empty()) request["after"]=after;
    queryChat(post_,"poll",request,cb,[owner,after](const J& reply) {
        const auto& rows=reply.at("messages");
        if (!rows.is_array() || rows.size()>32) throw std::invalid_argument("invalid_inbox");
        std::set<std::string> tickets;
        auto page=decodeChatPage<Delivery>(reply,"messages",[&](const J& row){
            Delivery item;
            item.ticket=str(row,"delivery_id");
            item.message=decodeChatMessage(row);
            const auto& m=item.message;
            const auto& draft=m.content;
            if (!key(item.ticket) || !tickets.insert(item.ticket).second || (m.sender==owner && !m.recalled) ||
                m.messageID.rfind("mi_",0)!=0 || (!m.receiver.empty() && m.receiver!=owner && !(m.recalled && m.sender==owner)) ||
                (!m.groupID.empty() && (!key(m.groupID) || draft.kind==MessageKind::Custom)) ||
                !key(draft.clientID) || str(row,"content").size()>10000)
                throw std::invalid_argument("invalid_delivery");
            if (draft.kind!=MessageKind::Text && draft.kind!=MessageKind::Custom) {
                if (!key(m.fileID)) throw std::invalid_argument("invalid_file");
                item.media=m.fileEnvelope;
            } else if (row.contains("attachment") || str(row,"content").empty()) {
                throw std::invalid_argument("invalid_content");
            }
            return item;
        });
        if (!page.isFinished && page.nextCursor==after) throw std::invalid_argument("stalled_cursor");
        return page;
    });
}
void MaiIM::ChatClient::SettleDelivery(const std::string& ticket,bool stored,ValueCallback<bool> cb) const {
    if (!key(ticket)) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_ticket");
        return;
    }
    queryChat(post_,stored?"ack":"defer",{{"ids",J::array({ticket})}},cb,mutationConfirmed);
}
void MaiIM::FriendshipManager::SetBlocked(const std::string& peer,bool blocked,ValueCallback<bool> cb) const {
    queryChat(chat_,blocked?"block":"unblock",{{"peer",peer}},cb,mutationConfirmed);
}
void MaiIM::FriendshipManager::GetBlackList(ValueCallback<std::vector<std::string>> cb) const {
    queryChat(chat_,"blocked",J::object(),cb,[](const J& reply){
        const auto users=reply.at("users").get<std::vector<std::string>>();
        for (const auto& id:users) if (!key(id)) throw std::invalid_argument("invalid_user");
        return users;
    });
}
void MaiIM::FriendshipManager::GetUserStatus(const std::vector<std::string>& ids,
                                           ValueCallback<std::vector<IM::UserStatus>> cb) const {
    if (ids.size()>100 || std::any_of(ids.begin(),ids.end(),[](const auto& id){return !key(id);})) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_users");
        return;
    }
    queryChat(chat_,"user-status",{{"users",ids}},cb,[ids](const J& reply){
        const auto& values=reply.at("status");
        if (!values.is_object()) throw std::invalid_argument("invalid_status");
        std::vector<IM::UserStatus> result;
        for (const auto& id:ids) {
            if (!values.contains(id)) continue;
            const auto state=str(values,id.c_str());
            if (state!="online" && state!="offline") throw std::invalid_argument("invalid_status");
            result.push_back({id,state=="online"});
        }
        return result;
    });
}

namespace {
// Use the same one-shot reply handling as ordinary IM. The account service
// returns 201 for a newly issued application and 200 for a replay.
ChatPost friendsAPI(AccountRequest request,const std::string& method) {
    if (!request) return {};
    return [request,method](std::string suffix,std::string body,ChatReply done) {
        request(method,"/v1/friends"+suffix,method=="GET" ? std::string() : body,
            [done](int status,std::string data) { done(status==201?200:status,std::move(data)); });
    };
}
bool requestIDValid(const std::string& id) {
    static const std::regex uuid("[a-f0-9]{8}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{4}-[a-f0-9]{12}");
    return std::regex_match(id,uuid);
}
IM::FriendInfo friendRow(const J& row) {
    IM::FriendInfo person{str(row,"account_id"),str(row,"im_user_id"),str(row,"nickname")};
    if (!key(person.userID) || person.accountID.empty()) throw std::invalid_argument("invalid_friend");
    if (person.displayName.empty()) person.displayName=person.accountID;
    return person;
}
}
void MaiIM::FriendshipManager::GetFriendList(ValueCallback<List> cb) const {
    queryChat(friendsAPI(request_,"GET"),"",J::object(),cb,[](const J& reply){
        if (!reply.at("friends").is_array()) throw std::invalid_argument("invalid_friends");
        List people;
        for (const auto& row:reply.at("friends")) people.push_back(friendRow(row));
        return people;
    });
}
void MaiIM::FriendshipManager::AddFriend(const std::string& account,ValueCallback<bool> cb) const {
    queryChat(friendsAPI(request_,"POST"),"/requests",{{"account",account}},cb,[](const J& reply){
        if (str(reply,"status")!="pending" || !requestIDValid(str(reply,"request_id")))
            throw std::invalid_argument("invalid_application");
        return true;
    });
}
void MaiIM::FriendshipManager::DeleteFriend(const std::string& account,ValueCallback<bool> cb) const {
    queryChat(friendsAPI(request_,"POST"),"/remove",{{"account",account}},cb,[](const J& reply){
        if (reply.at("deleted")!=true) throw std::invalid_argument("not_removed");
        return true;
    });
}
void MaiIM::FriendshipManager::GetFriendApplicationList(ValueCallback<std::vector<IM::FriendApplication>> cb) const {
    queryChat(friendsAPI(request_,"GET"),"/requests",J::object(),cb,[](const J& reply){
        if (!reply.at("incoming").is_array()) throw std::invalid_argument("invalid_requests");
        std::vector<IM::FriendApplication> requests;
        for (const auto& row:reply.at("incoming")) {
            const auto person=friendRow(row);
            const auto id=str(row,"id");
            if (!requestIDValid(id)) throw std::invalid_argument("invalid_id");
            requests.push_back({person.userID,person.displayName,{},{},id});
        }
        return requests;
    });
}
void MaiIM::FriendshipManager::DecideApplication(const std::string& id,bool accept,ValueCallback<bool> cb) const {
    if (!requestIDValid(id)) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_request_id");
        return;
    }
    queryChat(friendsAPI(request_,"POST"),"/requests/"+id+(accept?"/accept":"/reject"),J::object(),cb,
        [accept](const J& reply){
            if (str(reply,"status")!=(accept?"accepted":"rejected")) throw std::invalid_argument("invalid_decision");
            return true;
        });
}

// The account transport authenticates each request. Refuse a renewed login
// for a different account rather than adopting it in the existing inbox.
void MaiIM::ChatClient::Connect(const std::string& owner,ValueCallback<bool> cb) const {
    queryChat(post_,"connect",J::object(),cb,[owner](const J& response){
        if (!key(owner) || str(response,"user_id")!=owner) throw std::invalid_argument("wrong_login");
        return mutationConfirmed(response);
    });
}
void MaiIM::ChatClient::Disconnect(ValueCallback<bool> cb) const {
    queryChat(post_,"disconnect",J::object(),cb,mutationConfirmed);
}
void MaiIM::FriendshipManager::SetSelfAvatar(const std::string& url,ValueCallback<bool> cb) const {
    queryChat(chat_,"set-avatar",{{"avatar_url",url}},cb,mutationConfirmed);
}
void MaiIM::FriendshipManager::WatchProfiles(const std::vector<std::string>& users,const std::string& cursor,
                                            ValueCallback<ProfilePage> cb) const {
    // A cursor is a snapshot of this subscription, never a login token.
    queryChat(chat_,"watch",{{"users",users},{"after",cursor},{"wait_ms",cursor.empty()?0:8000}},cb,
        [users](const J& data) {
            ProfilePage page;
            page.cursor=str(data,"cursor");
            const auto& statuses=data.at("status");
            const auto& profiles=data.at("profiles");
            if (!key(page.cursor) || !statuses.is_object() || !profiles.is_object())
                throw std::invalid_argument("invalid_snapshot");
            for (const auto& id:users) {
                if (!statuses.contains(id)) continue;
                const auto state=str(statuses,id.c_str());
                const auto url=profiles.at(id).get<std::string>();
                if ((state!="online" && state!="offline") || (!url.empty() && url.rfind("https://ichat.life/maichat/avatars/",0)!=0))
                    throw std::invalid_argument("invalid_profile");
                page.profiles.push_back({id,url,state=="online"});
            }
            return page;
        });
}
void MaiIM::GroupManager::InviteGroupMember(const std::string& group,const std::vector<std::string>& members,
                                           ValueCallback<bool> cb) const {
    queryChat(post_,"invite-members",{{"group_id",group},{"members",members}},cb,mutationConfirmed);
}
void MaiIM::GroupManager::MuteGroupMember(const std::string& group,const std::string& peer,std::uint32_t seconds,
                                         ValueCallback<bool> cb) const {
    queryChat(post_,"mute-member",{{"group_id",group},{"member",peer},{"seconds",seconds}},cb,mutationConfirmed);
}
void MaiIM::GroupManager::DismissGroup(const std::string& group,ValueCallback<bool> cb) const {
    queryChat(post_,"dismiss-group",{{"group_id",group}},cb,mutationConfirmed);
}
void MaiIM::MessageManager::RevokeMessage(const std::string& id,ValueCallback<bool> cb) const {
    queryChat(queries_,"recall",{{"id",id}},cb,mutationConfirmed);
}
void MaiIM::ConversationManager::SetPreferences(const std::string& peer,const std::string& group,
                                               std::optional<bool> pinned,std::optional<bool> muted,ValueCallback<bool> cb) const {
    if (peer.empty()==group.empty() || (!pinned && !muted)) {
        if (cb.OnError) cb.OnError(SendError::InvalidArgument,"invalid_settings");
        return;
    }
    J body={{"receiver",peer},{"group_id",group}};
    if (pinned) body["pinned"]=*pinned;
    if (muted) body["muted"]=*muted;
    queryChat(post_,"set-preferences",body,cb,mutationConfirmed);
}
void MaiIM::ConversationManager::GetPreferences(ValueCallback<std::vector<RoomPreference>> cb) const {
    queryChat(post_,"preferences",J::object(),cb,[](const J& reply){
        if (!reply.at("rooms").is_array()) throw std::invalid_argument("invalid_rooms");
        std::vector<RoomPreference> rooms;
        for (const auto& row:reply.at("rooms")) rooms.push_back({row.at("room"),row.at("pinned"),row.at("muted")});
        return rooms;
    });
}
