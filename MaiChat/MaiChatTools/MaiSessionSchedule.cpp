#include "MaiSessionSchedule.h"

#include <algorithm>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include <sqlite3.h>

#include "MaiFilePath.h"
#include "MaiIdGenerator.h"
#include "MaiOpenSslTool.h"
#include "MaiTime.h"

namespace {

constexpr std::int64_t kCatchUpWindowMs = 24LL * 60 * 60 * 1000;
constexpr std::int64_t kMaxAheadMs = 366LL * 24 * 60 * 60 * 1000;
constexpr const char* kColumns =
    "id,session_id,title,instruction,status,message_id,error,due_at_ms,"
    "created_at_ms,started_at_ms,revision,repeat_interval_ms,last_finished_at_ms,last_outcome";

// 与工具的整数秒合同一致；原到期点就是锚点，无需另存一套日历或平台调度状态。
bool validInterval(std::int64_t interval) {
    return interval == 0 || (interval >= 60'000 && interval <= kMaxAheadMs && interval % 1000 == 0);
}

MaiResult<std::string> createFingerprint(const std::string& sessionId, const std::string& title,
                                         const std::string& instruction, std::int64_t dueAtMs,
                                         std::int64_t repeatIntervalMs) {
    // 保存原始创建内容的真实 SHA-256，而非重复存储指令。逐字段按源字节长度分帧，
    // 避免不同标题/指令的拼接歧义；不含重试时刻或任何后来可修改的任务状态。
    std::string identity = "maichat-scheduled-task-create-v1:";
    const auto append = [&identity](const std::string& field) {
        identity += std::to_string(field.size()) + ":";
        identity += field;
    };
    append(sessionId);
    append(title);
    append(instruction);
    append(std::to_string(dueAtMs));
    append(std::to_string(repeatIntervalMs));
    return maiOpenSslDigestHex(identity, "sha256");
}

bool validFuture(std::int64_t due, std::int64_t now) {
    return now > 0 && now <= std::numeric_limits<std::int64_t>::max() - 1000 && due > now + 1000 &&
           due - now <= kMaxAheadMs;
}

MaiResult<std::int64_t> nextAnchoredDue(std::int64_t due, std::int64_t interval, std::int64_t now) {
    if (due <= 0 || now <= 0 || interval <= 0 || !validInterval(interval))
        return {MaiErrorCode::InvalidInput, "invalid recurring task clock or interval"};
    // 取余跳过任意多的已过间隔，不逐次追赶。时钟回拨时也不能重新使用已执行的锚点。
    const std::int64_t base = std::max(now, due);
    const std::int64_t delta = interval - (base - due) % interval;
    if (base > std::numeric_limits<std::int64_t>::max() - delta)
        return {MaiErrorCode::InvalidInput, "next recurring task time is out of range"};
    return base + delta;
}

using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

MaiError sqlError(sqlite3* database) {
    return {MaiErrorCode::Internal, std::string("scheduled task storage failed: ") + sqlite3_errmsg(database)};
}

Statement prepare(sqlite3* database, const char* sql) {
    sqlite3_stmt* raw = nullptr;
    if (sqlite3_prepare_v2(database, sql, -1, &raw, nullptr) != SQLITE_OK) return {nullptr, sqlite3_finalize};
    return {raw, sqlite3_finalize};
}

bool execute(sqlite3* database, const char* sql) {
    return sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

void bindText(sqlite3_stmt* statement, int index, const std::string& value) {
    sqlite3_bind_text(statement, index, value.data(), int(value.size()), SQLITE_TRANSIENT);
}

std::string text(sqlite3_stmt* statement, int index) {
    const auto* bytes = sqlite3_column_text(statement, index);
    return bytes ? reinterpret_cast<const char*>(bytes) : std::string();
}

MaiScheduledAgentTask readTask(sqlite3_stmt* statement) {
    MaiScheduledAgentTask task;
    task.id = text(statement, 0);
    task.sessionId = text(statement, 1);
    task.title = text(statement, 2);
    task.instruction = text(statement, 3);
    task.status = text(statement, 4);
    task.messageId = text(statement, 5);
    task.error = text(statement, 6);
    task.dueAtMs = sqlite3_column_int64(statement, 7);
    task.createdAtMs = sqlite3_column_int64(statement, 8);
    task.startedAtMs = sqlite3_column_int64(statement, 9);
    task.revision = sqlite3_column_int64(statement, 10);
    task.repeatIntervalMs = sqlite3_column_int64(statement, 11);
    task.lastFinishedAtMs = sqlite3_column_int64(statement, 12);
    task.lastOutcome = text(statement, 13);
    return task;
}

bool validSessionId(const std::string& id) {
    if (id.empty() || id.size() > 128) return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

}  // namespace

MaiSessionScheduleStore::MaiSessionScheduleStore(sqlite3* database) : database_(database) {}

MaiSessionScheduleStore::~MaiSessionScheduleStore() {
    if (database_) sqlite3_close(database_);
}

MaiResult<std::shared_ptr<MaiSessionScheduleStore>> MaiSessionScheduleStore::open(const std::string& databasePath) {
    if (databasePath.empty() || (databasePath != ":memory:" && !MaiFilePath::fromUtf8(databasePath).isAbsolute()))
        return {MaiErrorCode::InvalidInput, "schedule database needs an absolute path"};
    sqlite3* database = nullptr;
    if (sqlite3_open_v2(databasePath.c_str(), &database,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK) {
        const MaiError error =
            database ? sqlError(database) : MaiError{MaiErrorCode::Internal, "schedule database could not be opened"};
        if (database) sqlite3_close(database);
        return error;
    }
    std::shared_ptr<MaiSessionScheduleStore> store(new MaiSessionScheduleStore(database));
    sqlite3_busy_timeout(database, 3000);
    if (!execute(database, "PRAGMA journal_mode=WAL") ||
        !execute(database,
                 "CREATE TABLE IF NOT EXISTS maichat_scheduled_tasks("
                 "id TEXT PRIMARY KEY,session_id TEXT NOT NULL,title TEXT NOT NULL,"
                 "instruction TEXT NOT NULL,due_at_ms INTEGER NOT NULL,"
                 "created_at_ms INTEGER NOT NULL,started_at_ms INTEGER NOT NULL DEFAULT 0,"
                 "status TEXT NOT NULL CHECK(status IN ('scheduled','started','completed',"
                 "'failed','uncertain','missed','canceled')),"
                 "message_id TEXT NOT NULL DEFAULT '',error TEXT NOT NULL DEFAULT '',"
                 "origin_key TEXT,revision INTEGER NOT NULL DEFAULT 1,"
                 "repeat_interval_ms INTEGER NOT NULL DEFAULT 0,"
                 "last_finished_at_ms INTEGER NOT NULL DEFAULT 0,last_outcome TEXT NOT NULL DEFAULT '',"
                 "submitted_current INTEGER NOT NULL DEFAULT 0,origin_fingerprint TEXT NOT NULL DEFAULT '')") ||
        !execute(database,
                 "CREATE INDEX IF NOT EXISTS maichat_scheduled_due "
                 "ON maichat_scheduled_tasks(status,due_at_ms)"))
        return sqlError(database);
    auto columns = prepare(database, "PRAGMA table_info(maichat_scheduled_tasks)");
    if (!columns) return sqlError(database);
    bool hasOriginKey = false;
    bool hasRevision = false;
    bool hasInterval = false;
    bool hasFinishedTime = false;
    bool hasOutcome = false;
    bool hasSubmittedCurrent = false;
    bool hasOriginFingerprint = false;
    int code;
    while ((code = sqlite3_step(columns.get())) == SQLITE_ROW) {
        hasOriginKey |= text(columns.get(), 1) == "origin_key";
        hasRevision |= text(columns.get(), 1) == "revision";
        hasInterval |= text(columns.get(), 1) == "repeat_interval_ms";
        hasFinishedTime |= text(columns.get(), 1) == "last_finished_at_ms";
        hasOutcome |= text(columns.get(), 1) == "last_outcome";
        hasSubmittedCurrent |= text(columns.get(), 1) == "submitted_current";
        hasOriginFingerprint |= text(columns.get(), 1) == "origin_fingerprint";
    }
    if (code != SQLITE_DONE) return sqlError(database);
    columns.reset();
    if ((!hasOriginKey && !execute(database, "ALTER TABLE maichat_scheduled_tasks ADD COLUMN origin_key TEXT")) ||
        (!hasRevision &&
         !execute(database, "ALTER TABLE maichat_scheduled_tasks ADD COLUMN revision INTEGER NOT NULL DEFAULT 1")) ||
        (!hasInterval &&
         !execute(database,
                  "ALTER TABLE maichat_scheduled_tasks ADD COLUMN repeat_interval_ms INTEGER NOT NULL DEFAULT 0")) ||
        (!hasFinishedTime &&
         !execute(database,
                  "ALTER TABLE maichat_scheduled_tasks ADD COLUMN last_finished_at_ms INTEGER NOT NULL DEFAULT 0")) ||
        (!hasOutcome &&
         !execute(database, "ALTER TABLE maichat_scheduled_tasks ADD COLUMN last_outcome TEXT NOT NULL DEFAULT ''")) ||
        (!hasSubmittedCurrent &&
         (!execute(database,
                   "ALTER TABLE maichat_scheduled_tasks ADD COLUMN submitted_current INTEGER NOT NULL DEFAULT 0") ||
          !execute(database,
                   "UPDATE maichat_scheduled_tasks SET submitted_current=1 "
                   "WHERE status='started' AND message_id<>''"))) ||
        (!hasOriginFingerprint &&
         !execute(database,
                  "ALTER TABLE maichat_scheduled_tasks ADD COLUMN origin_fingerprint TEXT NOT NULL DEFAULT ''")) ||
        !execute(database,
                 "CREATE UNIQUE INDEX IF NOT EXISTS maichat_scheduled_origin "
                 "ON maichat_scheduled_tasks(origin_key) WHERE origin_key IS NOT NULL"))
        return sqlError(database);
    return store;
}

MaiResult<MaiScheduledAgentTask> MaiSessionScheduleStore::create(const std::string& sessionId, const std::string& title,
                                                                 const std::string& instruction, std::int64_t dueAtMs,
                                                                 std::int64_t nowMs, const std::string& originKey,
                                                                 std::int64_t repeatIntervalMs) {
    if (!validSessionId(sessionId) || title.empty() || title.size() > 240 || title.find('\0') != std::string::npos ||
        instruction.empty() || instruction.size() > 16 * 1024 || instruction.find('\0') != std::string::npos ||
        nowMs <= 0 || !validInterval(repeatIntervalMs) || originKey.size() > 256 ||
        originKey.find('\0') != std::string::npos)
        return {MaiErrorCode::InvalidInput, "invalid Session task, title, instruction or time"};
    std::string fingerprint;
    if (!originKey.empty()) {
        const auto digest = createFingerprint(sessionId, title, instruction, dueAtMs, repeatIntervalMs);
        if (!digest) return digest.error();
        fingerprint = digest.value();
    }
    std::lock_guard<std::mutex> guard(mutex_);
    if (!originKey.empty()) {
        const std::string query =
            std::string("SELECT ") + kColumns + ",origin_fingerprint FROM maichat_scheduled_tasks WHERE origin_key=?";
        auto previous = prepare(database_, query.c_str());
        if (!previous) return sqlError(database_);
        bindText(previous.get(), 1, originKey);
        const int found = sqlite3_step(previous.get());
        if (found == SQLITE_ROW) {
            MaiScheduledAgentTask task = readTask(previous.get());
            const std::string original = text(previous.get(), 14);
            // 新行按不可变的创建请求判定重试，返回当前进度，不撤销自动推进或后续编辑。
            // 旧行没有原始请求证据，保留原来的逐字段比较，不猜测或重写旧身份。
            const bool same = original.empty() ? task.sessionId == sessionId && task.title == title &&
                                                     task.instruction == instruction && task.dueAtMs == dueAtMs &&
                                                     task.repeatIntervalMs == repeatIntervalMs
                                               : original == fingerprint;
            if (!same)
                return {MaiErrorCode::InvalidInput, "scheduled task request ID was reused for different content"};
            return task;
        }
        if (found != SQLITE_DONE) return sqlError(database_);
    }
    if (!validFuture(dueAtMs, nowMs)) return {MaiErrorCode::InvalidInput, "scheduled task must be in the future"};
    auto count = prepare(database_,
                         "SELECT COUNT(*) FROM maichat_scheduled_tasks "
                         "WHERE session_id=? AND status IN ('scheduled','started')");
    if (!count) return sqlError(database_);
    bindText(count.get(), 1, sessionId);
    if (sqlite3_step(count.get()) != SQLITE_ROW) return sqlError(database_);
    if (sqlite3_column_int(count.get(), 0) >= 200)
        return {MaiErrorCode::InvalidInput, "this Session already has 200 active tasks"};
    MaiScheduledAgentTask task;
    task.id = MaiIdGenerator::generate("schtask_");
    task.sessionId = sessionId;
    task.title = title;
    task.instruction = instruction;
    task.status = "scheduled";
    task.dueAtMs = dueAtMs;
    task.createdAtMs = nowMs;
    task.repeatIntervalMs = repeatIntervalMs;
    auto insert = prepare(database_,
                          "INSERT INTO maichat_scheduled_tasks("
                          "id,session_id,title,instruction,due_at_ms,created_at_ms,status,origin_key,repeat_interval_"
                          "ms,origin_fingerprint) "
                          "VALUES(?,?,?,?,?,?,'scheduled',?,?,?)");
    if (!insert) return sqlError(database_);
    bindText(insert.get(), 1, task.id);
    bindText(insert.get(), 2, sessionId);
    bindText(insert.get(), 3, title);
    bindText(insert.get(), 4, instruction);
    sqlite3_bind_int64(insert.get(), 5, dueAtMs);
    sqlite3_bind_int64(insert.get(), 6, nowMs);
    if (originKey.empty())
        sqlite3_bind_null(insert.get(), 7);
    else
        bindText(insert.get(), 7, originKey);
    sqlite3_bind_int64(insert.get(), 8, repeatIntervalMs);
    bindText(insert.get(), 9, fingerprint);
    if (sqlite3_step(insert.get()) != SQLITE_DONE) return sqlError(database_);
    return task;
}

MaiResult<std::vector<MaiScheduledAgentTask>> MaiSessionScheduleStore::list(const std::string& sessionId) {
    if (!validSessionId(sessionId)) return {MaiErrorCode::InvalidInput, "invalid Session ID"};
    std::lock_guard<std::mutex> guard(mutex_);
    const std::string query = std::string("SELECT ") + kColumns +
                              " FROM maichat_scheduled_tasks WHERE session_id=? "
                              "ORDER BY due_at_ms DESC,id DESC LIMIT 200";
    auto statement = prepare(database_, query.c_str());
    if (!statement) return sqlError(database_);
    bindText(statement.get(), 1, sessionId);
    std::vector<MaiScheduledAgentTask> tasks;
    int code;
    while ((code = sqlite3_step(statement.get())) == SQLITE_ROW) tasks.push_back(readTask(statement.get()));
    if (code != SQLITE_DONE) return sqlError(database_);
    return tasks;
}

MaiResult<MaiScheduledAgentTask> MaiSessionScheduleStore::update(const std::string& sessionId,
                                                                 const std::string& taskId,
                                                                 const MaiScheduledAgentTaskUpdate& changes,
                                                                 std::int64_t nowMs, std::int64_t expectedRevision) {
    if (!validSessionId(sessionId) || !validSessionId(taskId) || nowMs <= 0 || expectedRevision <= 0 ||
        (!changes.title && !changes.instruction && !changes.dueAtMs && !changes.repeatIntervalMs) ||
        (changes.repeatIntervalMs && !validInterval(*changes.repeatIntervalMs)) ||
        (changes.title &&
         (changes.title->empty() || changes.title->size() > 240 || changes.title->find('\0') != std::string::npos)) ||
        (changes.instruction && (changes.instruction->empty() || changes.instruction->size() > 16 * 1024 ||
                                 changes.instruction->find('\0') != std::string::npos)))
        return {MaiErrorCode::InvalidInput, "invalid scheduled task update"};

    std::lock_guard<std::mutex> guard(mutex_);
    if (!execute(database_, "BEGIN IMMEDIATE")) return sqlError(database_);
    const auto rollback = [this](MaiError error) -> MaiResult<MaiScheduledAgentTask> {
        execute(database_, "ROLLBACK");
        return error;
    };
    const std::string query =
        std::string("SELECT ") + kColumns + " FROM maichat_scheduled_tasks WHERE id=? AND session_id=?";
    auto select = prepare(database_, query.c_str());
    if (!select) return rollback(sqlError(database_));
    bindText(select.get(), 1, taskId);
    bindText(select.get(), 2, sessionId);
    const int found = sqlite3_step(select.get());
    if (found == SQLITE_DONE) return rollback({MaiErrorCode::NotFound, "scheduled task was not found in this Session"});
    if (found != SQLITE_ROW) return rollback(sqlError(database_));
    MaiScheduledAgentTask task = readTask(select.get());
    select.reset();
    if (task.status != "scheduled")
        return rollback({MaiErrorCode::NotFound, "scheduled task has already started or ended"});
    if (task.revision != expectedRevision)
        return rollback({MaiErrorCode::Busy, "scheduled task changed; list it again before editing"});

    const std::string title = changes.title.value_or(task.title);
    const std::string instruction = changes.instruction.value_or(task.instruction);
    const std::int64_t dueAtMs = changes.dueAtMs.value_or(task.dueAtMs);
    const std::int64_t repeatIntervalMs = changes.repeatIntervalMs.value_or(task.repeatIntervalMs);
    if (!validFuture(dueAtMs, nowMs))
        return rollback({MaiErrorCode::InvalidInput, "updated task must be in the future"});
    if (title == task.title && instruction == task.instruction && dueAtMs == task.dueAtMs &&
        repeatIntervalMs == task.repeatIntervalMs) {
        if (!execute(database_, "COMMIT")) return rollback(sqlError(database_));
        return task;
    }

    if (task.revision == std::numeric_limits<std::int64_t>::max())
        return rollback({MaiErrorCode::InvalidInput, "scheduled task revision is out of range"});
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks "
                             "SET title=?,instruction=?,due_at_ms=?,repeat_interval_ms=?,revision=revision+1 "
                             "WHERE id=? AND session_id=? AND status='scheduled' AND revision=?");
    if (!statement) return rollback(sqlError(database_));
    bindText(statement.get(), 1, title);
    bindText(statement.get(), 2, instruction);
    sqlite3_bind_int64(statement.get(), 3, dueAtMs);
    sqlite3_bind_int64(statement.get(), 4, repeatIntervalMs);
    bindText(statement.get(), 5, taskId);
    bindText(statement.get(), 6, sessionId);
    sqlite3_bind_int64(statement.get(), 7, expectedRevision);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) return rollback(sqlError(database_));
    if (sqlite3_changes(database_) != 1)
        return rollback({MaiErrorCode::Busy, "scheduled task changed; list it again before editing"});
    statement.reset();
    if (!execute(database_, "COMMIT")) return rollback(sqlError(database_));
    task.title = title;
    task.instruction = instruction;
    task.dueAtMs = dueAtMs;
    task.repeatIntervalMs = repeatIntervalMs;
    ++task.revision;
    return task;
}

MaiError MaiSessionScheduleStore::cancel(const std::string& sessionId, const std::string& taskId) {
    if (!validSessionId(sessionId) || !validSessionId(taskId))
        return {MaiErrorCode::InvalidInput, "invalid Session or task ID"};
    std::lock_guard<std::mutex> guard(mutex_);
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks "
                             "SET status='canceled' WHERE id=? AND session_id=? AND status='scheduled'");
    if (!statement) return sqlError(database_);
    bindText(statement.get(), 1, taskId);
    bindText(statement.get(), 2, sessionId);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) return sqlError(database_);
    return sqlite3_changes(database_) == 1
               ? MaiError{}
               : MaiError{MaiErrorCode::NotFound, "scheduled task was not found or has started"};
}

MaiError MaiSessionScheduleStore::cancelSession(const std::string& sessionId) {
    if (!validSessionId(sessionId)) return {MaiErrorCode::InvalidInput, "invalid Session ID"};
    std::lock_guard<std::mutex> guard(mutex_);
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks "
                             "SET status='canceled' WHERE session_id=? AND status='scheduled'");
    if (!statement) return sqlError(database_);
    bindText(statement.get(), 1, sessionId);
    return sqlite3_step(statement.get()) == SQLITE_DONE ? MaiError{} : sqlError(database_);
}

MaiResult<std::vector<MaiScheduledAgentTask>> MaiSessionScheduleStore::claimDue(std::int64_t nowMs, int limit) {
    if (nowMs <= 0 || limit < 1 || limit > 20)
        return {MaiErrorCode::InvalidInput, "invalid scheduler clock or batch size"};
    std::lock_guard<std::mutex> guard(mutex_);
    if (!execute(database_, "BEGIN IMMEDIATE")) return sqlError(database_);
    auto rollback = [&] {
        execute(database_, "ROLLBACK");
        return sqlError(database_);
    };
    // 一次性任务保留旧的 missed 终态。重复任务整体跳过过期锚点，不逐条执行积压。
    // 活动数量仅按会话限制；跨会话恢复也须按 poll 批量推进，避免一次 tick 处理全部旧行。
    auto expired =
        prepare(database_, (std::string("SELECT ") + kColumns +
                            " FROM maichat_scheduled_tasks WHERE status='scheduled' AND repeat_interval_ms>0 "
                            "AND due_at_ms<? ORDER BY due_at_ms,id LIMIT ?")
                               .c_str());
    if (!expired) return rollback();
    sqlite3_bind_int64(expired.get(), 1, nowMs - kCatchUpWindowMs);
    sqlite3_bind_int(expired.get(), 2, limit);
    std::vector<MaiScheduledAgentTask> recurringExpired;
    int expiredCode;
    while ((expiredCode = sqlite3_step(expired.get())) == SQLITE_ROW)
        recurringExpired.push_back(readTask(expired.get()));
    if (expiredCode != SQLITE_DONE) return rollback();
    expired.reset();
    for (const auto& task : recurringExpired) {
        const auto next = nextAnchoredDue(task.dueAtMs, task.repeatIntervalMs, nowMs);
        if (!next || task.revision == std::numeric_limits<std::int64_t>::max()) {
            execute(database_, "ROLLBACK");
            return next ? MaiError{MaiErrorCode::InvalidInput, "scheduled task revision is out of range"}
                        : next.error();
        }
        auto advance = prepare(database_,
                               "UPDATE maichat_scheduled_tasks "
                               "SET due_at_ms=?,revision=revision+1 WHERE id=? AND status='scheduled'");
        if (!advance) return rollback();
        sqlite3_bind_int64(advance.get(), 1, next.value());
        bindText(advance.get(), 2, task.id);
        if (sqlite3_step(advance.get()) != SQLITE_DONE || sqlite3_changes(database_) != 1) return rollback();
    }
    auto missed = prepare(database_,
                          "UPDATE maichat_scheduled_tasks "
                          "SET status='missed' WHERE status='scheduled' AND repeat_interval_ms=0 AND due_at_ms<?");
    if (!missed) return rollback();
    sqlite3_bind_int64(missed.get(), 1, nowMs - kCatchUpWindowMs);
    if (sqlite3_step(missed.get()) != SQLITE_DONE) return rollback();
    // 未轮到推进的旧重复行仍为 scheduled；必须排除，不能把它们误当成窗口内补跑。
    const std::string query = std::string("SELECT ") + kColumns +
                              " FROM maichat_scheduled_tasks WHERE status='scheduled' AND due_at_ms<=? "
                              "AND due_at_ms>=? "
                              "ORDER BY due_at_ms,id LIMIT ?";
    auto select = prepare(database_, query.c_str());
    if (!select) return rollback();
    sqlite3_bind_int64(select.get(), 1, nowMs);
    sqlite3_bind_int64(select.get(), 2, nowMs - kCatchUpWindowMs);
    sqlite3_bind_int(select.get(), 3, limit);
    std::vector<MaiScheduledAgentTask> tasks;
    int code;
    while ((code = sqlite3_step(select.get())) == SQLITE_ROW) tasks.push_back(readTask(select.get()));
    if (code != SQLITE_DONE) return rollback();
    for (MaiScheduledAgentTask& task : tasks) {
        auto claim =
            prepare(database_,
                    "UPDATE maichat_scheduled_tasks "
                    "SET status='started',started_at_ms=?,submitted_current=0 WHERE id=? AND status='scheduled'");
        if (!claim) return rollback();
        sqlite3_bind_int64(claim.get(), 1, nowMs);
        bindText(claim.get(), 2, task.id);
        if (sqlite3_step(claim.get()) != SQLITE_DONE || sqlite3_changes(database_) != 1) return rollback();
        task.status = "started";
        task.startedAtMs = nowMs;
    }
    if (!execute(database_, "COMMIT")) return rollback();
    return tasks;
}

MaiError MaiSessionScheduleStore::markSubmitted(const std::string& taskId, const std::string& messageId) {
    if (!validSessionId(taskId) || !validSessionId(messageId))
        return {MaiErrorCode::InvalidInput, "invalid task or message ID"};
    std::lock_guard<std::mutex> guard(mutex_);
    // 单独记录当前领取是否已有提交收据，避免用清空上一轮 receipt 来辨认 busy 释放。
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks SET message_id=?,submitted_current=1 "
                             "WHERE id=? AND status='started' AND submitted_current=0");
    if (!statement) return sqlError(database_);
    bindText(statement.get(), 1, messageId);
    bindText(statement.get(), 2, taskId);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) return sqlError(database_);
    return sqlite3_changes(database_) == 1 ? MaiError{}
                                           : MaiError{MaiErrorCode::NotFound, "started task was not found"};
}

MaiError MaiSessionScheduleStore::markFinished(const std::string& taskId, bool succeeded, const std::string& error,
                                               std::int64_t nowMs) {
    if (nowMs == 0) nowMs = MaiTime::getCurrentTime();
    if (!validSessionId(taskId) || error.size() > 1000 || nowMs <= 0)
        return {MaiErrorCode::InvalidInput, "invalid task ID or error"};
    std::lock_guard<std::mutex> guard(mutex_);
    if (!execute(database_, "BEGIN IMMEDIATE")) return sqlError(database_);
    const auto rollback = [this](MaiError error) {
        execute(database_, "ROLLBACK");
        return error;
    };
    auto select = prepare(
        database_,
        (std::string("SELECT ") + kColumns + " FROM maichat_scheduled_tasks WHERE id=? AND status='started'").c_str());
    if (!select) return rollback(sqlError(database_));
    bindText(select.get(), 1, taskId);
    const int found = sqlite3_step(select.get());
    if (found == SQLITE_DONE) return rollback({MaiErrorCode::NotFound, "started task was not found"});
    if (found != SQLITE_ROW) return rollback(sqlError(database_));
    const auto task = readTask(select.get());
    select.reset();
    std::int64_t nextDue = task.dueAtMs;
    if (task.repeatIntervalMs != 0) {
        const auto next = nextAnchoredDue(task.dueAtMs, task.repeatIntervalMs, nowMs);
        if (!next) return rollback(next.error());
        if (task.revision == std::numeric_limits<std::int64_t>::max())
            return rollback({MaiErrorCode::InvalidInput, "scheduled task revision is out of range"});
        nextDue = next.value();
    }
    // 结果与下一次到期点原子发布；旧 receipt 保留到下一次实际提交，busy 领取不会丢掉结果链接。
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks SET status=?,error=?,"
                             "last_outcome=?,last_finished_at_ms=?,due_at_ms=?,revision=revision+? "
                             "WHERE id=? AND status='started'");
    if (!statement) return rollback(sqlError(database_));
    const std::string outcome = succeeded ? "completed" : "failed";
    bindText(statement.get(), 1, task.repeatIntervalMs != 0 ? "scheduled" : outcome);
    bindText(statement.get(), 2, error);
    bindText(statement.get(), 3, outcome);
    sqlite3_bind_int64(statement.get(), 4, nowMs);
    sqlite3_bind_int64(statement.get(), 5, nextDue);
    sqlite3_bind_int(statement.get(), 6, task.repeatIntervalMs != 0 ? 1 : 0);
    bindText(statement.get(), 7, taskId);
    if (sqlite3_step(statement.get()) != SQLITE_DONE) return rollback(sqlError(database_));
    if (sqlite3_changes(database_) != 1) return rollback({MaiErrorCode::NotFound, "started task was not found"});
    statement.reset();
    if (!execute(database_, "COMMIT")) return rollback(sqlError(database_));
    return {};
}

MaiError MaiSessionScheduleStore::releaseBusy(const std::string& taskId) {
    if (!validSessionId(taskId)) return {MaiErrorCode::InvalidInput, "invalid task ID"};
    std::lock_guard<std::mutex> guard(mutex_);
    auto statement = prepare(database_,
                             "UPDATE maichat_scheduled_tasks "
                             "SET status='scheduled',started_at_ms=0 WHERE id=? AND status='started' "
                             "AND submitted_current=0");
    if (!statement) return sqlError(database_);
    bindText(statement.get(), 1, taskId);
    return sqlite3_step(statement.get()) == SQLITE_DONE ? MaiError{} : sqlError(database_);
}

MaiError MaiSessionScheduleStore::markInterruptedUncertain() {
    std::lock_guard<std::mutex> guard(mutex_);
    return execute(database_,
                   "UPDATE maichat_scheduled_tasks "
                   "SET status='uncertain',error='App stopped before execution was confirmed' "
                   "WHERE status='started'")
               ? MaiError{}
               : sqlError(database_);
}

MaiSessionScheduleRunner::MaiSessionScheduleRunner(std::shared_ptr<MaiSessionScheduleStore> store, SessionCheck exists,
                                                   SessionCheck busy, Submit submit)
    : store_(std::move(store)), exists_(std::move(exists)), busy_(std::move(busy)), submit_(std::move(submit)) {}

MaiError MaiSessionScheduleRunner::poll(std::int64_t nowMs) {
    if (!store_ || !exists_ || !busy_ || !submit_)
        return {MaiErrorCode::NotConfigured, "scheduled task runner is unavailable"};
    const auto due = store_->claimDue(nowMs);
    if (!due) return due.error();
    for (const MaiScheduledAgentTask& task : due.value()) {
        if (!exists_(task.sessionId)) {
            const MaiError failed =
                store_->markFinished(task.id, false, "Session was deleted before the scheduled task ran", nowMs);
            if (failed.hasError()) return failed;
            continue;
        }
        bool alreadyScheduled = false;
        {
            std::lock_guard<std::mutex> guard(mutex_);
            alreadyScheduled = activeTaskBySession_.count(task.sessionId) != 0;
        }
        if (alreadyScheduled || busy_(task.sessionId)) {
            const MaiError released = store_->releaseBusy(task.id);
            if (released.hasError()) return released;
            continue;
        }
        {
            std::lock_guard<std::mutex> guard(mutex_);
            activeTaskBySession_[task.sessionId] = task.id;
        }
        const MaiResult<std::string> sent = submit_(task.sessionId, task.instruction);
        if (!sent) {
            {
                std::lock_guard<std::mutex> guard(mutex_);
                activeTaskBySession_.erase(task.sessionId);
            }
            const MaiError handled = sent.error().code() == MaiErrorCode::Busy
                                         ? store_->releaseBusy(task.id)
                                         : store_->markFinished(task.id, false, sent.error().message(), nowMs);
            if (handled.hasError()) return handled;
            continue;
        }
        const MaiError saved = store_->markSubmitted(task.id, sent.value());
        if (saved.hasError()) return saved;
    }
    return {};
}

MaiError MaiSessionScheduleRunner::finish(const std::string& sessionId, const std::string& error, std::int64_t nowMs) {
    std::string taskId;
    {
        std::lock_guard<std::mutex> guard(mutex_);
        const auto found = activeTaskBySession_.find(sessionId);
        if (found == activeTaskBySession_.end()) return {};
        taskId = found->second;
    }
    const auto finished = store_->markFinished(taskId, error.empty(), error.substr(0, 1000), nowMs);
    // 落库失败时保留活动关联，允许宿主重试完成，且不能重叠提交下一次。
    if (!finished.hasError()) {
        std::lock_guard<std::mutex> guard(mutex_);
        const auto found = activeTaskBySession_.find(sessionId);
        if (found != activeTaskBySession_.end() && found->second == taskId) activeTaskBySession_.erase(found);
    }
    return finished;
}
