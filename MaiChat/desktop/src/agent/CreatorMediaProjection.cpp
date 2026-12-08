#include "agent/CreatorMediaProjection.h"

#include "MaiAgentSendFileTool.h"
#include "MaiIMHistoryFormat.h"
#include "MaiPathGuard.h"
#include "MaiVideoCircleClient.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeDatabase>

namespace {
QString qt(const std::string& value) {
    return QString::fromUtf8(value.data(), qsizetype(value.size()));
}
std::string core(const QString& value) {
    return value.toUtf8().toStdString();
}
}  // namespace

CreatorPreparedMedia prepareCreatorMediaPath(const QString& itemId, const QString& partId,
                                             const QString& path, const QString& type,
                                             const QString& caption) {
    CreatorPreparedMedia result;
    result.partId = partId;
    result.sourcePartIds = {partId};
    auto& value = result.message;
    value.id = itemId;
    value.text = caption;
    const QFileInfo file(path);
    const bool ready = file.isFile() && file.isReadable() && file.size() > 0;
    const QString resolved = ready ? file.canonicalFilePath() : QDir::cleanPath(path);
    const auto bytes = ready ? file.size() : 0;
    if (type == QStringLiteral("image")) {
        value.hasImage = true;
        value.image = {resolved, 0, 0, bytes};
        if (ready)
            result.canonicalImageKey = resolved + QChar(0) + QString::number(bytes) +
                                       QLatin1Char(':') +
                                       QString::number(file.lastModified().toMSecsSinceEpoch());
    } else if (type == QStringLiteral("video")) {
        value.hasVideo = true;
        value.video = {resolved, file.fileName(), {}, 0, bytes};
    } else if (type == QStringLiteral("audio")) {
        value.hasVoice = true;
        value.voice = {resolved, 0};  // absence remains unknown; never invent a measured duration
    } else {
        value.hasFile = true;
        value.file = {resolved, file.fileName(),
                      ready ? QMimeDatabase().mimeTypeForFile(file).name() : QString(), bytes};
    }
    result.state = ready ? ConversationMessageView::AttachmentState::Ready
                         : ConversationMessageView::AttachmentState::Failed;
    return result;
}

QHash<QString, CreatorPreparedMedia> prepareCreatorMessageMedia(const MaiMessage& message,
                                                                const MaiSession& session) {
    QHash<QString, CreatorPreparedMedia> result;
    if (maiProjectIMHistoryForDisplay(message).state != MaiIMHistoryDisplayState::NotImported)
        return result;
    const QString workspace = qt(session.directory);
    const auto resolveTyped = [&](const QString& path) {
        return QFileInfo(path).isAbsolute() ? path : QDir(workspace).absoluteFilePath(path);
    };
    for (const auto& part : message.parts) {
        const QString id = qt(part.id);
        const QString mediaId = id + QStringLiteral("-agent-media");
        std::optional<CreatorPreparedMedia> prepared;
        if (const auto* image = std::get_if<MaiImagePart>(&part.body))
            prepared = prepareCreatorMediaPath(mediaId, id, resolveTyped(qt(image->path)),
                                               QStringLiteral("image"));
        else if (const auto* video = std::get_if<MaiVideoPart>(&part.body))
            prepared = prepareCreatorMediaPath(mediaId, id, resolveTyped(qt(video->path)),
                                               QStringLiteral("video"));
        else if (const auto* tool = std::get_if<MaiToolPart>(&part.body);
                 tool && tool->state == MaiToolState::Completed) {
            const QString output = qt(tool->output);
            const auto artifact = QJsonDocument::fromJson(output.toUtf8()).object();
            const QString relative = artifact.value(QStringLiteral("path")).toString();
            const QString type = artifact.value(QStringLiteral("type")).toString();
            if (tool->tool == "agent_send_media" &&
                artifact.value(QStringLiteral("delivery")) ==
                    QStringLiteral("current_ai_session") &&
                !relative.isEmpty() && !QFileInfo(relative).isAbsolute() &&
                QStringList{QStringLiteral("image"), QStringLiteral("video"),
                            QStringLiteral("audio")}
                    .contains(type) &&
                artifact.value(QStringLiteral("mime_type"))
                    .toString()
                    .startsWith(type + QLatin1Char('/'))) {
                const auto path = qt(maiResolvePathWithinRoot(core(workspace), core(relative)));
                if (!path.isEmpty()) {
                    prepared = prepareCreatorMediaPath(
                        mediaId, id, path, type,
                        artifact.value(QStringLiteral("caption")).toString());
                    if (type == QStringLiteral("video")) {
                        const auto card =
                            QJsonDocument(
                                QJsonObject{
                                    {QStringLiteral("tool"), QStringLiteral("agent_send_media")},
                                    {QStringLiteral("state"), QStringLiteral("completed")},
                                    {QStringLiteral("output"), artifact}})
                                .toJson(QJsonDocument::Compact);
                        MaiVideoCircleResult eligibility{};
                        mai_video_circle_inspect_card(card.constData(), &eligibility);
                        if (eligibility.status == MAI_VIDEO_CIRCLE_OK)
                            prepared->publishCard = QString::fromUtf8(card);
                        mai_video_circle_result_free(&eligibility);
                    }
                }
            } else if (tool->tool == "agent_send_file" &&
                       artifact.value(QStringLiteral("delivery")) ==
                           QStringLiteral("current_ai_session") &&
                       type == QStringLiteral("file") && !relative.isEmpty() &&
                       !QFileInfo(relative).isAbsolute() &&
                       !artifact.value(QStringLiteral("name")).toString().isEmpty() &&
                       !artifact.value(QStringLiteral("mime_type")).toString().isEmpty() &&
                       artifact.value(QStringLiteral("bytes")).toInteger() > 0) {
                const QString item = id + QStringLiteral("-agent-file");
                prepared = prepareCreatorMediaPath(
                    item, id, QDir(workspace).absoluteFilePath(relative), QStringLiteral("file"));
                MaiToolContext context;
                context.root = core(workspace);
                const auto actual = maiPrepareAgentFile(core(relative), context);
                const bool valid =
                    actual &&
                    qt(actual.value().name) == artifact.value(QStringLiteral("name")).toString() &&
                    qt(actual.value().mimeType) ==
                        artifact.value(QStringLiteral("mime_type")).toString() &&
                    actual.value().bytes ==
                        std::uint64_t(artifact.value(QStringLiteral("bytes")).toInteger());
                prepared->message.file.fileName = artifact.value(QStringLiteral("name")).toString();
                prepared->message.file.mimeType =
                    artifact.value(QStringLiteral("mime_type")).toString();
                prepared->state = valid ? ConversationMessageView::AttachmentState::Ready
                                        : ConversationMessageView::AttachmentState::Failed;
                if (valid)
                    prepared->message.file.localPath =
                        QDir(workspace).filePath(qt(actual.value().relativePath));
            } else if (tool->tool == "generate_pdf") {
                QString pdf =
                    artifact.value(QStringLiteral("mime_type")) == QStringLiteral("application/pdf")
                        ? relative
                        : QString();
                if (pdf.isEmpty() && output.startsWith(QStringLiteral("Created ")) &&
                    output.endsWith(QStringLiteral(" bytes)."))) {
                    const auto end = output.lastIndexOf(QStringLiteral(" ("));
                    if (end > 8) pdf = output.mid(8, end - 8);
                }
                if (!pdf.isEmpty() && pdf.endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive)) {
                    const QString path = qt(maiResolvePathWithinRoot(core(workspace), core(pdf)));
                    if (!path.isEmpty())
                        prepared = prepareCreatorMediaPath(id + QStringLiteral("-pdf-preview"), id,
                                                           path, QStringLiteral("file"));
                }
            }
        }
        if (prepared) {
            prepared->messageId = qt(message.id);
            prepared->message.direction = message.role == MaiRole::User
                                              ? RemoteIMMessageDirection::Outgoing
                                              : RemoteIMMessageDirection::Incoming;
            prepared->message.status = message.role == MaiRole::User
                                           ? RemoteIMMessageStatus::Sent
                                           : RemoteIMMessageStatus::Received;
            result.insert(prepared->message.id, std::move(*prepared));
        }
    }
    return result;
}
