// 文件作用：桌面端跨设备 Session 的本机读取与操作入口；网络投递由外层负责。
#include "agent/DesktopSessionSyncHost.h"
#include "agent/DesktopSessionMessage.h"
#include "MaiAgentConversationProjection.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <variant>

#include "MaiTime.h"
#include "MaiQuestionTranscript.h"
#include "MaiSessionRecordCodec.h"
#include "MaiCloudModelCatalog.h"
#include "MaiToolDetail.h"
#include "MaiSessionTaskManagement.h"
#include "MaiFilePath.h"
#include "MaiFileSystem.h"
#include "MaiPathGuard.h"
#include "MaiCloudDriveClient.h"
#include "MaiAgentSendMediaTool.h"
#include "MaiIMHistoryFormat.h"
#include "agent/AgentController.h"
#include "agent/DesktopSessionAttachments.h"

namespace {

QString text(const std::string& value) {
    return QString::fromUtf8(value.data(), int(value.size()));
}

QJsonObject failure(const QString& message) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
}

QJsonObject questionFailure(const QString& message, const QString& code) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}, {QStringLiteral("errorCode"), code}};
}

QString curlFailureSummary(const std::string& error) {
    // curl 原始日志最多 16 KiB；JSON 控制字符转义最多放大六倍，另留固定信封空间。
    // 超限时整条拒绝，不能截断 JSON 后再猜错误码；原始日志始终不进入远端快照。
    constexpr std::size_t kMaximumCurlFailureJsonBytes = 16 * 1024 * 6 + 256;
    if (error.size() > kMaximumCurlFailureJsonBytes) return {};
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(QByteArray::fromStdString(error), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) return {};
    const QJsonValue status = document.object().value(QStringLiteral("exit_status"));
    if (!status.isDouble()) return {};
    const double numeric = status.toDouble();
    if (!std::isfinite(numeric) || numeric < 1 || numeric > 255) return {};
    const int code = static_cast<int>(numeric);
    if (double(code) != numeric) return {};

    // 只按可信的整数退出码选择静态文案，不拼接 URL、请求头、响应或 stderr。
    QString reason;
    switch (code) {
        case 6: reason = QStringLiteral("无法解析主机名"); break;
        case 7: reason = QStringLiteral("无法连接服务器"); break;
        case 28: reason = QStringLiteral("请求超时"); break;
        case 60: reason = QStringLiteral("证书验证失败"); break;
        case 77: reason = QStringLiteral("无法加载 CA 证书"); break;
        default: return QStringLiteral("curl 执行失败（错误码 %1）").arg(code);
    }
    return QStringLiteral("curl 失败（错误码 %1）：%2").arg(code).arg(reason);
}

// The owner transport may add authorized lazy-read metadata to public
// parts. Reasoning is a content-free legacy marker, never a continuation.
QJsonObject ownerPart(const MaiMessagePart& part, QJsonObject value) {
    if (value.isEmpty()) {
        value = {{"id",text(part.id)},{"created",double(part.created)}};
    }
    if (std::holds_alternative<MaiReasoningPart>(part.body)) {
        value.insert(QStringLiteral("kind"), QStringLiteral("reasoning"));
    } else if (const auto* body = std::get_if<MaiToolPart>(&part.body)) {
        if (body->tool != "question") {
            // Only a revision is broadcast. Large or sensitive stored fields
            // are read explicitly for this owner/message/part when expanded.
            const auto revision = maiToolDetailRevision(*body);
            // It is optional metadata, not the stable part identity. Omit an
            // abnormal model-provided ID rather than truncate it or block the
            // whole room message; the revision still covers its full bytes.
            if (body->callId.size() <= 128) value.insert(QStringLiteral("callId"), text(body->callId));
            value.insert(QStringLiteral("detailRevision"), text(revision));
            value.insert(QStringLiteral("detailsAvailable"), !revision.empty());
        }
        if (body->tool == "question") {
            // 只发送模型明确问用户的话与用户的答案；其它工具仍不外传参数和输出。
            value.insert(QStringLiteral("input"), text(body->input));
            value.insert(QStringLiteral("output"), text(body->output));
            value.insert(QStringLiteral("error"), text(body->error));
        } else if (body->tool == "curl" && body->state == MaiToolState::Error) {
            // 普通工具仍仅发布状态；curl 失败只补静态分类，手机无需读取所属设备日志。
            const QString summary = curlFailureSummary(body->error);
            if (!summary.isEmpty()) value.insert(QStringLiteral("error"), summary);
        }
    } else if (const auto* body = std::get_if<MaiImagePart>(&part.body)) {
        value.insert(QStringLiteral("mimeType"), text(body->mimeType));
        value.insert(QStringLiteral("filename"), QFileInfo(text(body->path)).fileName());
    } else if (const auto* body = std::get_if<MaiVideoPart>(&part.body)) {
        value.insert(QStringLiteral("mimeType"), text(body->mimeType));
        value.insert(QStringLiteral("filename"), QFileInfo(text(body->path)).fileName());
    } else if (const auto* body = std::get_if<MaiQuotePart>(&part.body)) {
        value.insert(QStringLiteral("kind"), QStringLiteral("quote"));
        value.insert(QStringLiteral("messageId"), text(body->messageId));
        value.insert(QStringLiteral("preview"), text(body->preview));
    }
    return value;
}

QJsonObject historyDisplayJson(const MaiIMHistoryDisplay& display) {
    QJsonObject value{{QStringLiteral("state"), display.state == MaiIMHistoryDisplayState::Available
                                                     ? QStringLiteral("available") : QStringLiteral("unavailable")},
                      {QStringLiteral("readOnly"), true}};
    if (display.state != MaiIMHistoryDisplayState::Available) return value;
    const auto& record = display.record;
    const QString direction = record.direction == MaiIMHistoryDirection::Incoming ? QStringLiteral("incoming")
                              : record.direction == MaiIMHistoryDirection::Outgoing ? QStringLiteral("outgoing")
                                                                                  : QStringLiteral("unknown");
    value.insert(QStringLiteral("direction"), direction);
    value.insert(QStringLiteral("kind"), text(record.kind));
    value.insert(QStringLiteral("captionAbove"), record.captionAbove);
    if (record.quote)
        value.insert(QStringLiteral("quote"), QJsonObject{{QStringLiteral("digest"), text(record.quote->digest)},
                                                         {QStringLiteral("kind"), text(record.quote->kind)}});
    QJsonArray media;
    for (const auto& item : record.media) {
        media.append(QJsonObject{{QStringLiteral("kind"), text(item.kind)},
                                 {QStringLiteral("name"), text(item.name)},
                                 {QStringLiteral("mimeType"), text(item.mimeType)},
                                 {QStringLiteral("sizeBytes"), QString::number(item.sizeBytes)},
                                 {QStringLiteral("durationMillis"), QString::number(item.durationMillis)},
                                 {QStringLiteral("width"), static_cast<double>(item.width)},
                                 {QStringLiteral("height"), static_cast<double>(item.height)},
                                 {QStringLiteral("referenceMetadataPresent"), item.referenceMetadataPresent},
                                 {QStringLiteral("metadataUnavailable"), item.metadataUnavailable}});
    }
    value.insert(QStringLiteral("media"), media);
    return value;
}

QJsonObject serializeMessage(const MaiMessage& message, bool busy, const std::string& sessionId) {
    QJsonArray parts;
    const auto history = maiProjectIMHistoryForDisplay(message);
    if (history.state == MaiIMHistoryDisplayState::NotImported) {
        auto snapshot = maiProjectAgentConversationMessage(message);
        // Quote location belongs to the original ordered owner parts. Old
        // mobile viewers read it there instead of the public quote field.
        snapshot.quote.reset();
        const bool active = busy && message.isInProgress();
        auto row = desktopSessionMessage(text(sessionId), std::move(snapshot), active);
        QHash<QString, QJsonObject> byId;
        // Reading a missing key with non-const operator[] inserts it and
        // would turn a draft-only snapshot into an anonymous parts-only row.
        for (const auto& value : row.value("parts").toArray()) {
            const auto part = value.toObject();
            byId.insert(part["id"].toString(), part);
        }
        for (const auto& part : message.parts) {
            if (part.modelDraft) continue;
            const auto* reasoning = std::get_if<MaiReasoningPart>(&part.body);
            // 空文本续接载体只留在模型 owner 的存储中，不生成远端空思考卡。
            if (reasoning && reasoning->continuation && reasoning->text.empty()) continue;
            const auto base = byId.value(text(part.id));
            if (base.isEmpty() && !reasoning && !std::holds_alternative<MaiQuotePart>(part.body))
                return failure("invalid_session_message");
            parts.append(ownerPart(part, base));
        }
        if (!row.isEmpty()) {
            row["parts"] = parts;
            return row;
        }
    } else {
        // These snapshots feed UI only, never MaiContextBuilder. Collapse even
        // malformed imported parts so no old path/tool payload survives failure.
        // A missing-part corruption uses the message ID as a display anchor only.
        const QString partId = text(message.parts.empty() ? message.id : message.parts.front().id);
        parts.append(QJsonObject{{QStringLiteral("id"), partId}, {QStringLiteral("kind"), QStringLiteral("text")},
                                 {QStringLiteral("text"), history.state == MaiIMHistoryDisplayState::Available
                                                              ? text(history.record.text)
                                                              : QStringLiteral("Historical message unavailable")},
                                 {QStringLiteral("created"), double(message.created)}});
    }
    QJsonObject value{{QStringLiteral("id"), text(message.id)},
                      {QStringLiteral("sessionId"), text(sessionId)},
                      {QStringLiteral("role"), QString::fromLatin1(maiRoleToString(message.role))},
                      {QStringLiteral("created"), double(message.created)},
                      {QStringLiteral("completed"), double(message.completed)},
                      {QStringLiteral("active"), history.state == MaiIMHistoryDisplayState::NotImported &&
                                                     busy && message.isInProgress()},
                      {QStringLiteral("parts"), parts}};
    // Remote presentation uses the owner turn to disambiguate late activity.
    if (!message.turnId.empty()) value.insert(QStringLiteral("turnId"), text(message.turnId));
    if (history.state != MaiIMHistoryDisplayState::NotImported)
        value.insert(QStringLiteral("historyDisplay"), historyDisplayJson(history));
    return value;
}

}  // namespace

struct DesktopSessionSyncHost::Runtime {
    // Match the core's millisecond truncation exactly. Mixing in the Qt
    // wall clock can place a freshly submitted image 1 ms before this gate.
    const MaiMillis liveImagesSince = MaiTime::getCurrentTime();
    QHash<QString, QHash<QString, QSet<QString>>> pendingLiveImages;
    QPointer<AgentController> subscribedController;
    std::atomic<std::uint64_t> questionRevision{1};
    MaiEventBus::Token eventToken = 0;
    std::mutex cacheMutex;
    std::uint64_t cachedRevision = 0;
    std::unordered_map<std::string, std::vector<MaiQuestionTranscriptMessage>> childQuestionCache;
    std::atomic<bool> imageAlive{true};
    std::atomic<std::uint64_t> imageScopeRevision{1};
    std::mutex imageMutex;
    std::unordered_map<std::string, std::uint64_t> imageRevisions;
};

DesktopSessionSyncHost::DesktopSessionSyncHost(AgentController& controller)
    : controller_(controller), runtime_(std::make_shared<Runtime>()) {
    runtime_->subscribedController = &controller;
    const auto state = runtime_;
    runtime_->eventToken = controller_.agent().eventBus().subscribe([state](const MaiEvent& event) {
        // 正文每字 delta 不能反复读后代 SQLite 历史。其它持久化结构/提问/终态变化
        // 仅增加 revision，实际查询留在 historyPage 的宿主线程中完成。
        if (event.type != MaiEventType::MessagePartDelta && event.type != MaiEventType::SessionStatus)
            state->questionRevision.fetch_add(1, std::memory_order_relaxed);
        std::string key;
        if ((event.type == MaiEventType::SessionUpdated && (event.field == "workspace" || event.field == "clear")) ||
            event.type == MaiEventType::SessionDeleted || event.type == MaiEventType::ContextImported)
            key = event.sessionId;
        else if (event.type == MaiEventType::MessageRemoved)
            key = event.sessionId + '\0' + event.messageId;
        else if (event.type == MaiEventType::MessagePartUpdated || event.type == MaiEventType::MessagePartRemoved)
            key = event.sessionId + '\0' + event.messageId + '\0' + event.partId;
        if (!key.empty()) {
            std::lock_guard<std::mutex> lock(state->imageMutex);
            const auto watched = state->imageRevisions.find(key);
            if (watched != state->imageRevisions.end()) ++watched->second;
        }
    });
}

DesktopSessionSyncHost::~DesktopSessionSyncHost() {
    runtime_->imageAlive = false;
    if (runtime_->subscribedController)
        runtime_->subscribedController->agent().eventBus().unsubscribe(runtime_->eventToken);
}

void DesktopSessionSyncHost::setDefaultWorkspaceDirectory(const QString& directory) {
    defaultWorkspaceDirectory_ = directory;
}

void DesktopSessionSyncHost::setImagePublicationScope(const QString& account, const QString& slot,
                                                     const QString& login) {
    if (imageAccount_ != account || imageSlot_ != slot || imageLogin_ != login) ++runtime_->imageScopeRevision;
    imageAccount_ = account; imageSlot_ = slot; imageLogin_ = login;
    if (account.isEmpty() || slot.isEmpty() || login.isEmpty()) return;
    const auto pending = runtime_->pendingLiveImages;
    runtime_->pendingLiveImages.clear();
    for (auto session = pending.cbegin(); session != pending.cend(); ++session)
        for (auto message = session->cbegin(); message != session->cend(); ++message)
            for (const auto& part : *message) enrollLiveImages(session.key(), message.key(), part);
}

void DesktopSessionSyncHost::enrollLiveImages(const QString& sessionId, const QString& messageId,
                                            const QString& partId) {
    MaiSession session;
    MaiMessage message;
    if (!controller_.agent().getSession(sessionId.toStdString(), session) || !session.isRoot() ||
        !controller_.agent().getMessage(sessionId.toStdString(), messageId.toStdString(), message) ||
        (message.role != MaiRole::User && message.role != MaiRole::Assistant)) return;
    for (const auto& part : message.parts) {
        if ((!partId.isEmpty() && text(part.id) != partId) || part.created < runtime_->liveImagesSince ||
            !std::holds_alternative<MaiImagePart>(part.body)) continue;
        if (imageAccount_.isEmpty() || imageLogin_.isEmpty()) {
            // An image can arrive while the first presence ACK is in flight.
            // Retain only these observed live IDs, never scan history later.
            runtime_->pendingLiveImages[sessionId][messageId].insert(text(part.id));
            continue;
        }
        DesktopSessionAttachments::enrollTemporaryImage(imageAccount_,
            {imageSlot_, imageLogin_, sessionId}, messageId, text(part.id));
    }
}

QString DesktopSessionSyncHost::imageSource(const QString& sessionId, const QString& messageId,
                                           const QString& partId) const {
    MaiSession session;
    MaiMessage message;
    if (!controller_.agent().getSession(sessionId.toUtf8().toStdString(), session) || !session.isRoot() ||
        session.directory.empty() ||
        !controller_.agent().getMessage(session.id, messageId.toUtf8().toStdString(), message) ||
        (message.role != MaiRole::User && message.role != MaiRole::Assistant))
        return {};
    for (const auto& part : message.parts)
        if (text(part.id) == partId)
            if (const auto* image = std::get_if<MaiImagePart>(&part.body)) {
                const auto original = MaiFilePath::fromUtf8(image->path);
                // The stored Core image part is the authority, including owned
                // ComposerMedia and absolute images from an earlier workspace.
                // Only relative parts use the current workspace boundary.
                const auto resolved =
                    original.isAbsolute()
                        ? MaiFileSystem::resolve(original)
                        : MaiFilePath::fromUtf8(maiResolvePathWithinRoot(session.directory, image->path));
                const auto path = resolved.toUtf8();
                MaiRegularFileInfo info;
                if (path.empty() || !MaiFileSystem::regularFileInfo(MaiFilePath::fromUtf8(path), info)) return {};
                MaiCloudDriveMediaInfo media{};
                const auto name = MaiFilePath::fromUtf8(path).baseName().toUtf8();
                if (!mai_session_attachment_media_info(name.c_str(), &media) ||
                    QByteArray(media.media_type_utf8) != "image" || !info.bytes || info.bytes > media.max_size_bytes)
                    return {};
                MaiToolContext context;
                context.root = resolved.dirName().toUtf8();
                if (!maiPrepareAgentMedia(name, "image", context)) return {};
                QFile readable(text(path));
                if (!readable.open(QIODevice::ReadOnly)) return {};
                return text(path);
            }
    return {};
}

std::function<bool()> DesktopSessionSyncHost::imagePreparationGuard(const QString& sessionId, const QString& messageId,
                                                                    const QString& partId) const {
    const auto state = runtime_;
    const auto session = sessionId.toUtf8().toStdString(), message = messageId.toUtf8().toStdString(),
               part = partId.toUtf8().toStdString();
    const std::vector<std::string> keys{session, session + '\0' + message, session + '\0' + message + '\0' + part};
    const auto scope = state->imageScopeRevision.load();
    std::vector<std::uint64_t> revisions;
    {
        std::lock_guard<std::mutex> lock(state->imageMutex);
        for (const auto& key : keys) revisions.push_back(state->imageRevisions[key]);
    }
    return [state, keys, revisions, scope] {
        if (!state->imageAlive.load() || state->imageScopeRevision.load() != scope) return false;
        std::lock_guard<std::mutex> lock(state->imageMutex);
        for (std::size_t i = 0; i < keys.size(); ++i)
            if (state->imageRevisions[keys[i]] != revisions[i]) return false;
        return true;
    };
}

DesktopSessionAttachmentResult DesktopSessionSyncHost::prepareImage(const QString& sessionId, const QString& messageId,
                                                                    const QString& partId, const QString& requestId,
                                                                    bool settledAcknowledged,
                                                                    qint64 expectedGeneration) {
    DesktopSessionAttachmentResult result;
    static const QRegularExpression valid(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    if (requestId.size() > 96 || !valid.match(requestId).hasMatch() || !valid.match(messageId).hasMatch() ||
        !valid.match(partId).hasMatch()) {
        result.errorCode = QStringLiteral("invalid_input");
        result.error = QStringLiteral("图片请求身份无效");
        return result;
    }
    result.canCommit = imagePreparationGuard(sessionId, messageId, partId);
    if (imageAccount_.isEmpty() || imageLogin_.isEmpty()) {
        result.errorCode = QStringLiteral("image_scope_changed");
        result.error = QStringLiteral("所属设备会话尚未就绪");
        return result;
    }
    const auto source = imageSource(sessionId, messageId, partId);
    if (source.isEmpty()) {
        result.errorCode = QStringLiteral("image_source_unavailable");
        result.error = QStringLiteral("原图片文件不存在或当前会话无法读取");
        return result;
    }
    if (!result.canCommit()) {
        result.errorCode = QStringLiteral("image_scope_changed");
        result.error = QStringLiteral("图片所属会话已变化");
        return result;
    }
    const auto guard = result.canCommit;
    result =
        DesktopSessionAttachments::prepareTemporaryImage(imageAccount_, {imageSlot_, imageLogin_, sessionId}, messageId,
                                                         partId, requestId, settledAcknowledged, expectedGeneration);
    result.path = source;
    result.canCommit = guard;
    if (!guard()) {
        result.errorCode = QStringLiteral("image_scope_changed");
        result.error = QStringLiteral("图片所属会话已变化");
    }
    return result;
}

QJsonObject DesktopSessionSyncHost::decorateImages(QJsonObject message, const QString& sessionId) const {
    if (imageAccount_.isEmpty()) return message;
    auto parts = message.value(QStringLiteral("parts")).toArray();
    const auto messageId = message.value(QStringLiteral("id")).toString();
    for (int index = 0; index < parts.size(); ++index) {
        auto part = parts[index].toObject();
        if (part.value(QStringLiteral("kind")).toString() != QStringLiteral("image")) continue;
        const auto image = DesktopSessionAttachments::imagePublication(imageAccount_,
            {imageSlot_, imageLogin_, sessionId}, messageId, part.value(QStringLiteral("id")).toString());
        if (!image.isEmpty()) part.insert(QStringLiteral("remoteImage"), image);
        parts[index] = part;
    }
    message.insert(QStringLiteral("parts"), parts);
    return message;
}

QString DesktopSessionSyncHost::contextUsage(const QString& sessionId) const {
    const auto usage = controller_.agent().getModelContextUsage(sessionId.toStdString());
    if (!usage) return {};
    const auto encoded = MaiSessionRecordCodec::encodeContextUsage(usage.value());
    // This is internal usage metadata, never provider payload or credentials.
    // Keep the integer-preserving codec opaque to QJson's numeric conversion.
    if (!encoded || encoded.value().size() > 16 * 1024) return {};
    return text(encoded.value());
}

QJsonArray DesktopSessionSyncHost::rootSessions() const {
    QJsonArray result;
    for (const MaiSession& session : controller_.agent().listSessions()) {
        if (!session.isRoot()) continue;
        const auto displayTitle = controller_.sessionDisplayTitle(session);
        result.append(QJsonObject{{QStringLiteral("id"), text(session.id)},
                                  {QStringLiteral("title"), displayTitle},
                                  {QStringLiteral("updated_at"), double(session.updated)},
                                  {QStringLiteral("turnId"), text(controller_.agent().activeTurnId(session.id))},
                                  {QStringLiteral("busy"), controller_.agent().isBusy(session.id)}});
    }
    return result;
}

QJsonObject DesktopSessionSyncHost::historyMessage(const QString& sessionId, const QString& messageId) const {
    MaiSession session;
    MaiMessage message;
    if (!controller_.agent().getSession(sessionId.toStdString(), session) || !session.isRoot() ||
        !controller_.agent().getMessage(sessionId.toStdString(), messageId.toStdString(), message))
        return {};
    return decorateImages(serializeMessage(message, controller_.agent().isBusy(sessionId.toStdString()),
                                          sessionId.toStdString()), sessionId);
}

QJsonObject DesktopSessionSyncHost::historyPage(const QString& sessionId, const QString& beforeId, int limit) const {
    MaiSession session;
    if (limit < 1 || limit > 20 || !controller_.agent().getSession(sessionId.toStdString(), session) ||
        !session.isRoot())
        return failure(QStringLiteral("会话不存在或页大小无效"));
    QJsonArray messages;
    const auto page =
        controller_.agent().listMessagesPage(sessionId.toStdString(), beforeId.toStdString(), size_t(limit));
    for (const MaiMessage& message : page)
        messages.append(decorateImages(serializeMessage(message, controller_.agent().isBusy(session.id), session.id), sessionId));
    QJsonArray permissions;
    for (const MaiPermissionRequest& request : controller_.agent().listPendingPermissions()) {
        if (request.sessionId != session.id) continue;
        permissions.append(QJsonObject{{QStringLiteral("id"), text(request.id)},
                                       {QStringLiteral("tool"), text(request.toolName)},
                                       {QStringLiteral("input"), text(request.arguments)},
                                       {QStringLiteral("allowForSession"), request.allowForSession},
                                       {QStringLiteral("rememberOnApproval"), request.rememberOnApproval},
                                       {QStringLiteral("fileCount"), int(request.approvalKeys.size())}});
    }
    QJsonArray questions;
    // 待回答状态每次权威读取，尤其不能在答案已受理但 worker 尚未广播时复用旧 ID。
    auto transcript = captureMaiQuestionTranscript(controller_.agent(), session.id, false);
    const auto revision = runtime_->questionRevision.load(std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(runtime_->cacheMutex);
        if (runtime_->cachedRevision != revision) {
            runtime_->childQuestionCache.clear();
            runtime_->cachedRevision = revision;
        }
        const auto found = runtime_->childQuestionCache.find(session.id);
        if (found != runtime_->childQuestionCache.end()) {
            transcript.childMessages = found->second;
        } else {
            transcript.childMessages = captureMaiQuestionTranscript(controller_.agent(), session.id).childMessages;
            // 热窗口与桌面会话复用相同，避免远端交替查询让历史投影无界驻留。
            if (runtime_->childQuestionCache.size() >= 3) runtime_->childQuestionCache.clear();
            runtime_->childQuestionCache.emplace(session.id, transcript.childMessages);
        }
    }
    for (const MaiQuestionRequest& request : transcript.pending) {
        QJsonArray options;
        for (const std::string& option : request.options) options.append(text(option));
        questions.append(QJsonObject{{QStringLiteral("id"), text(request.id)},
                                     {QStringLiteral("sessionId"), text(request.sessionId)},
                                     {QStringLiteral("messageId"), text(request.messageId)},
                                     {QStringLiteral("partId"), text(request.partId)},
                                     {QStringLiteral("asked"), double(request.asked)},
                                     {QStringLiteral("question"), text(request.question)},
                                     {QStringLiteral("options"), options}});
    }
    // 单独传子任务问答投影，messages 的页大小、before 游标仍只属于根会话。
    QJsonArray questionMessages;
    for (const auto& projected : transcript.childMessages) {
        QJsonObject message = serializeMessage(projected.message, controller_.agent().isBusy(projected.ownerSessionId),
                                               projected.ownerSessionId);
        message.insert(QStringLiteral("questionProjection"), true);
        questionMessages.append(message);
    }
    QSet<QString> pendingMessages;
    for (const auto& question : transcript.pending) pendingMessages.insert(text(question.messageId));
    while (!questionMessages.isEmpty() &&
           QJsonDocument(questionMessages).toJson(QJsonDocument::Compact).size() > 48 * 1024) {
        int removeIndex = 0;
        for (int index = 0; index < questionMessages.size(); ++index)
            if (!pendingMessages.contains(questionMessages[index].toObject().value(QStringLiteral("id")).toString())) {
                removeIndex = index;
                break;
            }
        questionMessages.removeAt(removeIndex);
    }
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("busy"), controller_.agent().isBusy(session.id)},
            {QStringLiteral("contextUsage"), contextUsage(sessionId)},
            {QStringLiteral("turnId"), text(controller_.agent().activeTurnId(session.id))},
            {QStringLiteral("messages"), messages},
            {QStringLiteral("permissions"), permissions},
            {QStringLiteral("questionMessages"), questionMessages},
            {QStringLiteral("questions"), questions}};
}

QJsonObject DesktopSessionSyncHost::messageUpdate(const QString& sessionId, const QString& messageId) const {
    MaiSession session;
    MaiMessage message;
    if (messageId.isEmpty() || !controller_.agent().getSession(sessionId.toStdString(), session) || !session.isRoot() ||
        !controller_.agent().getMessage(session.id, messageId.toStdString(), message))
        return {};
    const bool busy = controller_.agent().isBusy(session.id);
    // Only persisted, committed text belongs in a peer's timeline.
    return decorateImages(serializeMessage(message, busy, session.id), sessionId);
}

void DesktopSessionSyncHost::applyCommandAsync(const QString& sessionId, const QJsonObject& payload, QObject* context,
                                               std::function<void(const QJsonObject&)> completion) {
    if (maiIsSessionTaskManagementOperation(payload.value(QStringLiteral("action")).toString().toStdString())) {
        controller_.manageSessionTasks(sessionId, payload, context, std::move(completion));
        return;
    }
    if (completion) completion(applyCommand(sessionId, payload));
}

QJsonObject DesktopSessionSyncHost::applyCommand(const QString& sessionId, const QJsonObject& payload) {
    const QString action = payload.value(QStringLiteral("action")).toString();
    if (action == QStringLiteral("get_tool_detail")) {
        // This branch is a persisted, read-only lookup. In particular it must
        // never enter prompt/tool execution or the input preparation lane.
        const auto requestId = payload.value(QStringLiteral("requestId")).toString();
        const auto messageId = payload.value(QStringLiteral("messageId")).toString();
        const auto partId = payload.value(QStringLiteral("partId")).toString();
        const auto field = payload.value(QStringLiteral("field")).toString();
        const auto requestedOffset = payload.value(QStringLiteral("offset"));
        const bool boundedOffset = requestedOffset.isDouble() && std::isfinite(requestedOffset.toDouble()) &&
                                   requestedOffset.toDouble() >= 0 && requestedOffset.toDouble() <= 9007199254740991.0 &&
                                   std::floor(requestedOffset.toDouble()) == requestedOffset.toDouble();
        const QJsonObject binding{{QStringLiteral("requestId"), requestId.left(96)},
                                  {QStringLiteral("sessionId"), sessionId},
                                  {QStringLiteral("messageId"), messageId.left(128)},
                                  {QStringLiteral("partId"), partId.left(128)},
                                  {QStringLiteral("field"), field.left(16)},
                                  {QStringLiteral("offset"), boundedOffset ? requestedOffset : QJsonValue(0)}};
        const auto rejected = [&](MaiErrorCode code, const QString& message) {
            QJsonObject result = binding;
            result.insert(QStringLiteral("ok"), false);
            result.insert(QStringLiteral("errorCode"), QString::fromLatin1(maiErrorCodeToString(code)));
            result.insert(QStringLiteral("error"), message);
            return result;
        };
        static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
        const QSet<QString> fields{QStringLiteral("action"), QStringLiteral("requestId"),
                                  QStringLiteral("messageId"), QStringLiteral("partId"),
                                  QStringLiteral("field"), QStringLiteral("offset"),
                                  QStringLiteral("limit"), QStringLiteral("detailRevision")};
        for (auto it = payload.begin(); it != payload.end(); ++it)
            if (!fields.contains(it.key()))
                return rejected(MaiErrorCode::InvalidInput, QStringLiteral("Invalid tool detail request fields."));
        if (!payload.value(QStringLiteral("requestId")).isString() || requestId.size() > 96 ||
            !id.match(requestId).hasMatch() || !id.match(messageId).hasMatch() || !id.match(partId).hasMatch() ||
            (field != QStringLiteral("input") && field != QStringLiteral("output") && field != QStringLiteral("error")))
            return rejected(MaiErrorCode::InvalidInput, QStringLiteral("Invalid tool detail identity or field."));
        const auto offset = payload.value(QStringLiteral("offset"));
        const auto limit = payload.value(QStringLiteral("limit"));
        if (!offset.isDouble() || !limit.isDouble() || !std::isfinite(offset.toDouble()) ||
            offset.toDouble() < 0 || offset.toDouble() > 9007199254740991.0 ||
            std::floor(offset.toDouble()) != offset.toDouble() || limit.toDouble() < 1 || limit.toDouble() > 4096 ||
            std::floor(limit.toDouble()) != limit.toDouble() ||
            (payload.contains(QStringLiteral("detailRevision")) && !payload.value(QStringLiteral("detailRevision")).isString()))
            return rejected(MaiErrorCode::InvalidInput, QStringLiteral("Invalid tool detail page bounds."));
        MaiSession session;
        if (!controller_.agent().getSession(sessionId.toStdString(), session) || !session.isRoot())
            return rejected(MaiErrorCode::NotFound, QStringLiteral("Tool detail session was not found."));
        MaiToolDetailQuery query;
        query.messageId = messageId.toStdString();
        query.partId = partId.toStdString();
        query.field = field.toStdString();
        query.offsetBytes = static_cast<std::size_t>(offset.toDouble());
        query.maxBytes = static_cast<std::size_t>(limit.toDouble());
        query.expectedRevision = payload.value(QStringLiteral("detailRevision")).toString().toStdString();
        const auto read = controller_.agent().readToolDetail(session.id, query);
        if (!read) return rejected(read.error().code(), text(read.error().message()));
        const auto& page = read.value();
        QJsonObject result = binding;
        result.insert(QStringLiteral("ok"), true);
        result.insert(QStringLiteral("callId"), text(page.callId));
        result.insert(QStringLiteral("tool"), text(page.tool));
        result.insert(QStringLiteral("state"), QString::fromLatin1(maiToolStateToString(page.state)));
        result.insert(QStringLiteral("detailRevision"), text(page.revision));
        result.insert(QStringLiteral("text"), text(page.text));
        result.insert(QStringLiteral("offset"), double(page.offsetBytes));
        result.insert(QStringLiteral("sourceBytesRead"), double(page.sourceBytesRead));
        result.insert(QStringLiteral("totalBytes"), double(page.totalBytes));
        result.insert(QStringLiteral("nextOffset"), double(page.nextOffsetBytes));
        result.insert(QStringLiteral("hasMore"), page.nextOffsetBytes != 0);
        result.insert(QStringLiteral("textIsValidUtf8"), page.textIsValidUtf8);
        if (!page.textIsValidUtf8)
            result.insert(QStringLiteral("rawBase64"), QString::fromLatin1(QByteArray::fromStdString(page.text).toBase64()));
        // Escaping can expand 4096 source bytes sixfold. Unusually large old
        // tool metadata must still fail explicitly, leaving room for the
        // command_result envelope inside the relay's 64 KiB payload limit.
        if (QJsonDocument(result).toJson(QJsonDocument::Compact).size() >= 48 * 1024)
            return rejected(MaiErrorCode::InvalidInput, QStringLiteral("Tool detail metadata exceeds the relay budget."));
        return result;
    }
    if (sessionId == QStringLiteral("session_lifecycle")) {
        if (action == QStringLiteral("session_create")) {
            QString path = payload.value(QStringLiteral("workspace_path")).toString();
            if (path.isEmpty()) {
                path = defaultWorkspaceDirectory_;
                if (path.isEmpty() || QDir(path).isRoot() || !QDir().mkpath(path))
                    return failure(QStringLiteral("默认工作目录不可用"));
            } else if (path.size() > 4096 || !QFileInfo(path).isAbsolute()) {
                return failure(QStringLiteral("工作目录必须是已存在的绝对路径"));
            }
            const QFileInfo directory(path);
            const QString canonical = directory.canonicalFilePath();
            if (!directory.isDir() || canonical.isEmpty()) return failure(QStringLiteral("工作目录不存在或不可访问"));
            const QString id = controller_.createSession(canonical);
            if (id.isEmpty()) return failure(controller_.lastError());
            return {{QStringLiteral("ok"), true}, {QStringLiteral("session_id"), id}};
        }
        if (action == QStringLiteral("session_delete")) {
            const QString target = payload.value(QStringLiteral("target_session_id")).toString();
            MaiSession targetSession;
            if (target.isEmpty() || !controller_.agent().getSession(target.toStdString(), targetSession) ||
                !targetSession.isRoot())
                return failure(QStringLiteral("会话不存在"));
            const auto deleted = controller_.agent().submit(MaiDeleteSession{target.toStdString()});
            if (!deleted) return failure(text(deleted.error().message()));
            return {{QStringLiteral("ok"), true}, {QStringLiteral("session_id"), target}};
        }
        if (action == QStringLiteral("session_set_workspace")) {
            const QString target = payload.value(QStringLiteral("target_session_id")).toString();
            const QString path = payload.value(QStringLiteral("workspace_path")).toString();
            MaiSession targetSession;
            if (target.isEmpty() || !controller_.agent().getSession(target.toStdString(), targetSession) ||
                !targetSession.isRoot())
                return failure(QStringLiteral("会话不存在"));
            const QFileInfo directory(path);
            const QString canonical = directory.canonicalFilePath();
            if (path.isEmpty() || path.toUtf8().size() > 4096 || !directory.isAbsolute() || !directory.isDir() ||
                canonical.isEmpty())
                return failure(QStringLiteral("工作目录必须是已存在的绝对路径"));
            if (!controller_.setSessionDirectory(target, canonical)) return failure(controller_.lastError());
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("session_id"), target},
                    {QStringLiteral("workspace_path"), canonical}};
        }
        return failure(QStringLiteral("不支持的会话操作"));
    }
    MaiSession session;
    if (!controller_.agent().getSession(sessionId.toStdString(), session) || !session.isRoot())
        return failure(QStringLiteral("会话不存在"));
    if (action == QStringLiteral("get_session") || action == QStringLiteral("set_model")) {
        // 远端只能选择会话配置，不能把路径、密钥、endpoint 或代理带进宿主配置。
        // 普通调用与远端命令复用 Controller 的原子校验和持久化入口。
        const bool changing = action == QStringLiteral("set_model");
        const QSet<QString> fields = changing
            ? QSet<QString>{QStringLiteral("action"), QStringLiteral("requestId"),
                            QStringLiteral("model"), QStringLiteral("reasoningEffort")}
            : QSet<QString>{QStringLiteral("action"), QStringLiteral("requestId")};
        for (auto field = payload.begin(); field != payload.end(); ++field)
            if (!fields.contains(field.key())) return failure(QStringLiteral("会话模型参数无效"));
        if (payload.contains(QStringLiteral("requestId")) &&
            (!payload.value(QStringLiteral("requestId")).isString() ||
             !QRegularExpression(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"))
                  .match(payload.value(QStringLiteral("requestId")).toString()).hasMatch()))
            return failure(QStringLiteral("会话模型请求编号无效"));
        if (changing) {
            if (!payload.value(QStringLiteral("model")).isString() ||
                (payload.contains(QStringLiteral("reasoningEffort")) &&
                 !payload.value(QStringLiteral("reasoningEffort")).isString()))
                return failure(QStringLiteral("会话模型参数无效"));
            const auto model = payload.value(QStringLiteral("model")).toString();
            // 固定 wire 的普通测试/嵌入客户端可以接受任意模型名；远端产品入口
            // 仍须使用共享云目录，并把既有 local:* 的实际可用性留给宿主查询。
            if (!maiCloudModelInfo(model.toUtf8().toStdString()) &&
                !(model.startsWith(QStringLiteral("local:")) && model.size() > 6))
                return failure(QStringLiteral("不支持的会话模型"));
            std::optional<QString> effort;
            if (payload.contains(QStringLiteral("reasoningEffort")))
                effort = payload.value(QStringLiteral("reasoningEffort")).toString();
            if (!controller_.setSessionModelConfiguration(sessionId, model, effort))
                return failure(controller_.lastError());
        }
        AgentController::SessionModelConfiguration configuration;
        if (!controller_.sessionModelConfiguration(sessionId, configuration))
            return failure(QStringLiteral("无法读取会话模型配置"));
        const auto wire = QString::fromLatin1(maiWireApiToString(configuration.wire));
        if (wire != QStringLiteral("responses") && wire != QStringLiteral("local"))
            return failure(QStringLiteral("会话模型路由尚未明确"));
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("session"), sessionId},
                {QStringLiteral("contextUsage"), contextUsage(sessionId)},
                {QStringLiteral("model"), configuration.model},
                {QStringLiteral("reasoningEffort"), configuration.reasoningEffort},
                {QStringLiteral("wire"), wire}};
    }
    if (action == QStringLiteral("prompt") || action == QStringLiteral("steer")) {
        const bool steering = action == QStringLiteral("steer");
        const QString turn = payload.value(QStringLiteral("turnId")).toString();
        QString request = payload.value(QStringLiteral("requestId")).toString();
        const QString quote = payload.value(QStringLiteral("quoteMessageId")).toString();
        static const QRegularExpression id(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
        if (steering && (!id.match(turn).hasMatch() || !id.match(request).hasMatch() || request.size() > 96 ||
                         (!quote.isEmpty() && !id.match(quote).hasMatch())))
            return failure(QStringLiteral("当前任务标识无效，请重新读取会话"));
        if (!steering && payload.contains(QStringLiteral("requestId")) &&
            (!payload.value(QStringLiteral("requestId")).isString() || !id.match(request).hasMatch() ||
             request.size() > 96))
            return failure(QStringLiteral("消息请求编号无效"));
        const QString message = payload.value(QStringLiteral("text")).toString();
        const QJsonArray attachments = payload.value(QStringLiteral("resolved_attachments")).toArray();
        if ((message.isEmpty() && attachments.isEmpty()) || message.toUtf8().size() > 16 * 1024 ||
            attachments.size() > 10)
            return failure(QStringLiteral("消息为空或过长"));
        QStringList images;
        QStringList videos;
        QStringList documents;
        std::vector<MaiModelImage> steeringImages;
        std::vector<MaiVideoPart> steeringVideos;
        const QString root = QFileInfo(QString::fromUtf8(session.directory.c_str())).canonicalFilePath();
        const QString attachmentRoot =
            QDir::fromNativeSeparators(QDir(root).filePath(QStringLiteral(".maichat/session-attachments"))) +
            QLatin1Char('/');
        for (const QJsonValue& value : attachments) {
            const QJsonObject item = value.toObject();
            const QString path = QDir::fromNativeSeparators(
                QFileInfo(item.value(QStringLiteral("path")).toString()).canonicalFilePath());
            if (root.isEmpty() || path.isEmpty() || !path.startsWith(attachmentRoot) || !QFileInfo(path).isFile())
                return failure(QStringLiteral("会话附件路径无效"));
            const QString kind = item.value(QStringLiteral("kind")).toString();
            const QString mime = item.value(QStringLiteral("content_type")).toString();
            if (kind == QStringLiteral("image") &&
                (mime == QStringLiteral("image/jpeg") || mime == QStringLiteral("image/png") ||
                 mime == QStringLiteral("image/webp") || mime == QStringLiteral("image/gif"))) {
                images.append(path);
                steeringImages.push_back({path.toStdString(), mime.toStdString()});
            } else if (kind == QStringLiteral("image"))
                documents.append(QDir(root).relativeFilePath(path));
            else if (kind == QStringLiteral("video")) {
                videos.append(path);
                steeringVideos.push_back({path.toStdString(), mime.toStdString()});
            } else if (kind == QStringLiteral("audio") || kind == QStringLiteral("file"))
                documents.append(QDir(root).relativeFilePath(path));
            else
                return failure(QStringLiteral("会话附件类型无效"));
        }
        QString prompt = message;
        if (!documents.isEmpty())
            prompt += QStringLiteral("\n\n会话附件已保存到本机工作目录：\n- ") + documents.join(QStringLiteral("\n- "));
        if (steering) {
            // The owner validates the original turn atomically. Never retry this
            // as a new prompt if that turn ended while attachments were copied.
            const auto accepted = controller_.agent().submit(
                MaiSteerPrompt{sessionId.toStdString(), turn.toStdString(), request.toStdString(), prompt.toStdString(),
                               std::move(steeringImages), std::move(steeringVideos), quote.toStdString()});
            if (!accepted) return failure(text(accepted.error().message()));
            return {{QStringLiteral("ok"), true},
                    {QStringLiteral("user_message_id"), text(accepted.value())},
                    {QStringLiteral("turnId"), turn}};
        }
        // 普通远端消息由所属端接收排队，不依赖观察端缓存的 turnId 或忙闲状态。
        // Coordinator 为旧调用补上信箱请求编号；直接普通调用未给编号时视为新消息。
        if (request.isEmpty()) request = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto accepted = controller_.agent().submit(
            MaiEnqueuePrompt{MaiSendPrompt{sessionId.toStdString(), prompt.toStdString(), std::move(steeringImages),
                                           std::move(steeringVideos), quote.toStdString()},
                             request.toStdString()});
        if (!accepted) return failure(text(accepted.error().message()));
        return {{QStringLiteral("ok"), true},
                {QStringLiteral("accepted"), true},
                {QStringLiteral("user_message_id"), text(accepted.value())}};
    } else if (action == QStringLiteral("stop")) {
        if (!controller_.interrupt(sessionId, payload.value(QStringLiteral("turnId")).toString()))
            return failure(controller_.lastError());
    } else if (action == QStringLiteral("permission")) {
        const QString id = payload.value(QStringLiteral("id")).toString();
        const QString decision = payload.value(QStringLiteral("decision")).toString();
        if (id.isEmpty() || id.size() > 128) return failure(QStringLiteral("权限请求无效"));
        if (decision != QStringLiteral("denied") && decision != QStringLiteral("approved") &&
            decision != QStringLiteral("approved_for_session"))
            return failure(QStringLiteral("权限决定无效"));
        // Approval handles are global to the controller. Bind the live
        // request to this room before either device can decide it.
        bool pending = false;
        for (const auto& request : controller_.agent().listPendingPermissions()) {
            if (request.sessionId != session.id || text(request.id) != id) continue;
            if (decision == "approved_for_session" && (!request.allowForSession || request.rememberOnApproval))
                return failure(QStringLiteral("此申请不允许整场会话授权"));
            pending = true;
            break;
        }
        if (!pending) return failure(QStringLiteral("此审批已失效"));
        const bool ok = decision == QStringLiteral("denied")                 ? controller_.denyPermission(id)
                        : decision == QStringLiteral("approved")             ? controller_.approvePermission(id)
                        : decision == QStringLiteral("approved_for_session") ? controller_.approvePermission(id, true)
                                                                             : false;
        if (!ok) return failure(controller_.lastError());
    } else if (action == QStringLiteral("answer")) {
        const QString id = payload.value(QStringLiteral("id")).toString();
        const QString answer = payload.value(QStringLiteral("text")).toString();
        if (id.isEmpty() || id.size() > 128 || answer.isEmpty() || answer.toUtf8().size() > 16 * 1024)
            return questionFailure(QStringLiteral("回答请求无效"), QStringLiteral("invalid_input"));
        for (const QString& key : {QStringLiteral("images"), QStringLiteral("videos"), QStringLiteral("local_files"),
                                   QStringLiteral("resolved_attachments"), QStringLiteral("attachments")}) {
            const QJsonValue media = payload.value(key);
            if (!media.isUndefined() && !media.isNull() && (!media.isArray() || !media.toArray().isEmpty()))
                return questionFailure(QStringLiteral("问题回答仅接收文字，附件请保留为草稿"),
                                       QStringLiteral("invalid_input"));
        }
        bool owned = false;
        for (const auto& question : controller_.pendingQuestions())
            if (text(question.id) == id &&
                maiQuestionBelongsToSession(controller_.agent(), session.id, question.sessionId)) {
                owned = true;
                break;
            }
        if (!owned)
            return questionFailure(QStringLiteral("此问题已不在当前会话中等待回答"), QStringLiteral("not_found"));
        // 保留核心的陈旧 ID 拒绝语义：校验后仍可能被其它入口回答，不能回退成 prompt。
        const auto answered = controller_.agent().submit(MaiReplyQuestion{id.toStdString(), answer.toStdString()});
        if (!answered)
            return questionFailure(text(answered.error().message()),
                                   QString::fromLatin1(maiErrorCodeToString(answered.error().code())));
        QJsonObject receipt{{QStringLiteral("ok"), true}, {QStringLiteral("question_id"), id}};
        if (payload.value(QStringLiteral("requestId")).isString())
            receipt.insert(QStringLiteral("requestId"), payload.value(QStringLiteral("requestId")));
        return receipt;
    } else if (action == QStringLiteral("rename")) {
        const QString title = payload.value(QStringLiteral("title")).toString();
        if (title.isEmpty() || title.size() > 120) return failure(QStringLiteral("会话标题无效"));
        const auto result =
            controller_.agent().submit(MaiUpdateSession{sessionId.toStdString(), title.toStdString(), "", ""});
        if (!result) return failure(text(result.error().message()));
    } else {
        return failure(QStringLiteral("不支持的远端操作"));
    }
    return {{QStringLiteral("ok"), true}};
}
