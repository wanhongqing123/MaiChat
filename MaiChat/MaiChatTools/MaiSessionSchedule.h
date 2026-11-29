#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include "MaiError.h"
#include "MaiTool.h"

struct sqlite3;

struct MaiScheduledAgentTask {
    std::string id;
    std::string sessionId;
    std::string title;
    std::string instruction;
    std::string status;
    std::string messageId;
    std::string error;
    std::int64_t dueAtMs = 0;
    std::int64_t createdAtMs = 0;
    std::int64_t startedAtMs = 0;
    std::int64_t revision = 1;
    // 固定间隔，不跟随日历或时区变化；0 保留一次性语义。正值为 60 秒至 366 天的整秒毫秒数。
    std::int64_t repeatIntervalMs = 0;
    // 最近一次已确认结束的执行结果；重复任务推进后仍保留 messageId、error 和这些字段。
    std::int64_t lastFinishedAtMs = 0;
    std::string lastOutcome;
};

struct MaiScheduledAgentTaskUpdate {
    std::optional<std::string> title;
    std::optional<std::string> instruction;
    std::optional<std::int64_t> dueAtMs;
    std::optional<std::int64_t> repeatIntervalMs;
};

// 本机所属设备的持久任务存储。普通 API 和模型工具复用同一 SQLite 状态，所有方法可并发调用。
// 时间为正的 UTC 毫秒；重复任务按原到期点锚定，完成时跳过已过去的间隔，不积压或重叠执行。
// 开库仅做兼容迁移；宿主启动时显式标记 uncertain，避免重复提交结果未知的任务。
class MaiSessionScheduleStore final {
public:
    static MaiResult<std::shared_ptr<MaiSessionScheduleStore>> open(const std::string& databasePath);
    ~MaiSessionScheduleStore();

    MaiResult<MaiScheduledAgentTask> create(const std::string& sessionId, const std::string& title,
                                            const std::string& instruction, std::int64_t dueAtMs, std::int64_t nowMs,
                                            const std::string& originKey = {}, std::int64_t repeatIntervalMs = 0);
    MaiResult<std::vector<MaiScheduledAgentTask>> list(const std::string& sessionId);
    MaiResult<MaiScheduledAgentTask> update(const std::string& sessionId, const std::string& taskId,
                                            const MaiScheduledAgentTaskUpdate& changes, std::int64_t nowMs,
                                            std::int64_t expectedRevision);
    MaiError cancel(const std::string& sessionId, const std::string& taskId);
    MaiError cancelSession(const std::string& sessionId);
    MaiResult<std::vector<MaiScheduledAgentTask>> claimDue(std::int64_t nowMs, int limit = 10);
    MaiError markSubmitted(const std::string& taskId, const std::string& messageId);
    // 完成和下次时间推进在同一事务内。nowMs=0 使用当前时钟，正值供宿主传入实测完成时间。
    // 负时钟或下次时间溢出时返回错误且不改库；一次性任务仍进入 completed/failed 终态。
    MaiError markFinished(const std::string& taskId, bool succeeded, const std::string& error = {},
                          std::int64_t nowMs = 0);
    MaiError releaseBusy(const std::string& taskId);
    MaiError markInterruptedUncertain();

private:
    explicit MaiSessionScheduleStore(sqlite3* database);
    sqlite3* database_ = nullptr;
    std::mutex mutex_;
};

class MaiSessionScheduleRunner final {
public:
    using SessionCheck = std::function<bool(const std::string&)>;
    using Submit = std::function<MaiResult<std::string>(const std::string& sessionId, const std::string& instruction)>;

    MaiSessionScheduleRunner(std::shared_ptr<MaiSessionScheduleStore> store, SessionCheck exists, SessionCheck busy,
                             Submit submit);
    MaiError poll(std::int64_t nowMs);
    // nowMs 的 0/正值契约同 markFinished；只结束本 runner 正在执行的该会话任务。
    MaiError finish(const std::string& sessionId, const std::string& error = {}, std::int64_t nowMs = 0);

private:
    std::shared_ptr<MaiSessionScheduleStore> store_;
    SessionCheck exists_;
    SessionCheck busy_;
    Submit submit_;
    std::mutex mutex_;
    std::unordered_map<std::string, std::string> activeTaskBySession_;
};

// The tool operates only on context.sessionId; it never accepts an arbitrary
// Session ID or auto-approves later model/tool actions.
void registerMaiSessionScheduleTools(MaiToolRegistry& tools, std::shared_ptr<MaiSessionScheduleStore> store,
                                     const std::string& deviceName);
