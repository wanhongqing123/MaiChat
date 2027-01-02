#include "agent/DesktopSessionMessage.h"
#include "agent/DesktopCodexSyncHost.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopSessionSyncCoordinator.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFile>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include "agent/DesktopSessionAttachments.h"
#include "MaiSessionTaskManagement.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QUuid>
#include <algorithm>
#include <utility>

namespace {
// The display identity lives with this account's native thread, not its
// editable title. Never publish the provider's thread ID or reuse a grant.
QString historySetting(const QString& account, const QString& thread) {
    const auto identity = QJsonDocument(QJsonArray{account, thread}).toJson(QJsonDocument::Compact);
    return "connectorHistory/v2/" + QString::fromLatin1(QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex());
}

QString connectorRoomId(const QString& account, const QString& thread) {
    const auto key = historySetting(account, thread);
    QSettings settings;
    auto history = settings.value(key).toString();
    static const QRegularExpression token(QStringLiteral("\\A[0-9a-f]{32}\\z"));
    if (!token.match(history).hasMatch()) {
        history = QUuid::createUuid().toString(QUuid::Id128);
        settings.setValue(key, history);
    }
    return "hcx_v2_" + history + "_" + QUuid::createUuid().toString(QUuid::Id128);
}

QString nextRequest() {
    return "sync-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
}
bool validId(const QString& id) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-]{1,128}\\z"));
    return pattern.match(id).hasMatch();
}
QString directoryTitle(const QString& name, qsizetype limit) {
    // Let the regex engine parse both control ranges. A missing upper bound
    // in a C++ string literal turns the final hyphen into a literal match.
    static const QRegularExpression controls(QStringLiteral("[\\x00-\\x1f\\x7f-\\x9f]"));
    auto title = name.simplified().left(limit);
    title.remove(controls);
    if (!title.isEmpty() && title.back().isHighSurrogate()) title.chop(1);
    return title;
}
// Use the authenticated device catalog for both admission and late replies.
// A slot can belong to a different login by the time the CLI answers.
bool currentSender(const QJsonArray& devices, const QJsonObject& envelope) {
    return std::any_of(devices.begin(), devices.end(), [&](const QJsonValue& entry) {
        const auto row = entry.toObject();
        return row["device_slot"] == envelope["from_slot"] &&
               row["login_session_id"] == envelope["from_login_session_id"] && row["online"].toBool();
    });
}
QString text(const std::string& value) { return QString::fromStdString(value); }
QJsonObject failure(const QString& error) { return {{"ok", false}, {"error", error}}; }

QString policyName(const MaiConversationPermissionState& state) {
    using P = MaiConversationPermissionPolicy;
    if (!state.policy) return {};
    return state.policy == P::FullAccess ? "full_access" : state.policy == P::Assisted ? "assisted" : "ask";
}
QJsonArray modelChoices(const MaiConversationModelState& state) {
    QJsonArray rows;
    for (const auto& model : state.choices) {
        QJsonArray efforts;
        for (const auto& effort : model.efforts) efforts.append(text(effort));
        rows.append(QJsonObject{{"id",text(model.id)},{"title",text(model.title)},{"efforts",efforts}});
    }
    return rows;
}

// The service pages lexically by message_id. Provider item IDs are opaque
// and may repeat in different turns. Keep this display key off execution paths.
QString displayId(const MaiConversationMessage& message) {
    const auto digest = QCryptographicHash::hash(QJsonDocument(QJsonArray{text(message.turnId), text(message.id)})
        .toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("cx%1_%2_%3").arg(message.createdMillis, 16, 10, QChar('0'))
        .arg(message.role == MaiConversationRole::User ? 0 : 1).arg(QString::fromLatin1(digest));
}
// Replies, including errors, have to match the viewer’s exact read request.
QJsonObject detailResult(const QJsonObject& envelope, QJsonObject result) {
    const auto payload = envelope["payload"].toObject();
    if (payload["action"] != "get_tool_detail") return result;
    for (const auto* field : {"requestId", "messageId", "partId", "field"})
        result.insert(field, payload[field].toString().left(128));
    result.insert("sessionId", envelope["session_id"].toString());
    result.insert("offset", payload["offset"].toInteger());
    return result;
}

QJsonObject messageJson(const QString& thread, const MaiConversationMessage& message) {
    const QString id = displayId(message);
    // Never export local turn/item composite paths. Maintain the old
    // sortable remote identity and the exact part key used for lazy reads.
    MaiConversationMessage visible;
    visible.id = id.toStdString();
    visible.role = message.role;
    visible.turnId = message.turnId;
    visible.createdMillis = message.createdMillis;
    visible.completedMillis = message.completedMillis;
    visible.imported = message.imported;
    int images = 0;
    for (auto part : message.parts) {
        if (part.modelDraft) continue;
        if (part.kind == MaiConversationPartKind::Image &&
            (part.attachmentId.rfind("local-image-", 0) == 0 || part.attachmentId.rfind("connector-image-", 0) == 0))
            ++images;
        if (part.kind != MaiConversationPartKind::Text && part.kind != MaiConversationPartKind::Tool) continue;
        part.createdMillis = message.createdMillis;
        part.id = visible.id;
        if (!visible.parts.empty()) part.id += "_" + std::to_string(visible.parts.size());
        visible.parts.push_back(std::move(part));
    }
    if (images && message.role == MaiConversationRole::User) {
        if (visible.parts.empty()) {
            MaiConversationPart caption;
            caption.id = visible.id;
            visible.parts.push_back(std::move(caption));
        }
        auto& body = visible.parts.front().text;
        body = QStringLiteral("[图片 × %1]").arg(images).toStdString() + (body.empty() ? "" : "\n" + body);
    }
    const bool active = message.role != MaiConversationRole::User && message.completedMillis == 0;
    auto row = desktopSessionMessage(thread, visible, active);
    if (row.isEmpty()) return {};
    auto parts = row.value("parts").toArray();
    for (int i = 0; i < parts.size(); ++i) {
        const auto& part = visible.parts[i];
        if (part.kind != MaiConversationPartKind::Tool) continue;
        auto entry = parts[i].toObject();
        // Existing owner-only detail grants are not public display fields.
        const bool shell = thread.startsWith("hcx_") && !part.detailRevision.empty() &&
                           (part.toolName == "commandExecution" || part.toolName == "fileChange");
        entry.insert("detailsAvailable", shell);
        if (shell) {
            entry.insert("text", text(part.text));
            entry.insert("detailRevision", text(part.detailRevision));
        }
        parts[i] = entry;
    }
    row["parts"] = parts;
    return row;
}

// Publish ordinary text rows so older viewers can still read the pieces.
// Leave room in the 96 KiB frame for two 16 KiB state sections and routing.
// Split after projecting public fields, never the native event or tool data.
constexpr size_t kStreamPreviewBytes = 95 * 1024;
constexpr int kTextPieceBytes = 48 * 1024;
constexpr int kMaxTextPieces = 64;
QList<QJsonObject> publicationRows(QJsonObject row, qsizetype available) {
    if (QJsonDocument(row).toJson(QJsonDocument::Compact).size() <= available) return {row};
    const auto id = row["id"].toString();
    const auto parts = row["parts"].toArray();
    const auto fallback = [&] {
        row["parts"] = QJsonArray{QJsonObject{{"id", id}, {"kind", "text"},
            {"text", QObject::tr("消息超过同步容量，请在所属电脑查看完整内容")}}};
        return QList<QJsonObject>{row};
    };
    if (row["active"].toBool()) return {}; // Wait for the complete authoritative snapshot.
    if (row["role"] != "assistant" || parts.isEmpty()) return fallback();
    QStringList lines;
    for (const auto& value : parts) {
        const auto part = value.toObject();
        if (part["kind"] != "text") return fallback();
        lines.append(part["text"].toString());
    }
    const auto bytes = lines.join("\n\n").toUtf8();
    if (bytes.size() > kMaxTextPieces * kTextPieceBytes) return fallback();
    const auto revision = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    QList<QJsonObject> rows;
    for (qsizetype begin = 0; begin < bytes.size();) {
        if (rows.size() >= kMaxTextPieces) return fallback();
        qsizetype end = begin;
        int budget = kTextPieceBytes;
        while (end < bytes.size()) {
            const auto c = static_cast<unsigned char>(bytes[end]);
            // Escaped control characters can cost six bytes in compact JSON.
            budget -= c < 32 ? 6 : (c == '"' || c == '\\' ? 2 : 1);
            if (budget < 0) break;
            ++end;
        }
        while (end < bytes.size() && (bytes[end] & 0xc0) == 0x80) --end;
        auto piece = row;
        const auto key = rows.isEmpty() ? id : id + QStringLiteral("_s%1").arg(rows.size(), 2, 10, QChar('0'));
        piece["id"] = key;
        auto part = parts.first().toObject();
        part["id"] = key;
        part["text"] = QString::fromUtf8(bytes.constData() + begin, end - begin);
        piece["parts"] = QJsonArray{part};
        rows.append(piece);
        begin = end;
    }
    if (rows.size() < 2) return fallback();
    for (int i = 0; i < rows.size(); ++i) {
        rows[i]["textChunk"] = QJsonObject{{"id", id}, {"index", i}, {"count", rows.size()}, {"sha256", revision}};
        if (QJsonDocument(rows[i]).toJson(QJsonDocument::Compact).size() > qMin<qsizetype>(available, 56 * 1024))
            return fallback();
    }
    return rows;
}
}  // namespace

DesktopCodexSyncHost::DesktopCodexSyncHost(DesktopSessionSyncCoordinator& sync) : sync_(sync) {
    connect(&directoryTimer_, &QTimer::timeout, this, &DesktopCodexSyncHost::publishPresence);
    for (auto* timer : {&flushTimer_, &directoryTimer_}) timer->setSingleShot(true);
    connect(&flushTimer_, &QTimer::timeout, this, &DesktopCodexSyncHost::flush);
}
void DesktopCodexSyncHost::attach(DesktopCodexBackend& backend) {
    backend_ = &backend;
    backend.taskHost_ = this;
    backend.observingSync_ = true;
    // The Codex account owns its own schedule namespace. A serialized worker
    // shares the existing durable task state machine without opening MaiAgent.
    taskWorker_.setMaxThreadCount(1);
    connect(&poll_, &QTimer::timeout, this, &DesktopCodexSyncHost::pollTasks);
    poll_.start(1000);
    connect(&backend, &DesktopCodexBackend::syncEvent, this, &DesktopCodexSyncHost::observe);
    connect(&backend, &DesktopCodexBackend::sessionsChanged, this, &DesktopCodexSyncHost::publishPresence);
}
void DesktopCodexSyncHost::revokeShares() {
    for (const auto& room : shared_.keys()) unshare(room);
}
DesktopCodexSyncHost::~DesktopCodexSyncHost() {
    if (backend_ && backend_->taskHost_ == this) {
        backend_->taskHost_.clear();
        backend_->observingSync_ = false;
        backend_->scheduleStore_.reset();
    }
}
DesktopCodexBackend* DesktopCodexSyncHost::backend() const { return backend_; }
bool DesktopCodexSyncHost::valid() const {
    return sync_.connected_ && sync_.started_ && (ownerActive() || canShare());
}
bool DesktopCodexSyncHost::canShare() const {
    return !sync_.conversationOwner_.cloudAccountId.isEmpty() && sync_.conversationCurrent_ && sync_.conversationCurrent_() &&
        (!backend_ || backend_->cloudAccountId() == sync_.conversationOwner_.cloudAccountId);
}
bool DesktopCodexSyncHost::ownerActive() const {
    return backend_ && backend_->isReady() && backend_->runtime_->supportsSessionSync() &&
           backend_->configuration_.hostToolsOwnerValid && backend_->configuration_.hostToolsOwnerValid();
}
// This adapter translates the existing authenticated device mailbox into
// typed conversation commands. No transport may choose an arbitrary local
// thread or pass a provider request through to the CLI.
QString DesktopCodexSyncHost::share(const std::shared_ptr<MaiConversationSession>& session, const QString& name) {
    if (!valid() || !canShare() || !session ||
        session->identity().accountId != sync_.conversationOwner_.cloudAccountId.toStdString() ||
        session->identity().conversationId.empty())
        return {};
    const bool google = session->identity().backendId == "host-antigravity";
    if (google ? session->identity().conversationId.rfind("agy:",0) != 0 :
        (session->identity().backendId != "host-codex" || session->identity().conversationId.rfind("agy:",0) == 0))
        return {};

    auto title = directoryTitle(name, 96);
    title = (google ? QStringLiteral("Google · ") : QStringLiteral("Codex · ")) + (title.isEmpty() ? tr("新对话") : title);
    const auto threadId = text(session->identity().conversationId);
    const auto existing = sharedBySession_.value(threadId);
    if (auto entry = shared_.value(existing); entry && entry->session.lock() == session) {
        if (entry->title != title) {
            entry->title = title;
            directoryTimer_.start(50);
        }
        return existing;
    }
    const auto id = connectorRoomId(sync_.conversationOwner_.cloudAccountId, threadId);
    const auto channel = std::make_shared<Shared>();
    channel->scope = channel->binding.activate(session->identity());
    channel->session = session;
    channel->port = session->port(MaiConversationSession::Access::OwnerRelay);
    if (!channel->port->capabilities().send) return {};
    channel->title = title;
    channel->updated = QDateTime::currentMSecsSinceEpoch();
    shared_.insert(id, channel);
    channel->threadId = threadId;
    sharedBySession_.insert(threadId,id);
    rooms_[id].opened = true;
    const QPointer<DesktopCodexSyncHost> guard(this);
    channel->port->open(channel->scope, [guard, id](MaiConversationEvent event) {
        if (guard) guard->relayEvent(id, std::move(event));
    });
    // Coalesce a directory page into one presence instead of publishing
    // every intermediate prefix of a large connector catalog.
    if (!directoryTimer_.isActive()) directoryTimer_.start(50);
    return id;
}

void DesktopCodexSyncHost::unshare(const QString& id) {
    const auto channel = shared_.take(id);
    if (!channel) return;
    if (sharedBySession_.value(channel->threadId) == id) sharedBySession_.remove(channel->threadId);
    channel->binding.invalidate();
    channel->port->close();
    listed_.remove(id);
    dirtyRooms_.remove(id);
    rooms_.remove(id);
    for (const auto& key : pending_.keys())
        if (pending_.value(key).room == id) finish(key, failure(tr("此会话已停止共享")));
    sync_.finishDeletedRoom(id);
    // Revoke local access first. Only the temporary display room is removed;
    // the original host history and running task remain untouched.
    if (valid()) {
        directoryTimer_.start(50);
        sync_.requester_("session-sync/room-delete", "POST", {{"session_id", id}}, [](const auto&, const auto&) {});
    }
}

void DesktopCodexSyncHost::clearHistory(const QString& id, DesktopSessionSyncCoordinator::Completion done) {
    // room-delete only removes synchronized history/state, never the catalog
    // grant. Keep the existing room and re-publish its empty snapshot.
    const auto channel = shared_.value(id);
    if (!valid() || !canShare() || !channel) return done({}, tr("共享会话已变更"));
    // The native clear has already succeeded. Do not reattach its old
    // transcript after a future share, even if the relay is unavailable.
    QSettings().remove(historySetting(sync_.conversationOwner_.cloudAccountId, channel->threadId));
    channel->shells.clear();
    channel->receipts.clear();
    rooms_[id] = {};
    rooms_[id].opened = true;
    dirtyRooms_.remove(id);
    sync_.finishDeletedRoom(id);
    const QPointer<DesktopCodexSyncHost> owner(this);
    sync_.requester_("session-sync/room-delete", "POST", {{"session_id", id}},
        [owner, id, login = sync_.localLoginSession_, done = std::move(done)](const QJsonObject&, const QString& error) {
            if (!owner || !owner->valid() || owner->sync_.localLoginSession_ != login || !owner->isShared(id)) return;
            if (error.isEmpty()) {
                for (const auto& value : owner->sync_.remoteDevices()) {
                    const auto device = value.toObject();
                    if (!device["online"].toBool()) continue;
                    owner->sync_.queuePayload(device["device_slot"].toString(), device["login_session_id"].toString(),
                                              id, "event", {{"type","connector_history_cleared"}});
                }
                owner->publishPresence();
            }
            done({}, error);
        });
}

void DesktopCodexSyncHost::relayCommand(const QString& id) {
    const auto pending = pending_.value(id);
    const auto channel = shared_.value(pending.room);
    if (!channel || channel->session.expired()) return finish(id, failure(tr("共享已失效")));
    if (pending.friendReceipt) return finish(id, failure(tr("好友会话已停用")));
    const auto op = pending.operation;
    const auto kind = op["command"].toString();
    auto request = id;
    MaiConversationCommandBody body;
    if (kind == "connector_command") {
        // This is an authenticated account operation, never a friend action.
        // Resolve the native ID from the live grant, not from the payload.
        if (op["name"] == "task_result") {
            const auto* task = channel->tasks.object(op["argument"].toString());
            if (!task || task->sender != pending.envelope["from_login_session_id"].toString() ||
                task->slot != pending.envelope["from_slot"].toString() ||
                !currentSender(sync_.remoteDevices_,pending.envelope))
                return finish(id,failure(tr("未找到此设备发起的任务")));
            auto result = task->result();
            result["ok"] = true;
            return finish(id,result);
        }
        // Keep the room, catalog and receipt on the authenticated owner port.
        if (op["name"] == "select_model") {
            const auto choice = QJsonDocument::fromJson(op["argument"].toString().toUtf8()).object();
            const auto model = choice["model"].toString();
            const auto effort = choice["reasoningEffort"];
            for (const auto& item : channel->models) {
                const auto row = item.toObject();
                if (model.isEmpty() || row["id"] != model) continue;
                MaiConversationModelSelect select{model.toStdString(), std::nullopt};
                if (!effort.isUndefined()) {
                    if (!effort.isString() || channel->model != model ||
                        !row["efforts"].toArray().contains(effort)) break;
                    select.effort = effort.toString().toStdString();
                }
                return channel->port->dispatch({channel->scope, id.toStdString(), std::move(select)});
            }
            return finish(id, failure(tr("模型或思考强度已变化，请重新打开设置")));
        }
        // Google mode changes must never enter the Codex command handler.
        if ((channel->scope.identity.backendId != "host-codex" && op["name"] != "mode") ||
            !sync_.connectorCommand_ || pending.friendReceipt)
            return finish(id, failure(tr("当前连接器不可用")));
        QPointer<DesktopCodexSyncHost> guard(this);
        sync_.connectorCommand_(channel->threadId, op["name"].toString(), op["argument"].toString(),
            [guard, id](const QJsonObject& result) {
                if (guard && guard->pending_.contains(id)) guard->finish(id, result);
            });
        return;
    }
    if (kind == "get_tool_detail") {
        const auto payload = pending.envelope["payload"].toObject();
        const auto message = payload["messageId"].toString();
        const auto* target = channel->shells.object(message);
        if (!target || payload["partId"] != message)
            return finish(id, failure(tr("找不到此命令，请重新打开会话")));
        auto read = target->read;
        const auto field = payload["field"].toString();
        read.field = field == "input" ? MaiConversationToolField::Input :
                     field == "output" ? MaiConversationToolField::Output : MaiConversationToolField::Error;
        read.structuredInput = true;
        read.maxBytes = payload["limit"].toInt();
        read.cursor = std::to_string(payload["offset"].toInteger());
        body = std::move(read);
    } else if (kind == "send") {
        request = pending.envelope["payload"].toObject()["requestId"].toString();
        if (request.startsWith("mct-") && (!rooms_[pending.room].turn.isEmpty() ||
            !channel->inputs.isEmpty() || channel->tasks.contains(request)))
            return finish(id,failure(tr("请核对目标会话，未重复投递任务")));
        if (channel->inputs.contains(request)) return finish(id, failure(tr("消息仍在处理中")));
        channel->inputs.insert(request, id);
        QString prompt = op["text"].toString();
        for (const auto& value : pending.attachments) {
            // Native media has no workspace path. The original attachment
            // reference is still used by the receipt and remote history.
            if (value.toObject()["path"].toString().isEmpty()) continue;
            const auto name = QFileInfo(value.toObject()["path"].toString()).fileName();
            prompt += "\n[" + tr("附件") + "] .maichat/session-attachments/" + name;
        }
        body = MaiConversationSend{prompt.toStdString(), pending.connectorMedia, {}};
    } else if (kind == "interrupt") {
        body = MaiConversationInterrupt{op["expected_turn_id"].toString().toStdString()};
    } else if (kind == "decide_approval") {
        body = MaiConversationPermissionDecision{op["approval_id"].toString().toStdString(),
                                                 op["choice_key"].toString().toStdString()};
    } else if (kind == "answer_question") {
        body =
            MaiConversationQuestionAnswer{op["question_id"].toString().toStdString(),
                                          {{pending.envelope["payload"].toObject()["text"].toString().toStdString()}}};
    } else if (kind == "select_permission_policy") {
        using P = MaiConversationPermissionPolicy;
        const auto policy = op["policy"].toString();
        body = MaiConversationPermissionSelect{policy == "full_access" ? P::FullAccess :
                                                policy == "assisted" ? P::Assisted : P::Ask};
    } else if (kind == "select_model") {
        MaiConversationModelSelect select;
        select.modelId = op["model_route"].toString().toStdString();
        if (op.contains("effort")) select.effort = op["effort"].toString().toStdString();
        body = select;
    } else if (kind == "model_configuration") {
        return finish(id, {{"ok", true},
                           {"session", pending.room},
                           {"model", channel->model}, {"models",channel->models}, {"policy",channel->policy},
                           {"reasoningEffort", channel->effort},
                           {"wire", "responses"}});
    } else
        return finish(id, failure(tr("不支持此会话操作")));
    channel->port->dispatch({channel->scope, request.toStdString(), std::move(body)});
}

// Both embedded and connector sessions confirm by message ID. The user
// row can already be queued when its receipt binds it to the original files.
void DesktopCodexSyncHost::rememberInput(const Command& command, const QString& key) {
    if (command.attachments.isEmpty() && command.quote.isEmpty()) return;
    QJsonArray parts;
    if (!command.quote.isEmpty())
        parts.append(QJsonObject{{"id", key + "_quote"}, {"kind", "quote"},
            {"messageId", command.quote}, {"preview", command.preview}});
    const auto prompt = command.operation.value("text").toString();
    if (!prompt.isEmpty()) parts.append(QJsonObject{{"id", key}, {"kind", "text"}, {"text", prompt}});
    for (const auto& file : command.attachments) {
        const auto ref = file.toObject();
        parts.append(QJsonObject{{"id", key + "_" + QString::number(parts.size())},
            {"kind", ref.value("kind")}, {"attachment_id", ref.value("attachment_id")},
            {"filename", ref.value("name")}, {"name", ref.value("name")},
            {"mimeType", ref.value("content_type")}});
    }
    inputParts_.insert(command.room + ":" + key, new QJsonArray(parts),
                       int(QJsonDocument(parts).toJson(QJsonDocument::Compact).size()) + 128);
    auto room = rooms_.find(command.room);
    if (room != rooms_.end() && room->dirty.contains(key)) room->dirty[key].insert("parts", parts);
}

void DesktopCodexSyncHost::relayEvent(const QString& room, MaiConversationEvent event) {
    const auto channel = shared_.value(room);
    if (!channel || !channel->binding.deliver(event) || !canShare()) return;
    auto& body = event.body;
    if (std::holds_alternative<MaiConversationMessage>(body) ||
        std::holds_alternative<MaiConversationTurnOutcome>(body))
        for (const auto& key : channel->tasks.keys()) channel->tasks.object(key)->observe(body);
    if (const auto* model = std::get_if<MaiConversationModelState>(&body)) {
        channel->model = text(model->modelId);
        channel->effort = text(model->effort);
        channel->models = modelChoices(*model);
        const auto id = text(model->requestId);
        const auto pending = pending_.value(id);
        if (pending.room == room && pending.operation["command"] == "connector_command" &&
            pending.operation["name"] == "select_model") {
            finish(id, {{"ok",true},{"session",room},{"model",channel->model},
                        {"models",channel->models},{"reasoningEffort",channel->effort},{"wire","responses"}});
        } else if (pending.room == room && pending.operation["command"] == "select_model")
            finish(id, {{"ok",true}});
        return;
    }
    if (const auto* policy = std::get_if<MaiConversationPermissionState>(&body)) {
        channel->policy = policyName(*policy);
        const auto id = text(policy->requestId);
        if (pending_.value(id).room == room && pending_.value(id).operation["command"] == "select_permission_policy")
            finish(id, {{"ok",channel->policy == pending_.value(id).operation["policy"].toString()}});
        return;
    }
    if (const auto* page = std::get_if<MaiConversationToolPage>(&body)) {
        const auto id = text(page->requestId);
        const auto pending = pending_.value(id);
        if (pending.room != room || pending.operation["command"] != "get_tool_detail") return;
        const auto query = pending.envelope["payload"].toObject();
        const auto* target = channel->shells.object(query["messageId"].toString());
        const auto field = page->field == MaiConversationToolField::Input ? "input" :
                           page->field == MaiConversationToolField::Output ? "output" : "error";
        if (!target || target->read.messageId != page->messageId || target->read.partId != page->partId ||
            query["field"] != field || page->revision.empty())
            return finish(id, failure(tr("命令详情已失效")));
        const auto revision = text(page->revision);
        if (query.contains("detailRevision") && query["detailRevision"] != revision)
            return finish(id, {{"ok", false}, {"errorCode", "busy"}, {"error", tr("命令详情已更新")}});
        return finish(id, {{"ok", true}, {"tool", target->tool}, {"state", target->state},
                           {"detailRevision", revision}, {"text", text(page->text)}, {"textIsValidUtf8", true},
                           {"sourceBytesRead", qint64(page->text.size())}, {"totalBytes", qint64(page->totalBytes)},
                           {"nextOffset", page->hasMore ? text(page->nextCursor).toLongLong() : 0},
                           {"hasMore", page->hasMore}});
    }
    if (const auto* failed = std::get_if<MaiConversationFailure>(&body)) {
        const auto request = text(failed->requestId);
        const auto ticket = channel->inputs.value(request, request);
        if (pending_.contains(ticket) && pending_.value(ticket).room == room)
            finish(ticket, failure(tr("宿主机未确认此操作，请先核对会话")));
        return;
    }
    if (const auto* msg = std::get_if<MaiConversationMessage>(&body)) {
        channel->updated = QDateTime::currentMSecsSinceEpoch();
        if (msg->role == MaiConversationRole::User) {
            channel->receipts.insert(text(msg->id), new QJsonObject{{"ok", true},
                                                                    {"accepted", true},
                                                                    {"user_message_id", displayId(*msg)},
                                                                    {"turnId", text(msg->turnId)}});
        }
    }
    if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&body)) {
        const auto ticket = channel->inputs.value(text(receipt->requestId));
        if (ticket.isEmpty()) return;
        const auto* result = channel->receipts.object(text(receipt->messageId));
        if (result && pending_.contains(ticket)) {
            const auto& command = pending_[ticket];
            rememberInput(command,result->value("user_message_id").toString());
            if (receipt->requestId.rfind("mct-",0) == 0 && !result->value("turnId").toString().isEmpty()) {
                auto* task = new ConnectorTaskResult;
                task->turn = result->value("turnId").toString();
                task->sender = command.envelope["from_login_session_id"].toString();
                task->slot = command.envelope["from_slot"].toString();
                channel->tasks.insert(text(receipt->requestId),task);
            }
        }
        return finish(ticket, result ? *result : failure(tr("未找到输入回执，请查看会话")));
    }
    // Live updates share the same bounded projection and publication queues
    // as embedded conversations. Only the issuing device gets command_result.
    observe(room, "core_event", {}, {event}, {});
    const auto* activity = std::get_if<MaiConversationActivity>(&body);
    const auto* permission = std::get_if<MaiConversationApprovalRemoved>(&body);
    const auto* question = std::get_if<MaiConversationQuestionRemoved>(&body);
    if (!permission && !question && (!activity || activity->running)) return;
    for (const auto& key : pending_.keys()) {
        const auto command = pending_.value(key);
        if (command.room != room) continue;
        const auto& op = command.operation;
        if (permission && op["approval_id"] == text(permission->permissionId)) return finish(key, {{"ok", true}});
        if (question && op["question_id"] == text(question->questionId))
            return finish(key, {{"ok", true}, {"question_id", text(question->questionId)}});
        if (activity && !activity->running && op["command"] == "interrupt" &&
            op["expected_turn_id"] == text(activity->turnId))
            return finish(key, {{"ok", true}});
    }
}

void DesktopCodexSyncHost::disconnected() {
    publishing_ = refresh_ = false;
    // Reconnect publishes the current room state. Previously delivered rows
    // stay in the viewer's timeline and must not be uploaded as new events.
    for (auto& room : rooms_) {
        room.dirty.clear();
        room.textChunks.clear();
    }
    listed_.clear();
    flushTimer_.stop();
    for (auto& command : pending_) command.login.clear();
}
void DesktopCodexSyncHost::publishPresence() {
    if (!valid()) return;
    const bool native = ownerActive();
    if (native && !backend_->catalogLoaded_) return;
    if (!native && shared_.isEmpty() && backend_ && !backend_->catalogLoaded_) return;
    if (publishing_) { refresh_ = true; return; }
    QJsonArray sessions;
    QSet<QString> ids;
    // Never truncate the published catalog in the middle of a page reload.
    if (native && backend_->hasMoreSessions()) {
        backend_->loadMoreSessions();
        return;
    }
    // Presence replaces this device's entire directory on the service.
    // Both sources must be published together, never by competing timers.
    for (auto it = shared_.cbegin(); canShare() && it != shared_.cend(); ++it) {
        const auto& room = rooms_[it.key()];
        sessions.append(QJsonObject{{"id",it.key()},{"title",it.value()->title},
            {"updated_at",it.value()->updated},{"busy",!room.turn.isEmpty()},{"turnId",room.turn}});
        ids.insert(it.key());
    }
    auto entries = native ? backend_->sessions() : std::vector<MaiConversationSessionInfo>{};
    std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
        return a.updatedMillis > b.updatedMillis;
    });
    for (const auto& entry : entries) {
        const QString id = text(entry.id);
        if (!validId(id) || ids.contains(id)) continue;
        QString title = directoryTitle(text(entry.title), 100);
        if (title.isEmpty()) title = tr("新对话");
        const auto& room = rooms_[id];
        sessions.append(QJsonObject{{"id", id}, {"title", title}, {"updated_at", qint64(entry.updatedMillis)},
                                     {"busy", !room.turn.isEmpty()}, {"turnId", room.turn}});
        ids.insert(id);
    }
    publishing_ = true;
    const auto epoch = sync_.publishEpoch_;
    QPointer<DesktopCodexSyncHost> guard(this);
    sync_.requester_("session-sync/presence", "POST",
        {{"device_id", sync_.deviceId_}, {"name", sync_.deviceName_}, {"sessions", sessions}, {"maiim_version",1}, {"maiim_parts",1}, {"maiim_controls",1}, {"maiim_actions",1}},
        [guard, ids, sessions, epoch](const QJsonObject& response, const QString& error) {
            if (!guard || guard->sync_.publishEpoch_ != epoch) return;
            auto& self = *guard;
            self.publishing_ = false;
            if (!self.valid()) return;
            const auto login = response.value("login_session_id").toString();
            if (error.isEmpty() && validId(login)) {
                self.sync_.localLoginSession_ = login;
                self.sync_.resumeSessionReceipts(response);
                self.listed_ = ids;
                for (const auto& item : sessions) {
                    const auto id = item.toObject().value("id").toString();
                    if (id.startsWith("hcx_") && !self.shared_.contains(id)) {
                        self.listed_.remove(id);
                        continue;
                    }
                    if (!self.sync_.initiallyPublishedSessions_.contains(id)) {
                        self.sync_.initiallyPublishedSessions_.insert(id);
                        self.dirtyRooms_.insert(id);
                    }
                }
                // Omission from a bounded catalog is never a deletion.
                for (const auto& old : self.sync_.initiallyPublishedSessions_ - ids)
                    self.sync_.initiallyPublishedSessions_.remove(old);
                if (!self.flushTimer_.isActive()) self.flushTimer_.start(0);
                // Other devices can immediately read the new thread only
                // after the service has committed its presence. finish() may
                // synchronously publish another catalog or retire this owner.
                const auto requests = self.pending_.keys();
                for (const auto& request : requests) {
                    const auto thread = self.pending_.value(request).createdThread;
                    if (!ids.contains(thread)) continue;
                    self.finish(request, {{"ok", true}, {"session_id", thread}});
                    if (!guard || self.sync_.publishEpoch_ != epoch) return;
                }
            }
            if (std::exchange(self.refresh_, false)) self.publishPresence();
        });
}
void DesktopCodexSyncHost::flush() {
    if (!valid()) return;
    const auto dirty = std::exchange(dirtyRooms_, {});
    int budget = 20;
    for (const auto& thread : dirty) {
        if (!listed_.contains(thread) || (shared_.contains(thread) ? !canShare() : !ownerActive())) continue;
        auto& room = rooms_[thread];
        for (const auto& message : std::as_const(room.streaming)) {
            const auto row = messageJson(thread, message);
            room.dirty.insert(displayId(message), row);
        }
        QJsonArray messages, permissions, questions;
        for (const auto& approval : room.approvals) {
            // Never equate a persistent policy amendment with a one-shot
            // mobile approval. Every offered choice must map to a live key.
            QJsonArray choices;
            for (const auto& choice : approval.choices)
                choices.append(QJsonObject{{"key",text(choice.key)},{"title",text(choice.title)}});
            const auto item = QJsonObject{{"choices",choices},{"id", text(approval.permissionId)}, {"tool", text(approval.title)},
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
        QJsonObject page{{"busy", !room.turn.isEmpty()}, {"turnId", room.turn},
                         {"permissions", permissions}, {"questions", questions}};
        if (!room.outcome.isEmpty()) page["outcome"]=room.outcome;
        const auto available = sync_.messageBudget(thread, page);
        int chunkBudget = 4;
        while (budget && (!room.dirty.isEmpty() || !room.textChunks.isEmpty())) {
            if (room.textChunks.isEmpty()) {
                room.textChunks = publicationRows(room.dirty.take(room.dirty.firstKey()), available);
                if (room.textChunks.isEmpty()) continue;
            }
            if (room.textChunks.first().contains("textChunk")) {
                if (chunkBudget == 0) break;
                --chunkBudget;
            }
            messages.append(room.textChunks.takeFirst());
            --budget;
        }
        if (!room.dirty.isEmpty() || !room.textChunks.isEmpty()) dirtyRooms_.insert(thread);
        page["messages"] = messages;
        sync_.publishPage(thread, page);
    }
    if (!dirtyRooms_.isEmpty()) flushTimer_.start(100);
}

// A successful friend claim supplies a one-shot receipt callback. No field
// from the network can select this path. Both senders use the same live room.
void DesktopCodexSyncHost::handle(const QJsonObject& envelope, Receipt receipt) {
    if (receipt) return receipt(failure(tr("好友会话已停用")));
    if (envelope["from_slot"] == "friend") return;
    const auto respond = [&](const QJsonObject& result) {
        sync_.respondToCommand(envelope, detailResult(envelope, result));
    };
    const auto reject = [&](const QString& why) { respond(failure(why)); };
    // Never send a response through a revoked or replaced owner's mailbox.
    if (!valid() || sync_.localLoginSession_.isEmpty()) return;
    const auto channel = envelope.value("session_id").toString();
    const auto payload = envelope.value("payload").toObject();
    const auto action = payload.value("action").toString();
    const bool lifecycle = channel == "session_lifecycle";
    const bool connectorCreate = lifecycle && action == "session_create" && payload.contains("backend");
    const bool target = action == "session_delete" || action == "session_set_workspace";
    const auto thread = target ? payload.value("target_session_id").toString() : channel;
    if (lifecycle != (target || action == "session_create") || thread.isEmpty())
        return reject(tr("会话操作目标无效"));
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

    // A wire ID is never a native ID. Fail closed on revoked rooms, stale
    // senders and unsupported lifecycle requests before consulting receipts.
    if (thread.startsWith("hcx_")) {
        if (!canShare() || !shared_.contains(thread) || !listed_.contains(thread) || lifecycle)
            return reject(tr("此共享会话不可用"));
        if (!receipt && !currentSender(sync_.remoteDevices_, envelope))
            return reject(tr("请重新连接所属设备"));
        if (action != "prompt" && action != "steer" && action != "stop" && action != "permission" &&
            action != "answer" && action != "get_session" && action != "get_tool_detail" &&
            !(action == "connector_command" && !receipt) &&
            !(receipt && (action == "set_model" || action == "set_permission")))
            return reject(tr("请在所属电脑执行此操作"));
        if (!payload["quoteMessageId"].toString().isEmpty())
            return reject(tr("连接器暂不支持引用消息"));
    } else if (connectorCreate) {
        if (!canShare() || receipt || !sync_.connectorCreate_ || !payload["backend"].isString())
            return reject(tr("请先在所属电脑连接对应的服务"));
        if (!currentSender(sync_.remoteDevices_, envelope)) return reject(tr("请重新连接所属设备"));
    } else if (!ownerActive()) {
        if (backend_ && backend_->configuration_.hostToolsOwnerValid &&
            !backend_->configuration_.hostToolsOwnerValid()) return;
        return reject(tr("所属会话服务尚未就绪"));
    }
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
        return respond(cached.value);
    }
    for (const auto& waiting : std::as_const(pending_)) {
        if (waiting.key != key) continue;
        if (waiting.envelope.value("id") != envelope.value("id")) reject(tr("原请求仍在处理中，请先查看会话"));
        return;
    }
    if (pending_.size() >= 64) return reject(tr("设备繁忙，请稍后重试"));
    const bool create = thread == "session_lifecycle" && action == "session_create";
    if (!create && (!listed_.contains(thread) || !rooms_.contains(thread))) return reject(tr("此设备上没有该对话"));
    const auto id = nextRequest();
    QJsonObject operation{{"request_id", id}, {"thread_id", thread}};
    const auto path = payload.value("workspace_path").toString();
    if (payload.contains("workspace_path") && (!QDir::isAbsolutePath(path) || path.size() > 4096))
        return reject(tr("工作目录必须是所属电脑上的绝对路径"));
    if (target || input || action == "rename") {
        for (const auto& pending : std::as_const(pending_)) {
            if (pending.room != thread) continue;
            const auto command = pending.operation.value("action").toString();
            if (target || command == "delete" || command == "set_workspace")
                return reject(tr("请等待当前会话操作完成"));
        }
    }
    if (connectorCreate) {
        // Only explicit paths may leave the connector's account workspace.
        // A missing connector profile cannot fall back to the embedded Agent.
        const auto dir = path.isEmpty() ? sync_.connectorDefaultDirectory_ : path;
        if (!QDir::isAbsolutePath(dir) || QDir(dir).isRoot() ||
            (path.isEmpty() && !QDir().mkpath(dir)) || !QFileInfo(dir).isDir())
            return reject(tr("请选择所属电脑上已有的工作目录"));
        operation = {{"command", "connector_create"}, {"backend", payload["backend"]}, {"workspace", dir}};
    } else if (create) {
        if (payload.contains("backend")) return reject(tr("此设备不支持所选会话类型"));
        operation = {{"command", "start"}, {"request_id", id}};
        if (!path.isEmpty()) operation.insert("workspace", path);
    } else if (target || action == "rename") {
        if (target && (!rooms_[thread].turn.isEmpty() || scheduled_.contains(thread)))
            return reject(tr("任务运行中，请先停止"));
        operation.insert("command", "manage_session");
        if (action == "session_delete") operation.insert("action", "delete");
        else if (action == "session_set_workspace") {
            if (path.isEmpty()) return reject(tr("请选择工作目录"));
            operation.insert("action", "set_workspace");
            operation.insert("value", path);
        } else {
            const auto title = payload.value("title").toString().trimmed();
            if (title.isEmpty() || title.size() > 120) return reject(tr("会话标题无效"));
            operation.insert("action", "rename");
            operation.insert("value", title);
        }
    } else if (maiIsSessionTaskManagementOperation(action.toStdString())) {
        if (!maiIsSessionTaskManagementIdentity(original.toStdString()))
            return reject(tr("定时任务请求编号无效"));
        operation.insert("command", "manage_session");
        operation.insert("action", "persist");
    } else if (input) {
        const auto body = payload.value("text").toString();
        const auto references = payload.value("attachments").toArray();
        if ((body.trimmed().isEmpty() && references.isEmpty()) || body.toUtf8().size() > 16 * 1024)
            return reject(tr("请输入文字或选择附件"));
        if ((payload.contains("attachments") && !payload.value("attachments").isArray()) || references.size() > 10 ||
            payload.contains("images") || payload.contains("videos") || payload.contains("local_files") ||
            payload.contains("resolved_attachments"))
            return reject(tr("远程附件引用无效"));
        for (const auto& ref : references)
            if (ref.toObject().size() != 1 || !validId(ref.toObject().value("attachment_id").toString()))
                return reject(tr("远程附件编号无效"));
        const auto quote = payload.value("quoteMessageId").toString();
        if (!quote.isEmpty() && !validId(quote)) return reject(tr("引用消息编号无效"));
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
            if (receipt && !payload["choice"].toString().isEmpty()) {
                if (text(item.key) == payload["choice"].toString()) choice = text(item.key);
                continue;
            }
            if ((answer == "approved" && item.kind == Kind::Approve) ||
                (answer == "denied" && item.kind == Kind::Reject && (item.title == "Deny" || (shared_.contains(thread) && item.key == "decline")))) {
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
    } else if (action == "set_permission" && receipt) {
        const auto policy = payload["policy"].toString();
        if (!rooms_[thread].turn.isEmpty() ||
            (policy != "ask" && policy != "assisted" && policy != "full_access"))
            return reject(tr("当前不能切换权限"));
        operation.insert("command", "select_permission_policy");
        operation.insert("policy",policy);
    } else if (action == "get_tool_detail" && (shared_.contains(thread) || !receipt)) {
        const auto field = payload["field"].toString();
        const auto offset = payload["offset"].toInteger(-1);
        const auto limit = payload["limit"].toInt();
        static const QRegularExpression digest("^[0-9a-f]{64}$");
        if (!validId(original) || !validId(payload["messageId"].toString()) ||
            (field != "input" && field != "output" && field != "error") ||
            offset < 0 || offset > INT_MAX || limit < 1 || limit > 4096 ||
            ((offset || payload.contains("detailRevision")) &&
             !digest.match(payload["detailRevision"].toString()).hasMatch()))
            return reject(tr("命令详情请求无效"));
        if (shared_.contains(thread)) {
            operation.insert("command", "get_tool_detail");
        } else {
            const auto message = payload["messageId"].toString();
            const auto* tool = nativeTools_.object(thread + ":" + message);
            if (!canShare() || payload["partId"] != message || limit < 256 ||
                !backend_->runtime_->supportsToolFields())
                return reject(tr("此工具详情不可用，请重新打开会话"));
            // A cold owner has no cursor or native item binding. Only a
            // revision-bound first page may reconstruct it from local history.
            if (!tool && (!message.startsWith("cx") || !payload.contains("detailRevision")))
                return reject(tr("此工具详情不可用，请重新打开会话"));
            if (tool && payload.contains("detailRevision") && payload["detailRevision"] != tool->revision)
                return respond({{"ok",false},{"errorCode","busy"},{"error",tr("详情已更新")}});
            const auto* cursor = offset && tool ? toolCursors_.object(tool->revision + ":" + field + ":" + QString::number(offset)) : nullptr;
            if (offset && !cursor)
                return respond({{"ok",false},{"errorCode","busy"},{"error",tr("请重新读取工具详情")}});
            operation.insert("command", "tool_field");
            operation.insert("sync_read", true);
            if (tool) {
                operation.insert("turn_id", tool->turn);
                operation.insert("item_id", tool->item);
            }
            operation.insert("field", field);
            operation.insert("max_bytes", limit);
            operation.insert("cursor", cursor ? QJsonValue(*cursor) : QJsonValue(QJsonValue::Null));
        }
    } else if (action == "agent_command" && !receipt && !shared_.contains(thread)) {
        const auto name = payload["name"].toString();
        if (!canShare() || original != client || !payload["argument"].isString() ||
            !QStringList{"status","plan","build","compact","goal","mode"}.contains(name))
            return reject(tr("无效的会话命令"));
        operation = {{"command","agent_command"},{"name",name},{"argument",payload["argument"]}};
    } else if (action == "connector_command" && shared_.contains(thread) && !receipt) {
        if (original != client || !payload["name"].isString() || !payload["argument"].isString())
            return reject(tr("无效的连接器命令"));
        operation = {{"command","connector_command"}, {"name",payload["name"]}, {"argument",payload["argument"]}};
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

    // A passive history field must not launch or resume the executor.
    const bool resume = !create && action != "get_tool_detail" && !rooms_[thread].opened;
    pending_.insert(id, {envelope, operation, thread, key, sync_.localLoginSession_, fingerprint, resume});
    pending_[id].friendReceipt = std::move(receipt);
    if (input) pending_[id].quote = payload.value("quoteMessageId").toString();
    dispatchCommand(id);
    QTimer::singleShot(30000, this, [this, id] {
        if (pending_.contains(id)) finish(id, failure(tr("未收到执行回执，请检查会话后再试")));
    });
}

void DesktopCodexSyncHost::finish(const QString& id, const QJsonObject& result) {
    const auto command = pending_.take(id);
    if (!command.task.isEmpty()) {
        const auto task = command.task.toStdString();
        const auto message = result.value("user_message_id").toString().toStdString();
        const auto turn = result.value("turnId").toString();
        if (!turn.isEmpty() && !message.empty()) scheduled_[command.room].turn = turn;
        else scheduled_.remove(command.room);
        taskWorker_.start([store = store_, task, message, busy = result.value("busy").toBool()] {
            if (busy) store->releaseBusy(task);
            else if (message.empty()) store->markFinished(task, false, "Codex did not confirm the scheduled input");
            else store->markSubmitted(task, message);
        });
        return;
    }
    if (auto share=shared_.value(command.room)) {
        const auto input=command.envelope.value("payload").toObject().value("requestId").toString();
        if(share->inputs.value(input)==id) share->inputs.remove(input);
    }
    // Reads are private, revision-bound responses. Never retain their bytes
    // in the mutation receipt cache or replay them after a room is revoked.
    const bool nativeRead = command.operation["command"] == "tool_field";
    if (nativeRead || command.operation["command"] == "get_tool_detail") {
        if (!valid() || command.login != sync_.localLoginSession_ ||
            (nativeRead ? !ownerActive() || !canShare() || !listed_.contains(command.room) : !isShared(command.room))) return;
        const auto response = detailResult(command.envelope, result);
        if (command.friendReceipt) command.friendReceipt(response);
        else sync_.respondToCommand(command.envelope, response);
        return;
    }
    if (command.friendReceipt) {
        if (valid() && !command.login.isEmpty() && command.login == sync_.localLoginSession_)
            command.friendReceipt(result);
        return;
    }
    if (command.key.isEmpty()) return;
    if (command.operation["command"] == "connector_command" &&
        (command.operation["name"] == "status" || command.operation["name"] == "task_result" ||
         command.operation["name"] == "mode" || command.operation["name"] == "select_model") &&
        result["ok"].toBool()) {
        // The optional account and quota reads are asynchronous. Authorize
        // again before queuing private output to the original requesting login.
        if (!valid() || !canShare() || command.login != sync_.localLoginSession_ ||
            !isShared(command.room) || !listed_.contains(command.room)) return;
        if (!currentSender(sync_.remoteDevices_, command.envelope))
            return sync_.acknowledge(command.envelope.value("id").toInt());
    }
    // Retain an acknowledgement for replay protection, never a workspace
    // diff, goal content or sampled answer in the mutation cache.
    const auto cached = command.operation["command"] == "connector_command" || command.operation["command"] == "agent_command"
        ? failure(tr("命令已处理，请查看会话状态")) : result;
    results_.insert(command.key, {command.fingerprint, cached});
    resultOrder_.enqueue(command.key);
    while (resultOrder_.size() > 512) results_.remove(resultOrder_.dequeue());
    // A submitted input can become official while the owner's socket is
    // reconnecting. Retain its minimal result only for the original login.
    const bool pendingReceipt = (!command.envelope["session_epoch"].toString().isEmpty() ||
        !command.envelope["invoke_epoch"].toString().isEmpty()) &&
        !sync_.receiptLogin_.isEmpty() && command.envelope["_receipt_login"] == sync_.receiptLogin_;
    if (valid() && (pendingReceipt || (!command.login.isEmpty() && command.login == sync_.localLoginSession_)))
        sync_.respondToCommand(command.envelope, result);
}

std::optional<DesktopCodexSyncHost::ToolTarget> DesktopCodexSyncHost::nativeToolTarget(
        const MaiConversationMessage& message, QJsonObject row) {
    if (message.parts.size() != 1 || message.parts.front().kind != MaiConversationPartKind::Tool ||
        message.turnId.empty() || message.id.empty() || row["parts"].toArray().size() != 1)
        return std::nullopt;
    // The original store retains whole milliseconds. Use that precision only
    // for the revision, keeping the finer live duration on the displayed card.
    auto part = row.value("parts").toArray().first().toObject();
    if (part.value("durationMs").isDouble()) {
        part["durationMs"] = qint64(part.value("durationMs").toDouble());
        row["parts"] = QJsonArray{part};
    }
    const auto revision = QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(row).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    return ToolTarget{text(message.turnId), text(message.id), part["tool"].toString(),
                      part["state"].toString(), revision};
}

void DesktopCodexSyncHost::resolveStoredTool(const QString& request, const MaiConversationHistoryResult& page) {
    auto& command = pending_[request];
    const auto query = command.envelope["payload"].toObject();
    const auto messageId = query["messageId"].toString();
    const auto key = command.room + ":" + messageId;
    // A live replacement wins if it arrived while the passive read was pending.
    auto* target = nativeTools_.object(key);
    if (!target) {
        for (const auto& message : page.messages) {
            if (displayId(message) != messageId) continue;
            const auto stored = nativeToolTarget(message, messageJson(command.room, message));
            if (!stored || stored->revision != query["detailRevision"].toString())
                return finish(request, failure(tr("工具详情已失效")));
            nativeTools_.insert(key, new ToolTarget(*stored));
            target = nativeTools_.object(key);
            break;
        }
    }
    if (target) {
        if (query["detailRevision"] != target->revision)
            return finish(request, failure(tr("工具详情已失效")));
        command.operation.insert("turn_id", target->turn);
        command.operation.insert("item_id", target->item);
    } else {
        if (!page.hasMore || page.nextCursor.empty() || command.cursor == text(page.nextCursor))
            return finish(request, failure(tr("原会话中未找到工具记录")));
        command.cursor = text(page.nextCursor);
    }
    dispatchCommand(request);
}

void DesktopCodexSyncHost::observe(const QString& thread, const QString& kind, const QString& request,
                                   const std::vector<MaiConversationEvent>& events, const QString& detail) {
    if (shared_.contains(thread) ? !canShare() : !ownerActive()) return;
    if (pending_.contains(request)) {
        const auto command = pending_.value(request);
        const auto action = command.operation.value("action").toString();
        if (kind == "error") {
            if (detail == "delete_failed_after_close") rooms_[thread].opened = false;
            auto error = failure(tr("电脑未能执行此请求，请检查原会话或工作目录"));
            if (detail == "thread_busy") error.insert("busy", true);
            return finish(request, error);
        }
        if (command.operation["command"] == "tool_field") {
            if (command.room != thread || !canShare() || !listed_.contains(thread) ||
                command.login != sync_.localLoginSession_)
                return finish(request, failure(tr("设备连接已变化")));
            if (!command.operation.contains("item_id")) {
                const auto* history = events.size() == 1 ? std::get_if<MaiConversationHistoryResult>(&events.front().body) : nullptr;
                if (!history || text(history->requestId) != request)
                    return finish(request, failure(tr("工具详情已失效")));
                return resolveStoredTool(request, *history);
            }
            const auto query = command.envelope["payload"].toObject();
            const auto* tool = nativeTools_.object(thread + ":" + query["messageId"].toString());
            const auto* page = events.size() == 1 ? std::get_if<MaiConversationToolPage>(&events.front().body) : nullptr;
            if (!tool || !page || text(page->requestId) != request || text(page->messageId) != tool->item ||
                command.operation["turn_id"] != tool->turn || command.operation["item_id"] != tool->item ||
                (query.contains("detailRevision") && query["detailRevision"] != tool->revision))
                return finish(request, failure(tr("工具详情已失效")));
            const auto field = page->field == MaiConversationToolField::Input ? "input" :
                               page->field == MaiConversationToolField::Output ? "output" :
                               page->field == MaiConversationToolField::Error ? "error" : "";
            const auto end = query["offset"].toInteger() + qint64(page->text.size());
            if (query["field"] != field || page->text.size() > size_t(query["limit"].toInt()) ||
                end > qint64(page->totalBytes) || page->hasMore != (end < qint64(page->totalBytes)) ||
                (page->hasMore && page->text.empty()))
                return finish(request, failure(tr("工具详情分页无效")));
            if (page->hasMore)
                toolCursors_.insert(tool->revision + ":" + field + ":" + QString::number(end),
                                    new QString(text(page->nextCursor)));
            return finish(request, {{"ok",true},{"tool",tool->tool},{"state",tool->state},
                {"detailRevision",tool->revision},{"text",text(page->text)},{"textIsValidUtf8",true},
                {"sourceBytesRead",qint64(page->text.size())},{"totalBytes",qint64(page->totalBytes)},
                {"nextOffset",page->hasMore ? end : 0},{"hasMore",page->hasMore}});
        }
        if (kind == "session_started" && command.room == "session_lifecycle" && validId(thread)) {
            rooms_[thread].opened = true;
            pending_[request].createdThread = thread;
            return;
        }
        if (thread != command.room) return;
        if (kind == "session_started" && command.resuming) {
            rooms_[thread].opened = true;
            pending_[request].resuming = false;
            return dispatchCommand(request);
        }
        if (kind == "permission_policy" && command.operation["command"] == "model_configuration") {
            for (const auto& update : events)
                if (auto* policy = std::get_if<MaiConversationPermissionState>(&update.body))
                    rooms_[thread].policy = policyName(*policy);
            if (!backend_->runtime_->dispatch(command.operation))
                finish(request, failure(tr("无法读取会话模型")));
            return;
        }
        if (kind == "session_deleted" && action == "delete") {
            deleted(thread);
            return finish(request, {{"ok", true}, {"session_id", thread}});
        }
        if (kind == "session_settings") {
            if (action == "persist") return manageTasks(request);
            if (action == "rename") {
                // Core omits uncommitted empty threads from its disk catalog.
                for (auto& entry : backend_->liveSessions_)
                    if (entry.id == thread.toStdString())
                        entry.title = command.operation.value("value").toString().toStdString();
                backend_->refreshCatalog();
                return finish(request, {{"ok", true}});
            }
            if (action == "set_workspace")
                return finish(request, {{"ok", true}, {"session_id", thread}, {"workspace_path", detail}});
            if (command.operation.value("command") == "send") return resolveFiles(request, detail);
        }
        if (kind == "history_page" && !command.quote.isEmpty()) {
            for (const auto& event : events) {
                const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body);
                if (!page) continue;
                for (const auto& message : page->messages)
                    if (displayId(message) == command.quote)
                        for (const auto& part : message.parts)
                            if (part.kind == MaiConversationPartKind::Text)
                                pending_[request].preview = text(part.text).left(2000);
                if (pending_[request].preview.isEmpty() && (!page->hasMore || command.cursor == text(page->nextCursor)))
                    return finish(request, failure(tr("原会话中未找到可引用的消息")));
                pending_[request].cursor = text(page->nextCursor);
                return dispatchCommand(request);
            }
        }
        if (kind == "accepted" || kind == "approval_queued") {
            QJsonObject result{{"ok", true}, {"requestId", command.envelope.value("payload").toObject().value("requestId")}};
            if (command.operation.value("command") == "answer_question")
                result.insert("question_id", command.operation.value("question_id"));
            return finish(request, result);
        }
    }
    if (!validId(thread)) return;
    // Remote commands consumed their receipt above. A local tool or UI
    // deletion needs the same cleanup exactly once. The UI's sessionDeleted
    // signal also fires on failed closes and cannot prove durable deletion.
    if (kind == "session_deleted") return deleted(thread);
    if (kind == "session_started") rooms_[thread].opened = true;
    if (!rooms_.contains(thread)) return;
    auto& room = rooms_[thread];
    bool changed = false;
    const auto update = [&](const MaiConversationMessage& message) {
        auto row = messageJson(thread, message);
        if (row.isEmpty()) return;
        const auto key = row.value("id").toString();
        if (const auto* original = inputParts_.object(thread + ":" + key))
            row.insert("parts", *original);
        // Emit only metadata. An explicit same-account disclosure resolves
        // the field from the original store, including after a cold restart.
        if (const auto target = nativeToolTarget(message, row);
            target && !shared_.contains(thread) && backend_ && backend_->runtime_->supportsToolFields()) {
            auto part = row["parts"].toArray().first().toObject();
            nativeTools_.insert(thread + ":" + key, new ToolTarget(*target));
            part["detailsAvailable"] = true;
            part["detailRevision"] = target->revision;
            row["parts"] = QJsonArray{part};
        }
        if (auto channel = shared_.value(thread); channel && message.parts.size() == 1 &&
            message.parts.front().kind == MaiConversationPartKind::Tool &&
            (message.parts.front().toolName == "commandExecution" || message.parts.front().toolName == "fileChange")) {
            auto* target = new Shared::ShellTarget;
            target->tool = text(message.parts.front().toolName);
            target->read.messageId = message.id;
            target->read.turnId = message.turnId;
            target->read.partId = message.parts.front().id;
            target->state = row["parts"].toArray().first().toObject()["state"].toString();
            channel->shells.insert(key, target);
        }
        for (const auto& part : message.parts) {
            if (part.kind != MaiConversationPartKind::Text || part.text.empty()) continue;
            auto* preview = new QString(text(part.text).left(2000));
            previews_.insert(thread + ":" + key, preview, 128 + int(preview->size()) * 2);
        }
        if (!sync_.connected_) return;  // Offline messages stay on their owner.
        if (!room.dirty.contains(key) && room.dirty.size() >= 64) {
            // Bound the in-flight event set without scheduling any history upload.
            room.dirty.erase(room.dirty.begin());
            sync_.initiallyPublishedSessions_.remove(thread);
        }
        room.dirty.insert(key, row);
        changed = true;
    };
    for (const auto& event : events) {
        const auto& body = event.body;
        // A local history read (including a quote lookup) is never a live event.
        if (const auto* message = std::get_if<MaiConversationMessage>(&body)) {
            const auto key = text(message->id);
            if (message->role == MaiConversationRole::Assistant && message->completedMillis == 0 &&
                !message->parts.empty() && message->parts.front().kind == MaiConversationPartKind::Text &&
                message->parts.front().text.size() <= kStreamPreviewBytes && room.streaming.size() < 16)
                room.streaming.insert(key, *message);
            else room.streaming.remove(key);
            update(*message);
        } else if (const auto* delta = std::get_if<MaiConversationTextDelta>(&body)) {
            auto it = room.streaming.find(text(delta->messageId));
            if (it != room.streaming.end()) {
                if (delta->text.size() > kStreamPreviewBytes - it->parts.front().text.size()) {
                    // Never append a later delta across a gap. The completed
                    // snapshot will publish the exact final text.
                    room.streaming.erase(it);
                    continue;
                }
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
                    const auto& command = pending_[id];
                    rememberInput(command, displayId(*message));
                    finish(id, {{"ok", true}, {"accepted", true}, {"user_message_id", displayId(*message)},
                                {"turnId", text(message->turnId)}});
                    break;
                }
            }
        } else if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&body)) {
            const auto finished=text(outcome->turnId);
            if (!finished.isEmpty() && (room.turn.isEmpty() || room.turn==finished)) {
                const auto state=outcome->state==MaiConversationTurnState::Completed ? "completed" :
                    outcome->state==MaiConversationTurnState::Canceled ? "canceled" : "error";
                room.outcome={{"id",finished},{"state",state}};
                changed=true;
            }
            const auto run = scheduled_.value(thread);
            if (!run.turn.isEmpty() && run.turn == finished) {
                scheduled_.remove(thread);
                const bool success = outcome->state == MaiConversationTurnState::Completed;
                taskWorker_.start([store = store_, task = run.task.toStdString(), success] {
                    store->markFinished(task, success, success ? "" : "Codex turn stopped or failed");
                });
            }
        } else if (const auto* activity = std::get_if<MaiConversationActivity>(&body)) {
            if (activity->running) {
                room.turn = text(activity->turnId);
                room.outcome = {};
            }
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
        } else if (const auto* policy = std::get_if<MaiConversationPermissionState>(&body)) {
            rooms_[thread].policy = policyName(*policy);
            if (pending_.value(request).room == thread &&
                pending_.value(request).operation["command"] == "select_permission_policy")
                finish(request, {{"ok",rooms_[thread].policy == pending_.value(request).operation["policy"].toString()}});
        } else if (const auto* model = std::get_if<MaiConversationModelState>(&body)) {
            if (pending_.contains(request) && pending_.value(request).room == thread) {
                QJsonObject settings{{"ok",true},{"session",thread},{"model",text(model->modelId)},
                    {"reasoningEffort",text(model->effort)},{"wire","responses"}};
                if (pending_.value(request).friendReceipt) {
                    settings.insert("models",modelChoices(*model));
                    settings.insert("policy",rooms_[thread].policy);
                }
                finish(request,settings);
            }
        }
    }
    if (!changed) return;
    dirtyRooms_.insert(thread);
    if (valid() && !flushTimer_.isActive()) flushTimer_.start(100);
}

void DesktopCodexSyncHost::dispatchCommand(const QString& id) {
    auto found = pending_.find(id);
    if (found == pending_.end()) return;
    auto& command = *found;
    const auto thread = command.room;
    if (command.operation["command"] == "connector_create") {
        // Return only a new, published room bound to this account and login.
        const QPointer<DesktopCodexSyncHost> guard(this);
        const auto create = sync_.connectorCreate_;
        // Consent and opening a CLI session can outlive the requesting login.
        const auto current = [guard,id] {
            if (!guard || !guard->valid() || !guard->canShare()) return false;
            const auto it = guard->pending_.constFind(id);
            return it != guard->pending_.cend() && it->login == guard->sync_.localLoginSession_ &&
                   currentSender(guard->sync_.remoteDevices_,it->envelope);
        };
        if (!create || !current()) return finish(id,failure(tr("设备连接已变更")));
        create(command.operation["backend"].toString(),command.operation["workspace"].toString(),true,current,
               [guard,id,current](const QString& room) {
            if (!guard || !guard->pending_.contains(id)) return;
            auto& pending = guard->pending_[id];
            if (!current() || !guard->isShared(room)) return guard->finish(id, failure(tr("连接器新建对话失败，请检查连接和工作目录")));
            pending.createdThread = room;
            guard->publishPresence();
        });
        return;
    }
    if ((shared_.contains(thread) ? !canShare() : !ownerActive()) || (command.task.isEmpty() && (!valid() || command.login.isEmpty() ||
        sync_.localLoginSession_ != command.login ||
        (thread != "session_lifecycle" && !listed_.contains(thread)))))
        return finish(id, failure(tr("设备连接已变化")));
    if (thread.startsWith("hcx_")) {
        const auto refs = command.envelope["payload"].toObject()["attachments"].toArray();
        if (command.operation["command"] != "send" || refs.isEmpty() || !command.connectorMedia.empty() || !command.attachments.isEmpty())
            return relayCommand(id);
        // The viewer can only submit references to this room. Read verified
        // attachments off-thread and recheck login and grant before dispatch.
        const auto access = sync_.conversationAttachmentAccess();
        if (!access.isValid())
            return finish(id, failure(tr("无法读取会话附件")));
        const auto currentWorkspace = [this, thread] {
            const auto channel = shared_.value(thread);
            return channel && channel->scope.identity.backendId == "host-codex" && sync_.connectorWorkspace_ ? sync_.connectorWorkspace_(channel->threadId) : QString();
        };
        const auto workspace = command.friendReceipt ? QString() : currentWorkspace();
        struct Files { std::vector<std::string> media; QPair<QJsonArray, QString> files; };
        auto* watcher = new QFutureWatcher<Files>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id, thread, account = access.accountId,
                                                              workspace, currentWorkspace] {
            watcher->deleteLater();
            if (!pending_.contains(id)) return;
            auto result = watcher->future().takeResult();
            if (sync_.conversationAttachmentAccess().accountId != account || !isShared(thread) ||
                (!workspace.isEmpty() && currentWorkspace() != workspace))
                return finish(id, failure(tr("账号、共享会话或工作目录已变化")));
            if (!result.files.second.isEmpty()) return finish(id, failure(result.files.second));
            pending_[id].connectorMedia = std::move(result.media);
            pending_[id].attachments = std::move(result.files.first);
            dispatchCommand(id);
        });
        watcher->setFuture(QtConcurrent::run([access, room = sync_.localRoom(thread), refs, workspace, key = command.key] {
            Files result;
            result.files = DesktopSessionAttachments::resolve(access, room, workspace, refs, key, &result.media);
            return result;
        }));
        return;
    }
    auto operation = command.operation;
    if (command.resuming) {
        operation = {{"command", "resume"}, {"request_id", id}, {"thread_id", thread}};
    } else if (operation["command"] == "tool_field" && !operation.contains("item_id")) {
        // Resolve on the owner without resuming the executor or uploading the
        // transcript. The original request and its expiry cover every page.
        operation = {{"command", "sync_history"}, {"request_id", id}, {"thread_id", thread},
                     {"cursor", command.cursor.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(command.cursor)},
                     {"limit", 50}};
    } else if (operation["command"] == "agent_command") {
        if (!canShare() || command.friendReceipt) return finish(id, failure(tr("会话已变化")));
        QPointer<DesktopCodexSyncHost> guard(this);
        return backend_->runSessionCommand(thread, operation["name"].toString(), operation["argument"].toString(),
            [guard,id](QJsonObject result) {
                if (!guard || !guard->pending_.contains(id) || !guard->canShare()) return;
                if (result["text"].toString().toUtf8().size() > 48000)
                    result = failure(tr("差异过长，请在所属电脑查看"));
                guard->finish(id,result);
            });
    } else if (command.friendReceipt && operation["command"] == "model_configuration" &&
               backend_->runtime_->supportsPermissionSettings()) {
        operation.insert("command","permission_policy");
    } else if (operation.value("command") == "send") {
        // Never accept a viewer-supplied quote body or file path. Resolve
        // the displayed ID in this thread and import only its room objects.
        if (!command.quote.isEmpty() && command.preview.isEmpty()) {
            const auto* preview = previews_.object(thread + ":" + command.quote);
            if (preview) command.preview = *preview;
        }
        const auto references = command.envelope.value("payload").toObject().value("attachments").toArray();
        if (!command.quote.isEmpty() && command.preview.isEmpty()) {
            operation = {{"command", "sync_history"}, {"request_id", id}, {"thread_id", thread},
                         {"cursor", command.cursor.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(command.cursor)},
                         {"limit", 50}};
        } else if (!references.isEmpty() && command.attachments.isEmpty()) {
            operation = {{"command", "manage_session"}, {"request_id", id}, {"thread_id", thread}, {"action", "workspace"}};
        } else {
            QString body = operation.value("text").toString();
            if (!command.preview.isEmpty())
                body.prepend("> " + QString(command.preview).replace("\n", "\n> ") + "\n\n");
            QStringList images;
            for (const auto& value : std::as_const(command.attachments)) {
                const auto file = value.toObject();
                const auto path = file.value("path").toString();
                const auto ref = ".maichat/session-attachments/" + QFileInfo(path).fileName();
                body += "\n[" + tr("附件") + "] " + ref;
                if (file.value("kind") == "image") images.append(path);
            }
            const auto mode = operation.value("idle_only").toBool() ? DesktopCodexRuntime::Admission::IdleOnly
                                                                     : DesktopCodexRuntime::Admission::Interactive;
            if (!backend_->runtime_->sendInput(thread, id, MaiConversationSend{body.toStdString(), {}, {}}, mode,
                                                operation.value("expected_turn_id").toString(), images))
                finish(id, failure(tr("电脑未能受理请求")));
            return;
        }
    }
    if (!backend_->runtime_->dispatch(operation))
        finish(id, failure(tr("电脑未能受理请求")));
}

void DesktopCodexSyncHost::resolveFiles(const QString& id, const QString& workspace) {
    const auto command = pending_.value(id);
    if (!ownerActive() || !valid() || command.login.isEmpty() || command.login != sync_.localLoginSession_ ||
        !sync_.attachmentAccessProvider_ || workspace.isEmpty())
        return finish(id, failure(tr("附件空间不可用")));
    const auto access = sync_.conversationAttachmentAccess();
    if (!access.isValid() || access.accountId != backend_->cloudAccountId())
        return finish(id, failure(tr("附件账号已变化")));
    const auto room = sync_.localRoom(command.room);
    const auto refs = command.envelope.value("payload").toObject().value("attachments").toArray();
    auto* watcher = new QFutureWatcher<QPair<QJsonArray, QString>>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, id, account = access.accountId] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (!pending_.contains(id)) return;
        if (!ownerActive() || sync_.conversationAttachmentAccess().accountId != account ||
            backend_->cloudAccountId() != account)
            return finish(id, failure(tr("附件账号已变化")));
        if (!result.second.isEmpty() || result.first.isEmpty())
            return finish(id, failure(tr("附件下载或校验失败，请重试")));
        pending_[id].attachments = result.first;
        dispatchCommand(id);
    });
    watcher->setFuture(QtConcurrent::run([access, room, refs, workspace, key = command.key, account = backend_->account()] {
        auto result = DesktopSessionAttachments::resolve(access, room, workspace, refs, key);
        // Only successfully resolved room objects can authorize a thumbnail.
        // A failed cache write leaves the original text and model input intact.
        for (const auto& value : std::as_const(result.first)) {
            const auto file = value.toObject();
            if (file["kind"] == "image")
                DesktopSessionAttachments::rememberImportedImage(account, room.session, workspace,
                                                                 file["path"].toString(), file["attachment_id"].toString());
        }
        return result;
    }));
}

void DesktopCodexSyncHost::deleted(const QString& thread) {
    rooms_.remove(thread);
    listed_.remove(thread);
    dirtyRooms_.remove(thread);
    sync_.finishDeletedRoom(thread);
    if (store_) taskWorker_.start([store = store_, thread] { store->cancelSession(thread.toStdString()); });
    if (!valid()) return;
    // Delete only after an explicit native deletion receipt. A catalog
    // omission or an interrupted refresh is never evidence of deletion.
    const auto room = sync_.localRoom(thread);
    const auto account = backend_->cloudAccountId();
    QPointer<DesktopCodexSyncHost> guard(this);
    sync_.requester_("session-sync/room-delete", "POST", {{"session_id", thread}},
        [guard, room, account](const QJsonObject&, const QString& error) {
            if (!error.isEmpty() || !guard || !guard->valid() || !guard->ownerActive() ||
                guard->sync_.localLoginSession_ != room.login || !guard->sync_.attachmentAccessProvider_) return;
            const auto access = guard->sync_.conversationAttachmentAccess();
            if (access.isValid() && access.accountId == account && guard->backend_->cloudAccountId() == account)
                QThreadPool::globalInstance()->start([access, room] { DesktopSessionAttachments::cleanupRoom(access, room); });
        });
}

void DesktopCodexSyncHost::manageTasks(const QString& id) {
    if (!pending_.contains(id)) return;
    const auto command = pending_.value(id);
    if (!ownerActive() || !valid() || command.login != sync_.localLoginSession_ || !listed_.contains(command.room))
        return finish(id, failure(tr("会话已失效")));
    if (!store_) {
        pollTasks();
        QTimer::singleShot(100, this, [this, id] { manageTasks(id); });
        return;
    }
    manageSessionTasks(command.room, command.envelope.value("payload").toObject(),
                       [this, id](const QJsonObject& result) { finish(id, result); });
}

void DesktopCodexSyncHost::manageSessionTasks(const QString& thread, const QJsonObject& payload, Receipt done) {
    // Remote callers have already checked the mailbox grant above. Local
    // management uses the same owner and serialized store even while offline.
    if (!ownerActive() || !store_) return done(failure(tr("定时任务暂不可用")));
    const auto action = payload.value("action").toString();
    auto* watcher = new QFutureWatcher<QJsonObject>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, thread, action, done = std::move(done)] {
        const auto result = watcher->result();
        watcher->deleteLater();
        if (!ownerActive()) return done(failure(tr("会话已失效")));
        if (result.value("ok").toBool() && (action == "session_task_create" || action == "session_task_update" ||
                                            action == "session_task_cancel"))
            emit backend_->sessionTasksChanged(thread);
        done(result);
    });
    watcher->setFuture(QtConcurrent::run(&taskWorker_, [store = store_, room = thread, payload] {
        const auto result = maiManageSessionTasks(store, room.toStdString(),
            QJsonDocument(payload).toJson(QJsonDocument::Compact).toStdString(), QDateTime::currentMSecsSinceEpoch());
        return QJsonDocument::fromJson(QByteArray::fromStdString(result)).object();
    }));
}

void DesktopCodexSyncHost::pollTasks() {
    if (!ownerActive() || polling_) return;
    polling_ = true;
    const auto root = backend_->configuration_.options.value("storage_directory").toString();
    using Batch = std::pair<std::shared_ptr<MaiSessionScheduleStore>, std::vector<MaiScheduledAgentTask>>;
    auto* watcher = new QFutureWatcher<Batch>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        polling_ = false;
        const auto batch = watcher->result();
        watcher->deleteLater();
        store_ = batch.first;
        if (backend_ && backend_->scheduleStore_ != store_) {
            backend_->scheduleStore_ = store_;
            if (store_) emit backend_->sessionTasksChanged({});
        }
        for (const auto& task : batch.second) {
            const auto thread = text(task.sessionId);
            bool busy = !ownerActive() || scheduled_.contains(thread) || !rooms_.value(thread).turn.isEmpty();
            for (const auto& command : std::as_const(pending_)) busy |= command.room == thread;
            if (busy) {
                taskWorker_.start([store = store_, id = task.id] { store->releaseBusy(id); });
                continue;
            }
            // The runner here is asynchronous. Only Core's original user
            // receipt claims the input, and only that same turn can finish it.
            const auto id = nextRequest();
            Command command;
            command.room = thread;
            command.task = text(task.id);
            command.resuming = !rooms_.value(thread).opened;
            command.operation = {{"command", "send"}, {"request_id", id}, {"thread_id", thread},
                                 {"text", text(task.instruction)}, {"idle_only", true}};
            scheduled_.insert(thread, {command.task, {}});
            pending_.insert(id, command);
            dispatchCommand(id);
        }
    });
    watcher->setFuture(QtConcurrent::run(&taskWorker_, [root, store = store_]() mutable -> Batch {
        if (!store) {
            if (!QDir::isAbsolutePath(root)) return {};
            auto opened = MaiSessionScheduleStore::open(QDir(root).filePath("session-tasks.sqlite").toStdString());
            if (!opened) return {};
            store = opened.value();
            if (store->markInterruptedUncertain().hasError()) return {};
        }
        auto due = store->claimDue(QDateTime::currentMSecsSinceEpoch());
        if (!due) return {store, {}};
        return {store, std::move(due.value())};
    }));
}
