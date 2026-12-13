#include "agent/DesktopCodexBackend.h"
#include "ui/ConversationSourceView.h"
#include "ui/ConversationMessageView.h"
#include <QPushButton>
#include "MaiChatTools/MaiChatHostTools.h"
#include "MaiCloudDriveTools.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "storage/LocalMessageDatabase.h"

#include <QFile>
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
struct Fixture {
    QTemporaryDir home, workspace, database;
    FakeRemoteIMClient* fake = nullptr;
    std::unique_ptr<RemoteIMApplication> app;
    std::shared_ptr<MaiSharedToolService> tools;
    std::atomic<unsigned> cloudCalls{0};
    std::atomic<bool> holdCloud{false}, cloudEntered{false}, cloudCanceled{false};
    Fixture() {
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
        if (environments.open(QIODevice::WriteOnly)) environments.write("default=\"none\"\ninclude_local=false\n");
        QFile config(home.filePath("config.toml"));
        if (config.open(QIODevice::WriteOnly)) config.write("[features]\nrespect_system_proxy=false\n");
    }
    ~Fixture() {
        tools->revoke();
    }
};
}  // namespace

class DesktopCodexHostToolsTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QStandardPaths::setTestModeEnabled(true);
    }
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
    QVERIFY(fixture.tools->executeCodex("maichat_cloud_drive_list_media", "{}", context, {}).hasError());
    QVERIFY(selfTools.find("maichat_cloud_drive_list_media")->execute("{}", context).hasError());
    QCOMPARE(fixture.cloudCalls.load(), 2u);
}

void DesktopCodexHostToolsTest::originalDynamicCallThroughSharedTools_data() {
    QTest::addColumn<QString>("tool");
    QTest::addColumn<QString>("mode");
    for (const auto& tool : MaiSharedToolService::accountToolNames())
        QTest::newRow(tool.c_str()) << QString::fromStdString(tool) << "allow";
    QTest::newRow("deny-write") << "maichat_send_text" << "deny";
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
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires the actual owned candidate native library");
    Fixture fixture;
    QVERIFY(fixture.home.isValid() && fixture.workspace.isValid() && fixture.database.isValid());
    QTRY_VERIFY(fixture.app->localMetadataReady());
    fixture.holdCloud.store(mode == "stop-running");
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
    if (mode == "large-output") expected = "output_truncated";
    if (mode == "deny") expected = "denied";
    if (mode == "revoke" || mode == "owner-change") expected = "unavailable";
    std::atomic<int> requests{0};
    std::atomic<bool> correct{true}, sawResult{false};
    httplib::Server server;
    server.Post("/v1/responses", [&](const httplib::Request& request, httplib::Response& response) {
        const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(request.body)).object();
        if (request.get_header_value("Authorization") != "Bearer owned-host-key") correct.store(false);
        QSet<QString> hostNames;
        for (const auto& entry : body.value("tools").toArray()) {
            const auto name = entry.toObject().value("name").toString();
            if (name.startsWith("maichat_")) hostNames.insert(name);
        }
        if (hostNames.size() != 14 || hostNames.contains("maichat_broadcast_text")) correct.store(false);
        const int index = requests.fetch_add(1);
        if (index == 0) {
            const QJsonObject item{
                {"type", "function_call"},
                {"id", "owned-host-item"},
                {"call_id", "owned-host-call"},
                {"name", tool},
                {"arguments", QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact))}};
            response.set_content(
                sse({QJsonObject{{"type", "response.created"}, {"response", QJsonObject{{"id", "owned-response"}}}},
                     QJsonObject{{"type", "response.output_item.done"}, {"item", item}},
                     QJsonObject{{"type", "response.completed"}, {"response", QJsonObject{{"id", "owned-response"}}}}})
                    .toStdString(),
                "text/event-stream");
            return;
        }
        for (const auto& input : body.value("input").toArray()) {
            const auto item = input.toObject();
            if (item.value("type") == "function_call_output" && item.value("call_id") == "owned-host-call") {
                const auto output = item.value("output");
                const auto bytes = output.isString() ? output.toString().toUtf8()
                                                     : QJsonDocument(output.toArray()).toJson(QJsonDocument::Compact);
                sawResult.store(bytes.contains(expected.toUtf8()));
            }
        }
        const QJsonObject item{
            {"id", "owned-host-answer"},
            {"type", "message"},
            {"role", "assistant"},
            {"content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", "owned-host-finished"}}}}};
        response.set_content(
            sse({QJsonObject{{"type", "response.created"}, {"response", QJsonObject{{"id", "owned-final"}}}},
                 QJsonObject{{"type", "response.output_item.done"}, {"item", item}},
                 QJsonObject{{"type", "response.completed"}, {"response", QJsonObject{{"id", "owned-final"}}}}})
                .toStdString(),
            "text/event-stream");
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
    config.sharedTools = fixture.tools;
    config.credentials = std::make_shared<MaiCodexCredentialBridge>(
        12, [] { return "owned-host-key"; }, [](bool, const std::atomic<bool>& cancel) { return !cancel.load(); });
    config.options = {{"storage_directory", fixture.home.path()},
                      {"workspace", fixture.workspace.path()},
                      {"account_generation", 12},
                      {"model", QJsonObject{{"id", "owned-host-model"},
                                            {"wire_api", "responses"},
                                            {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)}}}};
    auto backend = std::make_unique<DesktopCodexBackend>(std::move(config));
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
    QSignalSpy sessions(backend.get(), &DesktopCodexBackend::sessionReady);
    backend->start();
    QTRY_VERIFY_WITH_TIMEOUT(backend->isReady(), 15000);
    QVERIFY(backend->createSession());
    QTRY_VERIFY_WITH_TIMEOUT(!sessions.empty(), 15000);
    const auto thread = sessions.front().front().toString();
    auto source = backend->source(thread);
    QVERIFY(source);
    MaiConversationScope scope{{"codex", "owned-owner", thread.toStdString()}, 1};
    std::unique_ptr<ConversationSourceView> panel;
    const auto capture = qEnvironmentVariable("MAICHAT_OWNED_HOST_TOOLS_CAPTURE");
    if (!capture.isEmpty() && tool == "maichat_send_text" && mode == "allow") {
        panel = std::make_unique<ConversationSourceView>();
        panel->resize(900, 700);
        panel->setSource(backend->source(thread), scope.identity);
        panel->show();
    }
    std::optional<MaiConversationPermissionPolicy> selectedPolicy;
    MaiConversationApproval approval;
    bool approvalClosed = false, turnCanceled = false;
    const auto observe = [&](const MaiConversationEvent& e) {
        if (const auto* state = std::get_if<MaiConversationPermissionState>(&e.body))
            selectedPolicy = state->policy;
        if (const auto* value = std::get_if<MaiConversationApproval>(&e.body)) approval = *value;
        if (std::holds_alternative<MaiConversationApprovalRemoved>(e.body)) approvalClosed = true;
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&e.body))
            if (outcome->state == MaiConversationTurnState::Canceled) turnCanceled = true;
    };
    source->open(scope, observe);
    QTRY_VERIFY(source->capabilities().send);
    // Even unrestricted native execution cannot authorize account-side writes.
    if (mode == "allow" && source->capabilities().permissionSettings) {
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::Ask);
        source->dispatch({scope, "owned-policy", MaiConversationPermissionSelect{MaiConversationPermissionPolicy::FullAccess}});
        QTRY_VERIFY(selectedPolicy == MaiConversationPermissionPolicy::FullAccess);
    }
    source->dispatch({scope, "owned-send", MaiConversationSend{"perform the owned tool"}});
    if (mode == "stop-running") {
        QTRY_VERIFY_WITH_TIMEOUT(fixture.cloudEntered.load(), 15000);
        source->dispatch({scope, "owned-inflight-stop", MaiConversationInterrupt{}});
        QTRY_VERIFY_WITH_TIMEOUT(fixture.cloudCanceled.load(), 15000);
        QTRY_VERIFY_WITH_TIMEOUT(turnCanceled, 15000);
        QCOMPARE(fixture.cloudCalls.load(), 1u);
        QCOMPARE(requests.load(), 1);
        return;
    }
    const bool writes = tool == "maichat_send_text" || tool == "maichat_send_media" ||
                        tool == "maichat_reply_message" || tool == "maichat_cloud_drive_upload_media";
    if (writes) {
        QTRY_VERIFY_WITH_TIMEOUT(!approval.permissionId.empty(), 15000);
        QVERIFY(fixture.fake->lastText().isEmpty() && fixture.fake->lastFilePath().isEmpty());
        QCOMPARE(fixture.cloudCalls.load(), 0u);
        QCOMPARE(requests.load(), 1);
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
    }
    QTRY_VERIFY_WITH_TIMEOUT(sawResult.load(), 15000);
    QVERIFY(correct.load());
    if (mode == "deny")
        QVERIFY(fixture.fake->lastText().isEmpty());
    else if (tool == "maichat_send_text" || tool == "maichat_reply_message")
        QTRY_VERIFY(!fixture.fake->lastText().isEmpty());
    else if (tool == "maichat_send_media")
        QCOMPARE(fixture.fake->lastFileName(), QString("owned.txt"));
    else if (tool == "maichat_cloud_drive_download_media")
        QVERIFY(QFile::exists(fixture.workspace.filePath("downloaded.txt")));
    if (tool.startsWith("maichat_cloud_drive_")) QCOMPARE(fixture.cloudCalls.load(), 1u);
}

QTEST_MAIN(DesktopCodexHostToolsTest)
#include "DesktopCodexHostToolsTest.moc"
