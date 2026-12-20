// Local viewing history and a bounded owner-side resend queue. Only changes
// published after a subscription enter the queue; no cloud transcript.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include "../../MaiAgent/third_party/sqlite/sqlite3.h"
#include <openssl/sha.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <string>

class MaiSessionTimeline {
    using Json = nlohmann::json;
    using Statement = std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)>;
    sqlite3* db = nullptr;
    std::string path;
    bool open() {
        if (db) return true;
        if (sqlite3_open(path.empty()?":memory:":path.c_str(),&db)==SQLITE_OK &&
            sqlite3_exec(db,"PRAGMA secure_delete=ON; CREATE TABLE IF NOT EXISTS local_messages("
                "scope BLOB NOT NULL, id TEXT NOT NULL, body TEXT NOT NULL, PRIMARY KEY(scope,id)) WITHOUT ROWID;"
                "CREATE TABLE IF NOT EXISTS local_history_sources("
                "source BLOB PRIMARY KEY,history BLOB NOT NULL) WITHOUT ROWID;"
                "CREATE TABLE IF NOT EXISTS session_follow(scope BLOB PRIMARY KEY,cursor INTEGER NOT NULL);"
                "CREATE TABLE IF NOT EXISTS session_seen(scope BLOB,id TEXT,rev INTEGER,finished INTEGER,unread INTEGER,"
                "PRIMARY KEY(scope,id)) WITHOUT ROWID;"
                "CREATE INDEX IF NOT EXISTS session_unread ON session_seen(scope,unread);"
                "CREATE TABLE IF NOT EXISTS session_outbox(seq INTEGER PRIMARY KEY AUTOINCREMENT,"
                "scope BLOB,id TEXT,body TEXT,stamp INTEGER,UNIQUE(scope,id));"
                "CREATE INDEX IF NOT EXISTS session_outbox_page ON session_outbox(scope,seq);"
                "CREATE INDEX IF NOT EXISTS session_outbox_stamp ON session_outbox(stamp);",
                nullptr,nullptr,nullptr)==SQLITE_OK) return true;
        if (db) sqlite3_close(db);
        db=nullptr;
        return false;
    }
    Statement prepare(const char* sql,const std::string& scope,const std::string& id={}) {
        sqlite3_stmt* statement=nullptr;
        if (sqlite3_prepare_v2(db,sql,-1,&statement,nullptr)!=SQLITE_OK) return {nullptr,sqlite3_finalize};
        Statement result(statement,sqlite3_finalize);
        if (sqlite3_bind_blob(statement,1,scope.data(),int(scope.size()),SQLITE_TRANSIENT)!=SQLITE_OK ||
            (sqlite3_bind_parameter_count(statement)>1 && sqlite3_bind_text(statement,2,id.data(),int(id.size()),SQLITE_TRANSIENT)!=SQLITE_OK)) result.reset();
        return result;
    }
public:
    explicit MaiSessionTimeline(std::string location):path(std::move(location)) {}
    MaiSessionTimeline(const MaiSessionTimeline&)=delete;
    MaiSessionTimeline& operator=(const MaiSessionTimeline&)=delete;
    ~MaiSessionTimeline() { if (db) sqlite3_close(db); }
    static std::string partition(const std::string& origin,const std::string& login,const Json& owner) {
        const auto identity=Json::array({origin,login,owner.at("device_slot"),owner.at("login_session_id"),
            owner.at("id"),owner.value("session_epoch",owner.value("invoke_epoch",""))}).dump();
        unsigned char hash[SHA256_DIGEST_LENGTH];
        SHA256(reinterpret_cast<const unsigned char*>(identity.data()),identity.size(),hash);
        return {reinterpret_cast<const char*>(hash),sizeof(hash)};
    }
    // Viewing history belongs to an installation pair and room. Never use
    // this key for routing, commands, unread revisions or resume cursors.
    static std::string historyPartition(const std::string& origin,const std::string& viewer,const Json& owner) {
        auto identity=Json::array({"local-history-v2",origin,viewer,owner.at("device_slot"),
                                   owner.at("device_id"),owner.at("id")}).dump();
        unsigned char hash[SHA256_DIGEST_LENGTH];
        SHA256(reinterpret_cast<const unsigned char*>(identity.data()),identity.size(),hash);
        return {reinterpret_cast<const char*>(hash),sizeof(hash)};
    }
    // Only import a previously authenticated local partition once. Existing
    // canonical rows win, and a deletion must not be undone by reopening.
    bool importHistory(const std::string& history,const std::string& source) {
        if (history==source) return true;
        if (!open() || history.size()!=SHA256_DIGEST_LENGTH || source.size()!=SHA256_DIGEST_LENGTH) return false;
        auto known=prepare("SELECT history FROM local_history_sources WHERE source=?",source);
        if (!known) return false;
        const int rc=sqlite3_step(known.get());
        if (rc==SQLITE_ROW)
            return sqlite3_column_bytes(known.get(),0)==int(history.size()) &&
                std::memcmp(sqlite3_column_blob(known.get(),0),history.data(),history.size())==0;
        if (rc!=SQLITE_DONE || sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) return false;
        auto bind=[&](const char* sql) {
            auto q=prepare(sql,source);
            return q && sqlite3_bind_blob(q.get(),2,history.data(),int(history.size()),SQLITE_TRANSIENT)==SQLITE_OK &&
                sqlite3_step(q.get())==SQLITE_DONE;
        };
        if (bind("INSERT OR IGNORE INTO local_messages(scope,id,body) SELECT ?2,id,body FROM local_messages WHERE scope=?1") &&
            bind("INSERT INTO local_history_sources(source,history) VALUES(?1,?2)") &&
            sqlite3_exec(db,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK) return true;
        sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);
        return false;
    }
    // -2 means never opened, -1 waits for the first host watermark.
    int64_t cursor(const std::string& scope) {
        if (!open()) return -2;
        auto q=prepare("SELECT cursor FROM session_follow WHERE scope=?",scope);
        return q && sqlite3_step(q.get())==SQLITE_ROW?sqlite3_column_int64(q.get(),0):-2;
    }
    int unread(const std::string& scope) {
        if (!open()) return 0;
        auto q=prepare("SELECT count(*) FROM session_seen WHERE scope=? AND unread=1",scope);
        return q && sqlite3_step(q.get())==SQLITE_ROW?sqlite3_column_int(q.get(),0):0;
    }
    bool read(const std::string& scope) {
        if (!open()) return false;
        auto add=prepare("INSERT OR IGNORE INTO session_follow VALUES(?,-1)",scope);
        auto clear=prepare("UPDATE session_seen SET unread=0 WHERE scope=? AND unread=1",scope);
        return add && sqlite3_step(add.get())==SQLITE_DONE && clear && sqlite3_step(clear.get())==SQLITE_DONE;
    }
    // Start the queue at the first follow. Seq zero is reserved for an
    // empty queue. Replace older stream revisions instead of retaining them.
    Json resumePage(const std::string& scope,const std::string& viewer,int64_t after) {
        if (!open()) return nullptr;
        auto start=prepare("INSERT OR IGNORE INTO session_follow VALUES(?,0)",scope);
        if (!start || sqlite3_step(start.get())!=SQLITE_DONE) return nullptr;
        auto head=cursor(scope);
        if (head<0) return nullptr;
        Json page={{"messages",Json::array()},{"deleted",Json::array()},
                   {"resume",{{"after",after},{"through",head},{"more",false}}}};
        // A different installation cannot rewind to before its first follow.
        const auto key=scope+"/first/"+viewer;
        auto first=prepare("INSERT OR IGNORE INTO session_follow VALUES(?,?)",key);
        if (!first || sqlite3_bind_int64(first.get(),2,head)!=SQLITE_OK ||
            sqlite3_step(first.get())!=SQLITE_DONE) return nullptr;
        const auto floor=cursor(key);
        if (floor<0) return nullptr;
        after=std::max(after,floor);
        if (after>=head) return page;
        auto q=prepare("SELECT seq,id,body FROM session_outbox WHERE scope=? AND seq>?2 "
            "AND stamp>=strftime('%s','now')-604800 ORDER BY seq LIMIT 21",scope);
        if (!q || sqlite3_bind_int64(q.get(),2,after)!=SQLITE_OK) return nullptr;
        int rc=0,count=0,bytes=0;
        while ((rc=sqlite3_step(q.get()))==SQLITE_ROW) {
            const auto n=sqlite3_column_bytes(q.get(),2);
            if (count && (count>=20 || bytes+n>88*1024)) {
                page["resume"]["more"]=true;
                break;
            }
            auto item=Json::parse(reinterpret_cast<const char*>(sqlite3_column_text(q.get(),2)),nullptr,false);
            if (item.is_discarded()) return nullptr;
            if (item.is_null()) page["deleted"].push_back(reinterpret_cast<const char*>(sqlite3_column_text(q.get(),1)));
            else page["messages"].push_back(std::move(item));
            page["resume"]["through"]=sqlite3_column_int64(q.get(),0);
            bytes+=n+128;
            ++count;
        }
        return rc==SQLITE_DONE || rc==SQLITE_ROW?page:Json(nullptr);
    }
    bool remember(const std::string& scope,Json& body) {
        const auto after=cursor(scope);
        if (after<0) return true;
        if (body["messages"].empty() && !body.contains("removed_ids")) return true;
        if (sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) return false;
        int64_t through=after;
        const auto save=[&](const std::string& id,const Json& row) {
            auto put=prepare("INSERT OR REPLACE INTO session_outbox(scope,id,body,stamp) VALUES(?,?,?,strftime('%s','now'))",scope,id);
            auto data=row.dump();
            if (!put || sqlite3_bind_text(put.get(),3,data.data(),int(data.size()),SQLITE_TRANSIENT)!=SQLITE_OK ||
                sqlite3_step(put.get())!=SQLITE_DONE) return false;
            through=sqlite3_last_insert_rowid(db);
            return true;
        };
        const auto write=[&] {
            for (const auto& row:body.at("messages")) {
                // Progress belongs to the live channel. A completed turn,
                // including a correction with the same ID, is recoverable.
                if (row.value("active",false)) continue;
                if (!save(row.at("id"),row)) return false;
            }
            if (body.contains("removed_ids")) for (const auto& id:body.at("removed_ids"))
                if (!save(id,nullptr)) return false;
            auto move=prepare("UPDATE session_follow SET cursor=?2 WHERE scope=?1",scope);
            if (!move || sqlite3_bind_int64(move.get(),2,through)!=SQLITE_OK || sqlite3_step(move.get())!=SQLITE_DONE) return false;
            // Keep the most recent 4096 changes across this installation.
            return sqlite3_exec(db,"DELETE FROM session_outbox WHERE seq <= (SELECT max(seq) FROM session_outbox)-4096"
                " OR stamp < strftime('%s','now')-604800",nullptr,nullptr,nullptr)==SQLITE_OK;
        };
        try {
            if (write() && sqlite3_exec(db,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK) {
                if (through>after) body["delivery"]={{"after",after},{"through",through}};
                return true;
            }
        } catch (...) {}
        sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);
        return false;
    }
    bool apply(const std::string& scope,Json& update,bool visible=true,bool track=false,
               const std::string& history={}) {
        const auto& messages=history.empty()?scope:history;
        if (!update.contains("messages") || !update["messages"].is_array()) return false;
        if (!update.contains("delivery") && update["messages"].empty() && (!update.contains("deleted") || update["deleted"].empty())) return true;
        if (!open() || sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) return false;
        auto write=[&] {
            const auto delivery=update.value("delivery",Json::object());
            const auto through=delivery.value("through",int64_t(0));
            // A late replay must never roll a more recent live row back.
            // Deduplicate completion and unread state in the row transaction.
            auto record=[&](const std::string& id,bool finished,bool removed) {
                if (!track) return 1;
                auto old=prepare("SELECT rev,finished,unread FROM session_seen WHERE scope=? AND id=?",scope,id);
                if (!old) return -1;
                const int rc=sqlite3_step(old.get());
                if (rc!=SQLITE_ROW && rc!=SQLITE_DONE) return -1;
                const bool known=rc==SQLITE_ROW;
                const auto previous=known?sqlite3_column_int64(old.get(),0):0;
                if (through && previous>=through) return 0;
                const bool done=known && sqlite3_column_int(old.get(),1);
                const bool pending=known && sqlite3_column_int(old.get(),2);
                auto put=prepare("INSERT OR REPLACE INTO session_seen VALUES(?,?,?,?,?)",scope,id);
                if (!put || sqlite3_bind_int64(put.get(),3,through?through:previous)!=SQLITE_OK ||
                    sqlite3_bind_int(put.get(),4,done||finished||removed)!=SQLITE_OK ||
                    sqlite3_bind_int(put.get(),5,!removed && !visible && (pending || (finished && !done)))!=SQLITE_OK ||
                    sqlite3_step(put.get())!=SQLITE_DONE) return -1;
                return 1;
            };
            Json accepted=Json::array(),deleted=Json::array();
            for (auto& item:update["messages"]) {
                if (!item.is_object() || !item.contains("id") || !item["id"].is_string()) return false;
                auto id=item.at("id").get<std::string>();
                bool finished=false;
                if (track && item.value("role","")=="assistant" && !item.value("active",false) && item.contains("parts"))
                    for (const auto& part:item["parts"]) {
                        const auto kind=part.value("kind","");
                        if ((kind=="text" && !part.value("text","").empty()) || kind=="image" || kind=="file") finished=true;
                    }
                const auto rc=record(id,finished,false);
                if (rc<0) return false;
                if (!rc) continue;
                // A late text-only snapshot must not discard an attachment
                // reference received separately for the same user message.
                if (item.value("role","")=="user") {
                    auto old=prepare("SELECT body FROM local_messages WHERE scope=? AND id=?",messages,id);
                    if (!old) return false;
                    if (sqlite3_step(old.get())==SQLITE_ROW) {
                        auto previous=Json::parse(reinterpret_cast<const char*>(sqlite3_column_text(old.get(),0)),nullptr,false);
                        if (previous.is_object()) for (const auto& part:previous["parts"]) {
                            if (!part.contains("attachment_id")) continue;
                            auto& parts=item["parts"];
                            auto found=std::find_if(parts.begin(),parts.end(),[&](const Json& value){
                                return value.value("id","")==part.value("id","");
                            });
                            if (found==parts.end()) parts.push_back(part);
                            else if (!found->contains("attachment_id")) *found=part;
                        }
                    }
                }
                auto put=prepare("INSERT OR REPLACE INTO local_messages VALUES(?,?,?)",messages,id);
                auto bytes=item.dump();
                if (!put || sqlite3_bind_text(put.get(),3,bytes.data(),int(bytes.size()),SQLITE_TRANSIENT)!=SQLITE_OK ||
                    sqlite3_step(put.get())!=SQLITE_DONE) return false;
                accepted.push_back(item);
            }
            if (update.contains("deleted")) for (const auto& item:update.at("deleted")) {
                if (!item.is_string()) return false;
                const auto rc=record(item.get<std::string>(),false,true);
                if (rc<0) return false;
                if (!rc) continue;
                deleted.push_back(item);
                auto remove=prepare("DELETE FROM local_messages WHERE scope=? AND id=?",messages,item.get<std::string>());
                if (!remove || sqlite3_step(remove.get())!=SQLITE_DONE) return false;
            }
            if (track && through>=0 && delivery.contains("after")) {
                const auto before=cursor(scope);
                if (before==delivery.value("after",int64_t(-2)) || (before==-1 && !delivery.value("replay",false))) {
                    auto advance=prepare("UPDATE session_follow SET cursor=?2 WHERE scope=?1",scope);
                    if (!advance || sqlite3_bind_int64(advance.get(),2,through)!=SQLITE_OK ||
                        sqlite3_step(advance.get())!=SQLITE_DONE) return false;
                }
            }
            update["messages"]=std::move(accepted);
            if (update.contains("deleted")) update["deleted"]=std::move(deleted);
            return true;
        };
        try {
            if (write() && sqlite3_exec(db,"COMMIT",nullptr,nullptr,nullptr)==SQLITE_OK) return true;
        } catch (...) { /* Roll back the entire frame on malformed input. */ }
        sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);
        return false;
    }
    bool mergeQuestions(const std::string& scope,Json& update) {
        // A separate key keeps child question rows out of the root cursor.
        const auto key=scope+"/questions";
        if (update.contains("questionMessages") && !update.at("questionMessages").empty()) {
            Json patch={{"messages",update.at("questionMessages")}};
            if (!apply(key,patch)) return false;
        }
        auto projection=page(key,"",64);
        if (!projection.is_object()) return false;
        auto& rows=projection["messages"];
        std::reverse(rows.begin(),rows.end());
        update["questionMessages"]=std::move(rows);
        return true;
    }
    Json page(const std::string& scope,const std::string& before,int limit) {
        if (limit<1 || limit>64 || !open()) return nullptr;
        auto query=prepare("SELECT body FROM local_messages WHERE scope=? AND id<? ORDER BY id DESC LIMIT ?",
            scope,before.empty()?"\x7f":before);
        if (!query || sqlite3_bind_int(query.get(),3,limit+1)!=SQLITE_OK) return nullptr;
        Json rows=Json::array();
        std::string next;
        int rc;
        while ((rc=sqlite3_step(query.get()))==SQLITE_ROW) {
            if (int(rows.size())==limit) {
                next=rows.back().at("id").get<std::string>();
                break;
            }
            auto value=Json::parse(reinterpret_cast<const char*>(sqlite3_column_text(query.get(),0)),nullptr,false);
            if (!value.is_object()) return nullptr;
            rows.push_back(std::move(value));
        }
        if (rc!=SQLITE_DONE && rc!=SQLITE_ROW) return nullptr;
        return {{"ok",true},{"mode","page"},{"messages",std::move(rows)},{"next_before",next}};
    }
};
