// Local text recovery only. Callers own the database directory and serialize
// work away from rendering. No foreign key to provider history: clearing a
// model context cannot cascade into this file. Deletion is a separate action.
#pragma once
#include <stddef.h>
#include <sqlite3.h>

static inline sqlite3* maiCapsuleOpen(const char* path) {
    sqlite3* db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, NULL) == SQLITE_OK) {
        sqlite3_busy_timeout(db, 3000);
        if (sqlite3_exec(db,
            "CREATE TABLE IF NOT EXISTS capsule_text("
            " seq INTEGER PRIMARY KEY, account TEXT NOT NULL, backend TEXT NOT NULL, session TEXT NOT NULL,"
            " message TEXT NOT NULL, created INTEGER NOT NULL, speaker TEXT NOT NULL CHECK(speaker IN ('user','assistant')),"
            " body TEXT NOT NULL, UNIQUE(account,backend,session,message));"
            "CREATE INDEX IF NOT EXISTS capsule_order ON capsule_text(account,backend,session,created,seq);",
            NULL, NULL, NULL) == SQLITE_OK) return db;
    }
    sqlite3_close(db);
    return NULL;
}

static inline sqlite3_stmt* maiCapsuleStatement(sqlite3* db, const char* sql, const char* account,
                                               const char* backend, const char* session) {
    sqlite3_stmt* stmt = NULL;
    if (db && account && *account && backend && *backend && session && *session &&
        sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 1, account, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 2, backend, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 3, session, -1, SQLITE_TRANSIENT) == SQLITE_OK) return stmt;
    sqlite3_finalize(stmt);
    return NULL;
}

// History may arrive after a newer stream update. Only live data may update
// an existing message. Preserve ordering when an update has no timestamp.
static inline int maiCapsuleWrite(sqlite3* db, const char* account, const char* backend, const char* session,
                                  const char* message, sqlite3_int64 created, const char* role,
                                  const char* body, int length, int history) {
    if (!message || !*message || !body || length <= 0) return 0;
    sqlite3_stmt* stmt = maiCapsuleStatement(db,
        "INSERT INTO capsule_text(account,backend,session,message,created,speaker,body) VALUES(?,?,?,?,?,?,?)"
        " ON CONFLICT(account,backend,session,message) DO UPDATE SET body=excluded.body"
        " WHERE ?=0 AND speaker=excluded.speaker AND body!=excluded.body", account, backend, session);
    const int ok = stmt && sqlite3_bind_text(stmt, 4, message, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int64(stmt, 5, created) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 6, role, -1, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_text(stmt, 7, body, length, SQLITE_TRANSIENT) == SQLITE_OK &&
        sqlite3_bind_int(stmt, 8, history) == SQLITE_OK && sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}

static inline sqlite3_stmt* maiCapsuleRead(sqlite3* db, const char* account, const char* backend,
                                          const char* session) {
    return maiCapsuleStatement(db, "SELECT speaker,body,created FROM capsule_text"
        " WHERE account=? AND backend=? AND session=? ORDER BY created DESC,seq DESC LIMIT 3000",
        account, backend, session);
}

static inline int maiCapsuleErase(sqlite3* db, const char* account, const char* backend, const char* session) {
    sqlite3_stmt* stmt = maiCapsuleStatement(db, "DELETE FROM capsule_text WHERE account=? AND backend=? AND session=?",
                                            account, backend, session);
    const int ok = stmt && sqlite3_step(stmt) == SQLITE_DONE;
    sqlite3_finalize(stmt);
    return ok;
}
