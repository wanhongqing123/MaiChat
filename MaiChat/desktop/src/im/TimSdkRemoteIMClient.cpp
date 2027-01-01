// 文件作用：桌面端IM 会话、消息与登录；TimSdkRemoteIMClient 负责外部接口请求与结果转换，本文件给出其实现。
// 主要入口：orderedMessageTime、connectToService、disconnectFromService、deleteContact。
// 直接依赖：diagnostics/RemoteDiagnosticsProtocol.h、im/DynamicTimSdkApi.h；实现与这些接口协作。
#include "im/TimSdkRemoteIMClient.h"
#include "remote/RemoteDesktopSignal.h"
#include <QUuid>
#include "im/AttachmentMetadata.h"

#include "diagnostics/RemoteDiagnosticsProtocol.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include "../../../Conversation/MaiRemoteEvent.h"
#include <QJsonObject>
#include <QPointer>
#include <QRegularExpression>
#include <QSet>
#include <QtMath>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>

#include "im/DynamicTimSdkApi.h"

namespace {

constexpr int kMessageRevoked = 6; // TIMMsgStatus::kTIMMsg_Revoked
constexpr int kMessageSendSuccess = 2;  // TIMMsgStatus::kTIMMsg_SendSucc
constexpr int kConversationTypeC2C = 1;
constexpr int kConversationTypeGroup = 2;
constexpr int kGroupTypeWork = 1;
constexpr int kElemText = 0;
constexpr int kElemImage = 1;
constexpr int kElemSound = 2;
constexpr int kElemCustom = 3;
constexpr int kElemFile = 4;
// TIMElemType 里 Video 排在 Text/Image/Sound/Custom/File/GroupTips/Face/Location/GroupReport
// 之后，值为 9（见 vendor/tencent-im/.../TIMMessageManager.h 的 enum TIMElemType）。
constexpr int kElemVideo = 9;
constexpr int kElemGroupTips = 5;
constexpr auto kGroupActivation = "{\"type\":\"maichat_group_activation\",\"v\":1}";
constexpr int kImageLevelOriginal = 0;
constexpr int kFriendTypeBoth = 1;
constexpr auto kCloudCustomDataKey = "message_cloud_custom_str";
constexpr auto kMetadataNamespace = "multi-ai-code";
constexpr int kMetadataVersion = 2;
constexpr auto kActivityNamespace = "multi-ai-code-activity";
constexpr int kActivityVersion = 2;
constexpr auto kToolNamespace = "multi-ai-code-tool";

QString toolFrameData(const QJsonObject& element) {
    const QString data = element.value(QStringLiteral("custom_elem_data")).toString();
    const auto object = QJsonDocument::fromJson(data.toUtf8()).object();
    // Recognize the namespace even for unsupported versions. Such control data
    // must be rejected by the shared parser, never treated as a chat/Agent prompt.
    return object.value(QStringLiteral("namespace")).toString() == QLatin1String(kToolNamespace)
        ? data : QString();
}
// 引用块字段的长度上限。对端可以往 metadata 里塞任意长的串，
// 不设上限等于让别人决定我们的内存占用和渲染耗时。
constexpr int kQuoteFieldLimit = 256;
constexpr int kQuoteDigestLimit = 200;
constexpr qint64 kMaximumImageBytes = 32LL * 1024 * 1024;
constexpr qint64 kMaximumVoiceBytes = 64LL * 1024 * 1024;
constexpr qint64 kMaximumFileBytes = 512LL * 1024 * 1024;
constexpr qint64 kMaximumVideoBytes = 1024LL * 1024 * 1024;
constexpr qint64 kMaximumVideoCoverBytes = 16LL * 1024 * 1024;

struct ParsedCloudMetadata {
    // TIM text stays a normal text element. Only an explicit machine
    // envelope can carry a public Agent step; it cannot authorize an action.
    std::optional<MaiConversation::RemoteEvent> conversation;
    RemoteIMMessageOrigin origin = RemoteIMMessageOrigin::Unknown;
    bool captionAbove = false;
    RemoteIMQuote quote;
    bool hasQuote = false;
    RemoteIMApprovalRequest approvalRequest;
    RemoteIMApprovalDecision approvalDecision;
    bool hasApprovalRequest = false;
    bool hasApprovalDecision = false;
};

QString originName(RemoteIMMessageOrigin origin) {
    return origin == RemoteIMMessageOrigin::Human
               ? QStringLiteral("human")
               : QStringLiteral("machine");
}

QString activityKindName(RemoteIMActivityKind kind) {
    switch (kind) {
    case RemoteIMActivityKind::HumanTyping: return QStringLiteral("human-typing");
    case RemoteIMActivityKind::MachineWorking: return QStringLiteral("machine-working");
    case RemoteIMActivityKind::MachineThinking: return QStringLiteral("machine-thinking");
    case RemoteIMActivityKind::MachineTool: return QStringLiteral("machine-tool");
    case RemoteIMActivityKind::MachineWaiting: return QStringLiteral("machine-waiting");
    }
    return QStringLiteral("human-typing");
}

bool activityKindFromName(const QString& value, RemoteIMActivityKind* out) {
    if (value == QStringLiteral("human-typing")) *out = RemoteIMActivityKind::HumanTyping;
    else if (value == QStringLiteral("machine-working")) *out = RemoteIMActivityKind::MachineWorking;
    else if (value == QStringLiteral("machine-thinking")) *out = RemoteIMActivityKind::MachineThinking;
    else if (value == QStringLiteral("machine-tool")) *out = RemoteIMActivityKind::MachineTool;
    else if (value == QStringLiteral("machine-waiting")) *out = RemoteIMActivityKind::MachineWaiting;
    else return false;
    return true;
}

QString activityData(const RemoteIMActivitySignal& signal) {
    const qint64 startedAt = signal.startedAtMs > 0
        ? signal.startedAtMs
        : QDateTime::currentMSecsSinceEpoch();
    const qint64 taskStartedAt = signal.taskStartedAtMs > 0
        ? qMin(signal.taskStartedAtMs, startedAt)
        : startedAt;
    QJsonObject object;
    object[QStringLiteral("namespace")] = QString::fromLatin1(kActivityNamespace);
    object[QStringLiteral("version")] = kActivityVersion;
    object[QStringLiteral("activityId")] = signal.activityId;
    object[QStringLiteral("sequence")] = static_cast<double>(signal.sequence);
    object[QStringLiteral("kind")] = activityKindName(signal.kind);
    object[QStringLiteral("active")] = signal.active;
    object[QStringLiteral("startedAtMs")] = static_cast<double>(startedAt);
    object[QStringLiteral("taskStartedAtMs")] = static_cast<double>(taskStartedAt);
    object[QStringLiteral("ttlMs")] = qBound(1000, signal.ttlMs, 30000);
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

bool parseActivityData(const QString& data, RemoteIMActivitySignal* out) {
    const QJsonObject object = QJsonDocument::fromJson(data.toUtf8()).object();
    if (object.value(QStringLiteral("namespace")).toString() != QLatin1String(kActivityNamespace)
        || object.value(QStringLiteral("version")).toInt(-1) != kActivityVersion) return false;
    const QString id = object.value(QStringLiteral("activityId")).toString();
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9._:-]{1,192}$"));
    if (!idPattern.match(id).hasMatch()) return false;
    RemoteIMActivityKind kind;
    if (!activityKindFromName(object.value(QStringLiteral("kind")).toString(), &kind)) return false;
    if (!object.value(QStringLiteral("active")).isBool()
        || !object.value(QStringLiteral("ttlMs")).isDouble()) return false;
    const double sequence = object.value(QStringLiteral("sequence")).toDouble(-1);
    if (sequence < 0 || sequence > 9007199254740991.0 || sequence != qFloor(sequence)) return false;
    const QJsonValue startedAtValue = object.value(QStringLiteral("startedAtMs"));
    if (!startedAtValue.isDouble()) return false;
    const double startedAt = startedAtValue.toDouble(-1);
    if (startedAt <= 0 || startedAt > 9007199254740991.0
        || startedAt != static_cast<double>(static_cast<qint64>(startedAt))) {
        return false;
    }
    const QJsonValue taskStartedAtValue = object.value(QStringLiteral("taskStartedAtMs"));
    if (!taskStartedAtValue.isDouble()) return false;
    const double taskStartedAt = taskStartedAtValue.toDouble(-1);
    if (taskStartedAt <= 0 || taskStartedAt > startedAt
        || taskStartedAt != static_cast<double>(static_cast<qint64>(taskStartedAt))) {
        return false;
    }
    out->sequence = static_cast<qint64>(sequence);
    out->activityId = id;
    out->kind = kind;
    out->active = object.value(QStringLiteral("active")).toBool();
    out->startedAtMs = static_cast<qint64>(startedAt);
    out->taskStartedAtMs = static_cast<qint64>(taskStartedAt);
    out->ttlMs = qBound(1000, object.value(QStringLiteral("ttlMs")).toInt(), 30000);
    return true;
}

// 引用块编码。msgId 为空时**整个键都不写**，而不是写一个空串：
// 空串会让对端以为「有 ID 但解析不出来」，而事实是这条消息压根没有跨端可解析的 ID。
QJsonObject quoteObject(const RemoteIMQuote& quote) {
    QJsonObject object;
    if (!quote.msgId.isEmpty()) object[QStringLiteral("msgId")] = quote.msgId;
    object[QStringLiteral("sender")] = quote.senderId;
    object[QStringLiteral("digest")] = quote.digest;
    object[QStringLiteral("kind")] = quote.kind;
    return object;
}

QString cloudCustomData(RemoteIMMessageOrigin origin,
                        const QJsonObject& interaction = QJsonObject(),
                        bool captionAbove = false,
                        const QJsonObject& quote = QJsonObject()) {
    QJsonObject metadata;
    metadata[QStringLiteral("namespace")] = QString::fromLatin1(kMetadataNamespace);
    metadata[QStringLiteral("version")] = kMetadataVersion;
    metadata[QStringLiteral("origin")] = originName(origin);
    if (!interaction.isEmpty()) metadata[QStringLiteral("interaction")] = interaction;
    // 配文排在附件上方。走元数据而不是靠元素顺序：元素顺序是破坏性变更——
    // 把文本元素放到附件前面，已经装出去的旧客户端（判到文本元素就 return）
    // 会把附件整条丢掉，而它们不会因为我们改了源码就自动变好。
    // 元数据是加性的，不认识这个键的客户端直接忽略。
    if (captionAbove) metadata[QStringLiteral("captionAbove")] = true;
    // 引用同样走可选键：不认识它的客户端忽略，照常显示回复正文，不会出错。
    if (!quote.isEmpty()) metadata[QStringLiteral("quote")] = quote;
    return QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact));
}

void setMessageMetadata(QJsonObject& message,
                        RemoteIMMessageOrigin origin,
                        const QJsonObject& interaction = QJsonObject(),
                        bool captionAbove = false,
                        const QJsonObject& quote = QJsonObject()) {
    message[QString::fromLatin1(kCloudCustomDataKey)] =
        cloudCustomData(origin, interaction, captionAbove, quote);
}

// Preserve quotes, origin and caption placement when the optional descriptor
// does not fit. Only the user-visible basename may leave the device.
void addAttachmentDescriptor(QJsonObject& message, const QString& path,
                             const QString& name, const QString& kind) {
    const QFileInfo file(path);
    const auto size = file.size();
    if (!file.isFile() || !IMMetadata::validFile(name, size, kind)) return;
    const auto key = QString::fromLatin1(kCloudCustomDataKey);
    auto metadata = QJsonDocument::fromJson(message[key].toString().toUtf8()).object();
    metadata["attachment"] = QJsonObject{{"kind", kind}, {"name", name}, {"size", size}};
    const auto bytes = QJsonDocument(metadata).toJson(QJsonDocument::Compact);
    if (bytes.size() <= 1000) message[key] = QString::fromUtf8(bytes);
}

ParsedCloudMetadata messageMetadata(const QJsonObject& message) {
    ParsedCloudMetadata parsed;
    const QString raw = message.value(QString::fromLatin1(kCloudCustomDataKey)).toString();
    if (raw.isEmpty()) return parsed;
    const QJsonDocument document = QJsonDocument::fromJson(raw.toUtf8());
    if (!document.isObject()) return parsed;
    const QJsonObject metadata = document.object();
    if (metadata.value(QStringLiteral("namespace")).toString() != QLatin1String(kMetadataNamespace)) {
        return parsed;
    }
    // 版本闸门只挡「比我们旧」的格式，不挡「比我们新」的。
    //
    // 原来这里是严格相等，后果是元数据格式**永远无法在不做 flag day 的情况下扩展**：
    // 只要有一端升了 version，另一端就把整块元数据丢掉——丢的不只是新字段，
    // 连 origin（human/machine，自动回环阻断靠它）和 captionAbove 一起丢。
    //
    // 改成 >= 之后，新增可选键对旧客户端是加性的：认识的读，不认识的忽略。
    // 真正破坏性的格式变更应该换 namespace，而不是继续靠版本号逼出 flag day。
    const int version = metadata.value(QStringLiteral("version")).toInt(-1);
    if (version < kMetadataVersion) {
        return parsed;
    }
    parsed.captionAbove = metadata.value(QStringLiteral("captionAbove")).toBool(false);
    const QString origin = metadata.value(QStringLiteral("origin")).toString();
    if (origin == QStringLiteral("human")) {
        parsed.origin = RemoteIMMessageOrigin::Human;
    } else if (origin == QStringLiteral("machine")) {
        parsed.origin = RemoteIMMessageOrigin::Machine;
        if (metadata["conversation"].isObject()) {
            const auto bytes = QJsonDocument(metadata["conversation"].toObject()).toJson(QJsonDocument::Compact);
            parsed.conversation = MaiConversation::readRemoteHeader(
                nlohmann::json::parse(bytes.toStdString(),nullptr,false));
        }
    } else {
        return ParsedCloudMetadata{};
    }

    // 引用块。解析失败只丢 quote，不能连带丢 origin / captionAbove / interaction——
    // origin 是自动回环阻断的依据，为了一个装饰性的引用块把它丢掉是不划算的。
    // metadata 来自对端，一律当不可信输入：字段缺失、类型不对、超长都只是「没有引用」。
    if (metadata.contains(QStringLiteral("quote"))) {
        const QJsonObject quote = metadata.value(QStringLiteral("quote")).toObject();
        RemoteIMQuote parsedQuote;
        parsedQuote.msgId = quote.value(QStringLiteral("msgId")).toString().left(kQuoteFieldLimit);
        parsedQuote.senderId =
            quote.value(QStringLiteral("sender")).toString().left(kQuoteFieldLimit);
        parsedQuote.digest =
            quote.value(QStringLiteral("digest")).toString().left(kQuoteDigestLimit);
        parsedQuote.kind = quote.value(QStringLiteral("kind")).toString().left(kQuoteFieldLimit);
        // 没有摘要的引用块会渲染成空白，那比没有引用更难看。
        if (!parsedQuote.digest.isEmpty()) {
            parsed.quote = parsedQuote;
            parsed.hasQuote = true;
        }
    }

    if (!metadata.contains(QStringLiteral("interaction"))) return parsed;
    const QJsonObject interaction = metadata.value(QStringLiteral("interaction")).toObject();
    const QString kind = interaction.value(QStringLiteral("kind")).toString();
    const QString token = interaction.value(QStringLiteral("token")).toString();
    if (kind == QStringLiteral("approval-request")
        && parsed.origin == RemoteIMMessageOrigin::Machine
        && !interaction.contains(QStringLiteral("action"))) {
        RemoteIMApprovalRequest request;
        request.token = token;
        const QJsonArray actions = interaction.value(QStringLiteral("actions")).toArray();
        for (const QJsonValue& value : actions) {
            RemoteIMApprovalAction action;
            if (!remoteIMApprovalActionFromWireName(value.toString(), &action)) {
                return ParsedCloudMetadata{};
            }
            request.actions.append(action);
        }
        if (!request.isValid()) return ParsedCloudMetadata{};
        parsed.approvalRequest = request;
        parsed.hasApprovalRequest = true;
        return parsed;
    }
    if (kind == QStringLiteral("approval-decision")
        && parsed.origin == RemoteIMMessageOrigin::Human
        && !interaction.contains(QStringLiteral("actions"))
        && isValidRemoteIMApprovalToken(token)) {
        RemoteIMApprovalAction action;
        if (remoteIMApprovalActionFromWireName(
                interaction.value(QStringLiteral("action")).toString(), &action)
            && (action == RemoteIMApprovalAction::ApproveOnce
                || action == RemoteIMApprovalAction::ApprovePrefix
                || action == RemoteIMApprovalAction::Reject)) {
            parsed.approvalDecision = RemoteIMApprovalDecision{token, action};
            parsed.hasApprovalDecision = true;
            return parsed;
        }
    }
    if (kind == QStringLiteral("approval-resolved")
        && parsed.origin == RemoteIMMessageOrigin::Machine
        && !interaction.contains(QStringLiteral("actions"))
        && !interaction.contains(QStringLiteral("action"))
        && isValidRemoteIMApprovalToken(token)) {
        const QString outcome = interaction.value(QStringLiteral("outcome")).toString();
        const RemoteIMApprovalAction action = outcome == QStringLiteral("auto-declined")
            ? RemoteIMApprovalAction::AutoDeclined
            : (outcome == QStringLiteral("approved")
               || outcome == QStringLiteral("rejected")
               || outcome == QStringLiteral("resolved"))
                ? RemoteIMApprovalAction::Resolved
                : RemoteIMApprovalAction::Reject;
        if (outcome == QStringLiteral("auto-declined")
            || outcome == QStringLiteral("approved")
            || outcome == QStringLiteral("rejected")
            || outcome == QStringLiteral("resolved")) {
            parsed.approvalDecision = RemoteIMApprovalDecision{token, action};
            parsed.hasApprovalDecision = true;
            return parsed;
        }
    }
    return ParsedCloudMetadata{};
}

QString appDataDir(const QString& child) {
    QString root = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (root.isEmpty()) root = QDir::homePath() + QStringLiteral("/.maichat-desktop");
    QDir dir(root);
    dir.mkpath(child);
    return dir.filePath(child);
}

QString cacheImagePathForUrl(const QString& url) {
    const QByteArray hash = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex();
    const QString suffix =
        QFileInfo(QUrl(url).path()).suffix().isEmpty() ? QStringLiteral("jpg") : QFileInfo(QUrl(url).path()).suffix();
    return QDir(appDataDir(QStringLiteral("RemoteIMImages"))).filePath(QString::fromUtf8(hash) + "." + suffix);
}

// 视频元素不带文件名，只能从本地路径或下载 URL 里抠；都抠不出来就用默认名——
// 气泡上总得有个能显示的标题。
QString videoDisplayName(const QJsonObject& elem) {
    const QString localPath = elem.value(QStringLiteral("video_elem_video_path")).toString().trimmed();
    if (!localPath.isEmpty()) {
        const QString name = QFileInfo(localPath).fileName();
        if (!name.isEmpty()) return name;
    }
    const QString url = elem.value(QStringLiteral("video_elem_video_url")).toString().trimmed();
    if (!url.isEmpty()) {
        const QString name = QFileInfo(QUrl(url).path()).fileName();
        if (!name.isEmpty()) return name;
    }
    return QStringLiteral("video.mp4");
}

QString cacheVoicePathForUrl(const QString& url) {
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex());
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                            .filePath(QStringLiteral("remote-im-voice"));
    QDir().mkpath(dir);
    // 腾讯 IM 的语音是 AMR/SILK 之类，扩展名统一给 .amr——播放侧按内容解码，
    // 这里只需要一个稳定且唯一的落盘名。
    return QDir(dir).filePath(hash + QStringLiteral(".amr"));
}

QString cacheVideoPathForUrl(const QString& url, const QString& suffix) {
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex());
    const QString dir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                            .filePath(QStringLiteral("remote-im-videos"));
    QDir().mkpath(dir);
    return QDir(dir).filePath(hash + suffix);
}

QString cacheFilePathForUrl(const QString& url, const QString& fileName) {
    const QByteArray hash = QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha1).toHex();
    QString suffix = QFileInfo(fileName).suffix();
    if (suffix.isEmpty()) suffix = QFileInfo(QUrl(url).path()).suffix();
    // 兜底不能用 md：那会把 zip/pdf 存成 .md，另存出去双击打不开。
    if (suffix.isEmpty()) suffix = QStringLiteral("bin");
    return QDir(appDataDir(QStringLiteral("RemoteIMFiles"))).filePath(QString::fromUtf8(hash) + "." + suffix);
}

// MIME 必须如实反映扩展名：MainWindow 的 isPreviewableDocument() 同时看 mimeType，
// 谎报 text/markdown 会让 pdf/zip 被当成文档去渲染。表与 electron/remote-im/localFile.ts 对齐。
QString mimeTypeForFileName(const QString& fileName) {
    static const QHash<QString, QString> kMimeBySuffix = {
        {QStringLiteral("md"), QStringLiteral("text/markdown")},
        {QStringLiteral("markdown"), QStringLiteral("text/markdown")},
        {QStringLiteral("html"), QStringLiteral("text/html")},
        {QStringLiteral("htm"), QStringLiteral("text/html")},
        {QStringLiteral("7z"), QStringLiteral("application/x-7z-compressed")},
        {QStringLiteral("csv"), QStringLiteral("text/csv")},
        {QStringLiteral("gif"), QStringLiteral("image/gif")},
        {QStringLiteral("gz"), QStringLiteral("application/gzip")},
        {QStringLiteral("jpeg"), QStringLiteral("image/jpeg")},
        {QStringLiteral("jpg"), QStringLiteral("image/jpeg")},
        {QStringLiteral("json"), QStringLiteral("application/json")},
        {QStringLiteral("log"), QStringLiteral("text/plain")},
        {QStringLiteral("mp3"), QStringLiteral("audio/mpeg")},
        {QStringLiteral("mp4"), QStringLiteral("video/mp4")},
        {QStringLiteral("pdf"), QStringLiteral("application/pdf")},
        {QStringLiteral("png"), QStringLiteral("image/png")},
        {QStringLiteral("txt"), QStringLiteral("text/plain")},
        {QStringLiteral("webp"), QStringLiteral("image/webp")},
        {QStringLiteral("xml"), QStringLiteral("application/xml")},
        {QStringLiteral("zip"), QStringLiteral("application/zip")}
    };
    return kMimeBySuffix.value(QFileInfo(fileName).suffix().toLower(),
                               QStringLiteral("application/octet-stream"));
}

QString fileDisplayName(const QString& fileName) {
    const QString name = QFileInfo(fileName).fileName().trimmed();
    return name.isEmpty() ? QStringLiteral("文件") : name;
}

QString firstNonEmpty(const QJsonObject& object, std::initializer_list<QString> keys) {
    for (const QString& key : keys) {
        const QString value = object.value(key).toString().trimmed();
        if (!value.isEmpty()) return value;
    }
    return {};
}

QJsonArray arrayPayload(const QString& jsonPayload, std::initializer_list<QString> arrayKeys = {}) {
    const QJsonDocument doc = QJsonDocument::fromJson(jsonPayload.toUtf8());
    if (doc.isArray()) return doc.array();
    const QJsonObject object = doc.object();
    for (const QString& key : arrayKeys) {
        const QJsonArray array = object.value(key).toArray();
        if (!array.isEmpty()) return array;
    }
    return {};
}

QString userProfileDisplayName(const QJsonObject& userProfile) {
    return firstNonEmpty(userProfile, {
        QStringLiteral("user_profile_nick_name"),
        QStringLiteral("user_profile_identifier")
    });
}

QString friendDisplayName(const QJsonObject& friendProfile) {
    const QString remark = friendProfile.value(QStringLiteral("friend_profile_remark")).toString().trimmed();
    if (!remark.isEmpty()) return remark;
    return userProfileDisplayName(friendProfile.value(QStringLiteral("friend_profile_user_profile")).toObject());
}

qint64 messageTimeMillis(const QJsonObject& message) {
    const qint64 seconds = static_cast<qint64>(message.value(QStringLiteral("message_server_time")).toDouble(
        message.value(QStringLiteral("message_client_time")).toDouble(0)));
    return seconds > 0 ? seconds * 1000 : QDateTime::currentMSecsSinceEpoch();
}

QString jsonValueAsString(const QJsonValue& value) {
    if (value.isString()) return value.toString().trimmed();
    if (value.isDouble() && value.toDouble() != 0) return QString::number(static_cast<qint64>(value.toDouble()));
    return QString();
}

// SDK 自动离线投递、实时重投和发送回执共用稳定 id，让本地库按主键去重。
QString sdkMessageId(const QJsonObject& message) {
    QString id = jsonValueAsString(message.value(QStringLiteral("message_msg_id")));
    if (id.isEmpty()) id = jsonValueAsString(message.value(QStringLiteral("message_unique_id")));
    return id;
}

// 一条 SDK 消息可含多个 elem（拆成多条 RemoteIMMessage），按 elem 下标编号，
// 发送回执与接收投递的编号规则一致。SDK id 缺失时返回空串，调用方保留默认 UUID。
QString sdkElemMessageId(const QString& sdkId, int elemIndex) {
    if (sdkId.isEmpty()) return QString();
    return sdkId + QLatin1Char('#') + QString::number(elemIndex);
}

// TIMMsgSendMessage 回调的 json_param 是服务端确认后的消息对象。出站记录采纳
// 同一稳定 id 和服务端时间，避免本地毫秒时间与 SDK 秒级时间混排。
RemoteIMSendReceipt sentMessageReceipt(const QString& jsonPayload) {
    const QJsonDocument doc = QJsonDocument::fromJson(jsonPayload.toUtf8());
    const QJsonObject object = doc.isArray() ? doc.array().at(0).toObject() : doc.object();
    RemoteIMSendReceipt receipt;
    receipt.remoteMessageId = sdkElemMessageId(sdkMessageId(object), 0);
    const qint64 seconds = static_cast<qint64>(object.value(QStringLiteral("message_server_time")).toDouble(
        object.value(QStringLiteral("message_client_time")).toDouble(0)));
    if (seconds > 0) receipt.createdAtMillis = seconds * 1000;
    return receipt;
}

// SDK error 7005 concerns the sent element. The larger download/cache
// budgets above are not upload limits. Let the SDK decide what it accepts.
// https://cloud.tencent.com/document/product/269/1671
TimSdkCompletion mediaSendCompletion(int element, RemoteIMSendCompletion completion) {
    return [element, completion = std::move(completion)](int code, const QString& description, const QString& payload) {
        if (!completion) return;
        if (code == 0) return completion(true, {}, sentMessageReceipt(payload));
        qWarning().noquote() << QStringLiteral("[im] send failed: code=%1 element=%2").arg(code).arg(element);
        QString error = description.isEmpty() ? QStringLiteral("IM SDK 操作失败：%1").arg(code) : description;
        if (code == 7005) {
            if (element == kElemImage)
                error = QStringLiteral("图片发送失败，腾讯 IM 单张图片上限为 28 MB。请压缩图片或改用文件发送。（7005）");
            else if (element == kElemSound)
                error = QStringLiteral("语音发送失败，单条语音上限为 28 MB。（7005）");
            else if (element == kElemVideo)
                error = QStringLiteral("视频发送失败，腾讯 IM 单个视频上限为 100 MB。请压缩或分段后重试。（7005）");
            else
                error = QStringLiteral("文件发送失败，腾讯 IM 单个文件上限为 100 MB。请压缩或分卷后重试。（7005）");
        }
        completion(false, error, {});
    };
}

}  // namespace

struct TimSdkRemoteIMClient::MetadataIngress {
    quint64 generation = 0;
    std::mutex posting;
    std::atomic<quint64> received{0};
};

quint64 TimSdkRemoteIMClient::liveMetadataSequence() const {
    return metadataIngress_ ? metadataIngress_->received.load() : 0;
}

void TimSdkRemoteIMClient::withLiveMetadataBoundary(
    const std::function<void(LiveMetadataBoundary)>& publish) {
    const auto ingress = metadataIngress_;
    if (!ingress) { publish({}); return; }
    std::lock_guard<std::mutex> lock(ingress->posting);
    publish({ingress->generation, ingress->received.load()});
}

TimSdkRemoteIMClient::TimSdkRemoteIMClient(QObject* parent)
    : TimSdkRemoteIMClient(std::make_unique<DynamicTimSdkApi>(), parent) {}

TimSdkRemoteIMClient::TimSdkRemoteIMClient(std::unique_ptr<TimSdkApi> api, QObject* parent,
                                           QByteArray attachmentCaPem)
    : RemoteIMClient(parent), api_(std::move(api)), attachmentCaPem_(std::move(attachmentCaPem)),
      downloadsCanceled_(mai_download_cancel_create(), mai_download_cancel_destroy) {}

qint64 TimSdkRemoteIMClient::orderedMessageTime(const QString& peerId, qint64 sdkTimeMillis) {
    const qint64 second = sdkTimeMillis / 1000;
    if (orderedSecondByPeer_.value(peerId, -1) != second) {
        orderedSecondByPeer_.insert(peerId, second);
        nextOrderInSecondByPeer_.insert(peerId, 0);
    }
    const int orderInSecond = nextOrderInSecondByPeer_.value(peerId, 0);
    nextOrderInSecondByPeer_.insert(peerId, orderInSecond + 1);
    return second * 1000 + orderInSecond;
}

TimSdkRemoteIMClient::~TimSdkRemoteIMClient() {
    mai_download_cancel_request(downloadsCanceled_.get());
    if (api_) {
        api_->setRecallCallback({});
        api_->setConversationEventCallback({});
        api_->setSelfInfoUpdatedCallback({});
        api_->removeReceiveMessageCallback();
        api_->uninit();
    }
}

// 作用：配置 SDK 并建立指定用户的 IM 连接。
void TimSdkRemoteIMClient::connectToService(int sdkAppId, const QString& userId, const QString& userSig,
                                            RemoteIMCompletion completion) {
    if (sdkAppId <= 0) {
        if (completion) completion(false, QStringLiteral("SDK AppID 不能为空"));
        return;
    }
    if (userId.trimmed().isEmpty()) {
        if (completion) completion(false, QStringLiteral("IM 账号不能为空"));
        return;
    }
    if (userSig.trimmed().isEmpty()) {
        if (completion) completion(false, QStringLiteral("UserSig 不能为空"));
        return;
    }
    if (!api_ || !api_->isReady()) {
        if (completion) {
            completion(false, QStringLiteral("未加载桌面 IM SDK：%1")
                                  .arg(api_ ? api_->diagnosticError() : QStringLiteral("SDK API 为空")));
        }
        return;
    }
    mai_download_cancel_request(downloadsCanceled_.get());
    downloadsCanceled_.reset(mai_download_cancel_create(), mai_download_cancel_destroy);
    currentUserId_ = userId.trimmed();
    selfDisplayName_.clear();
    selfAvatarUrl_.clear();
    friendAvatarUrls_.clear();
    peerProfileAvatarUrls_.clear();
    sdkAppId_ = static_cast<quint64>(sdkAppId);
    historyAnchors_.clear();
    receiptTargets_.clear();
    const quint64 profileSession = ++profileSession_;
    metadataIngress_ = std::make_shared<MetadataIngress>();
    metadataIngress_->generation = profileSession;

    qInfo().noquote()
        << QStringLiteral("[im] connect: sdkAppId=%1 user=%2").arg(sdkAppId).arg(currentUserId_);
    const int initResult = api_->init(static_cast<quint64>(sdkAppId), sdkConfigJson());
    if (initResult != 0) {
        qWarning().noquote() << QStringLiteral("[im] SDK init failed: %1").arg(initResult);
        if (completion) completion(false, QStringLiteral("IM SDK 初始化失败：%1").arg(initResult));
        return;
    }

    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto ingress = metadataIngress_;
    api_->addReceiveMessageCallback([self, profileSession, ingress](const QString& jsonMessages) {
        if (!self) return;
        // Order only raw receipt+post, never SDK/Main/I/O work under this lock.
        // This closes raw-before-bind / parse-after-snapshot without a second
        // routing queue, even if SDK callbacks use different threads.
        std::lock_guard<std::mutex> lock(ingress->posting);
        if (ingress->received.load() == std::numeric_limits<quint64>::max()) return;
        const quint64 sequence = ingress->received.fetch_add(1) + 1;
        QMetaObject::invokeMethod(self, [self, jsonMessages, profileSession, sequence] {
            if (!self || !self->connected_ || self->profileSession_ != profileSession) return;
            const auto previousSequence = self->currentRawSequence_;
            const auto previousGeneration = self->currentRawGeneration_;
            self->currentRawSequence_ = sequence;
            self->currentRawGeneration_ = profileSession;
            const bool parsed = self->handleIncomingMessages(jsonMessages);
            if (self && self->connected_ && self->profileSession_ == profileSession) {
                self->currentRawSequence_ = previousSequence;
                self->currentRawGeneration_ = previousGeneration;
                emit self->liveMetadataBatchFinished(sequence, parsed, profileSession);
            }
        }, Qt::QueuedConnection);
    });
    const auto account = currentAccount();
    api_->setRecallCallback([self, profileSession](const QString& payload) {
        if (self) QMetaObject::invokeMethod(self, [self, profileSession, payload] {
            if (self && self->connected_ && self->profileSession_ == profileSession)
                self->locateRecalledMessages(payload);
        }, Qt::QueuedConnection);
    });
    api_->setConversationEventCallback([self, account, profileSession](int event,
                                                                         const QString& payload) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, profileSession, event, payload] {
            if (!self || !self->connected_ || self->currentAccount() != account ||
                self->profileSession_ != profileSession) return;
            if (event == 4) {  // kTIMConvEvent_Finish: local conversation sync has completed.
                self->fetchConversationList();
            } else if (event == 0 || event == 2) {  // Add or Update.
                ++self->conversationRevision_;
                self->handleConversationListPayload(payload, false);
            }
        }, Qt::AutoConnection);
    });
    api_->setSelfInfoUpdatedCallback([self, account, profileSession](const QString& payload) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, profileSession, payload] {
            if (self && self->currentAccount() == account && self->connected_ &&
                self->profileSession_ == profileSession) {
                ++self->selfProfileRevision_;
                self->handleSelfProfilePayload(payload, self->selfProfileRevision_);
            }
        }, Qt::AutoConnection);
    });
    api_->login(
        userId.trimmed(), userSig.trimmed(),
        [this, self, profileSession, completion = std::move(completion)](int code, const QString& description, const QString&) mutable {
            if (!self || self->profileSession_ != profileSession) return;
            connected_ = code == 0;
            if (connected_) {
                qInfo().noquote() << QStringLiteral("[im] login ok: %1").arg(currentUserId_);
            } else {
                qWarning().noquote() << QStringLiteral("[im] login failed: code=%1 %2").arg(code).arg(description);
            }
            if (!connected_) {
                api_->setRecallCallback({});
                api_->setConversationEventCallback({});
                api_->setSelfInfoUpdatedCallback({});
                api_->removeReceiveMessageCallback();
            }
            if (connected_) {
                QJsonObject profile;
                profile[QStringLiteral("user_profile_item_add_permission")] = 2;
                api_->modifySelfProfile(compactJson(profile),
                                        [](int profileCode, const QString&, const QString&) {
                    if (profileCode != 0)
                        qWarning() << "[im] friend verification update failed:" << profileCode;
                });
                syncInitialData();
            }
            complete(std::move(completion), code, description);
        });
}

void TimSdkRemoteIMClient::disconnectFromService(RemoteIMCompletion completion) {
    mai_download_cancel_request(downloadsCanceled_.get());
    // Revoke old completions before any SDK cleanup can reenter the owner loop.
    historyAnchors_.clear();
    receiptTargets_.clear();
    ++profileSession_;
    friendAvatarUrls_.clear();
    peerProfileAvatarUrls_.clear();
    if (!api_) {
        if (completion) completion(true, QString());
        return;
    }
    api_->removeReceiveMessageCallback();
    api_->setRecallCallback({});
    api_->setConversationEventCallback({});
    api_->setSelfInfoUpdatedCallback({});
    api_->logout(
        [this, completion = std::move(completion)](int code, const QString& description, const QString&) mutable {
            connected_ = false;
            api_->uninit();
            complete(std::move(completion), code, description);
            emit disconnected();
        });
}

void TimSdkRemoteIMClient::setSelfAvatar(const QString &avatarUrl, RemoteIMCompletion completion,
                                         std::function<bool()> canCommit) {
    const QUrl url(avatarUrl);
    if (!connected_ || !api_ || currentUserId_.isEmpty() || !url.isValid() ||
        url.scheme() != QStringLiteral("https") || url.host().isEmpty() ||
        !url.userInfo().isEmpty() || !url.query().isEmpty() || !url.fragment().isEmpty() ||
        (canCommit && !canCommit())) {
        if (completion) completion(false, QStringLiteral("头像地址无效或 IM 未连接"));
        return;
    }
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto account = currentAccount();
    const quint64 session = profileSession_;
    if (!completion) completion = [](bool, const QString &) {};
    auto callback = std::make_shared<RemoteIMCompletion>(std::move(completion));
    // 同步返回、异步回执与超时只能完成一次；旧登录的回执不能发布到新资料。
    auto finish = [self, account, session, avatarUrl, callback, canCommit](int code) {
        if (!self) return;
        QMetaObject::invokeMethod(
            self,
            [self, account, session, avatarUrl, callback, canCommit, code] {
                if (!self || !*callback) return;
                auto done = std::move(*callback);
                *callback = {};
                if (!self->connected_ || self->currentAccount() != account ||
                    self->profileSession_ != session || (canCommit && !canCommit())) {
                    done(false, QStringLiteral("账号已变化，头像更新结果未发布"));
                    return;
                }
                if (code != 0) {
                    done(false, QStringLiteral("IM 头像更新失败或超时"));
                    return;
                }
                ++self->selfProfileRevision_;
                self->selfAvatarRevision_ = self->selfProfileRevision_;
                self->selfAvatarUrl_ = avatarUrl;
                emit self->selfProfileReceived(self->currentUserId_,
                                               self->selfDisplayName_.isEmpty()
                                                   ? self->currentUserId_
                                                   : self->selfDisplayName_,
                                               avatarUrl);
                done(true, {});
            },
            Qt::AutoConnection);
    };
    QJsonObject profile;
    profile[QStringLiteral("user_profile_item_face_url")] = avatarUrl;
    const int accepted =
        api_->modifySelfProfile(compactJson(profile), [finish](int code, const QString &,
                                                               const QString &) { finish(code); });
    if (accepted != 0) finish(accepted);
    QTimer::singleShot(15000, this, [finish] { finish(-1); });
}

void TimSdkRemoteIMClient::deleteContact(const QString& userId, RemoteIMCompletion completion) {
    const QString cleanUserId = userId.trimmed();
    if (cleanUserId.isEmpty()) {
        if (completion) completion(false, QStringLiteral("好友账号不能为空"));
        return;
    }
    if (!connected_ || !api_) {
        if (completion) completion(false, QStringLiteral("IM 未连接，无法删除好友"));
        return;
    }

    QJsonObject request;
    request[QStringLiteral("friendship_delete_friend_param_friend_type")] = kFriendTypeBoth;
    request[QStringLiteral("friendship_delete_friend_param_identifier_array")] = QJsonArray{cleanUserId};
    api_->deleteFriend(compactJson(request), [this, cleanUserId, completion = std::move(completion)](
                                                   int code,
                                                   const QString& description,
                                                   const QString&) mutable {
        if (code != 0) {
            complete(std::move(completion), code, description);
            return;
        }
        api_->deleteConversation(cleanUserId,
                                 kConversationTypeC2C,
                                 [completion = std::move(completion)](int conversationCode,
                                                                      const QString& conversationDescription,
                                                                      const QString&) mutable {
            complete(std::move(completion), conversationCode, conversationDescription);
        });
    });
}

void TimSdkRemoteIMClient::requestFriend(const QString& userId, RemoteIMCompletion completion) {
    const QString cleanUserId = userId.trimmed();
    static const QRegularExpression accountId(QStringLiteral("^[A-Za-z0-9_-]{1,128}$"));
    if (!accountId.match(cleanUserId).hasMatch() || cleanUserId == currentUserId_) {
        if (completion) completion(false, QStringLiteral("好友账号无效或不能添加自己"));
        return;
    }
    if (!connected_ || !api_) {
        if (completion) completion(false, QStringLiteral("IM 未连接，无法发送好友申请"));
        return;
    }
    QJsonObject request;
    request[QStringLiteral("friendship_add_friend_param_identifier")] = cleanUserId;
    request[QStringLiteral("friendship_add_friend_param_friend_type")] = kFriendTypeBoth;
    request[QStringLiteral("friendship_add_friend_param_add_source")] = QStringLiteral("MaiChat");
    request[QStringLiteral("friendship_add_friend_param_add_wording")] =
        QStringLiteral("请求添加为好友");
    api_->addFriend(compactJson(request), [completion = std::move(completion)](
                                               int code, const QString& description,
                                               const QString&) mutable {
        if (code == 30539) {
            if (completion) completion(true, {});
            return;
        }
        complete(std::move(completion), code, description);
    });
}

void TimSdkRemoteIMClient::refreshFriendList() {
    if (connected_ && api_) fetchFriendList();
}

void TimSdkRemoteIMClient::refreshUserProfiles(const QStringList& userIds) {
    const QPointer<TimSdkRemoteIMClient> self(this);
    QMetaObject::invokeMethod(
        this,
        [self, userIds] {
            if (!self || !self->connected_ || !self->api_) return;
            QStringList ids;
            QSet<QString> unique;
            for (const QString& raw : userIds) {
                const QString id = raw.trimmed();
                if (id.isEmpty() || id == self->currentUserId_ || unique.contains(id)) continue;
                unique.insert(id);
                ids.append(id);
            }
            const auto account = self->currentAccount();
            const quint64 session = self->profileSession_;
            // 一次调用是同一批名单；新名单（含空名单）使旧批次失效，不撤销独立的 self 读回执。
            const quint64 generation = ++self->peerProfileFetchGeneration_;
            // 本机 SDK V2TIMManager.h GetUsersInfo 建议每批最多 100，后台包上限 1 MiB。
            constexpr qsizetype batchSize = 100;
            for (qsizetype offset = 0; offset < ids.size(); offset += batchSize) {
                // SDK 替身或信号可同步重入切号；后续批次仍须属于原请求，不能跨账号继续查询旧名单。
                if (!self || !self->connected_ || self->currentAccount() != account ||
                    self->profileSession_ != session || self->peerProfileFetchGeneration_ != generation)
                    return;
                QJsonArray batch;
                QSet<QString> requested;
                for (qsizetype index = offset; index < qMin(offset + batchSize, ids.size()); ++index) {
                    batch.append(ids[index]);
                    requested.insert(ids[index]);
                }
                const QJsonObject request{{QStringLiteral("friendship_getprofilelist_param_identifier_array"), batch},
                                          {QStringLiteral("friendship_getprofilelist_param_force_update"), true}};
                self->api_->getUserProfiles(
                    compactJson(request),
                    [self, account, session, generation, requested](int code, const QString&, const QString& payload) {
                        if (!self) return;
                        QMetaObject::invokeMethod(
                            self,
                            [self, account, session, generation, requested, code, payload] {
                                if (!self || !self->connected_ || code != 0 || self->currentAccount() != account ||
                                    self->profileSession_ != session || self->peerProfileFetchGeneration_ != generation)
                                    return;
                                QList<RemoteIMContact> contacts;
                                QSet<QString> seen;
                                for (const auto& value : arrayPayload(payload)) {
                                    const QJsonObject profile = value.toObject();
                                    const QString id =
                                        firstNonEmpty(profile, {QStringLiteral("user_profile_identifier"),
                                                                QStringLiteral("result_info_identifier")});
                                    // SDK 回包也不能扩大本批名单或伪造新联系人。
                                    if (!requested.contains(id) || seen.contains(id)) continue;
                                    seen.insert(id);
                                    const QString avatar =
                                        profile.value(QStringLiteral("user_profile_face_url")).toString().trimmed();
                                    if (!avatar.isEmpty()) self->peerProfileAvatarUrls_.insert(id, avatar);
                                    const QString authoritative =
                                        self->peerProfileAvatarUrls_.value(id, self->friendAvatarUrls_.value(id));
                                    const QString display = userProfileDisplayName(profile).trimmed();
                                    contacts.append({id, display.isEmpty() ? id : display, authoritative});
                                }
                                if (!contacts.isEmpty()) emit self->contactsReceived(contacts);
                            },
                            Qt::AutoConnection);
                    });
            }
        },
        Qt::AutoConnection);
}

void TimSdkRemoteIMClient::joinedGroups(RemoteIMGroupsCompletion completion) {
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto account = currentAccount();
    api_->getJoinedGroupList([self, account, completion = std::move(completion)](
        int code, const QString& description, const QString& payload) mutable {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, code, description, payload,
                                         completion = std::move(completion)]() mutable {
            if (!self || self->currentAccount() != account) return;
            QList<RemoteIMGroup> groups;
            const QJsonDocument document = QJsonDocument::fromJson(payload.toUtf8());
            if (code == 0 && !document.isArray()) {
                if (completion) completion(false, QStringLiteral("群列表响应格式错误"), {});
                return;
            }
            if (code == 0) {
                const QJsonArray raw = document.array();
                for (const QJsonValue& value : raw) {
                    const QJsonObject item = value.toObject();
                    const QJsonObject base = item.value(QStringLiteral("group_detail_info_group_base_info")).toObject();
                    const QJsonObject info = base.isEmpty() ? item : base;
                    const int type = info.value(QStringLiteral("group_base_info_group_type")).toInt(
                        info.value(QStringLiteral("group_detail_info_group_type")).toInt(-1));
                    if (type != kGroupTypeWork) continue;
                    const QString id = firstNonEmpty(info, {
                        QStringLiteral("group_base_info_group_id"),
                        QStringLiteral("group_detail_info_group_id")});
                    if (id.isEmpty()) continue;
                    const QString name = firstNonEmpty(info, {
                        QStringLiteral("group_base_info_group_name"),
                        QStringLiteral("group_detail_info_group_name")});
                    const int unread = info.value(QStringLiteral("group_base_info_self_info"))
                                           .toObject().value(QStringLiteral("group_self_info_unread_num"))
                                           .toInt(-1);
                    groups.append({id, name.isEmpty() ? id : name,
                                   item.value(QStringLiteral("group_detail_info_member_num")).toInt(),
                                   false, unread});
                }
            }
            if (code != 0) {
                if (completion) completion(false, description, {});
                return;
            }
            if (groups.isEmpty()) {
                emit self->groupsReceived(groups);
                if (completion) completion(true, {}, groups);
                return;
            }
            QJsonArray ids;
            for (const RemoteIMGroup& group : groups) ids.append(group.groupId);
            const QString request = QString::fromUtf8(QJsonDocument(ids).toJson(QJsonDocument::Compact));
            self->api_->getGroupInfoList(request,
                [self, account, groups, completion = std::move(completion)](
                    int detailCode, const QString&, const QString& detailPayload) mutable {
                if (!self) return;
                QMetaObject::invokeMethod(self, [self, account, groups, detailCode, detailPayload,
                                                 completion = std::move(completion)]() mutable {
                    if (!self || self->currentAccount() != account) return;
                    if (detailCode == 0) {
                        const QJsonDocument detail = QJsonDocument::fromJson(detailPayload.toUtf8());
                        if (detail.isArray()) {
                            for (const QJsonValue& value : detail.array()) {
                                const QJsonObject info = value.toObject();
                                const QString id = info.value(QStringLiteral("group_detail_info_group_id"))
                                                       .toString().trimmed();
                                for (RemoteIMGroup& group : groups) {
                                    if (group.groupId != id) continue;
                                    const QString name = info.value(QStringLiteral("group_detail_info_group_name"))
                                                             .toString().trimmed();
                                    if (!name.isEmpty()) group.name = name;
                                    group.memberCount = info.value(QStringLiteral("group_detail_info_member_num"))
                                                            .toInt(group.memberCount);
                                }
                            }
                        }
                    }
                    emit self->groupsReceived(groups);
                    if (completion) completion(true, {}, groups);
                }, Qt::AutoConnection);
            });
        }, Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::createGroup(const QString& name, const QStringList& memberIds,
                                        RemoteIMGroupCompletion completion) {
    const QString cleanName = name.trimmed();
    QStringList members;
    for (const QString& id : memberIds) {
        const QString clean = id.trimmed();
        if (!clean.isEmpty() && !members.contains(clean)) members.append(clean);
    }
    if (cleanName.isEmpty() || cleanName.toUtf8().size() > 100 || members.isEmpty() ||
        members.size() > 19 || members.contains(currentUserId_)) {
        if (completion) completion(false, QStringLiteral("群名称需在 100 字节内，且须选择 1 至 19 位好友"), {});
        return;
    }
    QJsonArray memberArray;
    for (const QString& id : members) {
        memberArray.append(QJsonObject{{QStringLiteral("group_member_info_identifier"), id}});
    }
    QJsonObject request;
    request[QStringLiteral("create_group_param_group_type")] = kGroupTypeWork;
    request[QStringLiteral("create_group_param_group_name")] = cleanName;
    request[QStringLiteral("create_group_param_group_member_array")] = memberArray;
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto account = currentAccount();
    api_->createGroup(compactJson(request), [self, account, cleanName, memberCount = static_cast<int>(members.size()) + 1,
                                              completion = std::move(completion)](
        int code, const QString& description, const QString& payload) mutable {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, cleanName, memberCount, code, description, payload,
                                         completion = std::move(completion)]() mutable {
            if (!self || self->currentAccount() != account) return;
            if (code != 0) {
                if (completion) completion(false, description, {});
                return;
            }
            const QJsonDocument doc = QJsonDocument::fromJson(payload.toUtf8());
            const QString id = doc.object().value(QStringLiteral("create_group_result_groupid")).toString().trimmed();
            if (id.isEmpty()) {
                if (completion) completion(false, QStringLiteral("群已创建，但 SDK 未返回群 ID；请刷新群列表"), {});
                self->joinedGroups({});
                return;
            }
            const RemoteIMGroup group{id, cleanName, memberCount};
            QJsonObject activationElem;
            activationElem[QStringLiteral("elem_type")] = kElemCustom;
            activationElem[QStringLiteral("custom_elem_data")] = QString::fromLatin1(kGroupActivation);
            QJsonObject activation;
            activation[QStringLiteral("message_elem_array")] = QJsonArray{activationElem};
            activation[QStringLiteral("message_is_excluded_from_unread_count")] = true;
            activation[QStringLiteral("message_excluded_from_last_message")] = true;
            self->api_->sendMessage(id, kConversationTypeGroup, compactJson(activation),
                [self, account, group, completion = std::move(completion)](
                    int activationCode, const QString& activationError, const QString&) mutable {
                if (!self) return;
                QMetaObject::invokeMethod(self, [self, account, group, activationCode, activationError,
                                                 completion = std::move(completion)]() mutable {
                    if (!self || self->currentAccount() != account) return;
                    if (activationCode != 0) {
                        if (completion) completion(false,
                            QStringLiteral("群已创建，但激活失败：%1；请打开该群发送文字重试")
                                .arg(activationError), group);
                        return;
                    }
                    emit self->groupsReceived({group});
                    if (completion) completion(true, {}, group);
                }, Qt::AutoConnection);
            });
        }, Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::sendGroupText(const QString& groupId, const QString& text,
                                          RemoteIMSendCompletion completion) {
    const QString group = groupId.trimmed();
    const QString cleanText = text.trimmed();
    if (group.isEmpty() || cleanText.isEmpty()) {
        if (completion) completion(false, QStringLiteral("群 ID 和消息不能为空"), {});
        return;
    }
    QJsonObject elem{{QStringLiteral("elem_type"), kElemText},
                     {QStringLiteral("text_elem_content"), cleanText}};
    QJsonObject message{{QStringLiteral("message_elem_array"), QJsonArray{elem}}};
    api_->sendMessage(group, kConversationTypeGroup, compactJson(message),
        [completion = std::move(completion)](int code, const QString& description,
                                             const QString& payload) mutable {
        if (completion) completion(code == 0, code == 0 ? QString() : description,
                                   code == 0 ? sentMessageReceipt(payload) : RemoteIMSendReceipt{});
    });
}

void TimSdkRemoteIMClient::markGroupRead(const QString& groupId,
                                         RemoteIMCompletion completion) {
    const QString id = groupId.trimmed();
    if (id.isEmpty()) {
        if (completion) completion(false, QStringLiteral("群 ID 不能为空"));
        return;
    }
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto account = currentAccount();
    api_->cleanConversationUnread(QStringLiteral("group_") + id,
        [self, account, completion = std::move(completion)](
            int code, const QString& description, const QString&) mutable {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, code, description,
                                         completion = std::move(completion)]() mutable {
            if (!self || self->currentAccount() != account) return;
            if (completion) completion(code == 0, code == 0 ? QString() : description);
        }, Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::friendRequests(RemoteIMFriendRequestsCompletion completion) {
    if (!connected_ || !api_) {
        if (completion) completion(false, QStringLiteral("IM 未连接"), {});
        return;
    }
    QJsonObject request;
    request[QStringLiteral("friendship_get_pendency_list_param_type")] = 0;
    request[QStringLiteral("friendship_get_pendency_list_param_start_seq")] = 0;
    api_->getFriendApplications(compactJson(request),
                                [completion = std::move(completion)](
                                    int code, const QString& description,
                                    const QString& payload) mutable {
        if (!completion) return;
        if (code != 0) { completion(false, description, {}); return; }
        const QJsonDocument document = QJsonDocument::fromJson(payload.toUtf8());
        if (!document.isObject()) {
            completion(false, QStringLiteral("好友申请数据无效"), {});
            return;
        }
        QList<RemoteIMFriendRequest> requests;
        const QJsonArray entries = document.object()
            .value(QStringLiteral("pendency_page_pendency_info_array")).toArray();
        for (const QJsonValue& value : entries) {
            const QJsonObject item = value.toObject();
            if (item.value(QStringLiteral("friend_add_pendency_info_type")).toInt(-1) != 0) continue;
            const QString userId = item.value(QStringLiteral("friend_add_pendency_info_identifier"))
                                       .toString().trimmed();
            if (userId.isEmpty()) continue;
            const QString nickname = item.value(QStringLiteral("friend_add_pendency_info_nick_name"))
                                         .toString().trimmed();
            requests.append(RemoteIMFriendRequest{
                userId, nickname.isEmpty() ? userId : nickname,
                item.value(QStringLiteral("friend_add_pendency_info_face_url")).toString(),
                item.value(QStringLiteral("friend_add_pendency_info_add_wording")).toString()
            });
        }
        completion(true, {}, requests);
    });
}

void TimSdkRemoteIMClient::decideFriendRequest(const QString& userId, bool accept,
                                               RemoteIMCompletion completion) {
    if (!connected_ || !api_) {
        if (completion) completion(false, QStringLiteral("IM 未连接"));
        return;
    }
    QJsonObject request;
    request[QStringLiteral("friend_response_identifier")] = userId.trimmed();
    request[QStringLiteral("friend_response_action")] = accept ? 1 : 2;
    api_->decideFriendApplication(compactJson(request),
                                  [completion = std::move(completion)](
                                      int code, const QString& description,
                                      const QString&) mutable {
        complete(std::move(completion), code, description);
    });
}

void TimSdkRemoteIMClient::sendText(const QString& peerId, const QString& text, RemoteIMSendCompletion completion) {
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Human, std::move(completion));
}

void TimSdkRemoteIMClient::sendTextWithQuote(const QString& peerId, const QString& text,
                                             const RemoteIMQuote& quote, bool hasQuote,
                                             RemoteIMSendCompletion completion) {
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Human, std::move(completion),
                       QJsonObject(), quote, hasQuote);
}

void TimSdkRemoteIMClient::sendMachineText(const QString& peerId, const QString& text,
                                           RemoteIMSendCompletion completion) {
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Machine, std::move(completion));
}

void TimSdkRemoteIMClient::sendMachineTextWithQuote(const QString& peerId, const QString& text,
                                                    const RemoteIMQuote& quote, bool hasQuote,
                                                    RemoteIMSendCompletion completion) {
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Machine, std::move(completion),
                       QJsonObject(), quote, hasQuote);
}

void TimSdkRemoteIMClient::sendApprovalDecision(const QString& peerId,
                                                const QString& token,
                                                RemoteIMApprovalAction action,
                                                RemoteIMSendCompletion completion) {
    const QString cleanToken = token.trimmed();
    if (!isValidRemoteIMApprovalToken(cleanToken)) {
        if (completion) completion(false, QStringLiteral("审批请求已失效"), {});
        return;
    }
    if (action != RemoteIMApprovalAction::ApproveOnce
        && action != RemoteIMApprovalAction::ApprovePrefix
        && action != RemoteIMApprovalAction::Reject) {
        if (completion) completion(false, QStringLiteral("审批状态不能作为用户决定发送"), {});
        return;
    }
    QJsonObject interaction;
    interaction[QStringLiteral("kind")] = QStringLiteral("approval-decision");
    interaction[QStringLiteral("token")] = cleanToken;
    interaction[QStringLiteral("action")] = remoteIMApprovalActionWireName(action);
    sendTextWithOrigin(
        peerId,
        QStringLiteral("审批操作：%1").arg(remoteIMApprovalActionTitle(action)),
        RemoteIMMessageOrigin::Human,
        std::move(completion),
        interaction);
}

void TimSdkRemoteIMClient::sendMachineApprovalRequest(const QString& peerId, const QString& text,
                                                      const RemoteIMApprovalRequest& request,
                                                      RemoteIMSendCompletion completion) {
    // 先限制枚举再调用现有模型校验；普通调用方也可能传入未知枚举，不能当作放行。
    const bool knownActions =
        std::all_of(request.actions.cbegin(), request.actions.cend(), [](RemoteIMApprovalAction action) {
            return action == RemoteIMApprovalAction::ApproveOnce || action == RemoteIMApprovalAction::ApprovePrefix ||
                   action == RemoteIMApprovalAction::Reject;
        });
    if (!knownActions || !request.isValid()) {
        if (completion) completion(false, QStringLiteral("审批请求标识或动作无效"), {});
        return;
    }
    QJsonArray actions;
    for (const auto action : request.actions) actions.append(remoteIMApprovalActionWireName(action));
    const QJsonObject interaction{{QStringLiteral("kind"), QStringLiteral("approval-request")},
                                  {QStringLiteral("token"), request.token},
                                  {QStringLiteral("actions"), actions}};
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Machine, std::move(completion), interaction);
}

void TimSdkRemoteIMClient::sendMachineApprovalResolved(const QString& peerId, const QString& text,
                                                       const RemoteIMApprovalDecision& resolution,
                                                       RemoteIMSendCompletion completion) {
    if (!resolution.isValid() || (resolution.action != RemoteIMApprovalAction::Resolved &&
                                  resolution.action != RemoteIMApprovalAction::AutoDeclined)) {
        if (completion) completion(false, QStringLiteral("审批结束状态无效"), {});
        return;
    }
    // 结束通知不替用户作决定；只关闭同 token 卡片，不能写入人工 action/actions。
    const QString outcome = resolution.action == RemoteIMApprovalAction::AutoDeclined ? QStringLiteral("auto-declined")
                                                                                      : QStringLiteral("resolved");
    const QJsonObject interaction{{QStringLiteral("kind"), QStringLiteral("approval-resolved")},
                                  {QStringLiteral("token"), resolution.token},
                                  {QStringLiteral("outcome"), outcome}};
    sendTextWithOrigin(peerId, text, RemoteIMMessageOrigin::Machine, std::move(completion), interaction);
}

void TimSdkRemoteIMClient::sendTextWithOrigin(const QString& peerId,
                                              const QString& text,
                                              RemoteIMMessageOrigin origin,
                                              RemoteIMSendCompletion completion,
                                              const QJsonObject& interaction,
                                              const RemoteIMQuote& quote,
                                              bool hasQuote) {
    const QString cleanPeerId = peerId.trimmed();
    const QString cleanText = text.trimmed();
    if (cleanPeerId.isEmpty() || cleanText.isEmpty()) {
        if (completion) completion(false, QStringLiteral("文本消息缺少接收人或内容"), {});
        return;
    }

    QJsonObject elem;
    elem[QStringLiteral("elem_type")] = kElemText;
    elem[QStringLiteral("text_elem_content")] = cleanText;
    QJsonObject message;
    message[QStringLiteral("message_elem_array")] = QJsonArray{elem};
    // 引用只在确实有摘要时才写。没有摘要的引用块在对端会渲染成空白，
    // 那比不带引用更糟。
    setMessageMetadata(message, origin, interaction, false,
                       (hasQuote && !quote.digest.isEmpty()) ? quoteObject(quote) : QJsonObject());
    api_->sendMessage(
        cleanPeerId, kConversationTypeC2C, compactJson(message),
        [completion = std::move(completion)](int code, const QString& description, const QString& jsonPayload) mutable {
            if (!completion) return;
            const bool ok = code == 0;
            if (!ok) {
                qWarning().noquote() << QStringLiteral("[im] send failed: code=%1 %2").arg(code).arg(description);
            }
            RemoteIMSendReceipt receipt = ok ? sentMessageReceipt(jsonPayload) : RemoteIMSendReceipt{};
            completion(ok,
                       ok ? QString()
                          : (description.isEmpty() ? QStringLiteral("IM SDK 操作失败：%1").arg(code) : description),
                       receipt);
        });
}

void TimSdkRemoteIMClient::sendActivity(const QString& peerId,
                                        const RemoteIMActivitySignal& signal,
                                        RemoteIMCompletion completion) {
    const QString cleanPeerId = peerId.trimmed();
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9._:-]{1,192}$"));
    if (cleanPeerId.isEmpty() || !idPattern.match(signal.activityId).hasMatch()) {
        if (completion) completion(false, QStringLiteral("活动状态缺少接收人或有效 ID"));
        return;
    }
    sendOnlineElement(cleanPeerId, activityData(signal), std::move(completion));
}

void TimSdkRemoteIMClient::sendOnlineElement(const QString& cleanPeerId, const QString& data,
                                           RemoteIMCompletion completion) {
    QJsonObject elem;
    elem[QStringLiteral("elem_type")] = kElemCustom;
    elem[QStringLiteral("custom_elem_data")] = data;
    elem[QStringLiteral("custom_elem_desc")] = QString();
    elem[QStringLiteral("custom_elem_ext")] = QString();
    QJsonObject message;
    message[QStringLiteral("message_elem_array")] = QJsonArray{elem};
    message[QStringLiteral("message_is_online_msg")] = true;
    message[QStringLiteral("message_is_excluded_from_unread_count")] = true;
    message[QStringLiteral("message_excluded_from_last_message")] = true;
    api_->sendMessage(cleanPeerId, kConversationTypeC2C, compactJson(message),
                      [completion = std::move(completion)](int code,
                                                           const QString& description,
                                                           const QString&) mutable {
        if (completion) {
            completion(code == 0,
                       code == 0 ? QString()
                                 : (description.isEmpty()
                                        ? QStringLiteral("IM SDK 操作失败：%1").arg(code)
                                        : description));
        }
    });
}

void TimSdkRemoteIMClient::sendImage(const QString& peerId, const QString& localPath,
                                     RemoteIMSendCompletion completion) {
    sendImageWithOrigin(peerId, localPath, {}, false, RemoteIMMessageOrigin::Human, {}, false,
                         std::move(completion));
}

void TimSdkRemoteIMClient::sendFile(const QString& peerId, const QString& localPath, const QString& fileName,
                                    RemoteIMSendCompletion completion) {
    sendFileWithOrigin(peerId, localPath, fileName, {}, false, RemoteIMMessageOrigin::Human, {}, false,
                        std::move(completion));
}

void TimSdkRemoteIMClient::sendImageWithText(const QString& peerId, const QString& imagePath, const QString& text,
                                             bool captionAbove, RemoteIMSendCompletion completion) {
    sendImageWithOrigin(peerId, imagePath, text, captionAbove, RemoteIMMessageOrigin::Human, {}, false,
                         std::move(completion));
}

void TimSdkRemoteIMClient::sendMachineImageWithText(const QString& peerId, const QString& imagePath,
                                                    const QString& text, bool captionAbove,
                                                    const RemoteIMQuote& quote, bool hasQuote,
                                                    RemoteIMSendCompletion completion) {
    sendImageWithOrigin(peerId, imagePath, text, captionAbove, RemoteIMMessageOrigin::Machine, quote, hasQuote,
                         std::move(completion));
}

void TimSdkRemoteIMClient::sendImageWithOrigin(const QString& peerId, const QString& imagePath, const QString& text,
                                               bool captionAbove, RemoteIMMessageOrigin origin,
                                               const RemoteIMQuote& quote, bool hasQuote,
                                               RemoteIMSendCompletion completion) {
    const QString cleanPeerId = peerId.trimmed();
    const QString cleanPath = imagePath.trimmed();
    const QString cleanText = text.trimmed();
    if (cleanPeerId.isEmpty() || cleanPath.isEmpty()) {
        if (completion) completion(false, QStringLiteral("图片消息缺少接收人或图片路径"), {});
        return;
    }
    QJsonArray elems;
    auto appendCaption = [&elems, &cleanText]() {
        if (cleanText.isEmpty()) return;
        QJsonObject textElem;
        textElem[QStringLiteral("elem_type")] = kElemText;
        textElem[QStringLiteral("text_elem_content")] = cleanText;
        elems.append(textElem);
    };
    // Keep the attachment first for existing clients. Caption placement, quote
    // and Human/Machine origin share the existing metadata envelope.
    {
        QJsonObject imageElem;
        imageElem[QStringLiteral("elem_type")] = kElemImage;
        imageElem[QStringLiteral("image_elem_orig_path")] = cleanPath;
        imageElem[QStringLiteral("image_elem_level")] = kImageLevelOriginal;
        elems.append(imageElem);
    }
    appendCaption();
    QJsonObject message;
    message[QStringLiteral("message_elem_array")] = elems;
    setMessageMetadata(message, origin, QJsonObject(), captionAbove,
                       (hasQuote && !quote.digest.isEmpty()) ? quoteObject(quote) : QJsonObject());
    addAttachmentDescriptor(message, cleanPath, QFileInfo(cleanPath).fileName(), "image");
    api_->sendMessage(cleanPeerId, kConversationTypeC2C, compactJson(message),
                      mediaSendCompletion(kElemImage, std::move(completion)));
}

void TimSdkRemoteIMClient::sendFileWithText(const QString& peerId, const QString& localPath, const QString& fileName,
                                            const QString& text, bool captionAbove, RemoteIMSendCompletion completion) {
    sendFileWithOrigin(peerId, localPath, fileName, text, captionAbove, RemoteIMMessageOrigin::Human, {}, false,
                        std::move(completion));
}

void TimSdkRemoteIMClient::sendMachineFileWithText(const QString& peerId, const QString& localPath,
                                                   const QString& fileName, const QString& text, bool captionAbove,
                                                   const RemoteIMQuote& quote, bool hasQuote,
                                                   RemoteIMSendCompletion completion) {
    sendFileWithOrigin(peerId, localPath, fileName, text, captionAbove, RemoteIMMessageOrigin::Machine, quote, hasQuote,
                        std::move(completion));
}

// C2C relay packets carry their own request ID. The SDK's stable ID
// remains a transport receipt and cannot authorize execution.
void TimSdkRemoteIMClient::sendCustomMessage(const QString& peer, const QByteArray& data, RemoteIMSendCompletion done) {
    if (!connected_ || peer.isEmpty() || data.isEmpty() || data.size() > 10000 ||
        QString::fromUtf8(data).toUtf8() != data) {
        if (done) done(false, tr("自定义消息无效或未连接"), {});
        return;
    }
    const QJsonObject elem{{"elem_type", kElemCustom}, {"custom_elem_data", QString::fromUtf8(data)},
                           {"custom_elem_desc", ""}, {"custom_elem_ext", ""}};
    const QJsonObject wire{{"message_elem_array", QJsonArray{elem}}, {"message_is_excluded_from_unread_count", true},
                           {"message_excluded_from_last_message", true}};
    api_->sendMessage(peer, kConversationTypeC2C, compactJson(wire),
        [done](int code, const QString& detail, const QString& result) {
            if (done) done(code == 0, detail, code ? RemoteIMSendReceipt{} : sentMessageReceipt(result));
        });
}

void TimSdkRemoteIMClient::sendStudio(const QString& peer, const QByteArray& payload,
                                      const QString& path, const QString& name, RemoteIMCompletion done) {
    if (!connected_ || peer.isEmpty() || payload.isEmpty() || payload.size() > (path.isEmpty() ? 10000 : 1000))
        return done(false, tr("MaiStudio 连接不可用或消息过长"));
    QJsonObject message, elem;
    if (path.isEmpty()) {
        elem = {{"elem_type", kElemCustom}, {"custom_elem_data", QString::fromUtf8(payload)},
                {"custom_elem_desc", ""}, {"custom_elem_ext", ""}};
    } else {
        elem = {{"elem_type", kElemFile}, {"file_elem_file_path", path}, {"file_elem_file_name", name}};
        message[QString::fromLatin1(kCloudCustomDataKey)] = QString::fromUtf8(payload);
    }
    message["message_elem_array"] = QJsonArray{elem};
    message["message_is_excluded_from_unread_count"] = true;
    message["message_excluded_from_last_message"] = true;
    if (path.isEmpty()) message["message_is_online_msg"] = true;
    api_->sendMessage(peer, kConversationTypeC2C, compactJson(message),
        [done](int code, const QString&, const QString&) {
            done(code == 0, code ? QObject::tr("腾讯 IM 发送失败（%1）").arg(code) : QString());
        });
}

void TimSdkRemoteIMClient::downloadStudio(const QString& url, const QString& target, qint64 bytes,
                                         RemoteIMCompletion done) {
    const auto generation = profileSession_;
    fetchAttachment(url, target, bytes, [this, generation, done, target, bytes](DesktopCurlAttachmentResult result) {
        const bool ok = generation == profileSession_ && connected_ && result.ok() && QFileInfo(target).size() == bytes;
        if (!ok) QFile::remove(target);
        done(ok, ok ? QString() : tr("附件下载失败"));
    });
}

void TimSdkRemoteIMClient::sendFileWithOrigin(const QString& peerId, const QString& localPath, const QString& fileName,
                                              const QString& text, bool captionAbove, RemoteIMMessageOrigin origin,
                                              const RemoteIMQuote& quote, bool hasQuote,
                                              RemoteIMSendCompletion completion) {
    const QString cleanPeerId = peerId.trimmed();
    const QString cleanPath = localPath.trimmed();
    const QString cleanText = text.trimmed();
    if (cleanPeerId.isEmpty() || cleanPath.isEmpty()) {
        if (completion) completion(false, QStringLiteral("文件消息缺少接收人或文件路径"), {});
        return;
    }
    const QString displayName = fileName.trimmed().isEmpty() ? QFileInfo(cleanPath).fileName() : fileName.trimmed();
    QJsonArray elems;
    auto appendCaption = [&elems, &cleanText]() {
        if (cleanText.isEmpty()) return;
        QJsonObject textElem;
        textElem[QStringLiteral("elem_type")] = kElemText;
        textElem[QStringLiteral("text_elem_content")] = cleanText;
        elems.append(textElem);
    };
    {
        QJsonObject fileElem;
        fileElem[QStringLiteral("elem_type")] = kElemFile;
        fileElem[QStringLiteral("file_elem_file_path")] = cleanPath;
        fileElem[QStringLiteral("file_elem_file_name")] = displayName;
        elems.append(fileElem);
    }
    appendCaption();
    QJsonObject message;
    message[QStringLiteral("message_elem_array")] = elems;
    setMessageMetadata(message, origin, QJsonObject(), captionAbove,
                       (hasQuote && !quote.digest.isEmpty()) ? quoteObject(quote) : QJsonObject());
    addAttachmentDescriptor(message, cleanPath, displayName, "file");
    api_->sendMessage(cleanPeerId, kConversationTypeC2C, compactJson(message),
                      mediaSendCompletion(kElemFile, std::move(completion)));
}

namespace {

// VideoElem 的九个「必填」字段一个都不能少：少一个 SDK 不会报错，只会发出一条
// 对端解析不出来的空视频消息——这是这套 C 接口最典型的静默失败方式。
QJsonObject videoElemJson(const RemoteIMVideoPayload& video) {
    QJsonObject elem;
    elem[QStringLiteral("elem_type")] = kElemVideo;
    elem[QStringLiteral("video_elem_video_path")] = video.videoPath;
    elem[QStringLiteral("video_elem_video_type")] = video.videoType;
    // QJsonValue 在 Qt5 里没有 qint64 重载，只有 int / double；用 double 序列化出来
    // 可能带小数点，jsoncpp 的 asUInt() 读到就废了。视频上限远小于 2GB，收敛成 int。
    elem[QStringLiteral("video_elem_video_size")] = static_cast<int>(video.videoSizeBytes);
    elem[QStringLiteral("video_elem_video_duration")] = video.durationSeconds;
    elem[QStringLiteral("video_elem_image_path")] = video.coverPath;
    elem[QStringLiteral("video_elem_image_type")] = video.coverType;
    elem[QStringLiteral("video_elem_image_size")] = static_cast<int>(video.coverSizeBytes);
    elem[QStringLiteral("video_elem_image_width")] = video.coverWidth;
    elem[QStringLiteral("video_elem_image_height")] = video.coverHeight;
    return elem;
}

}  // namespace

void TimSdkRemoteIMClient::sendVideo(const QString& peerId, const RemoteIMVideoPayload& video,
                                     RemoteIMSendCompletion completion) {
    sendVideoWithText(peerId, video, QString(), false, std::move(completion));
}

void TimSdkRemoteIMClient::sendVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video,
                                             const QString& text, bool captionAbove,
                                             RemoteIMSendCompletion completion) {
    sendVideoWithOrigin(peerId, video, text, captionAbove, RemoteIMMessageOrigin::Human, {}, false,
                         std::move(completion));
}

void TimSdkRemoteIMClient::sendMachineVideoWithText(const QString& peerId, const RemoteIMVideoPayload& video,
                                                    const QString& text, bool captionAbove,
                                                    const RemoteIMQuote& quote, bool hasQuote,
                                                    RemoteIMSendCompletion completion) {
    sendVideoWithOrigin(peerId, video, text, captionAbove, RemoteIMMessageOrigin::Machine, quote, hasQuote,
                         std::move(completion));
}

void TimSdkRemoteIMClient::sendVideoWithOrigin(const QString& peerId, const RemoteIMVideoPayload& video,
                                               const QString& text, bool captionAbove, RemoteIMMessageOrigin origin,
                                               const RemoteIMQuote& quote, bool hasQuote,
                                               RemoteIMSendCompletion completion) {
    const QString cleanPeerId = peerId.trimmed();
    const QString cleanText = text.trimmed();
    if (cleanPeerId.isEmpty()) {
        if (completion) completion(false, QStringLiteral("视频消息缺少接收人"), {});
        return;
    }
    if (!video.isValid()) {
        if (completion) completion(false, QStringLiteral("视频消息缺少时长、尺寸或封面"), {});
        return;
    }

    QJsonArray elems;
    auto appendCaption = [&elems, &cleanText]() {
        if (cleanText.isEmpty()) return;
        QJsonObject textElem;
        textElem[QStringLiteral("elem_type")] = kElemText;
        textElem[QStringLiteral("text_elem_content")] = cleanText;
        elems.append(textElem);
    };
    elems.append(videoElemJson(video));
    appendCaption();
    QJsonObject message;
    message[QStringLiteral("message_elem_array")] = elems;
    setMessageMetadata(message, origin, QJsonObject(), captionAbove,
                       (hasQuote && !quote.digest.isEmpty()) ? quoteObject(quote) : QJsonObject());
    api_->sendMessage(cleanPeerId, kConversationTypeC2C, compactJson(message),
                      mediaSendCompletion(kElemVideo, std::move(completion)));
}

void TimSdkRemoteIMClient::sendVoice(const QString& peerId, const QString& localPath, int seconds,
                                    RemoteIMSendCompletion completion) {
    // A real sound element owns the media receipt. Do not send the local
    // display label or a file element as a second message.
    const QFileInfo file(localPath);
    const qint64 bytes = file.size();
    if (peerId.trimmed().isEmpty() || !file.isFile() || bytes <= 0 || bytes > 28 * 1024 * 1024 ||
        seconds <= 0 || seconds > 1200) {
        if (completion) completion(false, tr("录音文件或时长无效"), {});
        return;
    }
    const QJsonObject sound{{"elem_type", kElemSound}, {"sound_elem_file_path", file.absoluteFilePath()},
                            {"sound_elem_file_size", int(bytes)}, {"sound_elem_file_time", seconds}};
    QJsonObject message{{"message_elem_array", QJsonArray{sound}}};
    setMessageMetadata(message, RemoteIMMessageOrigin::Human);
    api_->sendMessage(peerId.trimmed(), kConversationTypeC2C, compactJson(message),
                      mediaSendCompletion(kElemSound, std::move(completion)));
}

void TimSdkRemoteIMClient::syncInitialData() {
    QJsonObject request;
    request[QStringLiteral("friendship_getprofilelist_param_identifier_array")] = QJsonArray{currentUserId_};
    request[QStringLiteral("friendship_getprofilelist_param_force_update")] = true;
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto account = currentAccount();
    const quint64 session = profileSession_;
    const quint64 revision = selfProfileRevision_;
    api_->getUserProfiles(compactJson(request), [self, account, session, revision](int code, const QString&,
                                                                                   const QString& payload) {
        if (code != 0 || !self) return;
        QMetaObject::invokeMethod(self, [self, account, session, revision, payload] {
            if (self && self->connected_ && self->currentAccount() == account &&
                self->profileSession_ == session)
                self->handleSelfProfilePayload(payload, revision);
        }, Qt::AutoConnection);
    });
    fetchFriendList();
    fetchConversationList();
}

void TimSdkRemoteIMClient::handleSelfProfilePayload(const QString& payload, quint64 requestRevision) {
    const QJsonDocument document = QJsonDocument::fromJson(payload.toUtf8());
    QJsonArray profiles;
    if (document.isArray()) profiles = document.array();
    else if (document.isObject()) profiles.append(document.object());
    for (const QJsonValue& value : profiles) {
        const QJsonObject profile = value.toObject();
        const QString userId = profile.value(QStringLiteral("user_profile_identifier")).toString();
        if (userId != currentUserId_) continue;
        // 登录时权限/昵称的稀疏推送可先于完整查询返回。按字段判旧，既补齐未变更的
        // 头像，也不能让旧查询覆盖推送中的新头像（包括明确清空）或新昵称。
        if (profile.contains(QStringLiteral("user_profile_nick_name")) && selfNameRevision_ <= requestRevision) {
            selfDisplayName_ = profile.value(QStringLiteral("user_profile_nick_name")).toString();
            selfNameRevision_ = requestRevision;
        }
        if (profile.contains(QStringLiteral("user_profile_face_url")) && selfAvatarRevision_ <= requestRevision) {
            selfAvatarUrl_ = profile.value(QStringLiteral("user_profile_face_url")).toString();
            selfAvatarRevision_ = requestRevision;
        }
        qInfo() << "[im] self profile updated; has avatar:"
                << !selfAvatarUrl_.isEmpty();
        emit selfProfileReceived(userId, selfDisplayName_.isEmpty() ? userId : selfDisplayName_,
                                 selfAvatarUrl_);
    }
}

void TimSdkRemoteIMClient::fetchFriendList() {
    const QPointer<TimSdkRemoteIMClient> self(this);
    // Login completion and SDK responses may use vendor threads. Keep both the
    // request generation and the avatar authority cache on this QObject's owner.
    QMetaObject::invokeMethod(
        this,
        [self] {
            if (!self || !self->connected_ || !self->api_) return;
            const auto account = self->currentAccount();
            const quint64 session = self->profileSession_;
            const quint64 generation = ++self->friendFetchGeneration_;
            self->api_->getFriendList(
                [self, account, session, generation](int code, const QString& description, const QString& jsonPayload) {
                    if (!self) return;
                    QMetaObject::invokeMethod(
                        self,
                        [self, account, session, generation, code, description, jsonPayload] {
                            if (!self || !self->connected_ || self->currentAccount() != account ||
                                self->profileSession_ != session || self->friendFetchGeneration_ != generation)
                                return;
                            if (code != 0) {
                                qWarning().noquote() << QStringLiteral("[im] fetch friend list failed: code=%1 %2")
                                                            .arg(code)
                                                            .arg(description);
                                return;
                            }
                            if (jsonPayload.trimmed().isEmpty()) {
                                qInfo().noquote() << QStringLiteral("[im] friend list: empty payload");
                                return;
                            }
                            self->handleFriendListPayload(jsonPayload);
                        },
                        Qt::AutoConnection);
                });
        },
        Qt::AutoConnection);
}

void TimSdkRemoteIMClient::fetchConversationList() {
    const auto account = currentAccount();
    const quint64 session = profileSession_;
    const quint64 revision = conversationRevision_;
    const quint64 generation = ++conversationFetchGeneration_;
    const QPointer<TimSdkRemoteIMClient> self(this);
    api_->getConversationList([self, account, session, revision, generation](
                                  int code, const QString& description, const QString& jsonPayload) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [self, account, session, revision, generation,
                                         code, description, jsonPayload] {
            if (!self || !self->connected_ || self->currentAccount() != account ||
                self->profileSession_ != session || self->conversationRevision_ != revision ||
                self->conversationFetchGeneration_ != generation) return;
            if (code != 0) {
                qWarning().noquote()
                    << QStringLiteral("[im] fetch conversation list failed: code=%1 %2")
                           .arg(code).arg(description);
                return;
            }
            if (jsonPayload.trimmed().isEmpty()) {
                qInfo().noquote() << QStringLiteral("[im] conversation list: empty payload");
                return;
            }
            self->handleConversationListPayload(jsonPayload);
        }, Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::handleFriendListPayload(const QString& jsonPayload) {
    QList<RemoteIMContact> contacts;
    const QJsonArray friends = arrayPayload(jsonPayload);
    for (const QJsonValue& value : friends) {
        const QJsonObject friendProfile = value.toObject();
        const QString userId = firstNonEmpty(friendProfile, {
            QStringLiteral("friend_profile_identifier"),
            QStringLiteral("friendship_friend_info_get_result_userid")
        });
        if (userId.isEmpty()) continue;
        const QJsonObject userProfile = friendProfile.value(QStringLiteral("friend_profile_user_profile")).toObject();
        const QString displayName = friendDisplayName(friendProfile).trimmed();
        const QString avatarUrl = firstNonEmpty(userProfile, {
            QStringLiteral("user_profile_face_url")
        });
        // A missing/empty field preserves the existing non-clearing contract.
        // Only a current-login nonempty friend URL can displace a fallback.
        if (!avatarUrl.isEmpty()) friendAvatarUrls_.insert(userId, avatarUrl);
        contacts.append(RemoteIMContact{userId, displayName.isEmpty() ? userId : displayName,
                                        peerProfileAvatarUrls_.value(userId, avatarUrl)});
    }
    qInfo().noquote()
        << QStringLiteral("[im] friend list: %1 raw -> %2 contacts")
               .arg(friends.size()).arg(contacts.size());
    if (!contacts.isEmpty()) emit contactsReceived(contacts);
}

void TimSdkRemoteIMClient::handleConversationListPayload(const QString& jsonPayload,
                                                         bool includeDirectChats) {
    QList<RemoteIMContact> contacts;
    const QJsonArray conversations = arrayPayload(jsonPayload, {
        QStringLiteral("conversation_list_result_conv_list")
    });
    for (const QJsonValue& value : conversations) {
        const QJsonObject conversation = value.toObject();
        const int conversationType = conversation.value(QStringLiteral("conv_type")).toInt(0);
        const QString conversationId = conversation.value(QStringLiteral("conv_id")).toString().trimmed();
        if (conversationId.isEmpty()) continue;
        const QString displayName = firstNonEmpty(conversation, {
            QStringLiteral("conv_show_name"),
            QStringLiteral("conv_id")
        });
        if (conversationType == kConversationTypeC2C) {
            if (!includeDirectChats) continue;
            const QString conversationAvatar = firstNonEmpty(conversation, {
                QStringLiteral("conv_face_url")
            });
            // Conversation sync can carry an older face URL than friend data.
            // It fills a gap, but must not roll back a known friend avatar.
            const QString avatarUrl = peerProfileAvatarUrls_.value(
                conversationId, friendAvatarUrls_.value(conversationId, conversationAvatar));
            contacts.append(RemoteIMContact{
                conversationId,
                displayName.isEmpty() ? conversationId : displayName,
                avatarUrl
            });
        } else if (conversationType == kConversationTypeGroup) {
            emit groupUnreadReceived(conversationId,
                qMax(0, conversation.value(QStringLiteral("conv_unread_num")).toInt()));
            const auto last = conversation.value(QStringLiteral("conv_last_msg")).toObject();
            if (last["message_status"].toInt() == kMessageRevoked) {
                notifyRecalled(last);
                continue;
            }
            const RemoteIMGroupMessage preview = groupTextMessage(
                last,
                conversationId, currentUserId_);
            if (!preview.id.isEmpty()) emit groupMessagesReceived({preview}, false);
        }
    }
    qInfo().noquote()
        << QStringLiteral("[im] conversation list: %1 raw -> %2 c2c")
               .arg(conversations.size()).arg(contacts.size());
    if (!contacts.isEmpty()) emit contactsReceived(contacts);
}

RemoteIMGroupMessage TimSdkRemoteIMClient::groupTextMessage(const QJsonObject& message,
                                                             const QString& groupId,
                                                             const QString& ownerUserId) {
    RemoteIMGroupMessage result;
    const QString actualGroup = message.value(QStringLiteral("message_conv_id")).toString().trimmed();
    if (!actualGroup.isEmpty() && actualGroup != groupId) return result;
    const QJsonArray elements = message.value(QStringLiteral("message_elem_array")).toArray();
    for (int index = 0; index < elements.size(); ++index) {
        const QJsonObject elem = elements.at(index).toObject();
        if (elem.value(QStringLiteral("elem_type")).toInt(-1) != kElemText) continue;
        const QString text = elem.value(QStringLiteral("text_elem_content")).toString();
        if (text.trimmed().isEmpty()) continue;
        const QString id = sdkElemMessageId(sdkMessageId(message), index);
        if (id.isEmpty()) continue;
        result.id = id;
        result.groupId = groupId;
        result.senderId = message.value(QStringLiteral("message_sender")).toString().trimmed();
        if (result.senderId.isEmpty() && message.value(QStringLiteral("message_is_from_self")).toBool())
            result.senderId = ownerUserId;
        result.text = text;
        result.createdAtMillis = messageTimeMillis(message);
        result.sequence = static_cast<qint64>(message.value(QStringLiteral("message_seq")).toDouble());
        result.fromSelf = result.senderId == ownerUserId ||
            message.value(QStringLiteral("message_is_from_self")).toBool();
        return result;
    }
    return result;
}

QString TimSdkRemoteIMClient::sdkConfigJson() const {
    QJsonObject config;
    config[QStringLiteral("sdk_config_config_file_path")] = appDataDir(QStringLiteral("SdkConfig"));
    config[QStringLiteral("sdk_config_log_file_path")] = appDataDir(QStringLiteral("SdkLogs"));
    return compactJson(config);
}

bool TimSdkRemoteIMClient::handleIncomingMessages(const QString& jsonMessages) {
    const QPointer<TimSdkRemoteIMClient> lifetime(this);
    const quint64 profile = profileSession_;
    const QJsonDocument doc = QJsonDocument::fromJson(jsonMessages.toUtf8());
    if (doc.isNull()) {
        qWarning().noquote() << "[im] recv: callback JSON is not parseable; whole batch dropped";
        return false;
    }
    const QJsonArray messages = doc.isArray() ? doc.array() : QJsonArray{doc.object()};
    qInfo().noquote() << QStringLiteral("[im] recv: %1 pushed by SDK").arg(messages.size());
    bool parsed = true;
    for (const QJsonValue& value : messages) {
        if (!value.isObject()) { parsed = false; continue; }
        handleIncomingMessage(value.toObject());
        if (!lifetime || lifetime->profileSession_ != profile) return false;
    }
    return parsed;
}

// 作用：解析入站消息类型、元数据和附件后更新会话。
// 先校验外部输入，再更新本地状态；失败路径不能覆盖已有有效结果。
void TimSdkRemoteIMClient::handleIncomingMessage(const QJsonObject& message) {
    // Reserve the namespace before group, ordinary IM and metadata ingress.
    // A malformed or misaddressed Studio packet must never become a chat file.
    const auto cloud = message[QString::fromLatin1(kCloudCustomDataKey)].toString().toUtf8();
    const auto meta = QJsonDocument::fromJson(cloud).object();
    const bool routed = meta.contains("studio") || (meta.isEmpty() && cloud.contains("\"studio\""));
    const auto elements = message["message_elem_array"].toArray();
    QByteArray custom;
    for (const auto& value : elements) {
        const auto elem = value.toObject();
        if (elem["elem_type"].toInt() != kElemCustom) continue;
        const auto data = elem["custom_elem_data"].toString().toUtf8();
        if (QJsonDocument::fromJson(data).object()["ns"] == "maistudio.session") { custom = data; break; }
    }
    if (routed || !custom.isEmpty()) {
        const auto sender = message["message_sender"].toString();
        if (message["message_conv_type"].toInt() != kConversationTypeC2C ||
            message["message_is_from_self"].toBool() || sender.isEmpty() || sender == currentUserId_ ||
            elements.size() != 1 || currentUserId_.isEmpty()) return;
        const auto file = elements.first().toObject();
        if (routed) {
            if (file["elem_type"].toInt() != kElemFile || cloud.size() > 1000) return;
            emit studioReceived(currentUserId_, sender, cloud, file["file_elem_url"].toString(),
                                file["file_elem_file_name"].toString(), file["file_elem_file_size"].toInteger(-1));
        } else if (custom.size() <= 10000) emit studioReceived(currentUserId_, sender, custom, {}, {}, 0);
        return;
    }
    // A revoked offline item must never re-enter media download or ordinary text dispatch.
    if (message["message_status"].toInt() == kMessageRevoked) {
        notifyRecalled(message);
        return;
    }
    if (message["message_need_read_receipt"].toBool()) rememberReceiptTarget(message);
    if (message.value(QStringLiteral("message_conv_type")).toInt() == kConversationTypeGroup) {
        const QString groupId = message.value(QStringLiteral("message_conv_id")).toString().trimmed();
        if (groupId.isEmpty()) return;
        bool refreshMembership = false;
        for (const QJsonValue& value : message.value(QStringLiteral("message_elem_array")).toArray()) {
            const QJsonObject elem = value.toObject();
            const int type = elem.value(QStringLiteral("elem_type")).toInt(-1);
            if (type == kElemGroupTips ||
                (type == kElemCustom && elem.value(QStringLiteral("custom_elem_data")).toString().toUtf8() ==
                    QByteArray(kGroupActivation))) refreshMembership = true;
        }
        if (refreshMembership) {
            emit groupMembershipChanged();
            joinedGroups({});
        }
        const RemoteIMGroupMessage text = groupTextMessage(message, groupId, currentUserId_);
        if (!text.id.isEmpty()) emit groupMessagesReceived({text}, true);
        return;
    }
    // 这两个 return 以前是完全静默的：消息在这里消失，日志里一个字都没有。
    if (message.value(QStringLiteral("message_is_from_self")).toBool(false)) return;
    const QString fromUserId =
        firstNonEmpty(message, {QStringLiteral("message_sender"), QStringLiteral("message_conv_id")});
    if (fromUserId.isEmpty()) {
        qWarning().noquote() << "[im] recv: message has no sender id; dropped";
        return;
    }

    // SDK 自动离线和实时投递使用相同稳定 id 与服务器时间，沿实时入库通道
    // 持久化并去重；打开会话不再请求 SDK 历史正文。
    const QString sdkId = sdkMessageId(message);
    const qint64 sdkTimeMillis = messageTimeMillis(message);
    const ParsedCloudMetadata metadata = messageMetadata(message);
    const RemoteIMMessageOrigin origin = metadata.origin;
    const auto baseMessage = [this, &fromUserId, &sdkId, sdkTimeMillis, origin, &metadata](int elemIndex) {
        RemoteIMMessage result;
        const QString stableId = sdkElemMessageId(sdkId, elemIndex);
        if (!stableId.isEmpty()) result.id = stableId;
        result.fromUserId = fromUserId;
        result.toUserId = currentUserId_;
        result.direction = RemoteIMMessageDirection::Incoming;
        result.status = RemoteIMMessageStatus::Received;
        result.origin = origin;
        result.quote = metadata.quote;
        result.hasQuote = metadata.hasQuote;
        result.createdAtMillis = orderedMessageTime(fromUserId, sdkTimeMillis);
        return result;
    };

    const QJsonArray elems = message.value(QStringLiteral("message_elem_array")).toArray();
    // Silently discard obsolete session frames from older clients. No
    // SDK callback can dispatch a session command.
    if (elems.size() == 1 && elems.first().toObject()["elem_type"].toInt() == kElemCustom) {
        const auto bytes = elems.first().toObject()["custom_elem_data"].toString().toUtf8();
        if (bytes.contains("maichat.session.relay") &&
            QJsonDocument::fromJson(bytes).object()["ns"] == "maichat.session.relay") {
            // Never infer authority from a conversation ID or a field in the frame.
            const auto sender = message["message_sender"].toString();
            if (bytes.size() <= 10000 && !sender.isEmpty() && sender != currentUserId_ &&
                message["message_conv_type"].toInt() == kConversationTypeC2C &&
                message["message_conv_id"].toString() == sender)
                emit customMessageReceived(sender, bytes);
            return;
        }
        if (bytes.contains("maichat-friend-session") &&
            QJsonDocument::fromJson(bytes).object()["namespace"] == "maichat-friend-session") return;
    }
    QList<RemoteIMMessage> toolFrames;
    for (int index = 0; index < elems.size(); ++index) {
        const auto elem = elems.at(index).toObject();
        if (elem.value(QStringLiteral("elem_type")).toInt(-1) != kElemCustom) continue;
        const QString frame = toolFrameData(elem);
        if (frame.isEmpty()) continue;
        auto value = baseMessage(index);
        value.hasToolFrame = true;
        value.toolFrameJson = frame;
        value.toolFrameGeneration = profileSession_;
        toolFrames.append(value);
    }
    if (!toolFrames.isEmpty()) {
        emitReceivedMessages(toolFrames, true, currentAccount());
        return;
    }
    for (const QJsonValue& value : elems) {
        const QJsonObject elem = value.toObject();
        if (elem.value(QStringLiteral("elem_type")).toInt(-1) != kElemCustom) continue;
        RemoteIMActivitySignal signal;
        if (parseActivityData(elem.value(QStringLiteral("custom_elem_data")).toString(), &signal)) {
            emit activityReceived(fromUserId, signal);
            return;
        }
    }

    // 图片/文件 + 配文合并成「一条」消息：先取第一条非空文本作为附件配文，
    // 附件与配文共用同一条 RemoteIMMessage（稳定 id 锚定在附件元素上），
    // 使 SDK 重投保持相同 id，本地库不会把配文当成独立文本重复入库。
    int captionElemIndex = -1;
    int firstAttachmentIndex = -1;
    QString caption;
    bool hasAttachment = false;
    for (int i = 0; i < elems.size(); ++i) {
        const QJsonObject elem = elems.at(i).toObject();
        const int elemType = elem.value(QStringLiteral("elem_type")).toInt(-1);
        if (elemType == kElemImage) {
            hasAttachment = true;
            if (firstAttachmentIndex < 0) firstAttachmentIndex = i;
        } else if (elemType == kElemFile || elemType == kElemVideo || elemType == kElemSound) {
            hasAttachment = true;
            if (firstAttachmentIndex < 0) firstAttachmentIndex = i;
        } else if (elemType == kElemText && captionElemIndex < 0) {
            const QString content = elem.value(QStringLiteral("text_elem_content")).toString();
            if (!content.trimmed().isEmpty()) {
                caption = content;
                captionElemIndex = i;
            }
        }
    }
    const QString attachmentCaption = hasAttachment ? caption : QString();
    // 排版来自元数据，不从元素顺序推：元素顺序永远是「附件在前」，
    // 那是为了不让旧客户端丢附件。
    const bool attachmentCaptionAbove = hasAttachment && metadata.captionAbove;

    const quint64 ingressSession = profileSession_;
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto announce = [self, ingressSession](const RemoteIMMessage& value) -> quint64 {
        if (!self || !self->connected_ || self->profileSession_ != ingressSession) return 0;
        const quint64 id = ++self->liveIngressId_;
        emit self->liveMessageAnnounced(id, value, self->currentRawSequence_, self->currentRawGeneration_);
        return self && self->profileSession_ == ingressSession && self->connected_ ? id : 0;
    };
    const auto ready = [self, ingressSession](quint64 id, const RemoteIMMessage& value) {
        if (!self || self->profileSession_ != ingressSession || !self->connected_) return false;
        emit self->liveMessageReady(id, value);
        return self && self->profileSession_ == ingressSession && self->connected_;
    };
    QList<RemoteIMMessage> received;
    bool captionConsumed = false;
    for (int elemIndex = 0; elemIndex < elems.size(); ++elemIndex) {
        const QJsonObject elem = elems.at(elemIndex).toObject();
        const int elemType = elem.value(QStringLiteral("elem_type")).toInt(-1);
        if (elemType == kElemText) {
            // 已并入附件的配文不再作为独立文本消息重复投递。
            if (hasAttachment && elemIndex == captionElemIndex) continue;
            const QString text = elem.value(QStringLiteral("text_elem_content")).toString();
            if (text.trimmed().isEmpty()) continue;
            RemoteIMMessage textMessage = baseMessage(elemIndex);
            textMessage.text = text;
            if (metadata.conversation)
                textMessage.conversationTurn = QString::fromStdString(metadata.conversation->turnId);
            if (metadata.hasApprovalRequest) {
                textMessage.approvalRequest = metadata.approvalRequest;
                textMessage.hasApprovalRequest = true;
            }
            if (metadata.hasApprovalDecision) {
                textMessage.approvalDecision = metadata.approvalDecision;
                textMessage.hasApprovalDecision = true;
            }
            const auto ingressId = announce(textMessage);
            if (!ingressId || !ready(ingressId, textMessage)) return;
            received.append(textMessage);
            continue;
        }
        // An original image can arrive as a native file. Match the exact
        // SDK name and byte count, then consume it once in the image path.
        const auto originalImage = [&] {
            if (elemType != kElemFile || elemIndex != firstAttachmentIndex || cloud.size() > 1000 ||
                meta["namespace"] != kMetadataNamespace || meta["version"].toInt() != kMetadataVersion ||
                (meta["origin"] != "machine" && meta["origin"] != "human")) return false;
            const auto info = meta["attachment"].toObject();
            const auto name = elem["file_elem_file_name"].toString();
            const auto bytes = elem["file_elem_file_size"].toInteger(-1);
            return info["kind"] == "image" && info["name"] == name && info["size"].toInteger() == bytes &&
                   IMMetadata::validFile(name, bytes, "image");
        }();
        if (elemType == kElemImage || originalImage) {
            const QString localPath = (originalImage ? elem["file_elem_file_path"] : elem["image_elem_orig_path"])
                                          .toString().trimmed();
            const int width = originalImage ? 0 : elem["image_elem_orig_pic_width"].toInt();
            const int height = originalImage ? 0 : elem["image_elem_orig_pic_height"].toInt();
            const qint64 sizeBytes = (originalImage ? elem["file_elem_file_size"] : elem["image_elem_orig_pic_size"])
                                         .toInteger();
            RemoteIMMessage imageMessage = baseMessage(elemIndex);
            imageMessage.hasImage = true;
            imageMessage.image = RemoteIMImageAttachment{localPath, width, height, sizeBytes};
            if (!attachmentCaption.isEmpty() && !captionConsumed) {
                imageMessage.text = attachmentCaption;
                imageMessage.captionAbove = attachmentCaptionAbove;
                captionConsumed = true;
            }
            const auto ingressId = announce(imageMessage);
            if (!ingressId) return;
            if (!localPath.isEmpty()) {
                if (imageMessage.text.trimmed().isEmpty())
                    imageMessage.text = QStringLiteral("[图片消息] ") + QFileInfo(localPath).fileName();
                if (!ready(ingressId, imageMessage)) return;
                received.append(imageMessage);
                continue;
            }
            const QString url = originalImage ? elem["file_elem_url"].toString().trimmed() : firstNonEmpty(elem, {
                QStringLiteral("image_elem_large_url"),
                QStringLiteral("image_elem_orig_url"),
                QStringLiteral("image_elem_thumb_url")
            });
            if (!url.isEmpty()) handleIncomingImageUrl(imageMessage, url, /*live=*/true, ingressId);
            else rejectLiveIngress(ingressId, ingressSession);
            if (!self || self->profileSession_ != ingressSession) return;
            continue;
        }
        if (elemType == kElemSound) {
            const QString localPath = elem.value(QStringLiteral("sound_elem_file_path")).toString().trimmed();
            const QString url = elem.value(QStringLiteral("sound_elem_url")).toString().trimmed();
            const int duration = elem.value(QStringLiteral("sound_elem_file_time")).toInt(0);
            RemoteIMMessage voiceMessage = baseMessage(elemIndex);
            voiceMessage.hasVoice = true;
            if (!attachmentCaption.isEmpty() && !captionConsumed) {
                voiceMessage.text = attachmentCaption;
                voiceMessage.captionAbove = attachmentCaptionAbove;
                captionConsumed = true;
            } else {
                voiceMessage.text = QStringLiteral("[语音消息]");
            }
            voiceMessage.voice = RemoteIMVoiceAttachment{localPath, duration > 0 ? duration : 1};
            const auto ingressId = announce(voiceMessage);
            if (!ingressId) return;
            if (!localPath.isEmpty()) {
                if (!ready(ingressId, voiceMessage)) return;
                received.append(voiceMessage);
            } else if (!url.isEmpty()) {
                handleIncomingVoiceUrl(voiceMessage, url, /*live=*/true, ingressId);
            } else rejectLiveIngress(ingressId, ingressSession);
            if (!self || self->profileSession_ != ingressSession) return;
            continue;
        }
        if (elemType == kElemVideo) {
            const QString videoUrl = elem.value(QStringLiteral("video_elem_video_url")).toString().trimmed();
            const QString coverUrl = elem.value(QStringLiteral("video_elem_image_url")).toString().trimmed();
            const QString localPath = elem.value(QStringLiteral("video_elem_video_path")).toString().trimmed();
            const int duration = elem.value(QStringLiteral("video_elem_video_duration")).toInt(0);
            const qint64 sizeBytes =
                static_cast<qint64>(elem.value(QStringLiteral("video_elem_video_size")).toDouble(0));
            const QString displayName = videoDisplayName(elem);
            RemoteIMMessage videoMessage = baseMessage(elemIndex);
            videoMessage.hasVideo = true;
            if (!attachmentCaption.isEmpty() && !captionConsumed) {
                videoMessage.text = attachmentCaption;
                videoMessage.captionAbove = attachmentCaptionAbove;
                captionConsumed = true;
            } else {
                videoMessage.text = QStringLiteral("[视频消息] ") + displayName;
            }
            videoMessage.video = RemoteIMVideoAttachment{localPath, displayName, QString(), duration, sizeBytes};
            const auto ingressId = announce(videoMessage);
            if (!ingressId) return;
            if (!localPath.isEmpty()) {
                if (!ready(ingressId, videoMessage)) return;
                received.append(videoMessage);
            } else if (!videoUrl.isEmpty()) {
                handleIncomingVideoUrls(videoMessage, videoUrl, coverUrl, /*live=*/true, ingressId);
            } else rejectLiveIngress(ingressId, ingressSession);
            if (!self || self->profileSession_ != ingressSession) return;
            continue;
        }
        if (elemType == kElemFile) {
            const QString fileName = firstNonEmpty(elem, {
                QStringLiteral("file_elem_file_name"),
                QStringLiteral("file_elem_file_path")
            });
            const QString displayName = fileDisplayName(fileName);
            const QString localPath = elem.value(QStringLiteral("file_elem_file_path")).toString().trimmed();
            const qint64 sizeBytes = static_cast<qint64>(elem.value(QStringLiteral("file_elem_file_size")).toDouble(0));
            RemoteIMMessage fileMessage = baseMessage(elemIndex);
            fileMessage.hasFile = true;
            if (!attachmentCaption.isEmpty() && !captionConsumed) {
                fileMessage.text = attachmentCaption;
                fileMessage.captionAbove = attachmentCaptionAbove;
                captionConsumed = true;
            } else {
                fileMessage.text = QStringLiteral("[文件消息] ") + displayName;
            }
            fileMessage.file = RemoteIMFileAttachment{localPath, displayName, mimeTypeForFileName(displayName), sizeBytes};
            const auto ingressId = announce(fileMessage);
            if (!ingressId) return;
            if (!localPath.isEmpty()) {
                fileMessage.file =
                    RemoteIMFileAttachment{localPath, displayName, mimeTypeForFileName(displayName), sizeBytes};
                if (!ready(ingressId, fileMessage)) return;
                received.append(fileMessage);
                continue;
            }
            const QString url = elem.value(QStringLiteral("file_elem_url")).toString().trimmed();
            if (!url.isEmpty()) {
                fileMessage.file =
                    RemoteIMFileAttachment{QString(), displayName, mimeTypeForFileName(displayName), sizeBytes};
                handleIncomingFileUrl(fileMessage, url, /*live=*/true, ingressId);
            } else rejectLiveIngress(ingressId, ingressSession);
            if (!self || self->profileSession_ != ingressSession) return;
        }
    }
    // 把「收到哪些元素类型」与「产出几条消息」一起记下来：某个 elem_type 没有
    // 对应分支时，这两个数字会对不上——语音收不到那次，正是缺这条日志才只能读代码。
    QStringList elemTypes;
    for (const QJsonValue& value : elems) {
        elemTypes << QString::number(value.toObject().value(QStringLiteral("elem_type")).toInt(-1));
    }
    qInfo().noquote()
        << QStringLiteral("[im] recv live: from=%1 id=%2 elems=[%3] -> %4 messages%5")
               .arg(fromUserId, sdkId, elemTypes.join(QLatin1Char(',')))
               .arg(received.size())
               .arg(received.isEmpty() && !elems.isEmpty()
                        ? QStringLiteral("  <- elems produced no message; "
                                         "an elem_type branch may be missing")
                        : QString());
    emitReceivedMessages(received, /*live=*/true);
}

void TimSdkRemoteIMClient::fetchAttachment(const QString& url, const QString& targetPath, qint64 maximumBytes,
                                           std::function<void(DesktopCurlAttachmentResult)> completion) {
    if (QThread::currentThread() != thread()) {
        const QPointer<TimSdkRemoteIMClient> self(this);
        if (!self) return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, url, targetPath, maximumBytes, completion = std::move(completion)]() mutable {
                if (self) self->fetchAttachment(url, targetPath, maximumBytes, std::move(completion));
            },
            Qt::QueuedConnection);
        return;
    }
    const QUrl location(url);
    const auto canceled = downloadsCanceled_;
    const QByteArray caPem = attachmentCaPem_;
    auto* watcher = new QFutureWatcher<DesktopCurlAttachmentResult>(this);
    connect(watcher, &QFutureWatcher<DesktopCurlAttachmentResult>::finished, this,
            [watcher, completion = std::move(completion)]() mutable {
                DesktopCurlAttachmentResult result = watcher->result();
                watcher->deleteLater();
                completion(result);
            });
    watcher->setFuture(QtConcurrent::run([location, targetPath, maximumBytes, caPem, canceled] {
        return DesktopCurlAttachmentDownload::perform(location, targetPath, maximumBytes, caPem, canceled);
    }));
}

void TimSdkRemoteIMClient::handleIncomingImageUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId) {
    const QString targetPath = cacheImagePathForUrl(url);
    message.image.localPath = targetPath;
    if (message.text.trimmed().isEmpty())
        message.text = QStringLiteral("[图片消息] ") + QFileInfo(targetPath).fileName();
    const auto origin = currentAccount();
    const auto profileSession = profileSession_;
    if (QFileInfo(targetPath).isFile() && QFileInfo(targetPath).isReadable()) {
        deliverIncomingMessage(message, live, origin, ingressId, profileSession);
        return;
    }
    fetchAttachment(url, targetPath, kMaximumImageBytes,
                    [this, message, live, origin, ingressId, profileSession](DesktopCurlAttachmentResult result) {
        if (currentAccount() != origin || !connected_ || profileSession_ != profileSession) return;
        if (!result.ok()) {
            rejectLiveIngress(ingressId, profileSession);
            qWarning() << "[im] image download failed:" << int(result.status) << result.transferCode;
            return;
        }
        deliverIncomingMessage(message, live, origin, ingressId, profileSession);
    });
}

// 作用：将 SDK 文件地址与原消息附件绑定并处理下载状态。
void TimSdkRemoteIMClient::handleIncomingFileUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId) {
    // 账号标签在**发起时**捕获，跟着这次下载走。回调里再取「当前账号」是错的：
    // 下载完成时用户可能已经换号，那样旧账号的附件会被算到新账号头上。
    const RemoteDiagnostics::AccountTag origin = currentAccount();
    const auto profileSession = profileSession_;
    recordAttachmentPhase(origin, message, RemoteDiagnostics::AttachmentPhase::MetadataReceived);

    const QString targetPath = cacheFilePathForUrl(url, message.file.fileName);
    message.file.localPath = targetPath;
    if (QFileInfo(targetPath).isFile() && QFileInfo(targetPath).isReadable()) {
        recordAttachmentPhase(origin, message, RemoteDiagnostics::AttachmentPhase::CacheHit);
        // 缓存命中也要走同一套判定：真的发出去才算交付。
        const QPointer<TimSdkRemoteIMClient> self(this);
        const bool delivered = deliverIncomingMessage(message, live, origin, ingressId, profileSession);
        if (!self) return;
        recordAttachmentPhase(origin, message, delivered ? RemoteDiagnostics::AttachmentPhase::Delivered
                                                        : RemoteDiagnostics::AttachmentPhase::DroppedForAccountSwitch);
        return;
    }

    recordAttachmentPhase(origin, message, RemoteDiagnostics::AttachmentPhase::DownloadStarted);
    fetchAttachment(url, targetPath, kMaximumFileBytes,
                    [this, message, live, origin, ingressId, profileSession](DesktopCurlAttachmentResult result) {
        if (currentAccount() != origin || profileSession_ != profileSession) {
            recordAttachmentPhase(origin, message,
                                  RemoteDiagnostics::AttachmentPhase::DroppedForAccountSwitch);
            return;
        }
        if (result.status == DesktopCurlAttachmentResult::Status::WriteError) {
            rejectLiveIngress(ingressId, profileSession);
            recordAttachmentPhase(origin, message,
                                  RemoteDiagnostics::AttachmentPhase::WriteFailed);
            return;
        }
        if (!result.ok() || !connected_) {
            rejectLiveIngress(ingressId, profileSession);
            recordAttachmentPhase(origin, message,
                                  RemoteDiagnostics::AttachmentPhase::DownloadFailed,
                                  result.transferCode);
            qWarning() << "[im] attachment download failed:" << int(result.status)
                       << result.transferCode;
            return;
        }
        const QPointer<TimSdkRemoteIMClient> self(this);
        const bool delivered = deliverIncomingMessage(message, live, origin, ingressId, profileSession);
        if (!self) return;
        recordAttachmentPhase(origin, message, delivered ? RemoteDiagnostics::AttachmentPhase::Delivered
                                                        : RemoteDiagnostics::AttachmentPhase::DroppedForAccountSwitch);
    });
}

// 视频和封面分别下载，交付以同一条消息的媒体状态更新，而不是再插入一条新消息。
// 下载期间若账号切换，旧回调只能丢弃，不能把旧账号附件写入当前会话。
void TimSdkRemoteIMClient::handleIncomingVideoUrls(RemoteIMMessage message,
                                                   const QString& videoUrl,
                                                   const QString& coverUrl,
                                                   bool live, quint64 ingressId) {
    const QString videoPath = cacheVideoPathForUrl(videoUrl, QStringLiteral(".mp4"));
    message.video.localPath = videoPath;
    const auto origin = currentAccount();
    const auto profileSession = profileSession_;

    // 先把封面拿下来（小、快），再下视频本体。封面失败只是没有缩略图，
    // 不能因此把整条视频消息拦住——气泡会退化成深色底 + 播放角标，仍可播放。
    // message 必须按参数传进来：如果在这里按值捕获，封面回调里补上的 coverPath
    // 改的是外层那一份，拷贝进 lambda 的那份永远是空的，封面白下了。
    const auto fetchVideo = [this, videoUrl, videoPath, live, origin, ingressId, profileSession](RemoteIMMessage message) {
        if (currentAccount() != origin || !connected_ || profileSession_ != profileSession) return;
        if (QFileInfo(videoPath).isFile() && QFileInfo(videoPath).isReadable()) {
            deliverIncomingMessage(message, live, origin, ingressId, profileSession);
            return;
        }
        fetchAttachment(videoUrl, videoPath, kMaximumVideoBytes,
                        [this, message, live, origin, ingressId, profileSession](DesktopCurlAttachmentResult result) {
            if (currentAccount() != origin || !connected_ || profileSession_ != profileSession) return;
            if (!result.ok()) {
                rejectLiveIngress(ingressId, profileSession);
                qWarning() << "[im] video download failed:" << int(result.status)
                           << result.transferCode;
                return;
            }
            deliverIncomingMessage(message, live, origin, ingressId, profileSession);
        });
    };

    if (coverUrl.trimmed().isEmpty()) {
        fetchVideo(message);
        return;
    }
    const QString coverPath = cacheVideoPathForUrl(coverUrl, QStringLiteral(".jpg"));
    if (QFileInfo(coverPath).isFile() && QFileInfo(coverPath).isReadable()) {
        message.video.coverPath = coverPath;
        fetchVideo(message);
        return;
    }
    fetchAttachment(coverUrl, coverPath, kMaximumVideoCoverBytes,
                    [this, origin, coverPath, message, fetchVideo, profileSession](DesktopCurlAttachmentResult result) mutable {
        if (currentAccount() != origin || !connected_ || profileSession_ != profileSession) return;
        if (result.ok()) message.video.coverPath = coverPath;
        fetchVideo(message);
    });
}

void TimSdkRemoteIMClient::handleIncomingVoiceUrl(RemoteIMMessage message, const QString& url, bool live, quint64 ingressId) {
    const QString targetPath = cacheVoicePathForUrl(url);
    message.voice.localPath = targetPath;
    const auto origin = currentAccount();
    const auto profileSession = profileSession_;
    if (QFileInfo(targetPath).isFile() && QFileInfo(targetPath).isReadable()) {
        deliverIncomingMessage(message, live, origin, ingressId, profileSession);
        return;
    }
    fetchAttachment(url, targetPath, kMaximumVoiceBytes,
                    [this, message, live, origin, ingressId, profileSession](DesktopCurlAttachmentResult result) {
        if (currentAccount() != origin || !connected_ || profileSession_ != profileSession) return;
        if (!result.ok()) {
            rejectLiveIngress(ingressId, profileSession);
            qWarning() << "[im] voice download failed:" << int(result.status)
                       << result.transferCode;
            return;
        }
        deliverIncomingMessage(message, live, origin, ingressId, profileSession);
    });
}

bool TimSdkRemoteIMClient::deliverIncomingMessage(const RemoteIMMessage& message, bool live,
                                                    const RemoteDiagnostics::AccountTag& origin,
                                                    quint64 ingressId, quint64 profileSession) {
    if (ingressId && (profileSession_ != profileSession || !connected_ || currentAccount() != origin)) return false;
    const QPointer<TimSdkRemoteIMClient> self(this);
    if (!emitReceivedMessages({message}, live, origin)) return false;
    if (live && ingressId && self && self->connected_ && self->profileSession_ == profileSession &&
        self->currentAccount() == origin) emit self->liveMessageReady(ingressId, message);
    return bool(self);
}

void TimSdkRemoteIMClient::rejectLiveIngress(quint64 ingressId, quint64 profileSession) {
    if (ingressId && connected_ && profileSession_ == profileSession)
        emit liveMessageFailed(ingressId, QStringLiteral("\u9644\u4ef6\u4e0b\u8f7d\u5931\u8d25\uff0c\u8fd9\u6761\u6d88\u606f\u6ca1\u6709\u63d0\u4ea4\u7ed9\u521b\u4f5c\u4e2d\u5fc3\u3002"));
}

RemoteDiagnostics::AccountTag TimSdkRemoteIMClient::currentAccount() const {
    return RemoteDiagnostics::AccountTag{sdkAppId_, currentUserId_};
}

void TimSdkRemoteIMClient::recordAttachmentPhase(const RemoteDiagnostics::AccountTag& account,
                                                 const RemoteIMMessage& message,
                                                 RemoteDiagnostics::AttachmentPhase phase,
                                                 int code) {
    RemoteDiagnostics::AttachmentEvent event;
    event.account = account;
    // RemoteIMMessage 没有 peerId：对端要按方向取。入站是发件人，出站是收件人。
    event.peerId = message.direction == RemoteIMMessageDirection::Incoming ? message.fromUserId
                                                                           : message.toUserId;
    event.messageId = message.id;
    // 只认完整匹配的报告名；普通附件留空，控制器据此把它们当现场元数据，
    // 而不是当成本次排障的失败证据。**不记文件名本身，也不记 URL。**
    event.requestId = RemoteDiagnostics::requestIdFromAttachmentFileName(message.file.fileName);
    event.phase = phase;
    event.code = code;
    event.atMs = QDateTime::currentMSecsSinceEpoch();
    evidence_.record(event);
}

bool TimSdkRemoteIMClient::emitReceivedMessages(const QList<RemoteIMMessage>& messages, bool live,
                                                const RemoteDiagnostics::AccountTag& origin) {
    if (messages.isEmpty()) return false;
    // 换账号之后晚到的异步结果不能进新账号的库。这条护栏放在**普通消息入口**，
    // 不只保护排障记录——否则甲的附件会静静地出现在乙的聊天里。
    // 同账号断线重连不受影响：AccountTag 只有 sdkAppId + ownerUserId，
    // 不含任何连接/会话序号。
    if (origin.isValid() && origin != currentAccount()) {
        qInfo().noquote()
            << QStringLiteral("[im] dropped %1 late message(s) from a previous account")
                   .arg(messages.size());
        return false;
    }
    if (live) {
        emit liveMessagesReceived(messages);
    } else {
        emit messagesReceived(messages);
    }
    return true;
}

void TimSdkRemoteIMClient::complete(RemoteIMCompletion completion, int code, const QString& description) {
    if (!completion) return;
    completion(code == 0,
               code == 0 ? QString()
                         : (description.isEmpty() ? QStringLiteral("IM SDK 操作失败：%1").arg(code) : description));
}

QString TimSdkRemoteIMClient::compactJson(const QJsonObject& object) {
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

namespace {
// Querying never calls the live ingestion path. In particular a history
// query cannot acknowledge a Session, download a file or execute a command.
std::optional<IM::ReceivedMessage> historyPreview(const QJsonObject& raw, int type,
                                                   const QString& peer, const QString& owner) {
    const auto id = sdkMessageId(raw);
    const auto from = raw["message_is_from_self"].toBool() ? owner : raw["message_sender"].toString();
    if (id.isEmpty() || from.isEmpty() || (type == kConversationTypeC2C && from != peer && from != owner) ||
        (raw.contains("message_conv_type") && raw["message_conv_type"].toInt()!=type) ||
        (raw.contains("message_conv_id") && raw["message_conv_id"].toString()!=peer)) return {};
    const auto cloud = raw[QString::fromLatin1(kCloudCustomDataKey)].toString().toUtf8();
    const auto meta = QJsonDocument::fromJson(cloud).object();
    if (meta.contains("studio") || (meta.isEmpty() && cloud.contains("\"studio\""))) return {};
    IM::ReceivedMessage result;
    result.sender = from.toStdString();
    if (type==kConversationTypeGroup) result.groupID=peer.toStdString();
    else result.receiver=(owner==from ? peer : owner).toStdString();
    result.timestampMillis=messageTimeMillis(raw);
    if (raw["message_status"].toInt() == kMessageRevoked) {
        result.recalled = true;
        result.messageID = sdkElemMessageId(id, 0).toStdString();
        return result;
    }
    const auto metadata=messageMetadata(raw);
    auto& content=result.content;
    content.captionAbove=metadata.captionAbove;
    if (metadata.hasQuote) content.quote=IM::Quote{metadata.quote.msgId.toStdString(),
        metadata.quote.senderId.toStdString(),metadata.quote.digest.toStdString(),metadata.quote.kind.toStdString()};
    const auto elements=raw["message_elem_array"].toArray();
    int primary=-1;
    for (qsizetype index=0; index<elements.size(); ++index) {
        const auto element=elements[index].toObject();
        const auto kind=element["elem_type"].toInt(-1);
        if (kind==kElemCustom) return {}; // includes relay, tool and activity packets
        if (kind==kElemText) {
            const auto text=element["text_elem_content"].toString();
            if (RemoteDesktopSignals::isSignalText(text)) return {};
            if (!text.isEmpty()) {
                if (primary<0) primary=int(index);
                if (!content.text.empty()) content.text+="\n";
                content.text+=text.toStdString();
            }
        } else if (kind==kElemImage || kind==kElemFile || kind==kElemSound || kind==kElemVideo) {
            if (content.kind!=IM::MessageKind::Text) continue;
            primary=int(index);
            if (kind==kElemFile) {
                const auto info=meta["attachment"].toObject();
                const auto name=element["file_elem_file_name"].toString();
                const auto size=element["file_elem_file_size"].toInteger();
                const bool image=meta["namespace"]==kMetadataNamespace && meta["version"].toInt()==kMetadataVersion &&
                    (meta["origin"]=="human" || meta["origin"]=="machine") && cloud.size()<=1000 &&
                    info["kind"]=="image" && info["name"]==name && info["size"].toInteger()==size &&
                    IMMetadata::validFile(name,size,"image");
                content.kind=image?IM::MessageKind::Image:IM::MessageKind::File;
                content.fileName=name.toStdString();
                content.sizeBytes=qMax<qint64>(0,size);
            } else if (kind==kElemImage) {
                content.kind=IM::MessageKind::Image;
                content.sizeBytes=qMax<qint64>(0,element["image_elem_orig_pic_size"].toInteger());
            } else if (kind==kElemVideo) {
                content.kind=IM::MessageKind::Video;
                content.duration=qMax(0,element["video_elem_video_duration"].toInt());
            } else {
                content.kind=IM::MessageKind::Sound;
                content.duration=qMax(0,element["sound_elem_file_time"].toInt());
            }
        }
    }
    if (primary<0) return {};
    result.messageID=sdkElemMessageId(id,primary).toStdString();
    return result;
}

template<class T>
void queryFailed(const IM::ValueCallback<T>& cb,IM::SendError error=IM::SendError::Unavailable) {
    if (cb.OnError) cb.OnError(error,error==IM::SendError::InvalidArgument?"invalid_cursor":"query_failed");
}
}

bool TimSdkRemoteIMClient::supportsRecall() const {
    return connected_ && api_->hasRecallAPI();
}

// The SDK sends a locator, not a message ID. Resolve it in its own conversation
// without replaying the returned message through the live receive pipeline.
void TimSdkRemoteIMClient::locateRecalledMessages(const QString& payload) {
    const auto locators = QJsonDocument::fromJson(payload.toUtf8()).array();
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation = profileSession_;
    for (const auto& value : locators) {
        const auto locator = value.toObject();
        const auto room = locator["message_locator_conv_id"].toString();
        const int type = locator["message_locator_conv_type"].toInt();
        if (room.isEmpty() || (type != kConversationTypeC2C && type != kConversationTypeGroup)) continue;
        const auto query = QString::fromUtf8(QJsonDocument(QJsonArray{locator}).toJson(QJsonDocument::Compact));
        api_->recallRequest(TimSdkApi::RecallOperation::Locate, room, type, query,
            [self, generation, room, type](int code, const QString&, const QString& data) {
                if (code || !self) return;
                QMetaObject::invokeMethod(self, [=] {
                    if (!self || !self->connected_ || self->profileSession_ != generation) return;
                    const auto rows = QJsonDocument::fromJson(data.toUtf8()).array();
                    if (rows.size() != 1) return;
                    const auto row = rows.first().toObject();
                    if (row["message_conv_type"] == type && row["message_conv_id"] == room)
                        self->notifyRecalled(row);
                }, Qt::QueuedConnection);
            });
    }
}

void TimSdkRemoteIMClient::notifyRecalled(const QJsonObject& row) {
    const auto room = row["message_conv_id"].toString();
    const int type = row["message_conv_type"].toInt();
    const auto id = sdkMessageId(row);
    if (room.isEmpty() || id.isEmpty() || (type != kConversationTypeGroup && type != kConversationTypeC2C)) return;
    emit messageRecalled(sdkElemMessageId(id, 0), type == kConversationTypeC2C ? room : QString(),
                         type == kConversationTypeGroup ? room : QString());
}

void TimSdkRemoteIMClient::recallMessage(const QString& peer, const QString& group, const QString& id,
                                       RemoteIMCompletion done) {
    const auto split = id.lastIndexOf('#');
    const auto sdkId = id.left(split);
    const auto room = group.isEmpty() ? peer : group;
    const int type = group.isEmpty() ? kConversationTypeC2C : kConversationTypeGroup;
    const auto fail = [done] { if (done) done(false, tr("未能撤回消息，请检查网络和发送时间")); };
    if (!supportsRecall() || peer.isEmpty() == group.isEmpty() || split <= 0 || split > 512) {
        fail(); return;
    }
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation = profileSession_;
    const auto query = QString::fromUtf8(QJsonDocument(QJsonArray{sdkId}).toJson(QJsonDocument::Compact));
    api_->receiptRequest(TimSdkApi::ReceiptOperation::Find, query, [=](int code, const QString&, const QString& data) {
        if (!self) return;
        QMetaObject::invokeMethod(self, [=] {
            if (!self || !self->connected_ || self->profileSession_ != generation) return;
            const auto rows = QJsonDocument::fromJson(data.toUtf8()).array();
            const auto row = rows.size() == 1 ? rows.first().toObject() : QJsonObject();
            // This is an ordinary message lookup, independent of read-receipt opt-in.
            if (code || sdkMessageId(row) != sdkId || row["message_conv_type"] != type ||
                row["message_conv_id"] != room || row["message_sender"] != self->currentUserId_ ||
                !row["message_is_from_self"].toBool() || row["message_status"].toInt() != kMessageSendSuccess ||
                !historyPreview(row, type, room, self->currentUserId_)) {
                fail(); return;
            }
            self->api_->recallRequest(TimSdkApi::RecallOperation::Revoke, room, type, compactJson(row),
                [=](int result, const QString&, const QString&) {
                    if (self) QMetaObject::invokeMethod(self, [=] {
                        if (!self || !self->connected_ || self->profileSession_ != generation) return;
                        if (result) fail();
                        else if (done) done(true, {});
                    }, Qt::QueuedConnection);
                });
        }, Qt::QueuedConnection);
    });
}

void TimSdkRemoteIMClient::rememberReceiptTarget(const QJsonObject& raw) {
    const int type = raw["message_conv_type"].toInt();
    const QString room = raw["message_conv_id"].toString();
    if (!connected_ || !api_->hasReceiptAPI() || room.isEmpty() ||
        (type != kConversationTypeC2C && type != kConversationTypeGroup) ||
        raw["message_has_sent_receipt"].toBool() || raw["message_is_from_self"].toBool() ||
        raw["message_sender"] == currentUserId_ || raw["message_msg_id"].toString().isEmpty()) return;
    const auto preview = historyPreview(raw, type, room, currentUserId_);
    if (!preview || supportsReadReceipt(preview->messageID)) return;
    receiptTargets_.insert(QString::fromStdString(preview->messageID), new ReceiptTarget{room, type});
}

bool TimSdkRemoteIMClient::supportsReadReceipt(const std::string& id) const {
    return connected_ && !receiptTargets_.isEmpty() && receiptTargets_.contains(QString::fromStdString(id));
}

// TIM requires full local SDK messages, not MaiChat's per-element identifiers.
// Look up only this request and never pass the rows through live ingestion.
void TimSdkRemoteIMClient::resolveReceiptMessages(const std::vector<std::string>& ids, bool outgoing,
                                                  IM::ValueCallback<QJsonArray> cb) {
    if (!connected_) return queryFailed(cb);
    if (!api_->hasReceiptAPI()) return IM::unsupported(cb);
    if (ids.empty() || ids.size() > 100) return queryFailed(cb, IM::SendError::InvalidArgument);
    QJsonArray lookup;
    for (const auto& id : ids) {
        const auto local = QString::fromStdString(id);
        const auto split = local.lastIndexOf('#');
        if (split <= 0 || split > 512 || lookup.contains(local.left(split)))
            return queryFailed(cb, IM::SendError::InvalidArgument);
        lookup.append(local.left(split));
    }
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation = profileSession_;
    api_->receiptRequest(TimSdkApi::ReceiptOperation::Find, QString::fromUtf8(QJsonDocument(lookup).toJson(QJsonDocument::Compact)),
        [=](int code, const QString&, const QString& data) {
            if (!self) return;
            QMetaObject::invokeMethod(self, [=] {
                if (!self || !self->connected_ || generation != self->profileSession_) return;
                const auto rows = QJsonDocument::fromJson(data.toUtf8()).array();
                if (code || rows.size() != lookup.size()) return queryFailed(cb);
                QHash<QString, QJsonObject> byID;
                const auto room = rows.first().toObject()["message_conv_id"].toString();
                const int type = rows.first().toObject()["message_conv_type"].toInt();
                if (room.isEmpty() || (type != kConversationTypeC2C && type != kConversationTypeGroup))
                    return queryFailed(cb);
                for (const auto& row : rows) {
                    const auto raw = row.toObject();
                    const auto sender = raw["message_sender"].toString();
                    if (raw["message_conv_id"] != room || raw["message_conv_type"] != type ||
                        raw["message_status"].toInt() != kMessageSendSuccess || sender.isEmpty() ||
                        (sender == self->currentUserId_) != outgoing ||
                        raw["message_is_from_self"].toBool() != outgoing ||
                        !raw["message_need_read_receipt"].toBool()) return queryFailed(cb);
                    const auto preview = historyPreview(raw, type, room, self->currentUserId_);
                    if (!preview || raw["message_msg_id"].toString().isEmpty()) return queryFailed(cb);
                    byID.insert(QString::fromStdString(preview->messageID), raw);
                }
                QJsonArray ordered;
                for (const auto& id : ids) {
                    const auto key = QString::fromStdString(id);
                    if (!byID.contains(key)) return queryFailed(cb, IM::SendError::InvalidArgument);
                    ordered.append(byID.value(key));
                }
                if (cb.OnSuccess) cb.OnSuccess(ordered);
            });
        });
}

void TimSdkRemoteIMClient::sendReadReceipts(const std::string& peer, const std::string& group,
                                            const std::string& through, IM::ValueCallback<bool> cb) {
    if (peer.empty() == group.empty()) return queryFailed(cb, IM::SendError::InvalidArgument);
    if (!connected_ || !api_->hasReceiptAPI()) return IM::unsupported(cb);
    const auto room = QString::fromStdString(group.empty() ? peer : group);
    const int type = group.empty() ? kConversationTypeC2C : kConversationTypeGroup;
    // This provider acknowledges individual requested messages. Do not
    // synthesize receipts for history or clear a conversation's unread count.
    const auto key = QString::fromStdString(through);
    const auto* target = receiptTargets_.object(key);
    if (!target || target->room != room || target->type != type)
        return queryFailed(cb, IM::SendError::InvalidArgument);
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation = profileSession_;
    resolveReceiptMessages({through}, false, {[=](const QJsonArray& messages) {
        const auto raw = messages.first().toObject();
        if (raw["message_conv_id"] != room || raw["message_conv_type"] != type)
            return queryFailed(cb, IM::SendError::InvalidArgument);
        const auto complete = [=](int code, const QString&, const QString&) {
            if (!self) return;
            QMetaObject::invokeMethod(self, [=] {
                if (!self || !self->connected_ || generation != self->profileSession_) return;
                if (code) return queryFailed(cb);
                self->receiptTargets_.remove(key);
                if (cb.OnSuccess) cb.OnSuccess(true);
            });
        };
        if (raw["message_has_sent_receipt"].toBool()) return complete(0, {}, {});
        self->api_->receiptRequest(TimSdkApi::ReceiptOperation::Send,
            QString::fromUtf8(QJsonDocument(messages).toJson(QJsonDocument::Compact)), complete);
    }, cb.OnError});
}

void TimSdkRemoteIMClient::queryReadReceipts(const std::vector<std::string>& ids,
                                             IM::ValueCallback<std::vector<IM::MessageReadReceipt>> cb) {
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation = profileSession_;
    resolveReceiptMessages(ids, true, {[=](const QJsonArray& messages) {
        const auto room = messages.first().toObject()["message_conv_id"].toString();
        const int type = messages.first().toObject()["message_conv_type"].toInt();
        QStringList sdkIDs;
        for (const auto& message : messages) sdkIDs.append(message.toObject()["message_msg_id"].toString());
        self->api_->receiptRequest(TimSdkApi::ReceiptOperation::Query,
            QString::fromUtf8(QJsonDocument(messages).toJson(QJsonDocument::Compact)),
            [=](int code, const QString&, const QString& data) {
                if (!self) return;
                QMetaObject::invokeMethod(self, [=] {
                    if (!self || !self->connected_ || self->profileSession_ != generation) return;
                    const auto rows = QJsonDocument::fromJson(data.toUtf8()).array();
                    if (code || rows.size() != sdkIDs.size()) return queryFailed(cb);
                    std::vector<IM::MessageReadReceipt> receipts(ids.size());
                    for (const auto& value : rows) {
                        const auto row = value.toObject();
                        const auto index = sdkIDs.indexOf(row["msg_receipt_msg_id"].toString());
                        // An empty SDK id describes the whole conversation. Do not
                        // turn that into a per-message read timestamp.
                        if (index < 0 || !receipts[index].messageID.empty() ||
                            row["msg_receipt_conv_type"] != type || row["msg_receipt_conv_id"] != room)
                            return queryFailed(cb);
                        auto& receipt = receipts[index];
                        receipt.messageID = ids[index];
                        if (type == kConversationTypeGroup) {
                            const auto count = row["msg_receipt_read_count"].toInteger(-1);
                            if (count < 0) return queryFailed(cb);
                            receipt.readCount = count;
                        } else {
                            if (!row["msg_receipt_is_peer_read"].isBool()) return queryFailed(cb);
                            const auto time = row.value("msg_receipt_time_stamp");
                            const auto seconds = time.isUndefined() ? 0 : time.toInteger(-1);
                            if (seconds < 0 || seconds > std::numeric_limits<qint64>::max() / 1000)
                                return queryFailed(cb);
                            receipt.readCount = row["msg_receipt_is_peer_read"].toBool() ? 1 : 0;
                            if (receipt.readCount) receipt.readAtMillis = seconds * 1000;
                        }
                    }
                    if (cb.OnSuccess) cb.OnSuccess(receipts);
                });
            });
    }, cb.OnError});
}

void TimSdkRemoteIMClient::queryHistory(const IM::HistoryOption& option,
                                        IM::ValueCallback<IM::Page<IM::ReceivedMessage>> cb) {
    if (!connected_) return queryFailed(cb);
    const bool group=!option.groupID.empty();
    if (option.userID.empty()==option.groupID.empty() || option.count<1 || option.count>100)
        return queryFailed(cb,IM::SendError::InvalidArgument);
    const auto peer=QString::fromStdString(group?option.groupID:option.userID);
    const auto room=(group?"group:":"direct:")+peer;
    const int type=group?kConversationTypeGroup:kConversationTypeC2C;
    QJsonObject request{{"msg_getmsglist_param_count",int(option.count)},{"msg_getmsglist_param_is_ramble",true},
                        {"msg_getmsglist_param_is_forward",false}};
    if (!option.before.empty()) {
        const auto anchor=historyAnchors_.value(QString::fromStdString(option.before));
        if (anchor.conversation!=room) return queryFailed(cb,IM::SendError::InvalidArgument);
        request["msg_getmsglist_param_last_msg"]=anchor.raw;
    }
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation=profileSession_;
    api_->getMessageList(peer,type,compactJson(request),[=](int code,const QString&,const QString& payload) {
        if (!self) return;
        QMetaObject::invokeMethod(self,[=] {
            if (!self || self->profileSession_!=generation || !self->connected_) return;
            const auto doc=QJsonDocument::fromJson(payload.toUtf8());
            if (code || !doc.isArray()) return queryFailed(cb);
            const auto raw=doc.array();
            IM::Page<IM::ReceivedMessage> page;
            for (const auto& value:raw) {
                const auto message=historyPreview(value.toObject(),type,peer,self->currentUserId_);
                if (message) page.items.push_back(*message);
            }
            // Advance on raw rows so a full page of filtered control elements
            // can never prevent reaching older visible messages.
            if (raw.size()>=option.count) {
                const auto last=raw.last().toObject();
                if (sdkMessageId(last).isEmpty() || last==request["msg_getmsglist_param_last_msg"].toObject())
                    return queryFailed(cb);
                if (self->historyAnchors_.size()>=128) self->historyAnchors_.erase(self->historyAnchors_.begin());
                auto cursor=QUuid::createUuid().toString(QUuid::WithoutBraces);
                self->historyAnchors_.insert(cursor,{room,last});
                page.nextCursor=cursor.toStdString();
                page.isFinished=false;
            }
            if (cb.OnSuccess) cb.OnSuccess(page);
        },Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::queryDirectory(IM::ValueCallback<std::vector<IM::Conversation>> cb) {
    if (!connected_) return queryFailed(cb);
    const QPointer<TimSdkRemoteIMClient> self(this);
    const auto generation=profileSession_;
    api_->getConversationList([=](int code,const QString&,const QString& payload) {
        if (!self) return;
        QMetaObject::invokeMethod(self,[=] {
            if (!self || self->profileSession_!=generation || !self->connected_) return;
            const auto doc=QJsonDocument::fromJson(payload.toUtf8());
            if (code || (!doc.isArray() && !doc.object()["conversation_list_result_conv_list"].isArray()))
                return queryFailed(cb);
            const auto rows=arrayPayload(payload,{"conversation_list_result_conv_list"});
            std::vector<IM::Conversation> result;
            for (const auto& value:rows) {
                const auto row=value.toObject();
                const auto id=row["conv_id"].toString();
                const int type=row["conv_type"].toInt();
                if (id.isEmpty() || (type!=kConversationTypeGroup && type!=kConversationTypeC2C)) continue;
                const auto raw=row["conv_last_msg"].toObject();
                const auto preview=historyPreview(raw,type,id,self->currentUserId_);
                if (!raw.isEmpty() && !preview) continue;
                IM::Conversation conversation;
                conversation.conversationID=(type==kConversationTypeGroup?"group:":"direct:")+id.toStdString();
                conversation.unreadCount=qMax(0,row["conv_unread_num"].toInt());
                if (preview) conversation.lastMessage=*preview;
                result.push_back(std::move(conversation));
            }
            if (cb.OnSuccess) cb.OnSuccess(result);
        },Qt::AutoConnection);
    });
}

void TimSdkRemoteIMClient::queryConversations(const std::string& before,std::uint32_t count,
                                             IM::ValueCallback<IM::Page<IM::Conversation>> cb) {
    if (!count || count>100) return queryFailed(cb,IM::SendError::InvalidArgument);
    queryDirectory({[=](const auto& rows){
        auto first=rows.begin();
        if (!before.empty()) {
            first=std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.conversationID==before;});
            if (first==rows.end()) return queryFailed(cb,IM::SendError::InvalidArgument);
            ++first;
        }
        IM::Page<IM::Conversation> page;
        while (first!=rows.end() && page.items.size()<count) page.items.push_back(*first++);
        page.isFinished=first==rows.end();
        if (!page.isFinished) page.nextCursor=page.items.back().conversationID;
        if (cb.OnSuccess) cb.OnSuccess(page);
    },cb.OnError});
}

void TimSdkRemoteIMClient::queryTotalUnread(IM::ValueCallback<std::uint64_t> cb) {
    queryDirectory({[cb](const auto& rows) {
        std::uint64_t total=0;
        for (const auto& row:rows) total+=row.unreadCount;
        if (cb.OnSuccess) cb.OnSuccess(total);
    },cb.OnError});
}
