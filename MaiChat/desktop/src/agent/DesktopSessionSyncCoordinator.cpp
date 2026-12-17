// 文件作用：桌面端跨设备 Session 的心跳、长轮询与消息转发；模型仍由本机 Agent 调用。
#include "agent/DesktopSessionSyncCoordinator.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSettings>
#include <QSysInfo>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <utility>

#include "agent/AgentController.h"
#include "agent/DesktopSessionSyncHost.h"
#include "agent/DesktopCodexSyncHost.h"
#include "agent/DesktopCodexBackend.h"
#include "MaiQuestionTranscript.h"
#include "agent/DesktopSessionAttachments.h"
#include "MaiCloudDriveClient.h"
#include "MaiSessionTaskManagement.h"

namespace {

QString newId() {
    return QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
}

QJsonObject roomState(const QJsonObject& source) {
    return {{QStringLiteral("permissions"), source.value(QStringLiteral("permissions")).toArray()},
            {QStringLiteral("questions"), source.value(QStringLiteral("questions")).toArray()},
            {QStringLiteral("questionMessages"), source.value(QStringLiteral("questionMessages")).toArray()},
            {QStringLiteral("busy"), source.value(QStringLiteral("busy"))},
            {QStringLiteral("turnId"), source.value(QStringLiteral("turnId"))}};
}

QByteArray roomStateDigest(const QJsonObject& source) {
    return QCryptographicHash::hash(QJsonDocument(roomState(source)).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256);
}

QJsonObject boundedRoomPublish(const QString& sessionId, const QJsonArray& messages, const QJsonObject& state,
                               bool& trimmed) {
    QJsonObject body = state;
    body.insert(QStringLiteral("session_id"), sessionId);
    body.insert(QStringLiteral("messages"), messages);
    QJsonArray projection = body.value(QStringLiteral("questionMessages")).toArray();
    trimmed = false;
    // 为 WSS 的 id/op/body 包装留出 1 KiB；只能裁旧问答投影，不能改根正文或待回答问题。
    while (!projection.isEmpty() && QJsonDocument(body).toJson(QJsonDocument::Compact).size() > 95 * 1024) {
        projection.removeAt(0);
        body.insert(QStringLiteral("questionMessages"), projection);
        trimmed = true;
    }
    return body;
}

}  // namespace

DesktopSessionSyncCoordinator::DesktopSessionSyncCoordinator(Requester requester, AgentProvider agent, QObject* parent,
                                                             QString deviceId, QString deviceName)
    : QObject(parent), requester_(std::move(requester)), agentProvider_(std::move(agent)) {
    deviceId_ = std::move(deviceId);
    if (deviceId_.isEmpty()) {
        QSettings settings;
        deviceId_ = settings.value(QStringLiteral("session-sync/device-id")).toString();
        static const QRegularExpression validId(QStringLiteral("^[a-f0-9]{32}$"));
        if (!validId.match(deviceId_).hasMatch()) {
            deviceId_ = newId();
            settings.setValue(QStringLiteral("session-sync/device-id"), deviceId_);
        }
    }
    deviceName_ = deviceName.isEmpty() ? QSysInfo::machineHostName().left(40) : std::move(deviceName);
    if (deviceName_.isEmpty()) deviceName_ = QStringLiteral("Desktop");
    presenceTimer_.setInterval(15'000);
    connect(&presenceTimer_, &QTimer::timeout, this, [this] { publishPresence(); });
    snapshotTimer_.setSingleShot(true);
    snapshotTimer_.setInterval(300);
    connect(&snapshotTimer_, &QTimer::timeout, this, [this] {
        const QSet<QString> sessions = pendingSnapshotSessions_;
        pendingSnapshotSessions_.clear();
        for (const QString& session : sessions) publishSnapshot(session);
    });
    backfillTimer_.setSingleShot(true);
    backfillTimer_.setInterval(5000);
    connect(&backfillTimer_, &QTimer::timeout, this, [this] { processBackfillPage(); });
    imageWorkTimer_.setInterval(100);
    connect(&imageWorkTimer_, &QTimer::timeout, this, [this] { checkImageWork(); });
}

DesktopSessionSyncCoordinator::~DesktopSessionSyncCoordinator() {
    cancelImageWork();
}

void DesktopSessionSyncCoordinator::start() {
    if (started_ || !requester_ || !agentProvider_) return;
    started_ = true;
    presenceTimer_.start();
}

void DesktopSessionSyncCoordinator::connectionReady() {
    connected_ = true;
    if (started_) publishPresence();
}

void DesktopSessionSyncCoordinator::connectionLost() {
    connected_ = false;
    recoveringReceipts_ = true;
    if (codex_) codex_->disconnected();
    pendingTaskEnvelopeIds_.clear();
    cancelImageWork();
    if (host_) host_->setImagePublicationScope({}, {}, {});
    // A prior successful callback must not be projected into a fresh viewer read
    // after reconnect, or consume its in-flight live-tool protection.
    latestRemoteHistoryRequests_.clear();
    localLoginSession_.clear();
    friendSessionsAvailable_ = false;
    recentCatalogs_.clear();
    newPeers_.clear();
    ++friendsRevision_;
    pendingAttachmentCleanupRooms_.clear();
    initiallyPublishedSessions_.clear();
    publishedMessageDigests_.clear();
    publishedStateDigests_.clear();
    ++publishEpoch_;
    desiredPublishedStates_.clear();
    pendingMessagePublishes_.clear();
    messagePublishRevisions_.clear();
    roomStateRestoresPending_.clear();
    roomStateRestoresInFlight_.clear();
    backfillTimer_.stop();
    backfillSessions_.clear();
    backfillBefore_.clear();
    const auto friends = std::exchange(friendCommands_, {});
    for (const auto& command : friends)
        command.done({}, tr("设备连接中断，操作状态未知，请先查看会话记录"));
    // Keep typed callbacks through a transient disconnect. The shared
    // worker queries by request ID, never replays a create/delete.
    for (const auto& id : pendingLifecycle_.keys()) {
        if (pendingLifecycle_.value(id).recoverable) continue;
        const auto command = pendingLifecycle_.take(id);
        command.completion({}, QStringLiteral("设备连接中断，操作状态未知，请先查看会话列表"));
    }
    // Loss of our own transport blocks commands, but is not evidence that
    // every other computer went offline. A new catalog replaces this marker.
    QJsonArray offline;
    for (const QJsonValue& value : remoteSessions_) {
        QJsonObject entry = value.toObject();
        entry.insert(QStringLiteral("online"), false);
        entry.insert(QStringLiteral("syncReconnecting"), true);
        offline.append(entry);
    }
    if (offline != remoteSessions_) {
        remoteSessions_ = offline;
        if (catalogHandler_) catalogHandler_(offline);
    }
    QJsonArray offlineDevices;
    for (const QJsonValue& value : remoteDevices_) {
        QJsonObject entry = value.toObject();
        entry.insert(QStringLiteral("online"), false);
        entry.insert(QStringLiteral("syncReconnecting"), true);
        offlineDevices.append(entry);
    }
    if (offlineDevices != remoteDevices_) {
        remoteDevices_ = offlineDevices;
        if (deviceHandler_) deviceHandler_(remoteDevices_);
    }
}

void DesktopSessionSyncCoordinator::setCatalogHandler(CatalogHandler handler) {
    catalogHandler_ = std::move(handler);
    if (catalogHandler_) catalogHandler_(remoteSessions_);
}

void DesktopSessionSyncCoordinator::setDeviceHandler(DeviceHandler handler) {
    deviceHandler_ = std::move(handler);
    if (deviceHandler_) deviceHandler_(remoteDevices_);
}

void DesktopSessionSyncCoordinator::setDefaultWorkspaceDirectory(const QString& directory) {
    defaultWorkspaceDirectory_ = directory;
    if (host_) host_->setDefaultWorkspaceDirectory(directory);
}

void DesktopSessionSyncCoordinator::setPayloadHandler(PayloadHandler handler) {
    payloadHandler_ = std::move(handler);
}

void DesktopSessionSyncCoordinator::setAttachmentAccessProvider(AttachmentAccessProvider provider) {
    attachmentAccessProvider_ = std::move(provider);
}

DesktopSessionRoom DesktopSessionSyncCoordinator::localRoom(const QString& sessionId) const {
#if defined(Q_OS_MAC)
    return {QStringLiteral("mac"), localLoginSession_, sessionId};
#else
    return {QStringLiteral("windows"), localLoginSession_, sessionId};
#endif
}

void DesktopSessionSyncCoordinator::acceptCatalog(const QJsonArray& sessions) {
    QJsonArray remote;
    for (const QJsonValue& value : sessions) {
        const QJsonObject entry = value.toObject();
#if defined(Q_OS_MAC)
        constexpr auto ownSlot = "mac";
#else
        constexpr auto ownSlot = "windows";
#endif
        if (entry.value(QStringLiteral("device_slot")).toString() == QLatin1String(ownSlot) &&
            entry.value(QStringLiteral("device_id")).toString() == deviceId_)
            continue;
        remote.append(entry);
    }
    if (remote == remoteSessions_) return;
    remoteSessions_ = remote;
    if (catalogHandler_) catalogHandler_(remote);
}

void DesktopSessionSyncCoordinator::acceptDevices(const QJsonArray& devices) {
    QJsonArray remote;
    for (const QJsonValue& value : devices) {
        const QJsonObject entry = value.toObject();
#if defined(Q_OS_MAC)
        constexpr auto ownSlot = "mac";
#else
        constexpr auto ownSlot = "windows";
#endif
        if (entry.value(QStringLiteral("device_slot")).toString() == QLatin1String(ownSlot) &&
            entry.value(QStringLiteral("device_id")).toString() == deviceId_)
            continue;
        remote.append(entry);
    }
    if (remote == remoteDevices_) return;
    // Distinguish a catalog assertion from losing our own socket. Only
    // aggregate presence is recorded, without device, login or account IDs.
    int online = 0;
    for (const auto& device : remote) online += device.toObject()["online"].toBool();
    qInfo() << "[session-sync] catalog devices" << remote.size() << "online" << online;
    remoteDevices_ = remote;
    if (deviceHandler_) deviceHandler_(remote);
}

void DesktopSessionSyncCoordinator::acceptInbox(const QJsonArray& messages) {
    for (const QJsonValue& message : messages) handleEnvelope(message.toObject());
}

QJsonObject DesktopSessionSyncCoordinator::matchingRemote(const QString& slot, const QString& login,
                                                          const QString& session) const {
    for (const QJsonValue& value : remoteSessions_) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("device_slot")).toString() == slot &&
            entry.value(QStringLiteral("login_session_id")).toString() == login &&
            entry.value(QStringLiteral("id")).toString() == session)
            return entry;
    }
    return {};
}

QJsonObject DesktopSessionSyncCoordinator::matchingDevice(const QJsonObject& device) const {
    const QString slot = device.value(QStringLiteral("device_slot")).toString();
    const QString login = device.value(QStringLiteral("login_session_id")).toString();
    const QString id = device.value(QStringLiteral("device_id")).toString();
    for (const QJsonValue& value : remoteDevices_) {
        const QJsonObject entry = value.toObject();
        if (entry.value(QStringLiteral("device_slot")).toString() == slot &&
            entry.value(QStringLiteral("login_session_id")).toString() == login &&
            entry.value(QStringLiteral("device_id")).toString() == id)
            return entry;
    }
    return {};
}

void DesktopSessionSyncCoordinator::updateAcceptedFriends(const QSet<QString>& peers) {
    if (acceptedPeers_ == peers) return;
    ++friendsRevision_;
    recentCatalogs_.clear();
    newPeers_.intersect(peers);
    if (acceptedPeers_) newPeers_.unite(peers - *acceptedPeers_);
    acceptedPeers_ = peers;
    prefetchFriendCatalogs();
}

void DesktopSessionSyncCoordinator::prefetchFriendCatalogs() {
    if (!friendSessionsAvailable_ || newPeers_.isEmpty()) return;
    // Do not let a bulk address book refresh exhaust the device channel.
    // A cache miss always loads directly when the user opens the dialog.
    const auto peers = std::exchange(newPeers_, {});
    const auto revision = friendsRevision_;
    int count = 0;
    for (const auto& peer : peers) {
        if (++count > 8) break;
        friendRequest(peer, {{"action", "catalog"}}, [this, peer, revision, guard = QPointer(this)](
                const QJsonObject& result, const QString& error) {
            if (!guard || !error.isEmpty() || revision != friendsRevision_) return;
            recentCatalogs_.insert(peer, result);
            QTimer::singleShot(10000, this, [this, peer, revision] {
                if (revision == friendsRevision_) recentCatalogs_.remove(peer);
            });
        });
    }
}

void DesktopSessionSyncCoordinator::friendRequest(const QString& peer, QJsonObject body, Completion done) {
    // Do not send an unknown operation to an older Sync server: it would close
    // the entire device channel. A new login must advertise support again.
    if (!started_ || !connected_ || !friendSessionsAvailable_ || localLoginSession_.isEmpty() ||
        peer.isEmpty() || peer == conversationOwner_.imUserId || !conversationCurrent_ || !conversationCurrent_())
        return done({}, tr("当前设备的好友会话服务尚未就绪"));
    if (body["action"] == "catalog" && recentCatalogs_.contains(peer))
        return done(recentCatalogs_.take(peer), {});
    body.insert("peer_im_id", peer);
    const auto epoch = publishEpoch_;
    const auto login = localLoginSession_;
    const auto owner = conversationOwner_.cloudAccountId;
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_("session-sync/friend-session", "POST", body,
               [guard, epoch, login, owner, done = std::move(done)](const QJsonObject& value, const QString& error) {
        if (!guard || epoch != guard->publishEpoch_ || login != guard->localLoginSession_ ||
            owner != guard->conversationOwner_.cloudAccountId || !guard->conversationCurrent_ || !guard->conversationCurrent_())
            return done({}, tr("账号或连接已变化"));
        done(value, error);
    });
}

// The service resolves the opaque room and notifies the exact owner login
// over the same Session Sync inbox used by ordinary remote conversations.
void DesktopSessionSyncCoordinator::sendFriendCommand(const QString& peer, const QString& room,
                                                      const QJsonObject& operation, Completion done) {
    const auto request = newId();
    friendCommands_.insert(request, {peer, room, localLoginSession_, std::move(done)});
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    QTimer::singleShot(60000, this, [this, request] {
        if (auto command = friendCommands_.take(request); command.done)
            command.done({}, tr("未取得回执，请先核对会话记录"));
    });
    friendRequest(peer, {{"action","send"},{"room",room},{"request_id",request},{"operation",operation}},
        [guard, request](const QJsonObject& result, const QString& error) {
            if (!guard || (error.isEmpty() && !result["ticket"].toString().isEmpty())) return;
            if (auto command = guard->friendCommands_.take(request); command.done)
                command.done({}, error.isEmpty() ? tr("会话不可用") : error);
        });
}

void DesktopSessionSyncCoordinator::receiveFriendResult(const QJsonObject& notice) {
    const auto request = notice["request_id"].toString();
    const auto command = friendCommands_.value(request);
    if (!command.done || command.room != notice["room"] || command.login != localLoginSession_) return;
    // Fetch once on the push. The server revalidates the friendship before
    // returning settings, so no sensitive fields are stored in the inbox.
    friendRequest(command.peer, {{"action","result"},{"room",command.room},{"ticket",notice["ticket"]}},
        [guard = QPointer(this), request](const QJsonObject& result, const QString& error) {
            if (!guard) return;
            if (auto pending = guard->friendCommands_.take(request); pending.done)
                pending.done(result,error);
        });
}

void DesktopSessionSyncCoordinator::receiveFriendCommand(const QJsonObject& notice) {
    const auto peer = notice["peer_im_id"].toString();
    const auto ticket = notice["ticket"].toString();
    const auto room = notice["room"].toString();
    static const QRegularExpression roomFormat(QStringLiteral("^[0-9a-f]{64}$"));
    if (peer.isEmpty() || !roomFormat.match(room).hasMatch() ||
        ticket.size() != 36 || QUuid(ticket).isNull()) return;
    const QPointer<DesktopSessionSyncCoordinator> guard(this);
    const QPointer<DesktopCodexSyncHost> backend(codex_.get());
    const QPointer<AgentController> owner(agent_);
    friendRequest(peer, {{"action","claim"},{"ticket",ticket},{"room",room}},
        [guard,backend,owner,peer,room,ticket](const QJsonObject& result, const QString& error) {
            const auto id = result["session_id"].toString();
            if (!guard || !error.isEmpty() || id.isEmpty() || id == "session_lifecycle") return;
            auto payload = result["operation"].toObject();
            const auto action = payload["action"].toString();
            const auto reply = [guard,peer,room,ticket,action](const QJsonObject& response) {
                if (!guard) return;
                const bool accepted = response["ok"].toBool();
                QJsonObject receipt{{"action","receipt"},{"room",room},{"ticket",ticket},{"accepted",accepted}};
                if (accepted && action == "get_session") {
                    QJsonObject settings;
                    for (auto key : {"model","reasoningEffort","models","policy"})
                        if (response.contains(key)) settings.insert(key,response[key]);
                    receipt.insert("settings", settings);
                }
                guard->friendRequest(peer, receipt, [](const auto&, const auto&) {});
            };
            // Only claim supplies the operation. Neither the notification
            // nor an ordinary message may select a native thread or file.
            static const QSet<QString> actions{"prompt","steer","stop","permission","answer","get_session",
                "set_model","set_permission","rename","session_set_workspace","session_delete"};
            static const QSet<QString> fields{"action","text","turnId","id","decision","model","reasoningEffort",
                "policy","title","workspace_path","choice"};
            if (!actions.contains(action)) return reply({});
            for (auto it = payload.begin(); it != payload.end(); ++it)
                if (!fields.contains(it.key()) || !it.value().isString()) return reply({});
            payload.insert("requestId", ticket);
            const bool lifecycle = action == "session_delete" || action == "session_set_workspace";
            if (lifecycle) payload.insert("target_session_id", id);
            const auto target = lifecycle ? QStringLiteral("session_lifecycle") : id;
            if (backend && backend == guard->codex_.get())
                return backend->handle({{"session_id",target},{"payload",payload},{"client_message_id",ticket},
                                        {"from_slot","friend"},{"from_login_session_id",ticket}}, reply);
            if (guard->codex_ || !owner || owner != guard->agentProvider_()) return reply({});
            auto* host = guard->host();
            if (!host) return reply({});
            const auto response = host->applyCommand(target,payload);
            if (response["ok"].toBool()) {
                if (action == "stop") guard->cancelQueuedInputs(id,tr("任务已停止"));
                if (lifecycle || action == "rename") guard->publishPresence();
                else guard->scheduleSnapshot(id);
            }
            reply(response);
        });
}

void DesktopSessionSyncCoordinator::setWatchVisible(QJsonObject room, bool visible) {
    if (!connected_ || room["session_epoch"].toString().isEmpty()) return;
    room.insert("visible",visible);
    requester_("session-sync/local.watch","POST",room,[](const QJsonObject&,const QString&) {});
}

void DesktopSessionSyncCoordinator::requestRemoteHistory(const QJsonObject& session, const QString& before, int limit,
                                                         Completion completion) {
    if (limit < 1 || limit > 20) {
        completion({}, QStringLiteral("会话页大小无效"));
        return;
    }
    const QString slot = session.value(QStringLiteral("device_slot")).toString();
    const QString login = session.value(QStringLiteral("login_session_id")).toString();
    const QString id = session.value(QStringLiteral("id")).toString();
    if (matchingRemote(slot, login, id).isEmpty()) {
        completion({}, QStringLiteral("所属设备登录已变化，请刷新列表"));
        return;
    }
    const QString historyKey = QString::fromUtf8(
        QJsonDocument(QJsonArray{slot, login, id}).toJson(QJsonDocument::Compact));
    const quint64 serial = ++remoteHistorySerial_;
    latestRemoteHistoryRequests_.insert(historyKey, serial);
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_(QStringLiteral("session-sync/history"), "GET",
               {{QStringLiteral("owner_slot"), slot},
                {QStringLiteral("session_id"), id},
                {QStringLiteral("before"), before},
                {QStringLiteral("limit"), limit}},
               [guard, session, historyKey, serial, slot, login, id,
                completion = std::move(completion)](const QJsonObject& page, const QString& error) {
                   const bool current = guard && guard->latestRemoteHistoryRequests_.value(historyKey) == serial;
                   if (!current || guard->matchingRemote(slot, login, id).isEmpty()) {
                       if (current) guard->latestRemoteHistoryRequests_.remove(historyKey);
                       completion({}, QStringLiteral("History request was superseded; read the current conversation again."));
                       return;
                   }
                   guard->latestRemoteHistoryRequests_.remove(historyKey);
                   if (error.isEmpty() && guard->payloadHandler_)
                       guard->payloadHandler_(session, QStringLiteral("history_page"), page);
                   completion(page, error);
               });
}

void DesktopSessionSyncCoordinator::sendRemoteCommand(const QJsonObject& session, const QJsonObject& payload,
                                                      Completion completion) {
    if (!session.value(QStringLiteral("online")).toBool()) {
        completion({}, QStringLiteral("所属设备离线，不能执行操作"));
        return;
    }
    const QString slot = session.value(QStringLiteral("device_slot")).toString();
    const QString login = session.value(QStringLiteral("login_session_id")).toString();
    const QString id = session.value(QStringLiteral("id")).toString();
    const auto current = matchingRemote(slot, login, id);
    if (current.isEmpty() || (session.contains("session_epoch") && session["session_epoch"] != current["session_epoch"])) {
        completion({}, QStringLiteral("所属设备登录已变化，请刷新列表"));
        return;
    }
    const QByteArray fingerprintData = slot.toUtf8() + '\n' + login.toUtf8() + '\n' + id.toUtf8() + '\n' +
                                       QJsonDocument(payload).toJson(QJsonDocument::Compact);
    const QString fingerprint =
        QString::fromLatin1(QCryptographicHash::hash(fingerprintData, QCryptographicHash::Sha256).toHex());
    const QString requestId = payload.value(QStringLiteral("requestId")).toString();
    const QRegularExpression validRequest(QStringLiteral("^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$"));
    if (!requestId.isEmpty() && !validRequest.match(requestId).hasMatch()) {
        completion({}, QStringLiteral("Invalid command request identity"));
        return;
    }
    // Same-account native controls have no legacy retry path. External
    // connectors use their own host-specific command authorization.
    const auto operation = payload["action"].toString();
    const bool control = !id.startsWith("hcx_") &&
        (operation == "stop" || operation == "permission" || operation == "answer");
    if (control && (current["maiim_controls"].toInt() != 1 || current["session_epoch"].toString().isEmpty() ||
                    session["session_epoch"] != current["session_epoch"] || requestId.isEmpty())) {
        completion({}, tr("请更新所属设备并重新打开会话后操作"));
        return;
    }
    const bool input =
        payload.value(QStringLiteral("action")).toString() == QStringLiteral("prompt") && !requestId.isEmpty();
    // A directory epoch opts a native room into MaiIM. Never downgrade an
    // ambiguous submit to a second send on another protocol.
    // Preserve the order of the uploader's immutable references. Do not
    // downgrade a submitted request to a second transport after a timeout.
    const bool supportsParts = current["maiim_parts"].toInt() == 1;
    const auto fields = payload.keys();
    const bool supported = std::all_of(fields.begin(), fields.end(), [supportsParts](const QString& key) {
        return key == "text" || key == "requestId" || key == "action" ||
               (supportsParts && (key == "quoteMessageId" || key == "attachments"));
    });
    if (control || (input && supported && payload["text"].isString() &&
        payload["text"].toString().toUtf8().size() <= 16384 && !current["session_epoch"].toString().isEmpty())) {
        if (receiptLogin_.isEmpty() || receiptLogin_ != localLoginSession_) {
            completion({}, tr("会话同步正在连接，请稍后重试"));
            return;
        }
        QJsonObject target{{"to_slot",slot}, {"to_login_session_id",login}, {"session_id",id},
                           {"session_epoch",current["session_epoch"]}};
        if (control) {
            const auto subject = payload[operation == "stop" ? "turnId" : "id"].toString();
            if (subject.isEmpty() || payload.contains("attachments")) {
                completion({}, tr("缺少原操作目标或包含不支持的附件"));
                return;
            }
            target.insert("action",operation);
            target.insert("target_id",subject);
        }
        if (waitingReceipts_.contains(requestId) && waitingReceipts_.value(requestId) != target) {
            completion({}, tr("会话已变化，请先核对原消息"));
            return;
        }
        waitingReceipts_.insert(requestId, target);
        QJsonObject body = target;
        body.insert("request_id",requestId);
        if (!control || operation == "answer") body.insert("text",payload["text"]);
        if (operation == "permission") body.insert("decision",payload["decision"]);
        if (!control && !payload["attachments"].toArray().isEmpty()) body.insert("attachments",payload["attachments"]);
        if (!control && !payload["quoteMessageId"].toString().isEmpty()) body.insert("quoteMessageId",payload["quoteMessageId"]);
        QPointer<DesktopSessionSyncCoordinator> guard(this);
        requester_(control ? "session-sync/session.control" : "session-sync/session.submit", "POST", body,
                   [guard, target, requestId, completion = std::move(completion)](const QJsonObject& response,
                                                                                const QString& error) {
            if (!guard) return;
            completion(response, error);
            if (guard && error.isEmpty() && response["request_id"] == requestId)
                guard->receiveSessionReceipt(target, response);
        });
        QTimer::singleShot(3000, this, [this, requestId] { querySessionReceipt(requestId); });
        QTimer::singleShot(15000, this, [this, requestId] { querySessionReceipt(requestId); });
        QTimer::singleShot(600000, this, [this, requestId] { waitingReceipts_.remove(requestId); });
        return;
    }
    QString commandId = input ? newId() : (requestId.isEmpty() ? retryIdByFingerprint_.value(fingerprint) : requestId);
    if (commandId.isEmpty()) commandId = newId();
    const QString previousFingerprint = fingerprintByCommandId_.value(commandId);
    if (!previousFingerprint.isEmpty() && previousFingerprint != fingerprint) {
        completion({}, QStringLiteral("Command request identity was reused with different content"));
        return;
    }
    if (input) {
        if (inputRequestByCommandId_.size() >= 512) inputRequestByCommandId_.erase(inputRequestByCommandId_.begin());
        inputRequestByCommandId_.insert(commandId, requestId);
    } else {
        retryIdByFingerprint_.insert(fingerprint, commandId);
        fingerprintByCommandId_.insert(commandId, fingerprint);
    }
    const auto epoch = current["invoke_epoch"].toString();
    if (!epoch.isEmpty()) {
        if (session["invoke_epoch"] != epoch) {
            completion({}, tr("原会话已更换，请重新选择"));
            return;
        }
        requester_("session-sync/session.invoke","POST",
                   {{"to_slot",slot},{"to_login_session_id",login},{"session_id",id},
                    {"invoke_epoch",epoch},{"request_id",requestId.isEmpty() ? commandId : requestId},
                    {"callback_id",commandId},{"operation",payload}},std::move(completion));
        return;
    }
    requester_(QStringLiteral("session-sync/send"), "POST",
               {{QStringLiteral("to_slot"), slot},
                {QStringLiteral("to_login_session_id"), login},
                {QStringLiteral("client_message_id"), commandId},
                {QStringLiteral("session_id"), id},
                {QStringLiteral("kind"), QStringLiteral("command")},
                {QStringLiteral("payload"), payload}},
               std::move(completion));
}

void DesktopSessionSyncCoordinator::sendRemoteLifecycle(const QJsonObject& device, const QJsonObject& payload,
                                                        Completion completion) {
    const QJsonObject current = matchingDevice(device);
    if (current.isEmpty() || !current.value(QStringLiteral("online")).toBool()) {
        completion({}, QStringLiteral("所属设备离线或登录已变化"));
        return;
    }
    const QString action = payload.value(QStringLiteral("action")).toString();
    if (action != QStringLiteral("session_create") && action != QStringLiteral("session_delete") &&
        action != QStringLiteral("session_set_workspace")) {
        completion({}, QStringLiteral("不支持的会话操作"));
        return;
    }
    QString id = newId();
    const QString slot = current.value(QStringLiteral("device_slot")).toString();
    const QString login = current.value(QStringLiteral("login_session_id")).toString();
    // A new room has no room epoch yet. For existing rooms bind the
    // captured incarnation, including if deletion races the next catalog.
    const auto target = payload["target_session_id"].toString();
    const auto room = target.isEmpty() ? current : matchingRemote(slot,login,target);
    const auto epoch = room["invoke_epoch"].toString();
    const bool typed = !current["invoke_epoch"].toString().isEmpty();
    if (typed && (epoch.isEmpty() || (device.contains("invoke_epoch") &&
        device["invoke_epoch"] != current["invoke_epoch"] && device["invoke_epoch"] != epoch))) {
        completion({}, tr("所属设备或原会话已更换"));
        return;
    }
    if (typed) {
        const auto identity = QJsonDocument(QJsonArray{slot,login,epoch,payload}).toJson(QJsonDocument::Compact);
        const auto fingerprint = QString::fromLatin1(QCryptographicHash::hash(identity,QCryptographicHash::Sha256).toHex());
        id = retryIdByFingerprint_.value(fingerprint,id);
        if (pendingLifecycle_.contains(id)) {
            completion({},tr("此操作正在等待所属设备确认"));
            return;
        }
        retryIdByFingerprint_.insert(fingerprint,id);
        fingerprintByCommandId_.insert(id,fingerprint);
    }
    pendingLifecycle_.insert(id, {slot, login, std::move(completion), typed});
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    QJsonObject body{{"to_slot",slot},{"to_login_session_id",login},{"session_id","session_lifecycle"}};
    if (typed) {
        body.insert("request_id",id);
        body.insert("invoke_epoch",epoch);
        body.insert("operation",payload);
    } else {
        body.insert("client_message_id",id);
        body.insert("kind","command");
        body.insert("payload",payload);
    }
    requester_(typed ? "session-sync/session.invoke" : "session-sync/send", "POST",body,
               [guard, id](const QJsonObject&, const QString& error) {
                   if (!guard || error.isEmpty() || !guard->pendingLifecycle_.contains(id)) return;
                   const PendingLifecycle command = guard->pendingLifecycle_.take(id);
                   command.completion({}, error);
               });
    QTimer::singleShot(30000, this, [guard, id] {
        if (!guard || !guard->pendingLifecycle_.contains(id)) return;
        const PendingLifecycle command = guard->pendingLifecycle_.take(id);
        command.completion({}, QStringLiteral("操作状态未知，请先刷新所属设备会话列表"));
    });
}

DesktopSessionSyncHost* DesktopSessionSyncCoordinator::host() {
    AgentController* current = agentProvider_();
    if (current && current == agent_) return host_.get();
    if (!current && !host_) return nullptr;
    // An account/controller replacement must invalidate old file completions.
    ++inputCommandGeneration_;
    inputCommands_.clear();
    preparingInputSessions_.clear();
    pendingInputEnvelopeIds_.clear();
    pendingTaskEnvelopeIds_.clear();
    if (agent_) disconnect(agent_, nullptr, this, nullptr);
    snapshotTimer_.stop();
    backfillTimer_.stop();
    pendingSnapshotSessions_.clear();
    pendingMessageUpdates_.clear();
    snapshotRootOwners_.clear();
    initiallyPublishedSessions_.clear();
    backfillSessions_.clear();
    backfillBefore_.clear();
    publishedMessageDigests_.clear();
    publishedStateDigests_.clear();
    ++publishEpoch_;
    desiredPublishedStates_.clear();
    pendingMessagePublishes_.clear();
    messagePublishRevisions_.clear();
    roomStateRestoresPending_.clear();
    roomStateRestoresInFlight_.clear();
    cancelImageWork();
    host_.reset();
    agent_ = current;
    if (!current) return nullptr;
    host_ = std::make_unique<DesktopSessionSyncHost>(*current);
    host_->setDefaultWorkspaceDirectory(defaultWorkspaceDirectory_);
    // Publish each committed answer, independently of tool and turn state.
    connect(current, &AgentController::textCommitted, this,
            [this](const QString& session, const QString& message, const QString&, const QString&) {
                scheduleSnapshot(session, message);
            });
    connect(current, &AgentController::toolPartChanged, this,
        [this](const QString& session, const QString& message, const QString&) {
            configureImagePublicationScope();
            // Tool result images have separate IDs and are appended after the
            // tool event. Inspect its live message, then repeat at the deferred
            // snapshot point below once that append has reached storage.
            if (host_) host_->enrollLiveImages(session, message);
            scheduleSnapshot(session, message);
        });
    connect(current, &AgentController::userMessageAdded, this,
        [this](const QString& session, const QString& message) {
            configureImagePublicationScope();
            if (host_) host_->enrollLiveImages(session, message);
            scheduleSnapshot(session, message);
        });
    // 控制器已将 Core 事件排到 Qt 线程；最终完成也按原 ID 更新，不暴露内部事件桥。
    connect(current, &AgentController::storedMessageUpdated, this,
            [this](const QString& session, const QString& message) {
                configureImagePublicationScope();
                if (host_) host_->enrollLiveImages(session, message);
                scheduleSnapshot(session, message);
            });
    connect(current, &AgentController::turnFinished, this,
            [this](const QString& session) { scheduleSnapshot(session); });
    connect(current, &AgentController::turnFailed, this,
            [this](const QString& session, const QString&) { scheduleSnapshot(session); });
    connect(current, &AgentController::permissionAsked, this,
            [this](const QString&, const QString& session) { scheduleSnapshot(session); });
    connect(current, &AgentController::questionAsked, this,
            [this](const QString&, const QString& session, const QString&) { scheduleSnapshot(session); });
    connect(current, &AgentController::sessionStructureChanged, this, [this] {
        snapshotRootOwners_.clear();
        publishPresence();
    });
    connect(current, &AgentController::sessionTitleChanged, this,
            [this](const QString&, const QString&) { publishPresence(); });
    return host_.get();
}

DesktopVideoCircleAccess DesktopSessionSyncCoordinator::conversationAttachmentAccess() const {
    // The media token and the session grant must belong to the same cloud
    // account. Never infer that account from an IM ID or a local directory.
    if (!attachmentAccessProvider_ || !conversationCurrent_ || !conversationCurrent_()) return {};
    auto access = attachmentAccessProvider_();
    if (!access.isValid() || access.accountId != conversationOwner_.cloudAccountId) return {};
    return access;
}

void DesktopSessionSyncCoordinator::setConversationOwner(ConversationOwner owner, std::function<bool()> current) {
    const bool changedAccount = owner.cloudAccountId != conversationOwner_.cloudAccountId;
    if (changedAccount && codex_) codex_->revokeShares();
    if (changedAccount || owner.imUserId != conversationOwner_.imUserId) {
        acceptedPeers_.reset();
        newPeers_.clear();
        recentCatalogs_.clear();
        ++friendsRevision_;
    }
    conversationOwner_ = std::move(owner);
    conversationCurrent_ = std::move(current);
}
void DesktopSessionSyncCoordinator::createLocalConnector(const QString& directory, ConnectorResult done) {
    // The host page installs its callback only while the official CLI is connected.
    // Do not launch it, open a login screen, or substitute a native conversation.
    if (!connectorCreate_) return done({}, tr("请先在这台电脑上连接 Codex"));
    if (!started_ || !connected_ || localLoginSession_.isEmpty() || !conversationCurrent_ || !conversationCurrent_())
        return done({}, tr("请先连接当前账号的设备同步服务"));
    const auto path = QDir::fromNativeSeparators(directory);
    if (path.isEmpty() || path.toUtf8().size() > 4096 || path.contains(QChar::Null) ||
        !QDir::isAbsolutePath(path) || path.startsWith(':') || QDir(path).isRoot() || !QFileInfo(path).isDir())
        return done({}, tr("请选择这台电脑上已有的非根目录，使用绝对路径"));
    const QPointer<DesktopSessionSyncCoordinator> owner(this);
    connectorCreate_(path, [owner, account = conversationOwner_.cloudAccountId, login = localLoginSession_,
                            done = std::move(done)](const QString& room) {
        if (!owner || owner->conversationOwner_.cloudAccountId != account || owner->localLoginSession_ != login ||
            !owner->connected_ || !owner->conversationCurrent_ || !owner->conversationCurrent_() ||
            !room.startsWith("hcx_") || !owner->isShared(room))
            return done({}, tr("未确认 Codex 会话创建结果，请先查看连接器列表"));
        done(room, {});
    });
}

void DesktopSessionSyncCoordinator::clearConnectorHistory(const QString& room, Completion done) {
    if (!codex_ || !codex_->isShared(room)) return done({}, tr("共享会话已变更"));
    codex_->clearHistory(room, std::move(done));
}

void DesktopSessionSyncCoordinator::setConnectorCreateHandler(ConnectorCreate handler, ConnectorCommand commands,
                                                              ConnectorWorkspace workspace) {
    connectorWorkspace_ = std::move(workspace);
    connectorCommand_ = std::move(commands);
    connectorCreate_ = std::move(handler);
    // A newly connected CLI with an empty catalog can still create its first room.
    if (connectorCreate_ && !codex_ && !host_ && conversationCurrent_ && conversationCurrent_()) {
        codex_ = std::make_unique<DesktopCodexSyncHost>(*this);
        publishPresence();
    }
}

void DesktopSessionSyncCoordinator::setCodexBackend(DesktopCodexBackend* backend) {
    if (codex_ && codex_->backend() == backend && backend) return;
    if (backend && codex_ && !codex_->backend() && backend->cloudAccountId() == conversationOwner_.cloudAccountId) {
        codex_->attach(*backend);
    } else {
        if (codex_) codex_->revokeShares();
        codex_.reset();
        if (!backend) return;
        codex_ = std::make_unique<DesktopCodexSyncHost>(*this);
        codex_->attach(*backend);
    }
    if (connected_ && started_) publishPresence();
}

QString DesktopSessionSyncCoordinator::shareConversation(const std::shared_ptr<MaiConversationSession>& session,
                                                          const QString& title) {
    if (!codex_ && connected_ && started_ && conversationCurrent_ && conversationCurrent_() && !host_)
        codex_ = std::make_unique<DesktopCodexSyncHost>(*this);
    return codex_ ? codex_->share(session, title) : QString();
}
void DesktopSessionSyncCoordinator::unshareConversation(const QString& room) {
    if (codex_) codex_->unshare(room);
}
bool DesktopSessionSyncCoordinator::isShared(const QString& room) const {
    return codex_ && codex_->isShared(room);
}

void DesktopSessionSyncCoordinator::publishPresence() {
    if (codex_) {
        if (connected_ && started_) codex_->publishPresence();
        return;
    }
    DesktopSessionSyncHost* current = host();
    if (!current) return;
    const QJsonArray sessions = current->rootSessions();
    requester_(QStringLiteral("session-sync/presence"), "POST",
               {{QStringLiteral("device_id"), deviceId_},
                {QStringLiteral("name"), deviceName_},
                {QStringLiteral("sessions"), sessions}, {"maiim_version",1}, {"maiim_parts",1}, {"maiim_controls",1}, {"maiim_actions",1}, {"friend_transport","websocket"}, {"friend_controls","mai"}},
               [this, sessions](const QJsonObject& response, const QString& error) {
                   if (!error.isEmpty()) return;
                   localLoginSession_ = response.value(QStringLiteral("login_session_id")).toString();
                   resumeSessionReceipts(response);
                   friendSessionsAvailable_ = response["friend_wss"].toBool();
                   prefetchFriendCatalogs();
                   QSet<QString> currentIds;
                   for (const QJsonValue& value : sessions) {
                       const QString id = value.toObject().value(QStringLiteral("id")).toString();
                       currentIds.insert(id);
                       if (initiallyPublishedSessions_.contains(id)) continue;
                       initiallyPublishedSessions_.insert(id);
                       scheduleSnapshot(id);
                       backfillSessions_.enqueue(id);
                   }
                   for (const QString& oldId : initiallyPublishedSessions_ - currentIds) {
                       if (pendingAttachmentCleanupRooms_.contains(oldId)) continue;
                       pendingAttachmentCleanupRooms_.insert(oldId);
                       QPointer<DesktopSessionSyncCoordinator> guard(this);
                       requester_(QStringLiteral("session-sync/room-delete"), "POST",
                                  {{QStringLiteral("session_id"), oldId}},
                                  [guard, oldId](const QJsonObject&, const QString& error) {
                                      if (!guard) return;
                                      if (!error.isEmpty()) {
                                          guard->pendingAttachmentCleanupRooms_.remove(oldId);
                                          return;
                                      }
                                      if (!guard->attachmentAccessProvider_ || guard->localLoginSession_.isEmpty()) {
                                          guard->pendingAttachmentCleanupRooms_.remove(oldId);
                                          guard->finishDeletedRoom(oldId);
                                          return;
                                      }
                                      const DesktopVideoCircleAccess access = guard->attachmentAccessProvider_();
#if defined(Q_OS_MAC)
                                      const QString slot = QStringLiteral("mac");
#else
                                      const QString slot = QStringLiteral("windows");
#endif
                                      const DesktopSessionRoom room{slot, guard->localLoginSession_, oldId};
                                      auto* watcher = new QFutureWatcher<DesktopSessionAttachmentResult>(guard);
                                      connect(watcher, &QFutureWatcher<DesktopSessionAttachmentResult>::finished, guard,
                                              [guard, watcher, oldId, access] {
                                                  const auto result = watcher->result();
                                                  watcher->deleteLater();
                                                  if (!guard) return;
                                                  guard->pendingAttachmentCleanupRooms_.remove(oldId);
                                                  if (result.ok() && guard->attachmentAccessProvider_ &&
                                                      guard->attachmentAccessProvider_().accountId == access.accountId)
                                                      guard->finishDeletedRoom(oldId);
                                              });
                                      watcher->setFuture(QtConcurrent::run([access, room] {
                                          return DesktopSessionAttachments::cleanupRoom(access, room);
                                      }));
                                  });
                   }
                   if (!backfillTimer_.isActive() && !backfillSessions_.isEmpty()) backfillTimer_.start(2000);
                   for (const auto& session : inputCommands_.keys()) dispatchQueuedInput(session);
               });
}

void DesktopSessionSyncCoordinator::finishDeletedRoom(const QString& oldId) {
    cancelQueuedInputs(oldId, QStringLiteral("所属会话已删除，准备中的内容未受理"));
    initiallyPublishedSessions_.remove(oldId);
    backfillSessions_.removeAll(oldId);
    backfillBefore_.remove(oldId);
    publishedStateDigests_.remove(oldId);
    pendingMessageUpdates_.remove(oldId);
    desiredPublishedStates_.remove(oldId);
    pendingMessagePublishes_.remove(oldId);
    messagePublishRevisions_.remove(oldId);
    roomStateRestoresPending_.remove(oldId);
    roomStateRestoresInFlight_.remove(oldId);
    for (auto it = publishedMessageDigests_.begin(); it != publishedMessageDigests_.end();) {
        if (it.key().startsWith(oldId + QLatin1Char(':')))
            it = publishedMessageDigests_.erase(it);
        else
            ++it;
    }
}

void DesktopSessionSyncCoordinator::resumeSessionReceipts(const QJsonObject& response) {
    if (response["maiim_version"].toInt() != 1 || receiptLogin_ != localLoginSession_) {
        waitingReceipts_.clear();
        pendingCommits_.clear();
    }
    receiptLogin_ = response["maiim_version"].toInt() == 1 ? localLoginSession_ : QString();
    // Presence also fires after reconnect. Repeat only idempotent operations.
    for (const auto id : pendingCommits_.keys()) commitSessionInput(id);
    if (std::exchange(recoveringReceipts_, false))
        for (const auto& request : waitingReceipts_.keys()) querySessionReceipt(request);
}

void DesktopSessionSyncCoordinator::querySessionReceipt(const QString& request) {
    const auto target = waitingReceipts_.value(request);
    if (target.isEmpty() || receiptLogin_.isEmpty() || receiptLogin_ != localLoginSession_) return;
    auto body = target;
    body.remove("action");
    body.remove("target_id");
    body.insert("request_ids", QJsonArray{request});
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_("session-sync/session.query", "POST", body,
               [guard, target, request](const QJsonObject& response, const QString& error) {
        if (!guard || !error.isEmpty()) return;
        const auto receipt = response["receipts"].toArray().at(0).toObject();
        if (receipt["request_id"] == request) guard->receiveSessionReceipt(target, receipt);
    });
}

void DesktopSessionSyncCoordinator::receiveSessionReceipt(const QJsonObject& target, const QJsonObject& receipt) {
    const auto request = receipt["request_id"].toString();
    if (localLoginSession_.isEmpty() || localLoginSession_ != receiptLogin_) return;
    const auto remote = matchingRemote(target["to_slot"].toString(), target["to_login_session_id"].toString(),
                                       target["session_id"].toString());
    auto expected = waitingReceipts_.value(request);
    const auto action = expected.take("action");
    const auto subject = expected.take("target_id");
    auto route = target;
    route.remove("action");
    route.remove("target_id");
    const auto outcome = receipt["result"].toObject();
    if (request.isEmpty() || remote.isEmpty() || remote["session_epoch"] != target["session_epoch"] ||
        expected != route || !outcome["ok"].isBool() || action != outcome["action"] ||
        subject != outcome["target_id"]) return;
    if (outcome["ok"].toBool() && !action.isUndefined() &&
        (receipt["state"] != "applied" || (action == "answer" && outcome["question_id"] != subject))) return;
    waitingReceipts_.remove(request);
    // Adapt only at the panel boundary. The wire never carries a chunked result.
    if (payloadHandler_) payloadHandler_(remote, "event", {{"type","command_result"}, {"request_id",request},
                                                           {"result",receipt["result"]}});
}

void DesktopSessionSyncCoordinator::commitSessionInput(int id) {
    const auto body = pendingCommits_.value(id);
    if (body.isEmpty() || receiptLogin_.isEmpty() || receiptLogin_ != localLoginSession_) return;
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_("session-sync/session.commit", "POST", body,
               [guard, body, id](const QJsonObject&, const QString& error) {
        if (guard && error.isEmpty() && guard->pendingCommits_.value(id) == body)
            guard->pendingCommits_.remove(id);
    });
}

void DesktopSessionSyncCoordinator::handleEnvelope(const QJsonObject& received) {
    if (received["type"] == "room.update") {
        const auto source = received["owner"].toObject();
        const auto current = matchingRemote(source["device_slot"].toString(),source["login_session_id"].toString(),
                                            source["id"].toString());
        if (payloadHandler_ && !current.isEmpty() && current["session_epoch"] == source["session_epoch"])
            payloadHandler_(current,"event",received["body"].toObject());
        return;
    }
    QJsonObject envelope = received;
    if (received["kind"] == "session.control") {
        const auto input = received["payload"].toObject();
        const auto action = input["action"].toString();
        const auto key = action == "stop" ? "turnId" : "id";
        if (received["session_epoch"].toString().isEmpty() || localLoginSession_.isEmpty() ||
            received["to_login_session_id"] != localLoginSession_ || input["request_id"].toString().isEmpty() ||
            input[key].toString().isEmpty() || (action != "permission" && action != "stop" && action != "answer"))
            return;
        QJsonObject command{{"action",action},{"requestId",input["request_id"]},{key,input[key]}};
        if (action == "permission") command.insert("decision",input["decision"]);
        if (action == "answer") command.insert("text",input["text"]);
        envelope.insert("_receipt_login",localLoginSession_);
        envelope.insert("_control_target",input[key]);
        envelope.insert("kind","command");
        envelope.insert("payload",command);
    } else if (received["kind"] == "session.input") {
        const auto input = received["payload"].toObject();
        if (received["session_epoch"].toString().isEmpty() || input["request_id"].toString().isEmpty() ||
            !input["text"].isString()) return;
        // Both native hosts consume the same typed prompt. No arbitrary
        // command parameters can pass through the input operation.
        envelope.insert("_receipt_login",localLoginSession_);
        envelope.insert("kind","command");
        QJsonObject prompt{{"action","prompt"}, {"requestId",input["request_id"]}, {"text",input["text"]}};
        for (const auto key : {"attachments", "quoteMessageId"})
            if (input.contains(key)) prompt.insert(key, input[key]);
        envelope.insert("payload",prompt);
    }
    if (envelope.value(QStringLiteral("kind")).toString() == QStringLiteral("command")) {
        QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
        if (payload.value(QStringLiteral("action")).toString() == QStringLiteral("prompt") &&
            (!payload.contains(QStringLiteral("requestId")) ||
             (payload.value(QStringLiteral("requestId")).isString() &&
              payload.value(QStringLiteral("requestId")).toString().isEmpty()))) {
            payload.insert(QStringLiteral("requestId"), envelope.value(QStringLiteral("client_message_id")));
            envelope.insert(QStringLiteral("payload"), payload);
        }
    }
    const int id = envelope.value(QStringLiteral("id")).toInt();
    const QString kind = envelope.value(QStringLiteral("kind")).toString();
    const QString session = envelope.value(QStringLiteral("session_id")).toString();
    const QString fromSlot = envelope.value(QStringLiteral("from_slot")).toString();
    const QString fromLogin = envelope.value(QStringLiteral("from_login_session_id")).toString();
    const bool invoked = !envelope["invoke_epoch"].toString().isEmpty();
    if ((id <= 0 && !(invoked && kind == "event")) || session.isEmpty() || fromSlot.isEmpty() || fromLogin.isEmpty()) return;
    if (invoked && kind == "command") {
        if (localLoginSession_.isEmpty() || envelope["to_login_session_id"] != localLoginSession_) return;
        envelope.insert("_receipt_login",localLoginSession_);
    }
    if (kind == "session.receipt") {
        const auto receipt = envelope["payload"].toObject();
        receiveSessionReceipt({{"to_slot",fromSlot}, {"to_login_session_id",fromLogin}, {"session_id",session},
                               {"session_epoch",receipt["session_epoch"]}}, receipt);
        acknowledge(id);
        return;
    }
    if (kind == "friend_command" || kind == "friend_result") {
        const auto notice = envelope["payload"].toObject();
        if (fromSlot == "friend" && fromLogin == notice["ticket"] && session == notice["room"] &&
            started_ && connected_ && friendSessionsAvailable_) {
            if (kind == "friend_command") receiveFriendCommand(notice);
            else receiveFriendResult(notice);
        }
        acknowledge(id);
        return;
    }
    DesktopSessionSyncHost* current = host();
    // An explicitly targeted create must never fall through to the native agent.
    if (kind == "command" && session == "session_lifecycle" && !codex_ &&
        envelope["payload"].toObject()["backend"] == "host-codex") {
        respondToCommand(envelope, {{"ok", false}, {"error", tr("请先在所属电脑连接 Codex")}});
        return;
    }
    if (kind == QStringLiteral("command") && codex_) {
        if (connected_ && started_) codex_->handle(envelope);
        return;
    }
    if (!current && kind == QStringLiteral("command")) return;
    if (kind == QStringLiteral("command")) {
        const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
        const QString action = payload.value(QStringLiteral("action")).toString();
        if (maiIsSessionTaskManagementOperation(action.toStdString())) {
            if (pendingTaskEnvelopeIds_.contains(id)) return;
            if (pendingTaskEnvelopeIds_.size() >= 256) {
                const auto binding = [](const QJsonValue& value) {
                    return value.isString() && maiIsSessionTaskManagementIdentity(value.toString().toStdString())
                               ? value.toString()
                               : QString();
                };
                const auto requestId = binding(payload.value(QStringLiteral("requestId")));
                const auto sessionId = binding(envelope.value(QStringLiteral("session_id")));
                // This rejection precedes the ordinary adapter. Bind both the
                // result and the outer envelope without echoing malformed IDs.
                auto reply = envelope;
                auto replyPayload = payload;
                replyPayload.insert(QStringLiteral("requestId"), requestId);
                reply.insert(QStringLiteral("payload"), replyPayload);
                reply.insert(QStringLiteral("session_id"), sessionId);
                reply.insert(QStringLiteral("client_message_id"),
                             binding(envelope.value(QStringLiteral("client_message_id"))));
                respondToCommand(reply, {{"ok", false},
                                         {"requestId", requestId},
                                         {"session_id", sessionId},
                                         {"errorCode", "busy"},
                                         {"error", "The owner task management queue is full."}});
                return;
            }
            pendingTaskEnvelopeIds_.insert(id);
            const quint64 generation = inputCommandGeneration_;
            const quint64 epoch = publishEpoch_;
            const QString login = localLoginSession_;
            const QPointer<AgentController> owner(agent_);
            const QString account = attachmentAccessProvider_ ? attachmentAccessProvider_().accountId : QString();
            current->applyCommandAsync(
                session, payload, this,
                [this, envelope, id, generation, epoch, login, owner, account](const QJsonObject& result) {
                    if (generation != inputCommandGeneration_ || epoch != publishEpoch_ ||
                        login != localLoginSession_ || !owner || agentProvider_() != owner ||
                        (attachmentAccessProvider_ && attachmentAccessProvider_().accountId != account))
                        return;
                    pendingTaskEnvelopeIds_.remove(id);
                    respondToCommand(envelope, result);
                });
            return;
        }
        if (action == QStringLiteral("prepare_image")) {
            startPrepareImageCommand(envelope);
            return;
        }
        if (action == QStringLiteral("prompt") || action == QStringLiteral("steer")) {
            if (pendingInputEnvelopeIds_.contains(id)) return;
            auto& queue = inputCommands_[session];
            if (queue.size() >= 256) {
                respondToCommand(envelope,
                                 {{QStringLiteral("ok"), false},
                                  {QStringLiteral("error"), QStringLiteral("所属设备输入队列已满，内容未受理")}});
                return;
            }
            envelope.insert(QStringLiteral("_input_owner_login"), localLoginSession_);
            queue.enqueue(envelope);
            pendingInputEnvelopeIds_.insert(id);
            dispatchQueuedInput(session);
            return;
        }
        const QJsonObject result = current->applyCommand(session, payload);
        if (action == QStringLiteral("stop") && result.value(QStringLiteral("ok")).toBool())
            cancelQueuedInputs(session, QStringLiteral("任务已停止，准备中的内容未受理，已保留在发送端"));
        respondToCommand(envelope, result);
        return;
    } else if (kind == QStringLiteral("event")) {
        if (session == QStringLiteral("session_lifecycle")) {
            const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
            if (payload.value(QStringLiteral("type")).toString() == QStringLiteral("command_result")) {
                const QString commandId = payload.value(QStringLiteral("command_id")).toString();
                auto it = pendingLifecycle_.find(commandId);
                if (it != pendingLifecycle_.end() && it->slot == fromSlot && it->login == fromLogin) {
                    const PendingLifecycle command = it.value();
                    pendingLifecycle_.erase(it);
                    const QJsonObject result = payload.value(QStringLiteral("result")).toObject();
                    if (!result["delivery_unknown"].toBool() && !result["unknown"].toBool()) {
                        const auto key = fingerprintByCommandId_.take(commandId);
                        if (!key.isEmpty()) retryIdByFingerprint_.remove(key);
                    }
                    command.completion(
                        result, result.value(QStringLiteral("ok")).toBool()
                                    ? QString()
                                    : result.value(QStringLiteral("error")).toString(QStringLiteral("会话操作失败")));
                }
            }
        } else if (invoked) {
            const auto remote = matchingRemote(fromSlot,fromLogin,session);
            if (!remote.isEmpty() && remote["invoke_epoch"] == envelope["invoke_epoch"])
                deliverRemoteResult(remote,kind,envelope["payload"].toObject());
        } else {
            handleRemoteChunk(envelope);
        }
    }
    if (id > 0) acknowledge(id);
}

void DesktopSessionSyncCoordinator::respondToCommand(const QJsonObject& envelope, QJsonObject result) {
    const QString session = envelope.value(QStringLiteral("session_id")).toString();
    if (!result.value(QStringLiteral("ok")).toBool()) {
        QString error = result.value(QStringLiteral("error")).toString().left(120);
        error.replace(QRegularExpression(QStringLiteral("[\\x00-\\x1f\\x7f-\\x9f]")), QStringLiteral(" "));
        result.insert(QStringLiteral("error"), error.trimmed().isEmpty() ? QStringLiteral("会话操作失败") : error);
    }
    const QJsonObject response{
        {QStringLiteral("type"), QStringLiteral("command_result")},
        {QStringLiteral("command_id"), envelope.value(QStringLiteral("client_message_id"))},
        {QStringLiteral("result"), result},
        {QStringLiteral("request_id"),
         envelope.value(QStringLiteral("payload")).toObject().value(QStringLiteral("requestId"))}};
    const bool maiim = !envelope["session_epoch"].toString().isEmpty();
    const bool invoked = !envelope["invoke_epoch"].toString().isEmpty();
    if (invoked) {
        // The relay derives the recipient from the taken input. No arbitrary
        // return address or payload transfer ID is accepted.
        if (!result["ok"].isBool()) result.insert("ok", false);
        if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() > 792 * 1024)
            result = {{"ok",false},{"errorCode","RESULT_TOO_LARGE"},{"error",tr("操作结果过大，请在所属设备查看")}};
        requester_("session-sync/session.resolve","POST",
                   {{"input_id",envelope["id"]},{"request_id",envelope["client_message_id"]},
                    {"invoke_epoch",envelope["invoke_epoch"]},{"result",result}},
                   [](const QJsonObject&,const QString&){});
        if (session == "session_lifecycle") publishPresence();
        else if (!codex_) scheduleSnapshot(session);
    } else if (maiim) {
        // Only the host can attest to a canonical message ID. Do not copy
        // error strings, paths or any model data into a receipt.
        const int id = envelope["id"].toInt();
        QJsonObject outcome;
        for (const auto key : {"ok","user_message_id","turnId","unknown","delivery_unknown"})
            if (result.contains(key)) outcome.insert(key,result[key]);
        if (envelope.contains("_control_target")) {
            outcome.insert("action",envelope["payload"].toObject()["action"]);
            outcome.insert("target_id",envelope["_control_target"]);
            if (result.contains("question_id")) outcome.insert("question_id",result["question_id"]);
        } else if (outcome["ok"].toBool() && outcome["user_message_id"].toString().isEmpty()) {
            outcome = {{"ok",false},{"delivery_unknown",true}};
        }
        pendingCommits_.insert(id, {{"input_id",id}, {"from_slot",envelope["from_slot"]},
            {"from_login_session_id",envelope["from_login_session_id"]}, {"request_id",response["request_id"]},
            {"session_id",session}, {"session_epoch",envelope["session_epoch"]}, {"result",outcome}});
        commitSessionInput(id);
        QTimer::singleShot(600000, this, [this,id] { pendingCommits_.remove(id); });
        if (!codex_) scheduleSnapshot(session);
    } else if (session == QStringLiteral("session_lifecycle")) {
        requester_(QStringLiteral("session-sync/send"), "POST",
                   {{QStringLiteral("to_slot"), envelope.value(QStringLiteral("from_slot"))},
                    {QStringLiteral("to_login_session_id"), envelope.value(QStringLiteral("from_login_session_id"))},
                    {QStringLiteral("client_message_id"), newId()},
                    {QStringLiteral("session_id"), session},
                    {QStringLiteral("kind"), QStringLiteral("event")},
                    {QStringLiteral("payload"), response}},
                   [](const QJsonObject&, const QString&) {});
        publishPresence();
    } else {
        queuePayload(envelope.value(QStringLiteral("from_slot")).toString(),
                     envelope.value(QStringLiteral("from_login_session_id")).toString(), session,
                     QStringLiteral("event"), response);
        if (!codex_) scheduleSnapshot(session);
    }
    if (!maiim && !invoked) acknowledge(envelope.value(QStringLiteral("id")).toInt());
    if (isCurrentInput(envelope, inputCommandGeneration_)) {
        pendingInputEnvelopeIds_.remove(envelope.value(QStringLiteral("id")).toInt());
        auto& queue = inputCommands_[session];
        queue.dequeue();
        preparingInputSessions_.remove(session);
        if (queue.isEmpty()) inputCommands_.remove(session);
        const quint64 generation = inputCommandGeneration_;
        QTimer::singleShot(0, this, [this, session, generation] {
            if (generation == inputCommandGeneration_) dispatchQueuedInput(session);
        });
    }
}

bool DesktopSessionSyncCoordinator::isCurrentInput(const QJsonObject& envelope, quint64 generation) const {
    if (generation != inputCommandGeneration_) return false;
    const auto found = inputCommands_.constFind(envelope.value(QStringLiteral("session_id")).toString());
    return found != inputCommands_.cend() && !found->isEmpty() &&
           found->head().value(QStringLiteral("id")) == envelope.value(QStringLiteral("id"));
}

void DesktopSessionSyncCoordinator::dispatchQueuedInput(const QString& sessionId) {
    // host() may invalidate queues when the account's controller has changed.
    DesktopSessionSyncHost* current = host();
    const auto found = inputCommands_.constFind(sessionId);
    if (!current || found == inputCommands_.cend() || found->isEmpty() || preparingInputSessions_.contains(sessionId))
        return;
    const QJsonObject envelope = found->head();
    const QString ownerLogin = envelope.value(QStringLiteral("_input_owner_login")).toString();
    if (!ownerLogin.isEmpty() && localLoginSession_.isEmpty()) return;
    if (!ownerLogin.isEmpty() && ownerLogin != localLoginSession_) {
        respondToCommand(envelope,
                         {{QStringLiteral("ok"), false},
                          {QStringLiteral("error"), QStringLiteral("所属设备登录已变化，准备中的内容未受理")}});
        return;
    }
    preparingInputSessions_.insert(sessionId);
    const QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
    if (!payload.value(QStringLiteral("attachments")).toArray().isEmpty())
        startAttachmentCommand(envelope);
    else
        respondToCommand(envelope, current->applyCommand(sessionId, payload));
}

void DesktopSessionSyncCoordinator::cancelQueuedInputs(const QString& sessionId, const QString& reason) {
    const auto queue = inputCommands_.take(sessionId);
    preparingInputSessions_.remove(sessionId);
    for (const auto& envelope : queue) pendingInputEnvelopeIds_.remove(envelope.value(QStringLiteral("id")).toInt());
    for (const auto& envelope : queue)
        respondToCommand(envelope, {{QStringLiteral("ok"), false}, {QStringLiteral("error"), reason}});
}

void DesktopSessionSyncCoordinator::startAttachmentCommand(const QJsonObject& envelope) {
    const QString sessionId = envelope.value(QStringLiteral("session_id")).toString();
    const QJsonArray references =
        envelope.value(QStringLiteral("payload")).toObject().value(QStringLiteral("attachments")).toArray();
    AgentController* controller = agentProvider_ ? agentProvider_() : nullptr;
    MaiSession session;
    if (!controller || !controller->agent().getSession(sessionId.toStdString(), session) || !session.isRoot() ||
        !attachmentAccessProvider_ || localLoginSession_.isEmpty()) {
        respondToCommand(envelope, {{QStringLiteral("ok"), false},
                                    {QStringLiteral("error"), QStringLiteral("所属设备或会话附件空间不可用")}});
        return;
    }
    const quint64 generation = inputCommandGeneration_;
    const DesktopVideoCircleAccess access = attachmentAccessProvider_();
    if (agentProvider_() != controller) {
        host();
        return;
    }
    if (!isCurrentInput(envelope, generation)) return;
    if (envelope.value(QStringLiteral("_input_owner_login")).toString() != localLoginSession_) {
        respondToCommand(envelope, {{QStringLiteral("ok"), false},
                                    {QStringLiteral("error"), QStringLiteral("所属设备登录已变化，附件未派发")}});
        return;
    }
#if defined(Q_OS_MAC)
    const QString slot = QStringLiteral("mac");
#else
    const QString slot = QStringLiteral("windows");
#endif
    const DesktopSessionRoom room{slot, localLoginSession_, sessionId};
    const QString workspace = QString::fromUtf8(session.directory.c_str());
    const QJsonObject command = envelope.value(QStringLiteral("payload")).toObject();
    // The same core request must retain its imported media paths on a new
    // transport delivery. Bind the namespace to this account/login/turn.
    const QString retryNamespace =
        !command.value(QStringLiteral("requestId")).toString().isEmpty()
            ? QStringList{access.accountId, room.login, sessionId,
                          command.value(QStringLiteral("action")).toString() == QStringLiteral("steer")
                              ? command.value(QStringLiteral("turnId")).toString()
                              : QStringLiteral("input"),
                          command.value(QStringLiteral("requestId")).toString()}
                  .join(QLatin1Char(':'))
            : QString();
    auto* watcher = new QFutureWatcher<QPair<QJsonArray, QString>>(this);
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    connect(
        watcher, &QFutureWatcher<QPair<QJsonArray, QString>>::finished, this,
        [guard, watcher, envelope, access, sessionId, room, generation, owner = QPointer<AgentController>(controller)] {
            const auto resolved = watcher->result();
            watcher->deleteLater();
            if (!guard || !guard->isCurrentInput(envelope, generation)) return;
            if (!owner || guard->agentProvider_() != owner) {
                guard->host();
                return;
            }
            if (!guard->attachmentAccessProvider_ || guard->attachmentAccessProvider_().accountId != access.accountId) {
                // Do not use a replacement account's token to acknowledge old work.
                ++guard->inputCommandGeneration_;
                guard->inputCommands_.clear();
                guard->preparingInputSessions_.clear();
                guard->pendingInputEnvelopeIds_.clear();
                return;
            }
            if (!resolved.second.isEmpty() || guard->localLoginSession_ != room.login) {
                guard->respondToCommand(envelope,
                                        {{QStringLiteral("ok"), false},
                                         {QStringLiteral("error"),
                                          resolved.second.isEmpty() ? QStringLiteral("账号已切换") : resolved.second}});
                return;
            }
            DesktopSessionSyncHost* current = guard->host();
            if (!current) return;
            QJsonObject payload = envelope.value(QStringLiteral("payload")).toObject();
            payload.insert(QStringLiteral("resolved_attachments"), resolved.first);
            const QJsonObject result = current->applyCommand(sessionId, payload);
            if (result.value(QStringLiteral("ok")).toBool()) {
                const QString userId = result.value(QStringLiteral("user_message_id")).toString();
                const QJsonObject page = current->historyPage(sessionId, {}, 1);
                for (const QJsonValue& value : QJsonArray{current->historyMessage(sessionId, userId)}) {
                    QJsonObject message = value.toObject();
                    if (message.value(QStringLiteral("id")).toString() != userId) continue;
                    QJsonArray parts = message.value(QStringLiteral("parts")).toArray();
                    for (const QJsonValue& item : resolved.first) {
                        const QJsonObject attachment = item.toObject();
                        const QString name = QFileInfo(attachment.value(QStringLiteral("path")).toString()).fileName();
                        bool matched = false;
                        for (int index = 0; index < parts.size(); ++index) {
                            QJsonObject part = parts.at(index).toObject();
                            if (part.value(QStringLiteral("kind")) != attachment.value(QStringLiteral("kind")) ||
                                part.value(QStringLiteral("filename")).toString() != name)
                                continue;
                            part.insert(QStringLiteral("attachment_id"),
                                        attachment.value(QStringLiteral("attachment_id")));
                            part.insert(QStringLiteral("name"), attachment.value(QStringLiteral("name")));
                            parts.replace(index, part);
                            matched = true;
                            break;
                        }
                        if (!matched)
                            parts.append(QJsonObject{
                                {QStringLiteral("id"),
                                 QStringLiteral("session_attachment_") +
                                     attachment.value(QStringLiteral("attachment_id")).toString()},
                                {QStringLiteral("kind"), attachment.value(QStringLiteral("kind"))},
                                {QStringLiteral("mimeType"), attachment.value(QStringLiteral("content_type"))},
                                {QStringLiteral("attachment_id"), attachment.value(QStringLiteral("attachment_id"))},
                                {QStringLiteral("name"), attachment.value(QStringLiteral("name"))}});
                    }
                    message.insert(QStringLiteral("parts"), parts);
                    guard->publishAttachmentHistory(
                        {{QStringLiteral("session_id"), sessionId},
                         {QStringLiteral("messages"), QJsonArray{message}},
                         {QStringLiteral("busy"), page.value(QStringLiteral("busy"))},
                         {QStringLiteral("turnId"), page.value(QStringLiteral("turnId"))},
                         {QStringLiteral("permissions"), page.value(QStringLiteral("permissions"))},
                         {QStringLiteral("questions"), page.value(QStringLiteral("questions"))}},
                        5);
                    break;
                }
            }
            guard->respondToCommand(envelope, result);
        });
    watcher->setFuture(QtConcurrent::run([access, room, workspace, references, retryNamespace] {
        return DesktopSessionAttachments::resolve(access, room, workspace, references, retryNamespace);
    }));
}

void DesktopSessionSyncCoordinator::publishAttachmentHistory(const QJsonObject& body, int attempts) {
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_(QStringLiteral("session-sync/publish"), "POST", body,
               [guard, body, attempts](const QJsonObject&, const QString& error) {
                   if (!guard || error.isEmpty() || attempts <= 1) return;
                   QTimer::singleShot(2000, guard, [guard, body, attempts] {
                       if (guard) guard->publishAttachmentHistory(body, attempts - 1);
                   });
               });
}

void DesktopSessionSyncCoordinator::handleRemoteChunk(const QJsonObject& envelope) {
    const QString slot = envelope.value(QStringLiteral("from_slot")).toString();
    const QString login = envelope.value(QStringLiteral("from_login_session_id")).toString();
    const QString session = envelope.value(QStringLiteral("session_id")).toString();
    const QJsonObject remote = matchingRemote(slot, login, session);
    if (remote.isEmpty()) return;
    const QJsonObject chunk = envelope.value(QStringLiteral("payload")).toObject();
    const QString transferId = chunk.value(QStringLiteral("transfer_id")).toString();
    const int index = chunk.value(QStringLiteral("chunk_index")).toInt(-1);
    const int count = chunk.value(QStringLiteral("chunk_count")).toInt(-1);
    const QString digest = chunk.value(QStringLiteral("sha256")).toString();
    const QString encoded = chunk.value(QStringLiteral("data_base64")).toString();
    if (transferId.isEmpty() || count < 1 || count > 128 || index < 0 || index >= count || digest.size() != 64 ||
        encoded.size() > 32 * 1024)
        return;
    for (auto it = incoming_.begin(); it != incoming_.end();) {
        if (QDateTime::currentMSecsSinceEpoch() - it.value().started > 120'000)
            it = incoming_.erase(it);
        else
            ++it;
    }
    if (incoming_.size() >= 128 && !incoming_.contains(transferId)) return;
    Incoming transfer = incoming_.value(transferId);
    if (transfer.count == 0) {
        transfer = {slot,
                    login,
                    session,
                    envelope.value(QStringLiteral("kind")).toString(),
                    digest,
                    count,
                    QDateTime::currentMSecsSinceEpoch(),
                    {}};
    }
    if (transfer.ownerSlot != slot || transfer.ownerLogin != login || transfer.sessionId != session ||
        transfer.kind != envelope.value(QStringLiteral("kind")).toString() || transfer.digest != digest ||
        transfer.count != count)
        return;
    const QByteArray bytes = QByteArray::fromBase64(encoded.toLatin1());
    if (bytes.size() > 24 * 1024) return;
    transfer.chunks.insert(index, bytes);
    if (transfer.chunks.size() < count) {
        incoming_.insert(transferId, transfer);
        return;
    }
    incoming_.remove(transferId);
    QByteArray complete;
    for (int part = 0; part < count; ++part) {
        if (!transfer.chunks.contains(part)) return;
        complete.append(transfer.chunks.value(part));
        if (complete.size() > 3 * 1024 * 1024) return;
    }
    const QString actual = QString::fromLatin1(QCryptographicHash::hash(complete, QCryptographicHash::Sha256).toHex());
    if (actual != digest) return;
    const QJsonDocument document = QJsonDocument::fromJson(complete);
    if (!document.isObject()) return;
    deliverRemoteResult(remote,transfer.kind,document.object());
}

void DesktopSessionSyncCoordinator::deliverRemoteResult(const QJsonObject& remote, const QString& kind,
                                                        QJsonObject decoded) {
    if (decoded.value(QStringLiteral("type")).toString() == QStringLiteral("command_result")) {
        const QString commandId = decoded.value(QStringLiteral("command_id")).toString();
        // A delayed legacy event cannot settle a typed control operation.
        if (waitingReceipts_.value(commandId).contains("action") ||
            waitingReceipts_.value(decoded["request_id"].toString()).contains("action")) return;
        const QString fingerprint = fingerprintByCommandId_.take(commandId);
        if (!fingerprint.isEmpty()) retryIdByFingerprint_.remove(fingerprint);
        const QString request = inputRequestByCommandId_.take(commandId);
        if (!request.isEmpty()) decoded.insert(QStringLiteral("request_id"), request);
    }
    if (payloadHandler_) payloadHandler_(remote, kind, decoded);
}

void DesktopSessionSyncCoordinator::acknowledge(int id) {
    requester_(QStringLiteral("session-sync/ack"), "POST", {{QStringLiteral("ids"), QJsonArray{id}}},
               [](const QJsonObject&, const QString&) {});
}

void DesktopSessionSyncCoordinator::queuePayload(const QString& slot, const QString& login, const QString& sessionId,
                                                 const QString& kind, const QJsonObject& payload) {
    const QByteArray bytes = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    constexpr int chunkSize = 24 * 1024;
    const int count = qMax(1, (bytes.size() + chunkSize - 1) / chunkSize);
    if (count > 128) {
        if (kind != QStringLiteral("event"))
            queuePayload(slot, login, sessionId, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("payload_too_large")}});
        return;
    }
    const QString transferId = newId();
    const QString digest = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    for (int index = 0; index < count; ++index) {
        const QByteArray chunk = bytes.mid(index * chunkSize, chunkSize);
        outbound_.enqueue({slot,
                           login,
                           sessionId,
                           kind,
                           {{QStringLiteral("transfer_id"), transferId},
                            {QStringLiteral("chunk_index"), index},
                            {QStringLiteral("chunk_count"), count},
                            {QStringLiteral("sha256"), digest},
                            {QStringLiteral("data_base64"), QString::fromLatin1(chunk.toBase64())}},
                           transferId + QLatin1Char('_') + QString::number(index)});
    }
    flushOutbound();
}

void DesktopSessionSyncCoordinator::flushOutbound() {
    if (sending_ || outbound_.isEmpty()) return;
    sending_ = true;
    const Outgoing next = outbound_.head();
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_(QStringLiteral("session-sync/send"), "POST",
               {{QStringLiteral("to_slot"), next.recipientSlot},
                {QStringLiteral("to_login_session_id"), next.recipientLogin},
                {QStringLiteral("client_message_id"), next.id},
                {QStringLiteral("session_id"), next.sessionId},
                {QStringLiteral("kind"), next.kind},
                {QStringLiteral("payload"), next.payload}},
               [guard, next](const QJsonObject&, const QString& error) {
                   if (!guard) return;
                   guard->sending_ = false;
                   if (!guard->outbound_.isEmpty()) guard->outbound_.dequeue();
                   if (!error.isEmpty()) {
                       QQueue<Outgoing> remaining;
                       while (!guard->outbound_.isEmpty()) {
                           const Outgoing queued = guard->outbound_.dequeue();
                           if (queued.recipientSlot == next.recipientSlot &&
                               queued.recipientLogin == next.recipientLogin && queued.sessionId == next.sessionId)
                               continue;
                           remaining.enqueue(queued);
                       }
                       guard->outbound_ = std::move(remaining);
                   }
                   QTimer::singleShot(0, guard, [guard] {
                       if (guard) guard->flushOutbound();
                   });
               });
}

void DesktopSessionSyncCoordinator::scheduleSnapshot(const QString& sessionId, const QString& messageId) {
    if (sessionId.isEmpty()) return;
    AgentController* current = agentProvider_();
    if (!current) return;
    if (current != agent_) host();
    QString root = snapshotRootOwners_.value(sessionId);
    if (root.isEmpty()) {
        // AgentController 已把 Core 事件排到 Qt 宿主线程；在这里查归属，
        // 不在同步 Core publish 回调中查库。子任务问题必须发布到根会话房间。
        root = QString::fromStdString(maiQuestionRootSessionId(current->agent(), sessionId.toStdString()));
        if (root.isEmpty()) return;
        if (snapshotRootOwners_.size() >= 256) snapshotRootOwners_.clear();
        snapshotRootOwners_.insert(sessionId, root);
    }
    pendingSnapshotSessions_.insert(root);
    if (root == sessionId && !messageId.isEmpty()) pendingMessageUpdates_[root].insert(messageId);
    if (!snapshotTimer_.isActive()) snapshotTimer_.start();
}

void DesktopSessionSyncCoordinator::publishSnapshot(const QString& sessionId) {
    DesktopSessionSyncHost* current = host();
    if (!current || sessionId.isEmpty()) return;
    configureImagePublicationScope();
    QJsonObject page = current->historyPage(sessionId, {}, 20);
    if (!page.value(QStringLiteral("ok")).toBool()) return;
    QJsonArray messages = page.value(QStringLiteral("messages")).toArray();
    auto updates = pendingMessageUpdates_.value(sessionId).values();
    std::sort(updates.begin(), updates.end());
    // 根 messages 保持原游标语义；这里仅为 publish 合入已知事件 owner，接收端按 ID 更新。
    for (int index = 0; index < qMin(20, updates.size()); ++index) {
        const auto id = updates[index];
        pendingMessageUpdates_[sessionId].remove(id);
        // These IDs came from observed live events, never catalog or backfill.
        // The ordinary point read is already bounded to twenty messages. It
        // catches images appended after the completed tool part was announced,
        // while the next model response can still be running.
        current->enrollLiveImages(sessionId, id);
        const auto updated = current->messageUpdate(sessionId, id);
        if (updated.isEmpty()) continue;
        bool replaced = false;
        for (int item = 0; item < messages.size(); ++item)
            if (messages[item].toObject().value(QStringLiteral("id")).toString() == id) {
                messages[item] = updated;
                replaced = true;
                break;
            }
        if (!replaced) messages.append(updated);
    }
    if (pendingMessageUpdates_.value(sessionId).isEmpty())
        pendingMessageUpdates_.remove(sessionId);
    else
        scheduleSnapshot(sessionId);
    page.insert(QStringLiteral("messages"), messages);
    publishPage(sessionId, page);
}

void DesktopSessionSyncCoordinator::processBackfillPage() {
    if (backfillSessions_.isEmpty()) return;
    const QString sessionId = backfillSessions_.head();
    DesktopSessionSyncHost* current = host();
    if (!backfillBefore_.contains(sessionId)) {
        const QJsonObject latest = current ? current->historyPage(sessionId, {}, 20) : QJsonObject{};
        const QJsonArray recent = latest.value(QStringLiteral("messages")).toArray();
        if (!latest.value(QStringLiteral("ok")).toBool() || recent.size() < 20) {
            backfillSessions_.dequeue();
        } else {
            backfillBefore_.insert(sessionId, recent.last().toObject().value(QStringLiteral("id")).toString());
        }
        if (!backfillSessions_.isEmpty()) backfillTimer_.start(5000);
        return;
    }
    const QJsonObject page =
        current ? current->historyPage(sessionId, backfillBefore_.value(sessionId), 20) : QJsonObject{};
    const QJsonArray messages = page.value(QStringLiteral("messages")).toArray();
    if (!page.value(QStringLiteral("ok")).toBool() || messages.isEmpty()) {
        backfillSessions_.dequeue();
        backfillBefore_.remove(sessionId);
    } else {
        publishPage(sessionId, page);
        backfillBefore_.insert(sessionId, messages.last().toObject().value(QStringLiteral("id")).toString());
        if (messages.size() < 20) {
            backfillSessions_.dequeue();
            backfillBefore_.remove(sessionId);
        }
    }
    if (!backfillSessions_.isEmpty()) backfillTimer_.start(5000);
}

void DesktopSessionSyncCoordinator::publishPage(const QString& sessionId, const QJsonObject& page) {
    const QJsonArray messages = page.value(QStringLiteral("messages")).toArray();
    const auto state = roomState(page);
    if (pendingMessagePublishes_.value(sessionId) > 0 &&
        roomStateDigest(desiredPublishedStates_.value(sessionId)) != roomStateDigest(state))
        roomStateRestoresPending_.insert(sessionId);
    desiredPublishedStates_.insert(sessionId, state);
    QList<QJsonObject> changed;
    for (const QJsonValue& message : messages) {
        const QString id = message.toObject().value(QStringLiteral("id")).toString();
        if (id.isEmpty()) continue;
        const QString key = sessionId + QLatin1Char(':') + id;
        const QByteArray digest = QCryptographicHash::hash(
            QJsonDocument(message.toObject()).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        if (publishedMessageDigests_.value(key) == digest) continue;
        changed.append(message.toObject());
    }
    // 先登记整个批次，再发请求；测试/本地传输的同步回调也不能抢先补状态。
    if (!changed.isEmpty()) ++messagePublishRevisions_[sessionId];
    pendingMessagePublishes_[sessionId] += changed.size();
    const auto epoch = publishEpoch_;
    for (const auto& message : changed) {
        bool trimmed = false;
        const auto body = boundedRoomPublish(sessionId, QJsonArray{message}, state, trimmed);
        if (trimmed) roomStateRestoresPending_.insert(sessionId);
        if (QJsonDocument(body).toJson(QJsonDocument::Compact).size() > 95 * 1024) {
            --pendingMessagePublishes_[sessionId];
            initiallyPublishedSessions_.remove(sessionId);
            continue;
        }
        const QString key = sessionId + QLatin1Char(':') + message.value(QStringLiteral("id")).toString();
        const auto digest =
            QCryptographicHash::hash(QJsonDocument(message).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256);
        const auto actualStateDigest = roomStateDigest(body);
        publishedMessageDigests_.insert(key, digest);
        publishedStateDigests_.insert(sessionId, actualStateDigest);
        QPointer<DesktopSessionSyncCoordinator> guard(this);
        requester_(
            QStringLiteral("session-sync/publish"), "POST", body,
            [guard, key, digest, sessionId, actualStateDigest, epoch, message](const QJsonObject&, const QString& error) {
                if (!guard || guard->publishEpoch_ != epoch || !guard->desiredPublishedStates_.contains(sessionId))
                    return;
                if (!error.isEmpty()) {
                    if (guard->publishedMessageDigests_.value(key) == digest)
                        guard->publishedMessageDigests_.remove(key);
                    if (guard->publishedStateDigests_.value(sessionId) == actualStateDigest)
                        guard->publishedStateDigests_.remove(sessionId);
                    guard->initiallyPublishedSessions_.remove(sessionId);
                }
                if (error.isEmpty()) guard->startPublishedImageUploads(sessionId, message);
                guard->completePreparedImages(sessionId, message, error);
                if (!guard) return;
                // 失败也释放计数；旧 ACK 不写新的 digest，只在全批次结束后补最新状态。
                guard->pendingMessagePublishes_[sessionId] =
                    qMax(0, guard->pendingMessagePublishes_.value(sessionId) - 1);
                guard->restorePublishedRoomState(sessionId);
            });
    }
    restorePublishedRoomState(sessionId);
}

void DesktopSessionSyncCoordinator::configureImagePublicationScope() {
    if (!host_ || !attachmentAccessProvider_) return;
    const auto access = attachmentAccessProvider_();
    const auto room = localRoom(QString());
    host_->setImagePublicationScope(access.accountId, room.slot, room.login);
}

void DesktopSessionSyncCoordinator::cancelImageWork() {
    imageWorkTimer_.stop();
    for (const auto& upload : uploadingImages_) {
        upload->active->store(false);
        mai_cloud_drive_cancel_request(upload->cancel.get());
    }
    uploadingImages_.clear();
    preparingImages_.clear();
    preparingImageEnvelopeIds_.clear();
}

void DesktopSessionSyncCoordinator::startPrepareImageCommand(const QJsonObject& envelope, bool settledAcknowledged,
                                                             qint64 previousGeneration) {
    const int id = envelope.value(QStringLiteral("id")).toInt();
    if (preparingImageEnvelopeIds_.contains(id)) return;
    const auto payload = envelope.value(QStringLiteral("payload")).toObject();
    const QString session = envelope.value(QStringLiteral("session_id")).toString();
    const QString message = payload.value(QStringLiteral("messageId")).toString();
    const QString part = payload.value(QStringLiteral("partId")).toString();
    const QString request = payload.value(QStringLiteral("requestId")).toString();
    const auto rejected = [&](const QString& code, const QString& error) {
        respondToCommand(envelope, {{QStringLiteral("ok"), false},
                                    {QStringLiteral("requestId"), request},
                                    {QStringLiteral("messageId"), message},
                                    {QStringLiteral("partId"), part},
                                    {QStringLiteral("errorCode"), code},
                                    {QStringLiteral("error"), error}});
    };
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    const QSet<QString> fields{QStringLiteral("action"), QStringLiteral("requestId"), QStringLiteral("messageId"),
                               QStringLiteral("partId")};
    for (auto it = payload.begin(); it != payload.end(); ++it)
        if (!fields.contains(it.key()) || !it.value().isString()) {
            rejected(QStringLiteral("invalid_input"), QStringLiteral("图片请求字段无效"));
            return;
        }
    if (request.size() > 96 || !valid.match(request).hasMatch() || !valid.match(message).hasMatch() ||
        !valid.match(part).hasMatch()) {
        rejected(QStringLiteral("invalid_input"), QStringLiteral("图片请求身份无效"));
        return;
    }
    auto* current = host();
    configureImagePublicationScope();
    if (!current || !attachmentAccessProvider_ || localLoginSession_.isEmpty()) {
        rejected(QStringLiteral("image_scope_changed"), QStringLiteral("所属设备会话不可用"));
        return;
    }
    const auto account = attachmentAccessProvider_().accountId;
    const auto prepared =
        current->prepareImage(session, message, part, request, settledAcknowledged, previousGeneration);
    if (!prepared.ok()) {
        rejected(prepared.errorCode, prepared.error);
        return;
    }
    const auto room = localRoom(session);
    const auto key = account + QLatin1Char(':') + room.key() + QLatin1Char(':') + message + QLatin1Char(':') + part;
    if (preparingImageEnvelopeIds_.size() >= 256 || preparingImages_.value(key).size() >= 64) {
        rejected(QStringLiteral("image_busy"), QStringLiteral("图片请求正在处理中，请稍后重试"));
        return;
    }
    if (uploadingImages_.contains(key) && uploadingImages_.value(key)->generation != prepared.generation) {
        const auto old = uploadingImages_.take(key);
        old->active->store(false);
        mai_cloud_drive_cancel_request(old->cancel.get());
    }
    const bool alreadyWaiting =
        !preparingImages_.value(key).isEmpty() && preparingImages_.value(key).first().generation == prepared.generation;
    if (!alreadyWaiting && preparingImages_.contains(key)) {
        const auto old = preparingImages_.take(key);
        const QPointer<DesktopSessionSyncCoordinator> alive(this);
        for (const auto& command : old) {
            preparingImageEnvelopeIds_.remove(command.envelope.value(QStringLiteral("id")).toInt());
            QJsonObject result{{QStringLiteral("ok"), false},
                               {QStringLiteral("errorCode"), QStringLiteral("image_scope_changed")},
                               {QStringLiteral("error"), QStringLiteral("图片发布代次已变化")}};
            const auto p = command.envelope.value(QStringLiteral("payload")).toObject();
            for (const auto& field : {"requestId", "messageId", "partId"})
                result.insert(QLatin1String(field), p.value(QLatin1String(field)));
            respondToCommand(command.envelope, result);
            if (!alive) return;
        }
    }
    if (!prepared.canCommit || !prepared.canCommit()) {
        rejected(QStringLiteral("image_scope_changed"), QStringLiteral("图片所属会话已变化"));
        return;
    }
    ImageCommand command;
    command.envelope = envelope;
    command.account = account;
    command.login = room.login;
    command.message = message;
    command.part = part;
    command.epoch = publishEpoch_;
    command.generation = prepared.generation;
    command.canCommit = prepared.canCommit;
    command.requiresSettledAck = prepared.requiresSettledAck;
    preparingImages_[key].append(command);
    preparingImageEnvelopeIds_.insert(id);
    imageWorkTimer_.start();
    if (!alreadyWaiting) publishImageMessage(session, message);
}

void DesktopSessionSyncCoordinator::publishImageMessage(const QString& sessionId, const QString& messageId) {
    auto* current = host();
    if (!current) return;
    const auto exact = current->messageUpdate(sessionId, messageId);
    if (exact.isEmpty()) {
        checkImageWork();
        return;
    }
    auto page = current->historyPage(sessionId, {}, 1);  // One state row, never scan/enroll old image history.
    if (!page.value(QStringLiteral("ok")).toBool()) return;
    page.insert(QStringLiteral("messages"), QJsonArray{exact});
    publishedMessageDigests_.remove(sessionId + QLatin1Char(':') + messageId);
    publishPage(sessionId, page);
}

void DesktopSessionSyncCoordinator::completePreparedImages(const QString& sessionId, const QJsonObject& message,
                                                           const QString& publishError) {
    QList<QPair<QJsonObject, QJsonObject>> replies;
    QHash<QString, QList<ImageCommand>> continuations;
    for (const auto& key : preparingImages_.keys()) {
        auto pending = preparingImages_.take(key);
        QList<ImageCommand> retained;
        for (const auto& command : pending) {
            if (command.message != message.value(QStringLiteral("id")).toString() ||
                command.envelope.value(QStringLiteral("session_id")).toString() != sessionId) {
                retained.append(command);
                continue;
            }
            QJsonObject image;
            for (const auto& value : message.value(QStringLiteral("parts")).toArray())
                if (value.toObject().value(QStringLiteral("id")).toString() == command.part)
                    image = value.toObject().value(QStringLiteral("remoteImage")).toObject();
            if (image.isEmpty() || image.value(QStringLiteral("generation")).toInteger(0) != command.generation ||
                (publishError.isEmpty() &&
                 image.value(QStringLiteral("state")).toString() == QStringLiteral("pending"))) {
                retained.append(command);
                continue;
            }
            preparingImageEnvelopeIds_.remove(command.envelope.value(QStringLiteral("id")).toInt());
            if (command.epoch != publishEpoch_ || !attachmentAccessProvider_ ||
                attachmentAccessProvider_().accountId != command.account || localLoginSession_ != command.login)
                continue;
            const bool valid = command.canCommit && command.canCommit();
            if (valid && publishError.isEmpty() && command.requiresSettledAck &&
                image.value(QStringLiteral("state")).toString() == QStringLiteral("failed")) {
                continuations[key].append(command);
                continue;
            }
            const bool ready = valid && publishError.isEmpty() &&
                               image.value(QStringLiteral("state")).toString() == QStringLiteral("ready");
            QJsonObject result{{QStringLiteral("ok"), ready}};
            const auto payload = command.envelope.value(QStringLiteral("payload")).toObject();
            for (const auto& field : {"requestId", "messageId", "partId"})
                result.insert(QLatin1String(field), payload.value(QLatin1String(field)));
            if (ready)
                result.insert(QStringLiteral("remoteImage"), image);
            else {
                result.insert(QStringLiteral("errorCode"), !valid ? QStringLiteral("image_scope_changed")
                                                           : !publishError.isEmpty()
                                                               ? QStringLiteral("image_publish_failed")
                                                               : QStringLiteral("image_upload_failed"));
                result.insert(QStringLiteral("error"), !valid ? QStringLiteral("图片所属会话已变化")
                                                              : QStringLiteral("图片未能重新发布，请重试"));
            }
            replies.append(qMakePair(command.envelope, result));
        }
        if (!retained.isEmpty()) preparingImages_.insert(key, retained);
    }
    const QPointer<DesktopSessionSyncCoordinator> alive(this);
    for (const auto& reply : replies) {
        respondToCommand(reply.first, reply.second);
        if (!alive) return;
    }
    for (const auto& group : continuations) {
        bool first = true;
        for (const auto& command : group) {
            startPrepareImageCommand(command.envelope, first, first ? command.generation : -1);
            first = false;
            if (!alive) return;
        }
    }
}

void DesktopSessionSyncCoordinator::checkImageWork() {
    for (const auto& upload : uploadingImages_)
        if (!upload->canCommit()) {
            upload->active->store(false);
            mai_cloud_drive_cancel_request(upload->cancel.get());
        }
    QList<QPair<QJsonObject, QJsonObject>> replies;
    for (const auto& key : preparingImages_.keys()) {
        const auto pending = preparingImages_.take(key);
        QList<ImageCommand> retained;
        for (const auto& command : pending) {
            const bool scope = command.epoch == publishEpoch_ && attachmentAccessProvider_ &&
                               attachmentAccessProvider_().accountId == command.account &&
                               localLoginSession_ == command.login;
            if (scope && command.canCommit && command.canCommit() && !command.deadline.hasExpired()) {
                retained.append(command);
                continue;
            }
            preparingImageEnvelopeIds_.remove(command.envelope.value(QStringLiteral("id")).toInt());
            if (!scope) continue;
            QJsonObject result{
                {QStringLiteral("ok"), false},
                {QStringLiteral("errorCode"), command.deadline.hasExpired() ? QStringLiteral("image_publish_failed")
                                                                            : QStringLiteral("image_scope_changed")},
                {QStringLiteral("error"), QStringLiteral("图片所属会话已变化或请求超时，请重试")}};
            const auto payload = command.envelope.value(QStringLiteral("payload")).toObject();
            for (const auto& field : {"requestId", "messageId", "partId"})
                result.insert(QLatin1String(field), payload.value(QLatin1String(field)));
            replies.append(qMakePair(command.envelope, result));
        }
        if (!retained.isEmpty()) preparingImages_.insert(key, retained);
    }
    if (uploadingImages_.isEmpty() && preparingImages_.isEmpty()) imageWorkTimer_.stop();
    const QPointer<DesktopSessionSyncCoordinator> alive(this);
    for (const auto& reply : replies) {
        respondToCommand(reply.first, reply.second);
        if (!alive) return;
    }
}

void DesktopSessionSyncCoordinator::startPublishedImageUploads(const QString& sessionId,
                                                              const QJsonObject& message) {
    if (!host_ || !attachmentAccessProvider_) return;
    const auto access = attachmentAccessProvider_();
    if (access.accountId.isEmpty()) return;
    const auto room = localRoom(sessionId);
    const auto messageId = message.value(QStringLiteral("id")).toString();
    for (const auto& value : message.value(QStringLiteral("parts")).toArray()) {
        const auto part = value.toObject();
        if (part.value(QStringLiteral("kind")).toString() != QStringLiteral("image") ||
            part.value(QStringLiteral("remoteImage")).toObject().value(QStringLiteral("state")).toString() !=
                QStringLiteral("pending")) continue;
        const auto partId = part.value(QStringLiteral("id")).toString();
        const auto current = DesktopSessionAttachments::imagePublication(access.accountId, room, messageId, partId);
        if (current.value(QStringLiteral("state")).toString() != QStringLiteral("pending")) continue;
        const auto key = access.accountId + QLatin1Char(':') + room.key() + QLatin1Char(':') + messageId +
                         QLatin1Char(':') + partId;
        const qint64 generation = current.value(QStringLiteral("generation")).toInteger(0);
        if (generation !=
            part.value(QStringLiteral("remoteImage")).toObject().value(QStringLiteral("generation")).toInteger(0))
            continue;
        if (uploadingImages_.contains(key)) continue;
        auto upload = std::make_shared<ImageUpload>();
        upload->generation = generation;
        upload->cancel =
            std::shared_ptr<MaiCloudDriveCancel>(mai_cloud_drive_cancel_create(), mai_cloud_drive_cancel_destroy);
        upload->active = std::make_shared<std::atomic<bool>>(true);
        const auto sourceLease = host_->imagePreparationGuard(sessionId, messageId, partId);
        upload->canCommit = [active = upload->active, sourceLease] { return active->load() && sourceLease(); };
        uploadingImages_.insert(key, upload);
        imageWorkTimer_.start();
        const auto source = host_->imageSource(sessionId, messageId, partId);
        const auto epoch = publishEpoch_;
        auto* watcher = new QFutureWatcher<DesktopSessionAttachmentResult>(this);
        connect(
            watcher, &QFutureWatcher<DesktopSessionAttachmentResult>::finished, this,
            [this, watcher, key, access, sessionId, messageId, epoch, upload] {
                const auto result = watcher->result();
                watcher->deleteLater();
                if (uploadingImages_.value(key) == upload) uploadingImages_.remove(key);
                if (epoch != publishEpoch_ || !attachmentAccessProvider_ ||
                    attachmentAccessProvider_().accountId != access.accountId)
                    return;
                if (!upload->canCommit()) {
                    checkImageWork();
                    if (preparingImages_.contains(key)) publishImageMessage(sessionId, messageId);
                    return;
                }
                // Receipt persistence precedes notification. Later text only
                // republishes that fixed receipt, including after a restart.
                if (result.errorCode == QStringLiteral("image_scope_changed")) {
                    checkImageWork();
                    return;
                }
                publishImageMessage(sessionId, messageId);
            });
        watcher->setFuture(QtConcurrent::run([access, room, messageId, partId, source, upload] {
            return DesktopSessionAttachments::uploadTemporaryImage(
                access, room, messageId, partId, source, upload->generation, upload->cancel.get(), upload->canCommit);
        }));
    }
}

void DesktopSessionSyncCoordinator::restorePublishedRoomState(const QString& sessionId) {
    if (!desiredPublishedStates_.contains(sessionId) || pendingMessagePublishes_.value(sessionId) > 0 ||
        roomStateRestoresInFlight_.contains(sessionId))
        return;
    const auto state = desiredPublishedStates_.value(sessionId);
    const auto desiredDigest = roomStateDigest(state);
    if (!roomStateRestoresPending_.contains(sessionId) && publishedStateDigests_.value(sessionId) == desiredDigest)
        return;
    bool trimmed = false;
    const auto body = boundedRoomPublish(sessionId, QJsonArray{}, state, trimmed);
    if (QJsonDocument(body).toJson(QJsonDocument::Compact).size() > 95 * 1024) return;
    const auto actualDigest = roomStateDigest(body);
    const auto revision = messagePublishRevisions_.value(sessionId);
    const auto epoch = publishEpoch_;
    roomStateRestoresPending_.remove(sessionId);
    roomStateRestoresInFlight_.insert(sessionId);
    publishedStateDigests_.insert(sessionId, actualDigest);
    QPointer<DesktopSessionSyncCoordinator> guard(this);
    requester_(
        QStringLiteral("session-sync/publish"), "POST", body,
        [guard, sessionId, actualDigest, desiredDigest, revision, epoch](const QJsonObject&, const QString& error) {
            if (!guard || guard->publishEpoch_ != epoch || !guard->desiredPublishedStates_.contains(sessionId)) return;
            guard->roomStateRestoresInFlight_.remove(sessionId);
            if (!error.isEmpty()) {
                if (guard->publishedStateDigests_.value(sessionId) == actualDigest)
                    guard->publishedStateDigests_.remove(sessionId);
                guard->roomStateRestoresPending_.insert(sessionId);
                guard->initiallyPublishedSessions_.remove(sessionId);
                return;  // 网络失败留给下一次真实快照重试，不在回调中无限重发。
            }
            if (guard->messagePublishRevisions_.value(sessionId) != revision ||
                roomStateDigest(guard->desiredPublishedStates_.value(sessionId)) != desiredDigest) {
                guard->roomStateRestoresPending_.insert(sessionId);
                guard->restorePublishedRoomState(sessionId);
            }
        });
}
