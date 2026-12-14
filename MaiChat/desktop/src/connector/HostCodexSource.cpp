#include "connector/HostCodexSource.h"
#include <QDateTime>
#include <QDir>
#include <QTimer>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
std::string bytes(const QString& s) { return s.toStdString(); }
QString text(const std::string& s) { return QString::fromStdString(s); }
QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString value(const QJsonObject& o, const QString& k) { return o.value(k).toString(); }
QString title(const QJsonObject& row) {
    const auto name = value(row, "name").trimmed();
    return (name.isEmpty() ? value(row, "preview") : name).simplified().left(96);
}
// Display only. Raw RPC payloads, reasoning, tool arguments, file contents
// and provider error bodies are not conversation messages.
std::optional<MaiConversationMessage> project(const QJsonObject& item, const QString& turn, qint64 when, bool done,
                                              qint64 end = 0) {
    const auto id = value(item, "id"), kind = value(item, "type");
    if (id.isEmpty() || turn.isEmpty()) return {};
    MaiConversationMessage m;
    m.id = bytes(turn + "/" + id);
    m.turnId = bytes(turn);
    m.createdMillis = when;
    m.completedMillis = done ? (end ? end : when) : 0;
    MaiConversationPart part;
    part.id = bytes(id);
    if (kind == "userMessage") {
        m.role = MaiConversationRole::User;
        m.direction = MaiConversationDirection::Outgoing;
        m.delivery = MaiConversationDelivery::Sent;
        for (const auto& v : item["content"].toArray()) {
            auto p = v.toObject();
            part.text += p["type"] == "text" ? bytes(value(p, "text")) : "[attachment]";
        }
    } else if (kind == "agentMessage") {
        part.text = bytes(value(item, "text"));
    } else if (kind == "commandExecution" || kind == "fileChange" || kind == "mcpToolCall" ||
               kind == "dynamicToolCall" || kind == "webSearch" || kind == "collabAgentToolCall") {
        part.kind = MaiConversationPartKind::Tool;
        part.toolName = bytes(item["tool"].toString(kind));
        const auto status = value(item, "status");
        using State = MaiConversationToolState;
        part.toolState = status == "failed" || status == "declined" ? State::Failed
                         : status == "completed"                    ? State::Completed
                         : done                                     ? State::Unknown
                                                                    : State::Running;
        if (item["exitCode"].isDouble()) part.exitCode = item["exitCode"].toInt();
        if (item["durationMs"].isDouble()) part.durationMillis = item["durationMs"].toDouble();
    } else
        return {};
    m.parts.push_back(std::move(part));
    return m;
}
} // namespace

HostCodexConnection::HostCodexConnection(QString account, QObject* parent)
    : QObject(parent), account_(std::move(account)) {
    connect(&transport_, &HostCodexTransport::closed, this, &HostCodexConnection::reset);
    connect(&transport_, &HostCodexTransport::message, this, &HostCodexConnection::receive);
    connect(&transport_, &HostCodexTransport::connected, this, [this] {
        rpc("initialize", {{"clientInfo", QJsonObject{{"name", "maichat_connector"}, {"version", "1.0.0"}}}},
            [this](const QJsonObject&, bool ok) {
                if (!ok || !transport_.send({{"method", "initialized"}}))
                    return reset(tr("Codex 初始化失败，请检查版本"));
                ready_ = true;
                emit connectedChanged(true, tr("已连接"));
                refresh();
                rpc("model/list", {{"limit", 100}}, [this](const QJsonObject& r, bool success) {
                    if (!success) return;
                    for (auto entry : r["data"].toArray()) {
                        auto o = entry.toObject();
                        if (o["hidden"].toBool()) continue;
                        MaiConversationModelOption choice;
                        choice.id = bytes(o["model"].toString(value(o, "id")));
                        choice.title = bytes(value(o, "displayName"));
                        for (auto level : o["supportedReasoningEfforts"].toArray())
                            choice.efforts.push_back(bytes(value(level.toObject(), "reasoningEffort")));
                        if (!choice.id.empty()) models_.push_back(std::move(choice));
                    }
                    const auto open = sources_.values();
                    for (const auto& src : open) {
                        src->publish(src->capabilities());
                        src->publishModels();
                    }
                });
            });
    });
}

void HostCodexConnection::connectHost(const QString& program, bool attach, const QString& socket) {
    if (ready_ || account_.isEmpty()) return;
    const auto token = ++generation_;
    transport_.start(program, attach, socket);
    QTimer::singleShot(15000, this, [this, token] {
        if (!ready_ && generation_ == token) reset(tr("连接超时，请检查 Codex 后台或改用本机模式"));
    });
}
void HostCodexConnection::disconnectHost() { reset(tr("未连接")); }
void HostCodexConnection::reset(const QString& reason) {
    transport_.stop();
    ++generation_;
    for (const auto& session : std::as_const(sessions_)) session->shutdown();
    sessions_.clear();
    for (const auto& src : std::as_const(sources_)) {
        src->close();
        src->connection_.clear();
    }
    sources_.clear();
    requests_.clear();
    models_.clear();
    selecting_ = ready_ = false;
    emit connectedChanged(false, reason);
}

void HostCodexConnection::rpc(const QString& method, QJsonObject params, Reply reply) {
    const auto id = QString::number(++serial_);
    if (requests_.size() >= 64 || !transport_.send({{"id", id}, {"method", method}, {"params", params}}))
        return reply({}, false);
    requests_.insert(id, std::move(reply));
    QTimer::singleShot(30000, this, [this, id] {
        if (auto reply = requests_.take(id)) reply({}, false);
    });
}

void HostCodexConnection::refresh(const QString& cursor) {
    if (!ready_) return;
    QJsonObject params{{"limit", 50}, {"modelProviders", QJsonArray{}}};
    if (!cursor.isEmpty()) params.insert("cursor", cursor);
    const auto token = ++catalog_;
    rpc("thread/list", params, [this, token, cursor](const QJsonObject& r, bool ok) {
        if (token != catalog_) return;
        if (!ok) return emit notice(tr("未能读取本机 Codex 会话"));
        emit catalogPage(r["data"].toArray(), value(r, "nextCursor"), !cursor.isEmpty());
    });
}

void HostCodexConnection::selectThread(const QString& id) {
    if (id.isEmpty() || !ready_ || selecting_) return;
    if (sources_.contains(id)) return emit selected(id, {});
    begin("thread/resume", {{"threadId", id}, {"excludeTurns", true}});
}
void HostCodexConnection::createThread(const QString& dir) {
    if (QDir::isAbsolutePath(dir) && QDir(dir).exists()) begin("thread/start", {{"cwd", dir}});
}

void HostCodexConnection::begin(QString method, const QJsonObject& params) {
    if (!ready_ || selecting_) return;
    selecting_ = true;
    emit openingChanged(true);
    rpc(method, params, [this, params](const QJsonObject& r, bool ok) {
        selecting_ = false;
        emit openingChanged(false);
        const auto row = r["thread"].toObject();
        const auto id = value(row, "id");
        if (!ok || id.isEmpty() || (params.contains("threadId") && params["threadId"] != id))
            return emit notice(tr("未能打开该会话。若其他 Codex 正在使用它，请连接对应后台。"));
        if (!sources_.contains(id)) {
            sources_.insert(
                id, std::shared_ptr<HostCodexSource>(new HostCodexSource(this, id, r, !params.contains("threadId"))));
        }
        if (!sessions_.contains(id)) {
            MaiConversationIdentity identity{"host-codex", bytes(account_), bytes(id)};
            sessions_.insert(id, std::make_shared<MaiConversationSession>(identity, source(id)));
        }
        emit selected(id, title(row));
    });
}

bool HostCodexConnection::hasActiveThreads() const {
    for (const auto& src : sources_)
        if (src->busy()) return true;
    return false;
}

bool HostCodexConnection::releaseIdleThread(const QString& id) {
    const auto src = source(id);
    if (!src || src->busy() || src->fresh_ || (session(id) && session(id)->hasRemotePorts())) return false;
    if (auto routed = sessions_.take(id)) routed->shutdown();
    src->close();
    src->connection_.clear();
    sources_.remove(id);
    rpc("thread/unsubscribe", {{"threadId", id}}, [](auto, bool) {});
    return true;
}

void HostCodexConnection::receive(const QJsonObject& msg) {
    if (msg.contains("id") && !msg.contains("method")) {
        if (auto reply = requests_.take(value(msg, "id"))) reply(msg["result"].toObject(), msg.contains("result"));
        return;
    }
    const auto id = value(msg["params"].toObject(), "threadId");
    if (auto src = source(id)) {
        if (msg.contains("id"))
            src->approval(msg);
        else
            src->receive(msg);
    } else if (msg.contains("id")) {
        // Do not offer an unrelated request to the currently selected thread.
        transport_.send(
            {{"id", msg["id"]}, {"error", QJsonObject{{"code", -32601}, {"message", "Unsupported host request"}}}});
    }
}

HostCodexSource::HostCodexSource(HostCodexConnection* connection, QString thread, const QJsonObject& settings,
                                 bool fresh)
    : connection_(connection), thread_(std::move(thread)), model_(value(settings, "model")),
      effort_(value(settings, "reasoningEffort")), fresh_(fresh),
      needsTitle_(fresh && title(settings["thread"].toObject()).isEmpty()) {}

void HostCodexSource::rpc(const QString& method, QJsonObject params, HostCodexConnection::Reply reply) {
    // A catalog eviction or disconnect invalidates any in-flight history reply.
    connection_->rpc(method, std::move(params),
                     [self = QPointer<HostCodexSource>(this), token = generation_,
                      reply = std::move(reply)](const QJsonObject& r, bool ok) {
                         if (self && self->connection_ && self->generation_ == token) reply(r, ok);
                     });
}
bool HostCodexSource::busy() const { return !turn_.isEmpty() || !pendingInput_.isEmpty() || !approvals_.isEmpty(); }
QString HostCodexSource::statusText() const {
    if (!questions_.isEmpty()) return tr("等待回答");
    if (!approvals_.isEmpty()) return tr("等待审批");
    if (!turn_.isEmpty()) return tr("执行中");
    if (!pendingInput_.isEmpty()) return tr("发送中");
    return outcome_;
}
void HostCodexSource::changed() {
    if (connection_) emit connection_->statusChanged(thread_);
}

MaiConversationCapabilities HostCodexSource::capabilities() const {
    MaiConversationCapabilities caps;
    caps.send = caps.interrupt = caps.history = caps.approvals = connection_ && connection_->ready_;
    caps.questions = connection_ && connection_->ready_;
    caps.modelSelection = connection_ && !connection_->models_.empty();
    return caps;
}
void HostCodexSource::publish(MaiConversationEventBody body) {
    // A subscriber may close its session in response to a delivery.
    auto callback = handler_;
    if (callback) callback({scope_, ++sequence_, std::move(body)});
}
void HostCodexSource::publishModels(const std::string& request) {
    if (connection_ && !connection_->models_.empty())
        publish(MaiConversationModelState{request, bytes(model_), bytes(effort_), connection_->models_});
}
void HostCodexSource::open(const MaiConversationScope& scope, EventHandler handler) {
    if (!connection_ || !connection_->ready_ || scope.identity.backendId != "host-codex" ||
        scope.identity.accountId != bytes(connection_->account_) || thread_.isEmpty() ||
        scope.identity.conversationId != bytes(thread_))
        return;
    scope_ = scope;
    sequence_ = 0;
    handler_ = std::move(handler);
    publish(capabilities());
    publishModels();
}
void HostCodexSource::close() {
    ++generation_;
    handler_ = {};
    approvals_.clear();
    questions_.clear();
    liveItems_.clear();
    turn_.clear();
    pendingInput_.clear();
}
void HostCodexSource::failure(const std::string& request, const QString& message) {
    publish(MaiConversationFailure{request, "host_codex_failed", bytes(message)});
    notice_ = message;
    changed();
}
void HostCodexSource::updateTurn(const QString& id, qint64 started) {
    ++turnRevision_;
    outcome_.clear();
    fresh_ = false;
    turn_ = id;
    turnStarted_ = started > 0 ? started : QDateTime::currentMSecsSinceEpoch();
    itemOrder_.clear();
    publish(MaiConversationActivity{bytes(id), true, started});
    notice_.clear();
    changed();
}
void HostCodexSource::history(const MaiConversationCommand& command, const MaiConversationHistoryRead& read) {
    // Codex materializes the turn store on first input. Querying an empty
    // new thread before then produces a missing-history error.
    if (fresh_ && read.cursor.empty()) return publish(MaiConversationHistoryResult{command.requestId, {}, {}, false});
    QJsonObject params{{"threadId", thread_}, {"limit", 20}, {"itemsView", "full"}, {"sortDirection", "desc"}};
    if (!read.cursor.empty()) params.insert("cursor", text(read.cursor));
    rpc("thread/turns/list", params,
        [this, request = command.requestId, first = read.cursor.empty(), revision = turnRevision_](const QJsonObject& r,
                                                                                                   bool ok) {
            if (!ok) return failure(request, tr("读取历史失败，请确认 Codex 支持会话分页"));
            MaiConversationHistoryResult page;
            page.requestId = request;
            page.nextCursor = bytes(value(r, "nextCursor"));
            page.hasMore = !page.nextCursor.empty();
            const auto turns = r["data"].toArray();
            for (auto it = turns.constEnd(); it != turns.constBegin();) {
                const auto t = (*--it).toObject();
                const auto turn = value(t, "id");
                const auto start = t["startedAt"].toInteger() * 1000;
                const bool running = t["status"] == "inProgress";
                // A slow snapshot must not restart an already completed turn.
                if (first && running && turn_.isEmpty() && revision == turnRevision_) updateTurn(turn, start);
                int offset = 0;
                for (auto item : t["items"].toArray()) {
                    const auto itemId = value(item.toObject(), "id");
                    if (running && turn_ == turn) itemOrder_.insert(itemId, offset);
                    if (running && turn_ == turn && item.toObject()["type"] == "agentMessage")
                        liveItems_.insert(value(item.toObject(), "id"));
                    auto m = project(item.toObject(), turn, start + offset++, !running, t["completedAt"].toInteger() * 1000);
                    if (m) page.messages.push_back(std::move(*m));
                }
            }
            publish(std::move(page));
        });
}

void HostCodexSource::dispatch(MaiConversationCommand cmd) {
    const auto& incoming = cmd.scope.identity;
    if (!connection_ || !handler_ || cmd.scope.generation != scope_.generation ||
        incoming.backendId != scope_.identity.backendId || incoming.accountId != scope_.identity.accountId ||
        incoming.conversationId != scope_.identity.conversationId)
        return;
    const auto request = cmd.requestId;
    if (auto* read = std::get_if<MaiConversationHistoryRead>(&cmd.body)) return history(cmd, *read);
    if (auto* send = std::get_if<MaiConversationSend>(&cmd.body)) {
        if (!pendingInput_.isEmpty() || send->text.empty() || !send->attachmentIds.empty() ||
            !send->quotedMessageId.empty())
            return failure(request, tr("当前会话暂时无法发送"));
        const bool steer = !turn_.isEmpty();
        pendingInput_ = text(request);
        notice_.clear();
        changed();
        QJsonObject p{{"threadId", thread_},
                      {"clientUserMessageId", pendingInput_},
                      {"input", QJsonArray{QJsonObject{{"type", "text"}, {"text", text(send->text)}}}}};
        if (steer)
            p["expectedTurnId"] = turn_;
        else {
            if (!model_.isEmpty()) p["model"] = model_;
            if (!effort_.isEmpty()) p["effort"] = effort_;
        }
        rpc(steer ? "turn/steer" : "turn/start", p, [this, request, steer](const QJsonObject& r, bool ok) {
            if (pendingInput_ != text(request)) return;
            const auto id = steer ? value(r, "turnId") : value(r["turn"].toObject(), "id");
            if (!ok || id.isEmpty()) {
                pendingInput_.clear();
                outcome_ = tr("发送失败");
                return failure(request, tr("未收到 Codex 输入确认，请检查宿主机登录和会话状态"));
            }
            publish(MaiConversationInputTurn{request, bytes(id)});
        });
        return;
    }
    if (auto* stop = std::get_if<MaiConversationInterrupt>(&cmd.body)) {
        if (turn_.isEmpty() || (!stop->turnId.empty() && text(stop->turnId) != turn_))
            return failure(request, tr("当前任务已变化"));
        rpc("turn/interrupt", {{"threadId", thread_}, {"turnId", turn_}}, [this, request](auto, bool ok) {
            if (!ok) failure(request, tr("无法停止该任务"));
        });
        return;
    }
    if (auto* select = std::get_if<MaiConversationModelSelect>(&cmd.body)) {
        const auto found = std::find_if(connection_->models_.begin(), connection_->models_.end(),
                                        [&](const auto& m) { return m.id == select->modelId; });
        const auto effort = select->effort.value_or("");
        if (found == connection_->models_.end() || !turn_.isEmpty() || !pendingInput_.isEmpty() ||
            (!effort.empty() &&
             std::find(found->efforts.begin(), found->efforts.end(), effort) == found->efforts.end()))
            return failure(request, tr("所选模型或思考强度不可用"));
        // Per-turn configuration only. Never change the user's global config.
        model_ = text(select->modelId);
        effort_ = text(effort);
        publishModels(request);
        return;
    }
    if (auto* answer = std::get_if<MaiConversationQuestionAnswer>(&cmd.body)) {
        const auto ticket = text(answer->questionId);
        const auto ids = questions_.value(ticket);
        if (ids.empty() || size_t(ids.size()) != answer->answers.size()) return failure(request, tr("问题已过期"));
        QJsonObject answers;
        for (qsizetype i = 0; i < ids.size(); ++i) {
            QJsonArray fields;
            for (const auto& a : answer->answers[i])
                fields.append(text(a));
            answers.insert(ids[i], QJsonObject{{"answers", fields}});
        }
        if (!connection_->transport_.send(
                {{"id", approvals_.value(ticket)}, {"result", QJsonObject{{"answers", answers}}}}))
            return failure(request, tr("回答发送失败"));
        approvals_.remove(ticket);
        questions_.remove(ticket);
        changed();
        publish(MaiConversationQuestionRemoved{answer->questionId});
        return;
    }
    if (auto* answer = std::get_if<MaiConversationPermissionDecision>(&cmd.body)) {
        const auto ticket = text(answer->permissionId);
        if (questions_.contains(ticket) || !approvals_.contains(ticket) ||
            (answer->choiceKey != "accept" && answer->choiceKey != "decline"))
            return failure(request, tr("审批已过期"));
        if (!connection_->transport_.send(
                {{"id", approvals_[ticket]}, {"result", QJsonObject{{"decision", text(answer->choiceKey)}}}}))
            return failure(request, tr("审批发送失败"));
        approvals_.remove(ticket);
        changed();
        publish(MaiConversationApprovalRemoved{answer->permissionId});
        return;
    }
    failure(request, tr("宿主机不支持此操作"));
}

void HostCodexSource::approval(const QJsonObject& msg) {
    const auto p = msg["params"].toObject();
    const auto method = value(msg, "method");
    const bool command = method == "item/commandExecution/requestApproval";
    const bool file = method == "item/fileChange/requestApproval";
    const auto fields = p["questions"].toArray();
    const bool ask = method == "item/tool/requestUserInput" && !fields.empty() && fields.size() <= 32;
    // Only live server requests on this exact turn can grant a single
    // operation. Unsupported requests get a terminal error, never consent.
    if (!handler_ || (!command && !file && !ask) || thread_.isEmpty() || value(p, "threadId") != thread_ ||
        turn_.isEmpty() || value(p, "turnId") != turn_ || approvals_.size() >= 32) {
        connection_->transport_.send(
            {{"id", msg["id"]}, {"error", QJsonObject{{"code", -32601}, {"message", "Unsupported host request"}}}});
        if (thread_ == value(p, "threadId")) {
            notice_ = tr("当前请求类型暂不支持，请在宿主机检查");
            changed();
        }
        return;
    }
    const auto ticket = uuid();
    approvals_.insert(ticket, msg["id"]);
    if (ask) {
        MaiConversationQuestion q;
        q.questionId = bytes(ticket);
        q.turnId = bytes(turn_);
        q.partId = bytes(value(p, "itemId"));
        q.messageId = q.turnId + "/" + q.partId;
        for (auto f : fields) {
            const auto field = f.toObject();
            MaiConversationQuestionField input;
            input.id = bytes(value(field, "id"));
            input.header = bytes(value(field, "header"));
            input.prompt = bytes(value(field, "question"));
            input.allowOther = field["isOther"].toBool();
            input.secret = field["isSecret"].toBool();
            for (auto option : field["options"].toArray()) {
                auto o = option.toObject();
                input.options.push_back({bytes(value(o, "label")), bytes(value(o, "description"))});
            }
            questions_[ticket].push_back(text(input.id));
            q.fields.push_back(std::move(input));
        }
        changed();
        publish(std::move(q));
        return;
    }
    MaiConversationApproval a;
    a.permissionId = bytes(ticket);
    a.turnId = bytes(turn_);
    a.partId = bytes(value(p, "itemId"));
    a.messageId = bytes(turn_ + "/") + a.partId;
    a.title = bytes(command ? tr("执行命令") : tr("修改文件"));
    a.summary = bytes(value(p, "cwd") + "\n" + value(p, "command") + "\n" + value(p, "reason"));
    a.choices = {{"accept", bytes(tr("允许一次")), MaiConversationPermissionChoiceKind::Approve},
                 {"decline", bytes(tr("拒绝")), MaiConversationPermissionChoiceKind::Reject}};
    changed();
    publish(std::move(a));
}

void HostCodexSource::receive(const QJsonObject& msg) {
    const auto p = msg["params"].toObject();
    if (!handler_ || value(p, "threadId") != thread_ || thread_.isEmpty()) return;
    const auto method = value(msg, "method");
    const auto t = p["turn"].toObject();
    if (method == "turn/started" && !value(t, "id").isEmpty()) {
        updateTurn(value(t, "id"), t["startedAt"].toInteger() * 1000);
    } else if (method == "turn/completed" && t["id"] == turn_) {
        ++turnRevision_;
        const auto finished = std::exchange(turn_, {});
        liveItems_.clear();
        for (const auto& key : approvals_.keys()) {
            if (questions_.remove(key))
                publish(MaiConversationQuestionRemoved{bytes(key)});
            else
                publish(MaiConversationApprovalRemoved{bytes(key)});
        }
        approvals_.clear();
        if (!pendingInput_.isEmpty())
            failure(bytes(std::exchange(pendingInput_, {})), tr("未收到输入回执，已保留草稿"));
        publish(MaiConversationActivity{bytes(finished), false});
        const auto state = t["status"] == "completed"     ? MaiConversationTurnState::Completed
                           : t["status"] == "interrupted" ? MaiConversationTurnState::Canceled
                                                          : MaiConversationTurnState::Failed;
        publish(MaiConversationTurnOutcome{bytes(finished), state,
                                           state == MaiConversationTurnState::Failed ? "model_request_failed" : ""});
        outcome_ = state == MaiConversationTurnState::Completed  ? tr("已完成")
                   : state == MaiConversationTurnState::Canceled ? tr("已停止")
                                                                 : tr("失败");
        changed();
        // Do not reset the foreground catalog or its pagination when a
        // background turn ends. Name changes arrive on this same subscription.
    } else if (method == "thread/name/updated") {
        const auto name = value(p, "threadName").simplified().left(120);
        if (!name.isEmpty()) {
            needsTitle_ = false;
            emit connection_->titleChanged(thread_, name);
        }
    } else if (method == "serverRequest/resolved") {
        const auto ticket = approvals_.key(p["requestId"]);
        if (!ticket.isEmpty()) {
            approvals_.remove(ticket);
            if (questions_.remove(ticket))
                publish(MaiConversationQuestionRemoved{bytes(ticket)});
            else
                publish(MaiConversationApprovalRemoved{bytes(ticket)});
            changed();
        }
    } else if (method == "item/started" || method == "item/completed") {
        const auto item = p["item"].toObject();
        const auto turn = value(p, "turnId");
        if (!turn_.isEmpty() && turn != turn_) return;
        // A streamed item and its completed/replayed version must upsert
        // the same room message. Codex timestamps turns in seconds.
        const auto itemId = value(item, "id");
        if (!itemOrder_.contains(itemId)) itemOrder_.insert(itemId, int(itemOrder_.size()));
        const auto now = QDateTime::currentMSecsSinceEpoch();
        auto row = project(item, turn, turnStarted_ ? turnStarted_ + itemOrder_.value(itemId) : now,
                           method == "item/completed", now);
        if (!row) return;
        if (method == "item/started")
            liveItems_.insert(value(item, "id"));
        else
            liveItems_.remove(value(item, "id"));
        if (row->role == MaiConversationRole::User && !pendingInput_.isEmpty() && item["clientId"] == pendingInput_) {
            if (needsTitle_ && !row->parts.empty()) {
                // Give simultaneous new threads distinct labels as soon as
                // their first user items are confirmed by the host.
                const auto preview = text(row->parts.front().text).simplified().left(96);
                if (!preview.isEmpty()) emit connection_->titleChanged(thread_, preview);
                needsTitle_ = false;
            }
            auto receipt = MaiConversationInputReceipt{bytes(std::exchange(pendingInput_, {})), row->id};
            publish(std::move(*row));
            publish(std::move(receipt));
            return;
        }
        publish(std::move(*row));
    } else if (method == "item/agentMessage/delta" && p["turnId"] == turn_) {
        const auto id = value(p, "itemId");
        if (!id.isEmpty() && liveItems_.contains(id))
            publish(MaiConversationTextDelta{bytes(turn_ + "/" + id), bytes(id), bytes(value(p, "delta"))});
    } else if (method == "thread/tokenUsage/updated") {
        const auto usage = p["tokenUsage"].toObject();
        auto last = usage["last"].toObject();
        MaiConversationUsage data;
        data.total = last["totalTokens"].toInteger();
        data.window = usage["modelContextWindow"].toInteger();
        if (data.window > 0) publish(data);
    }
}
