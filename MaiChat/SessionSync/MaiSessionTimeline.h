// Private viewer history. Only live messages received on this installation
// enter the timeline. The owning agent's own transcript is never imported.
#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include "../../MaiAgent/third_party/sqlite/sqlite3.h"
#include <openssl/sha.h>
#include <algorithm>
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
                "scope BLOB NOT NULL, id TEXT NOT NULL, body TEXT NOT NULL, PRIMARY KEY(scope,id)) WITHOUT ROWID",
                nullptr,nullptr,nullptr)==SQLITE_OK) return true;
        if (db) sqlite3_close(db);
        db=nullptr;
        return false;
    }
    Statement prepare(const char* sql,const std::string& scope,const std::string& id) {
        sqlite3_stmt* statement=nullptr;
        if (sqlite3_prepare_v2(db,sql,-1,&statement,nullptr)!=SQLITE_OK) return {nullptr,sqlite3_finalize};
        Statement result(statement,sqlite3_finalize);
        if (sqlite3_bind_blob(statement,1,scope.data(),int(scope.size()),SQLITE_TRANSIENT)!=SQLITE_OK ||
            sqlite3_bind_text(statement,2,id.data(),int(id.size()),SQLITE_TRANSIENT)!=SQLITE_OK) result.reset();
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
    bool apply(const std::string& scope,Json& update) {
        if (!update.contains("messages") || !update["messages"].is_array()) return false;
        if (update["messages"].empty() && (!update.contains("deleted") || update["deleted"].empty())) return true;
        if (!open() || sqlite3_exec(db,"BEGIN IMMEDIATE",nullptr,nullptr,nullptr)!=SQLITE_OK) return false;
        auto write=[&] {
            for (auto& item:update["messages"]) {
                if (!item.is_object() || !item.contains("id") || !item["id"].is_string()) return false;
                auto id=item.at("id").get<std::string>();
                // A late text-only snapshot must not discard an attachment
                // reference received separately for the same user message.
                if (item.value("role","")=="user") {
                    auto old=prepare("SELECT body FROM local_messages WHERE scope=? AND id=?",scope,id);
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
                auto put=prepare("INSERT OR REPLACE INTO local_messages VALUES(?,?,?)",scope,id);
                auto bytes=item.dump();
                if (!put || sqlite3_bind_text(put.get(),3,bytes.data(),int(bytes.size()),SQLITE_TRANSIENT)!=SQLITE_OK ||
                    sqlite3_step(put.get())!=SQLITE_DONE) return false;
            }
            if (update.contains("deleted")) for (const auto& item:update.at("deleted")) {
                if (!item.is_string()) return false;
                auto remove=prepare("DELETE FROM local_messages WHERE scope=? AND id=?",scope,item.get<std::string>());
                if (!remove || sqlite3_step(remove.get())!=SQLITE_DONE) return false;
            }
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
