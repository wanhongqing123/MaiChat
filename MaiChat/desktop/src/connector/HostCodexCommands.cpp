// Connector commands use the CLI's live thread. Never pass a slash command
// through as an ordinary prompt or execute user-supplied shell arguments.
#include "connector/HostCodexSource.h"
#include "ui/CodexStatus.h"
#include <QDir>
#include <QTimer>
#include <utility>

namespace {
QJsonObject success(const QString& text) { return {{"ok", true}, {"text", text}}; }
QJsonObject failed(const QString& error) { return {{"ok", false}, {"error", error}}; }
} // namespace

void HostCodexSource::runCommand(const QString& name, const QString& argument, CommandReply reply, Audience audience) {
    if (!connection_ || !connection_->ready()) return reply(failed(tr("Codex 未连接")));
    if (deleting_) return reply(failed(tr("此对话正在删除")));
    // A catalog-only thread has no open view. Rename its native record without
    // resuming it, changing selection or submitting a turn.
    if (name == "rename") {
        if (audience != Audience::Owner || connection_->source(thread_).get() != this)
            return reply(failed(tr("仅会话所有者可以重命名")));
        const auto title = argument.simplified();
        if (title.isEmpty() || title.size() > 96 || title.contains(QChar::Null))
            return reply(failed(tr("对话名称不能为空或超过 96 个字符")));
        if (clearing_ || renaming_ || resuming_) return reply(failed(tr("会话正在更新，请稍后重试")));
        renaming_ = true;
        // The request belongs to the connection, not to a view's lifetime.
        connection_->rpc("thread/name/set", {{"threadId", thread_}, {"name", title}},
            [self = QPointer<HostCodexSource>(this), title, reply](const QJsonObject&, bool ok) {
                if (!self || !self->connection_) return reply(failed(tr("会话已断开")));
                self->renaming_ = false;
                if (!ok) return reply(failed(tr("Codex 未确认改名，请刷新会话后重试")));
                self->applyThreadName(title);
                reply(success(tr("对话已重命名")));
            });
        return;
    }
    if (!handler_) return reply(failed(tr("Codex 未连接")));
    const auto arg = argument.trimmed();
    if (arg.toUtf8().size() > 8192 || arg.contains(QChar::Null)) return reply(failed(tr("命令参数无效或过长")));
    // A catalog row is sufficient for history, but the CLI resolves quotas
    // against a loaded thread. Resume only for an explicit owner request,
    // without selecting a window, replaying turns, or sending a prompt.
    const auto resumeCommand = [this, &name, &arg, &reply, audience] {
        if (resuming_) return reply(failed(tr("会话正在打开，请稍后重试")));
        resuming_ = true;
        return rpc("thread/resume", {{"threadId", thread_}, {"excludeTurns", true}},
            [this, name, arg, reply, audience](const QJsonObject& value, bool ok) {
                resuming_ = false;
                if (!ok || value["thread"].toObject()["id"] != thread_) return reply(failed(tr("无法恢复此会话")));
                resumed_ = true;
                settings(value);
                publishSettings();
                runCommand(name, arg, reply, audience);
            });
    };
    if (name == "mode") {
        if (!resumed_) return resumeCommand();
        if (arg.isEmpty())
            return reply({{"ok",true},{"mode",collaborationMode_.isEmpty() ? QStringLiteral("default") : collaborationMode_}});
        if (arg != "plan" && arg != "default") return reply(failed(tr("未知工作模式")));
        return runCommand(arg == "plan" ? "plan" : "build", {}, std::move(reply), audience);
    }
    if (name == "status") {
        if (!resumed_ && audience == Audience::Owner) return resumeCommand();
        CodexStatus status;
        status.version = connection_->cliVersion_;
        status.instructions = instructions_;
        status.summaries = summaries_;
        status.model = model_;
        status.effort = effort_;
        status.provider = provider_;
        status.directory = workspace_;
        status.threadName = threadName_;
        status.session = thread_;
        status.mode = collaborationMode_;
        status.policy = policy_;
        if (!questions_.isEmpty()) status.activity = "Waiting for answer";
        else if (!approvals_.isEmpty()) status.activity = "Waiting for approval";
        else if (busy()) status.activity = "Running";
        if (usage_) status.context = QString::fromStdString(usage_->summary);
        if (audience != Audience::Owner || provider_ != "openai")
            return reply(success(status.markdown()));

        // The owner requested /status on this computer or a paired account device.
        // No auth refresh, credential access, background polling or sync cache.
        // Bound the optional reads so an offline host can still show its thread.
        auto report = std::make_shared<CodexStatus>(std::move(status));
        auto done = std::make_shared<CommandReply>(std::move(reply));
        const auto finish = [this, generation = generation_, report, done] {
            if (!*done) return;
            auto complete = std::exchange(*done, {});
            if (generation_ != generation || !connection_ || !handler_) return;
            if (provider_ != report->provider || model_ != report->model)
                return complete(failed(tr("模型已切换，请重新查看状态")));
            // The usage notification can follow the resume response.
            if (usage_) report->context = QString::fromStdString(usage_->summary);
            if (!report->account.isEmpty() && report->limits.isEmpty())
                report->limits << tr("暂未获取到额度，请稍后重试 /status");
            complete(success(report->markdown()));
        };
        QTimer::singleShot(8000, this, finish);
        return rpc("account/read", {{"refreshToken", false}}, [this, report, done, finish](const QJsonObject& r, bool ok) {
            if (!*done) return;
            const auto account = r["account"].toObject();
            if (!ok || account["type"] != "chatgpt") return finish();
            report->account = account["email"].toString().trimmed();
            auto plan = account["planType"].toString().trimmed();
            if (!plan.isEmpty() && plan != "unknown") {
                plan[0] = plan[0].toUpper();
                report->account = report->account.isEmpty() ? plan : report->account + " (" + plan + ")";
            }
            rpc("account/rateLimits/read", {{"threadId", thread_}, {"excludeResetCreditDetails", true}},
                [report, done, finish](const QJsonObject& value, bool ok) {
                    if (!*done) return;
                    if (ok) {
                        const auto limits = value["rateLimits"].toObject();
                        for (const auto* key : {"primary", "secondary"}) {
                            const auto line = CodexStatus::Window::fromConnector(limits[key].toObject()).line();
                            if (!line.isEmpty()) report->limits << line;
                        }
                    }
                    finish();
                });
        });
    }
    if (name == "models" || (name == "model" && arg.isEmpty())) {
        QStringList rows;
        for (const auto& item : connection_->models_) {
            QStringList levels;
            for (const auto& level : item.efforts) levels << QString::fromStdString(level);
            const auto id = QString::fromStdString(item.id);
            rows << (id == model_ ? "✓ " : "  ") + id + "  " + levels.join(" / ");
        }
        if (rows.isEmpty()) return reply(failed(tr("宿主未返回可用模型")));
        return reply(success(rows.join('\n') + tr("\n\n/model 模型名 [思考强度]")));
    }
    if (name == "interrupt") {
        if (turn_.isEmpty()) return reply(failed(tr("没有正在运行的任务")));
        return rpc("turn/interrupt", {{"threadId", thread_}, {"turnId", turn_}}, [reply](auto, bool ok) {
            reply(ok ? success(tr("已请求中断当前任务")) : failed(tr("中断失败，请确认当前轮次")));
        });
    }
    if (name != "plan" && name != "build" && name != "compact" && name != "goal" && name != "btw" && name != "model" && name != "clear")
        return reply(failed(tr("不支持此命令，请查看 /help")));
    if (busy() && name != "btw" && name != "goal") return reply(failed(tr("请等待当前任务完成")));
    if (!resumed_) return resumeCommand();
    QJsonObject params{{"threadId", thread_}};
    if (name == "clear") {
        if (!arg.isEmpty()) return reply(failed(tr("/clear 不带参数")));
        if (fresh_) return reply(success(tr("当前会话已经为空")));
        // Revert to the prefix preceding the first turn. The durable rollout
        // changes, while the thread, workspace and MaiChat room stay intact.
        clearing_ = true;
        changed();
        const auto revision = turnRevision_;
        const auto finish = [this, reply](bool ok) {
            clearing_ = false;
            if (ok) {
                ++turnRevision_;
                usage_.reset();
                outcome_ = Status::Idle;
                notice_.clear();
                shells_.clear();
                itemOrder_.clear();
                closedItems_.clear();
                pendingAnswers_.clear();
                publish(MaiConversationUsage{});
            }
            changed();
            reply(ok ? QJsonObject{{"ok", true}, {"cleared", true}, {"text", tr("已清空当前会话")}}
                     : failed(tr("无法清空当前会话，请检查宿主版本和任务状态")));
        };
        rpc("thread/turns/list", {{"threadId", thread_}, {"sortDirection", "asc"}, {"limit", 1}},
            [this, revision, finish](const QJsonObject& value, bool ok) {
                if (!ok || !value["data"].isArray() || turnRevision_ != revision || !turn_.isEmpty())
                    return finish(false);
                const auto turns = value["data"].toArray();
                if (turns.isEmpty()) return finish(true);
                const auto first = turns.first().toObject();
                const auto before = first["id"].toString();
                if (before.isEmpty() || first["status"] == "inProgress") return finish(false);
                rpc("thread/revert", {{"threadId", thread_}, {"beforeTurnId", before}},
                    [this, finish](const QJsonObject& result, bool ok) {
                        finish(ok && result["thread"].toObject()["id"] == thread_);
                    });
            });
        return;
    }
    if (name == "plan" || name == "build") {
        if (model_.isEmpty() || !arg.isEmpty()) return reply(failed(tr("请先选择模型，模式命令不带参数")));
        const QString mode = name == "plan" ? "plan" : "default";
        QJsonObject config{{"model", model_}, {"developer_instructions", QJsonValue::Null}};
        if (!effort_.isEmpty()) config.insert("reasoning_effort", effort_);
        params.insert("collaborationMode", QJsonObject{{"mode", mode}, {"settings", config}});
        return rpc("thread/settings/update", params, [this, mode, reply](auto, bool ok) {
            if (!ok) return reply(failed(tr("宿主未接受模式变更")));
            collaborationMode_ = mode;
            reply({{"ok",true},{"mode",mode},{"text",mode == "plan" ? tr("已切换到 Plan") : tr("已切换到 Build")}});
        });
    }
    if (name == "model") {
        const auto parts = arg.simplified().split(' ');
        const auto model = parts.front().toStdString();
        const auto effort = parts.value(1).toStdString();
        if (parts.size() > 2 || !selectModel(model, effort))
            return reply(failed(tr("模型或思考强度不可用，请查看 /models")));
        return reply(success(tr("后续对话使用 %1").arg(arg)));
    }
    if (name == "compact") {
        if (!arg.isEmpty() || fresh_) return reply(failed(tr("需要已有对话，/compact 不带参数")));
        return rpc("thread/compact/start", params, [reply](auto, bool ok) {
            reply(ok ? success(tr("已请求压缩上下文")) : failed(tr("宿主未能启动压缩")));
        });
    }
    if (name == "goal") {
        QString method = "thread/goal/get";
        if (arg == "clear") method = "thread/goal/clear";
        else if (!arg.isEmpty() && arg != "status") {
            method = "thread/goal/set";
            if (arg == "pause" || arg == "resume") params.insert("status", arg == "pause" ? "paused" : "active");
            else params.insert("objective", arg);
        }
        return rpc(method, params, [reply, method](const QJsonObject& value, bool ok) {
            if (!ok) return reply(failed(tr("目标操作失败，请检查 Codex 的目标功能或当前状态")));
            const auto goal = value["goal"].toObject();
            if (method.endsWith("/clear")) return reply(success(tr("目标已清除")));
            if (goal.isEmpty()) return reply(success(tr("当前没有目标")));
            reply(success(goal["objective"].toString() + "\n" + goal["status"].toString()));
        });
    }
    // Sample the current context without inserting a second prompt into the
    // main turn. Codex validates the latest turn ID again at execution.
    if (arg.isEmpty()) return reply(failed(tr("请提供子问题")));
    params.insert("limit", 1);
    params.insert("sortDirection", "desc");
    rpc("thread/turns/list", params, [this, reply, arg](const QJsonObject& value, bool ok) {
        const auto rows = value["data"].toArray();
        const auto turn = rows.isEmpty() ? QString() : rows.first().toObject()["id"].toString();
        if (!ok || turn.isEmpty()) return reply(failed(tr("需要至少一轮会话才能使用 /btw")));
        rpc("thread/sample", {{"threadId", thread_}, {"expectedTurnId", turn}, {"prompt", arg},
                              {"allowInProgressTurn", true}, {"stream", false}},
            [reply](const QJsonObject& result, bool ok) {
                const auto answer = result["text"].toString();
                reply(ok && !answer.isEmpty() ? success(answer.left(32768)) : failed(tr("宿主没有返回子任务答案")));
            });
    });
}
