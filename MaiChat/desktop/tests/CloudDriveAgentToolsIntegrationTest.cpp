#include "MaiChatTools/DesktopCloudDriveTools.h"
#include "MaiCloudVod.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QThread>
#include <QWidget>

#include <cstdlib>
#include <iostream>
#include <string>

#include "MaiTool.h"

namespace {

void require(bool condition, const char* message) {
    if (!condition) {
        std::cerr << message << '\n';
        std::exit(1);
    }
}

QJsonObject output(const MaiToolResult& result) {
    require(!result.hasError(), result.hasError() ? result.error().message().c_str() : "tool failed");
    const QJsonDocument body = QJsonDocument::fromJson(QByteArray::fromStdString(result.output()));
    require(body.isObject(), "cloud tool returned invalid JSON");
    return body.object();
}

}  // namespace

int main(int argc, char** argv) {
    require(argc == 5, "expected TLS base, certificate, fixture video, screenshots directory");
    QApplication app(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QFile certificate(QString::fromUtf8(argv[2]));
    require(certificate.open(QIODevice::ReadOnly), "could not load TLS test certificate");
    const QString source = QString::fromUtf8(argv[3]);
    require(QFileInfo(source).isFile(), "missing fixture MP4");
    DesktopVideoCircleAccess access;
    access.authBaseUrl = QString::fromUtf8(argv[1]) + QStringLiteral("/auth");
    access.mediaBaseUrl = QString::fromUtf8(argv[1]) + QStringLiteral("/oss");
    access.accountToken = QStringLiteral("author-token");
    access.accountId = QStringLiteral("author-") +
        QString::number(QCoreApplication::applicationPid());
    access.caPem = certificate.readAll();
    access.signedUploadHostSuffix = QStringLiteral("localhost");
    access.proxyUrl = QStringLiteral("");

    QWidget presenter;
    MaiToolRegistry registry;
    QString playedPath;
    bool openedAsImage = false;
    std::shared_ptr<MaiCloudVod> playedVod;
    registerDesktopCloudDriveTools(
        registry, [access] { return access; }, &presenter,
        [&playedPath, &openedAsImage, &playedVod](
            const QString& path, bool image, std::shared_ptr<MaiCloudVod> vod) {
            playedPath = path;
            openedAsImage = image;
            playedVod = std::move(vod);
            return image ? QFileInfo(path).isFile() :
                playedVod && mai_cloud_vod_size(playedVod.get()) > 0;
        });
    MaiToolContext context;
    context.root = QFileInfo(source).absolutePath().toUtf8().toStdString();
    {
        DesktopVideoCircleAccess rejectedAccess = access;
        rejectedAccess.authBaseUrl = QString::fromUtf8(argv[1]) + QStringLiteral("/quota-rejection");
        MaiToolRegistry rejectedRegistry;
        registerDesktopCloudDriveTools(rejectedRegistry, [rejectedAccess] { return rejectedAccess; }, &presenter,
            [](const QString&, bool, std::shared_ptr<MaiCloudVod>) { return false; });
        const auto rejected = rejectedRegistry.findForModel("maichat_cloud_drive_list_media")->execute("{}", context);
        require(rejected.hasError() && rejected.error().code() == MaiErrorCode::InvalidInput,
                "quota rejection did not retain its ordinary error category");
        const QString message = QString::fromStdString(rejected.error().message());
        std::cerr << "[owned-cloud-413-message] " << message.toStdString() << std::endl;
        require(!message.contains(QStringLiteral("2 GB")) && !message.contains(QStringLiteral("10 GB")) &&
                    (message.contains(QStringLiteral("space")) || message.contains(QStringLiteral("quota"))),
                "HTTP 413 still reports obsolete file size or account quota");
    }
    if (qEnvironmentVariableIsSet("MAICHAT_CLOUD_413_ONLY")) return 0;
    // A registry belongs to the login that created it. Replacing the
    // provider's account must retire every operation before any network I/O.
    {
        auto current = access;
        QObject ownerPresenter;
        MaiToolRegistry original;
        registerDesktopCloudDriveTools(original, [&current] { return current; }, &ownerPresenter, {});
        current.accountId = QStringLiteral("another-fixture-account");
        const auto stopped = original.findForModel("maichat_cloud_drive_list_media")->execute("{}", context);
        require(stopped.hasError() && stopped.error().code() == MaiErrorCode::NotConfigured,
                "a tool registered for the previous login should not read the next account");
        const auto noFolders = original.findForModel("maichat_cloud_drive_list_folders")->execute("{}", context);
        require(noFolders.hasError() && noFolders.error().code() == MaiErrorCode::NotConfigured,
                "a stale registry must not list folders");
        require(original.findForModel("maichat_cloud_drive_list_pending_uploads")->execute("{}", context).hasError(),
                "a stale registry must not list local checkpoints");
    }
    const QJsonObject first = output(registry.findForModel("maichat_cloud_drive_list_media")->execute("{}", context));
    require(first.value(QStringLiteral("media")).toArray().isEmpty(), "private cloud fixture was not initially empty");

    const auto folderCall = [&](const char* tool, const QJsonObject& arguments) {
        MaiTool* registered = registry.findForModel(tool);
        require(registered != nullptr, "folder tool was not registered for the model");
        return output(registered->execute(QJsonDocument(arguments)
            .toJson(QJsonDocument::Compact).toStdString(), context));
    };
    require(folderCall("maichat_cloud_drive_list_folders", {})
        .value(QStringLiteral("folders")).toArray().isEmpty(), "folder fixture was not empty");
    const QString folderId = folderCall("maichat_cloud_drive_create_folder",
        {{QStringLiteral("name"), QStringLiteral("项目")}}).value(QStringLiteral("id")).toString();
    require(!folderId.isEmpty(), "create folder did not return its ID");
    const QString nestedId = folderCall("maichat_cloud_drive_create_folder",
        {{QStringLiteral("name"), QStringLiteral("素材")}, {QStringLiteral("parent_id"), folderId}})
        .value(QStringLiteral("id")).toString();
    require(!nestedId.isEmpty(), "nested folder did not return its ID");
    require(folderCall("maichat_cloud_drive_update_folder",
        {{QStringLiteral("folder_id"), nestedId}, {QStringLiteral("name"), QStringLiteral("视频")},
         {QStringLiteral("parent_id"), QString()}}).value(QStringLiteral("name")) == QStringLiteral("视频"),
        "folder rename/move did not reach the ordinary cloud API");

    MaiTool* upload = registry.findForModel("maichat_cloud_drive_upload_media");
    require(upload && !upload->requiresApproval("{}") && !upload->requiresPerCallApproval("{}"), "upload prompted per file");
    const QByteArray uploadArgs =
        QJsonDocument(QJsonObject{{QStringLiteral("file_path"), source}}).toJson(QJsonDocument::Compact);
    DesktopVideoCircleAccess disabled = access;
    disabled.authBaseUrl = QString::fromUtf8(argv[1]) + QStringLiteral("/disabled");
    MaiToolRegistry disabledRegistry;
    registerDesktopCloudDriveTools(
        disabledRegistry, [disabled] { return disabled; }, &presenter,
        [](const QString&, bool, std::shared_ptr<MaiCloudVod>) { return false; });
    require(disabledRegistry.findForModel("maichat_cloud_drive_list_media")->execute("{}", context).error().code() ==
                MaiErrorCode::NotConfigured,
            "disabled account gate was advertised as usable");
    require(disabledRegistry.findForModel("maichat_cloud_drive_upload_media")
                    ->execute(uploadArgs.toStdString(), context)
                    .error()
                    .code() == MaiErrorCode::NotConfigured,
            "disabled account gate started an upload");
    const QJsonObject accepted = output(upload->execute(uploadArgs.toStdString(), context));
    require(accepted.value(QStringLiteral("accepted")) == true &&
            !accepted.value(QStringLiteral("task_id")).toString().isEmpty(),
            "upload was not queued with a task ID");
    QJsonArray listedVideos;
    QElapsedTimer completedWait;
    completedWait.start();
    while (completedWait.elapsed() < 15000) {
        listedVideos = output(registry.findForModel("maichat_cloud_drive_list_media")
                                  ->execute("{}", context)).value(QStringLiteral("media")).toArray();
        if (listedVideos.size() == 1) break;
        QThread::msleep(20);
    }
    require(listedVideos.size() == 1, "queued upload did not complete");
    QElapsedTimer checkpointWait;
    checkpointWait.start();
    bool checkpointCleared = false;
    while (checkpointWait.elapsed() < 5000) {
        checkpointCleared = output(registry.findForModel("maichat_cloud_drive_list_pending_uploads")
                                       ->execute("{}", context))
                                .value(QStringLiteral("uploads"))
                                .toArray()
                                .isEmpty();
        if (checkpointCleared) break;
        QThread::msleep(20);
    }
    require(checkpointCleared, "completed upload left a local checkpoint");
    const QJsonObject listedVideo = listedVideos.at(0).toObject();
    const QString videoId = listedVideo.value(QStringLiteral("media_id")).toString();
    require(!videoId.isEmpty() && !listedVideo.contains(QStringLiteral("id")) &&
            listedVideo.value(QStringLiteral("media_type")) == QStringLiteral("video"),
            "Desktop cloud media list must expose one media_id and type");

    require(folderCall("maichat_cloud_drive_move_media",
        {{QStringLiteral("media_id"), videoId}, {QStringLiteral("folder_id"), folderId}})
        .value(QStringLiteral("folder_id")) == folderId, "file did not move into its folder");
    require(folderCall("maichat_cloud_drive_list_media", {{QStringLiteral("folder_id"), QString()}})
        .value(QStringLiteral("media")).toArray().isEmpty(), "root filtering exposed nested files");
    const QJsonArray inFolder = folderCall("maichat_cloud_drive_list_media",
        {{QStringLiteral("folder_id"), folderId}}).value(QStringLiteral("media")).toArray();
    require(inFolder.size() == 1 && inFolder.first().toObject()
        .value(QStringLiteral("folder_id")) == folderId, "folder list lost its file association");
    MaiTool* rename = registry.findForModel("maichat_cloud_drive_rename_media");
    require(rename != nullptr, "media rename tool was not registered");
    const QString renamedVideo = QStringLiteral("项目视频.MP4");
    const QJsonObject renamed = folderCall("maichat_cloud_drive_rename_media",
        {{QStringLiteral("media_id"), videoId}, {QStringLiteral("name"), renamedVideo}});
    require(renamed.value(QStringLiteral("video_id")) == videoId &&
        renamed.value(QStringLiteral("name")) == renamedVideo &&
        renamed.value(QStringLiteral("folder_id")) == folderId &&
        renamed.value(QStringLiteral("size_bytes")) == listedVideo.value(QStringLiteral("size_bytes")) &&
        renamed.value(QStringLiteral("content_type")) == listedVideo.value(QStringLiteral("content_type")),
        "rename did not preserve video identity, folder, size and type");
    // User task: resolve a named file, inspect its cloud location, then pass
    // that returned identity to download. The model never has to invent an ID.
    const QJsonObject searchedVideo = folderCall("maichat_cloud_drive_search_media",
        {{QStringLiteral("query"), QStringLiteral("项目视频")},
         {QStringLiteral("media_type"), QStringLiteral("video")}});
    const QJsonArray videoMatches = searchedVideo.value(QStringLiteral("matches")).toArray();
    require(searchedVideo.value(QStringLiteral("search_complete")).toBool() && videoMatches.size() == 1 &&
        videoMatches.first().toObject().value(QStringLiteral("cloud_path")) == QStringLiteral("/项目/项目视频.MP4") &&
        videoMatches.first().toObject().value(QStringLiteral("media_id")) == videoId,
        "search did not resolve the file name, folder and download identity");
    const QString searchedVideoId = videoMatches.first().toObject().value(QStringLiteral("media_id")).toString();
    require(folderCall("maichat_cloud_drive_list_media", {{QStringLiteral("folder_id"), folderId}})
        .value(QStringLiteral("media")).toArray().first().toObject()
        .value(QStringLiteral("name")) == renamedVideo, "renamed video did not update the media list");
    const QByteArray badRename = QJsonDocument(QJsonObject{
        {QStringLiteral("media_id"), videoId}, {QStringLiteral("name"), QStringLiteral("wrong.mov")}})
        .toJson(QJsonDocument::Compact);
    require(rename->execute(badRename.toStdString(), context).hasError(),
            "media rename changed the video extension");
    require(folderCall("maichat_cloud_drive_move_media",
        {{QStringLiteral("media_id"), videoId}, {QStringLiteral("folder_id"), QString()}})
        .value(QStringLiteral("folder_id")).isNull(), "file did not return to root");
    for (const QString& id : {folderId, nestedId}) {
        require(folderCall("maichat_cloud_drive_delete_folder", {{QStringLiteral("folder_id"), id}})
            .value(QStringLiteral("status")) == QStringLiteral("deleted"), "empty folder was not deleted");
    }

    const QByteArray idArgs =
        QJsonDocument(QJsonObject{{QStringLiteral("media_id"), videoId}}).toJson(QJsonDocument::Compact);
    const QJsonObject opened =
        output(registry.findForModel("maichat_cloud_drive_open_media")->execute(idArgs.toStdString(), context));
    require(opened.value(QStringLiteral("opened")) == true && playedVod &&
                !QFileInfo(playedPath).exists(),
            "cloud video did not open as a seekable in-memory source");
    require(!openedAsImage, "video opened through the image viewer");
    playedVod.reset();

    // Download is independent of playback: the original is available to local
    // tools, no viewer opens, and no signed URL is exposed to the model.
    playedPath.clear();
    MaiToolContext downloadContext;
    downloadContext.root = QString::fromUtf8(argv[4]).toStdString();
    const QString downloadedPath = QString::fromUtf8(argv[4]) + QStringLiteral("/agent-original.mp4");
    MaiTool* download = registry.findForModel("maichat_cloud_drive_download_media");
    require(download != nullptr, "cloud original download tool was not registered");
    const QJsonObject downloaded = output(download->execute(QJsonDocument(QJsonObject{
        {QStringLiteral("media_id"), searchedVideoId}, {QStringLiteral("output_path"), downloadedPath}})
        .toJson(QJsonDocument::Compact).toStdString(), downloadContext));
    QFile originalFile(source), downloadedFile(downloadedPath);
    require(originalFile.open(QIODevice::ReadOnly) && downloadedFile.open(QIODevice::ReadOnly) &&
            originalFile.readAll() == downloadedFile.readAll(), "Agent download changed the original bytes");
    require(downloaded.value(QStringLiteral("downloaded")).toBool() &&
            QFileInfo(downloaded.value(QStringLiteral("path")).toString()).canonicalFilePath() ==
                QFileInfo(downloadedPath).canonicalFilePath() &&
            !downloaded.contains(QStringLiteral("read_url")) && playedPath.isEmpty(),
            "Agent download leaked a read link or opened a viewer");

    MaiTool* remove = registry.findForModel("maichat_cloud_drive_delete_media");
    require(remove && !remove->requiresPerCallApproval("{}"), "private delete unexpectedly prompted");
    const QJsonObject deleted = output(remove->execute(idArgs.toStdString(), context));
    require(deleted.value(QStringLiteral("status")) == QStringLiteral("deleted"),
            "delete was not confirmed by account server");
    require(output(registry.findForModel("maichat_cloud_drive_list_media")->execute("{}", context))
                .value(QStringLiteral("media"))
                .toArray()
                .isEmpty(),
            "deleted video remained in owner list");

    // Repeated accepted tasks must stay usable as completed worker threads are reaped.
    for (int repeat = 0; repeat < 3; ++repeat) {
        const QJsonObject next = output(upload->execute(uploadArgs.toStdString(), context));
        require(next.value(QStringLiteral("accepted")) == true, "repeat upload was not queued");
        QElapsedTimer readyWait;
        readyWait.start();
        bool ready = false;
        while (readyWait.elapsed() < 15000) {
            const QJsonArray videos = output(registry.findForModel(
                "maichat_cloud_drive_list_media")->execute("{}", context))
                .value(QStringLiteral("media")).toArray();
            const QJsonArray pending = output(registry.findForModel(
                "maichat_cloud_drive_list_pending_uploads")->execute("{}", context))
                .value(QStringLiteral("uploads")).toArray();
            ready = videos.size() == 1 && pending.isEmpty();
            if (ready) break;
            QThread::msleep(20);
        }
        require(ready, "repeat upload did not finish and release its worker");
        require(output(remove->execute(idArgs.toStdString(), context))
                    .value(QStringLiteral("status")) == QStringLiteral("deleted"),
                "repeat upload could not be deleted");
    }

    const QString imagePath = QString::fromUtf8(argv[4]) + QStringLiteral("/cloud-agent-image.png");
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(QColor(45, 133, 206));
    require(image.save(imagePath, "PNG"), "could not create image fixture");
    MaiToolContext imageContext;
    imageContext.root = QFileInfo(imagePath).absolutePath().toUtf8().toStdString();
    const QString invalidImagePath = QFileInfo(imagePath).absolutePath() + QStringLiteral("/cloud-invalid-image.jpg");
    {
        QFile invalidImage(invalidImagePath);
        require(invalidImage.open(QIODevice::WriteOnly) && invalidImage.write("not an image") == 12,
                "could not create invalid image fixture");
    }
    const auto rejectedImage = upload->execute(QJsonDocument(QJsonObject{
        {QStringLiteral("file_path"), invalidImagePath}}).toJson(QJsonDocument::Compact).toStdString(), imageContext);
    require(rejectedImage.hasError() && rejectedImage.error().code() == MaiErrorCode::InvalidInput,
            "invalid image returned accepted instead of an explicit pre-upload error");
    require(output(registry.findForModel("maichat_cloud_drive_list_pending_uploads")->execute("{}", imageContext))
                .value(QStringLiteral("uploads")).toArray().isEmpty(),
            "rejected image left a pending model upload task");
    const QByteArray imageArgs = QJsonDocument(QJsonObject{
        {QStringLiteral("file_path"), imagePath}}).toJson(QJsonDocument::Compact);
    require(output(upload->execute(imageArgs.toStdString(), imageContext))
                .value(QStringLiteral("accepted")) == true,
            "image upload was not queued");
    QJsonObject listedImage;
    QElapsedTimer imageWait;
    imageWait.start();
    while (imageWait.elapsed() < 15000) {
        const QJsonArray media = output(registry.findForModel(
            "maichat_cloud_drive_list_media")->execute("{}", imageContext))
            .value(QStringLiteral("media")).toArray();
        if (media.size() == 1 && media.at(0).toObject()
                .value(QStringLiteral("media_type")) == QStringLiteral("image")) {
            listedImage = media.at(0).toObject();
            break;
        }
        QThread::msleep(20);
    }
    require(!listedImage.isEmpty(), "uploaded image was not listed as media");
    const QString downloadedImagePath = QFileInfo(imagePath).absolutePath() + QStringLiteral("/agent-original.png");
    const QJsonObject savedImage = output(download->execute(QJsonDocument(QJsonObject{
        {QStringLiteral("media_id"), listedImage.value(QStringLiteral("media_id"))},
        {QStringLiteral("output_path"), downloadedImagePath}})
        .toJson(QJsonDocument::Compact).toStdString(), imageContext));
    QFile imageOriginal(imagePath), imageCopy(downloadedImagePath);
    require(imageOriginal.open(QIODevice::ReadOnly) && imageCopy.open(QIODevice::ReadOnly) &&
            imageOriginal.readAll() == imageCopy.readAll() &&
            savedImage.value(QStringLiteral("media_type")) == QStringLiteral("image"),
            "Agent original download did not preserve image bytes and media type");
    const QJsonObject renamedImage = folderCall("maichat_cloud_drive_rename_media",
        {{QStringLiteral("media_id"), listedImage.value(QStringLiteral("media_id"))},
         {QStringLiteral("name"), QStringLiteral("海边照片.PNG")}});
    require(renamedImage.value(QStringLiteral("name")) == QStringLiteral("海边照片.PNG") &&
        renamedImage.value(QStringLiteral("size_bytes")) == listedImage.value(QStringLiteral("size_bytes")) &&
        renamedImage.value(QStringLiteral("media_type")) == QStringLiteral("image"),
        "image rename lost the name, size or media type");
    const QJsonArray imageMatches = folderCall("maichat_cloud_drive_search_media",
        {{QStringLiteral("query"), QStringLiteral("海边照片.png")},
         {QStringLiteral("exact_name"), true}, {QStringLiteral("media_type"), QStringLiteral("image")}})
        .value(QStringLiteral("matches")).toArray();
    require(imageMatches.size() == 1 && imageMatches.first().toObject()
        .value(QStringLiteral("media_id")) == listedImage.value(QStringLiteral("media_id")),
        "exact image search did not use the shared matching contract");
    const QByteArray imageIdArgs = QJsonDocument(QJsonObject{
        {QStringLiteral("media_id"), listedImage.value(QStringLiteral("media_id"))}})
        .toJson(QJsonDocument::Compact);
    require(output(registry.findForModel("maichat_cloud_drive_open_media")
                ->execute(imageIdArgs.toStdString(), imageContext))
                .value(QStringLiteral("media_type")) == QStringLiteral("image") &&
            openedAsImage && QFileInfo(playedPath).isFile(),
            "image did not open through its private download");
    QFile::remove(playedPath);
    require(output(remove->execute(imageIdArgs.toStdString(), imageContext))
                .value(QStringLiteral("status")) == QStringLiteral("deleted"),
            "image delete was not confirmed");

    const QString largePath = QString::fromUtf8(argv[4]) + QStringLiteral("/pause-fixture.mov");
    QFile large(largePath);
    require(large.open(QIODevice::WriteOnly | QIODevice::Truncate), "could not create upload pause fixture");
    const QByteArray block(512 * 1024, 'v');
    for (int i = 0; i < 48; ++i)
        require(large.write(block) == block.size(), "could not write upload pause fixture");
    large.close();
    MaiToolContext largeContext;
    largeContext.root = QFileInfo(largePath).absolutePath().toUtf8().toStdString();
    const QByteArray largeArgs = QJsonDocument(QJsonObject{
        {QStringLiteral("file_path"), largePath}}).toJson(QJsonDocument::Compact);
    const QJsonObject queued = output(upload->execute(largeArgs.toStdString(), largeContext));
    const QString queuedTaskId = queued.value(QStringLiteral("task_id")).toString();
    require(queued.value(QStringLiteral("accepted")) == true && !queuedTaskId.isEmpty(),
            "same-session upload did not return a task ID immediately");
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(
        access.accountId.toUtf8(), QCryptographicHash::Sha256).toHex());
    const QString checkpointDir = QDir(QStandardPaths::writableLocation(
        QStandardPaths::AppDataLocation)).filePath(QStringLiteral("CloudDrive/") + hash);
    QString taskId;
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 15000) {
        const QJsonArray uploads = output(registry.findForModel(
            "maichat_cloud_drive_list_pending_uploads")->execute("{}", largeContext))
            .value(QStringLiteral("uploads")).toArray();
        for (const QJsonValue& entry : uploads) {
            const QJsonObject item = entry.toObject();
            if (item.value(QStringLiteral("name")) != QStringLiteral("pause-fixture.mov")) continue;
            const QString candidate = item.value(QStringLiteral("task_id")).toString();
            if (candidate != queuedTaskId ||
                !QFileInfo(QDir(checkpointDir).filePath(candidate + QStringLiteral(".maicloud.json"))).isFile())
                continue;
            taskId = candidate;
            break;
        }
        if (!taskId.isEmpty()) break;
        QThread::msleep(10);
    }
    require(!taskId.isEmpty(), "active upload did not expose a resumable task ID");
    const QByteArray taskArgs = QJsonDocument(QJsonObject{
        {QStringLiteral("task_id"), taskId}}).toJson(QJsonDocument::Compact);
    MaiTool* pause = registry.findForModel("maichat_cloud_drive_pause_upload");
    MaiTool* abort = registry.findForModel("maichat_cloud_drive_abort_upload");
    require(pause && abort && !pause->requiresPerCallApproval("{}") &&
        !abort->requiresPerCallApproval("{}"), "pause/abort unexpectedly prompted");
    require(abort->execute(taskArgs.toStdString(), largeContext).error().code() == MaiErrorCode::Busy,
            "active upload could be discarded without pausing");
    {
        MaiCloudDriveResult checkpointResult{};
        const QByteArray directory = checkpointDir.toUtf8();
        mai_cloud_drive_list_local_checkpoints(directory.constData(), &checkpointResult);
        if (checkpointResult.response_json_utf8) {
            const auto raw = QJsonDocument::fromJson(QByteArray(checkpointResult.response_json_utf8,
                int(checkpointResult.response_bytes))).object().value(QStringLiteral("uploads")).toArray();
            for (const auto& item : raw) {
                const auto recorded = item.toObject();
                if (recorded.value(QStringLiteral("name")) != QStringLiteral("pause-fixture.mov")) continue;
                const QString expected = QDir(checkpointDir).filePath(taskId + QStringLiteral(".maicloud.json"));
                const QString returned = recorded.value(QStringLiteral("checkpoint_path")).toString();
                std::cerr << "[owned-cloud-checkpoint-alias] registered=" << expected.toUtf8().constData()
                          << " listed=" << returned.toUtf8().constData() << " sameAbsolute="
                          << (QFileInfo(expected).absoluteFilePath() == QFileInfo(returned).absoluteFilePath())
                          << std::endl;
            }
        }
        mai_cloud_drive_result_free(&checkpointResult);
        const auto current = output(registry.findForModel("maichat_cloud_drive_list_pending_uploads")
            ->execute("{}", largeContext)).value(QStringLiteral("uploads")).toArray();
        QJsonArray states;
        for (const auto& item : current)
            if (item.toObject().value(QStringLiteral("task_id")) == taskId)
                states.push_back(item.toObject().value(QStringLiteral("state")));
        std::cerr << "[owned-cloud-active-task-states] "
                  << QJsonDocument(states).toJson(QJsonDocument::Compact).constData() << std::endl;
        require(states.size() == 1 && states.at(0) == QStringLiteral("uploading"),
                "one active checkpoint was exposed through duplicate or idle task identities");
    }
    const QJsonObject pauseResult = output(pause->execute(taskArgs.toStdString(), largeContext));
    require(pauseResult.value(QStringLiteral("state")) == QStringLiteral("pausing"),
            "pause did not request upload cancellation");
    QElapsedTimer pausedWait;
    pausedWait.start();
    QString state;
    while (pausedWait.elapsed() < 15000) {
        const QJsonArray uploads = output(registry.findForModel(
            "maichat_cloud_drive_list_pending_uploads")->execute("{}", largeContext))
            .value(QStringLiteral("uploads")).toArray();
        for (const QJsonValue& entry : uploads) {
            const QJsonObject item = entry.toObject();
            if (item.value(QStringLiteral("task_id")) == taskId) {
                state = item.value(QStringLiteral("state")).toString();
                break;
            }
        }
        if (state == QStringLiteral("paused")) break;
        QThread::msleep(20);
    }
    require(state == QStringLiteral("paused"), "paused upload did not stop with a retained checkpoint");
    require(QFileInfo(QDir(checkpointDir).filePath(taskId + QStringLiteral(".maicloud.json"))).isFile(),
            "paused upload checkpoint was lost");
    const QJsonObject repeatedPause = output(pause->execute(taskArgs.toStdString(), largeContext));
    std::cerr << "[owned-cloud-repeat-pause] listedState=" << state.toStdString() << " pauseReply="
              << QJsonDocument(repeatedPause).toJson(QJsonDocument::Compact).constData() << std::endl;
    require(repeatedPause.value(QStringLiteral("state")) == QStringLiteral("paused"),
            "pausing an already paused task should be idempotent");
    require(output(abort->execute(taskArgs.toStdString(), largeContext))
                .value(QStringLiteral("aborted")) == true,
            "aborted upload did not release its server session");
    require(!QFileInfo(QDir(checkpointDir).filePath(taskId + QStringLiteral(".maicloud.json"))).exists(),
            "aborted upload retained its checkpoint");
    require(abort->execute(taskArgs.toStdString(), largeContext).error().code() == MaiErrorCode::NotFound,
            "aborted upload remained addressable");
    QFile::remove(largePath);
    std::cout << "Desktop cloud Agent local TLS lifecycle PASS\n";
}
