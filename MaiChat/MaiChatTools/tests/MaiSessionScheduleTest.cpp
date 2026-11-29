#include "MaiSessionSchedule.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <thread>

#include <json.hpp>
#include <sqlite3.h>

#include "MaiFilePath.h"
#include "MaiFileSystem.h"
#include "MaiIdGenerator.h"
#include "MaiTime.h"
#include "MaiScheduleTime.h"

namespace {

void require(bool value, const char* reason) {
    if (!value) {
        std::cerr << reason << '\n';
        std::exit(1);
    }
}

}  // namespace

int main() {
    const auto offset = maiParseScheduledTime("2026-10-28T09:00:00+08:00");
    const auto utc = maiParseScheduledTime("2026-10-28T01:00:00Z");
    require(offset.isOk() && utc.isOk() && offset.value() == utc.value(),
            "schedule parser changed an explicit time zone offset");
    require(!maiParseScheduledTime("2026-02-30T09:00:00+08:00").isOk() &&
                !maiParseScheduledTime("2026-10-28T09:00:00").isOk(),
            "ambiguous or invalid scheduled date was accepted");
    const MaiFilePath root =
        MaiFileSystem::temporaryDirectory().append(MaiFilePath::fromUtf8(MaiIdGenerator::generate("schedule_test_")));
    {
        require(!MaiFileSystem::createDirectories(root).hasError(), "cannot make schedule test directory");
        const auto editableStore = MaiSessionScheduleStore::open(":memory:");
        require(editableStore.isOk(), "cannot open editable schedule store");
        const std::int64_t now = 1'800'000'000'000LL;
        const auto editable = editableStore.value()->create("ses_edit", "旧标题", "旧指令", now + 60'000, now);
        require(editable.isOk() && editable.value().revision == 1, "new task has an invalid revision");
        MaiScheduledAgentTaskUpdate changes;
        changes.title = "新标题";
        changes.dueAtMs = now + 120'000;
        const auto edited =
            editableStore.value()->update("ses_edit", editable.value().id, changes, now, editable.value().revision);
        require(edited.isOk() && edited.value().revision == 2 && edited.value().instruction == "旧指令" &&
                    edited.value().dueAtMs == now + 120'000,
                "partial scheduled task update lost unchanged fields");
        require(editableStore.value()->update("ses_edit", editable.value().id, changes, now, 1).error().code() ==
                    MaiErrorCode::Busy,
                "stale task revision overwrote a newer edit");
        require(!editableStore.value()->update("ses_other", editable.value().id, changes, now, 2).isOk(),
                "another Session edited the task");
        require(editableStore.value()->claimDue(now + 60'000).value().empty(),
                "task still ran at its old execution time");
        const auto claimedEdit = editableStore.value()->claimDue(now + 120'000);
        require(claimedEdit.isOk() && claimedEdit.value().size() == 1 && claimedEdit.value()[0].title == "新标题",
                "edited task did not run once at the new time");
        require(!editableStore.value()->update("ses_edit", editable.value().id, changes, now, 2).isOk(),
                "started task was edited");

        const std::string legacyPath = root.append(MaiFilePath::fromUtf8("legacy.sqlite")).toUtf8();
        sqlite3* legacy = nullptr;
        require(sqlite3_open(legacyPath.c_str(), &legacy) == SQLITE_OK, "cannot create legacy schedule database");
        const char* legacySql =
            "CREATE TABLE maichat_scheduled_tasks("
            "id TEXT PRIMARY KEY,session_id TEXT NOT NULL,title TEXT NOT NULL,"
            "instruction TEXT NOT NULL,due_at_ms INTEGER NOT NULL,"
            "created_at_ms INTEGER NOT NULL,started_at_ms INTEGER NOT NULL DEFAULT 0,"
            "status TEXT NOT NULL,message_id TEXT NOT NULL DEFAULT '',"
            "error TEXT NOT NULL DEFAULT '',origin_key TEXT);"
            "INSERT INTO maichat_scheduled_tasks"
            "(id,session_id,title,instruction,due_at_ms,created_at_ms,status,origin_key) VALUES"
            "('schtask_legacy','ses_legacy','old','prompt',1800000060000,1800000000000,'scheduled','legacy_origin');";
        require(sqlite3_exec(legacy, legacySql, nullptr, nullptr, nullptr) == SQLITE_OK,
                "cannot seed legacy schedule database");
        sqlite3_close(legacy);
        const auto migrated = MaiSessionScheduleStore::open(legacyPath);
        require(migrated.isOk() && migrated.value()->list("ses_legacy").value()[0].revision == 1,
                "old scheduled task database did not gain revisions");
        require(migrated.value()->list("ses_legacy").value()[0].repeatIntervalMs == 0 &&
                    migrated.value()->list("ses_legacy").value()[0].lastOutcome.empty(),
                "legacy task was changed into a recurring task by migration");
        const auto legacyRetry =
            migrated.value()->create("ses_legacy", "old", "prompt", now + 60'000, now + 70'000, "legacy_origin");
        require(legacyRetry.isOk() && legacyRetry.value().id == "schtask_legacy",
                "legacy origin identity was rewritten during additive migration");
        MaiScheduledAgentTaskUpdate legacyEdit;
        legacyEdit.title = "legacy edited";
        require(migrated.value()->update("ses_legacy", "schtask_legacy", legacyEdit, now, 1).isOk() &&
                    !migrated.value()
                         ->create("ses_legacy", "old", "prompt", now + 60'000, now + 70'000, "legacy_origin")
                         .isOk(),
                "legacy origin retry no longer uses the original current-field comparison");
        const auto framed =
            editableStore.value()->create("ses_framed", "a", "bc", now + 90'000, now, "framed_origin", 60'000);
        require(framed.isOk() && !editableStore.value()
                                      ->create("ses_framed", "ab", "c", now + 90'000, now, "framed_origin", 60'000)
                                      .isOk(),
                "origin fingerprint confused differently framed title and instruction fields");
        require(!editableStore.value()->cancel("ses_framed", framed.value().id).hasError(),
                "cannot cancel field-framing fixture");

        // 使用假的时钟和本地存储，验证推进保持原锚点且跳过积压，不启动真实 Agent。
        const auto periodic = editableStore.value()->create("ses_periodic", "repeat", "fixture", now + 60'000, now,
                                                            "repeat_origin", 60'000);
        require(periodic.isOk() && periodic.value().repeatIntervalMs == 60'000,
                "ordinary API did not persist a repeat interval");
        require(editableStore.value()
                        ->create("ses_periodic", "repeat", "fixture", now + 60'000, now, "repeat_origin", 60'000)
                        .value()
                        .id == periodic.value().id,
                "recurring create retry was not idempotent");
        require(!editableStore.value()
                     ->create("ses_periodic", "repeat", "fixture", now + 60'000, now, "repeat_origin", 120'000)
                     .isOk(),
                "origin key accepted a changed repeat interval");
        for (const auto interval : {-1LL, 1LL, 59'999LL, 366LL * 86'400'000 + 1})
            require(
                !editableStore.value()->create("ses_bounds", "bad", "fixture", now + 60'000, now, {}, interval).isOk(),
                "invalid ordinary interval was accepted");
        require(editableStore.value()->claimDue(now + 60'000).value().size() == 1,
                "periodic occurrence was not claimed");
        require(!editableStore.value()->markSubmitted(periodic.value().id, "msg_repeat_one").hasError(),
                "periodic message receipt was not persisted");
        require(!editableStore.value()
                     ->markFinished(periodic.value().id, false, "fixture failure", now + 245'000)
                     .hasError(),
                "periodic failure did not finish");
        const auto afterFailure = editableStore.value()->list("ses_periodic").value().front();
        require(afterFailure.status == "scheduled" && afterFailure.dueAtMs == now + 300'000 &&
                    afterFailure.repeatIntervalMs == 60'000 && afterFailure.lastOutcome == "failed" &&
                    afterFailure.lastFinishedAtMs == now + 245'000 && afterFailure.error == "fixture failure" &&
                    afterFailure.messageId == "msg_repeat_one" && afterFailure.revision == 2,
                "periodic finish drifted, replayed backlog or lost the latest failure");
        const auto retryAfterFinish = editableStore.value()->create("ses_periodic", "repeat", "fixture", now + 60'000,
                                                                    now + 245'000, "repeat_origin", 60'000);
        require(retryAfterFinish.isOk() && retryAfterFinish.value().id == periodic.value().id &&
                    retryAfterFinish.value().dueAtMs == afterFailure.dueAtMs &&
                    retryAfterFinish.value().revision == afterFailure.revision &&
                    retryAfterFinish.value().lastOutcome == "failed" &&
                    retryAfterFinish.value().error == "fixture failure" &&
                    retryAfterFinish.value().messageId == "msg_repeat_one" &&
                    editableStore.value()->list("ses_periodic").value().size() == 1,
                "same-origin retry failed after recurrence advanced or reset its current outcome");
        require(
            !editableStore.value()
                    ->create("ses_periodic", "changed", "fixture", now + 60'000, now + 245'000, "repeat_origin", 60'000)
                    .isOk() &&
                !editableStore.value()
                     ->create("ses_periodic", "repeat", "changed", now + 60'000, now + 245'000, "repeat_origin", 60'000)
                     .isOk() &&
                !editableStore.value()
                     ->create("ses_periodic", "repeat", "fixture", afterFailure.dueAtMs, now + 245'000, "repeat_origin",
                              60'000)
                     .isOk() &&
                !editableStore.value()
                     ->create("ses_periodic", "repeat", "fixture", now + 60'000, now + 245'000, "repeat_origin",
                              120'000)
                     .isOk(),
            "same-origin retry accepted changed original title, instruction, grid point or interval");
        require(editableStore.value()->claimDue(now + 300'000).value().size() == 1 &&
                    !editableStore.value()->releaseBusy(periodic.value().id).hasError() &&
                    editableStore.value()->list("ses_periodic").value().front().messageId == "msg_repeat_one",
                "a busy periodic claim lost the previous occurrence receipt");
        require(editableStore.value()->claimDue(now + 299'999).value().empty(),
                "periodic task ran before its anchored due time");
        require(editableStore.value()->claimDue(now + 300'000).value().size() == 1 &&
                    !editableStore.value()->markSubmitted(periodic.value().id, "msg_repeat_two").hasError(),
                "next periodic occurrence could not save its own message receipt");
        require(!editableStore.value()->markFinished(periodic.value().id, true, {}, now + 300'000).hasError(),
                "second periodic occurrence did not finish");
        const auto afterSuccess = editableStore.value()->list("ses_periodic").value().front();
        require(afterSuccess.dueAtMs == now + 360'000 && afterSuccess.lastOutcome == "completed" &&
                    afterSuccess.error.empty() && afterSuccess.messageId == "msg_repeat_two",
                "periodic success did not replace the previous result");
        MaiScheduledAgentTaskUpdate stopRepeating;
        stopRepeating.repeatIntervalMs = 0;
        stopRepeating.title = "edited repeat";
        stopRepeating.instruction = "edited fixture";
        require(
            editableStore.value()
                    ->update("ses_periodic", periodic.value().id, stopRepeating, now + 301'000, afterFailure.revision)
                    .error()
                    .code() == MaiErrorCode::Busy,
            "old occurrence revision edited a newly scheduled occurrence");
        const auto onceAgain = editableStore.value()->update("ses_periodic", periodic.value().id, stopRepeating,
                                                             now + 301'000, afterSuccess.revision);
        require(onceAgain.isOk() && onceAgain.value().repeatIntervalMs == 0,
                "ordinary update could not remove recurrence");
        const auto retryAfterEdit = editableStore.value()->create("ses_periodic", "repeat", "fixture", now + 60'000,
                                                                  now + 301'000, "repeat_origin", 60'000);
        require(retryAfterEdit.isOk() && retryAfterEdit.value().id == periodic.value().id &&
                    retryAfterEdit.value().repeatIntervalMs == 0 && retryAfterEdit.value().title == "edited repeat" &&
                    retryAfterEdit.value().instruction == "edited fixture" &&
                    retryAfterEdit.value().revision == onceAgain.value().revision &&
                    retryAfterEdit.value().dueAtMs == onceAgain.value().dueAtMs,
                "original same-origin retry after edit reset the current task or created another task");
        require(!editableStore.value()->cancel("ses_periodic", periodic.value().id).hasError() &&
                    editableStore.value()->claimDue(now + 360'000).value().empty(),
                "canceled periodic task ran again");

        const auto overdue =
            editableStore.value()->create("ses_overdue", "old repeat", "fixture", now + 60'000, now, {}, 60'000);
        const auto recoveryClock = now + 60'000 + 25LL * 60 * 60 * 1000 + 1;
        require(overdue.isOk() && editableStore.value()->claimDue(recoveryClock).value().empty(),
                "periodic task replayed a missed backlog");
        const auto skipped = editableStore.value()->list("ses_overdue").value().front();
        require(skipped.status == "scheduled" && skipped.dueAtMs == now + 90'120'000 && skipped.lastOutcome.empty() &&
                    skipped.revision == 2,
                "missed periodic task did not advance to its first future anchor");
        require(editableStore.value()->claimDue(skipped.dueAtMs).value().size() == 1 &&
                    !editableStore.value()->markInterruptedUncertain().hasError() &&
                    editableStore.value()->list("ses_overdue").value().front().status == "uncertain" &&
                    editableStore.value()->claimDue(skipped.dueAtMs + 60'000).value().empty(),
                "uncertain periodic occurrence was automatically replayed");

        // 每个会话的 200 条上限不能限制多会话总量；过期推进与可执行领取分别有界。
        const auto batchStore = MaiSessionScheduleStore::open(":memory:");
        require(batchStore.isOk(), "cannot open bounded recovery fixture");
        for (int index = 0; index < 4; ++index)
            require(
                batchStore.value()
                    ->create("ses_batch_" + std::to_string(index), "expired", "fixture", now + 60'000, now, {}, 60'000)
                    .isOk(),
                "cannot create multi-Session recovery fixture");
        const auto currentTask =
            batchStore.value()->create("ses_batch_current", "current", "fixture", recoveryClock, now);
        require(currentTask.isOk(), "cannot create current recovery fixture");
        const auto recoveryBatch = batchStore.value()->claimDue(recoveryClock, 2);
        require(recoveryBatch.isOk() && recoveryBatch.value().size() == 1 &&
                    recoveryBatch.value().front().id == currentTask.value().id,
                "old periodic backlog ran or blocked a currently due task");
        int advanced = 0;
        int deferred = 0;
        for (int index = 0; index < 4; ++index) {
            const auto entry = batchStore.value()->list("ses_batch_" + std::to_string(index)).value().front();
            advanced += entry.dueAtMs > recoveryClock && entry.revision == 2 && entry.status == "scheduled";
            deferred += entry.dueAtMs == now + 60'000 && entry.revision == 1 && entry.status == "scheduled";
        }
        require(advanced == 2 && deferred == 2, "one poll exceeded its expired recurrence batch limit");
        require(batchStore.value()->claimDue(recoveryClock, 2).value().empty(),
                "remaining expired periodic tasks were executed as catch-up work");
        for (int index = 0; index < 4; ++index)
            require(
                batchStore.value()->list("ses_batch_" + std::to_string(index)).value().front().dueAtMs > recoveryClock,
                "successive polls did not advance the remaining expired batch");
        const auto cutoffTask =
            batchStore.value()->create("ses_batch_cutoff", "cutoff", "fixture", now + 60'000, now, {}, 60'000);
        const auto atCutoff = batchStore.value()->claimDue(now + 60'000 + 24LL * 60 * 60 * 1000, 1);
        require(cutoffTask.isOk() && atCutoff.isOk() && atCutoff.value().size() == 1 &&
                    atCutoff.value().front().id == cutoffTask.value().id,
                "the exact 24-hour catch-up boundary was skipped");

        const auto clockMax = std::numeric_limits<std::int64_t>::max();
        require(!editableStore.value()
                     ->create("ses_overflow", "clock", "fixture", clockMax, clockMax - 500, {}, 60'000)
                     .isOk(),
                "future-time validation overflowed");
        const auto overflowTask = editableStore.value()->create("ses_overflow", "clock", "fixture", clockMax - 2'000,
                                                                clockMax - 60'000, {}, 60'000);
        require(overflowTask.isOk() && editableStore.value()->claimDue(clockMax - 2'000).value().size() == 1 &&
                    editableStore.value()->markFinished(overflowTask.value().id, true, {}, clockMax).hasError() &&
                    editableStore.value()->list("ses_overflow").value().front().status == "started",
                "overflowing recurrence partially advanced persistent state");

        const std::string path = root.append(MaiFilePath::fromUtf8("tasks.sqlite")).toUtf8();
        const auto opened = MaiSessionScheduleStore::open(path);
        require(opened.isOk(), "cannot open schedule store");
        const auto store = opened.value();
        const auto task = store->create("ses_owner", "检查构建", "检查测试并总结", now + 60'000, now);
        require(task.isOk() && task.value().status == "scheduled", "could not schedule task");
        const auto idempotent =
            store->create("ses_idempotent", "同一请求", "只执行一次", now + 300'000, now, "message:part");
        const auto retried =
            store->create("ses_idempotent", "同一请求", "只执行一次", now + 300'000, now + 310'000, "message:part");
        require(idempotent.isOk() && retried.isOk() && idempotent.value().id == retried.value().id,
                "retried Agent tool call created a duplicate scheduled task");
        require(!store->create("ses_idempotent", "同一请求", "不同内容", now + 300'000, now, "message:part").isOk(),
                "one task request ID accepted different content");
        require(!store->cancel("ses_idempotent", idempotent.value().id).hasError(),
                "idempotent test task could not be removed");
        require(!store->create("ses_owner", "bad", "prompt", now - 1, now).isOk(), "past task was scheduled");
        require(store->list("ses_other").value().empty(), "task leaked to another Session");
        require(store->claimDue(now + 59'000).value().empty(), "task ran before its due time");
        const auto second = MaiSessionScheduleStore::open(path);
        require(second.isOk(), "cannot open concurrent schedule store");
        std::optional<MaiResult<std::vector<MaiScheduledAgentTask>>> firstResult;
        std::optional<MaiResult<std::vector<MaiScheduledAgentTask>>> secondResult;
        std::thread firstClaim([&] { firstResult.emplace(store->claimDue(now + 60'000)); });
        std::thread secondClaim([&] { secondResult.emplace(second.value()->claimDue(now + 60'000)); });
        firstClaim.join();
        secondClaim.join();
        require(firstResult.has_value() && secondResult.has_value(), "concurrent claims did not finish");
        const auto& first = firstResult.value();
        const auto& competing = secondResult.value();
        require(first.isOk() && competing.isOk() && first.value().size() + competing.value().size() == 1,
                "two owner runners claimed the same task");
        require(store->cancel("ses_owner", task.value().id).hasError(), "started task was canceled");
        require(!store->markSubmitted(task.value().id, "msg_one").hasError(), "submitted message ID was not saved");
        require(!store->releaseBusy(task.value().id).hasError() &&
                    store->list("ses_owner").value().front().status == "started" &&
                    store->markSubmitted(task.value().id, "msg_duplicate").hasError(),
                "a submitted occurrence was released or its receipt overwritten");
        require(!store->markFinished(task.value().id, true).hasError(), "completed status was not saved");
        require(store->list("ses_owner").value()[0].status == "completed", "completed task is missing from Session");

        const auto busy = store->create("ses_owner", "忙碌", "稍后执行", now + 70'000, now);
        require(busy.isOk(), "busy task was not saved");
        require(store->claimDue(now + 70'000).value().size() == 1, "busy task was not claimed");
        require(!store->releaseBusy(busy.value().id).hasError() && store->claimDue(now + 80'000).value().size() == 1,
                "busy Session could not retry its unsubmitted task");
        require(
            !store->markInterruptedUncertain().hasError() && store->list("ses_owner").value()[0].status == "uncertain",
            "interrupted task could be submitted twice");

        const auto expired = store->create("ses_owner", "过期", "不要执行", now + 100'000, now);
        require(expired.isOk(), "expired fixture was not created");
        require(store->claimDue(now + 100'000 + 24LL * 60 * 60 * 1000 + 1).value().empty(),
                "task beyond its catch-up window ran");
        require(store->list("ses_owner").value()[0].status == "missed", "old task was not marked missed");

        MaiToolRegistry tools;
        registerMaiSessionScheduleTools(tools, store, "Mac");
        require(tools.specs().size() == 4, "schedule tool registry is incomplete");
        MaiToolContext context;
        context.sessionId = "ses_owner";
        auto* create = tools.findForModel("maichat_session_task_create");
        auto* list = tools.findForModel("maichat_session_task_list");
        auto* update = tools.findForModel("maichat_session_task_update");
        auto* cancel = tools.findForModel("maichat_session_task_cancel");
        for (MaiTool* tool : {create, list, update, cancel})
            require(tool && nlohmann::json::parse(tool->parametersSchema()).is_object(),
                    "scheduled task schema is invalid");
        require(create && list && update && cancel && create->requiresPerCallApproval("{}") &&
                    !list->requiresApproval("{}") && update->requiresPerCallApproval("{}") &&
                    cancel->requiresPerCallApproval("{}"),
                "schedule approval contract is wrong");
        const auto repeatingToolTask = create->execute(
            nlohmann::json{{"title", "interval task"},
                           {"instruction", "check fixture"},
                           {"execute_at", MaiTime::formatIso8601Utc(MaiTime::getCurrentTime() + 60'000)},
                           {"repeat_interval_seconds", 60}}
                .dump(),
            context);
        require(!repeatingToolTask.hasError(), "Agent tool rejected a fixed repeat interval");
        require(nlohmann::json::parse(repeatingToolTask.output())["repeat_interval_seconds"] == 60,
                "Agent tool omitted the persisted repeat interval");
        const auto repeatToolId = nlohmann::json::parse(repeatingToolTask.output())["task_id"];
        require(!update
                     ->execute(
                         nlohmann::json{
                             {"task_id", repeatToolId}, {"expected_revision", 1}, {"repeat_interval_seconds", 120}}
                             .dump(),
                         context)
                     .hasError(),
                "model tool could not update only the repeat interval");
        for (const nlohmann::json invalidInterval :
             {nlohmann::json(-1), nlohmann::json(59), nlohmann::json(60.0), nlohmann::json("60"),
              nlohmann::json(31'622'401), nlohmann::json(std::numeric_limits<std::uint64_t>::max())}) {
            require(create
                        ->execute(nlohmann::json{{"title", "bad interval"},
                                                 {"instruction", "fixture"},
                                                 {"execute_at",
                                                  MaiTime::formatIso8601Utc(MaiTime::getCurrentTime() + 60'000)},
                                                 {"repeat_interval_seconds", invalidInterval}}
                                      .dump(),
                                  context)
                        .hasError(),
                    "model create accepted a non-integer or out-of-range interval");
            require(update
                        ->execute(nlohmann::json{{"task_id", repeatToolId},
                                                 {"expected_revision", 2},
                                                 {"repeat_interval_seconds", invalidInterval}}
                                      .dump(),
                                  context)
                        .hasError(),
                    "model update accepted a non-integer or out-of-range interval");
        }
        for (int index = 0; index < 35; ++index)
            require(
                store->create("ses_page", "task " + std::to_string(index), "check", now + 120'000 + index * 1000, now)
                    .isOk(),
                "could not seed paged task list");
        MaiToolContext pageContext;
        pageContext.sessionId = "ses_page";
        const auto page = list->execute(R"({"offset":30,"limit":10})", pageContext);
        require(!page.hasError() && nlohmann::json::parse(page.output())["tasks"].size() == 5 &&
                    nlohmann::json::parse(page.output())["tasks"][4]["title"] == "task 0",
                "scheduled task beyond the first page cannot be selected for an edit");
        const auto scheduled = create->execute(
            nlohmann::json{{"title", "明日检查"},
                           {"instruction", "检查 Agent 输出"},
                           {"execute_at", MaiTime::formatIso8601Utc(MaiTime::getCurrentTime() + 60'000)}}
                .dump(),
            context);
        require(!scheduled.hasError(), "Agent tool could not schedule a real-time task");
        const auto created = nlohmann::json::parse(scheduled.output());
        const auto changed = update->execute(
            nlohmann::json{{"task_id", created["task_id"]},
                           {"expected_revision", created["revision"]},
                           {"execute_at", MaiTime::formatIso8601Utc(MaiTime::getCurrentTime() + 180'000)}}
                .dump(),
            context);
        require(!changed.hasError() && nlohmann::json::parse(changed.output())["revision"] == 2,
                "Agent tool did not update a scheduled task");
        require(update
                    ->execute(nlohmann::json{{"task_id", created["task_id"]},
                                             {"expected_revision", created["revision"]},
                                             {"title", "过期修改"}}
                                  .dump(),
                              context)
                    .hasError(),
                "Agent tool accepted a stale scheduled task revision");
        require(!list->execute("{}", context).hasError(), "Agent tool could not list Session tasks");
        context.sessionId = "ses_other";
        require(
            update
                ->execute(
                    nlohmann::json{{"task_id", created["task_id"]}, {"expected_revision", 2}, {"title", "跨会话修改"}}
                        .dump(),
                    context)
                .hasError(),
            "another Session used the Agent tool to edit a task");
        require(cancel->execute(nlohmann::json{{"task_id", created["task_id"]}}.dump(), context).hasError(),
                "another Session canceled the task");
        context.sessionId = "ses_owner";
        require(!cancel->execute(nlohmann::json{{"task_id", created["task_id"]}}.dump(), context).hasError(),
                "Agent tool could not cancel its Session task");

        const auto runnerStore = MaiSessionScheduleStore::open(":memory:");
        require(runnerStore.isOk(), "cannot open scheduler test store");
        const auto due = runnerStore.value()->create("ses_runner", "到点", "执行一次", now + 5'000, now);
        require(due.isOk(), "runner task was not saved");
        int submitted = 0;
        bool runnerBusy = true;
        MaiSessionScheduleRunner runner(
            runnerStore.value(), [](const std::string& session) { return session == "ses_runner"; },
            [&](const std::string&) { return runnerBusy; },
            [&](const std::string& session, const std::string& instruction) -> MaiResult<std::string> {
                require(session == "ses_runner" && instruction == "执行一次",
                        "runner routed the wrong Session instruction");
                ++submitted;
                return std::string("msg_scheduled");
            });
        require(!runner.poll(now + 5'000).hasError() && submitted == 0, "runner submitted while Session was busy");
        runnerBusy = false;
        require(!runner.poll(now + 6'000).hasError() && submitted == 1,
                "runner did not submit the due instruction once");
        require(!runner.poll(now + 7'000).hasError() && submitted == 1, "runner submitted the same instruction twice");
        require(!runner.finish("ses_runner").hasError() &&
                    runnerStore.value()->list("ses_runner").value()[0].status == "completed",
                "runner did not record the completed turn");

        const auto repeatRunnerStore = MaiSessionScheduleStore::open(":memory:");
        require(repeatRunnerStore.isOk(), "cannot open periodic runner fixture");
        const auto runnerRepeat = repeatRunnerStore.value()->create("ses_repeat_runner", "periodic", "fixture",
                                                                    now + 60'000, now, {}, 60'000);
        require(runnerRepeat.isOk(), "cannot create periodic runner fixture");
        int repeatSubmits = 0;
        MaiSessionScheduleRunner periodicRunner(
            repeatRunnerStore.value(), [](const std::string&) { return true; },
            [](const std::string&) { return false; },
            [&](const std::string&, const std::string&) -> MaiResult<std::string> {
                ++repeatSubmits;
                return std::string("msg_repeat_") + std::to_string(repeatSubmits);
            });
        require(!periodicRunner.poll(now + 65'000).hasError() && repeatSubmits == 1 &&
                    !periodicRunner.poll(now + 300'000).hasError() && repeatSubmits == 1,
                "a long recurring occurrence overlapped another occurrence");
        require(periodicRunner.finish("ses_repeat_runner", {}, -1).hasError() &&
                    !periodicRunner.finish("ses_repeat_runner", {}, now + 305'000).hasError(),
                "a failed finish persistence discarded the active occurrence association");
        require(repeatRunnerStore.value()->list("ses_repeat_runner").value().front().dueAtMs == now + 360'000 &&
                    !periodicRunner.poll(now + 359'999).hasError() && repeatSubmits == 1 &&
                    !periodicRunner.poll(now + 360'000).hasError() && repeatSubmits == 2,
                "periodic runner replayed backlog or lost its next occurrence");
        require(!periodicRunner.finish("ses_repeat_runner", "fixture failure", now + 361'000).hasError() &&
                    repeatRunnerStore.value()->list("ses_repeat_runner").value().front().status == "scheduled" &&
                    repeatRunnerStore.value()->list("ses_repeat_runner").value().front().lastOutcome == "failed",
                "periodic runner failure stopped recurrence or hid the latest outcome");
        require(!repeatRunnerStore.value()->cancelSession("ses_repeat_runner").hasError() &&
                    !periodicRunner.poll(now + 420'000).hasError() && repeatSubmits == 2,
                "deleted Session retained recurring work");

        const std::string repeatPath = root.append(MaiFilePath::fromUtf8("periodic.sqlite")).toUtf8();
        const auto persistedRepeat = MaiSessionScheduleStore::open(repeatPath);
        const auto diskTask = persistedRepeat.value()->create("ses_disk_repeat", "disk", "fixture", now + 60'000, now,
                                                              "disk_repeat_origin", 366LL * 86'400'000);
        require(diskTask.isOk() && persistedRepeat.value()->claimDue(now + 60'000).value().size() == 1 &&
                    !persistedRepeat.value()->markSubmitted(diskTask.value().id, "msg_disk").hasError() &&
                    !persistedRepeat.value()
                         ->markFinished(diskTask.value().id, false, "persisted failure", now + 61'000)
                         .hasError(),
                "cannot finish persisted recurring fixture");
        const auto reopenedRepeat = MaiSessionScheduleStore::open(repeatPath);
        require(reopenedRepeat.isOk(), "cannot reopen recurring fixture");
        const auto diskRoundtrip = reopenedRepeat.value()->list("ses_disk_repeat").value().front();
        require(diskRoundtrip.repeatIntervalMs == 366LL * 86'400'000 &&
                    diskRoundtrip.dueAtMs == now + 60'000 + 366LL * 86'400'000 &&
                    diskRoundtrip.lastOutcome == "failed" && diskRoundtrip.error == "persisted failure" &&
                    diskRoundtrip.lastFinishedAtMs == now + 61'000 && diskRoundtrip.messageId == "msg_disk",
                "reopened recurrence lost its next time or latest result");
        const auto diskRetry = reopenedRepeat.value()->create("ses_disk_repeat", "disk", "fixture", now + 60'000,
                                                              now + 61'000, "disk_repeat_origin", 366LL * 86'400'000);
        require(diskRetry.isOk() && diskRetry.value().id == diskTask.value().id &&
                    diskRetry.value().dueAtMs == diskRoundtrip.dueAtMs &&
                    reopenedRepeat.value()->list("ses_disk_repeat").value().size() == 1,
                "immutable create identity did not survive reopening the schedule database");
    }
    MaiFileSystem::removeRecursively(root);
}
