#include "MaiReceivedCommand.h"
#include <sqlite3.h>
#include "json.hpp"
#include <cstring>
#include <cstdlib>
#include <memory>
#include <string>

namespace {
using Json = nlohmann::json;
using Store = std::unique_ptr<sqlite3,decltype(&sqlite3_close)>;
using Query = std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)>;

// Account, owner slot, owner login, room, invocation epoch, message, part,
// immutable revision, tool, call and terminal state. Never split a string
// joined with a delimiter: legacy identifiers may contain that delimiter.
std::string scope(const char* key, const char* field) {
    if (!key || !field || std::strlen(key)>8192 || (std::strcmp(field,"input") &&
        std::strcmp(field,"output") && std::strcmp(field,"error"))) return {};
    const auto tuple=Json::parse(key);
    if (!tuple.is_array() || tuple.size()!=11) return {};
    for (size_t i=0;i<tuple.size();++i)
        if (!tuple[i].is_string() || (i!=9 && tuple[i]=="")) return {};
    const auto& revision=tuple[7].get_ref<const std::string&>();
    if (revision.size()!=64 || revision.find_first_not_of("0123456789abcdef")!=std::string::npos) return {};
    if (tuple[8]!="commandExecution" && tuple[8]!="shell" && tuple[8]!="exec_command" &&
        tuple[8]!="write_stdin" && tuple[8]!="shell_input") return {};
    if (tuple[10]!="completed" && tuple[10]!="declined" && tuple[10]!="error" &&
        tuple[10]!="canceled" && tuple[10]!="failed") return {};
    return tuple.dump();
}

// Only contiguous UTF-8 prefixes can be reused as page zero. Binary ranges
// and windows whose prefix was discarded keep the original paging path.
bool valid(const std::string& bytes) {
    if (bytes.empty() || bytes.size()>400000) return false;
    const auto data=Json::parse(bytes);
    if (!data.is_object() || data.size()!=3 || !data.at("text").is_string() ||
        !data.at("total").is_number_unsigned() || !data.at("next").is_number_unsigned()) return false;
    const auto n=data.at("text").get_ref<const std::string&>().size();
    const auto total=data.at("total").get<uint64_t>(),next=data.at("next").get<uint64_t>();
    return n<=65536 && total<=9007199254740991ULL && n<=total &&
           ((n==total && !next) || (n>0 && n<total && next==n));
}

Store open(const char* path,bool write) {
    Store db(nullptr,sqlite3_close);
    if (!path || !*path) return db;
#ifndef _WIN32
    // Apple app containers and the system temporary directory may be
    // reached through /var or /tmp. Resolve the host-provided directory
    // only; SQLite must still refuse a symlink at the database itself.
    const std::string file(path);
    const auto slash=file.rfind('/');
    if (slash==std::string::npos) return db;
    std::unique_ptr<char,decltype(&std::free)> parent(realpath(file.substr(0,slash).c_str(),nullptr),std::free);
    if (!parent) return db;
    const auto resolved=std::string(parent.get())+file.substr(slash);
    path=resolved.c_str();
#endif
    sqlite3* handle=nullptr;
    int flags=write ? SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE : SQLITE_OPEN_READONLY;
    const int rc=sqlite3_open_v2(path,&handle,flags|SQLITE_OPEN_NOFOLLOW,nullptr);
    db.reset(handle);
    if (rc!=SQLITE_OK) { db.reset();return db; }
    sqlite3_busy_timeout(db.get(),80);
    if (write && sqlite3_exec(db.get(),
        "CREATE TABLE IF NOT EXISTS received_commands(scope TEXT NOT NULL,field TEXT NOT NULL,"
        "body TEXT NOT NULL,extent INTEGER NOT NULL, UNIQUE(scope,field));",
        nullptr,nullptr,nullptr)!=SQLITE_OK) db.reset();
    return db;
}

Query prepare(sqlite3* db,const char* sql,const std::string& identity,const char* field) {
    sqlite3_stmt* statement=nullptr;
    Query q(nullptr,sqlite3_finalize);
    if (sqlite3_prepare_v2(db,sql,-1,&statement,nullptr)!=SQLITE_OK) return q;
    q.reset(statement);
    if (sqlite3_bind_text(statement,1,identity.c_str(),-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
        sqlite3_bind_text(statement,2,field,-1,SQLITE_TRANSIENT)!=SQLITE_OK) q.reset();
    return q;
}
}

extern "C" char* mai_received_command_read(const char* database,const char* identity,const char* field) {
    try {
        const auto key=scope(identity,field);
        if (key.empty()) return nullptr;
        auto db=open(database,false);
        if (!db) return nullptr;
        auto q=prepare(db.get(),"SELECT body FROM received_commands WHERE scope=? AND field=?",key,field);
        if (!q || sqlite3_step(q.get())!=SQLITE_ROW) return nullptr;
        const auto* text=reinterpret_cast<const char*>(sqlite3_column_text(q.get(),0));
        if (!text || !valid(text)) return nullptr;
        auto* copy=new char[std::strlen(text)+1];
        std::memcpy(copy,text,std::strlen(text)+1);
        return copy;
    } catch (...) { return nullptr; }
}

extern "C" int mai_received_command_save(const char* database,const char* identity,const char* field,const char* page) {
    try {
        const auto key=scope(identity,field);
        if (key.empty() || !page || !valid(page)) return 0;
        auto db=open(database,true);
        if (!db) return 0;
        auto q=prepare(db.get(),"INSERT INTO received_commands(scope,field,body,extent) VALUES(?,?,?,?) "
            "ON CONFLICT(scope,field) DO UPDATE SET body=excluded.body,extent=excluded.extent "
            "WHERE excluded.extent>received_commands.extent",key,field);
        if (!q || sqlite3_bind_text(q.get(),3,page,-1,SQLITE_TRANSIENT)!=SQLITE_OK ||
            sqlite3_bind_int(q.get(),4,int(Json::parse(page).at("text").get_ref<const std::string&>().size()))!=SQLITE_OK ||
            sqlite3_step(q.get())!=SQLITE_DONE) return 0;
        // A bounded device-local history cannot grow with every terminal log.
        if (sqlite3_changes(db.get())) sqlite3_exec(db.get(),
            "DELETE FROM received_commands WHERE rowid <= (SELECT rowid FROM received_commands "
            "ORDER BY rowid DESC LIMIT 1 OFFSET 2048)",nullptr,nullptr,nullptr);
        return 1;
    } catch (...) { return 0; }
}
extern "C" void mai_received_command_free(char* result) { delete[] result; }
