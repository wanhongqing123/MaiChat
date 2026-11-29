#include "MaiSessionTaskManagement.h"

#include <algorithm>
#include <limits>
#include <set>
#include <json.hpp>

#include "MaiSessionSchedule.h"

namespace {
using Json = nlohmann::json;
constexpr std::int64_t kSafeInteger = 9007199254740991LL;
constexpr std::size_t kResultBudget = 48 * 1024;

bool identity(const Json& value) {
    if (!value.is_string()) return false;
    return maiIsSessionTaskManagementIdentity(value.get_ref<const std::string&>());
}

bool integer(const Json& value, std::int64_t minimum, std::int64_t maximum, std::int64_t& out) {
    if (!value.is_number_integer()) return false;
    if (value.is_number_unsigned()) {
        const auto number = value.get<std::uint64_t>();
        if (number > std::uint64_t(maximum)) return false;
        out = std::int64_t(number);
    } else
        out = value.get<std::int64_t>();
    return out >= minimum && out <= maximum;
}

Json metadata(const MaiScheduledAgentTask& task) {
    // Provider errors can be large. This is an explicitly marked display
    // projection; instruction reads below preserve every original source byte.
    std::size_t length = std::min<std::size_t>(task.error.size(), 4096);
    while (length < task.error.size() && length && (static_cast<unsigned char>(task.error[length]) & 0xc0) == 0x80)
        --length;
    return {{"task_id", task.id},
            {"title", task.title},
            {"status", task.status},
            {"revision", task.revision},
            {"execute_at_utc_ms", task.dueAtMs},
            {"repeat_interval_seconds", task.repeatIntervalMs / 1000},
            {"last_finished_at_utc_ms", task.lastFinishedAtMs},
            {"last_outcome", task.lastOutcome},
            {"error", task.error.substr(0, length)},
            {"error_truncated", length != task.error.size()},
            {"message_id", task.messageId}};
}

std::string base64(const std::string& source, std::size_t offset, std::size_t count) {
    static constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string result;
    result.reserve((count + 2) / 3 * 4);
    for (std::size_t i = 0; i < count; i += 3) {
        const auto a = static_cast<unsigned char>(source[offset + i]);
        const auto b = i + 1 < count ? static_cast<unsigned char>(source[offset + i + 1]) : 0;
        const auto c = i + 2 < count ? static_cast<unsigned char>(source[offset + i + 2]) : 0;
        result += alphabet[a >> 2];
        result += alphabet[((a & 3) << 4) | (b >> 4)];
        result += i + 1 < count ? alphabet[((b & 15) << 2) | (c >> 6)] : '=';
        result += i + 2 < count ? alphabet[c & 63] : '=';
    }
    return result;
}
}  // namespace

bool maiIsSessionTaskManagementOperation(const std::string& operation) {
    return operation == "session_task_list" || operation == "session_task_get" || operation == "session_task_create" ||
           operation == "session_task_update" || operation == "session_task_cancel";
}

bool maiIsSessionTaskManagementIdentity(const std::string& value) {
    return !value.empty() && value.size() <= 128 && std::all_of(value.begin(), value.end(), [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    });
}

std::string maiManageSessionTasks(const std::shared_ptr<MaiSessionScheduleStore>& store, const std::string& sessionId,
                                  const std::string& requestJson, std::int64_t nowMs) {
    Json response{{"ok", false}, {"requestId", ""}, {"session_id", ""}};
    if (identity(Json(sessionId))) response["session_id"] = sessionId;
    const auto failure = [&](MaiErrorCode code, const std::string& message) {
        Json value{{"ok", false}, {"requestId", response["requestId"]}, {"session_id", response["session_id"]}};
        value["errorCode"] = maiErrorCodeToString(code);
        value["error"] = message;
        return value.dump(-1, ' ', false, Json::error_handler_t::replace);
    };
    // This bound applies before parsing and also protects ordinary local callers.
    if (requestJson.size() >= 64 * 1024)
        return failure(MaiErrorCode::InvalidInput, "Task request exceeds the byte budget.");
    const Json request = Json::parse(requestJson, nullptr, false);
    if (!request.is_object()) return failure(MaiErrorCode::InvalidInput, "Task request must be an object.");
    if (request.contains("requestId") && identity(request["requestId"])) response["requestId"] = request["requestId"];
    if (response["session_id"] == "" || response["requestId"] == "" || !request.contains("action") ||
        !request["action"].is_string())
        return failure(MaiErrorCode::InvalidInput, "A valid Session, request ID and task action are required.");
    const std::string operation = request["action"];
    if (!maiIsSessionTaskManagementOperation(operation))
        return failure(MaiErrorCode::InvalidInput, "Unknown task operation.");
    std::set<std::string> allowed{"action", "requestId"};
    if (operation == "session_task_list")
        allowed.insert({"offset", "limit"});
    else if (operation == "session_task_get")
        allowed.insert({"task_id", "expected_revision", "instruction_offset_bytes", "instruction_limit_bytes"});
    else if (operation == "session_task_create")
        allowed.insert({"title", "instruction", "execute_at_utc_ms", "repeat_interval_seconds"});
    else if (operation == "session_task_update")
        allowed.insert(
            {"task_id", "expected_revision", "title", "instruction", "execute_at_utc_ms", "repeat_interval_seconds"});
    else
        allowed.insert("task_id");
    for (const auto& field : request.items())
        if (!allowed.count(field.key())) return failure(MaiErrorCode::InvalidInput, "Unknown task request field.");
    if (!store) return failure(MaiErrorCode::NotConfigured, "Scheduled Session tasks are unavailable on this device.");
    response["ok"] = true;
    response["requires_owner_app_running"] = true;
    const auto encoded = [&]() {
        const std::string value = response.dump(-1, ' ', false, Json::error_handler_t::replace);
        return value.size() < kResultBudget
                   ? value
                   : failure(MaiErrorCode::InvalidInput, "Task response exceeds the byte budget.");
    };
    if (operation == "session_task_list") {
        std::int64_t offset = 0, limit = 10;
        if ((request.contains("offset") && !integer(request["offset"], 0, 200, offset)) ||
            (request.contains("limit") && !integer(request["limit"], 1, 50, limit)))
            return failure(MaiErrorCode::InvalidInput, "Task list bounds are invalid.");
        const auto listed = store->list(sessionId);
        if (!listed) return failure(listed.error().code(), listed.error().message());
        const auto& tasks = listed.value();
        response["tasks"] = Json::array();
        std::size_t next = std::min<std::size_t>(std::size_t(offset), tasks.size());
        for (; next < tasks.size() && response["tasks"].size() < std::size_t(limit); ++next) {
            response["tasks"].push_back(metadata(tasks[next]));
            // Leave room for pagination fields and the outer relay envelope.
            if (response.dump(-1, ' ', false, Json::error_handler_t::replace).size() >= kResultBudget - 256) {
                response["tasks"].erase(response["tasks"].end() - 1);
                break;
            }
        }
        if (response["tasks"].empty() && next < tasks.size())
            return failure(MaiErrorCode::InvalidInput, "Task metadata exceeds the byte budget.");
        response["has_more"] = next < tasks.size();
        response["next_offset"] = next < tasks.size() ? next : 0;
        return encoded();
    }
    std::string taskId;
    if (operation != "session_task_create") {
        if (!request.contains("task_id") || !identity(request["task_id"]))
            return failure(MaiErrorCode::InvalidInput, "A valid task ID is required.");
        taskId = request["task_id"];
    }
    if (operation == "session_task_get") {
        std::int64_t offset = 0, limit = 4096, revision = 0;
        if ((request.contains("instruction_offset_bytes") &&
             !integer(request["instruction_offset_bytes"], 0, 16384, offset)) ||
            (request.contains("instruction_limit_bytes") &&
             !integer(request["instruction_limit_bytes"], 1, 4096, limit)) ||
            (request.contains("expected_revision") &&
             !integer(request["expected_revision"], 1, kSafeInteger, revision)) ||
            (offset && !revision))
            return failure(MaiErrorCode::InvalidInput, "Task instruction page bounds or revision are invalid.");
        const auto listed = store->list(sessionId);
        if (!listed) return failure(listed.error().code(), listed.error().message());
        const auto& tasks = listed.value();
        const auto found =
            std::find_if(tasks.begin(), tasks.end(), [&](const auto& task) { return task.id == taskId; });
        if (found == tasks.end()) return failure(MaiErrorCode::NotFound, "Task was not found in this Session.");
        if (revision && revision != found->revision)
            return failure(MaiErrorCode::Busy, "Task changed; read its instruction from the first page.");
        if (std::size_t(offset) > found->instruction.size())
            return failure(MaiErrorCode::InvalidInput, "Task instruction offset exceeds its size.");
        response["task"] = metadata(*found);
        const auto count = std::min<std::size_t>(std::size_t(limit), found->instruction.size() - std::size_t(offset));
        response["instruction_base64"] = base64(found->instruction, std::size_t(offset), count);
        response["instruction_offset_bytes"] = offset;
        response["instruction_total_bytes"] = found->instruction.size();
        response["complete"] = std::size_t(offset) + count == found->instruction.size();
        response["next_offset_bytes"] = response["complete"] == true ? 0 : std::size_t(offset) + count;
        return encoded();
    }
    if (operation == "session_task_cancel") {
        const auto canceled = store->cancel(sessionId, taskId);
        if (canceled) return failure(canceled.code(), canceled.message());
        response["task_id"] = taskId;
        response["status"] = "canceled";
        return encoded();
    }
    const bool creating = operation == "session_task_create";
    MaiScheduledAgentTaskUpdate changes;
    for (const char* field : {"title", "instruction"}) {
        if (!request.contains(field)) {
            if (creating) return failure(MaiErrorCode::InvalidInput, "Task title and instruction are required.");
            continue;
        }
        if (!request[field].is_string())
            return failure(MaiErrorCode::InvalidInput, "Task text fields must be strings.");
        if (std::string(field) == "title")
            changes.title = request[field].get<std::string>();
        else
            changes.instruction = request[field].get<std::string>();
    }
    std::int64_t due = 0, seconds = 0, revision = 0;
    if (request.contains("execute_at_utc_ms")) {
        if (!integer(request["execute_at_utc_ms"], 1, kSafeInteger, due))
            return failure(MaiErrorCode::InvalidInput, "Execution time must be safe integer UTC milliseconds.");
        changes.dueAtMs = due;
    } else if (creating)
        return failure(MaiErrorCode::InvalidInput, "Task execution time is required.");
    if (request.contains("repeat_interval_seconds")) {
        if (!integer(request["repeat_interval_seconds"], 0, 31622400, seconds) || (seconds && seconds < 60))
            return failure(MaiErrorCode::InvalidInput, "Repeat interval must be zero or 60 through 31622400 seconds.");
        changes.repeatIntervalMs = seconds * 1000;
    }
    if (!creating &&
        (!request.contains("expected_revision") || !integer(request["expected_revision"], 1, kSafeInteger, revision)))
        return failure(MaiErrorCode::InvalidInput, "Task update requires its current revision.");
    const std::string origin = "ui:" + sessionId + ":" + response["requestId"].get<std::string>();
    if (creating && origin.size() > 256)
        return failure(MaiErrorCode::InvalidInput, "Task creation identity is too long.");
    const auto changed = creating ? store->create(sessionId, *changes.title, *changes.instruction, due, nowMs, origin,
                                                  changes.repeatIntervalMs.value_or(0))
                                  : store->update(sessionId, taskId, changes, nowMs, revision);
    if (!changed) return failure(changed.error().code(), changed.error().message());
    response["task"] = metadata(changed.value());
    return encoded();
}
