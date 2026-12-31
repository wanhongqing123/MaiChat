#include "connector/AntigravitySession.h"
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
        fail(tr("无法运行 Antigravity CLI，请检查安装版本。"));
    });
    connect(&process_, &QProcess::finished, this, [this] {
        receive();
        fail(tr("Antigravity 已退出，请重新连接。"));
    });
    // stderr can contain sign-in details. Never log it or parse it as protocol data.
    process_.setStandardErrorFile(QProcess::nullDevice());
}

AntigravitySession::~AntigravitySession() {
    stopped_ = true;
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
    process_.setWorkingDirectory(workspace);
    connect(&process_, &QProcess::started, this, [this] {
        init_ = request("initialize", {{"protocolVersion", 1}, {"clientCapabilities", QJsonObject{}},
                                       {"clientInfo", QJsonObject{{"name","maichat"},{"version","1"}}}});
    });
    timeout_.start(30000);
    process_.start(program, {"acp", "--process-per-session"});
}

void AntigravitySession::login() {
    if (!loginAvailable_ || signingIn_ || stopped_ || ready_) return;
    signingIn_ = true;
    timeout_.start(180000);
    auth_ = request("authenticate", {{"methodId","oauth-personal"}});
}

void AntigravitySession::begin() {
    QJsonObject params{{"cwd", QDir::toNativeSeparators(workspace_)}, {"mcpServers", QJsonArray{}}};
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
        for (const auto& auth : result["authMethods"].toArray())
            if (auth.toObject()["id"] == "oauth-personal") loginAvailable_ = true;
        if (!session_.isEmpty() && !result["agentCapabilities"].toObject()["loadSession"].toBool())
            return fail(tr("此版本无法恢复会话，请升级 Antigravity。"));
        begin();
    } else if (id == auth_) {
        auth_ = 0;
        if (!error.isEmpty()) return fail(tr("Google 未完成授权，请重试。"));
        begin();
    } else if (id == opening_) {
        opening_ = 0;
        timeout_.stop();
        if (error["code"] == -32000 && loginAvailable_ && !signingIn_ && loginRequired)
            return loginRequired();
        if (error["code"] == -32002) return fail(tr("Google 未找到这条会话，请核对本机账号。"));
        if (!error.isEmpty() || !frame["result"].isObject()) return fail(tr("Google 未能打开会话，请检查登录及工作目录。"));
        if (session_.isEmpty()) session_ = result["sessionId"].toString();
        if (session_.isEmpty() || session_.size() > 512) return fail(tr("Google 未返回有效会话。"));
        ready_ = true;
        if (opened) opened();
    } else if (id == prompt_) {
        const auto reason = result["stopReason"].toString();
        finish(!error.isEmpty() || reason.isEmpty() ? MaiConversationTurnState::Failed :
               reason == "cancelled" ? MaiConversationTurnState::Canceled : MaiConversationTurnState::Completed);
    }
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
    if (type == "user_message_chunk" && opening_) {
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
    publish(MaiConversationActivity{turn_,false});
    publish(MaiConversationTurnOutcome{turn_,state,state == MaiConversationTurnState::Failed ? "google_failed" : ""});
    if (changed) changed();
}

void AntigravitySession::fail(const QString& reason) {
    if (stopped_) return;
    stopped_ = true;
    ready_ = false;
    timeout_.stop();
    if (busy()) finish(MaiConversationTurnState::Failed);
    publish(capabilities());
    if (process_.state() != QProcess::NotRunning) process_.kill();
    if (failed) failed(reason);
}

MaiConversationCapabilities AntigravitySession::capabilities() const {
    return {ready_,ready_,true,ready_};
}

void AntigravitySession::open(const MaiConversationScope& scope, EventHandler handler) {
    scope_ = scope;
    sequence_ = 0;
    sink_ = std::move(handler);
    publish(capabilities());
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
    if (const auto* send = std::get_if<MaiConversationSend>(&cmd.body);
        send && ready_ && !busy() && send->attachmentIds.empty() && !send->text.empty()) {
        const auto text = QString::fromStdString(send->text);
        prompt_ = request("session/prompt", {{"sessionId",session_},
            {"prompt",QJsonArray{QJsonObject{{"type","text"},{"text",text}}}}});
        if (prompt_) {
            turn_ = uniqueId().toStdString();
            publish(MaiConversationActivity{turn_,true,QDateTime::currentMSecsSinceEpoch()});
            publish(MaiConversationInputTurn{cmd.requestId,turn_});
            append(text,true);
            publish(MaiConversationInputReceipt{cmd.requestId,history_.back().id});
            if (changed) changed();
            return;
        }
    }
    if (auto* stop = std::get_if<MaiConversationInterrupt>(&cmd.body);
        stop && busy() && (stop->turnId.empty() || stop->turnId == turn_)) {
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
