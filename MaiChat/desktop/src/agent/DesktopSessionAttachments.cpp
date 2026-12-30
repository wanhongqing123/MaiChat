#include "agent/DesktopSessionAttachments.h"

#include "MaiCloudDriveClient.h"
#include "ui/DesktopRasterImage.h"
#include <QBuffer>
#include "MaiCurlDownload.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QResource>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSaveFile>
#include <QMutex>
#include <QMutexLocker>
#include <QUuid>
#include <algorithm>
#include <cmath>

static QByteArray trustedRoots(const DesktopVideoCircleAccess& access) {
    if (!access.caPem.isEmpty()) return access.caPem;
    Q_INIT_RESOURCE(AuthCertificates);
    QFile resource(QStringLiteral(":/maichat/auth/cacert.pem"));
    return resource.open(QIODevice::ReadOnly) ? resource.readAll() : QByteArray();
}

namespace {

struct Call {
    QByteArray base, token, roots, proxy, host, slot, login, session, message, part;
    MaiCloudDriveOptions options{};
    explicit Call(const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room)
        : base(access.authBaseUrl.toUtf8()), token(access.accountToken.toUtf8()),
          roots(trustedRoots(access)), proxy(access.proxyUrl.toUtf8()),
          host(access.signedUploadHostSuffix.toUtf8()), slot(room.slot.toUtf8()),
          login(room.login.toUtf8()), session(room.session.toUtf8()) {
        options.auth_base_url_utf8 = base.constData();
        options.account_token_utf8 = token.constData();
        options.ca_pem = roots.isEmpty() ? nullptr : roots.constData();
        options.ca_pem_length = size_t(roots.size());
        options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : proxy.constData();
        options.signed_upload_host_suffix_utf8 = host.isEmpty() ? nullptr : host.constData();
        options.owner_device_slot_utf8 = slot.constData();
        options.owner_login_session_id_utf8 = login.constData();
        options.session_id_utf8 = session.constData();
        options.retain_completed_checkpoint = 1;
    }
    void temporary(const QString& messageId, const QString& partId) {
        message = messageId.toUtf8(); part = partId.toUtf8();
        options.temporary_session_image = 1;
        options.message_id_utf8 = message.constData();
        options.part_id_utf8 = part.constData();
    }
};

DesktopSessionAttachmentResult parse(MaiCloudDriveResult* raw) {
    DesktopSessionAttachmentResult reply;
    if (raw->response_json_utf8)
        reply.metadata = QJsonDocument::fromJson(QByteArray(raw->response_json_utf8,
            int(raw->response_bytes))).object();
    if (raw->status != MAI_CLOUD_DRIVE_OK)
        reply.error = raw->http_status == 401 ? QStringLiteral("请重新登录 MaiChat") :
            raw->http_status == 413 ? QStringLiteral("附件超过大小限制或会话空间已满") :
            raw->http_status == 404 ? QStringLiteral("会话附件已不存在") :
            QStringLiteral("会话附件传输失败，请重试（%1）").arg(int(raw->status));
    mai_cloud_drive_result_free(raw);
    return reply;
}

QString directory(const QString& name, const QString& account, bool cache = false) {
    const QString root = QStandardPaths::writableLocation(
        cache ? QStandardPaths::CacheLocation : QStandardPaths::AppDataLocation);
    const QString digest = QString::fromLatin1(QCryptographicHash::hash(
        account.toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
    const QString path = QDir(root).filePath(QStringLiteral("session-attachments/") + digest +
                                             QLatin1Char('/') + name);
    return QDir().mkpath(path) ? path : QString();
}

QMutex journalMutex;

qint64 publicationGeneration(const QJsonObject& image) {
    if (!image.contains(QStringLiteral("generation"))) return 0;
    const auto value = image.value(QStringLiteral("generation"));
    const double number = value.toDouble(-1);
    if (!value.isDouble() || !std::isfinite(number) || number < 0 || number > 9007199254740991.0 ||
        number != double(qint64(number)))
        return -1;
    return qint64(number);
}

QString imageKey(const DesktopSessionRoom& room, const QString& message, const QString& part) {
    // The original login is stored in the immutable journal binding. This
    // lookup survives owner relogin so later text cannot erase a ready receipt.
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(QJsonArray{room.slot, room.session, message, part}).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex());
}

QString journalPath(const QString& account, const DesktopSessionRoom& room,
                    const QString& message, const QString& part) {
    const auto folder = directory(QStringLiteral("image-publications"), account);
    return folder.isEmpty() ? QString() : QDir(folder).filePath(imageKey(room, message, part) + QStringLiteral(".json"));
}

QJsonObject readJournal(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 16 * 1024) return {};
    return QJsonDocument::fromJson(file.readAll()).object();
}

bool writeJournal(const QString& path, const QJsonObject& object) {
    QSaveFile file(path);
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return !path.isEmpty() && file.open(QIODevice::WriteOnly) &&
        file.write(bytes) == bytes.size() && file.commit();
}

bool matchesBinding(const QJsonObject& journal, const DesktopSessionRoom& room,
                    const QString& message, const QString& part) {
    return journal.value(QStringLiteral("owner_slot")).toString() == room.slot &&
        journal.value(QStringLiteral("session_id")).toString() == room.session &&
        journal.value(QStringLiteral("message_id")).toString() == message &&
        journal.value(QStringLiteral("part_id")).toString() == part &&
        !journal.value(QStringLiteral("owner_login_session_id")).toString().isEmpty();
}

}  // namespace

bool DesktopSessionAttachments::enrollTemporaryImage(const QString& account, const DesktopSessionRoom& room,
    const QString& messageId, const QString& partId) {
    if (account.isEmpty() || room.slot.isEmpty() || room.login.isEmpty() || room.session.isEmpty() ||
        messageId.isEmpty() || partId.isEmpty()) return false;
    QMutexLocker lock(&journalMutex);
    const auto path = journalPath(account, room, messageId, partId);
    if (QFileInfo::exists(path)) return matchesBinding(readJournal(path), room, messageId, partId);
    return writeJournal(path, {{QStringLiteral("owner_slot"), room.slot},
        {QStringLiteral("owner_login_session_id"), room.login}, {QStringLiteral("session_id"), room.session},
        {QStringLiteral("message_id"), messageId}, {QStringLiteral("part_id"), partId},
        {QStringLiteral("remoteImage"), QJsonObject{{QStringLiteral("state"), QStringLiteral("pending")},
                                                  {QStringLiteral("retention"), QStringLiteral("temporary")}}}});
}

QJsonObject DesktopSessionAttachments::imagePublication(const QString& account, const DesktopSessionRoom& room,
    const QString& messageId, const QString& partId) {
    if (account.isEmpty()) return {};
    QMutexLocker lock(&journalMutex);
    const auto journal = readJournal(journalPath(account, room, messageId, partId));
    return matchesBinding(journal, room, messageId, partId)
        ? journal.value(QStringLiteral("remoteImage")).toObject() : QJsonObject{};
}

DesktopSessionAttachmentResult DesktopSessionAttachments::prepareTemporaryImage(
    const QString& account, const DesktopSessionRoom& room, const QString& messageId, const QString& partId,
    const QString& requestId, bool settledAcknowledged, qint64 expectedGeneration) {
    DesktopSessionAttachmentResult result;
    const auto fail = [&](const QString& code, const QString& error) {
        result.errorCode = code;
        result.error = error;
        return result;
    };
    if (account.isEmpty() || room.slot.isEmpty() || room.login.isEmpty() || room.session.isEmpty() ||
        messageId.isEmpty() || partId.isEmpty() || requestId.isEmpty())
        return fail(QStringLiteral("image_scope_changed"), QStringLiteral("图片所属设备会话不可用"));
    QMutexLocker lock(&journalMutex);
    const auto path = journalPath(account, room, messageId, partId);
    QJsonObject journal = readJournal(path);
    const bool exists = QFileInfo::exists(path);
    if (exists && !matchesBinding(journal, room, messageId, partId))
        return fail(QStringLiteral("image_scope_changed"), QStringLiteral("图片发布身份不匹配"));
    result.metadata = journal.value(QStringLiteral("remoteImage")).toObject();
    result.generation = publicationGeneration(result.metadata);
    if (result.generation < 0) return fail(QStringLiteral("image_publish_failed"), QStringLiteral("图片发布代次无效"));
    if (expectedGeneration >= 0 && result.generation != expectedGeneration)
        return fail(QStringLiteral("image_scope_changed"), QStringLiteral("图片发布代次已变化"));
    const QString state = result.metadata.value(QStringLiteral("state")).toString();
    if (exists && state == QStringLiteral("ready") &&
        result.metadata.value(QStringLiteral("expires_at")).toDouble() > QDateTime::currentMSecsSinceEpoch())
        return result;  // Preserve the original publication login while it remains healthy.
    if (exists && state == QStringLiteral("pending")) {
        if (journal.value(QStringLiteral("owner_login_session_id")).toString() != room.login) {
            // Explicit current-owner recovery must first settle the abandoned
            // pending generation under its original identity. A later publish
            // ACK, not this local write, authorizes the +1 pending phase.
            result.metadata.insert(QStringLiteral("state"), QStringLiteral("failed"));
            result.metadata.insert(QStringLiteral("error_code"), QStringLiteral("owner_replaced"));
            journal.insert(QStringLiteral("remoteImage"), result.metadata);
            journal.insert(QStringLiteral("prepare_retry_id"), requestId);
            if (!writeJournal(path, journal))
                return fail(QStringLiteral("image_publish_failed"), QStringLiteral("无法保存图片恢复状态"));
            result.requiresSettledAck = true;
            return result;
        }
        if (!journal.contains(QStringLiteral("prepare_request_id"))) {
            journal.insert(QStringLiteral("prepare_request_id"), requestId);
            if (!writeJournal(path, journal))
                return fail(QStringLiteral("image_publish_failed"), QStringLiteral("无法登记图片发布"));
        }
        return result;
    }
    if (exists && journal.contains(QStringLiteral("prepare_retry_id")) && !settledAcknowledged) {
        result.requiresSettledAck = true;
        return result;
    }
    if (exists && !journal.contains(QStringLiteral("prepare_retry_id")) &&
        journal.value(QStringLiteral("prepare_request_id")).toString() == requestId)
        return fail(QStringLiteral("image_upload_failed"), QStringLiteral("本次图片发布已结束，请重新点击重试"));
    if (exists && state != QStringLiteral("failed") && state != QStringLiteral("expired") &&
        state != QStringLiteral("ready"))
        return fail(QStringLiteral("image_publish_failed"), QStringLiteral("图片发布状态无效"));
    if (exists && result.generation >= Q_INT64_C(9007199254740991))
        return fail(QStringLiteral("image_publish_failed"), QStringLiteral("图片发布代次已达到上限"));
    if (exists) ++result.generation;
    result.metadata = {{QStringLiteral("state"), QStringLiteral("pending")},
                       {QStringLiteral("retention"), QStringLiteral("temporary")}};
    if (result.generation > 0) {
        result.metadata.insert(QStringLiteral("generation"), result.generation);
        result.metadata.insert(QStringLiteral("owner_login_session_id"), room.login);
    }
    journal = {{QStringLiteral("owner_slot"), room.slot},
               {QStringLiteral("owner_login_session_id"), room.login},
               {QStringLiteral("session_id"), room.session},
               {QStringLiteral("message_id"), messageId},
               {QStringLiteral("part_id"), partId},
               {QStringLiteral("prepare_request_id"), requestId},
               {QStringLiteral("remoteImage"), result.metadata}};
    if (!writeJournal(path, journal))
        return fail(QStringLiteral("image_publish_failed"), QStringLiteral("无法登记图片发布"));
    return result;
}

DesktopSessionAttachmentResult DesktopSessionAttachments::uploadTemporaryImage(
    const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room, const QString& messageId,
    const QString& partId, const QString& source, qint64 expectedGeneration, const MaiCloudDriveCancel* cancel,
    std::function<bool()> canCommit) {
    const auto path = journalPath(access.accountId, room, messageId, partId);
    QJsonObject journal;
    {
        QMutexLocker lock(&journalMutex);
        journal = readJournal(path);
    }
    if (!matchesBinding(journal, room, messageId, partId))
        return {{}, {}, QStringLiteral("图片尚未发布")};
    const auto previous = journal.value(QStringLiteral("remoteImage")).toObject();
    const qint64 generation = publicationGeneration(previous);
    if (generation < 0 || (expectedGeneration >= 0 && generation != expectedGeneration) || (canCommit && !canCommit()))
        return {{}, {}, QStringLiteral("图片发布身份已变化"), generation, QStringLiteral("image_scope_changed")};
    if (previous.value(QStringLiteral("state")).toString() != QStringLiteral("pending"))
        return {previous,
                {},
                previous.value(QStringLiteral("state")).toString() == QStringLiteral("ready")
                    ? QString()
                    : QStringLiteral("图片发布已结束"),
                generation};
    DesktopSessionAttachmentResult reply;
    const QFileInfo file(source);
    MaiCloudDriveMediaInfo media{};
    const auto name = file.fileName().toUtf8();
    if (!access.isValid() || room.login != journal.value(QStringLiteral("owner_login_session_id")).toString() ||
        !file.isFile() || !mai_session_attachment_media_info(name.constData(), &media) ||
        QByteArray(media.media_type_utf8) != "image" || file.size() < 1 || quint64(file.size()) > media.max_size_bytes) {
        reply.error = QStringLiteral("图片文件或账号不可用");
    } else {
        Call call(access, room);
        call.temporary(messageId, partId);
        const auto checkpoint = (path + (generation == 0 ? QString() : QStringLiteral(".g%1").arg(generation)) +
                                 QStringLiteral(".maicloud.json"))
                                    .toUtf8();
        const auto sourcePath = file.absoluteFilePath().toUtf8();
        MaiCloudDriveResult raw{};
        mai_cloud_drive_upload_resumable(&call.options, sourcePath.constData(), checkpoint.constData(),
                                         name.constData(), media.content_type_utf8, cancel, nullptr, nullptr, &raw);
        reply = parse(&raw);
    }
    QJsonObject image{{QStringLiteral("retention"), QStringLiteral("temporary")}};
    if (generation > 0) image.insert(QStringLiteral("generation"), generation);
    if (reply.ok()) {
        // Only the fixed receipt enters WS metadata. Paths, signed URLs, OSS
        // keys and multipart state remain confined to the local transfer core.
        for (const auto& key : {"attachment_id", "room_key", "owner_login_session_id", "name", "media_type",
                                "content_type", "size_bytes", "expires_at"})
            image.insert(QLatin1String(key), reply.metadata.value(QLatin1String(key)));
        image.insert(QStringLiteral("state"), QStringLiteral("ready"));
    } else {
        image.insert(QStringLiteral("state"), QStringLiteral("failed"));
        image.insert(QStringLiteral("error_code"), QStringLiteral("upload_failed"));
        // A failed attempt also retains a server-assigned expiry when its init
        // receipt reached the durable checkpoint before the transport failed.
        const auto checkpoint =
            readJournal(path + (generation == 0 ? QString() : QStringLiteral(".g%1").arg(generation)) +
                        QStringLiteral(".maicloud.json"));
        if (checkpoint.value(QStringLiteral("expires_at")).toDouble() > 0)
            image.insert(QStringLiteral("expires_at"), checkpoint.value(QStringLiteral("expires_at")));
    }
    {
        QMutexLocker lock(&journalMutex);
        auto current = readJournal(path);
        if (!matchesBinding(current, room, messageId, partId) ||
            current.value(QStringLiteral("owner_login_session_id")).toString() != room.login ||
            publicationGeneration(current.value(QStringLiteral("remoteImage")).toObject()) != generation ||
            current.value(QStringLiteral("remoteImage")).toObject().value(QStringLiteral("state")).toString() !=
                QStringLiteral("pending") ||
            (canCommit && !canCommit()))
            return {{}, {}, QStringLiteral("图片发布身份已变化"), generation, QStringLiteral("image_scope_changed")};
        // A pending observer can attach request bookkeeping while I/O is in
        // flight. Commit only this receipt into the current CAS-checked journal.
        current.insert(QStringLiteral("remoteImage"), image);
        if (!writeJournal(path, current)) reply.error = QStringLiteral("无法保存图片发布回执");
    }
    reply.metadata = image;
    reply.generation = generation;
    if (!reply.ok()) reply.errorCode = QStringLiteral("image_upload_failed");
    return reply;
}

DesktopSessionAttachmentResult DesktopSessionAttachments::downloadTemporaryImage(
    const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room,
    const QString& messageId, const QString& partId, const QJsonObject& image, const MaiCloudDriveCancel* cancel) {
    if (!access.isValid() || image.value(QStringLiteral("retention")).toString() != QStringLiteral("temporary") ||
        (image.value(QStringLiteral("state")).toString() != QStringLiteral("ready") &&
         image.value(QStringLiteral("state")).toString() != QStringLiteral("expired")) ||
        image.value(QStringLiteral("room_key")).toString() != room.key() ||
        image.value(QStringLiteral("owner_login_session_id")).toString().isEmpty())
        return {{}, {}, QStringLiteral("图片引用无效")};
    const auto folder = directory(QStringLiteral("image-cache"), access.accountId, true);
    const auto id = image.value(QStringLiteral("attachment_id")).toString();
    const auto bytes = image.value(QStringLiteral("size_bytes")).toVariant().toLongLong();
    if (folder.isEmpty() || id.isEmpty() || bytes < 1 || bytes > 20'000'000)
        return {{}, {}, QStringLiteral("图片信息无效")};
    DesktopSessionRoom originalRoom = room;
    originalRoom.login = image.value(QStringLiteral("owner_login_session_id")).toString();
    const auto digest = QCryptographicHash::hash((imageKey(originalRoom, messageId, partId) +
        QLatin1Char(':') + originalRoom.login + QLatin1Char(':') + id).toUtf8(), QCryptographicHash::Sha256).toHex();
    const auto target = QDir(folder).filePath(QString::fromLatin1(digest) + QStringLiteral(".image"));
    // Only the shared new-file downloader publishes this cache path. A complete
    // cached image remains usable after the server's fixed retention expires.
    if (QFileInfo(target).isFile() && QFileInfo(target).size() == bytes) return {image, target, {}};
    if (image.value(QStringLiteral("expires_at")).toDouble() <= QDateTime::currentMSecsSinceEpoch())
        return {image, {}, QStringLiteral("图片已过期")};
    Call call(access, originalRoom);
    call.temporary(messageId, partId);
    QJsonObject request;
    for (const auto& key : {"attachment_id", "name", "content_type", "media_type", "size_bytes", "expires_at"})
        request.insert(QLatin1String(key), image.value(QLatin1String(key)));
    request.insert(QStringLiteral("output_path"), target);
    const auto arguments = QJsonDocument(request).toJson(QJsonDocument::Compact);
    MaiCloudDriveResult raw{};
    mai_cloud_drive_request(&call.options, MAI_SESSION_IMAGE_DOWNLOAD, arguments.constData(), cancel, &raw);
    const bool expired = raw.http_status == 410;
    auto reply = parse(&raw);
    if (reply.ok()) reply.path = target;
    else if (expired) reply.error = QStringLiteral("图片已过期");
    return reply;
}

DesktopSessionAttachmentResult DesktopSessionAttachments::upload(
    const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room,
    const QString& source) {
    if (!access.isValid() || !QFileInfo(source).isFile())
        return {{}, {}, QStringLiteral("会话附件文件或账号不可用")};
    const QFileInfo file(source);
    const QByteArray name = file.fileName().toUtf8();
    MaiCloudDriveMediaInfo media{};
    if (!mai_session_attachment_media_info(name.constData(), &media) ||
        file.size() < 1 || quint64(file.size()) > media.max_size_bytes)
        return {{}, {}, QStringLiteral("会话附件格式或大小无效")};
    const QString folder = directory(QStringLiteral("uploads"), access.accountId);
    if (folder.isEmpty()) return {{}, {}, QStringLiteral("无法保存会话附件上传记录")};
    const QByteArray digest = QCryptographicHash::hash(
        (room.key() + QLatin1Char(':') + file.absoluteFilePath()).toUtf8(),
        QCryptographicHash::Sha256).toHex();
    const QString checkpoint = QDir(folder).filePath(
        QString::fromLatin1(digest) + QStringLiteral(".maicloud.json"));
    Call call(access, room);
    const QByteArray path = file.absoluteFilePath().toUtf8();
    const QByteArray task = checkpoint.toUtf8();
    MaiCloudDriveResult raw{};
    mai_cloud_drive_upload_resumable(&call.options, path.constData(), task.constData(),
        name.constData(), media.content_type_utf8, nullptr, nullptr, nullptr, &raw);
    auto reply = parse(&raw);
    if (reply.ok() &&
        (reply.metadata.value(QStringLiteral("room_key")).toString() != room.key() ||
         reply.metadata.value(QStringLiteral("name")).toString() != file.fileName() ||
         reply.metadata.value(QStringLiteral("content_type")).toString() !=
             QString::fromLatin1(media.content_type_utf8) ||
         reply.metadata.value(QStringLiteral("media_type")).toString() !=
             QString::fromLatin1(media.media_type_utf8) ||
         reply.metadata.value(QStringLiteral("size_bytes")).toVariant().toLongLong() != file.size()))
        reply.error = QStringLiteral("会话附件上传回执不匹配");
    return reply;
}

DesktopSessionAttachmentResult DesktopSessionAttachments::download(
    const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room,
    const QString& attachmentId) {
    if (!access.isValid()) return {{}, {}, QStringLiteral("请先登录 MaiChat")};
    Call call(access, room);
    const QByteArray request = QJsonDocument(QJsonObject{
        {QStringLiteral("video_id"), attachmentId}}).toJson(QJsonDocument::Compact);
    MaiCloudDriveResult raw{};
    mai_cloud_drive_request(&call.options, MAI_CLOUD_DRIVE_PLAY_LINK,
        request.constData(), nullptr, &raw);
    auto reply = parse(&raw);
    if (!reply.ok()) return reply;
    const QString name = reply.metadata.value(QStringLiteral("name")).toString();
    const QByteArray display = name.toUtf8();
    MaiCloudDriveMediaInfo media{};
    const qint64 bytes = reply.metadata.value(QStringLiteral("size_bytes")).toVariant().toLongLong();
    if (!mai_session_attachment_media_info(display.constData(), &media) ||
        bytes < 1 || quint64(bytes) > media.max_size_bytes ||
        reply.metadata.value(QStringLiteral("room_key")).toString() != room.key() ||
        reply.metadata.value(QStringLiteral("content_type")).toString() !=
            QString::fromLatin1(media.content_type_utf8) ||
        reply.metadata.value(QStringLiteral("media_type")).toString() !=
            QString::fromLatin1(media.media_type_utf8)) {
        reply.error = QStringLiteral("会话附件归属或文件信息无效");
        return reply;
    }
    const QString folder = directory(QStringLiteral("downloads"), access.accountId, true);
    if (folder.isEmpty()) return {{}, {}, QStringLiteral("无法准备会话附件目录")};
    const QString target = QDir(folder).filePath(QUuid::createUuid().toString(QUuid::WithoutBraces) +
                                               QLatin1Char('.') + QFileInfo(name).suffix());
    const QByteArray signedUrl = reply.metadata.value(QStringLiteral("read_url")).toString().toUtf8();
    const QByteArray path = target.toUtf8();
    MaiDownloadOptions options{};
    options.url_utf8 = signedUrl.constData();
    options.target_path_utf8 = path.constData();
    options.max_bytes = uint64_t(bytes);
    options.ca_pem = call.roots.isEmpty() ? nullptr : call.roots.constData();
    options.ca_pem_length = size_t(call.roots.size());
    options.proxy_url_utf8 = access.proxyUrl.isNull() ? nullptr : call.proxy.constData();
    options.transfer_timeout_ms = 2 * 60 * 60 * 1000;
    MaiDownloadResult downloaded{};
    // Keep voice, images and files on the same room-validated download path.
    mai_download_session_file(&options, nullptr, &downloaded);
    if (downloaded.status != MAI_DOWNLOAD_OK || downloaded.bytes != uint64_t(bytes)) {
        QFile::remove(target);
        reply.error = QStringLiteral("会话附件下载失败，请重试");
        return reply;
    }
    reply.path = target;
    return reply;
}

DesktopSessionAttachmentResult DesktopSessionAttachments::cleanupRoom(
    const DesktopVideoCircleAccess& access, const DesktopSessionRoom& room) {
    if (!access.isValid()) return {{}, {}, QStringLiteral("请先登录 MaiChat")};
    Call call(access, room);
    MaiCloudDriveResult raw{};
    mai_cloud_drive_request(&call.options, MAI_SESSION_ATTACHMENT_CLEANUP_ROOM,
                            "{}", nullptr, &raw);
    return parse(&raw);
}

QString DesktopSessionAttachments::attachmentDirectory(const QString& workspace) {
    if (!QDir::isAbsolutePath(workspace)) return {};
    const QString directory = QDir(workspace).filePath(QStringLiteral(".maichat/session-attachments"));
    const auto root = QFileInfo(workspace).canonicalFilePath();
    if (root.isEmpty() ||
        QFileInfo(QDir(workspace).filePath(".maichat")).isSymLink() || QFileInfo(directory).isSymLink() ||
        !QDir().mkpath(directory) ||
        QFileInfo(directory).canonicalFilePath() != QDir(root).filePath(".maichat/session-attachments"))
        return {};
    return QFileInfo(directory).canonicalFilePath();
}

namespace {
// No paths, prompts or credentials are persisted. A file with the same name in
// another account, conversation or workspace must not become a local preview.
QString importJournal(const QString& account, const QString& thread, const QString& directoryPath,
                      const QString& name) {
    const auto folder = directory(QStringLiteral("imported-images"), account);
    if (folder.isEmpty()) return {};
    const auto key = QJsonDocument(QJsonArray{thread, directoryPath, name}).toJson(QJsonDocument::Compact);
    return QDir(folder).filePath(QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex()));
}

QString verifiedImport(const QString& workspace, const QString& name) {
    if (!QDir::isAbsolutePath(workspace) || name.isEmpty() || name.contains('/') || name.contains('\\') ||
        name.contains(':') || name.contains(QChar::Null)) return {};
    const auto root = QFileInfo(workspace).canonicalFilePath();
    if (root.isEmpty() || QDir(root).isRoot()) return {};
    const auto dir = QDir(root).filePath(".maichat/session-attachments");
    const QFileInfo file(QDir(dir).filePath(name));
    if (QFileInfo(QDir(root).filePath(".maichat")).isSymLink() || QFileInfo(dir).isSymLink() ||
        file.isSymLink() || !file.isFile() || file.canonicalPath() != dir) return {};
    return file.canonicalFilePath();
}
}  // namespace

QString DesktopSessionAttachments::composerImagePath(const QString& workspace, const QString& key) {
    if (key.size() != 12 || !std::all_of(key.cbegin(), key.cend(), [](QChar c) {
            return c.unicode() < 128 && c.isLetterOrNumber();
        })) return {};
    return verifiedImport(workspace, "image-" + key + ".png");
}

bool DesktopSessionAttachments::rememberImportedImage(const QString& account, const QString& thread,
                                                      const QString& workspace, const QString& path,
                                                      const QString& attachmentId) {
    const QFileInfo file(path);
    if (account.isEmpty() || thread.isEmpty() || attachmentId.isEmpty() || path.isEmpty() ||
        verifiedImport(workspace, file.fileName()) != path) return false;
    return writeJournal(importJournal(account, thread, file.canonicalPath(), file.fileName()),
                        {{"attachment_id", attachmentId}});
}

DesktopSessionAttachmentResult DesktopSessionAttachments::importedImage(const QString& account, const QString& thread,
                                                                       const QString& workspace, const QString& name) {
    DesktopSessionAttachmentResult result;
    if (account.isEmpty() || thread.isEmpty()) return result;
    const auto path = verifiedImport(workspace, name);
    if (path.isEmpty()) return result;
    result.metadata = readJournal(importJournal(account, thread, QFileInfo(path).canonicalPath(), name));
    if (!result.metadata["attachment_id"].toString().isEmpty()) result.path = path;
    return result;
}

QPair<QJsonArray, QString> DesktopSessionAttachments::resolve(const DesktopVideoCircleAccess& access,
    const DesktopSessionRoom& room, const QString& workspace, const QJsonArray& references,
    const QString& retryNamespace, std::vector<std::string>* inlineMedia) {
    QJsonArray resolved;
    if (references.isEmpty() || references.size() > 10) return {{}, QStringLiteral("会话附件数量无效")};
    const auto root = QFileInfo(workspace).canonicalFilePath();
    QString directory;
    for (const QJsonValue& value : references) {
        const QString id = value.toObject().value(QStringLiteral("attachment_id")).toString();
        const auto downloaded = DesktopSessionAttachments::download(access, room, id);
        if (!downloaded.ok()) return QPair<QJsonArray, QString>{{}, downloaded.error};
        // The connector consumes verified image and recorded voice bytes.
        // Never give the CLI a viewer-supplied local path or a signed OSS URL.
        // Ordinary imported audio documents keep their workspace semantics.
        static const QRegularExpression recordingName(QStringLiteral(
            "^[a-f0-9]{8}-codex-voice-[a-f0-9]{8}-(?:[a-f0-9]{4}-){3}[a-f0-9]{12}[.]m4a$"),
            QRegularExpression::CaseInsensitiveOption);
        const bool voice = downloaded.metadata["media_type"] == "audio" &&
            downloaded.metadata["content_type"] == "audio/mp4" &&
            recordingName.match(downloaded.metadata["name"].toString()).hasMatch();
        if (inlineMedia && (voice || downloaded.metadata["media_type"] == "image")) {
            auto mime = downloaded.metadata["content_type"].toString();
            QFile file(downloaded.path);
            QByteArray bytes;
            if (mime == "image/heic") {
                QBuffer output(&bytes);
                if (!output.open(QIODevice::WriteOnly) ||
                    !desktopReadRasterFile(downloaded.path).image.save(&output, "PNG")) bytes.clear();
                mime = "image/png";
            } else if (file.open(QIODevice::ReadOnly)) {
                // Keep the base64 voice input below the connector's 16 MiB frame
                // budget. A normal document can be much larger and stays on disk.
                if (!voice || file.size() <= 8 * 1024 * 1024) bytes = file.readAll();
            }
            file.close();
            file.remove();
            if (voice && (bytes.size() < 12 || bytes.mid(4, 4) != "ftyp"))
                return {{}, QStringLiteral("语音格式无效或超过 8 MB，请转文字后重试")};
            if (bytes.isEmpty()) return {{}, QStringLiteral("无法读取会话图片")};
            // Keep the original room reference for display. Only the model
            // input uses the transient data URL (possibly transcoded).
            resolved.append(QJsonObject{{"attachment_id", id}, {"kind", downloaded.metadata["media_type"]},
                {"name", downloaded.metadata["name"]}, {"content_type", downloaded.metadata["content_type"]}});
            inlineMedia->push_back("data:" + mime.toStdString() + ";base64," + bytes.toBase64().toStdString());
            continue;
        }
        if (directory.isEmpty() && !root.isEmpty() && !QDir(root).isRoot()) directory = attachmentDirectory(workspace);
        if (directory.isEmpty()) {
            QFile::remove(downloaded.path);
            return {{}, QStringLiteral("工作目录无法保存会话附件")};
        }
        const QString name = downloaded.metadata.value(QStringLiteral("name")).toString();
        if (name.isEmpty() || QFileInfo(name).fileName() != name || name.contains(QLatin1Char('\\')) ||
            name.contains(QLatin1Char(':')) || QFileInfo(directory).canonicalFilePath() !=
                QDir(root).filePath(".maichat/session-attachments")) {
            QFile::remove(downloaded.path);
            return {{}, QStringLiteral("会话附件路径无效")};
        }
        const QString prefix =
            retryNamespace.isEmpty()
                ? QUuid::createUuid().toString(QUuid::WithoutBraces).left(8)
                : QString::fromLatin1(QCryptographicHash::hash((retryNamespace + QLatin1Char(':') + id).toUtf8(),
                                                               QCryptographicHash::Sha256)
                                          .toHex()
                                          .left(24));
        const QString target = QDir(directory).filePath(prefix + QLatin1Char('-') + name);
        bool copied = false;
        if (!retryNamespace.isEmpty() && QFileInfo::exists(target)) {
            QFile original(target);
            QFile retry(downloaded.path);
            QCryptographicHash originalHash(QCryptographicHash::Sha256);
            QCryptographicHash retryHash(QCryptographicHash::Sha256);
            copied = !QFileInfo(target).isSymLink() && original.open(QIODevice::ReadOnly) &&
                     retry.open(QIODevice::ReadOnly) && originalHash.addData(&original) &&
                     retryHash.addData(&retry) && originalHash.result() == retryHash.result();
        } else {
            copied = QFile::copy(downloaded.path, target);
        }
        QFile::remove(downloaded.path);
        if (!copied) return QPair<QJsonArray, QString>{{}, QStringLiteral("无法将会话附件保存到工作目录")};
        resolved.append(QJsonObject{
            {QStringLiteral("attachment_id"), id},
            {QStringLiteral("name"), name},
            {QStringLiteral("path"), target},
            {QStringLiteral("kind"), downloaded.metadata.value(QStringLiteral("media_type"))},
            {QStringLiteral("content_type"), downloaded.metadata.value(QStringLiteral("content_type"))}});
    }
    return QPair<QJsonArray, QString>{resolved, {}};
}
