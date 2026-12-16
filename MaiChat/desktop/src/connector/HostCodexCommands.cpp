// Connector commands use the CLI's live thread. Never pass a slash command
// through as an ordinary prompt or execute user-supplied shell arguments.
#include "connector/HostCodexSource.h"
#include <QDir>
#include <QProcess>
#include <QTimer>

namespace {
QJsonObject success(const QString& text) { return {{"ok", true}, {"text", text}}; }
QJsonObject failed(const QString& error) { return {{"ok", false}, {"error", error}}; }

void readDiff(QObject* owner, const QString& cwd, const QString& arg, HostCodexSource::CommandReply reply) {
    if (!arg.isEmpty() && arg != "--cached" && arg != "--staged")
        return reply(failed(QObject::tr("使用 /diff 或 /diff --cached")));
    if (!QDir::isAbsolutePath(cwd) || !QDir(cwd).exists())
        return reply(failed(QObject::tr("工作目录不可用")));
    auto* git = new QProcess(owner);
    git->setWorkingDirectory(cwd);
    git->setStandardErrorFile(QProcess::nullDevice());
    auto data = std::make_shared<QByteArray>();
    constexpr int limit = 128 * 1024;
    auto drain = [git, data] {
        const auto bytes = git->readAllStandardOutput();
        if (data->size() <= limit) data->append(bytes.left(limit + 1 - data->size()));
        if (data->size() > limit) git->kill();
    };
    QObject::connect(git, &QProcess::readyReadStandardOutput, git, drain);
    QObject::connect(git, &QProcess::errorOccurred, git, [git, reply](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        git->deleteLater();
        reply(failed(QObject::tr("无法启动 Git")));
    });
    QObject::connect(git, &QProcess::finished, git, [git, data, drain, reply](int code, QProcess::ExitStatus status) {
        drain();
        git->deleteLater();
        if (data->size() > limit)
            return reply(success(QString::fromUtf8(data->left(limit)) + QObject::tr("\n…差异已截断")));
        if (code != 0 || status != QProcess::NormalExit)
            return reply(failed(QObject::tr("读取差异失败，请检查工作目录是否为已有提交的 Git 仓库")));
        reply(success(data->isEmpty() ? QObject::tr("没有已跟踪文件的差异") : QString::fromUtf8(*data)));
    });
    QTimer::singleShot(12000, git, [git] { if (git->state() != QProcess::NotRunning) git->kill(); });
    git->start("git", {"--no-pager", "-c", "core.fsmonitor=false", "diff", "--no-ext-diff", "--no-textconv",
                       "--no-color", arg.isEmpty() ? "HEAD" : "--cached", "--"});
}
} // namespace

void HostCodexSource::runCommand(const QString& name, const QString& argument, CommandReply reply) {
    if (!connection_ || !connection_->ready() || !handler_) return reply(failed(tr("Codex 未连接")));
    const auto arg = argument.trimmed();
    if (arg.toUtf8().size() > 8192 || arg.contains(QChar::Null)) return reply(failed(tr("命令参数无效或过长")));
    if (name == "status") {
        const auto policy = !policy_ ? tr("宿主自定义") : *policy_ == Policy::FullAccess ? tr("完全访问") :
                            *policy_ == Policy::Assisted ? tr("辅助") : tr("询问");
        return reply(success(tr("状态  %1\n模型  %2\n思考强度  %3\n模式  %4\n操作权限  %5\n上下文  %6\n工作目录  %7")
            .arg(statusText().isEmpty() ? tr("空闲") : statusText(), model_.isEmpty() ? tr("宿主默认") : model_,
                 effort_.isEmpty() ? tr("默认") : effort_, collaborationMode_ == "plan" ? "Plan" :
                 collaborationMode_ == "default" ? "Build" : tr("宿主默认"), policy,
                 usage_ && !usage_->summary.empty() ? QString::fromStdString(usage_->summary) : tr("暂无用量"), workspace_)));
    }
    if (name == "diff") return readDiff(this, workspace_, arg, std::move(reply));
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
    if (!resumed_) {
        if (resuming_) return reply(failed(tr("会话正在打开，请稍后重试")));
        resuming_ = true;
        return rpc("thread/resume", {{"threadId", thread_}, {"excludeTurns", true}},
            [this, name, arg, reply](const QJsonObject& value, bool ok) {
                resuming_ = false;
                if (!ok || value["thread"].toObject()["id"] != thread_) return reply(failed(tr("无法恢复此会话")));
                resumed_ = true;
                settings(value);
                publishSettings();
                runCommand(name, arg, reply);
            });
    }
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
                outcome_.clear();
                notice_.clear();
                shells_.clear();
                itemOrder_.clear();
                liveItems_.clear();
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
            reply(success(mode == "plan" ? tr("已切换到 Plan") : tr("已切换到 Build")));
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
