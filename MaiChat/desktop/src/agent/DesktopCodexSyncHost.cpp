#include "agent/DesktopCodexSyncHost.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopSessionSyncCoordinator.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
QString nextRequest() {
    return "sync-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
}
bool validId(const QString& id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-]{1,128}\\z"));
    return pattern.match(id).hasMatch();
}
QString text(const std::string& value) { return QString::fromStdString(value); }
QJsonObject failure(const QString& error) { return {{"ok", false}, {"error", error}}; }

// The service pages lexically by message_id. Provider item IDs are opaque
// and may repeat in different turns. Keep this display key off execution paths.
QString displayId(const MaiConversationMessage& message) {
    const auto digest = QCryptographicHash::hash(QJsonDocument(QJsonArray{text(message.turnId), text(message.id)})
        .toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("cx%1_%2_%3").arg(message.createdMillis, 16, 10, QChar('0'))
        .arg(message.role == MaiConversationRole::User ? 0 : 1).arg(QString::fromLatin1(digest));
}
QJsonObject messageJson(const QString& thread, const MaiConversationMessage& message) {
    const QString id = displayId(message);
    QJsonArray parts;
    for (const auto& part : message.parts) {
        QJsonObject entry{{"id", id}, {"created", qint64(message.createdMillis)}};
        if (part.kind == MaiConversationPartKind::Text) {
            entry.insert("kind", "text");
            entry.insert("text", text(part.text));
        } else if (part.kind == MaiConversationPartKind::Tool) {
            entry.insert("kind", "tool");
            entry.insert("tool", text(part.toolName));
            entry.insert("detailsAvailable", false);
            using State = MaiConversationToolState;
            entry.insert("state", part.toolState == State::Completed ? "completed" :
                part.toolState == State::Failed ? "error" : part.toolState == State::Canceled ? "canceled" : "running");
        } else continue;  // Never publish reasoning, paths or tool output.
        parts.append(entry);
    }
    if (parts.isEmpty()) return {};
    return {{"id", id}, {"sessionId", thread}, {"role", message.role == MaiConversationRole::User ? "user" : "assistant"},
            {"created", qint64(message.createdMillis)}, {"completed", qint64(message.completedMillis)},
            {"active", message.role != MaiConversationRole::User && message.completedMillis == 0}, {"parts", parts}};
}
}  // namespace

DesktopCodexSyncHost::DesktopCodexSyncHost(DesktopSessionSyncCoordinator& sync, DesktopCodexBackend& backend)
    : sync_(sync), backend_(&backend) {
    backend.observingSync_ = true;
    connect(&backend, &DesktopCodexBackend::syncEvent, this, &DesktopCodexSyncHost::observe);
    connect(&backend, &DesktopCodexBackend::sessionsChanged, this, &DesktopCodexSyncHost::publishPresence);
    for (auto* timer : {&historyTimer_, &flushTimer_}) timer->setSingleShot(true);
    connect(&historyTimer_, &QTimer::timeout, this, &DesktopCodexSyncHost::readNext);
    connect(&flushTimer_, &QTimer::timeout, this, &DesktopCodexSyncHost::flush);
}
DesktopCodexSyncHost::~DesktopCodexSyncHost() {
    if (backend_) backend_->observingSync_ = false;
}
DesktopCodexBackend* DesktopCodexSyncHost::backend() const { return backend_; }
bool DesktopCodexSyncHost::valid() const {
    return sync_.connected_ && sync_.started_ && backend_ && backend_->isReady() &&
        backend_->runtime_->supportsSessionSync() && backend_->configuration_.hostToolsOwnerValid &&
        backend_->configuration_.hostToolsOwnerValid();
}
void DesktopCodexSyncHost::disconnected() {
    publishing_ = refresh_ = false;
    // A fresh login needs a complete first page, even for rows that were
    // already delivered live to the preceding connection.
    for (auto& room : rooms_) {
        room.liveIds.clear();
        room.dirty.clear();
    }
    listed_.clear();
    reading_.clear();
    history_.clear();
    historyTimer_.stop();
    flushTimer_.stop();
    for (auto& command : pending_) command.login.clear();
}
void DesktopCodexSyncHost::publishPresence() {
    if (!valid() || !backend_->catalogLoaded_) return;
    if (publishing_) { refresh_ = true; return; }
    QJsonArray sessions;
    QSet<QString> ids;
    // Never truncate the published catalog in the middle of a page reload.
    if (backend_->hasMoreSessions() && backend_->sessions().size() < 200) {
        backend_->loadMoreSessions();
        return;
    }
    auto entries = backend_->sessions();
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.updatedMillis > b.updatedMillis;
    });
    for (const auto& entry : entries) {
        const QString id = text(entry.id);
        if (!validId(id) || ids.contains(id)) continue;
        QString title = text(entry.title).simplified().left(100);
        title.remove(QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f-\\x9f]")));
        if (!title.isEmpty() && title.back().isHighSurrogate()) title.chop(1);
        if (title.isEmpty()) title = tr("新对话");
        const auto& room = rooms_[id];
        sessions.append(QJsonObject{{"id", id}, {"title", title}, {"updated_at", qint64(entry.updatedMillis)},
                                     {"busy", !room.turn.isEmpty()}, {"turnId", room.turn}});
        ids.insert(id);
        if (sessions.size() == 200) break;
    }
    publishing_ = true;
    const auto epoch = sync_.publishEpoch_;
    QPointer<DesktopCodexSyncHost> guard(this);
    sync_.requester_("session-sync/presence", "POST",
        {{"device_id", sync_.deviceId_}, {"name", sync_.deviceName_}, {"sessions", sessions}},
        [guard, ids, sessions, epoch](const QJsonObject& response, const QString& error) {
            if (!guard || guard->sync_.publishEpoch_ != epoch) return;
            auto& self = *guard;
            self.publishing_ = false;
            if (!self.valid()) return;
            const auto login = response.value("login_session_id").toString();
            if (error.isEmpty() && validId(login)) {
                self.sync_.localLoginSession_ = login;
                self.listed_ = ids;
                for (const auto& item : sessions) {
                    const auto id = item.toObject().value("id").toString();
                    if (!self.sync_.initiallyPublishedSessions_.contains(id)) {
                        self.sync_.initiallyPublishedSessions_.insert(id);
                        self.dirtyRooms_.insert(id);
                        self.history_.enqueue({id, {}});
                    }
                }
                // Omission from a bounded catalog is never a deletion.
                for (const auto& old : self.sync_.initiallyPublishedSessions_ - ids)
                    self.sync_.initiallyPublishedSessions_.remove(old);
                if (!self.flushTimer_.isActive()) self.flushTimer_.start(0);
                if (!self.historyTimer_.isActive()) self.historyTimer_.start(0);
            }
            if (std::exchange(self.refresh_, false)) self.publishPresence();
        });
}
void DesktopCodexSyncHost::readNext() {
    if (!valid() || !reading_.isEmpty()) return;
    while (!history_.isEmpty()) {
        const auto [thread, cursor] = history_.dequeue();
        if (!listed_.contains(thread)) continue;
        // Let live commands and pending publishes drain before requesting
        // another page. Never keep a backlog of decoded pages in the GUI.
        if (sync_.pendingMessagePublishes_.value(thread) > 0 || !rooms_[thread].dirty.isEmpty()) {
            history_.enqueue({thread, cursor});
            historyTimer_.start(300);
            return;
        }
        if (cursor.isEmpty()) rooms_[thread].liveIds.clear();
        readingRoom_ = thread;
        reading_ = nextRequest();
        if (backend_->runtime_->dispatch({{"command", "sync_history"}, {"request_id", reading_},
                {"thread_id", thread}, {"cursor", cursor.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(cursor)}, {"limit", 20}}))
            return;
        reading_.clear();
        sync_.initiallyPublishedSessions_.remove(thread);
    }
}

void DesktopCodexSyncHost::flush() {
    if (!valid()) return;
    const auto dirty = std::exchange(dirtyRooms_, {});
    int budget = 20;
    for (const auto& thread : dirty) {
        if (!listed_.contains(thread)) continue;
        auto& room = rooms_[thread];
        for (const auto& message : std::as_const(room.streaming)) {
            const auto row = messageJson(thread, message);
            if (QJsonDocument(row).toJson(QJsonDocument::Compact).size() <= 72 * 1024)
                room.dirty.insert(displayId(message), row);
        }
        QJsonArray messages, permissions, questions;
        while (budget && !room.dirty.isEmpty()) {
            messages.append(room.dirty.take(room.dirty.firstKey()));
            --budget;
        }
        if (!room.dirty.isEmpty()) dirtyRooms_.insert(thread);
        for (const auto& approval : room.approvals) {
            // Never equate a persistent policy amendment with a one-shot
            // mobile approval. Every offered choice must map to a live key.
            const auto item = QJsonObject{{"id", text(approval.permissionId)}, {"tool", text(approval.title)},
                {"input", text(approval.summary)}, {"allowForSession", false}, {"rememberOnApproval", false}};
            auto next = permissions;
            next.append(item);
            if (QJsonDocument(next).toJson(QJsonDocument::Compact).size() <= 16 * 1024) permissions = next;
        }
        for (const auto& question : room.questions) {
            const auto& field = question.fields.front();
            QJsonArray options;
            for (const auto& option : field.options) options.append(text(option.label));
            auto next = questions;
            next.append(QJsonObject{{"id", text(question.questionId)}, {"sessionId", thread},
                {"question", text(field.prompt)}, {"options", options}});
            if (QJsonDocument(next).toJson(QJsonDocument::Compact).size() <= 16 * 1024) questions = next;
        }
        sync_.publishPage(thread, {{"messages", messages}, {"busy", !room.turn.isEmpty()}, {"turnId", room.turn},
                                   {"permissions", permissions}, {"questions", questions}});
    }
    if (!dirtyRooms_.isEmpty()) flushTimer_.start(100);
}

void DesktopCodexSyncHost::handle(const QJsonObject& envelope) {
    if (!valid() || sync_.localLoginSession_.isEmpty()) return;
    const auto thread = envelope.value("session_id").toString();
    const auto payload = envelope.value("payload").toObject();
    const auto action = payload.value("action").toString();
    const auto sender = envelope.value("from_slot").toString();
    const auto login = envelope.value("from_login_session_id").toString();
    const auto client = envelope.value("client_message_id").toString();
    const auto original = payload.value("requestId").toString();
    if (!validId(client) || !validId(thread) || !validId(login) || !validId(sender)) return;
    // The authenticated channel supplies the sender. Reject a replaced
    // sender login even if an older command is delivered after a catalog push.
    for (const auto& entry : std::as_const(sync_.remoteDevices_)) {
        const auto device = entry.toObject();
        if (device.value("device_slot").toString() == sender &&
            device.value("login_session_id").toString() != login)
            return sync_.acknowledge(envelope.value("id").toInt());
    }
    const auto reject = [&](const QString& why) { sync_.respondToCommand(envelope, failure(why)); };
    // Authenticate via the existing account channel. Bind retries to the
    // sender's login and stable input request, even after transport ID changes.
    const bool input = action == "prompt" || action == "steer";
    if (input && (!validId(original) || original.size() > 96)) return reject(tr("消息请求编号无效"));
    const QString key = sender + ":" + login + ":" + thread + ":" + (input ? "input:" + original : "op:" + client);
    const auto fingerprint = QCryptographicHash::hash(QJsonDocument(payload).toJson(QJsonDocument::Compact),
                                                     QCryptographicHash::Sha256);
    if (results_.contains(key)) {
        const auto cached = results_.value(key);
        if (cached.fingerprint != fingerprint) return reject(tr("请求编号已被使用"));
        return sync_.respondToCommand(envelope, cached.value);
    }
    for (const auto& waiting : std::as_const(pending_)) {
        if (waiting.key != key) continue;
        if (waiting.envelope.value("id") != envelope.value("id")) reject(tr("原请求仍在处理中，请先查看会话"));
        return;
    }
    if (pending_.size() >= 64) return reject(tr("设备繁忙，请稍后重试"));
    const bool create = thread == "session_lifecycle" && action == "session_create";
    if (!create && !listed_.contains(thread)) return reject(tr("此设备上没有该对话"));
    const auto id = nextRequest();
    QJsonObject operation{{"request_id", id}, {"thread_id", thread}};
    if (create) {
        if (payload.contains("workspace_path")) return reject(tr("请使用电脑的默认工作区"));
        operation = {{"command", "start"}, {"request_id", id}};
    } else if (input) {
        const auto body = payload.value("text").toString();
        if (body.trimmed().isEmpty() || body.toUtf8().size() > 16 * 1024)
            return reject(tr("请输入有效文字"));
        if (!payload.value("quoteMessageId").toString().isEmpty() || payload.contains("attachments") ||
            payload.contains("images") || payload.contains("videos") || payload.contains("local_files") ||
            payload.contains("resolved_attachments"))
            return reject(tr("此电脑暂不支持远程附件或引用，请保留草稿"));
        operation.insert("command", "send");
        operation.insert("text", body);
        if (action == "steer") {
            const auto turn = payload.value("turnId").toString();
            if (turn.isEmpty() || turn != rooms_[thread].turn) return reject(tr("当前任务已变化"));
            operation.insert("expected_turn_id", turn);
        }
    } else if (action == "stop") {
        const auto turn = payload.value("turnId").toString();
        if (turn.isEmpty() || turn != rooms_[thread].turn) return reject(tr("当前任务已变化"));
        operation.insert("command", "interrupt");
        operation.insert("expected_turn_id", turn);
    } else if (action == "permission") {
        const auto prompt = payload.value("id").toString();
        const auto answer = payload.value("decision").toString();
        const auto approval = rooms_[thread].approvals.value(prompt);
        QString choice;
        for (const auto& item : approval.choices) {
            using Kind = MaiConversationPermissionChoiceKind;
            if ((answer == "approved" && item.kind == Kind::Approve) ||
                (answer == "denied" && item.kind == Kind::Reject && item.title == "Deny")) {
                choice = text(item.key);
                break;
            }
        }
        if (choice.isEmpty()) return reject(tr("请在所属电脑确认此权限请求"));
        operation.insert("command", "decide_approval");
        operation.insert("approval_id", prompt);
        operation.insert("choice_key", choice);
    } else if (action == "answer") {
        const auto question = payload.value("id").toString();
        const auto answer = payload.value("text").toString();
        if (!rooms_[thread].questions.contains(question) || answer.trimmed().isEmpty() ||
            answer.toUtf8().size() > 16384 || payload.contains("attachments"))
            return reject(tr("请检查当前问题和文字回答"));
        operation.insert("command", "answer_question");
        operation.insert("question_id", question);
        operation.insert("answers", QJsonArray{QJsonArray{answer}});
    } else if (action == "get_session" || action == "set_model") {
        operation.insert("command", "model_configuration");
        if (action == "set_model") {
            if (!rooms_[thread].turn.isEmpty() || payload.value("model").toString().isEmpty())
                return reject(tr("当前不能更换模型"));
            operation.insert("command", "select_model");
            operation.insert("model_route", payload.value("model"));
            if (payload.contains("reasoningEffort")) operation.insert("effort", payload.value("reasoningEffort"));
        }
    } else return reject(tr("此操作暂不支持，请在所属电脑操作"));

    const bool resume = !create && !rooms_[thread].opened;
    pending_.insert(id, {envelope, operation, thread, key, sync_.localLoginSession_, fingerprint, resume});
    const QJsonObject open{{"command", "resume"}, {"request_id", id}, {"thread_id", thread}};
    if (!backend_->runtime_->dispatch(resume ? open : operation))
        return finish(id, failure(tr("电脑未能受理请求")));
    QTimer::singleShot(30000, this, [this, id] {
        if (pending_.contains(id)) finish(id, failure(tr("未收到执行回执，请检查会话后再试")));
    });
}

void DesktopCodexSyncHost::finish(const QString& id, const QJsonObject& result) {
    const auto command = pending_.take(id);
    if (command.key.isEmpty()) return;
    results_.insert(command.key, {command.fingerprint, result});
    resultOrder_.enqueue(command.key);
    while (resultOrder_.size() > 512) results_.remove(resultOrder_.dequeue());
    if (valid() && !command.login.isEmpty() && command.login == sync_.localLoginSession_)
        sync_.respondToCommand(command.envelope, result);
}

void DesktopCodexSyncHost::observe(const QString& thread, const QString& kind, const QString& request,
                                   const std::vector<MaiConversationEvent>& events) {
    if (!backend_ || !backend_->isReady()) return;
    if (!reading_.isEmpty() && reading_ == request && thread == readingRoom_) {
        reading_.clear();
        if (!valid() || !listed_.contains(thread)) {
            historyTimer_.start(100);
            return;
        }
        if (kind == "error") sync_.initiallyPublishedSessions_.remove(thread);
        historyTimer_.start(300);
    }
    if (pending_.contains(request)) {
        const auto command = pending_.value(request);
        if (kind == "error") return finish(request, failure(tr("电脑未能执行此请求，请检查原会话")));
        if (kind == "session_started" && command.room == "session_lifecycle" && validId(thread)) {
            rooms_[thread].opened = true;
            return finish(request, {{"ok", true}, {"session_id", thread}});
        }
        if (thread != command.room) return;
        if (kind == "session_started" && command.resuming) {
            rooms_[thread].opened = true;
            pending_[request].resuming = false;
            if (!valid() || command.login != sync_.localLoginSession_ || !listed_.contains(thread) ||
                !backend_->runtime_->dispatch(command.operation))
                finish(request, failure(tr("原设备连接已失效")));
            return;
        }
        if (kind == "accepted" || kind == "approval_queued") {
            QJsonObject result{{"ok", true}, {"requestId", command.envelope.value("payload").toObject().value("requestId")}};
            if (command.operation.value("command") == "answer_question")
                result.insert("question_id", command.operation.value("question_id"));
            return finish(request, result);
        }
    }
    if (!validId(thread)) return;
    if (kind == "session_started") rooms_[thread].opened = true;
    if (!rooms_.contains(thread)) return;
    auto& room = rooms_[thread];
    bool changed = false;
    const auto update = [&](const MaiConversationMessage& message, bool history) {
        auto row = messageJson(thread, message);
        if (row.isEmpty()) return;
        const auto key = row.value("id").toString();
        if (history && room.liveIds.contains(key)) return;
        if (!sync_.connected_) return;  // Reconnect reads the canonical store.
        if (!history) {
            if (room.liveIds.size() >= 256) room.liveIds.clear();
            room.liveIds.insert(key);
        }
        if (QJsonDocument(row).toJson(QJsonDocument::Compact).size() > 72 * 1024) {
            row.insert("parts", QJsonArray{QJsonObject{{"id", key}, {"kind", "text"},
                {"text", tr("消息过长，请在所属电脑查看完整内容")}}});
        }
        if (!room.dirty.contains(key) && room.dirty.size() >= 64) {
            // A burst larger than the live budget is recovered from Core.
            room.dirty.erase(room.dirty.begin());
            sync_.initiallyPublishedSessions_.remove(thread);
        }
        room.dirty.insert(key, row);
        changed = true;
    };
    for (const auto& event : events) {
        const auto& body = event.body;
        if (const auto* page = std::get_if<MaiConversationHistoryResult>(&body)) {
            if (!request.startsWith("sync-") || !listed_.contains(thread) || !valid()) continue;
            for (const auto& message : page->messages) update(message, true);
            if (page->hasMore) history_.enqueue({thread, text(page->nextCursor)});
        } else if (const auto* message = std::get_if<MaiConversationMessage>(&body)) {
            const auto key = text(message->id);
            if (message->role == MaiConversationRole::Assistant && message->completedMillis == 0 &&
                !message->parts.empty() && message->parts.front().kind == MaiConversationPartKind::Text &&
                message->parts.front().text.size() <= 72 * 1024 && room.streaming.size() < 16)
                room.streaming.insert(key, *message);
            else room.streaming.remove(key);
            update(*message, false);
        } else if (const auto* delta = std::get_if<MaiConversationTextDelta>(&body)) {
            auto it = room.streaming.find(text(delta->messageId));
            if (it != room.streaming.end() && it->parts.front().text.size() < 72 * 1024) {
                if (delta->text.size() > 72 * 1024 - it->parts.front().text.size()) continue;
                it->parts.front().text += delta->text;
                changed = true;
            }
        } else if (const auto* removed = std::get_if<MaiConversationMessageRemoved>(&body)) {
            const auto message = room.streaming.take(text(removed->messageId));
            if (!message.id.empty()) {
                // The room protocol is upsert-only. Replace a withdrawn live
                // item at the same key so no partial content remains visible.
                auto row = messageJson(thread, message);
                row.insert("parts", QJsonArray{});
                row.insert("active", false);
                room.dirty.insert(displayId(message), row);
                changed = true;
            }
        } else if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&body)) {
            const auto id = text(receipt->requestId);
            if (!pending_.contains(id) || pending_.value(id).room != thread) continue;
            for (const auto& sibling : events) {
                const auto* message = std::get_if<MaiConversationMessage>(&sibling.body);
                if (message && message->id == receipt->messageId) {
                    finish(id, {{"ok", true}, {"accepted", true}, {"user_message_id", displayId(*message)},
                                {"turnId", text(message->turnId)}});
                    break;
                }
            }
        } else if (const auto* activity = std::get_if<MaiConversationActivity>(&body)) {
            if (activity->running) room.turn = text(activity->turnId);
            else if (room.turn == text(activity->turnId)) {
                room.turn.clear();
                room.streaming.clear();
                room.approvals.clear();
                room.questions.clear();
            }
            changed = true;
        } else if (const auto* approval = std::get_if<MaiConversationApproval>(&body)) {
            if (approval->summary.size() <= 15 * 1024 && room.approvals.size() < 32)
                room.approvals.insert(text(approval->permissionId), *approval);
            changed = true;
        } else if (const auto* closed = std::get_if<MaiConversationApprovalRemoved>(&body)) {
            room.approvals.remove(text(closed->permissionId));
            changed = true;
        } else if (const auto* question = std::get_if<MaiConversationQuestion>(&body)) {
            // The mobile reply protocol carries exactly one non-secret field.
            if (question->fields.size() == 1 && !question->fields.front().secret && room.questions.size() < 16)
                room.questions.insert(text(question->questionId), *question);
            changed = true;
        } else if (const auto* closed = std::get_if<MaiConversationQuestionRemoved>(&body)) {
            room.questions.remove(text(closed->questionId));
            changed = true;
        } else if (const auto* model = std::get_if<MaiConversationModelState>(&body)) {
            if (pending_.contains(request) && pending_.value(request).room == thread)
                finish(request, {{"ok", true}, {"session", thread}, {"model", text(model->modelId)},
                                 {"reasoningEffort", text(model->effort)}, {"wire", "responses"}});
        }
    }
    if (!changed) return;
    dirtyRooms_.insert(thread);
    if (valid() && !flushTimer_.isActive()) flushTimer_.start(100);
}
