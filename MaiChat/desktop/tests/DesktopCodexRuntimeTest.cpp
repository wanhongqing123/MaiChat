#include "agent/DesktopCodexRuntime.h"
#include "agent/DesktopCodexConversationSource.h"
#include <QJsonArray>
#include <httplib.h>
#include <thread>
#include <QPointer>

#include <QCoreApplication>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QtConcurrent>
#include <QFile>
#include <QFileInfo>
#include <QDir>

namespace {
struct Loaded {
    std::shared_ptr<DesktopCodexModule> module;
    QString error;
};
}  // namespace
class DesktopCodexRuntimeTest final : public QObject {
    Q_OBJECT
private slots:
    void actualModuleDeliversAndRetiresAfterOwnerDeletion();
    void sourceRejectsOldActivationAndSurvivesConsumerDeletion();
    void sourceHandlesRuntimeOwnerDeletion();
    void actualModuleProjectsHostAuthenticatedSupplierAnswer_data();
    void actualModuleProjectsHostAuthenticatedSupplierAnswer();
    void sourceBudgetRejectsPartialTranscriptUntilReopened();
    void nativeResyncFailureInvalidatesLaterCoreEvents();
    void historyResultDoesNotCrossReopen();
};
void DesktopCodexRuntimeTest::actualModuleDeliversAndRetiresAfterOwnerDeletion() {
    const auto path = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (path.isEmpty()) QSKIP("Requires an explicitly prepared owned Codex native library");
    auto load = QtConcurrent::run([path] {
        Loaded result;
        result.module = DesktopCodexModule::load(path, &result.error);
        return result;
    });
    QTRY_VERIFY_WITH_TIMEOUT(load.isFinished(), 15000);
    auto loaded = load.result();
    QVERIFY2(loaded.module, qPrintable(loaded.error));
    QTemporaryDir home, workspace;
    QVERIFY(home.isValid() && workspace.isValid());
    QFile environments(home.filePath("environments.toml"));
    QVERIFY(environments.open(QIODevice::WriteOnly));
    environments.write("default=\"none\"\ninclude_local=false\n");
    environments.close();
    auto credentials = std::make_shared<MaiCodexCredentialBridge>(
        17, [] { return std::string("owned-runtime-not-a-real-key"); },
        [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); });
    auto runtime = std::make_unique<DesktopCodexRuntime>(loaded.module);
    const auto cleanup = qScopeGuard([&] {
        runtime.reset();
        QElapsedTimer deadline;
        deadline.start();
        while (DesktopCodexRuntime::pendingShutdownCount() && deadline.elapsed() < 15000) QTest::qWait(10);
        if (DesktopCodexRuntime::pendingShutdownCount()) {
            home.setAutoRemove(false);
            workspace.setAutoRemove(false);
        }
    });
    QSignalSpy events(runtime.get(), &DesktopCodexRuntime::eventReady);
    QSignalSpy errors(runtime.get(), &DesktopCodexRuntime::errorCode);
    QVERIFY(runtime->start(
        {{"storage_directory", home.path()},
         {"workspace", workspace.path()},
         {"account_generation", 17},
         {"model",
          QJsonObject{{"id", "owned-model"}, {"base_url", "http://127.0.0.1:9/v1"}, {"wire_api", "responses"}}}},
        credentials));
    const auto has = [&](const QString& kind) {
        for (const auto& event : events) {
            const auto value = QJsonDocument::fromJson(event.first().toByteArray()).object();
            if (value.value("kind").toString() == kind) return true;
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(has("ready"), 15000);
    QVERIFY(runtime->dispatch({{"command", "start"}, {"request_id", "owned-start"}}));
    QTRY_VERIFY_WITH_TIMEOUT(has("session_started"), 15000);
    QCOMPARE(errors.size(), 0);
    // Destruction detaches the QObject before the native callback fence. The
    // account reaper, not a deleted window or GUI wait, owns remaining contexts.
    runtime.reset();
    QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
    QTest::qWait(40);
}
void DesktopCodexRuntimeTest::sourceRejectsOldActivationAndSurvivesConsumerDeletion() {
    QFile fixture(QStringLiteral(MAICHAT_CODEX_MESSAGE_FIXTURE));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto packets = QJsonDocument::fromJson(fixture.readAll()).array();
    QVERIFY(!packets.isEmpty());
    const auto nativeThread = packets.first().toObject().value("thread_id").toString().toStdString();
    DesktopCodexRuntime runtime({});
    auto source = std::make_unique<DesktopCodexConversationSource>(runtime, "owned", nativeThread);
    const MaiConversationScope oldScope{{"codex", "owned", nativeThread}, 1};
    const MaiConversationScope newScope{{"codex", "owned", nativeThread}, 3};
    int oldMessages = 0, newMessages = 0;
    source->open(oldScope, [&](MaiConversationEvent e) {
        if (!std::holds_alternative<MaiConversationCapabilities>(e.body)) ++oldMessages;
    });
    // Real captured packets are being parsed on a worker when A detaches.
    for (const auto& packet : packets) runtime.eventReady(QJsonDocument(packet.toObject()).toJson());
    source->close();
    QTest::qWait(30);
    QCOMPARE(oldMessages, 0);
    source->open(newScope, [&](MaiConversationEvent e) {
        QCOMPARE(e.scope.generation, std::uint64_t(3));
        if (!std::holds_alternative<MaiConversationCapabilities>(e.body)) ++newMessages;
    });
    for (const auto& packet : packets) runtime.eventReady(QJsonDocument(packet.toObject()).toJson());
    QTRY_VERIFY_WITH_TIMEOUT(newMessages > 0, 5000);
    source->close();
    QTest::qWait(30);
    QPointer<DesktopCodexConversationSource> guard(source.get());
    source->open({{"codex", "owned", nativeThread}, 4}, [&](MaiConversationEvent e) {
        if (std::holds_alternative<MaiConversationMessage>(e.body)) source.reset();
    });
    for (const auto& packet : packets) runtime.eventReady(QJsonDocument(packet.toObject()).toJson());
    QTRY_VERIFY_WITH_TIMEOUT(!guard, 5000);
}
void DesktopCodexRuntimeTest::sourceHandlesRuntimeOwnerDeletion() {
    auto runtime = std::make_unique<DesktopCodexRuntime>(std::shared_ptr<DesktopCodexModule>{});
    DesktopCodexConversationSource source(*runtime, "owned", "thread");
    const MaiConversationScope scope{{"codex", "owned", "thread"}, 1};
    int failures = 0;
    source.open(scope, [&](MaiConversationEvent e) {
        if (const auto* failure = std::get_if<MaiConversationFailure>(&e.body)) {
            QCOMPARE(failure->code, std::string("not_queued"));
            ++failures;
        }
    });
    runtime.reset();
    source.dispatch({scope, "owned-send", MaiConversationSend{"Owned message", {}, {}}});
    QCOMPARE(failures, 1);
}
void DesktopCodexRuntimeTest::actualModuleProjectsHostAuthenticatedSupplierAnswer_data() {
    QTest::addColumn<bool>("recoverAfterUnauthorized");
    QTest::newRow("direct-host-credential") << false;
    QTest::newRow("401-refresh-through-host-only") << true;
}
void DesktopCodexRuntimeTest::actualModuleProjectsHostAuthenticatedSupplierAnswer() {
    QFETCH(bool, recoverAfterUnauthorized);
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires an explicitly prepared owned Codex native library");
    auto loading = QtConcurrent::run([library] {
        Loaded result;
        result.module = DesktopCodexModule::load(library, &result.error);
        return result;
    });
    QTRY_VERIFY_WITH_TIMEOUT(loading.isFinished(), 15000);
    const auto loaded = loading.result();
    QVERIFY2(loaded.module, qPrintable(loaded.error));
    httplib::Server server;
    std::atomic<bool> correctRequest{true};
    std::atomic<int> modelRequests{0};
    server.Post("/v1/responses", [&](const httplib::Request& request, httplib::Response& response) {
        const int index = modelRequests.fetch_add(1);
        const auto rawBody = QByteArray::fromStdString(request.body);
        const auto body = QJsonDocument::fromJson(rawBody).object();
        const auto expected =
            recoverAfterUnauthorized && index > 0 ? "Bearer owned-qt-refreshed-key" : "Bearer owned-qt-supplier-key";
        if (request.get_header_value("Authorization") != expected ||
            body.value("model").toString() != "owned-qt-model" || rawBody.contains("owned-qt-supplier-key") ||
            rawBody.contains("owned-qt-refreshed-key") || rawBody.contains("owned-login-poison") ||
            rawBody.contains("owned-env-must-not-be-used"))
            correctRequest.store(false);
        if (recoverAfterUnauthorized && index == 0) {
            response.status = 401;
            response.set_content(
                "{\"error\":{\"message\":\"Owned expired "
                "credential\",\"type\":\"invalid_request_error\",\"code\":\"invalid_api_key\"}}",
                "application/json");
            return;
        }
        const std::string sse =
            "data: {\"type\":\"response.created\",\"response\":{\"id\":\"owned-response\"}}\n\n"
            "data: "
            "{\"type\":\"response.output_item.done\",\"item\":{\"id\":\"owned-qt-answer\",\"type\":\"message\","
            "\"role\":\"assistant\",\"content\":[{\"type\":\"output_text\",\"text\":\"Owned Qt supplier "
            "answer\"}]}}\n\n"
            "data: "
            "{\"type\":\"response.completed\",\"response\":{\"id\":\"owned-response\",\"usage\":{\"input_tokens\":0,"
            "\"input_tokens_details\":null,\"output_tokens\":0,\"output_tokens_details\":null,\"total_tokens\":0}}}"
            "\n\n";
        response.set_content(sse, "text/event-stream");
    });
    const auto port = server.bind_to_any_port("127.0.0.1");
    QVERIFY(port > 0);
    std::thread serverThread([&] { server.listen_after_bind(); });
    const auto stopServer = qScopeGuard([&] {
        server.stop();
        serverThread.join();
    });
    QTemporaryDir home, workspace;
    QVERIFY(home.isValid() && workspace.isValid());
    QFile environments(home.filePath("environments.toml"));
    QVERIFY(environments.open(QIODevice::WriteOnly));
    environments.write("default=\"none\"\ninclude_local=false\n");
    environments.close();
    const QByteArray poison = "{\"OPENAI_API_KEY\":\"owned-login-poison\"}";
    QFile legacy(home.filePath("auth.json"));
    QVERIFY(legacy.open(QIODevice::WriteOnly));
    QCOMPARE(legacy.write(poison), poison.size());
    legacy.close();
    std::atomic<int> acquisitions{0}, refreshes{0};
    std::atomic<bool> refreshed{false};
    auto credentials = std::make_shared<MaiCodexCredentialBridge>(
        88, [&] { return std::string(refreshed.load() ? "owned-qt-refreshed-key" : "owned-qt-supplier-key"); },
        [&](bool refresh, const std::atomic<bool>& canceled) {
            ++acquisitions;
            if (canceled.load()) return false;
            if (refresh) {
                ++refreshes;
                refreshed.store(true);
            }
            return true;
        });
    auto runtime = std::make_unique<DesktopCodexRuntime>(loaded.module);
    const auto cleanup = qScopeGuard([&] {
        runtime.reset();
        QElapsedTimer deadline;
        deadline.start();
        while (DesktopCodexRuntime::pendingShutdownCount() && deadline.elapsed() < 15000) QTest::qWait(10);
        if (DesktopCodexRuntime::pendingShutdownCount()) {
            home.setAutoRemove(false);
            workspace.setAutoRemove(false);
        }
    });
    QSignalSpy events(runtime.get(), &DesktopCodexRuntime::eventReady);
    const auto eventOfKind = [&](const QString& kind) {
        for (const auto& event : events) {
            const auto object = QJsonDocument::fromJson(event.first().toByteArray()).object();
            if (object.value("kind").toString() == kind) return object;
        }
        return QJsonObject{};
    };
    QVERIFY(runtime->start({{"storage_directory", home.path()},
                            {"workspace", workspace.path()},
                            {"account_generation", 88},
                            {"model", QJsonObject{{"id", "owned-qt-model"},
                                                  {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)},
                                                  {"wire_api", "responses"}}}},
                           credentials));
    QTRY_VERIFY_WITH_TIMEOUT(!eventOfKind("ready").isEmpty(), 15000);
    QVERIFY(runtime->dispatch({{"command", "start"}, {"request_id", "owned-start"}}));
    QTRY_VERIFY_WITH_TIMEOUT(!eventOfKind("session_started").isEmpty(), 15000);
    const auto nativeThread = eventOfKind("session_started").value("thread_id").toString().toStdString();
    DesktopCodexConversationSource source(*runtime, "owned", nativeThread);
    const MaiConversationScope scope{{"codex", "owned", nativeThread}, 88};
    bool answer = false, completed = false;
    std::string receiptMessage, userMessage;
    std::vector<MaiConversationHistoryResult> historyPages;
    source.open(scope, [&](MaiConversationEvent event) {
        if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) historyPages.push_back(*page);
        if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
            QCOMPARE(receipt->requestId, std::string("owned-input"));
            receiptMessage = receipt->messageId;
        }
        if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
            answer |= message->id == "owned-qt-answer" && !message->parts.empty() &&
                      message->parts.front().text == "Owned Qt supplier answer";
            if (message->role == MaiConversationRole::User) userMessage = message->id;
        }
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body))
            completed |= outcome->state == MaiConversationTurnState::Completed;
    });
    source.dispatch({scope, "owned-input", MaiConversationSend{"Owned Qt prompt", {}, {}}});
    QTRY_VERIFY_WITH_TIMEOUT(completed, 20000);
    QVERIFY(answer);
    QVERIFY(!receiptMessage.empty());
    QCOMPARE(receiptMessage, userMessage);
    QVERIFY(correctRequest.load());
    QVERIFY(acquisitions.load() > 0);
    QCOMPARE(modelRequests.load(), recoverAfterUnauthorized ? 2 : 1);
    QCOMPARE(refreshes.load(), recoverAfterUnauthorized ? 1 : 0);
    if (qEnvironmentVariableIsSet("MAICHAT_CODEX_TEST_EXPECT_HISTORY")) {
        QVERIFY(runtime->supportsHistory());
        QVERIFY(source.capabilities().history);
        source.dispatch({scope, "owned-history-first", MaiConversationHistoryRead{{}, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(historyPages.size(), std::size_t(1), 5000);
        QCOMPARE(historyPages.front().messages.size(), std::size_t(1));
        QCOMPARE(historyPages.front().messages.front().id, std::string("owned-qt-answer"));
        QVERIFY(historyPages.front().hasMore);
        source.dispatch(
            {scope, "owned-history-second", MaiConversationHistoryRead{historyPages.front().nextCursor, 1}});
        QTRY_COMPARE_WITH_TIMEOUT(historyPages.size(), std::size_t(2), 5000);
        QCOMPARE(historyPages.back().messages.size(), std::size_t(1));
        QCOMPARE(historyPages.back().messages.front().id, userMessage);
        QVERIFY(!historyPages.back().hasMore);
    }
    QVERIFY(legacy.open(QIODevice::ReadOnly));
    QCOMPARE(legacy.readAll(), poison);
    legacy.close();
    source.close();
    runtime.reset();
    QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
}
void DesktopCodexRuntimeTest::sourceBudgetRejectsPartialTranscriptUntilReopened() {
    QFile fixture(QStringLiteral(MAICHAT_CODEX_MESSAGE_FIXTURE));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto packets = QJsonDocument::fromJson(fixture.readAll()).array();
    QJsonObject packet;
    for (const auto& item : packets) {
        const auto candidate = item.toObject();
        const auto message = candidate.value("payload").toObject().value("msg").toObject();
        if (message.value("item").toObject().value("id").toString() == "owned-answer") packet = candidate;
    }
    QVERIFY(!packet.isEmpty());
    const auto nativeThread = packet.value("thread_id").toString().toStdString();
    packet.insert("owned_padding", QString(1024 * 1024, QChar('x')));
    const auto bytes = QJsonDocument(packet).toJson(QJsonDocument::Compact);
    DesktopCodexRuntime runtime({});
    DesktopCodexConversationSource source(runtime, "owned", nativeThread);
    const MaiConversationScope scope{{"codex", "owned", nativeThread}, 1};
    int messages = 0, failures = 0;
    source.open(scope, [&](MaiConversationEvent event) {
        if (std::holds_alternative<MaiConversationMessage>(event.body)) ++messages;
        if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body)) {
            QCOMPARE(failure->code, std::string("source_resync_required"));
            ++failures;
        }
    });
    // Deliberately withhold the host event loop while a real item is being
    // projected. A lost delivery must invalidate even its pending result.
    for (int i = 0; i < 12; ++i) runtime.eventReady(bytes);
    QCOMPARE(failures, 1);
    QTest::qWait(100);
    QCOMPARE(messages, 0);
    source.dispatch({scope, "owned-after-overflow", MaiConversationSend{"Owned", {}, {}}});
    QCOMPARE(failures, 2);
    source.open({{"codex", "owned", nativeThread}, 2}, [&](MaiConversationEvent event) {
        QCOMPARE(event.scope.generation, std::uint64_t(2));
        if (std::holds_alternative<MaiConversationMessage>(event.body)) ++messages;
    });
    packet.remove("owned_padding");
    runtime.eventReady(QJsonDocument(packet).toJson(QJsonDocument::Compact));
    QTRY_COMPARE_WITH_TIMEOUT(messages, 1, 5000);
}
void DesktopCodexRuntimeTest::nativeResyncFailureInvalidatesLaterCoreEvents() {
    QFile fixture(QStringLiteral(MAICHAT_CODEX_MESSAGE_FIXTURE));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto packets = QJsonDocument::fromJson(fixture.readAll()).array();
    const auto nativeThread = packets.first().toObject().value("thread_id").toString();
    DesktopCodexRuntime runtime({});
    DesktopCodexConversationSource source(runtime, "owned", nativeThread.toStdString());
    const MaiConversationScope scope{{"codex", "owned", nativeThread.toStdString()}, 1};
    int failures = 0, snapshots = 0, completed = 0;
    source.open(scope, [&](MaiConversationEvent event) {
        if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body)) {
            QCOMPARE(failure->code, std::string("source_resync_required"));
            ++failures;
        }
        if (std::holds_alternative<MaiConversationMessage>(event.body)) ++snapshots;
        if (std::holds_alternative<MaiConversationTurnOutcome>(event.body)) ++completed;
    });
    // The SDK emits this actual scalar error envelope when bounded serialization
    // cannot deliver an original Core item. A later task_complete cannot repair
    // that missing transcript, so it must not turn this into successful delivery.
    runtime.eventReady(QJsonDocument(QJsonObject{{"kind", "error"},
                                                 {"thread_id", nativeThread},
                                                 {"sequence", 1},
                                                 {"request_id", ""},
                                                 {"payload", "native_event_too_large_resync_required"}})
                           .toJson());
    for (const auto& packet : packets) runtime.eventReady(QJsonDocument(packet.toObject()).toJson());
    QTRY_COMPARE_WITH_TIMEOUT(failures, 1, 5000);
    QTest::qWait(100);
    QCOMPARE(snapshots, 0);
    QCOMPARE(completed, 0);
    source.dispatch({scope, "owned-after-native-gap", MaiConversationSend{"Owned", {}, {}}});
    QCOMPARE(failures, 2);
}
void DesktopCodexRuntimeTest::historyResultDoesNotCrossReopen() {
    QFile fixture(
        QFileInfo(QStringLiteral(MAICHAT_CODEX_MESSAGE_FIXTURE)).dir().filePath("owned_codex_history_events.json"));
    QVERIFY(fixture.open(QIODevice::ReadOnly));
    const auto packets = QJsonDocument::fromJson(fixture.readAll()).array();
    QVERIFY(!packets.isEmpty());
    const auto owner = packets.first().toObject().value("thread_id").toString().toStdString();
    DesktopCodexRuntime runtime({});
    DesktopCodexConversationSource source(runtime, "owned", owner);
    int oldPages = 0, currentPages = 0;
    source.open({{"codex", "owned", owner}, 1}, [&](MaiConversationEvent event) {
        if (std::holds_alternative<MaiConversationHistoryResult>(event.body)) ++oldPages;
    });
    for (const auto& packet : packets) runtime.eventReady(QJsonDocument(packet.toObject()).toJson());
    source.close();
    source.open({{"codex", "owned", owner}, 2}, [&](MaiConversationEvent event) {
        QCOMPARE(event.scope.generation, std::uint64_t(2));
        if (std::holds_alternative<MaiConversationHistoryResult>(event.body)) ++currentPages;
    });
    QTest::qWait(30);
    QCOMPARE(oldPages, 0);
    QCOMPARE(currentPages, 0);
    runtime.eventReady(QJsonDocument(packets.first().toObject()).toJson());
    QTRY_COMPARE_WITH_TIMEOUT(currentPages, 1, 5000);
}
QTEST_GUILESS_MAIN(DesktopCodexRuntimeTest)
#include "DesktopCodexRuntimeTest.moc"
