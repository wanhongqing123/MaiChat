#include "connector/AntigravitySession.h"
#include "connector/ConnectorTools.h"
#include "connector/ConnectorMcp.h"
#include "agent/DesktopTextCapsule.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QUuid>
#include <utility>
#include <algorithm>

namespace {
QString uniqueId() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QJsonObject canceled() { return {{"outcome", QJsonObject{{"outcome", "cancelled"}}}}; }
}

AntigravitySession::AntigravitySession() {
    timeout_.setSingleShot(true);
    connect(&timeout_, &QTimer::timeout, this, [this] { fail(tr("Google 连接超时，请重试。")); });
    connect(&process_, &QProcess::readyReadStandardOutput, this, &AntigravitySession::receive);
    connect(&process_, &QProcess::errorOccurred, this, [this](auto) {
        if (!retiring_) fail(tr("无法运行 Antigravity CLI，请检查安装版本。"));
    });
    connect(&process_, &QProcess::finished, this, [this] {
        if (retiring_) {
            retiring_ = false;
            process_.readAllStandardOutput();
            buffer_.clear();
            // Leave QProcess::finished before starting the replacement worker.
            QTimer::singleShot(0, this, &AntigravitySession::launch);
            return;
        }
        receive();
        fail(tr("Antigravity 已退出，请重新连接。"));
    });
    // stderr can contain sign-in details. Never log it or parse it as protocol data.
    process_.setStandardErrorFile(QProcess::nullDevice());
}

AntigravitySession::~AntigravitySession() {
    stopped_ = true;
    unbindTools();
    process_.disconnect(this);
    process_.closeWriteChannel();
    if (process_.state() != QProcess::NotRunning && !process_.waitForFinished(350)) {
        process_.kill();
        process_.waitForFinished(1500);
    }
}

void AntigravitySession::start(const QString& program, const QString& workspace, const QString& resumeId) {
    workspace_ = workspace;
    session_ = resumeId;
    process_.setProgram(program);
    process_.setWorkingDirectory(workspace);
    connect(&process_, &QProcess::started, this, [this] {
        init_ = request("initialize", {{"protocolVersion", 1}, {"clientCapabilities", QJsonObject{}},
                                       {"clientInfo", QJsonObject{{"name","maichat"},{"version","1"}}}});
    });
    launch();
}

void AntigravitySession::launch() {
    if (stopped_) return;
    QStringList args{"acp", "--process-per-session"};
    if (requestedPermission_ == "turbo") args.append("--dangerously-skip-permissions");
    if (requestedPermission_ == "sandbox") args.append("--sandbox");
    process_.setArguments(args);
    timeout_.start(30000);
    process_.start();
}

bool AntigravitySession::selectPermission(const QString& value) {
    if (!ready_ || !canReload_ || stopped_ || busy() || !pending_.isEmpty() || !decisions_.isEmpty() ||
        value == permission_ || (value != "inherit" && value != "sandbox" && value != "turbo")) return false;
    // ACP exposes these as startup flags. Retire only this idle worker, retaining
    // its session ID, event stream, draft, history and existing local grants.
    requestedPermission_ = value;
    restoreStep_ = 0;
    restoreModel_ = model_.current;
    restoreEffort_ = effort_.current;
    restoreMode_ = mode_.current;
    model_ = effort_ = mode_ = {};
    ready_ = false;
    reloading_ = retiring_ = true;
    if (mcp_) mcp_->detach(this);
    attached_ = false;
    publish(capabilities());
    if (changed) changed();
    process_.closeWriteChannel();
    QTimer::singleShot(1000, this, [this, generation = serial_] {
        if (retiring_ && generation == serial_) process_.kill();
    });
    return true;
}

void AntigravitySession::restoreSettings() {
    // A load can reset CLI options. Restore only advertised choices, in order,
    // since the available effort levels depend on the selected model.
    if (restoreStep_ == 0) {
        ++restoreStep_;
        if (model_.current != restoreModel_ && select(model_, restoreModel_, {})) return;
    }
    if (restoreStep_ == 1) {
        ++restoreStep_;
        if (model_.current == restoreModel_ && effort_.current != restoreEffort_ &&
            select(effort_, restoreEffort_, {})) return;
    }
    if (restoreStep_ == 2) {
        ++restoreStep_;
        if (mode_.current != restoreMode_ && select(mode_, restoreMode_, {})) return;
    }
    reloading_ = false;
    publishSettings();
    if (changed) changed();
    if (settingsReset && ((!restoreModel_.isEmpty() && model_.current != restoreModel_) ||
        (!restoreMode_.isEmpty() && mode_.current != restoreMode_) ||
        (!restoreEffort_.isEmpty() && effort_.current != restoreEffort_))) settingsReset();
}

void AntigravitySession::login() {
    if (!loginAvailable_ || signingIn_ || stopped_ || ready_) return;
    signingIn_ = true;
    timeout_.start(180000);
    auth_ = request("authenticate", {{"methodId","oauth-personal"}});
}

void AntigravitySession::begin() {
    QJsonObject params{{"cwd", QDir::toNativeSeparators(workspace_)}, {"mcpServers", QJsonArray{}}};
    if (tools_ && mcp_) {
        const auto route = attachTools();
        attached_ = !route.isEmpty();
        if (attached_) params["mcpServers"] = QJsonArray{route};
    }
    if (!session_.isEmpty()) params["sessionId"] = session_;
    timeout_.start(30000);
    opening_ = request(session_.isEmpty() ? "session/new" : "session/load", params);
}

bool AntigravitySession::write(QJsonObject frame) {
    frame["jsonrpc"] = "2.0";
    const auto data = QJsonDocument(frame).toJson(QJsonDocument::Compact) + '\n';
    return !stopped_ && process_.write(data) == data.size();
}

int AntigravitySession::request(const QString& method, QJsonObject params) {
    const int id = ++serial_;
    if (!write({{"id",id},{"method",method},{"params",params}})) {
        QTimer::singleShot(0, this, [this] { fail(tr("无法写入 Google 连接。")); });
        return 0;
    }
    return id;
}

void AntigravitySession::receive() {
    if (retiring_) { process_.readAllStandardOutput(); return; }
    buffer_.append(process_.readAllStandardOutput());
    // ACP frames may straddle reads, including inside a UTF-8 character.
    constexpr int limit = 16 * 1024 * 1024;
    while (!stopped_) {
        const auto end = buffer_.indexOf('\n');
        if (end > limit || (end < 0 && buffer_.size() > limit)) return fail(tr("Google 返回的数据过大。"));
        if (end < 0) break;
        const auto line = buffer_.left(end).trimmed();
        buffer_.remove(0, end + 1);
        if (line.isEmpty()) continue;
        const auto frame = QJsonDocument::fromJson(line).object();
        if (frame["jsonrpc"] != "2.0") return fail(tr("当前程序不支持 ACP，请检查版本。"));
        handle(frame);
    }
}

void AntigravitySession::handle(const QJsonObject& frame) {
    const auto method = frame["method"].toString();
    const auto params = frame["params"].toObject();
    if (!method.isEmpty()) {
        if (method == "session/request_permission" && frame.contains("id")) return question(frame);
        if (frame.contains("id")) {
            write({{"id",frame["id"]},{"error",QJsonObject{{"code",-32601},{"message","Unsupported method"}}}});
        } else if (method == "session/update" && !session_.isEmpty() && params["sessionId"] == session_) {
            update(params["update"].toObject());
        }
        return;
    }
    const auto id = frame["id"].toInt();
    if (!id) return;
    const auto result = frame["result"].toObject();
    const auto error = frame["error"].toObject();
    if (id == init_) {
        init_ = 0;
        if (result["protocolVersion"] != 1) return fail(tr("当前版本不支持 ACP 1。"));
        // HTTP is optional in ACP. Older CLIs can still chat without host tools.
        if (!result["agentCapabilities"].toObject()["mcpCapabilities"].toObject()["http"].toBool()) mcp_.clear();
        for (const auto& auth : result["authMethods"].toArray())
            if (auth.toObject()["id"] == "oauth-personal") loginAvailable_ = true;
        canReload_ = result["agentCapabilities"].toObject()["loadSession"].toBool();
        if (!session_.isEmpty() && !canReload_)
            return fail(tr("此版本无法恢复会话，请升级 Antigravity。"));
        begin();
    } else if (id == auth_) {
        auth_ = 0;
        if (!error.isEmpty()) return fail(tr("Google 未完成授权，请重试。"));
        begin();
    } else if (id == opening_) {
        opening_ = 0;
        timeout_.stop();
        if (reloading_ && (frame.contains("error") || !frame["result"].isObject() ||
            (result.contains("sessionId") && result["sessionId"] != session_)))
            return fail(tr("Google 无法恢复会话。"));
        if (error["code"] == -32000 && loginAvailable_ && !signingIn_ && loginRequired)
            return loginRequired();
        if (error["code"] == -32002) return fail(tr("Google 未找到这条会话，请核对本机账号。"));
        if (!error.isEmpty() || !frame["result"].isObject()) return fail(tr("Google 未能打开会话，请检查登录及工作目录。"));
        if (session_.isEmpty()) session_ = result["sessionId"].toString();
        if (session_.isEmpty() || session_.size() > 512) return fail(tr("Google 未返回有效会话。"));
        readSettings(result);
        ready_ = true;
        if (reloading_) {
            permission_ = requestedPermission_;
            return restoreSettings();
        }
        if (opened) opened();
    } else if (id == setting_) {
        settingsResult(result, error.isEmpty() && frame["result"].isObject());
    } else if (id == prompt_) {
        const auto reason = result["stopReason"].toString();
        finish(!error.isEmpty() || reason.isEmpty() ? MaiConversationTurnState::Failed :
               reason == "cancelled" ? MaiConversationTurnState::Canceled : MaiConversationTurnState::Completed);
    }
}

bool AntigravitySession::Setting::accepts(const QString& value) const {
    return std::any_of(choices.begin(), choices.end(), [&](const auto& item) { return item.first == value; });
}

void AntigravitySession::readSettings(const QJsonObject& result) {
    // Each ACP config list replaces the previous one. Changing model can
    // remove thought_level entirely or change every available level.
    const auto read = [](const QJsonObject& item, bool legacy, bool model) {
        Setting option;
        option.legacy = legacy;
        option.id = legacy ? (model ? "model" : "mode") : item["id"].toString();
        option.current = item[legacy ? (model ? "currentModelId" : "currentModeId") : "currentValue"].toString();
        const auto add = [&](const QJsonObject& choice) {
            const auto value = choice[legacy ? (model ? "modelId" : "id") : "value"].toString();
            if (value.isEmpty() || option.accepts(value)) return;
            const auto title = choice["name"].toString();
            option.choices.append({value, title.isEmpty() ? value : title});
        };
        for (const auto& entry : item[legacy ? (model ? "availableModels" : "availableModes") : "options"].toArray()) {
            const auto group = entry.toObject();
            if (group["options"].isArray()) {
                for (const auto& child : group["options"].toArray()) add(child.toObject());
            } else add(group);
        }
        return !option.id.isEmpty() && !option.choices.isEmpty() ? option : Setting{};
    };
    if (result["configOptions"].isArray()) {
        model_ = effort_ = mode_ = {};
        for (const auto& entry : result["configOptions"].toArray()) {
            const auto item = entry.toObject();
            if (item["type"] != "select") continue;
            auto kind = item["category"].toString();
            if (kind != "model" && kind != "mode" && kind != "thought_level")
                kind = item["id"].toString();
            if (kind == "model") model_ = read(item, false, true);
            else if (kind == "thought_level") effort_ = read(item, false, false);
            else if (kind == "mode") mode_ = read(item, false, false);
        }
    } else {
        if (result["models"].isObject()) model_ = read(result["models"].toObject(), true, true);
        if (result["modes"].isObject()) mode_ = read(result["modes"].toObject(), true, false);
    }
}

void AntigravitySession::publishSettings(const std::string& request) {
    publish(capabilities());
    MaiConversationModelState state{request, model_.current.toStdString(), effort_.current.toStdString(), {}};
    for (const auto& [id, name] : model_.choices) {
        MaiConversationModelOption choice;
        choice.id = id.toStdString();
        choice.title = name.toStdString();
        if (id == model_.current)
            for (const auto& level : effort_.choices) choice.efforts.push_back(level.first.toStdString());
        state.choices.push_back(std::move(choice));
    }
    if (!state.choices.empty() || !request.empty()) publish(std::move(state));
    if (modesChanged) modesChanged(mode_.current, mode_.choices);
}

bool AntigravitySession::select(Setting& option, const QString& value, const std::string& requestId) {
    if (!ready_ || prompt_ || setting_ || !pending_.isEmpty() || !option.accepts(value)) return false;
    QJsonObject params{{"sessionId",session_}};
    QString method;
    if (option.legacy) {
        const bool model = &option == &model_;
        method = model ? "session/set_model" : "session/set_mode";
        params[model ? "modelId" : "modeId"] = value;
    } else {
        method = "session/set_config_option";
        params["configId"] = option.id;
        params["value"] = value;
    }
    setting_ = request(method, params);
    if (!setting_) return false;
    option_ = option.id;
    value_ = value;
    modelRequest_ = requestId;
    timeout_.start(30000);
    publish(capabilities());
    return true;
}

void AntigravitySession::sharedMode(const QString& value, std::function<void(QJsonObject)> reply) {
    if (!ready_ || reloading_ || mode_.choices.isEmpty())
        return reply({{"ok",false},{"error",tr("当前会话无法切换工作模式")}});
    if (value.isEmpty()) {
        QJsonArray choices;
        for (const auto& [id, label] : mode_.choices)
            choices.append(QJsonObject{{"id",id},{"title",label}});
        return reply({{"ok",true},{"mode",mode_.current},{"modes",choices}});
    }
    if (!select(mode_, value, {}))
        return reply({{"ok",false},{"error",tr("工作模式不可用，请检查会话状态")}});
    modeReply_ = std::move(reply);
}

void AntigravitySession::selectMode(const QString& value) {
    if (!reloading_ && !select(mode_, value, {}) && modeRejected) modeRejected();
}

void AntigravitySession::settingsResult(const QJsonObject& result, bool success) {
    timeout_.stop();
    setting_ = 0;
    const auto requestId = std::exchange(modelRequest_, {});
    const bool mode = option_ == mode_.id;
    auto& option = mode ? mode_ : (option_ == model_.id ? model_ : effort_);
    if (success) {
        // Legacy setters acknowledge with an empty object. Config setters
        // instead return a new snapshot or notify it before the receipt.
        if (option.legacy && option.accepts(value_)) option.current = value_;
        readSettings(result);
        success = option.id == option_ && option.current == value_;
    }
    if (reloading_) return restoreSettings();
    if (!success && !mode)
        publish(MaiConversationFailure{requestId,"config_rejected",tr("Google 未确认模型设置。").toStdString()});
    publishSettings(success ? requestId : std::string{});
    if (mode && modeReply_) {
        auto reply = std::exchange(modeReply_, {});
        if (success) return sharedMode({}, std::move(reply));
        return reply({{"ok",false},{"error",tr("Google 未确认工作模式")}});
    }
    if (!success && mode && modeRejected) modeRejected();
}

void AntigravitySession::question(const QJsonObject& frame) {
    const auto params = frame["params"].toObject();
    const auto tool = params["toolCall"].toObject();
    MaiConversationApproval ask;
    const auto key = uniqueId();
    ask.permissionId = key.toStdString();
    ask.turnId = turn_;
    ask.title = tool["title"].toString(tr("Google 请求执行操作")).toStdString();
    ask.summary = QString::fromUtf8(QJsonDocument(tool["rawInput"].toObject())
                                      .toJson(QJsonDocument::Compact)).left(4000).toStdString();
    Pending pending{frame["id"], {}};
    // Offer only single-use choices. Unknown requests never grant permission.
    for (const auto& val : params["options"].toArray()) {
        const auto option = val.toObject();
        const bool allow = option["kind"] == "allow_once";
        const auto value = option["optionId"].toString();
        if ((!allow && option["kind"] != "reject_once") || value.isEmpty()) continue;
        const auto name = allow ? QStringLiteral("allow") : QStringLiteral("deny");
        if (pending.choices.contains(name)) continue;
        pending.choices[name] = value;
        ask.choices.push_back({name.toStdString(), (allow ? tr("允许一次") : tr("拒绝")).toStdString(),
            allow ? MaiConversationPermissionChoiceKind::Approve : MaiConversationPermissionChoiceKind::Reject});
    }
    if (!sink_ || !prompt_ || params["sessionId"] != session_ || !pending.choices.contains("deny")) {
        write({{"id",frame["id"]},{"result",canceled()}});
        return;
    }
    pending_.insert(key, pending);
    publish(ask);
    if (changed) changed();
}

void AntigravitySession::append(const QString& text, bool user, bool reasoning) {
    if (text.isEmpty()) return;
    const auto role = user ? MaiConversationRole::User : MaiConversationRole::Assistant;
    const auto kind = reasoning ? MaiConversationPartKind::Reasoning : MaiConversationPartKind::Text;
    if (!user && !history_.empty() && history_.back().turnId == turn_ &&
        history_.back().role == role && history_.back().parts.back().kind == kind) {
        auto& row = history_.back();
        row.parts.back().text += text.toStdString();
        publish(MaiConversationTextDelta{row.id, row.parts.back().id, text.toStdString()});
        return;
    }
    MaiConversationMessage row;
    row.id = uniqueId().toStdString();
    row.turnId = turn_;
    row.role = role;
    if (user) {
        row.direction = MaiConversationDirection::Outgoing;
        row.delivery = MaiConversationDelivery::Sent;
    }
    row.createdMillis = QDateTime::currentMSecsSinceEpoch();
    row.parts.push_back({"body",kind,text.toStdString()});
    history_.push_back(row);
    publish(row);
}

void AntigravitySession::update(const QJsonObject& update) {
    const auto type = update["sessionUpdate"].toString();
    const auto content = update["content"].toObject();
    if (type == "config_option_update" || type == "current_mode_update") {
        if (type == "config_option_update") readSettings(update);
        else if (mode_.accepts(update["currentModeId"].toString())) mode_.current = update["currentModeId"].toString();
        if (ready_ && !setting_ && !reloading_) publishSettings();
    } else if (reloading_) {
        // session/load replays the transcript without stable message IDs.
        return;
    } else if (type == "user_message_chunk" && opening_) {
        turn_ = uniqueId().toStdString();
        append(content["text"].toString(), true);
    } else if (type == "agent_message_chunk" || type == "agent_thought_chunk") {
        if (turn_.empty()) turn_ = uniqueId().toStdString();
        append(content["text"].toString(), false, type == "agent_thought_chunk");
    } else if (type == "tool_call" || type == "tool_call_update") {
        const auto key = update["toolCallId"].toString();
        if (key.isEmpty()) return;
        const auto id = "tool-" + turn_ + "-" + key.toStdString();
        auto it = std::find_if(history_.rbegin(), history_.rend(), [&](const auto& m) { return m.id == id; });
        if (it == history_.rend()) {
            MaiConversationMessage tool;
            tool.id = id;
            tool.turnId = turn_;
            tool.createdMillis = QDateTime::currentMSecsSinceEpoch();
            tool.parts.push_back({"tool",MaiConversationPartKind::Tool});
            history_.push_back(tool);
            it = history_.rbegin();
        }
        auto& part = it->parts.front();
        part.toolName = update["title"].toString(QString::fromStdString(part.toolName)).toStdString();
        if (part.toolName.empty()) part.toolName = "Antigravity";
        if (update.contains("status") || type == "tool_call")
            part.toolState = update["status"] == "completed" ? MaiConversationToolState::Completed :
                             update["status"] == "failed" ? MaiConversationToolState::Failed :
                             MaiConversationToolState::Running;
        publish(*it);
    }
}

void AntigravitySession::finish(MaiConversationTurnState state) {
    timeout_.stop();
    if (tools_) tools_->cancel(this);
    if (mcp_) mcp_->cancelPending(this);
    prompt_ = 0;
    outcome_ = state == MaiConversationTurnState::Completed ? ConnectorStatus::Completed :
               state == MaiConversationTurnState::Canceled ? ConnectorStatus::Stopped : ConnectorStatus::Failed;
    // A relay can intentionally drop large streaming previews. Send the
    // authoritative final snapshot with the same ID to complete each row.
    for (auto it = history_.rbegin(); it != history_.rend() && it->turnId == turn_; ++it) {
        if (it->role != MaiConversationRole::Assistant) continue;
        auto& part = it->parts.back();
        if (part.kind == MaiConversationPartKind::Tool && part.toolState == MaiConversationToolState::Running)
            part.toolState = state == MaiConversationTurnState::Canceled ?
                MaiConversationToolState::Canceled : MaiConversationToolState::Unknown;
        it->completedMillis = QDateTime::currentMSecsSinceEpoch();
        publish(*it);
    }
    for (const auto& key : pending_.keys()) {
        write({{"id",pending_.take(key).rpc},{"result",canceled()}});
        publish(MaiConversationApprovalRemoved{key.toStdString()});
    }
    archiveText();
    publish(MaiConversationActivity{turn_,false});
    publish(MaiConversationTurnOutcome{turn_,state,state == MaiConversationTurnState::Failed ? "google_failed" : ""});
    if (changed) changed();
}

void AntigravitySession::fail(const QString& reason) {
    if (stopped_) return;
    stopped_ = true;
    ready_ = false;
    timeout_.stop();
    const bool switching = std::exchange(reloading_, false);
    if (switching) setting_ = 0;
    if (setting_) settingsResult({}, false);
    if (prompt_) finish(MaiConversationTurnState::Failed);
    unbindTools();
    publish(capabilities());
    if (process_.state() != QProcess::NotRunning) process_.kill();
    if (failed) failed(switching ? tr("切换权限失败，已断开此会话。请重新连接并检查 CLI 版本。") : reason);
}

MaiConversationCapabilities AntigravitySession::capabilities() const {
    MaiConversationCapabilities caps{ready_ && !setting_ && !reloading_, ready_, true, ready_};
    caps.modelSelection = ready_ && !model_.choices.isEmpty();
    return caps;
}

void AntigravitySession::archiveText() {
    // A load replays chunks without durable message IDs. Use the occurrence
    // of each completed text within this session, never a partial delta or
    // a regenerated row UUID. Identical messages in one chat remain distinct.
    if (!DesktopTextCapsule::local(scope_.identity)) return;
    MaiConversationHistoryResult page;
    for (; archived_ < history_.size(); ++archived_) {
        const auto& row = history_[archived_];
        if (row.parts.empty() || row.parts.front().kind != MaiConversationPartKind::Text) continue;
        auto& copy = page.messages.emplace_back(row);
        const auto role = row.role == MaiConversationRole::User ? "user:" : "assistant:";
        const auto digest = QCryptographicHash::hash(role + QByteArray::fromStdString(row.parts.front().text),
                                                    QCryptographicHash::Sha256).toHex();
        copy.id = digest.toStdString() + "-" + std::to_string(++occurrences_[digest]);
    }
    if (!page.messages.empty()) DesktopTextCapsule::record(scope_.identity, std::move(page));
}

void AntigravitySession::open(const MaiConversationScope& scope, EventHandler handler) {
    scope_ = scope;
    sequence_ = 0;
    sink_ = std::move(handler);
    archiveText();
    publishSettings();
}

void AntigravitySession::close() { sink_ = {}; }

void AntigravitySession::publish(MaiConversationEventBody body) {
    if (sink_) sink_({scope_, ++sequence_, std::move(body)});
}

void AntigravitySession::dispatch(MaiConversationCommand cmd) {
    if (!sink_ || cmd.scope.generation != scope_.generation ||
        cmd.scope.identity.accountId != scope_.identity.accountId ||
        cmd.scope.identity.backendId != scope_.identity.backendId ||
        cmd.scope.identity.conversationId != scope_.identity.conversationId) return;
    if (const auto* read = std::get_if<MaiConversationHistoryRead>(&cmd.body)) {
        const auto end = read->cursor.empty() ? history_.size() :
            std::min(history_.size(), size_t(QString::fromStdString(read->cursor).toULongLong()));
        const auto start = end - std::min(end, size_t(qBound(1u, read->limit, 200u)));
        return publish(MaiConversationHistoryResult{cmd.requestId,
            {history_.begin()+start, history_.begin()+end},start ? std::to_string(start) : "",start != 0});
    }
    if (const auto* change = std::get_if<MaiConversationModelSelect>(&cmd.body); change && !reloading_) {
        const auto model = QString::fromStdString(change->modelId);
        if (change->effort) {
            if (model == model_.current && select(effort_, QString::fromStdString(*change->effort), cmd.requestId)) return;
        } else if (select(model_, model, cmd.requestId)) return;
    }
    if (const auto* send = std::get_if<MaiConversationSend>(&cmd.body);
        send && ready_ && !busy() && send->attachmentIds.empty() && !send->text.empty()) {
        const auto text = QString::fromStdString(send->text);
        prompt_ = request("session/prompt", {{"sessionId",session_},
            {"prompt",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}}});
        if (prompt_) {
            delegated_ = cmd.requestId.rfind("mct-",0) == 0;
            interrupting_ = false;
            turn_ = uniqueId().toStdString();
            publish(MaiConversationActivity{turn_,true,QDateTime::currentMSecsSinceEpoch()});
            publish(MaiConversationInputTurn{cmd.requestId,turn_});
            append(text,true);
            archiveText();
            publish(MaiConversationInputReceipt{cmd.requestId,history_.back().id});
            if (changed) changed();
            return;
        }
    }
    if (auto* stop = std::get_if<MaiConversationInterrupt>(&cmd.body);
        stop && prompt_ && (stop->turnId.empty() || stop->turnId == turn_)) {
        interrupting_ = true;
        if (tools_) tools_->cancel(this);
        if (mcp_) mcp_->cancelPending(this);
        write({{"method","session/cancel"},{"params",QJsonObject{{"sessionId",session_}}}});
        for (const auto& key : pending_.keys()) {
            write({{"id",pending_.take(key).rpc},{"result",canceled()}});
            publish(MaiConversationApprovalRemoved{key.toStdString()});
        }
        timeout_.start(15000);
        if (changed) changed();
        return;
    }
    if (auto* answer = std::get_if<MaiConversationPermissionDecision>(&cmd.body)) {
        const auto key = QString::fromStdString(answer->permissionId);
        if (decisions_.contains(key) && (answer->choiceKey == "accept" || answer->choiceKey == "decline")) {
            auto decide = decisions_.take(key);
            publish(MaiConversationApprovalRemoved{answer->permissionId});
            if (changed) changed();
            return decide(answer->choiceKey == "accept");
        }
        const auto option = pending_.value(key).choices.value(QString::fromStdString(answer->choiceKey));
        if (!option.isEmpty()) {
            const QJsonObject selected{{"outcome","selected"},{"optionId",option}};
            write({{"id",pending_.take(key).rpc},{"result",QJsonObject{{"outcome",selected}}}});
            publish(MaiConversationApprovalRemoved{answer->permissionId});
            if (changed) changed();
            return;
        }
    }
    publish(MaiConversationFailure{cmd.requestId,"unavailable",tr("Google 会话未连接、忙碌或不支持此操作。").toStdString()});
}

void AntigravitySession::bindTools(ConnectorTools* tools,ConnectorMcp* mcp) {
    tools_ = tools;
    mcp_ = mcp;
}

void AntigravitySession::unbindTools() {
    if (tools_) tools_->cancel(this);
    if (mcp_) mcp_->detach(this);
    tools_.clear();
    mcp_.clear();
    attached_ = false;
}

// Only an admitted call on a live turn can run a host tool. ACP presentation
// notifications and replayed history never enter this path.
QJsonObject AntigravitySession::attachTools() {
    if (!tools_->authorized()) return {};
    return mcp_->attach(this,[this] { return tools_ ? tools_->catalog() : QJsonArray{}; },
        [this](QJsonValue id,QString name,QJsonValue args,ConnectorMcp::Reply reply) {
            if (!tools_ || !sink_ || !ready_ || !prompt_ || interrupting_ ||
                scope_.identity.conversationId != ("agy:" + session_).toStdString())
                return reply(false,tr("此会话当前没有可用的工具调用"));
            ConnectorTools::Origin origin;
            origin.backend = "host-antigravity";
            origin.owner = this;
            origin.thread = "agy:" + session_;
            origin.workspace = workspace_;
            origin.turn = currentTurn();
            origin.model = model_.current;
            origin.delegated = delegated_;
            origin.live = [this,turn = turn_] { return ready_ && sink_ && prompt_ && !interrupting_ && turn == turn_; };
            origin.ask = [this](MaiConversationApproval approval,auto decide) {
                decisions_.insert(QString::fromStdString(approval.permissionId),std::move(decide));
                publish(std::move(approval));
                if (changed) changed();
            };
            origin.dismiss = [this](QString ticket) {
                if (!decisions_.remove(ticket)) return;
                publish(MaiConversationApprovalRemoved{ticket.toStdString()});
                if (changed) changed();
            };
            origin.reply = std::move(reply);
            tools_->invoke(std::move(origin),id,uniqueId(),name,args);
        },[this](QJsonValue id) { if (tools_) tools_->cancel(this,id); });
}

// Paginate only the current session and exclude tool payloads, private
// reasoning and in-flight assistant output, as in the Codex projection.
QJsonObject AntigravitySession::readHistory(const QJsonObject& args,QString& error) const {
    const auto turn = args["turn_id"].toString();
    const bool status = args["status"].toBool();
    const auto cursor = args["cursor"].toString();
    const auto search = args["search"].toString();
    const int limit = args["max_messages"].toInt(20);
    bool found = cursor.isEmpty();
    int budget = 190 * 1024;
    QJsonArray messages;
    QString next;
    for (auto i = history_.rbegin();i != history_.rend();++i) {
        if (!found) { found = i->id == cursor.toStdString(); if (!found) continue; }
        if (status) {
            if (turn.toStdString() == i->turnId)
                return {{"turn_id",turn},{"status",turn_ == i->turnId && prompt_ ? "running" : "ended"}};
            continue;
        }
        const bool user = i->role == MaiConversationRole::User;
        if (i->parts.empty() || i->parts.front().kind != MaiConversationPartKind::Text ||
            (!user && prompt_ && i->turnId == turn_)) continue;
        auto body = QString::fromStdString(i->parts.front().text);
        if (body.isEmpty() || !body.contains(search,Qt::CaseInsensitive)) continue;
        budget -= body.left(12000).toUtf8().size();
        if (budget < 0 || messages.size() >= limit) { next = QString::fromStdString(i->id); break; }
        messages.append(QJsonObject{{"role",user ? "user" : "assistant"},{"message_id",QString::fromStdString(i->id)},
            {"turn_id",QString::fromStdString(i->turnId)},{"text",body.left(12000)},{"truncated",body.size() > 12000}});
    }
    if (!found) error = tr("历史游标无效或已过期");
    if (status) return {{"turn_id",turn},{"status","unknown"}};
    return {{"messages",messages},{"next_cursor",next}};
}
