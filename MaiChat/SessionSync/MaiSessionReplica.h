// Shared delivery adapter. All state and disk I/O belong to the socket worker.
// Only opted-in native rooms use revisions. Friend and connector traffic passes through.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include "../../MaiAgent/third_party/sqlite/sqlite3.h"
#include <openssl/sha.h>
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
    struct Read {
        std::string room, epoch, before, after;
        bool live;
    };
    std::map<std::string, Read> reads;
    std::map<std::string, Json> presences;
    std::set<std::string> beats;
    Rows directory;
    Json fragments = Json::array(), lastPresence, grant;
    std::string revision, login, watch, watchedEpoch, cachePath, origin;
    bool active = false;
    unsigned long long serial = 0;
    sqlite3* db = nullptr;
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
    // Scope disk reads to the authenticated login, origin and room incarnation.
    // No keys, account credentials or pending commands enter the page store.
    std::string cacheKey(const std::string& room, const std::string& epoch) const {
        const auto value = Json::array({origin,login,room,epoch}).dump();
        unsigned char digest[SHA256_DIGEST_LENGTH];
        SHA256(reinterpret_cast<const unsigned char*>(value.data()), value.size(), digest);
        return {reinterpret_cast<const char*>(digest), sizeof(digest)};
    }
    void openCache() {
        if (db) return;
        if (sqlite3_open(cachePath.empty() ? ":memory:" : cachePath.c_str(), &db) != SQLITE_OK ||
            sqlite3_exec(db, "PRAGMA secure_delete=ON; CREATE TABLE IF NOT EXISTS recent(k BLOB PRIMARY KEY, page TEXT, used INTEGER)",
                         nullptr,nullptr,nullptr) != SQLITE_OK) {
            sqlite3_close(db);
            db = nullptr;
        }
    }
    Json cached(const std::string& room, const std::string& epoch) {
        openCache();
        const auto key = cacheKey(room,epoch);
        sqlite3_stmt* stmt = nullptr;
        Json page;
        if (db && sqlite3_prepare_v2(db,"SELECT page FROM recent WHERE k=?",-1,&stmt,nullptr)==SQLITE_OK) {
            sqlite3_bind_blob(stmt,1,key.data(),int(key.size()),SQLITE_TRANSIENT);
            if (sqlite3_step(stmt)==SQLITE_ROW) {
                const auto* bytes = sqlite3_column_text(stmt,0);
                if (bytes) page = Json::parse(bytes,bytes+sqlite3_column_bytes(stmt,0),nullptr,false);
            }
        }
        sqlite3_finalize(stmt);
        if (!page.is_object() || field(page,"session_epoch")!=epoch || !page["messages"].is_array() ||
            page["messages"].size()>8 || field(page,"change_seq").empty()) return nullptr;
        return page;
    }
    void store(const std::string& room,const std::string& epoch,const Json& page) {
        openCache();
        if (!db) return;
        const auto key = cacheKey(room,epoch);
        sqlite3_stmt* stmt = nullptr;
        const char* sql = page.is_null() ? "DELETE FROM recent WHERE k=?" :
            "INSERT OR REPLACE INTO recent VALUES(?,?,strftime('%s','now'))";
        if (sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr)==SQLITE_OK) {
            sqlite3_bind_blob(stmt,1,key.data(),int(key.size()),SQLITE_TRANSIENT);
            if (!page.is_null()) {
                const auto data = page.dump();
                sqlite3_bind_text(stmt,2,data.data(),int(data.size()),SQLITE_TRANSIENT);
            }
            sqlite3_step(stmt);
        }
        sqlite3_finalize(stmt);
        // One atomic row holds both the complete recent window and its cursor.
        sqlite3_exec(db,"DELETE FROM recent WHERE rowid IN (SELECT rowid FROM recent "
                        "ORDER BY used DESC,rowid DESC LIMIT -1 OFFSET 64)",nullptr,nullptr,nullptr);
    }
    void respond(const std::string& id,const Json& body,int status=200) {
        deliver(Json{{"type","response"},{"id",id},{"status",status},{"body",body}}.dump());
    }
    void sync(const std::string& room, std::string id, const std::string& before, bool live) {
        const auto& row = directory.at(room);
        const auto epoch = field(row,"session_epoch");
        Json query{{"owner_slot",row.at("device_slot")},{"session_id",row.at("id")},
                   {"owner_login",row.at("login_session_id")},{"session_epoch",epoch},{"limit",8}};
        std::string after;
        if (before.empty()) {
            const auto page = cached(room,epoch);
            after = field(page,"change_seq");
            if (!live && !after.empty()) {
                respond(id,page);
                live = true;
            }
            if (!after.empty() && after == field(row,"change_seq")) return;
            if (!after.empty()) query["after"]=after;
        } else query["before"]=before;
        if (live) {
            for (const auto& entry : reads)
                if (entry.second.room==room && entry.second.epoch==epoch && entry.second.before.empty()) return;
            id = "maiim_" + std::to_string(++serial);
        }
        reads[id] = {room,epoch,before,after,live};
        send(Json{{"op","room.sync"},{"id",id},{"body",query}}.dump());
    }
    void reconcile() {
        if (!watch.empty() && directory.count(watch) && field(directory.at(watch),"session_epoch")==watchedEpoch)
            sync(watch,"","",true);
    }
    void apply(const std::string& id, const Read& read, const Json& frame) {
        const auto& room = read.room;
        if (!directory.count(room) || field(directory.at(room),"session_epoch")!=read.epoch) {
            if (!read.live) respond(id,{{"error","Session replaced"}},409);
            return;
        }
        if (frame.value("status",0)!=200) {
            if (!read.live) deliver(frame.dump());
            return;
        }
        Json page = frame.at("body");
        const auto mode = field(page,"mode");
        if (field(page,"session_epoch")!=read.epoch) return;
        Json prior = cached(room,read.epoch);
        const auto high = field(page,"change_seq");
        const auto previous = field(prior,"change_seq");
        const bool behind = previous.size()>high.size() || (previous.size()==high.size() && previous>high);
        if (!read.before.empty()) {
            // Do not merge an older snapshot after an edit/deletion. Let the
            // viewer retry before the same anchor with the current projection.
            if (behind) respond(id,{{"error","History changed; retry this page"}},409);
            else respond(id,page);
            return;
        }
        if (mode=="unchanged") return;
        // The primary may legitimately roll back after restoring a backup.
        // Only an explicit reset bound to this cursor can move it backwards.
        if (behind && !(mode=="reset" && read.after==previous)) {
            if (!read.live) respond(id,prior);
            return;
        }
        Json update = page;
        if (mode=="delta") {
            if (previous.empty() || previous!=read.after || previous!=field(page,"after")) {
                reconcile();
                return;
            }
            Rows rows;
            for (const auto& item : prior.at("messages")) rows[field(item,"id")]=item;
            for (const auto& item : page.at("messages")) rows[field(item,"id")]=item;
            for (const auto& removed : page.at("deleted")) rows.erase(removed.get<std::string>());
            page["messages"]=Json::array();
            for (auto it=rows.rbegin(); it!=rows.rend() && page["messages"].size()<8; ++it)
                page["messages"].push_back(it->second);
            page.erase("after");
            page.erase("deleted");
            page["mode"]="page";
            const bool more = rows.size()>8 || !field(prior,"next_before").empty();
            if (more && page["messages"].size()<8) {
                // Deletion uncovered an older row outside this window.
                store(room,read.epoch,nullptr);
            } else {
                page["next_before"]=more ? field(page["messages"].back(),"id") : "";
                store(room,read.epoch,page);
            }
        } else {
            page["mode"]="page";
            store(room,read.epoch,page);
        }
        if (!read.live) respond(id,page);
        else if (watch==room && watchedEpoch==read.epoch)
            deliver(Json{{"type","room.update"},{"owner",directory.at(room)},{"body",update}}.dump());
        // A publication may have raced this read. Close the gap even if no
        // further traffic arrives. A newer page may also lead its catalog.
        const auto announced = field(directory.at(room),"change_seq");
        if (announced.size()>high.size() || (announced.size()==high.size() && announced>high) ||
            (mode=="delta" && page["messages"].size()<8 && !field(prior,"next_before").empty())) reconcile();
    }
    void catalog(const Json& frame) {
        const bool delta = field(frame,"type")=="catalog.delta";
        if (delta && field(frame,"base")!=revision) { revision.clear(); return; }
        Rows next = delta ? directory : Rows{};
        if (delta) for (const auto& key : frame.at("removed")) next.erase(key.get<std::string>());
        for (const auto& row : frame.at("sessions")) next[roomKey(row)] = row;
        for (const auto& old : directory) {
            const auto epoch = field(old.second,"session_epoch");
            if (!epoch.empty() && (!next.count(old.first) || field(next.at(old.first),"session_epoch")!=epoch))
                store(old.first,epoch,nullptr);
        }
        // On the first authenticated snapshot, drop inaccessible partitions
        // (including rooms revoked while offline). The store is capped at 64.
        if (revision.empty()) {
            openCache();
            std::set<std::string> allowed;
            for (const auto& row : next) {
                const auto epoch=field(row.second,"session_epoch");
                if (!epoch.empty()) allowed.insert(cacheKey(row.first,epoch));
            }
            sqlite3_stmt* query=nullptr;
            std::vector<sqlite3_int64> obsolete;
            if (db && sqlite3_prepare_v2(db,"SELECT rowid,k FROM recent",-1,&query,nullptr)==SQLITE_OK) {
                while (sqlite3_step(query)==SQLITE_ROW) {
                    const auto* key=static_cast<const char*>(sqlite3_column_blob(query,1));
                    if (!key || !allowed.count(std::string(key,sqlite3_column_bytes(query,1))))
                        obsolete.push_back(sqlite3_column_int64(query,0));
                }
            }
            sqlite3_finalize(query);
            for (auto row : obsolete) {
                const auto sql="DELETE FROM recent WHERE rowid="+std::to_string(row);
                sqlite3_exec(db,sql.c_str(),nullptr,nullptr,nullptr);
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
        reconcile();
    }
public:
    MaiSessionReplica(std::string url,std::string path,Sink network,Sink platform,
                      std::shared_ptr<MaiSessionWire> framing = {},
                      std::shared_ptr<MaiSessionActions> calls = std::make_shared<MaiSessionActions>())
        : cachePath(std::move(path)), origin(std::move(url)), send(std::move(network)), deliver(std::move(platform)), wire(std::move(framing)), actions(std::move(calls)) {}
    ~MaiSessionReplica() { if (db) sqlite3_close(db); }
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
        // Local visibility changes never leave the device. A late hide
        // from another panel must not unset the newly selected room.
        if (op=="local.watch") {
            const auto key=roomKey(body), epoch=field(body,"session_epoch");
            if (body.value("visible",false)) {
                if (!epoch.empty() && directory.count(key) && field(directory.at(key),"session_epoch")==epoch) {
                    watch=key;
                    watchedEpoch=epoch;
                    reconcile();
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
            if (wire) body["maiim_wire"]=1;
            if (frame.dump().size()<=96*1024) return send(frame.dump());
        }
        if (active && op=="history" && body.value("limit",0)==8) {
            const auto room = field(body,"owner_slot")+"/"+field(body,"session_id");
            const auto before = field(body,"before");
            if (before.empty()) { watch.clear(); watchedEpoch.clear(); }
            if (directory.count(room) && !field(directory.at(room),"session_epoch").empty()) {
                if (before.empty()) { watch=room; watchedEpoch=field(directory.at(room),"session_epoch"); }
                return sync(room,id,before,false);
            }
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
                    reconcile();
                    return respond(id,grant);
                }
                lastPresence=nullptr;
            } else if (reads.count(id)) {
                const auto read=reads.at(id);
                reads.erase(id);
                apply(id,read,frame);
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
