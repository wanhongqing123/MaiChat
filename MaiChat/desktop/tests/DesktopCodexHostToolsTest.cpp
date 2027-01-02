#include "agent/AgentController.h"
#include "agent/RemoteAgentPanel.h"
#include "markdown/MarkdownLabel.h"
#include "connector/HostCodexPage.h"
#include "connector/HostCodexSource.h"
#include "connector/HostCodexTools.h"
#include "MaiSessionSchedule.h"
#include "MaiSessionTimeline.h"
#include <QSettings>
#include <QTimer>
#include "agent/DesktopSessionSyncChannel.h"
#include "agent/DesktopSessionAttachments.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopCodexSyncHost.h"
#include "MaiChatTools/DesktopRemoteSessionTools.h"
#include "ui/ConversationSourceView.h"
#include "ui/ConversationMessageView.h"
#include <QPushButton>
#include <QLabel>
#include "ui/ComposerTextEdit.h"
#include <QListWidget>
#include <QDialog>
#include <QProcess>
#include "MaiChatTools/MaiChatHostTools.h"
#include "MaiCloudDriveTools.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "storage/LocalMessageDatabase.h"

#include <QFile>
#include <QCryptographicHash>
#include <QImage>
#include <QElapsedTimer>
#include <QEvent>
#include <QSet>
#include <QJsonArray>
#include <QJsonDocument>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <httplib.h>
#include <atomic>
#include <thread>
#include <chrono>
#include <future>
#include <functional>

namespace {
QByteArray sse(const QJsonArray& events) {
    QByteArray result;
    for (const auto& event : events)
        result += "data: " + QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + "\n\n";
    return result;
}
// The wire schema may carry bounds in a field description instead of
// machine-readable fields. Verify each value at its original nesting level.
bool matchesSharedSchema(const QJsonValue& declared, const QJsonValue& wire) {
    if (declared == wire) return true;
    if (declared.isArray() && wire.isArray()) {
        const auto a = declared.toArray(), b = wire.toArray();
        if (a.size() != b.size()) return false;
        for (int i = 0; i < a.size(); ++i)
            if (!matchesSharedSchema(a[i], b[i])) return false;
        return true;
    }
    if (!declared.isObject() || !wire.isObject()) return false;
    const auto original = declared.toObject(), received = wire.toObject();
    auto description = received.value("description").toString().split(", ");
    for (auto it = original.begin(); it != original.end(); ++it) {
        if (it.key() == "minimum" || it.key() == "maximum" ||
            it.key() == "minLength" || it.key() == "maxLength") {
            if (description.contains(it.key() + "=" + it.value().toVariant().toString())) continue;
        }
        if (!matchesSharedSchema(it.value(), received.value(it.key()))) return false;
    }
    for (const auto& key : received.keys())
        if (key != "description" && !original.contains(key)) return false;
    return true;
}

struct Fixture {
    QTemporaryDir home, workspace, database;
    FakeRemoteIMClient* fake = nullptr;
    std::unique_ptr<RemoteIMApplication> app;
    std::shared_ptr<MaiSharedToolService> tools;
    std::atomic<unsigned> cloudCalls{0};
    bool parallelRead = false;
    std::atomic<bool> foldersFinished{false};
    std::atomic<bool> holdCloud{false}, cloudEntered{false}, cloudCanceled{false};
    explicit Fixture(bool localCommand = false) {
        auto client = std::make_unique<FakeRemoteIMClient>();
        fake = client.get();
        app = std::make_unique<RemoteIMApplication>(
            "owned-owner", std::move(client),
            std::make_unique<LocalMessageDatabase>(database.filePath("messages.sqlite")));
        app->setAccountProfileProvider(
            [] { return RemoteIMApplication::AccountProfile{true, "owned-account", "owned-owner", "Owned", "", ""}; });
        app->connectToService(123456, "owned-synthetic-signature");
        app->addContact("owned-peer", "Owned peer");
        fake->emitIncomingText("owned-peer", "owned-incoming");
        auto registry = std::make_unique<MaiToolRegistry>();
        registerMaiChatHostTools(*registry, *app);
        // Reuse the actual common cloud-tool parser/path/approval contract.
        // The ordinary cloud client has its separate owned TLS integration
        // suite; this receiver observes routing without any real cloud account.
        registerMaiCloudDriveTools(
            *registry, [this](const std::string& name, const std::string& args, const MaiToolContext& context) {
                ++cloudCalls;
                cloudEntered.store(true);
                if (parallelRead) {
                    // Require the second read to finish before releasing the first.
                    if (name == "maichat_cloud_drive_list_folders") {
                        foldersFinished.store(true);
                        return MaiToolResult::success(R"({"fixture":"owned-folders","folders":[]})");
                    }
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (!foldersFinished.load() && !context.isCanceled() && std::chrono::steady_clock::now() < deadline)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    if (!foldersFinished.load()) return MaiToolResult::failure(MaiErrorCode::Canceled, "read timed out");
                }
                if (holdCloud.load()) {
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
                    while (!context.isCanceled() && std::chrono::steady_clock::now() < deadline)
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    cloudCanceled.store(context.isCanceled());
                    return MaiToolResult::failure(MaiErrorCode::Canceled, "Owned cloud I/O canceled.");
                }
                const auto values = QJsonDocument::fromJson(QByteArray::fromStdString(args)).object();
                if (name == "maichat_cloud_drive_download_media") {
                    QFile file(values.value("output_path").toString());
                    if (!file.open(QIODevice::WriteOnly))
                        return MaiToolResult::failure(MaiErrorCode::Internal, "owned download failed");
                    file.write("owned-download");
                }
                return MaiToolResult::success(
                    R"({"fixture":"owned-cloud","accepted":true,"task_id":"owned-upload","media":[],"folders":[]})");
            });
        tools = std::make_shared<MaiSharedToolService>(std::move(registry));
        QFile content(workspace.filePath("owned.txt"));
        if (content.open(QIODevice::WriteOnly)) content.write("owned-file");
        QImage picture(2, 2, QImage::Format_RGB32);
        picture.fill(Qt::blue);
        picture.save(workspace.filePath("owned.png"));
        QFile environments(home.filePath("environments.toml"));
        // Only the opt-in command test uses the bundled executor in its temporary workspace.
        if (!localCommand && environments.open(QIODevice::WriteOnly)) environments.write("default=\"none\"\ninclude_local=false\n");
        QFile config(home.filePath("config.toml"));
        if (config.open(QIODevice::WriteOnly)) config.write("[features]\nrespect_system_proxy=false\n");
    }
    ~Fixture() {
        tools->revoke();
    }
};

// Start the real transport on both ends with the repository's in-memory
// session server. The fixture supplies a disposable CA and two test logins
// via stdin. Neither the logged-in app nor an external model participates.
void sharedConnectorOverWss() {
    QFile input;
    QVERIFY(input.open(stdin, QIODevice::ReadOnly));
    const auto config = QJsonDocument::fromJson(input.readLine()).object();
    const QUrl url(config["url"].toString());
    QVERIFY(url.scheme() == "wss" && url.host() == "127.0.0.1" && url.port() > 0);
    const auto ca = QByteArray::fromBase64(config["ca"].toString().toLatin1());
    QVERIFY(!ca.isEmpty() && !config["owner"].toString().isEmpty() && !config["phone"].toString().isEmpty());

    // The mixed case exceeds both the old 72 KiB placeholder and a WSS
    // frame. Compare one intact live message and one intact local history row.
    auto expected = config["doc"].isString()
        ? QStringLiteral("A finished\n") + QStringLiteral("结果🟢 | \"A\" \\\n").repeated(8400) + QStringLiteral("末行")
        : QStringLiteral("A finished");
    if (config["imageOnly"].toBool()) expected += QString(80 * 1024, 'x');
    HostCodexConnection host("owned");
    QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
    host.connectHost(qEnvironmentVariable("MAICHAT_CONNECTOR_TEST_FIXTURE"), false);
    QTRY_VERIFY_WITH_TIMEOUT(!catalog.empty(), 10000);
    host.selectThread("host-thread");
    QTRY_VERIFY(host.session("host-thread"));
    auto session = host.session("host-thread");
    auto local = session->port(MaiConversationSession::Access::Local);
    MaiConversationBinding binding;
    int inputs = 0, answers = 0, finished = 0, remoteReplies = 0;
    const bool voice = config["voice"].toBool();
    const auto mediaKind = voice ? QStringLiteral("audio") : QStringLiteral("image");
    bool localMedia = false, liveMedia = false;
    bool premature = false;
    local->open(binding.activate(session->identity()), [&](const MaiConversationEvent& event) {
        if (auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
            if (message->role == MaiConversationRole::User) {
                const auto& image = message->parts.back();
                localMedia = voice ? image.text == QStringLiteral("[语音]").toStdString() :
                             image.kind == MaiConversationPartKind::Image && !image.attachmentId.empty() &&
                             image.attachmentId.find("data:") == std::string::npos;
            }
            inputs += message->role == MaiConversationRole::User;
            if (message->role == MaiConversationRole::Assistant && !message->parts.empty() &&
                message->parts.front().kind == MaiConversationPartKind::Text) {
                premature |= !message->completedMillis || message->parts.front().text != expected.toStdString();
                ++answers;
            }
        }
        finished += std::holds_alternative<MaiConversationTurnOutcome>(event.body);
    });

    bool connected = false, registered = false, published = false, history = false;
    QString ticket;
    QJsonObject results;
    DesktopSessionSyncChannel owner(url, [&] { return config["owner"].toString(); }, nullptr, ca);
    DesktopSessionSyncChannel phone(url, [&] { return config["phone"].toString(); }, nullptr, ca);
    int chunks = 0;
    auto request = [&chunks](DesktopSessionSyncChannel& channel) {
        return [&channel, &chunks](const QString& path, const QByteArray& method, const QJsonObject& body,
                                  DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/publish") {
                QVERIFY(QJsonDocument(body).toJson(QJsonDocument::Compact).size() <= 95 * 1024);
                for (auto row : body["messages"].toArray())
                    if (row.toObject().contains("textChunk")) ++chunks;
            }
            channel.request(path, method, body, std::move(done));
        };
    };
    DesktopSessionSyncCoordinator sync(request(owner), [] { return nullptr; }, nullptr, "owned-desktop", "Desktop");
    DesktopSessionSyncCoordinator viewer(request(phone), [] { return nullptr; }, nullptr, "owned-phone", "Phone");
    sync.setConversationOwner({"owned", "owner-im"}, [] { return true; });
    sync.start();
    owner.setDeviceHandler([&](const auto& devices) { sync.acceptDevices(devices); });
    owner.setInboxHandler([&](const auto& inbox) { sync.acceptInbox(inbox); });
    owner.setConnectedHandler([&] { sync.connectionReady(); connected = true; });
    owner.setDisconnectedHandler([&] { sync.connectionLost(); connected = false; });
    phone.setConnectedHandler([&] {
        // Negotiate the same Session protocol as a signed-in phone.
        phone.request("session-sync/presence", "POST",
                      {{"device_id", "owned-phone"}, {"name", "Phone"}, {"sessions", QJsonArray{}},
                       {"maiim_version", 1}, {"maiim_controls", 1}, {"maiim_actions", 1}, {"maiim_parts", 1}},
                      [&](const auto&, const QString& error) { registered = error.isEmpty(); });
    });
    phone.setCatalogHandler([&](const auto& rows) { viewer.acceptCatalog(rows); });
    phone.setDeviceHandler([&](const auto& devices) { viewer.acceptDevices(devices); });
    phone.setInboxHandler([&](const auto& inbox) { viewer.acceptInbox(inbox); });
    viewer.setPayloadHandler([&](const QJsonObject&, const QString& kind, const QJsonObject& packet) {
        if (kind != "event") return;
        if (packet["type"] == "command_result")
            results.insert(packet["request_id"].toString(), packet["result"]);
        const auto permissions = packet["permissions"].toArray();
        if (!permissions.isEmpty()) ticket = permissions.first().toObject()["id"].toString();
        for (auto message : packet["messages"].toArray()) {
            const auto row = message.toObject();
            if (row["role"] == "user")
                for (const auto& part : row["parts"].toArray())
                    liveMedia |= part.toObject()["kind"] == mediaKind &&
                                 part.toObject()["attachment_id"] == config["attachment"];
            if (row["role"] != "assistant") continue;
            for (auto part : row["parts"].toArray()) {
                if (part.toObject()["kind"] != "text") continue;
                ++remoteReplies;
                premature |= row["active"].toBool() || part.toObject()["text"] != expected;
                published |= part.toObject()["text"] == expected;
            }
        }
    });
    // Two separate installations must not race on a shared session-local.sqlite.
    // Each channel resolves its AppLocalDataLocation while connecting.
    const auto application = QCoreApplication::applicationName();
    const auto restore = qScopeGuard([&] { QCoreApplication::setApplicationName(application); });
    QCoreApplication::setApplicationName(application + "-host");
    owner.start();
    QTRY_VERIFY_WITH_TIMEOUT(connected, 10000);
    QCoreApplication::setApplicationName(application + "-phone");
    phone.start();
    QTRY_VERIFY_WITH_TIMEOUT(connected && registered, 10000);
    QCoreApplication::setApplicationName(application);
    const auto id = sync.shareConversation(session, "Owned");
    QVERIFY(!id.isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(!sync.remoteDevices().isEmpty() && viewer.remoteSessions().size() == 1, 10000);
    const auto room = viewer.remoteSessions().first().toObject();
    QCOMPARE(room["id"].toString(), id);
    // Opening the local page establishes the subscription. Pre-open host
    // transcripts must not appear on the remote device.
    bool opened = false;
    viewer.requestRemoteHistory(room, {}, 8, [&](const auto& page, const QString& error) {
        opened = error.isEmpty() && page["messages"].toArray().isEmpty();
    });
    QTRY_VERIFY(opened);
    // An IM route update alone does not change the account owning the grant.
    sync.setConversationOwner({"owned", "updated-im-route"}, [] { return true; });
    QVERIFY(sync.isShared(id));
    sync.setConversationOwner({"owned", "owner-im"}, [] { return true; });
    const QString promptId = config["sameAccountOnly"].toBool() ?
        "mct-8f51cc85-5d45-4683-91ab-51c5019a0101" : "8f51cc85-5d45-4683-91ab-51c5019a0101";
    const QString approvalId = "8f51cc85-5d45-4683-91ab-51c5019a0102";
    // The IM owner and the cloud account are distinct even for one login.
    DesktopVideoCircleAccess access;
    access.authBaseUrl = access.mediaBaseUrl = "https://127.0.0.1:" + QString::number(url.port());
    access.accountToken = config["owner"].toString();
    access.accountId = "other-cloud";
    access.caPem = ca;
    access.proxyUrl = "";
    const bool imageOnly = config["imageOnly"].toBool();
    QJsonObject prompt{{"action", "prompt"}, {"requestId", promptId}, {"text", imageOnly ? "" : "test input"},
        {"attachments", QJsonArray{QJsonObject{{"attachment_id", config["attachment"]}}}}};
    const auto accepted = [](const QJsonObject&, const QString& error) { QVERIFY(error.isEmpty()); };
    // Reject other users before download and revalidate the cloud account
    // after fetching. Neither failure may forward a text-only fallback.
    auto rejectedInput = [&](const QString& request) {
        auto invalid = prompt;
        invalid["requestId"] = request;
        viewer.sendRemoteCommand(room, invalid, accepted);
        QTRY_VERIFY_WITH_TIMEOUT(results.contains(request), 10000);
        QCOMPARE(results[request].toObject()["ok"].toBool(true), false);
        QCOMPARE(inputs, 0);
    };
    sync.setAttachmentAccessProvider([access] { return access; });
    rejectedInput("8f51cc85-5d45-4683-91ab-51c5019a0103");
    access.accountId = "owned";
    sync.setAttachmentAccessProvider([snapshot = access]() mutable {
        const auto first = snapshot;
        snapshot.accountId = "switched-account";
        return first;
    });
    rejectedInput("8f51cc85-5d45-4683-91ab-51c5019a0104");
    sync.setAttachmentAccessProvider([access] { return access; });
    QTemporaryDir files;
    QVERIFY(files.isValid());
    if (config["doc"].isString()) {
        sync.setConnectorCreateHandler({}, {}, [&](const QString& thread) {
            return thread == "host-thread" ? files.path() : QString();
        });
        auto attachments = prompt["attachments"].toArray();
        attachments.append(QJsonObject{{"attachment_id",config["doc"]}});
        prompt["attachments"] = attachments;
    }
    viewer.sendRemoteCommand(room, prompt, accepted);
    QTRY_VERIFY_WITH_TIMEOUT(results.contains(promptId), 10000);
    QVERIFY2(results[promptId].toObject()["ok"].toBool(), qPrintable(results[promptId].toObject()["error"].toString()));
    QTRY_COMPARE(inputs, 1);
    if (config["doc"].isString()) {
        const QDir folder(files.filePath(".maichat/session-attachments"));
        const auto names = folder.entryList(QDir::Files);
        QCOMPARE(names.size(),1);
        QFile saved(folder.filePath(names.first()));
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(),QByteArray("owned-document"));
    }
    const auto receipt = results.take(promptId);
    QVERIFY(!receipt.toObject()["user_message_id"].toString().isEmpty());
    viewer.sendRemoteCommand(room, prompt, accepted);
    QTRY_VERIFY_WITH_TIMEOUT(results.contains(promptId), 10000);
    // Repeated command receipts can omit the original display-only payload.
    QVERIFY(results[promptId].toObject()["ok"].toBool());
    QCOMPARE(results[promptId].toObject()["user_message_id"], receipt.toObject()["user_message_id"]);
    QTRY_VERIFY_WITH_TIMEOUT(!ticket.isEmpty(), 10000);
    QCOMPARE(answers, 0);
    QCOMPARE(remoteReplies, 0);
    QVERIFY(!premature);
    viewer.sendRemoteCommand(room, {{"action", "permission"}, {"requestId", approvalId},
                                    {"id", ticket}, {"decision", "approved"}}, accepted);
    // Report which boundary is missing (transport ACK, local turn or remote publication).
    QTRY_VERIFY_WITH_TIMEOUT(results[approvalId].toObject()["ok"].toBool(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 10000);
    QTRY_VERIFY2_WITH_TIMEOUT(published, qPrintable(QString("chunks=%1 replies=%2 premature=%3")
        .arg(chunks).arg(remoteReplies).arg(premature)), 10000);
    QCOMPARE(inputs, 1);
    QVERIFY(liveMedia);
    QVERIFY(localMedia);
    QCOMPARE(answers, 1);
    QCOMPARE(remoteReplies, 1);
    if (promptId.startsWith("mct-")) {
        // The status lookup has its own command ID, distinct from all input attempts.
        const auto query = QUuid::createUuid().toString(QUuid::WithoutBraces);
        viewer.sendRemoteCommand(room,{{"action","connector_command"},{"requestId",query},
            {"name","task_result"},{"argument",promptId}},accepted);
        QTRY_VERIFY_WITH_TIMEOUT(results.contains(query),10000);
        const auto task = results.value(query).toObject();
        QVERIFY2(task["ok"].toBool(), qPrintable(task["error"].toString()));
        QCOMPARE(task["status"].toString(),QString("completed"));
        QVERIFY(!task["turn_id"].toString().isEmpty());
        QVERIFY(task["summary"].toString().startsWith("A finished"));
        QVERIFY(task["summary"].toString().size() <= 2048);
    }
    if (config["doc"].isString()) QVERIFY(chunks > 1);
    else QCOMPARE(chunks, 0);
    QVERIFY(!premature);
    viewer.requestRemoteHistory(room, {}, 8, [&](const auto& page, const QString& error) {
        const auto bytes = QJsonDocument(page).toJson(QJsonDocument::Compact);
        bool complete = false, original = false;
        for (const auto& message : page["messages"].toArray()) {
            const auto row = message.toObject();
            const auto parts = row["parts"].toArray();
            if (row["role"] == "assistant" && parts.size() == 1)
                complete = parts.first().toObject()["text"] == expected;
            // Compare fields, not substrings of file MIME types or encoded JSON.
            if (row["role"] != "user" || row["id"] != receipt.toObject()["user_message_id"]) continue;
            const int index = imageOnly ? 0 : 1;
            const bool document = config["doc"].isString();
            original = parts.size() == index + 1 + int(document) &&
                       (imageOnly || parts.first().toObject()["text"] == "test input") &&
                       parts.at(index).toObject()["kind"] == mediaKind &&
                       parts.at(index).toObject()["attachment_id"] == config["attachment"] &&
                       (!document || parts.last().toObject()["attachment_id"] == config["doc"]);
        }
        history = complete && original && error.isEmpty() && !bytes.contains("data:image") && !bytes.contains("data:audio") &&
                  !bytes.contains(".maichat/session-attachments/") && page["messages"].toArray().size() == 2;
    });
    QTRY_VERIFY_WITH_TIMEOUT(history, 10000);
    sync.unshareConversation(id);
    QTRY_VERIFY_WITH_TIMEOUT(viewer.remoteSessions().isEmpty(), 10000);
    bool rejected = false;
    viewer.sendRemoteCommand(room, prompt, [&](const auto&, const QString& error) { rejected = !error.isEmpty(); });
    QVERIFY(rejected);
    QVERIFY(local->capabilities().send);

    // Reopen the same native thread after the grant is replaced. Only the
    // two messages received by this viewer may survive, never the host-only
    // pre-open transcript or controls belonging to the revoked grant.
    const auto reopened = sync.shareConversation(session, "Renamed");
    QVERIFY(!reopened.isEmpty() && reopened != id);
    QTRY_VERIFY_WITH_TIMEOUT(viewer.remoteSessions().size() == 1, 10000);
    const auto next = viewer.remoteSessions().first().toObject();
    QCOMPARE(next["id"].toString(), reopened);
    QJsonObject recovered;
    bool reloaded = false;
    viewer.requestRemoteHistory(next, {}, 8, [&](const auto& page, const QString& error) {
        QVERIFY(error.isEmpty());
        QCOMPARE(page["messages"].toArray().size(), 2);
        QVERIFY(page["permissions"].toArray().isEmpty() && page["questions"].toArray().isEmpty());
        recovered = page;
        reloaded = true;
    });
    QTRY_VERIFY_WITH_TIMEOUT(reloaded, 5000);
    QCOMPARE(remoteReplies, 1);
    if (!voice && !imageOnly && !config["doc"].isString()) {
        // Display the actual SQLite page, not a reconstructed owner response.
        // The owner revoked the old room's server attachment. Use an
        // isolated viewer cache to test rendering without reusing its grant.
        const auto cached = files.filePath("local-preview.png");
        QImage thumbnail(120, 70, QImage::Format_RGB32);
        thumbnail.fill(QColor("#478EA9"));
        QVERIFY(thumbnail.save(cached));
        RemoteAgentPanel panel(nullptr, files.filePath("reopened.json"));
        panel.setDownloadHandler([&](const QJsonObject& route, const QString& file, auto done) {
            QCOMPARE(route["id"].toString(), reopened);
            QCOMPARE(file, config["attachment"].toString());
            done(cached, {});
        });
        panel.resize(800, 560);
        panel.openSession(next);
        panel.show();
        panel.receivePayload(next, "history_page", recovered);
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        int visibleReplies = 0;
        for (auto* label : panel.findChildren<MarkdownLabel*>("messageMarkdownView"))
            if (label->isVisible() && label->markdown() == expected) ++visibleReplies;
        QCOMPARE(visibleReplies, 1);
        const auto* preview = panel.findChild<QLabel*>("messageImageLabel");
        QVERIFY(preview);
        QTRY_VERIFY(!preview->pixmap().isNull());
        const auto capture = qEnvironmentVariable("MAICHAT_REOPEN_CAPTURE");
        if (!capture.isEmpty()) QVERIFY(panel.grab().save(capture));
    }
    sync.unshareConversation(reopened);
    QTRY_VERIFY_WITH_TIMEOUT(viewer.remoteSessions().isEmpty(), 10000);

    // Allow the turn-delivery regression to run without a friend authority.
    // The default suite continues through all cross-account checks below.
    if (config["sameAccountOnly"].toBool()) {
        host.disconnectHost();
        QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().isEmpty(), 5000);
        return;
    }
    // A separate account may connect to MaiIM, but has no session access.
    DesktopSessionSyncChannel visitor(url, [&] { return config["visitor"].toString(); }, nullptr, ca);
    bool online = false;
    visitor.setConnectedHandler([&] {
        visitor.request("session-sync/presence", "POST",
            {{"device_id","visitor"},{"name","Visitor"},{"sessions",QJsonArray{}}},
            [&](const auto&,const QString& error) { online = error.isEmpty(); });
    });
    visitor.start();
    QTRY_VERIFY_WITH_TIMEOUT(online, 10000);
    // Even a legacy visitor on a valid socket cannot read the owner's rooms.
    bool rejectedCatalog = false;
    visitor.request("session-sync/friend-session","POST",{{"action","catalog"},{"peer_im_id","owner-im"}},
        [&](const QJsonObject& data,const QString& error) {
            rejectedCatalog = !error.isEmpty() && data["sessions"].toArray().isEmpty();
        });
    QTRY_VERIFY_WITH_TIMEOUT(rejectedCatalog,10000);

    // Same-account phone lifecycle messages travel through the real service.
    // The connector start callback must publish the new room before success.
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    sync.setDefaultWorkspaceDirectory(workspace.filePath("embedded-agent"));
    const auto connectorWorkspace = workspace.filePath("connector/workspace");
    sync.setConnectorCreateHandler([&](const QString& backend, const QString& path, bool remote, auto current, auto done) {
        QVERIFY(remote && current());
        if (backend == "host-antigravity") return done({});
        QCOMPARE(backend, "host-codex");
        QCOMPARE(path, connectorWorkspace);
        host.createThread(path, [&, done = std::move(done)](const QString& native) {
            done(sync.shareConversation(host.session(native), "From phone"));
        });
    }, {}, {}, connectorWorkspace);
    QJsonObject created;
    QString createError;
    // Create binds to the live device epoch, not the revoked room above.
    const auto findHost = [&] {
        for (const auto& value : viewer.remoteDevices()) {
            const auto device = value.toObject();
            if (device["device_id"] == room["device_id"] && device["online"].toBool()) return device;
        }
        return QJsonObject{};
    };
    QTRY_VERIFY_WITH_TIMEOUT(!findHost().isEmpty(), 10000);
    const auto currentHost = findHost();
    QCOMPARE(currentHost["device_id"], room["device_id"]);
    viewer.sendRemoteLifecycle(currentHost,
        {{"action","session_create"},{"backend","host-codex"}},
        [&](const QJsonObject& result, const QString& error) { created = result; createError = error; });
    QTRY_VERIFY_WITH_TIMEOUT(!created.isEmpty() || !createError.isEmpty(), 10000);
    QVERIFY2(createError.isEmpty(), qPrintable(createError));
    const auto createdId = created["session_id"].toString();
    QVERIFY(createdId.startsWith("hcx_") && sync.isShared(createdId));
    QTRY_VERIFY_WITH_TIMEOUT(viewer.remoteSessions().size() == 1 &&
        viewer.remoteSessions().first().toObject()["id"] == createdId, 10000);
    sync.unshareConversation(createdId);
    // An unavailable Google provider must never create a Codex or embedded chat.
    created = {};
    viewer.sendRemoteLifecycle(currentHost,{{"action","session_create"},{"backend","host-antigravity"}},
        [&](const QJsonObject& result,const QString& error) { created = result; createError = error; });
    QTRY_VERIFY_WITH_TIMEOUT(!created.isEmpty() || !createError.isEmpty(),10000);
    QVERIFY(!created["ok"].toBool() && !created.contains("session_id"));
    host.disconnectHost();
    // Let the connector retire its pipe before the Qt event loop exits.
    QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().isEmpty(), 5000);
}
}  // namespace

class DesktopCodexHostToolsTest : public QObject {
    Q_OBJECT
    QTemporaryDir settingsRoot_;
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
        // QTEST_MAIN does not set an organization on Windows. Give even a
        // single filtered test a writable store without touching user settings.
        QVERIFY(settingsRoot_.isValid());
        QCoreApplication::setOrganizationName(QStringLiteral("MaiChatTests"));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsRoot_.path());
        QSettings settings;
        settings.setValue("fixture/write-check", true);
        settings.sync();
        QCOMPARE(settings.status(), QSettings::NoError);
        QVERIFY(QSettings().value("fixture/write-check").toBool());
    }
    void connectorImageEcho();
    void connectorPhaseOne();
    void sharedDirectoryAndAdmission();
    void queuedWriteChecksCancellationOnApplicationThread_data();
    void queuedWriteChecksCancellationOnApplicationThread();
    void originalDynamicCallThroughSharedTools_data();
    void originalDynamicCallThroughSharedTools();
};

void DesktopCodexHostToolsTest::queuedWriteChecksCancellationOnApplicationThread_data() {
    QTest::addColumn<QString>("tool");
    QTest::addColumn<QString>("decision");
    for (const auto& name : {QString("maichat_send_text"), QString("maichat_reply_message")})
        for (const auto& action : {QString("allow"), QString("stop"), QString("revoke")})
            QTest::newRow(qPrintable(name + "-" + action)) << name << action;
}

void DesktopCodexHostToolsTest::queuedWriteChecksCancellationOnApplicationThread() {
    QFETCH(QString, tool);
    QFETCH(QString, decision);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owned-owner", std::move(client));
    app.addContact("owned-peer", "Owned peer");
    fake->emitIncomingText("owned-peer", "owned-before-reply");
    const auto messageId = app.chatState().messagesWith("owned-peer").back().id;
    auto registry = std::make_unique<MaiToolRegistry>();
    registerMaiChatHostTools(*registry, app);
    auto service = std::make_shared<MaiSharedToolService>(std::move(registry));
    auto canceled = service->createCancellation();
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    MaiToolContext context;
    context.sessionId = "owned-thread";
    context.turnId = "owned-turn";
    context.callId = "owned-call";
    context.root = workspace.path().toStdString();
    context.cancel = canceled.get();
    QJsonObject values{{"peer_id", "owned-peer"}, {"text", "owned-write"}};
    if (tool == "maichat_reply_message") values.insert("message_id", messageId);
    const auto arguments = QJsonDocument(values).toJson(QJsonDocument::Compact).toStdString();
    // Inject Stop/revoke at the actual queued UI invocation, after the worker
    // has passed service admission. No timing sleeps or native model are needed.
    struct DispatchGate final : QObject {
        std::function<void()> beforeDispatch;
        bool entered = false;
        bool eventFilter(QObject*, QEvent* event) override {
            if (!entered && event->type() == QEvent::MetaCall) {
                entered = true;
                beforeDispatch();
            }
            return false;
        }
    } gate;
    gate.beforeDispatch = [&] {
        if (decision == "stop") canceled->store(true);
        if (decision == "revoke") service->revoke();
    };
    QCoreApplication::sendPostedEvents(&app, QEvent::MetaCall);
    app.installEventFilter(&gate);
    auto result = std::async(std::launch::async, [service, context, tool, arguments] {
        return service->executeCodex(tool.toStdString(), arguments, context, [] { return true; });
    });
    QTRY_VERIFY_WITH_TIMEOUT(result.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready, 5000);
    app.removeEventFilter(&gate);
    const auto completed = result.get();
    QVERIFY(gate.entered);
    if (decision == "allow") {
        QVERIFY(!completed.hasError());
        QCOMPARE(fake->lastText(), QString("owned-write"));
    } else {
        QVERIFY2(fake->lastText().isEmpty(), "A canceled queued write reached the original IM sender");
        QVERIFY(completed.hasError());
        QCOMPARE(completed.error().code(), MaiErrorCode::Canceled);
    }
}

// Run only under run_connector_host_tools.py. The supplier and IM transport
// are owned fakes; the app-server, message service and scheduler are real.
// Use the actual connector session port. Unlike a direct image input
// provider it must resolve opaque IDs through the bound host source.
void DesktopCodexHostToolsTest::connectorImageEcho() {
    HostCodexConnection host("owner");
    QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
    host.connectHost(QCoreApplication::applicationDirPath() + "/host_codex_connector_test"
#ifdef Q_OS_WIN
        ".exe"
#endif
        , false);
    QTRY_VERIFY(!catalog.empty());
    host.selectThread("host-thread");
    QTRY_VERIFY(host.session("host-thread"));
    const auto session = host.session("host-thread");
    const auto source = host.source("host-thread");
    QTemporaryDir dir;
    const auto path = dir.filePath("sample.png");
    QImage sample(320, 180, QImage::Format_RGB32);
    sample.fill(QColor("#3899aa"));
    QVERIFY(sample.save(path));
    for (const bool reopen : {false, true}) {
        ConversationSourceView view;
        view.resize(820, 600);
        view.enableInlineImages({}, [source](const auto& key) { return source->preparedImagePath(key); });
        view.setSource(session->port(MaiConversationSession::Access::Local), session->identity());
        view.show();
        if (!reopen) {
            auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
            auto* send = view.findChild<QPushButton*>("conversationSourceSend");
            QVERIFY(editor && send);
            view.appendFiles({path, path});
            QTRY_COMPARE(view.findChildren<QLabel*>("draftImageThumbnail").size(), 2);
            editor->setPlainText("image-echo-fixture");
            QTRY_VERIFY(send->isEnabled());
            send->click();
        }
        const auto confirmed = [&] {
            int images = 0;
            bool answer = false;
            for (auto* widget : view.findChildren<QWidget*>()) {
                auto* row = dynamic_cast<ConversationMessageView*>(widget);
                if (!row) continue;
                if (row->logicalMessageId() == "real-turn/assistant") answer = true;
                if (row->logicalMessageId() != "real-turn/user") continue;
                auto* label = row->findChild<QLabel*>("messageImageLabel");
                if (label && !label->pixmap().isNull()) ++images;
            }
            return images == 2 && answer;
        };
        QTRY_VERIFY(confirmed());
        const auto capture = qEnvironmentVariable("MAICHAT_CAPTURE_CONNECTOR");
        if (!capture.isEmpty()) QVERIFY(view.grab().save(capture + (reopen ? "/history.png" : "/reply.png")));
    }
}

void DesktopCodexHostToolsTest::connectorPhaseOne() {
    const auto program = qEnvironmentVariable("MAICHAT_ISOLATED_HOST_CLI");
    if (program.isEmpty()) QSKIP("Use the isolated connector tools harness");
    const auto root = QFileInfo(HostCodexTransport::defaultWorkspace("test")).dir();
    QFile config(root.filePath("home/config.toml"));
    QVERIFY(QFile::exists(root.filePath("home/maichat-loopback-only")));
    QVERIFY(config.open(QIODevice::ReadOnly) && config.readAll().contains("http://127.0.0.1:"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, root.absolutePath());
    Fixture fixture;
    // Upgrades from 7.1.8 can have a saved false flag. Neither that value
    // nor a missing preference should suppress a managed thread's catalog.
    const auto account = QCryptographicHash::hash("test", QCryptographicHash::Sha256).toHex();
    QSettings().setValue("connectorTools/v1/" + QString::fromLatin1(account) + "/enabled", false);
    HostCodexConnection host("test");
    HostCodexTools tools(&host, fixture.tools, [] { return true; }, nullptr);
    bool created = false, forwarded = false;
    QString delegatedRequest;
    QJsonObject remote{{"device_slot", "windows"}, {"device_id", "owned-pc"}, {"login_session_id", "fixture-login"},
                       {"id", "hcx_fixture"},      {"online", true},          {"device_name", "Test PC"},
                       {"title", "Fixture"}};
    // MSVC rejects capturing sync in its own initializer. Bind the fake
    // inbox after construction and before starting the coordinator.
    DesktopSessionSyncCoordinator* inbox = nullptr;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            done({{"login_session_id", "owned-login"}}, {});
            const bool invoke = path == "session-sync/session.invoke";
            if (!invoke && (path != "session-sync/send" || body["kind"] != "command")) return;
            QVERIFY(inbox);
            const auto target = body["session_id"].toString();
            const auto action = body[invoke ? "operation" : "payload"].toObject();
            if (target == "session_lifecycle") {
                QVERIFY(action["action"] == "session_create" && action["backend"] == "host-codex");
                created = true;
                inbox->acceptInbox({QJsonObject{
                    {"id", 301},
                    {"kind", "event"},
                    {"session_id", target},
                    {"from_slot", "windows"},
                    {"from_login_session_id", "fixture-login"},
                    {"payload", QJsonObject{{"type", "command_result"},
                                            {"command_id", body["client_message_id"]},
                                            {"result", QJsonObject{{"ok", true}, {"session_id", "hcx_fixture"}}}}}}});
            } else if (action["action"] == "connector_command") {
                QVERIFY(invoke && forwarded && target == "hcx_fixture" && action["name"] == "task_result");
                QCOMPARE(action["argument"].toString(),delegatedRequest);
                tools.receiveResult(remote,{{"type","command_result"},{"command_id",body["callback_id"]},
                    {"result",QJsonObject{{"ok",true},{"turn_id","remote-turn"},{"status","completed"},
                                          {"summary","remote-complete"}}}});
            } else {
                delegatedRequest = action["requestId"].toString();
                QVERIFY(delegatedRequest.startsWith("mct-"));
                QVERIFY(!forwarded && target == "hcx_fixture" && action["action"] == "prompt" &&
                        action["text"] == "remote task");
                forwarded = true;
                auto stale = remote;
                stale["login_session_id"] = "stale";
                tools.receiveResult(stale,
                                    {{"type", "command_result"},
                                     {"request_id", action["requestId"]},
                                     {"result", QJsonObject{{"ok", true}, {"user_message_id", "stale-result"}}}});
                QVERIFY(invoke);
                inbox->acceptInbox({QJsonObject{
                    {"kind", "event"},
                    {"session_id", target},
                    {"invoke_epoch", "fixture-epoch"},
                    {"from_slot", "windows"},
                    {"from_login_session_id", "fixture-login"},
                    {"payload",
                     QJsonObject{{"type", "command_result"},
                                 {"command_id", body["callback_id"]},
                                 {"result", QJsonObject{{"ok", true}, {"user_message_id", "accepted-by-pc"},{"turnId","remote-turn"}}}}}}});
            }
        },
        [] { return nullptr; }, nullptr, "isolate", "Test Mac");
    inbox = &sync;
    sync.setConversationOwner({"test", "owned-owner"}, [] { return true; });
    sync.setPayloadHandler(
        [&tools](const auto& owner, const auto&, const auto& payload) { tools.receiveResult(owner, payload); });
    sync.start();
    sync.connectionReady();
    sync.acceptDevices({remote});
    remote["invoke_epoch"] = "fixture-epoch";
    sync.acceptCatalog({remote});
    tools.setSync(&sync);
    QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
    QSignalSpy selected(&host, &HostCodexConnection::selected);
    host.connectHost(program, false);
    QTRY_VERIFY_WITH_TIMEOUT(!catalog.isEmpty(), 20000);
    host.createThread(fixture.workspace.path());
    QTRY_COMPARE_WITH_TIMEOUT(selected.size(), 1, 32000);
    const auto id = selected.front().front().toString();
    const auto session = host.session(id);
    QVERIFY(session);
    {
        DesktopCodexSyncHost relay(sync);
        const auto room = relay.share(session, "Private");
        QVERIFY(!room.isEmpty());
        relay.publishPresence();
        QJsonObject denied;
        relay.handle(
            {{"session_id", room},
             {"from_slot", "windows"},
             {"from_login_session_id", "fixture-login"},
             {"client_message_id", "foreign-message"},
             {"payload",
              QJsonObject{{"action", "prompt"}, {"requestId", "foreign-message"}, {"text", "must not execute"}}}},
            [&](const QJsonObject& result) { denied = result; });
        QVERIFY(!denied["ok"].toBool() && denied["error"].toString().contains("停用"));
    }
    const auto port = session->port(MaiConversationSession::Access::Local);
    const MaiConversationScope scope{session->identity(), 1};
    int approvals = 0, completed = 0;
    QString failure;
    port->open(scope, [&](const MaiConversationEvent& event) {
        if (const auto* a = std::get_if<MaiConversationApproval>(&event.body)) {
            ++approvals;
            const bool accept = a->summary.find("owned-approved") != std::string::npos;
            if (accept) QVERIFY(fixture.fake->lastText().isEmpty());
            QTimer::singleShot(0, &host, [&, ticket = a->permissionId, accept] {
                port->dispatch({scope, "choice-" + ticket,
                                MaiConversationPermissionDecision{ticket, accept ? "accept" : "decline"}});
            });
        }
        if (const auto* f = std::get_if<MaiConversationFailure>(&event.body))
            failure = QString::fromStdString(f->message);
        if (const auto* end = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
            QVERIFY(end->state == MaiConversationTurnState::Completed);
            ++completed;
        }
    });
    port->dispatch({scope, "start", MaiConversationSend{"phase-one-fixture"}});
    QTRY_VERIFY_WITH_TIMEOUT(completed >= 1 || !failure.isEmpty(), 90000);
    QVERIFY2(failure.isEmpty(), qPrintable(failure));
    QCOMPARE(approvals, 6);
    QCOMPARE(fixture.fake->lastText(), QString("owned-approved"));
    QCOMPARE(fixture.fake->lastTextPeerId(), QString("owned-peer"));
    QVERIFY(created && forwarded);
    QCOMPARE(fixture.cloudCalls.load(), 0u);
    // Disconnect the CLI before the due date. A new room must rebind the
    // task to the original persisted native thread, without selecting it.
    port->close();
    host.disconnectHost();
    QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().isEmpty(), 5000);
    catalog.clear();
    host.connectHost(program, false);
    QTRY_VERIFY_WITH_TIMEOUT(!catalog.isEmpty(), 20000);
    for (const auto& value : catalog.last().first().toJsonArray())
        host.registerThread(value.toObject());
    const auto restored = host.session(id);
    QVERIFY(restored);
    const auto monitor = restored->port(MaiConversationSession::Access::Local);
    const MaiConversationScope next{restored->identity(), 2};
    std::string canceledTicket;
    bool withdrawn = false, interrupted = false;
    monitor->open(next, [&](const MaiConversationEvent& event) {
        if (const auto* end = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
            if (end->state == MaiConversationTurnState::Canceled)
                interrupted = true;
            else if (end->state == MaiConversationTurnState::Completed)
                ++completed;
        }
        if (const auto* a = std::get_if<MaiConversationApproval>(&event.body)) canceledTicket = a->permissionId;
        if (const auto* removed = std::get_if<MaiConversationApprovalRemoved>(&event.body))
            withdrawn |= removed->permissionId == canceledTicket;
    });
    QTRY_VERIFY_WITH_TIMEOUT(completed == 2, 55000);
    QCOMPARE(selected.size(), 1);
    const auto db = MaiSessionScheduleStore::open(root.filePath("scheduled-tasks.sqlite").toStdString());
    QVERIFY(db);
    const auto finished = [&] {
        const auto list = db.value()->list(id.toStdString());
        if (!list) return false;
        for (const auto& task : list.value())
            if (task.title == "Soon") return task.status == "completed" && !task.messageId.empty();
        return false;
    };
    QTRY_VERIFY(finished());
    monitor->dispatch({next, "cancel-test", MaiConversationSend{"abort fixture"}});
    QTRY_VERIFY_WITH_TIMEOUT(!canceledTicket.empty(), 15000);
    monitor->dispatch({next, "stop", MaiConversationInterrupt{}});
    QTRY_VERIFY_WITH_TIMEOUT(withdrawn && interrupted, 15000);
    monitor->dispatch({next, "late", MaiConversationPermissionDecision{canceledTicket, "accept"}});
    QCOMPARE(fixture.fake->lastText(), QString("owned-approved"));
    monitor->close();
    host.disconnectHost();
    QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().isEmpty(), 5000);
}

void DesktopCodexHostToolsTest::sharedDirectoryAndAdmission() {
    Fixture fixture;
    const auto specs = fixture.tools->codexSpecs();
    QCOMPARE(specs.size(), std::size_t(14));
    QSet<QString> names;
    for (const auto& spec : specs) names.insert(QString::fromStdString(spec.tool.name));
    QVERIFY(!names.contains("maichat_broadcast_text"));
    QVERIFY(!names.contains("maichat_cloud_drive_delete_media"));
    QVERIFY(!names.contains("ffmpeg"));
    MaiToolRegistry selfTools;
    fixture.tools->addProxies(selfTools);
    // One account declaration must produce identical model-facing contracts.
    for (const auto& entry : specs) {
        const auto* tool = selfTools.findForModel(entry.tool.name);
        QVERIFY(tool);
        const auto spec = tool->specForModel({});
        QCOMPARE(spec.name, entry.tool.name);
        QCOMPARE(spec.parametersJson, entry.tool.parametersJson);
        QCOMPARE(spec.description, entry.tool.description);
        QVERIFY(spec.inputGrammar.empty());
        QCOMPARE(entry.requiresApproval, tool->requiresPerCallApproval("{}"));
        // Only outbound IM calls in this account directory must ignore full access.
        const bool sendsMessage = spec.name == "maichat_send_text" || spec.name == "maichat_send_media" ||
                                  spec.name == "maichat_reply_message";
        QCOMPARE(tool->requiresMandatoryApproval("{}"), sendsMessage);
        if (sendsMessage) QVERIFY(entry.requiresApproval);
    }
    auto cancel = fixture.tools->createCancellation();
    MaiToolContext context;
    context.sessionId = "owned-native-thread";
    context.turnId = "owned-turn";
    context.callId = "owned-call";
    context.root = fixture.workspace.path().toStdString();
    context.cancel = cancel.get();
    auto denied = fixture.tools->executeCodex("maichat_send_text", R"({"peer_id":"owned-peer","text":"unapproved"})",
                                              context, {});
    QVERIFY(denied.hasError());
    QVERIFY(fixture.fake->lastText().isEmpty());
    QVERIFY(fixture.tools->executeCodex("maichat_cloud_drive_list_media", "[]", context, {}).hasError());
    QVERIFY(
        fixture.tools->executeCodex("maichat_cloud_drive_delete_media", "{}", context, [] { return true; }).hasError());
    QCOMPARE(fixture.cloudCalls.load(), 0u);
    QVERIFY(!selfTools.find("maichat_cloud_drive_list_media")->execute("{}", context).hasError());
    QVERIFY(!fixture.tools->executeCodex("maichat_cloud_drive_list_media", "{}", context, {}).hasError());
    QCOMPARE(fixture.cloudCalls.load(), 2u);  // Both backends reached the same receiver/state.
    QVERIFY(!selfTools.shutdown());           // Retiring the self Agent does not retire account tools.
    QVERIFY(fixture.tools->isActive());
    fixture.tools->revoke();
    QVERIFY(cancel->load());
    MaiToolRegistry afterRevoke;
    fixture.tools->addProxies(afterRevoke);
    QVERIFY(afterRevoke.isEmpty());
    QVERIFY(fixture.tools->codexSpecs().empty());
    QVERIFY(fixture.tools->executeCodex("maichat_cloud_drive_list_media", "{}", context, {}).hasError());
    QVERIFY(selfTools.find("maichat_cloud_drive_list_media")->execute("{}", context).hasError());
    QCOMPARE(fixture.cloudCalls.load(), 2u);
}

void DesktopCodexHostToolsTest::originalDynamicCallThroughSharedTools_data() {
    QTest::addColumn<QString>("tool");
    QTest::addColumn<QString>("mode");
    for (const auto& tool : MaiSharedToolService::accountToolNames())
        QTest::newRow(tool.c_str()) << QString::fromStdString(tool) << "allow";
    if (qEnvironmentVariableIsSet("MAICHAT_OWNED_SYNC_UI"))
        QTest::newRow("phone-ui-owner") << "maichat_send_text" << "phone-ui";
    if (qEnvironmentVariableIsSet("MAICHAT_CONNECTOR_WSS_TEST"))
        QTest::newRow("sync-connector-wss") << "maichat_send_text" << "sync-connector-wss";
    for (const char* row : {"connector-create", "connector-create-mac", "connector-create-windows",
                            "connector-disconnected", "connector-missing-directory",
                            "connector-reject-device"})
        QTest::newRow(row) << "maichat_codex_connector_create" << QString::fromLatin1(row);
    QTest::newRow("sync-connector") << "maichat_send_text" << "sync-connector";
    QTest::newRow("sync-actions") << "maichat_send_text" << "sync-actions";
    QTest::newRow("session-delete-self") << "session_delete" << "management-self";
    QTest::newRow("session-delete-unknown") << "session_delete" << "management-unknown";
    QTest::newRow("session-workspace-current") << "session_set_workspace" << "management-current";
    QTest::newRow("sync-owner") << "maichat_send_text" << "sync";
    if (!qEnvironmentVariableIsEmpty("MAICHAT_CODEX_TEST_HELPER"))
        QTest::newRow("sync-owner-command") << "exec_command" << "sync";
    QTest::newRow("sync-owner-stop") << "maichat_send_text" << "sync-stop";
    QTest::newRow("deny-write") << "maichat_send_text" << "deny";
    for (const auto* name : {"session_status", "session_list", "session_history", "session_create"})
        QTest::newRow(name) << QString::fromLatin1(name) << "session";
    for (const auto* name : {"session_delete","session_send_input","session_set_workspace",
                             "maichat_remote_session_list", "maichat_remote_session_create",
                             "maichat_remote_session_delete", "maichat_remote_session_set_workspace",
                             "maichat_session_task_create", "maichat_session_task_list",
                             "maichat_session_task_update", "maichat_session_task_cancel", "maichat_session_attachment_open"})
        QTest::newRow(name) << QString::fromLatin1(name) << "management";
    QTest::newRow("rename-current") << "session_rename" << "rename";
    QTest::newRow("rename-reject-target") << "session_rename" << "rename-invalid";
    QTest::newRow("rename-full-access") << "session_rename" << "rename-full";
    QTest::newRow("parallel-reads") << "maichat_cloud_drive_list_media" << "parallel";
    QTest::newRow("reuse-id-after-stop") << "maichat_send_text" << "reuse-id";
    QTest::newRow("stop-before-approval") << "maichat_send_text" << "stop";
    QTest::newRow("reattach-pending-approval") << "maichat_send_text" << "reopen";
    QTest::newRow("revoke-account-before-approval") << "maichat_send_text" << "revoke";
    QTest::newRow("owner-change-before-approval") << "maichat_send_text" << "owner-change";
    QTest::newRow("stop-inflight-host-io") << "maichat_cloud_drive_list_media" << "stop-running";
    QTest::newRow("large-read-output-is-explicitly-truncated") << "maichat_get_messages" << "large-output";
}

void DesktopCodexHostToolsTest::originalDynamicCallThroughSharedTools() {
    QFETCH(QString, tool);
    QFETCH(QString, mode);
    if (mode == "sync-connector-wss") return sharedConnectorOverWss();
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires the actual owned candidate native library");
    const bool nativeCommand = tool == "exec_command";
    Fixture fixture(nativeCommand);
    QVERIFY(fixture.home.isValid() && fixture.workspace.isValid() && fixture.database.isValid());
    QTRY_VERIFY(fixture.app->localMetadataReady());
    fixture.holdCloud.store(mode == "stop-running");
    fixture.parallelRead = mode == "parallel";
    if (mode == "large-output") fixture.fake->emitIncomingText("owned-peer", QString(60000, QLatin1Char('x')));
    const auto messages = fixture.app->chatState().messagesWith("owned-peer");
    QVERIFY(!messages.isEmpty());
    QJsonObject args;
    QString expected = "owned-peer";
    if (tool == "maichat_get_current_account") expected = "owned-account";
    if (tool == "maichat_get_unread_summary") expected = "total_unread";
    if (tool == "maichat_get_messages") {
        args = {{"peer_id", "owned-peer"}, {"limit", 1}};
        expected = "owned-incoming";
    }
    if (tool == "maichat_search_messages") {
        args = {{"query", "owned-incoming"}, {"limit", 1}};
        expected = "owned-incoming";
    }
    if (tool == "maichat_send_text") {
        args = {{"peer_id", "owned-peer"}, {"text", "owned-outgoing"}};
        expected = "queued";
    }
    if (tool == "maichat_send_media") {
        args = {{"peer_id", "owned-peer"}, {"file_path", fixture.workspace.filePath("owned.txt")}, {"type", "file"}};
        expected = "queued";
    }
    if (tool == "maichat_reply_message") {
        args = {{"peer_id", "owned-peer"}, {"message_id", messages.front().id}, {"text", "owned-reply"}};
        expected = "queued";
    }
    if (tool.startsWith("maichat_cloud_drive_")) expected = "owned-cloud";
    if (tool == "maichat_cloud_drive_search_media") args = {{"query", "owned"}};
    if (tool == "maichat_cloud_drive_download_media")
        args = {{"media_id", "00000000-0000-4000-8000-000000000001"}, {"output_path", "downloaded.txt"}};
    if (tool == "maichat_cloud_drive_upload_media") args = {{"file_path", "owned.png"}};
    if (tool == "session_status") expected = "running";
    if (tool == "session_history") expected = "perform the owned tool";
    if (tool == "session_list") expected = "current_session_id";
    if (tool == "session_create") {
        args = {{"title", "Owned new thread"}};
        expected = "session_id";
    }
    const bool management = mode.startsWith("management");
    const bool connector = tool == "maichat_codex_connector_create";
    QTemporaryDir project;
    if (connector) {
        QVERIFY(project.isValid());
        args = {{"workspace_path", project.path()}};
        expected = "hcx_";
        if (mode == "connector-missing-directory") {
            args["workspace_path"] = project.filePath("not-created");
            expected = "绝对路径";
        } else if (mode == "connector-reject-device") {
            args["device_slot"] = "windows";
            expected = "requires only";
        } else if (mode == "connector-disconnected") {
            expected = "请先在这台电脑上连接 Codex";
        }
    }
    QTemporaryDir nextWorkspace;
    if (tool == "session_delete")
        expected = mode == "management-self" ? "Cannot delete this conversation"
                 : mode == "management-unknown" ? "Choose a local root" : "deleted";
    if (tool == "session_set_workspace") {
        args = {{"workspace_path",nextWorkspace.path()}};
        expected = mode == "management-current" ? "pending end of current turn" : "workspace_path";
    }
    if (tool == "session_send_input") {
        args = {{"text","Owned input from the first thread"},{"request_id","owned-unique"}};
        expected = "user_message_id";
    }
    const auto remoteId = QStringLiteral("01234567-1234-4567-89ab-000000000001");
    if (tool.startsWith("maichat_remote_session_")) {
        expected = remoteId;
        if (tool != "maichat_remote_session_list") args.insert("device_slot", "windows");
        if (tool == "maichat_remote_session_delete" || tool == "maichat_remote_session_set_workspace")
            args.insert("session_id", remoteId);
        if (tool == "maichat_remote_session_set_workspace") args.insert("workspace_path", "D:/Owned");
    }
    if (tool == "maichat_session_attachment_open") {
        args = {{"attachment_id","00000000-0000-4000-8000-000000000001"}};
        expected = "owned-cloud";
    }
    if (tool == "maichat_session_task_list") expected = "tasks";
    if (tool == "maichat_session_task_cancel") expected = "canceled";
    if (tool == "maichat_session_task_update") expected = "Updated task";
    if (tool == "maichat_session_task_create") {
        args = {{"title","Owned future task"},{"instruction","Owned scheduled content"},
                {"execute_at",QDateTime::currentDateTimeUtc().addSecs(3600).toString(Qt::ISODate)}};
        expected = "task_id";
    }
    const auto newTitle = QStringLiteral("Owned test conversation");
    if (tool == "session_rename") {
        args = {{"title", newTitle}};
        expected = newTitle;
        if (mode == "rename-invalid") {
            args.insert("session_id", "different-owner");
            expected = "title";
        }
    }
    if (mode == "large-output") expected = "output_truncated";
    if (mode == "deny") expected = "denied";
    if (nativeCommand) {
        // A native command has timing and exit metadata, unlike a host call.
        // Only print a fixed marker after the same one-time approval.
#ifdef Q_OS_WIN
        const QString command = "Write-Output 'owned-command-result'";
#else
        const QString command = "printf 'owned-command-result'";
#endif
        args = {{"cmd", command}, {"login", false}, {"sandbox_permissions", "require_escalated"},
                {"justification", "Owned tool detail test"}, {"max_output_tokens", 64}};
        expected = "owned-command-result";
    }
    if (mode == "revoke" || mode == "owner-change") expected = "unavailable";
    // Compare the actual Responses request with the MaiAgent registry, not
    // just the names reported by the Codex host before serialization.
    MaiToolRegistry selfRegistry;
    fixture.tools->addProxies(selfRegistry);
    QHash<QString, QJsonObject> declarations;
    for (const auto& name : MaiSharedToolService::accountToolNames()) {
        auto* entry = selfRegistry.findForModel(name, "owned-host-model");
        QVERIFY(entry);
        const auto spec = entry->specForModel("owned-host-model");
        const auto schema = QJsonDocument::fromJson(QByteArray::fromStdString(spec.parametersJson));
        QVERIFY(schema.isObject());
        declarations.insert(QString::fromStdString(name),
                            {{"type", "function"}, {"name", QString::fromStdString(name)},
                             {"description", QString::fromStdString(spec.description)}, {"parameters", schema.object()}});
    }
    std::atomic<int> requests{0};
    std::atomic<bool> correct{true}, sawResult{false}, sawQuote{false}, sawScheduled{false}, sawAttachment{false};
    httplib::Server server;
    server.Post("/v1/responses", [&](const httplib::Request& request, httplib::Response& response) {
        const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(request.body)).object();
        if (request.get_header_value("Authorization") != "Bearer owned-host-key") correct.store(false);
        QSet<QString> hostNames;
        bool renameDeclared = false;
        QSet<QString> sessionFunctions;
        for (const auto& entry : body.value("tools").toArray()) {
            const auto name = entry.toObject().value("name").toString();
            if (name == "session_rename") {
                const auto schema = entry.toObject().value("parameters").toObject();
                renameDeclared = entry.toObject().value("type") == "function" &&
                    schema.value("properties").toObject().keys() == QStringList{"title"} &&
                    schema.value("required").toArray() == QJsonArray{"title"} &&
                    !schema.value("additionalProperties").toBool(true);
            }
            if (name == "maichat_codex_connector_create") {
                const auto schema = entry.toObject()["parameters"].toObject();
                if (!connector || schema["properties"].toObject().keys() != QStringList{"workspace_path"} ||
                    schema["required"].toArray() != QJsonArray{"workspace_path"} ||
                    schema["additionalProperties"].toBool(true)) correct.store(false);
                continue;
            }
            if (name.startsWith("session_") || name.startsWith("maichat_session_") ||
                name.startsWith("maichat_remote_session_")) {
                sessionFunctions.insert(name);
                continue;
            }
            if (!name.startsWith("maichat_")) continue;
            const auto fields = declarations.value(name);
            if (fields.isEmpty() || hostNames.contains(name)) correct.store(false);
            for (auto it = fields.begin(); it != fields.end(); ++it) {
                if (!matchesSharedSchema(it.value(), entry.toObject().value(it.key()))) {
                    qWarning() << "Different shared declaration" << name << it.key();
                    correct.store(false);
                }
            }
            hostNames.insert(name);
        }
        if (sessionFunctions.contains("maichat_session_im_binding")) correct.store(false);
        if (management && (!sessionFunctions.contains(tool) || sessionFunctions.size() != 17))
            correct.store(false);
        if (!renameDeclared || hostNames.size() != 14 || hostNames.contains("maichat_broadcast_text")) correct.store(false);
        const int index = requests.fetch_add(1);
        if (mode == "sync-actions") {
            if (request.body.find(".maichat/session-attachments/") != std::string::npos) sawAttachment.store(true);
            if (request.body.find("> perform the owned tool") != std::string::npos) sawQuote.store(true);
            if (request.body.find("owned timed execution") != std::string::npos) sawScheduled.store(true);
        }
        const bool repeat = mode == "reuse-id" && index == 1;
        if ((index == 0 && mode != "sync-actions") || (mode == "phone-ui" && index == 2) || repeat) {
            const QJsonObject item{
                {"type", "function_call"},
                {"id", index == 0 ? "owned-host-item" : "owned-second-item"},
                {"call_id", (index == 0 || repeat) ? "owned-host-call" : "owned-second-call"},
                {"name", tool},
                {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}};
            QJsonArray events{QJsonObject{{"type", "response.created"}, {"response", QJsonObject{{"id", "owned-response"}}}},
                              QJsonObject{{"type", "response.output_item.done"}, {"item", item}}};
            if (mode == "parallel") {
                auto second = item;
                second.insert("id", "folder-item");
                second.insert("call_id", "folder-call");
                second.insert("name", "maichat_cloud_drive_list_folders");
                events.append(QJsonObject{{"type", "response.output_item.done"}, {"item", second}});
            }
            events.append(QJsonObject{{"type", "response.completed"}, {"response", QJsonObject{{"id", "owned-response"}}}});
            response.set_content(sse(events).toStdString(), "text/event-stream");
            return;
        }
        bool receivedMain = false, receivedFolders = false;
        for (const auto& input : body.value("input").toArray()) {
            const auto item = input.toObject();
            if (item.value("type") == "function_call_output") {
                const auto output = item.value("output");
                const auto bytes = output.isString() ? output.toString().toUtf8()
                                                     : QJsonDocument(output.toArray()).toJson(QJsonDocument::Compact);
                if (item.value("call_id") == "owned-host-call") receivedMain = bytes.contains(expected.toUtf8());
                if (item.value("call_id") == "folder-call") receivedFolders = bytes.contains("owned-folders");
            }
        }
        if (receivedMain && (mode != "parallel" || receivedFolders)) sawResult.store(true);
        const QJsonObject item{
            {"id", "owned-host-answer"},
            {"type", "message"},
            {"role", "assistant"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", "owned-host-finished"}}}}};
        const QJsonObject finalResponse{{"id", "owned-final"}};
        QJsonArray events{QJsonObject{{"type", "response.created"}, {"response", finalResponse}}};
        if (nativeCommand) {
            // Push the original command beyond the first 50-item store page.
            // Every later item is distinct, with no additional tool calls.
            for (int index = 0; index < 51; ++index) {
                auto progress = item;
                const auto name = QString("owned-progress-%1").arg(index);
                progress["id"] = name;
                progress["phase"] = "commentary";
                progress["content"] = QJsonArray{QJsonObject{{"type", "output_text"}, {"text", name}}};
                events.append(QJsonObject{{"type", "response.output_item.done"}, {"item", progress}});
            }
        }
        events.append(QJsonObject{{"type", "response.output_item.done"}, {"item", item}});
        events.append(QJsonObject{{"type", "response.completed"}, {"response", finalResponse}});
        response.set_content(sse(events).toStdString(), "text/event-stream");
    });
    const auto port = server.bind_to_any_port("127.0.0.1");
    QVERIFY(port > 0);
    std::thread serving([&] { server.listen_after_bind(); });
    const auto serverCleanup = qScopeGuard([&] {
        server.stop();
        serving.join();
    });
    std::atomic<bool> sameOwner{true};
    DesktopCodexBackend::Configuration config;
    config.hostToolsOwnerValid = [&] { return sameOwner.load(); };
    config.libraryPath = library;
    config.account = "owned-owner";
    config.cloudAccountId = "owned-account";
    config.sharedTools = fixture.tools;
    config.credentials = std::make_shared<MaiCodexCredentialBridge>(
        12, [] { return "owned-host-key"; }, [](bool, const std::atomic<bool>& cancel) { return !cancel.load(); });
    config.options = {{"storage_directory", fixture.home.path()},
                      {"workspace", fixture.workspace.path()},
                      {"account_generation", 12},
                      {"model", QJsonObject{{"id", "owned-host-model"},
                                            {"wire_api", "responses"},
                                            {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)}}}};
    if (nativeCommand) config.options.insert("helper_executable", qEnvironmentVariable("MAICHAT_CODEX_TEST_HELPER"));
    DesktopSessionSyncCoordinator* connectorSync = nullptr;
    if (connector) config.createConnector = [&](const QString& path, auto done) {
        connectorSync->createLocalConnector(path, std::move(done));
    };
    if (management) config.sessionTools = std::make_shared<MaiToolRegistry>();
    auto backend = std::make_unique<DesktopCodexBackend>(config);
    const auto cleanup = qScopeGuard([&] {
        backend.reset();
        QElapsedTimer timer;
        timer.start();
        while (DesktopCodexRuntime::pendingShutdownCount() && timer.elapsed() < 15000) QTest::qWait(10);
        if (DesktopCodexRuntime::pendingShutdownCount()) {
            fixture.home.setAutoRemove(false);
            fixture.workspace.setAutoRemove(false);
        }
    });
    int localDeletions = 0;
    QSet<QString> visibleRooms;
    // MSVC cannot capture localSync in its own initializer. Bind the
    // loopback receiver after construction, before starting the coordinator.
    DesktopSessionSyncCoordinator* receiver = nullptr;
    DesktopSessionSyncCoordinator localSync(
        [&](const QString& path, const QString&, const QJsonObject& body, DesktopSessionSyncCoordinator::Completion done) {
            if (connector && path == "session-sync/presence") {
                visibleRooms.clear();
                for (const auto& entry : body["sessions"].toArray())
                    visibleRooms.insert(entry.toObject()["id"].toString());
            }
            if (path == "session-sync/room-delete") ++localDeletions;
            if (path == "session-sync/send" && body.value("kind") == "command") {
                const auto command = body.value("client_message_id").toString();
                const auto action = body.value("payload").toObject().value("action").toString();
                QCOMPARE(action, tool.mid(QString("maichat_remote_").size()));
                QCOMPARE(body.value("to_login_session_id").toString(), QString("owned-desktop-login"));
                QTimer::singleShot(0, receiver, [receiver, command, remoteId] {
                    receiver->acceptInbox({QJsonObject{{"id",7},{"kind","event"},{"session_id","session_lifecycle"},
                        {"from_slot","windows"},{"from_login_session_id","owned-desktop-login"},
                        {"payload",QJsonObject{{"type","command_result"},{"command_id",command},
                            {"result",QJsonObject{{"ok",true},{"session_id",remoteId}}}}}}});
                });
            }
            done({{"login_session_id","owned-login"}}, {});
        }, [] { return nullptr; }, nullptr, "owned-device", "Owned desktop");
    receiver = &localSync;
    HostCodexConnection external("owned-account");
    QString newRoom;
    int starts = 0;
    if (connector) {
        connectorSync = &localSync;
        localSync.setConversationOwner({"owned-account", "owned-owner"}, [&] { return sameOwner.load(); });
        localSync.setCodexBackend(backend.get());
        localSync.start();
        localSync.connectionReady();
        if (mode != "connector-disconnected") {
            auto exe = qEnvironmentVariable("MAICHAT_CONNECTOR_TEST_FIXTURE");
            if (exe.isEmpty()) exe = QCoreApplication::applicationDirPath() + "/host_codex_connector_test"
#ifdef Q_OS_WIN
                ".exe"
#endif
                ;
            QSignalSpy catalog(&external, &HostCodexConnection::catalogPage);
            external.connectHost(exe, false);
            QTRY_VERIFY(!catalog.empty());
            localSync.setConnectorCreateHandler([&](const QString& backend, const QString& path, bool remote, auto current, auto done) {
                QVERIFY(!remote && current());
                QCOMPARE(backend, "host-codex");
                ++starts;
                QCOMPARE(path, project.path());
                external.createThread(path, [&, done = std::move(done)](const QString& native) {
                    newRoom = localSync.shareConversation(external.session(native), "From agent");
                    done(newRoom);
                });
            });
        }
    }
    if (management) {
        registerDesktopRemoteSessionTools(*config.sessionTools, backend.get(), [&] { return &localSync; });
        localSync.setCodexBackend(backend.get());
        localSync.start();
        localSync.connectionReady();
    }
    QSignalSpy sessions(backend.get(), &DesktopCodexBackend::sessionReady);
    backend->start();
    QTRY_VERIFY_WITH_TIMEOUT(backend->isReady(), 15000);
    if (mode == "phone-ui") {
        // Optional paired simulator case. The loopback account fixture owns
        // both peers and passes its ephemeral Mac credential over stdin.
        QFile input;
        QVERIFY(input.open(stdin, QIODevice::ReadOnly));
        const auto fixtureConfig = QJsonDocument::fromJson(input.readLine()).object();
        const auto ca = QByteArray::fromBase64(fixtureConfig.value("ca").toString().toLatin1());
        const auto token = fixtureConfig.value("token").toString();
        QVERIFY(!token.isEmpty() && !ca.isEmpty());
        DesktopSessionSyncChannel channel(QUrl("wss://127.0.0.1:18191/v1/session-sync/ws"),
                                          [token] { return token; }, nullptr, ca);
        DesktopSessionSyncCoordinator sync(
            [&](const auto& path, const auto& method, const auto& body, auto completion) {
                channel.request(path, method, body, std::move(completion));
            }, [] { return nullptr; }, nullptr, "localmacfixture", "测试 Mac");
        bool changedWorkspace = false;
        connect(backend.get(), &DesktopCodexBackend::syncEvent, &sync,
                [&](const QString&, const QString& kind, const QString&, const auto&, const QString& detail) {
                    if (kind == "session_settings" && detail == "/private/tmp") changedWorkspace = true;
                });
        sync.setCodexBackend(backend.get());
        channel.setConnectedHandler([&] { sync.connectionReady(); });
        channel.setDisconnectedHandler([&] { sync.connectionLost(); });
        channel.setInboxHandler([&](const QJsonArray& inbox) { sync.acceptInbox(inbox); });
        sync.start();
        channel.start();
        QTRY_VERIFY_WITH_TIMEOUT(!sync.localRoom("test").login.isEmpty(), 10000);
        qInfo() << "Owned desktop online";
        QElapsedTimer timeout;
        timeout.start();
        while (!sawResult.load() && timeout.elapsed() < 180000) QTest::qWait(50);
        QVERIFY(sawResult.load());
        QTRY_COMPARE_WITH_TIMEOUT(requests.load(), 3, 30000);
        // The paired UI changes the title and working directory, then
        // explicitly deletes the disposable thread through its drawer.
        QTRY_VERIFY_WITH_TIMEOUT(backend->sessions().empty(), 60000);
        QTest::qWait(2000);
        QVERIFY(changedWorkspace);
        QVERIFY(!fixture.fake->lastText().isEmpty());
        QCOMPARE(requests.load(), 3);  // Stopped before the second protected call.
        QVERIFY(sessions.isEmpty());
        return;
    }
    if (mode.startsWith("sync")) {
        // The mobile protocol goes through the ordinary coordinator; only
        // account transport, local model and the recipient are owned fixtures.
        QHash<QString, QJsonObject> results, rooms, messages;
        // The viewer persists delivered messages independently of the owner.
        // Count network rows separately so a replay cannot pass as local history.
        const auto viewerPath = fixture.database.filePath("viewer.sqlite").toStdString();
        int sentRows = 0;
        QHash<QString, QString> listed;
        QString friendTarget;
        QJsonObject friendResponse;
        DesktopSessionSyncCoordinator::Completion firstDirectory;
        bool holdDirectory = true;
        int deleted = 0;
        DesktopSessionSyncCoordinator sync(
            [&](const QString& path, const QByteArray&, const QJsonObject& body,
                DesktopSessionSyncCoordinator::Completion completion) {
                if (path == "session-sync/friend-session") {
                    if (body["action"] == "claim") return completion({{"session_id",friendTarget},{"operation",QJsonObject{{"action","get_session"}}}}, {});
                    if (body["action"] == "receipt") friendResponse = body;
                    return completion({}, {});
                }
                if (path == "session-sync/presence") {
                    listed.clear();
                    for (const auto& row : body.value("sessions").toArray()) {
                        const auto item = row.toObject();
                        listed.insert(item["id"].toString(), item["title"].toString());
                    }
                    if (holdDirectory && !listed.isEmpty()) {
                        holdDirectory = false;
                        firstDirectory = std::move(completion);
                        return;
                    }
                    return completion({{"login_session_id", "owned-login"},{"friend_wss",true}}, {});
                }
                if (path == "session-sync/room-delete") ++deleted;
                if (path == "session-sync/send") {
                    auto packet = body.value("payload").toObject();
                    if (packet.contains("data_base64"))
                        packet = QJsonDocument::fromJson(QByteArray::fromBase64(packet.value("data_base64")
                            .toString().toLatin1())).object();
                    results.insert(packet.value("command_id").toString(), packet.value("result").toObject());
                }
                if (path == "session-sync/publish") {
                    const auto thread = body.value("session_id").toString();
                    QVERIFY(listed.contains(thread));
                    rooms.insert(thread, body);
                    if (mode == "sync" && !body.value("messages").toArray().isEmpty()) {
                        auto page = nlohmann::json::parse(QJsonDocument(body).toJson(QJsonDocument::Compact).toStdString());
                        QVERIFY(MaiSessionTimeline(viewerPath).apply(thread.toStdString(), page));
                        sentRows += body.value("messages").toArray().size();
                    }
                    for (const auto& row : body.value("messages").toArray())
                        messages.insert(row.toObject().value("id").toString(), row.toObject());
                }
                completion({}, {});
            }, [] { return nullptr; }, nullptr, "owned-device", "Owned desktop");
        int serial = 0;
        const auto issue = [&](const QString& thread, QJsonObject payload) {
            const auto id = QString("command-%1").arg(++serial);
            sync.acceptInbox({QJsonObject{{"kind", "command"}, {"session_id", thread}, {"id", serial},
                {"client_message_id", id}, {"from_slot", "ios_phone"}, {"from_login_session_id", "phone"},
                {"payload", payload}}});
            return id;
        };
        const auto start = [&] { return issue("session_lifecycle", {{"action", "session_create"}}); };
        sync.setConversationOwner({backend->cloudAccountId(), backend->account()},[&]{return sameOwner.load();});
        sync.setCodexBackend(backend.get());
        sync.start();
        sync.connectionReady();
        QTRY_COMPARE_WITH_TIMEOUT(sync.localRoom("test").login, QString("owned-login"), 5000);
        const auto creation = mode == "sync-actions"
            ? issue("session_lifecycle", {{"action", "session_create"}, {"workspace_path", fixture.workspace.path()}})
            : start();
        QTRY_VERIFY_WITH_TIMEOUT(bool(firstDirectory), 10000);
        QVERIFY2(!results.contains(creation), "create replied before the directory was committed");
        firstDirectory({{"login_session_id", "owned-login"},{"friend_wss",true}}, {});
        QTRY_VERIFY_WITH_TIMEOUT(results.value(creation).value("ok").toBool(), 10000);
        const QString id = results.value(creation).value("session_id").toString();
        QTRY_VERIFY(listed.contains(id));
        QVERIFY(sessions.isEmpty());
        if (mode == "sync-connector") {
            // Use a real connection and device mailbox with an owned external
            // CLI fixture. The embedded room must survive every presence update.
            auto exe = qEnvironmentVariable("MAICHAT_CONNECTOR_TEST_FIXTURE");
            if (exe.isEmpty()) exe = QCoreApplication::applicationDirPath() + "/host_codex_connector_test"
#ifdef Q_OS_WIN
                ".exe"
#endif
                ;
            QVERIFY(QFileInfo::exists(exe));
            qputenv("MAICHAT_HOST_LIVE_SHELL_SAMPLE", "1");
            HostCodexConnection host("owned-account");
            QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
            host.connectHost(exe,false);
            qunsetenv("MAICHAT_HOST_LIVE_SHELL_SAMPLE");
            QTRY_VERIFY(!catalog.empty());
            host.selectThread("host-thread");
            QTRY_VERIFY(host.session("host-thread"));
            const auto session = host.session("host-thread");
            auto local = session->port(MaiConversationSession::Access::Local);
            MaiConversationBinding binding;
            const auto scope = binding.activate(session->identity());
            int visibleInputs = 0, approvals = 0, receipts = 0, completed = 0, localPages = 0;
            local->open(scope, [&](const MaiConversationEvent& event) {
                if (auto* m = std::get_if<MaiConversationMessage>(&event.body))
                    visibleInputs += m->role == MaiConversationRole::User;
                approvals += std::holds_alternative<MaiConversationApproval>(event.body);
                receipts += std::holds_alternative<MaiConversationInputReceipt>(event.body);
                completed += std::holds_alternative<MaiConversationTurnOutcome>(event.body);
                localPages += std::holds_alternative<MaiConversationHistoryResult>(event.body);
            });
            QCOMPARE(listed.size(), 1);
            sync.setConversationOwner({"other-account", "owned-owner"}, [] { return true; });
            QVERIFY(sync.shareConversation(session, "other").isEmpty());
            sync.setConversationOwner({"owned-account", "owned-owner"}, [&] { return sameOwner.load(); });
            const auto shared = sync.shareConversation(session, "whq-u3player-trial");
            QVERIFY(shared.startsWith("hcx_") && shared != "host-thread");
            QVERIFY(!host.releaseIdleThread("host-thread"));
            QTRY_VERIFY(listed.contains(shared) && listed.contains(id));
            QCOMPARE(listed.size(), 2);
            // Check the directory sent to remote devices, including updates to the same room.
            QCOMPARE(listed.value(shared), QStringLiteral("Codex · whq-u3player-trial"));
            const auto renamed = QStringLiteral("whq-u3player_pcwebtest") + QChar(0x01) + QChar(0x80);
            QCOMPARE(sync.shareConversation(session, renamed), shared);
            QTRY_COMPARE(listed.value(shared), QStringLiteral("Codex · whq-u3player_pcwebtest"));
            // Feed the published title back through the viewer's prefix removal and list model.
            HostCodexPage viewer("owned-viewer");
            const QJsonObject device{{"device_slot", "windows"}, {"device_id", "pc"}, {"online", true}};
            auto row = device;
            row["id"] = shared;
            row["title"] = listed.value(shared);
            viewer.setRemoteDevices({device});
            viewer.setRemoteSessions({row});
            const auto* entries = viewer.findChild<QListWidget*>("agentSessionEntries");
            QVERIFY(entries);
            QCOMPARE(entries->findItems("whq-u3player_pcwebtest", Qt::MatchExactly).size(), 1);
            QTRY_VERIFY(rooms.contains(shared));
            QVERIFY(messages.isEmpty());
            QCOMPARE(localPages, 0);
            const QJsonObject prompt{{"action", "prompt"}, {"requestId", "trusted-input"}, {"text", "remote text"}};
            auto offline = issue(shared, prompt);
            QTRY_VERIFY(results.contains(offline));
            QVERIFY(!results[offline]["ok"].toBool());
            sync.acceptDevices({QJsonObject{{"device_slot", "ios_phone"},
                                            {"login_session_id", "phone"},
                                            {"device_id", "owned-mobile"},
                                            {"online", true}}});
            // The creator and external connector have independent mode state.
            for (const auto& value : {QString("plan"), QString(), QString("default")}) {
                const auto ticket = QString("command-%1").arg(serial + 1);
                const auto command = issue(id, {{"action","agent_command"},{"requestId",ticket},
                                                {"name","mode"},{"argument",value}});
                QTRY_VERIFY(results.contains(command));
                QVERIFY2(results[command]["ok"].toBool(), qPrintable(results[command]["error"].toString()));
                QCOMPARE(results[command]["mode"].toString(), value.isEmpty() ? QString("plan") : value);
            }
            // Exercise the same-account settings route without issuing a model prompt.
            sync.setConnectorCreateHandler({}, [&host](QString thread, QString name, QString argument, auto reply) {
                host.source(thread)->runCommand(name, argument, std::move(reply), HostCodexSource::Audience::Owner);
            });
            const auto setting = [&](QString name, QString argument) {
                const auto ticket = QString("command-%1").arg(serial + 1);
                return issue(shared, {{"action","connector_command"},{"requestId",ticket},
                                      {"name",name},{"argument",argument}});
            };
            auto settingsTicket = issue(shared, {{"action","get_session"}});
            QTRY_VERIFY(results.contains(settingsTicket));
            const auto choices = results[settingsTicket]["models"].toArray();
            QVERIFY(!choices.isEmpty());
            const auto selected = choices.first().toObject()["id"].toString();
            const auto argument = QString::fromUtf8(QJsonDocument(QJsonObject{{"model",selected}}).toJson(QJsonDocument::Compact));
            settingsTicket = setting("select_model", argument);
            QTRY_VERIFY(results.contains(settingsTicket));
            QVERIFY2(results[settingsTicket]["ok"].toBool(), qPrintable(results[settingsTicket]["error"].toString()));
            QCOMPARE(results[settingsTicket]["model"].toString(), selected);
            settingsTicket = setting("mode", "plan");
            QTRY_VERIFY(results.contains(settingsTicket));
            QCOMPARE(results[settingsTicket]["mode"].toString(), QString("plan"));
            settingsTicket = setting("mode", "default");
            QTRY_VERIFY(results.contains(settingsTicket));
            QCOMPARE(results[settingsTicket]["mode"].toString(), QString("default"));
            QCOMPARE(visibleInputs, 0);
            const auto first = issue(shared, prompt);
            QTRY_VERIFY_WITH_TIMEOUT(results.contains(first), 5000);
            QVERIFY(results[first]["ok"].toBool());
            QTRY_COMPARE(approvals, 1);
            QCOMPARE(visibleInputs, 1);
            QCOMPARE(receipts, 0);
            QTRY_VERIFY(messages.contains(results[first]["user_message_id"].toString()));
            // The phone gets a compact label, then reads each field using
            // only the opaque IDs from its published row.
            const auto completedShell = [&]() -> QJsonObject {
                for (const auto& row : std::as_const(messages)) {
                    const auto part = row["parts"].toArray().at(0).toObject();
                    if (row["sessionId"] == shared && part["tool"] == "commandExecution" &&
                        part["state"] == "completed") return row;
                }
                return {};
            };
            QTRY_VERIFY(!completedShell().isEmpty());
            const auto shell = completedShell();
            const auto part = shell["parts"].toArray().at(0).toObject();
            QVERIFY(part["detailsAvailable"].toBool());
            QVERIFY(part["text"].toString().contains("git branch --show-current"));
            QVERIFY(!QJsonDocument(shell).toJson().contains("/work/project"));
            QJsonObject query{{"action", "get_tool_detail"}, {"requestId", "phone-detail"},
                              {"messageId", shell["id"]}, {"partId", part["id"]},
                              {"field", "input"}, {"offset", 0}, {"limit", 4096}};
            QJsonObject pages;
            for (const auto* field : {"input", "output", "error"}) {
                query["field"] = field;
                const auto ticket = issue(shared, query);
                QTRY_VERIFY(results.contains(ticket));
                const auto page = results[ticket];
                QVERIFY2(page["ok"].toBool(), qPrintable(page["error"].toString()));
                QCOMPARE(page["sessionId"], shared);
                QCOMPARE(page["messageId"], shell["id"]);
                QCOMPARE(page["partId"], part["id"]);
                QCOMPARE(page["field"].toString(), QString(field));
                QCOMPARE(page["detailRevision"].toString().size(), 64);
                query["detailRevision"] = page["detailRevision"];
                pages.insert(field, page);
            }
            const auto args = QJsonDocument::fromJson(pages["input"].toObject()["text"].toString().toUtf8()).object();
            QCOMPARE(args["cmd"].toString(), QString("git rev-parse --show-toplevel\ngit branch --show-current"));
            QCOMPARE(args["workdir"].toString(), QString("/work/project"));
            QCOMPARE(pages["output"].toObject()["text"].toString(), QString("/work/project\nmain\n"));
            QCOMPARE(pages["error"].toObject()["text"].toString(), QString());
            const auto sample = qEnvironmentVariable("MAICHAT_CONNECTOR_DETAIL_SAMPLE");
            if (!sample.isEmpty()) {
                QFile file(sample);
                QVERIFY(file.open(QIODevice::WriteOnly));
                file.write(QJsonDocument(QJsonObject{{"message",shell},{"pages",pages}}).toJson());
            }
            query["field"] = "output";
            query["limit"] = 5;
            query["offset"] = 6;
            const auto chunk = issue(shared, query);
            QTRY_VERIFY(results.contains(chunk));
            QCOMPARE(results[chunk]["text"].toString(), QString("proje"));
            QCOMPARE(results[chunk]["nextOffset"].toInt(), 11);
            query["detailRevision"] = QString(64, '0');
            const auto staleDetail = issue(shared, query);
            QTRY_COMPARE(results[staleDetail]["errorCode"].toString(), QString("busy"));
            query["partId"] = "other";
            const auto wrong = issue(shared, query);
            QTRY_VERIFY(results.contains(wrong));
            QVERIFY(!results[wrong]["ok"].toBool());
            sync.connectionLost();
            sync.connectionReady();
            sync.acceptDevices({QJsonObject{{"device_slot", "ios_phone"},
                                            {"login_session_id", "phone"},
                                            {"device_id", "owned-mobile"},
                                            {"online", true}}});
            QTRY_VERIFY(listed.contains(shared) && listed.contains(id));
            const auto duplicate = issue(shared, prompt);
            QTRY_COMPARE(results.value(duplicate), results.value(first));
            // A retry through a different port reuses the original input
            // receipt, even if transport-specific delivery IDs differ.
            local->dispatch({scope, "trusted-input", MaiConversationSend{"remote text"}});
            QTRY_COMPARE(receipts, 1);
            QCOMPARE(visibleInputs, 1);
            auto changed = prompt;
            changed["text"] = "changed";
            const auto conflict = issue(shared, changed);
            QTRY_VERIFY(results.contains(conflict));
            QVERIFY(!results[conflict]["ok"].toBool());
            QTRY_VERIFY(!rooms[shared]["permissions"].toArray().empty());
            const auto ticket = rooms[shared]["permissions"].toArray()[0].toObject()["id"].toString();
            const auto stale = issue(shared, {{"action", "stop"}, {"turnId", "wrong-turn"}});
            QTRY_VERIFY(results.contains(stale));
            QVERIFY(!results[stale]["ok"].toBool());
            const auto allow = issue(shared, {{"action", "permission"}, {"decision", "approved"}, {"id", ticket}});
            QTRY_VERIFY(results[allow]["ok"].toBool());
            QTRY_COMPARE(completed, 1);
            const auto replay = issue(shared, {{"action", "permission"}, {"decision", "approved"}, {"id", ticket}});
            QTRY_VERIFY(results.contains(replay));
            QVERIFY(!results[replay]["ok"].toBool());
            QTRY_VERIFY(!rooms[shared]["busy"].toBool() && rooms[shared]["permissions"].toArray().isEmpty());
            const auto forbidden =
                issue("session_lifecycle", {{"action", "session_delete"}, {"target_session_id", shared}});
            QTRY_VERIFY(results.contains(forbidden));
            QVERIFY(!results[forbidden]["ok"].toBool());
            sync.unshareConversation(shared);
            QTRY_VERIFY(!listed.contains(shared) && listed.contains(id));
            QCOMPARE(deleted, 1);
            QVERIFY(!session->hasRemotePorts());
            const auto revoked = issue(shared, prompt);
            QTRY_VERIFY(results.contains(revoked));
            QVERIFY(!results[revoked]["ok"].toBool());
            const auto nextRoom = sync.shareConversation(session, "Project");
            QVERIFY(!nextRoom.isEmpty() && nextRoom != shared);
            // Renaming and re-sharing preserves only the history part.
            QVERIFY(shared.startsWith("hcx_v2_") && shared.size() == 72);
            QCOMPARE(nextRoom.left(40), shared.left(40));
            QVERIFY(nextRoom.mid(40) != shared.mid(40));
            const auto expired = issue(shared, prompt);
            QTRY_VERIFY(results.contains(expired));
            QVERIFY(!results[expired]["ok"].toBool());
            sync.unshareConversation(nextRoom);
            QVERIFY(local->capabilities().send);
            QCOMPARE(requests.load(), 0);
            host.disconnectHost();
            return;
        }
        const auto model = issue(id, {{"action", "get_session"}});
        QTRY_COMPARE(results.value(model).value("model").toString(), QString("owned-host-model"));
        const QJsonObject prompt{{"action", "prompt"}, {"requestId", "owned-phone-input"},
                                 {"text", "perform the owned tool"}, {"quoteMessageId", ""}};
        const auto send = issue(id, prompt);
        if (mode == "sync-actions") {
            QTRY_VERIFY_WITH_TIMEOUT(results.value(send).value("ok").toBool() && !rooms.value(id).value("busy").toBool(), 10000);
            const auto original = results.value(send).value("user_message_id").toString();
            QTRY_VERIFY(messages.contains(original));
            const auto rename = issue(id, {{"action", "rename"}, {"title", "Renamed test root"}});
            QTRY_VERIFY(results.value(rename).value("ok").toBool());
            QTRY_VERIFY(!backend->sessions().empty() && backend->sessions().front().title == "Renamed test root");
            // Resolve through the same WSS inbox as the connector.
            friendTarget = id;
            const auto ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
            const auto room = QString(64,'d');
            sync.acceptInbox({QJsonObject{{"kind","friend_command"},{"from_slot","friend"},{"id",101},
                {"from_login_session_id",ticket},{"session_id",room},
                {"payload",QJsonObject{{"ticket",ticket},{"room",room},{"peer_im_id","visitor"}}}}});
            QVERIFY(friendResponse.isEmpty());
            QTemporaryDir next;
            QVERIFY(next.isValid());
            const auto directory = issue("session_lifecycle", {{"action", "session_set_workspace"},
                {"target_session_id", id}, {"workspace_path", next.path()}});
            QTRY_VERIFY(results.value(directory).value("ok").toBool());
            QCOMPARE(QFileInfo(results.value(directory).value("workspace_path").toString()).canonicalFilePath(),
                     QFileInfo(next.path()).canonicalFilePath());
            const auto wrong = issue(id, {{"action", "prompt"}, {"text", "not sent"}, {"requestId", "badpath"},
                {"attachments", QJsonArray{QJsonObject{{"path", "untrusted"}}}}});
            QVERIFY(results.contains(wrong) && !results.value(wrong).value("ok").toBool());
            const auto missing = issue(id, {{"action", "prompt"}, {"text", "not sent"}, {"requestId", "badquote"},
                {"quoteMessageId", "not_this_thread"}});
            QTRY_VERIFY(results.contains(missing));
            QVERIFY(!results.value(missing).value("ok").toBool());
            QCOMPARE(requests.load(), 1);
            QJsonObject follow{{"action", "prompt"}, {"text", "repeat"}, {"requestId", "quote"},
                               {"quoteMessageId", original}};
            const auto endpoint = qEnvironmentVariable("MAICHAT_IMAGE_TEST_ENDPOINT");
            if (!endpoint.isEmpty()) {
                QVERIFY(endpoint.startsWith("https://localhost:"));
                QFile ca(qEnvironmentVariable("MAICHAT_IMAGE_TEST_CA"));
                QVERIFY(ca.open(QIODevice::ReadOnly));
                DesktopVideoCircleAccess access;
                access.authBaseUrl = endpoint + "/auth";
                access.mediaBaseUrl = endpoint;
                access.accountId = "owned-account";
                access.accountToken = "author-token";
                access.caPem = ca.readAll();
                access.proxyUrl = QStringLiteral("");
                access.signedUploadHostSuffix = "localhost";
                sync.setAttachmentAccessProvider([access] { return access; });
                const auto uploaded = DesktopSessionAttachments::upload(access, sync.localRoom(id),
                    fixture.workspace.filePath("owned.txt"));
                QVERIFY2(uploaded.ok(), qPrintable(uploaded.error));
                const auto attachment = uploaded.metadata.value("attachment_id").toString(
                    uploaded.metadata.value("video_id").toString());
                QVERIFY(!attachment.isEmpty());
                follow.insert("attachments", QJsonArray{QJsonObject{{"attachment_id", attachment}}});
            }
            const auto quote = issue(id, follow);
            QTRY_VERIFY(results.value(quote).value("ok").toBool());
            QTRY_VERIFY(sawQuote.load());
            const auto replyId = results.value(quote).value("user_message_id").toString();
            QTRY_VERIFY(messages.contains(replyId));
            const auto parts = messages.value(replyId).value("parts").toArray();
            QCOMPARE(parts.first().toObject().value("messageId").toString(), original);
            if (!endpoint.isEmpty()) {
                QVERIFY(sawAttachment.load());
                QVERIFY(!parts.last().toObject().value("attachment_id").toString().isEmpty());
                const QDir files(next.filePath(".maichat/session-attachments"));
                const auto names = files.entryList(QDir::Files);
                QCOMPARE(names.size(), 1);
                QFile saved(files.filePath(names.first()));
                QVERIFY(saved.open(QIODevice::ReadOnly));
                QCOMPARE(saved.readAll(), QByteArray("owned-file"));
                sync.setAttachmentAccessProvider({});
            }
            const auto create = issue(id, {{"action", "session_task_create"}, {"requestId", "create-task"},
                {"title", "Owned schedule"}, {"instruction", "owned timed execution"},
                {"execute_at_utc_ms", QDateTime::currentMSecsSinceEpoch() + 3600000}, {"repeat_interval_seconds", 60}});
            QTRY_VERIFY(results.value(create).value("ok").toBool());
            const auto task = results.value(create).value("task").toObject();
            const auto taskId = task.value("task_id").toString();
            QVERIFY(!taskId.isEmpty());
            const auto change = issue(id, {{"action", "session_task_update"}, {"requestId", "update-task"},
                {"task_id", taskId}, {"expected_revision", task.value("revision")},
                {"execute_at_utc_ms", QDateTime::currentMSecsSinceEpoch() + 1200}});
            QTRY_VERIFY(results.value(change).value("ok").toBool());
            sync.connectionLost();
            QTRY_VERIFY_WITH_TIMEOUT(sawScheduled.load(), 10000);
            sync.connectionReady();
            QTRY_VERIFY(!sync.localRoom(id).login.isEmpty());
            const auto check = [&] {
                const auto list = issue(id, {{"action", "session_task_list"}, {"requestId", QString("read-%1").arg(serial)}});
                for (int n = 0; n < 100 && !results.contains(list); ++n) QTest::qWait(10);
                const auto rows = results.value(list).value("tasks").toArray();
                return !rows.isEmpty() && rows.first().toObject().value("last_outcome").toString() == "completed";
            };
            QTRY_VERIFY_WITH_TIMEOUT(check(), 5000);
            const auto cancel = issue(id, {{"action", "session_task_cancel"}, {"requestId", "cancel-task"}, {"task_id", taskId}});
            QTRY_VERIFY(results.value(cancel).value("ok").toBool());
            const auto remove = issue("session_lifecycle", {{"action", "session_delete"}, {"target_session_id", id}});
            QTRY_VERIFY_WITH_TIMEOUT(results.value(remove).value("ok").toBool(), 10000);
            QTRY_VERIFY(!listed.contains(id));
            QCOMPARE(deleted, 1);
            QCOMPARE(requests.load(), 3);
            QVERIFY(QFileInfo(next.path()).isDir());
            return;
        }
        QTRY_VERIFY_WITH_TIMEOUT(!rooms.value(id).value("permissions").toArray().isEmpty() || requests.load() > 1, 15000);
        QVERIFY(!rooms.value(id).value("permissions").toArray().isEmpty());
        const auto turn = rooms.value(id).value("turnId").toString();
        QVERIFY(!turn.isEmpty());
        const auto permission = rooms.value(id).value("permissions").toArray().first().toObject().value("id").toString();
        QVERIFY(!permission.isEmpty());
        QTRY_VERIFY(results.value(send).value("ok").toBool());
        const auto canonical = results.value(send).value("user_message_id").toString();
        QTRY_VERIFY(messages.contains(canonical));
        QCOMPARE(messages.value(canonical).value("role").toString(), QString("user"));
        const auto duplicate = issue(id, prompt);
        QTRY_COMPARE(results.value(duplicate).value("user_message_id").toString(), canonical);
        QCOMPARE(requests.load(), 1);
        const auto late = issue(id, {{"action", "stop"}, {"turnId", "obsolete"}});
        QTRY_VERIFY(results.contains(late));
        QVERIFY(!results.value(late).value("ok").toBool());
        QVERIFY(fixture.fake->lastText().isEmpty());
        const auto second = start();
        QTRY_VERIFY(results.value(second).value("ok").toBool());
        const QString other = results.value(second).value("session_id").toString();
        QTRY_VERIFY(listed.contains(other));
        const QJsonObject approve{{"action", "permission"}, {"id", permission}, {"decision", "approved"}};
        const auto wrong = issue(other, approve);
        QTRY_VERIFY(results.contains(wrong));
        QVERIFY(!results.value(wrong).value("ok").toBool());
        const bool stop = mode == "sync-stop";
        const auto control = issue(id, stop ? QJsonObject{{"action", "stop"}, {"turnId", turn}} : approve);
        QTRY_VERIFY_WITH_TIMEOUT(results.value(control).value("ok").toBool(), 10000);
        QTRY_VERIFY_WITH_TIMEOUT(!rooms.value(id).value("busy").toBool(), 10000);
        QTRY_VERIFY(rooms.value(id).value("permissions").toArray().isEmpty());
        if (stop) {
            QVERIFY(fixture.fake->lastText().isEmpty());
            QCOMPARE(requests.load(), 1);
            // The phone renders the tool item independently of the turn outcome.
            // A stopped approval must replace its running card in this same room.
            const auto stoppedTool = [&]() -> QString {
                for (const auto& row : std::as_const(messages))
                    for (const auto& value : row["parts"].toArray())
                        if (value.toObject()["tool"] == "maichat_send_text")
                            return value.toObject()["state"].toString();
                return {};
            };
            QTRY_COMPARE(stoppedTool(), QStringLiteral("canceled"));
        } else {
            QTRY_VERIFY(sawResult.load());
            QTRY_COMPARE(fixture.fake->lastText().isEmpty(), nativeCommand);
            const auto received = [&] {
                for (const auto& row : std::as_const(messages))
                    if (QJsonDocument(row).toJson().contains("owned-host-finished")) return true;
                return false;
            };
            QTRY_VERIFY(received());
            if (nativeCommand) QTRY_VERIFY(messages.size() > 50);
            // An authenticated viewer can only read a field of a published
            // item. Reading it again after reconnection must not rerun the tool.
            const auto checkTool = [&](bool cold = false) {
                const auto wireName = nativeCommand ? "commandExecution" : "maichat_send_text";
                QJsonObject part;
                for (const auto& row : std::as_const(messages)) {
                    for (const auto& value : row["parts"].toArray())
                        if (value.toObject()["tool"] == wireName) part = value.toObject();
                }
                QVERIFY(part["detailsAvailable"].toBool());
                QVERIFY(!QJsonDocument(part).toJson().contains("owned-outgoing"));
                QVERIFY(!QJsonDocument(part).toJson().contains("owned-command-result"));
                if (nativeCommand) {
                    QCOMPARE(part["exitCode"].toInt(-1), 0);
                    QVERIFY(part["durationMs"].isDouble());
                }
                QJsonObject query{{"action","get_tool_detail"},{"requestId","read-field"},
                    {"messageId",part["id"]},{"partId",part["id"]},{"detailRevision",part["detailRevision"]},
                    {"field","input"},{"limit",4096},{"offset",0}};
                if (cold) {
                    const auto denied = [&](const QString& room, const QJsonObject& invalid) {
                        const auto ticket = issue(room, invalid);
                        QTRY_VERIFY(results.contains(ticket));
                        QVERIFY(!results[ticket]["ok"].toBool());
                        QVERIFY(!results[ticket].contains("text"));
                    };
                    auto stale = query;
                    stale["detailRevision"] = QString(64, '0');
                    denied(id, stale);
                    denied(other, query);
                    auto incomplete = query;
                    incomplete.remove("detailRevision");
                    denied(id, incomplete);
                    auto late = query;
                    late["offset"] = 256;
                    denied(id, late);
                }
                const auto input = issue(id,query);
                QTRY_VERIFY(results.contains(input));
                QVERIFY2(results[input]["ok"].toBool(), qPrintable(results[input]["error"].toString()));
                QVERIFY(results[input]["text"].toString().contains(nativeCommand ? "owned-command-result" : "owned-outgoing"));
                QCOMPARE(results[input]["detailRevision"], part["detailRevision"]);
                query["field"] = "output";
                const auto output = issue(id,query);
                QTRY_VERIFY(results.contains(output));
                QVERIFY(results[output]["text"].toString().contains(nativeCommand ? "owned-command-result" : "queued"));
                query["partId"] = "another";
                const auto invalid = issue(id,query);
                QTRY_VERIFY(results.contains(invalid));
                QVERIFY(!results[invalid]["ok"].toBool());
                QCOMPARE(requests.load(), 2);
            };
            checkTool();
            // Commands use the original thread and must not start a model turn.
            for (const auto* name : {"plan", "status", "build", "status"}) {
                const auto request = "command-" + QString::number(serial + 1);
                const auto ticket = issue(id, {{"action","agent_command"},{"name",name},{"argument",""},
                                               {"requestId",request}});
                QTRY_VERIFY_WITH_TIMEOUT(results.contains(ticket), 6000);
                QVERIFY2(results[ticket]["ok"].toBool(), qPrintable(results[ticket]["error"].toString()));
                const auto body = results[ticket]["text"].toString();
                if (QString(name) == "status") QVERIFY(body.contains("owned-host-model") && body.contains(id));
                else QVERIFY(body.contains(QString(name) == "plan" ? "Plan" : "Build"));
                QCOMPARE(requests.load(), 2);
            }
            const auto liveRows = messages;
            const int liveCount = sentRows;
            const auto reopenViewer = [&] {
                const auto page = MaiSessionTimeline(viewerPath).page(id.toStdString(), {}, 64);
                QVERIFY(page.is_object());
                for (const auto& item : page.at("messages")) {
                    const auto row = QJsonDocument::fromJson(QByteArray::fromStdString(item.dump())).object();
                    messages.insert(row["id"].toString(), row);
                }
                QCOMPARE(messages, liveRows);
                QVERIFY(received() && messages.contains(canonical));
                QCOMPARE(sentRows, liveCount);
            };
            sync.connectionLost();
            messages.clear();
            rooms.clear();
            sync.connectionReady();
            QTRY_VERIFY_WITH_TIMEOUT(rooms.contains(id), 10000);
            reopenViewer();
            checkTool();
            // Restart the account owner with no open views. Reading history
            // must not resume an executor. An explicit command may resume it.
            sync.connectionLost();
            sync.setCodexBackend(nullptr);
            backend.reset();
            QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
            messages.clear();
            rooms.clear();
            listed.clear();
            backend = std::make_unique<DesktopCodexBackend>(config);
            QSignalSpy foreground(backend.get(), &DesktopCodexBackend::sessionReady);
            sync.setCodexBackend(backend.get());
            sync.connectionReady();
            backend->start();
            QTRY_VERIFY_WITH_TIMEOUT(listed.contains(id) && rooms.contains(id), 15000);
            reopenViewer();
            // The viewer kept only the original compact card. Opening its
            // fields on a fresh owner must not start a turn or resend history.
            checkTool(true);
            QCOMPARE(sentRows, liveCount);
            QVERIFY(foreground.isEmpty());
            const auto get = issue(id, {{"action", "get_session"}});
            QTRY_COMPARE_WITH_TIMEOUT(results.value(get).value("model").toString(), QString("owned-host-model"), 10000);
            QVERIFY(foreground.isEmpty());
            sameOwner.store(false);
            const auto revoked = issue(id, prompt);
            QCoreApplication::processEvents();
            QVERIFY(!results.contains(revoked));
            QCOMPARE(requests.load(), 2);
        }
        QCOMPARE(deleted, 0);
        QVERIFY(sessions.isEmpty());
        return;
    }
    QVERIFY(backend->createSession());
    QTRY_VERIFY_WITH_TIMEOUT(!sessions.empty(), 15000);
    const auto thread = sessions.front().front().toString();
    QString other;
    if (management) {
        QTRY_VERIFY(!backend->sessions().empty());
        if (tool.startsWith("maichat_remote_session_")) {
            const QJsonObject device{{"device_slot","windows"},{"device_name","Owned Windows"},
                {"device_id","desktop-owned"},{"login_session_id","owned-desktop-login"},{"online",true}};
            auto target = device;
            target.insert("id",remoteId);
            target.insert("title","Owned target");
            localSync.acceptDevices({device});
            localSync.acceptCatalog({target});
        }
        if (tool.startsWith("maichat_session_task_")) {
            const auto database = fixture.home.filePath("session-tasks.sqlite");
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(database), 5000);
            if (tool == "maichat_session_task_update" || tool == "maichat_session_task_cancel") {
                auto store = MaiSessionScheduleStore::open(database.toStdString());
                QVERIFY(store);
                const auto now = QDateTime::currentMSecsSinceEpoch();
                const auto seeded = store.value()->create(thread.toStdString(), "Seed", "Owned", now + 3600000, now);
                QVERIFY(seeded);
                args = {{"task_id",QString::fromStdString(seeded.value().id)}};
                if (tool == "maichat_session_task_update") {
                    args.insert("expected_revision", qint64(seeded.value().revision));
                    args.insert("title", "Updated task");
                }
            }
        }
        if (tool.startsWith("session_")) {
            QVERIFY(backend->createSession());
            QTRY_COMPARE(sessions.size(), 2);
            other = sessions.back().front().toString();
            QVERIFY(thread != other);
            QTRY_COMPARE(backend->sessions().size(), std::size_t(2));
            args.insert("session_id", mode == "management-self" || mode == "management-current" ? thread
                                      : mode == "management-unknown" ? remoteId : other);
        }
    }
    auto source = backend->source(thread);
    QVERIFY(source);
    MaiConversationScope scope{{"codex", "owned-owner", thread.toStdString()}, 1};
    std::unique_ptr<ConversationSourceView> panel;
    const auto capture = qEnvironmentVariable("MAICHAT_OWNED_HOST_TOOLS_CAPTURE");
    if ((!capture.isEmpty() && tool == "maichat_send_text" && mode == "allow") ||
        tool == "maichat_session_task_create") {
        panel = std::make_unique<ConversationSourceView>();
        panel->resize(900, 700);
        panel->setSource(backend->source(thread), scope.identity);
        panel->show();
        if (tool == "maichat_session_task_create") {
            auto* entry = panel->findChild<QPushButton*>("agentTasksButton");
            QVERIFY(!entry || entry->isHidden());
        }
    }
    std::optional<MaiConversationPermissionPolicy> selectedPolicy;
    MaiConversationApproval approval;
    bool approvalClosed = false, turnCanceled = false, turnFinished = false;
    auto toolState = MaiConversationToolState::Unknown;
    std::optional<MaiConversationToolState> storedToolState;
    const auto observe = [&](const MaiConversationEvent& e) {
        const auto inspect = [](const MaiConversationMessage& message, auto& state) {
            for (const auto& part : message.parts)
                if (part.kind == MaiConversationPartKind::Tool && part.toolName == "maichat_send_text")
                    state = part.toolState;
        };
        if (const auto* message = std::get_if<MaiConversationMessage>(&e.body)) inspect(*message, toolState);
        if (const auto* page = std::get_if<MaiConversationHistoryResult>(&e.body))
            for (const auto& message : page->messages) inspect(message, storedToolState);
        if (const auto* state = std::get_if<MaiConversationPermissionState>(&e.body))
            selectedPolicy = state->policy;
        if (const auto* value = std::get_if<MaiConversationApproval>(&e.body)) approval = *value;
        if (std::holds_alternative<MaiConversationApprovalRemoved>(e.body)) approvalClosed = true;
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&e.body)) {
            turnFinished = true;
            if (outcome->state == MaiConversationTurnState::Canceled) turnCanceled = true;
        }
    };
    source->open(scope, observe);
    QTRY_VERIFY(source->capabilities().send);
    // Read the original store again after the live turn has ended. Neither
    // reattachment nor reading history may recreate an approval or a send.
    const auto checkToolOutcome = [&](MaiConversationToolState expectedState) {
        QTRY_COMPARE(toolState, expectedState);
        QTRY_VERIFY_WITH_TIMEOUT(turnFinished, 10000);
        source->close();
        approval = {};
        ++scope.generation;
        source->open(scope, observe);
        QTRY_VERIFY(source->capabilities().history);
        source->dispatch({scope, "read-terminal-tool", MaiConversationHistoryRead{}});
        QTRY_VERIFY_WITH_TIMEOUT(storedToolState.has_value(), 10000);
        QCOMPARE(*storedToolState, expectedState);
        QVERIFY(approval.permissionId.empty());
        QVERIFY(fixture.fake->lastText().isEmpty());
    };
    // Even unrestricted native execution cannot authorize account-side writes.
    const bool session = management || mode == "session" || tool == "session_rename";
    const auto testPolicy = qEnvironmentVariable("MAICHAT_TEST_SESSION_POLICY");
    if (session && testPolicy == "assisted") {
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::Ask);
        source->dispatch({scope, "owned-policy", MaiConversationPermissionSelect{MaiConversationPermissionPolicy::Assisted}});
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::Assisted);
    } else if ((mode == "allow" && source->capabilities().permissionSettings) || mode == "rename-full" ||
               (session && testPolicy == "full")) {
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::Ask);
        source->dispatch({scope, "owned-policy", MaiConversationPermissionSelect{MaiConversationPermissionPolicy::FullAccess}});
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::FullAccess);
    }
    if (mode.startsWith("connector-create")) {
        // The viewing device targets its existing branded Agent. Only the
        // owner invokes its local connector, without a second remote command.
        QTRY_VERIFY_WITH_TIMEOUT(visibleRooms.contains(thread), 10000);
        const QString slot = mode == "connector-create" ? "ios_phone" : mode.section('-', -1);
        localSync.acceptDevices({QJsonObject{{"device_slot", slot}, {"login_session_id", "viewer-login"},
                                            {"device_id", "owned-viewer"}, {"online", true}}});
        localSync.acceptInbox({QJsonObject{{"kind", "command"}, {"session_id", thread}, {"id", 1},
            {"client_message_id", "viewer-connector"}, {"from_slot", slot}, {"from_login_session_id", "viewer-login"},
            {"payload", QJsonObject{{"action", "prompt"}, {"requestId", "owned-connector-input"},
                                    {"text", "Create an official Codex connector conversation in " + project.path()}}}}});
    } else {
        source->dispatch({scope, "owned-send", MaiConversationSend{"perform the owned tool"}});
    }
    if (mode == "stop-running") {
        QTRY_VERIFY_WITH_TIMEOUT(fixture.cloudEntered.load(), 15000);
        source->dispatch({scope, "owned-inflight-stop", MaiConversationInterrupt{}});
        QTRY_VERIFY_WITH_TIMEOUT(fixture.cloudCanceled.load(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(turnCanceled, 15000);
        QCOMPARE(fixture.cloudCalls.load(), 1u);
        QCOMPARE(requests.load(), 1);
        return;
    }
    // Session calls never borrow an approval from the current permission mode.
    const bool needsApproval = tool == "maichat_send_text" || tool == "maichat_send_media" || tool == "maichat_reply_message";
    if (needsApproval) {
        QTRY_VERIFY_WITH_TIMEOUT(!approval.permissionId.empty(), 15000);
        QVERIFY(fixture.fake->lastText().isEmpty() && fixture.fake->lastFilePath().isEmpty());
        QCOMPARE(fixture.cloudCalls.load(), 0u);
        QCOMPARE(requests.load(), 1);
        if (mode == "reuse-id") {
            // Simulate a different turn reusing the first call ID. The first
            // decision must not authorize a write for the second turn.
            const auto stale = approval.permissionId;
            source->dispatch({scope, "owned-first-stop", MaiConversationInterrupt{}});
            QTRY_VERIFY_WITH_TIMEOUT(turnCanceled && approvalClosed, 15000);
            approval = {};
            source->dispatch({scope, "owned-second-send", MaiConversationSend{"repeat the owned tool"}});
            QTRY_VERIFY_WITH_TIMEOUT(!approval.permissionId.empty(), 15000);
            QVERIFY(approval.permissionId != stale);
            source->dispatch({scope, "obsolete-approval", MaiConversationPermissionDecision{stale, "allow"}});
            QTest::qWait(100);
            QVERIFY(fixture.fake->lastText().isEmpty());
            QCOMPARE(requests.load(), 2);
        }
        if (mode == "reopen") {
            const auto original = approval.permissionId;
            source->close();
            approval = {};
            ++scope.generation;
            source->open(scope, observe);
            QTRY_VERIFY(!approval.permissionId.empty());
            QCOMPARE(approval.permissionId, original);
        }
        if (mode == "stop" || mode == "revoke" || mode == "owner-change") {
            if (mode == "revoke")
                fixture.tools->revoke();
            else if (mode == "owner-change")
                sameOwner.store(false);
            else
                source->dispatch({scope, "owned-stop", MaiConversationInterrupt{}});
            if (mode == "stop") QTRY_VERIFY_WITH_TIMEOUT(approvalClosed, 15000);
            source->dispatch(
                {scope, "owned-late-approval", MaiConversationPermissionDecision{approval.permissionId, "allow"}});
            if (mode == "revoke" || mode == "owner-change") QTRY_VERIFY_WITH_TIMEOUT(sawResult.load(), 15000);
            QTest::qWait(150);
            QVERIFY(fixture.fake->lastText().isEmpty());
            QCOMPARE(fixture.cloudCalls.load(), 0u);
            if (mode == "stop") checkToolOutcome(MaiConversationToolState::Canceled);
            return;
        }
        if (panel) {
            const auto allow = [&]() -> QPushButton* {
                for (auto* button : panel->findChildren<QPushButton*>())
                    if (button->isVisible() &&
                        (button->text() ==
                             QString::fromUtf8("\xe4\xbb\x85\xe5\x85\x81\xe8\xae\xb8\xe6\x9c\xac\xe6\xac\xa1") ||
                         button->text() == "Allow once"))
                        return button;
                return nullptr;
            };
            QTRY_VERIFY(allow());
            const auto row = [&]() -> ConversationMessageView* {
                for (auto* owner = allow()->parentWidget(); owner; owner = owner->parentWidget())
                    if (auto* row = dynamic_cast<ConversationMessageView*>(owner)) return row;
                return nullptr;
            };
            QTRY_VERIFY(row() && !row()->logicalMessageId().isEmpty());
            QTRY_VERIFY(panel->childAt(allow()->mapTo(panel.get(), allow()->rect().center())) == allow());
            QVERIFY(panel->grab().save(capture));
            QTest::mouseClick(allow(), Qt::LeftButton);
        } else {
            source->dispatch(
                {scope, "owned-approval",
                 MaiConversationPermissionDecision{approval.permissionId, mode == "deny" ? "deny" : "allow"}});
        }
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(sawResult.load() || !approval.permissionId.empty(), 15000);
        QVERIFY(approval.permissionId.empty() && !approvalClosed);
    }
    QTRY_VERIFY_WITH_TIMEOUT(sawResult.load(), 15000);
    QVERIFY(correct.load());
    if (mode == "deny") checkToolOutcome(MaiConversationToolState::Declined);
    if (connector) {
        QTRY_VERIFY_WITH_TIMEOUT(turnFinished, 10000);
        QCOMPARE(starts, mode.startsWith("connector-create") ? 1 : 0);
        if (starts) {
            QVERIFY(newRoom.startsWith("hcx_") && localSync.isShared(newRoom));
            QTRY_VERIFY(visibleRooms.contains(thread) && visibleRooms.contains(newRoom));
        }
        QCOMPARE(sessions.size(), 1);
        QCOMPARE(backend->sessions().size(), std::size_t(1));
        QCOMPARE(backend->sessions().front().id, thread.toStdString());
        QCOMPARE(QFileInfo(backend->workspaceFor(thread)).canonicalFilePath(),
                 QFileInfo(fixture.workspace.path()).canonicalFilePath());
        localSync.setConnectorCreateHandler({});
        localSync.setCodexBackend(nullptr);
    }
    if (management) {
        QTRY_VERIFY_WITH_TIMEOUT(turnFinished, 10000);
        if (tool == "maichat_session_task_create") {
            // The active view must learn about the actual host tool write without
            // reopening the thread or synthesizing a second create request.
            auto* entry = panel->findChild<QPushButton*>("agentTasksButton");
            QVERIFY(entry);
            QTRY_VERIFY(entry->isVisible());
            auto* more = panel->findChild<QPushButton*>("conversationSourceMore");
            QVERIFY(more && entry->geometry().right() < more->geometry().left());
            const auto shot = qEnvironmentVariable("MAICHAT_CAPTURE_TASK");
            if (!shot.isEmpty()) QVERIFY(panel->grab().save(shot));
            entry->click();
            QPointer<QDialog> dialog = panel->findChild<QDialog*>("agentSessionTaskDialog");
            QVERIFY(dialog);
            auto* list = dialog->findChild<QListWidget*>("agentScheduledTaskList");
            QVERIFY(list);
            QTRY_COMPARE(list->count(), 1);
            QVERIFY(list->item(0)->text().contains("Owned future task"));
            if (!shot.isEmpty()) QVERIFY(dialog->grab().save(shot + ".list.png"));
            panel->beginDraft({"codex", "owned-owner", {}}, {});
            QVERIFY(entry->isHidden());
            QVERIFY(!dialog || !dialog->isVisible());
            panel->setSource(backend->source(thread), scope.identity);
            QTRY_VERIFY(entry->isVisible());
            panel->detachSource();
            QVERIFY(entry->isHidden());
        }
        if (tool == "session_delete" && mode != "management") {
            QCOMPARE(backend->sessions().size(), std::size_t(2));
            QCOMPARE(localDeletions, 0);
        } else if (tool == "session_delete") {
            QTRY_COMPARE(backend->sessions().size(), std::size_t(1));
            QTRY_COMPARE(localDeletions, 1);
            QCOMPARE(backend->sessions().front().id, thread.toStdString());
            QVERIFY(QFileInfo(fixture.workspace.path()).isDir());
        }
        if (tool == "session_set_workspace") {
            const auto target = mode == "management-current" ? thread : other;
            // On macOS a temporary directory under /var resolves to /private/var.
            const auto expectedPath = QFileInfo(nextWorkspace.path()).canonicalFilePath();
            QVERIFY(!expectedPath.isEmpty());
            QTRY_COMPARE(QFileInfo(backend->workspaceFor(target)).canonicalFilePath(), expectedPath);
        }
        if (tool == "session_send_input") QTRY_COMPARE_WITH_TIMEOUT(requests.load(), 3, 10000);
        localSync.setCodexBackend(nullptr);
    }
    if (tool == "session_create") {
        QTRY_COMPARE_WITH_TIMEOUT(backend->sessions().size(), std::size_t(2), 10000);
        QTRY_VERIFY(std::any_of(backend->sessions().begin(), backend->sessions().end(), [&](const auto& entry) {
            return entry.id != thread.toStdString() && entry.title == "Owned new thread";
        }));
        QCOMPARE(sessions.size(), 1);
    }
    if (tool == "session_rename") {
        const auto hasNewTitle = [&] {
            for (const auto& session : backend->sessions())
                if (session.id == thread.toStdString()) return session.title == newTitle.toStdString();
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(turnFinished, 10000);
        QTRY_COMPARE(hasNewTitle(), mode == "rename" || mode == "rename-full");
        QCOMPARE(sessions.size(), 1);
        QCOMPARE(QFileInfo(backend->workspaceFor(thread)).canonicalFilePath(),
                 QFileInfo(fixture.workspace.path()).canonicalFilePath());
        // Never mistake a transient sidebar label for a persisted title.
        source->close();
        source.reset();
        backend.reset();
        QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
        backend = std::make_unique<DesktopCodexBackend>(config);
        backend->start();
        QTRY_COMPARE_WITH_TIMEOUT(backend->sessions().size(), std::size_t(1), 15000);
        QCOMPARE(backend->sessions().front().id, thread.toStdString());
        QCOMPARE(hasNewTitle(), mode == "rename" || mode == "rename-full");
        QCOMPARE(requests.load(), 2);
    }
    if (mode == "deny")
        QVERIFY(fixture.fake->lastText().isEmpty());
    else if (tool == "maichat_send_text" || tool == "maichat_reply_message")
        QTRY_VERIFY(!fixture.fake->lastText().isEmpty());
    else if (tool == "maichat_send_media")
        QCOMPARE(fixture.fake->lastFileName(), QString("owned.txt"));
    else if (tool == "maichat_cloud_drive_download_media")
        QVERIFY(QFile::exists(fixture.workspace.filePath("downloaded.txt")));
    if (tool.startsWith("maichat_cloud_drive_")) QCOMPARE(fixture.cloudCalls.load(), mode == "parallel" ? 2u : 1u);
}

QTEST_MAIN(DesktopCodexHostToolsTest)
#include "DesktopCodexHostToolsTest.moc"
