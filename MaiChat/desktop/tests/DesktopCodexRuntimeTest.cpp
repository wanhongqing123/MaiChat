#include "agent/DesktopCodexRuntime.h"
#include "agent/DesktopCodexConversationSource.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/RemoteIMToolCardWidget.h"
#include <QLabel>
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include "markdown/MarkdownLabel.h"
#include <QPushButton>
#include <QPlainTextEdit>
#include <condition_variable>
#include <mutex>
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
    void transcriptResyncFailureStillRoutesAnExplicitStop();
    void reopeningAnActiveThreadKeepsTextGeneratedWhileAway();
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
    QTest::addColumn<bool>("requestQuestion");
    QTest::addColumn<bool>("localEnvironment");
    QTest::addColumn<bool>("requestApproval");
    QTest::newRow("direct-host-credential") << false << false << false << false;
    QTest::newRow("401-refresh-through-host-only") << true << false << false << false;
    QTest::newRow("original-live-question-through-neutral-source") << false << true << false << false;
    QTest::newRow("normal-bundled-local-environment") << false << false << true << false;
    QTest::newRow("original-approval-through-shared-ui") << false << false << true << true;
}
void DesktopCodexRuntimeTest::actualModuleProjectsHostAuthenticatedSupplierAnswer() {
    QFETCH(bool, recoverAfterUnauthorized);
    QFETCH(bool, requestQuestion);
    QFETCH(bool, localEnvironment);
    QFETCH(bool, requestApproval);
    const auto helper = qEnvironmentVariable("MAICHAT_CODEX_TEST_HELPER");
    if (localEnvironment && helper.isEmpty()) QSKIP("Requires the real bundled owned executor helper");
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
            body.value("model").toString() != "owned-qt-model" ||
            body.value("reasoning").toObject().value("effort").toString() != "high" || rawBody.contains("owned-qt-supplier-key") ||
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
        if (requestApproval && index == 0) {
#ifdef Q_OS_WIN
            const auto command = QStringLiteral("Write-Output 'Owned approved execution'");
#else
            const auto command = QStringLiteral("printf 'Owned approved execution'");
#endif
            const QJsonObject arguments{{"cmd", command},
                                        {"login", false},
                                        {"sandbox_permissions", "require_escalated"},
                                        {"justification", "Owned shared approval control"},
                                        {"max_output_tokens", 64}};
            const QJsonObject item{
                {"type", "function_call"},
                {"id", "owned-qt-approval-item"},
                {"call_id", "owned-qt-approval-call"},
                {"name", "exec_command"},
                {"arguments", QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Compact))}};
            QByteArray stream;
            for (const auto& event :
                 QJsonArray{QJsonObject{{"type", "response.created"},
                                        {"response", QJsonObject{{"id", "owned-approval-response"}}}},
                            QJsonObject{{"type", "response.output_item.done"}, {"item", item}},
                            QJsonObject{{"type", "response.completed"},
                                        {"response", QJsonObject{{"id", "owned-approval-response"}}}}})
                stream += "data: " + QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + "\n\n";
            response.set_content(stream.toStdString(), "text/event-stream");
            return;
        }
        if (requestApproval && !rawBody.contains("Owned approved execution")) correctRequest.store(false);
        if (requestQuestion && index == 0) {
            const QJsonObject field{
                {"id", "owned-field"},
                {"header", "Owned"},
                {"question", "Choose an owned option"},
                {"options", QJsonArray{QJsonObject{{"label", "Owned A"}, {"description", "First"}},
                                       QJsonObject{{"label", "Owned B"}, {"description", "Second"}}}}};
            const QJsonObject item{
                {"type", "function_call"},
                {"id", "owned-ask-item"},
                {"call_id", "owned-ask-call"},
                {"name", "request_user_input"},
                {"arguments",
                 QString::fromUtf8(
                     QJsonDocument(QJsonObject{{"questions", QJsonArray{field}}}).toJson(QJsonDocument::Compact))}};
            QByteArray stream;
            for (const auto& event :
                 QJsonArray{QJsonObject{{"type", "response.created"},
                                        {"response", QJsonObject{{"id", "owned-question-response"}}}},
                            QJsonObject{{"type", "response.output_item.done"}, {"item", item}},
                            QJsonObject{{"type", "response.completed"},
                                        {"response", QJsonObject{{"id", "owned-question-response"}}}}})
                stream += "data: " + QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + "\n\n";
            response.set_content(stream.toStdString(), "text/event-stream");
            return;
        }
        if (requestQuestion && !rawBody.contains("Owned B")) correctRequest.store(false);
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
    if (!localEnvironment) {
        QFile environments(home.filePath("environments.toml"));
        QVERIFY(environments.open(QIODevice::WriteOnly));
        environments.write("default=\"none\"\ninclude_local=false\n");
        environments.close();
    }
    QFile config(home.filePath("config.toml"));
    QVERIFY(config.open(QIODevice::WriteOnly));
    config.write(
        "approval_policy=\"on-request\"\napprovals_reviewer=\"user\"\n[features]\nrespect_system_proxy=false\n");
    config.close();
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
    QJsonObject nativeOptions{{"storage_directory", home.path()},
                              {"workspace", workspace.path()},
                              {"account_generation", 88},
                              {"model", QJsonObject{{"id", "owned-qt-model"},
                                                    {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)},
                                                    {"wire_api", "responses"},
                                                    {"reasoning_effort", "high"}, {"context_window", 1048576}}}};
    if (localEnvironment) nativeOptions.insert("helper_executable", helper);
    QVERIFY(runtime->start(nativeOptions, credentials));
    QTRY_VERIFY_WITH_TIMEOUT(!eventOfKind("ready").isEmpty(), 15000);
    QVERIFY(runtime->dispatch({{"command", "start"}, {"request_id", "owned-start"}}));
    QTRY_VERIFY_WITH_TIMEOUT(!eventOfKind("session_started").isEmpty(), 15000);
    const auto nativeThread = eventOfKind("session_started").value("thread_id").toString().toStdString();
    DesktopCodexConversationSource source(*runtime, "owned", nativeThread);
    const MaiConversationScope scope{{"codex", "owned", nativeThread}, 88};
    bool answer = false, completed = false;
    std::string receiptMessage, userMessage;
    std::vector<MaiConversationHistoryResult> historyPages;
    MaiConversationQuestion question;
    bool questionClosed = false, approvalClosed = false;
    MaiConversationApproval approval;
    std::vector<MaiConversationToolPage> toolPages;
    MaiConversationMessage originalTool;
    std::unique_ptr<ConversationSourceView> approvalUi;
    if (requestApproval) {
        approvalUi = std::make_unique<ConversationSourceView>();
        approvalUi->resize(900, 700);
        approvalUi->show();
        approvalUi->setSource(std::make_shared<DesktopCodexConversationSource>(*runtime, "owned", nativeThread),
                              {"codex", "owned", nativeThread});
    }
    source.open(scope, [&](MaiConversationEvent event) {
        if (const auto* value = std::get_if<MaiConversationApproval>(&event.body)) approval = *value;
        if (const auto* closed = std::get_if<MaiConversationApprovalRemoved>(&event.body))
            approvalClosed |= closed->permissionId == approval.permissionId;
        if (const auto* q = std::get_if<MaiConversationQuestion>(&event.body)) question = *q;
        if (const auto* closed = std::get_if<MaiConversationQuestionRemoved>(&event.body))
            questionClosed |= closed->questionId == question.questionId;
        if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) historyPages.push_back(*page);
        if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
            QCOMPARE(receipt->requestId, std::string("owned-input"));
            receiptMessage = receipt->messageId;
        }
        if (const auto* page = std::get_if<MaiConversationToolPage>(&event.body)) toolPages.push_back(*page);
        if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
            for (const auto& part : message->parts)
                if (part.kind == MaiConversationPartKind::Tool) originalTool = *message;
            answer |= message->id == "owned-qt-answer" && !message->parts.empty() &&
                      message->parts.front().text == "Owned Qt supplier answer";
            if (message->role == MaiConversationRole::User) userMessage = message->id;
        }
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body))
            completed |= outcome->state == MaiConversationTurnState::Completed;
    });
    QTRY_VERIFY_WITH_TIMEOUT(source.capabilities().send, 5000);
    source.dispatch({scope, "owned-input", MaiConversationSend{"Owned Qt prompt", {}, {}}});
    if (requestApproval) {
        QVERIFY(source.capabilities().approvals);
        QTRY_VERIFY_WITH_TIMEOUT(!approval.permissionId.empty(), 15000);
        QVERIFY(approval.permissionId != "owned-qt-approval-call");
        QTRY_VERIFY_WITH_TIMEOUT(approvalUi->findChild<QPushButton*>("approvalApproveOnceButton"), 15000);
        auto* details = approvalUi->findChild<QPlainTextEdit*>("approvalDescription");
        QVERIFY(details && details->isReadOnly());
        QVERIFY(details->toPlainText().contains("Owned approved execution"));
        if (const auto capture = qEnvironmentVariable("MAICHAT_OWNED_APPROVAL_UI_CAPTURE"); !capture.isEmpty())
            QVERIFY(approvalUi->grab().save(capture));
        approvalUi->findChild<QPushButton*>("approvalApproveOnceButton")->click();
        QTRY_VERIFY_WITH_TIMEOUT(approvalClosed, 15000);
    }
    if (requestQuestion) {
        QVERIFY(source.capabilities().questions);
        QTRY_VERIFY_WITH_TIMEOUT(!question.questionId.empty(), 15000);
        QVERIFY(question.questionId != "owned-ask-call");
        QCOMPARE(question.fields.size(), std::size_t(1));
        QCOMPARE(question.fields.front().id, std::string("owned-field"));
        source.dispatch({scope, "owned-answer", MaiConversationQuestionAnswer{question.questionId, {{"Owned B"}}}});
        QTRY_VERIFY_WITH_TIMEOUT(questionClosed, 15000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(completed, 20000);
    QVERIFY(answer);
    QVERIFY(!receiptMessage.empty());
    QCOMPARE(receiptMessage, userMessage);
    QVERIFY(correctRequest.load());
    QVERIFY(acquisitions.load() > 0);
    QCOMPARE(modelRequests.load(), recoverAfterUnauthorized || requestQuestion || requestApproval ? 2 : 1);
    QCOMPARE(refreshes.load(), recoverAfterUnauthorized ? 1 : 0);
    if (!requestQuestion && !requestApproval && qEnvironmentVariableIsSet("MAICHAT_CODEX_TEST_EXPECT_HISTORY")) {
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
    if (requestApproval) {
        QVERIFY(source.capabilities().toolDetails);
        QVERIFY(!originalTool.id.empty() && !originalTool.turnId.empty());
        MaiConversationToolRead read;
        read.messageId = originalTool.id;
        read.partId = originalTool.parts.front().id;
        read.turnId = originalTool.turnId;
        read.field = MaiConversationToolField::Output;
        source.dispatch({scope, "owned-explicit-output", read});
        QTRY_COMPARE_WITH_TIMEOUT(toolPages.size(), std::size_t(1), 5000);
        QCOMPARE(toolPages.front().messageId, originalTool.id);
        QVERIFY(toolPages.front().text.find("Owned approved execution") != std::string::npos);
        QCOMPARE(modelRequests.load(), 2);
        auto* card = approvalUi->findChild<RemoteIMToolCardWidget*>();
        QVERIFY(card);
        card->setExpanded(true);
        QPushButton* output = nullptr;
        for (auto* button : card->findChildren<QPushButton*>("remoteAgentToolFieldMore"))
            if (button->property("detailField").toString() == "output") output = button;
        QVERIFY(output && output->isEnabled());
        output->click();
        const auto visibleOutput = [&] {
            for (auto* label : card->findChildren<QLabel*>("remoteAgentToolFieldText"))
                if (label->property("detailField").toString() == "output" && label->text().contains("Owned approved execution")) return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(visibleOutput(), 5000);
        if (const auto capture = qEnvironmentVariable("MAICHAT_OWNED_TOOL_UI_CAPTURE"); !capture.isEmpty())
            QVERIFY(approvalUi->grab().save(capture));
    }
    if (!requestApproval && !requestQuestion && !recoverAfterUnauthorized && !localEnvironment) {
        QTemporaryDir otherHome;
        QVERIFY(otherHome.isValid());
        QFile environments(otherHome.filePath("environments.toml"));
        QVERIFY(environments.open(QIODevice::WriteOnly));
        environments.write("default=\"none\"\ninclude_local=false\n");
        environments.close();
        DesktopCodexBackend::Configuration otherOwner;
        otherOwner.account = "another-owned-account";
        otherOwner.libraryPath = library;
        otherOwner.options = nativeOptions;
        otherOwner.options.insert("storage_directory", otherHome.path());
        otherOwner.options.insert("account_generation", 89);
        otherOwner.credentials = std::make_shared<MaiCodexCredentialBridge>(89,
            [] { return std::string("owned-unused-other-account"); },
            [](bool, const std::atomic<bool>&) { return false; });
        auto separate = std::make_unique<DesktopCodexBackend>(std::move(otherOwner));
        QSignalSpy listed(separate.get(), &DesktopCodexBackend::sessionsChanged);
        QSignalSpy errors(separate.get(), &DesktopCodexBackend::failed);
        separate->start();
        QTRY_VERIFY_WITH_TIMEOUT(!listed.isEmpty() || !errors.isEmpty(), 15000);
        QCOMPARE(errors.size(), 0);
        QVERIFY(separate->isReady());
        // Both roots are still alive. A temporary codex_home alone must not
        // let inherited CODEX_SQLITE_HOME expose A's committed thread to B.
        for (const auto& session : separate->sessions())
            QVERIFY2(session.id != nativeThread, "another account observed the original thread");
        QVERIFY(separate->sessions().empty());
        separate.reset();
        QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
        QCOMPARE(modelRequests.load(), 1);
    }
    QVERIFY(legacy.open(QIODevice::ReadOnly));
    QCOMPARE(legacy.readAll(), poison);
    legacy.close();
    source.close();
    runtime.reset();
    QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
    // Recreate the account backend, not just its visible transcript. Catalog and
    // replay come from the original durable store; no second model request or
    // history copied from this view is involved.
    auto freshCredentials = std::make_shared<MaiCodexCredentialBridge>(
        88, [] { return std::string("owned-unused-on-history-read"); },
        [](bool, const std::atomic<bool>& cancel) { return !cancel.load(); });
    DesktopCodexBackend::Configuration owner;
    owner.account = "owned";
    owner.libraryPath = library;
    owner.credentials = freshCredentials;
    owner.options = nativeOptions;
    auto backend = std::make_unique<DesktopCodexBackend>(std::move(owner));
    QCOMPARE(backend->configuredModel(), QStringLiteral("owned-qt-model"));
    QSignalSpy catalog(backend.get(), &DesktopCodexBackend::sessionsChanged);
    QSignalSpy restored(backend.get(), &DesktopCodexBackend::sessionReady);
    QSignalSpy backendErrors(backend.get(), &DesktopCodexBackend::failed);
    backend->start();
    QTRY_VERIFY_WITH_TIMEOUT(catalog.size() > 0, 15000);
    const auto containsOriginal = [&] {
        for (const auto& session : backend->sessions())
            if (session.id == nativeThread) return true;
        return false;
    };
    QVERIFY(containsOriginal());
    QVERIFY(backend->resumeSession(QString::fromStdString(nativeThread)));
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 15000);
    QCOMPARE(restored.front().front().toString().toStdString(), nativeThread);
    ConversationSourceView sharedView;
    sharedView.setSource(backend->source(QString::fromStdString(nativeThread)), {"codex", "owned", nativeThread});
    const auto hasOriginalAnswer = [&] {
        for (auto* widget : sharedView.findChildren<QWidget*>())
            if (auto* row = dynamic_cast<ConversationMessageView*>(widget))
                if (row->logicalMessageId() == "owned-qt-answer") return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(hasOriginalAnswer(), 10000);
    QCOMPARE(backendErrors.size(), 0);
    QCOMPARE(modelRequests.load(), recoverAfterUnauthorized || requestQuestion || requestApproval ? 2 : 1);
    sharedView.detachSource();
    backend.reset();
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
void DesktopCodexRuntimeTest::transcriptResyncFailureStillRoutesAnExplicitStop() {
    DesktopCodexRuntime runtime({});
    DesktopCodexConversationSource source(runtime, "owned", "thread");
    const MaiConversationScope scope{{"codex", "owned", "thread"}, 1};
    std::vector<std::string> failures;
    source.open(scope, [&](MaiConversationEvent event) {
        if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body)) failures.push_back(failure->code);
    });
    runtime.errorCode(QStringLiteral("owned_delivery_failure"));
    source.dispatch({scope, "owned-send", MaiConversationSend{"Owned", {}, {}}});
    QCOMPARE(failures.back(), std::string("source_resync_required"));
    source.dispatch({scope, "owned-stop", MaiConversationInterrupt{}});
    // This runtime has no native handle: reaching its not-queued result proves
    // Stop passed the failed-transcript gate. Real Core cancellation is covered
    // separately by the live-question Stop control, never faked here.
    QCOMPARE(failures.back(), std::string("not_queued"));
}
void DesktopCodexRuntimeTest::reopeningAnActiveThreadKeepsTextGeneratedWhileAway() {
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires an explicitly prepared owned native library");
    struct Gate {
        std::mutex mutex;
        std::condition_variable changed;
        int allowed = 1, written = 0;
    } gate;
    const auto allow = [&](int stage) {
        {
            std::lock_guard<std::mutex> lock(gate.mutex);
            gate.allowed = stage;
        }
        gate.changed.notify_all();
    };
    std::atomic<int> requests{0};
    httplib::Server server;
    server.Post("/v1/responses", [&](const httplib::Request&, httplib::Response& response) {
        ++requests;
        auto stage = std::make_shared<int>(0);
        response.set_chunked_content_provider("text/event-stream", [&, stage](std::size_t, httplib::DataSink& sink) {
            const int next = ++*stage;
            {
                std::unique_lock<std::mutex> lock(gate.mutex);
                if (!gate.changed.wait_for(lock, std::chrono::seconds(20), [&] { return gate.allowed >= next; }))
                    return false;
            }
            QJsonArray events;
            if (next == 1) {
                events = {QJsonObject{{"type", "response.created"},
                                      {"response", QJsonObject{{"id", "owned-stream-response"}}}},
                          QJsonObject{{"type", "response.output_item.added"},
                                      {"output_index", 0},
                                      {"item", QJsonObject{{"id", "owned-stream-item"},
                                                           {"type", "message"},
                                                           {"role", "assistant"},
                                                           {"content", QJsonArray{}}}}},
                          QJsonObject{{"type", "response.output_text.delta"},
                                      {"item_id", "owned-stream-item"},
                                      {"output_index", 0},
                                      {"content_index", 0},
                                      {"delta", "Owned prefix "}}};
            } else if (next == 2) {
                events = {QJsonObject{{"type", "response.output_text.delta"},
                                      {"item_id", "owned-stream-item"},
                                      {"output_index", 0},
                                      {"content_index", 0},
                                      {"delta", "middle "}}};
            } else {
                events = {QJsonObject{{"type", "response.output_text.delta"},
                                      {"item_id", "owned-stream-item"},
                                      {"output_index", 0},
                                      {"content_index", 0},
                                      {"delta", "tail"}},
                          QJsonObject{{"type", "response.output_item.done"},
                                      {"item", QJsonObject{{"id", "owned-stream-item"},
                                                           {"type", "message"},
                                                           {"role", "assistant"},
                                                           {"content", QJsonArray{QJsonObject{
                                                                           {"type", "output_text"},
                                                                           {"text", "Owned prefix middle tail"}}}}}}},
                          QJsonObject{{"type", "response.completed"},
                                      {"response", QJsonObject{{"id", "owned-stream-response"}}}}};
            }
            QByteArray bytes;
            for (const auto& event : events)
                bytes += "data: " + QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + "\n\n";
            const bool written = sink.write(bytes.constData(), std::size_t(bytes.size()));
            {
                std::lock_guard<std::mutex> lock(gate.mutex);
                gate.written = next;
            }
            if (next == 3) sink.done();
            return written;
        });
    });
    const auto port = server.bind_to_any_port("127.0.0.1");
    QVERIFY(port > 0);
    std::thread worker([&] { server.listen_after_bind(); });
    const auto stopServer = qScopeGuard([&] {
        allow(3);
        server.stop();
        worker.join();
    });
    QTemporaryDir home, workspace;
    QVERIFY(home.isValid() && workspace.isValid());
    QFile environments(home.filePath("environments.toml"));
    QVERIFY(environments.open(QIODevice::WriteOnly));
    environments.write("default=\"none\"\ninclude_local=false\n");
    environments.close();
    QFile config(home.filePath("config.toml"));
    QVERIFY(config.open(QIODevice::WriteOnly));
    config.write("[features]\nrespect_system_proxy=false\n");
    config.close();
    DesktopCodexBackend::Configuration owner;
    owner.libraryPath = library;
    owner.account = "owned";
    owner.credentials = std::make_shared<MaiCodexCredentialBridge>(
        123, [] { return std::string("owned-stream-key"); },
        [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); });
    owner.options = {{"storage_directory", home.path()},
                     {"workspace", workspace.path()},
                     {"account_generation", 123},
                     {"model", QJsonObject{{"id", "owned-model"},
                                           {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)},
                                           {"wire_api", "responses"}}}};
    auto backend = std::make_unique<DesktopCodexBackend>(std::move(owner));
    std::shared_ptr<MaiConversationSource> observer;
    const auto cleanup = qScopeGuard([&] {
        allow(3);
        if (observer) observer->close();
        backend.reset();
        QElapsedTimer timer;
        timer.start();
        while (DesktopCodexRuntime::pendingShutdownCount() && timer.elapsed() < 15000) QTest::qWait(10);
        if (DesktopCodexRuntime::pendingShutdownCount()) {
            home.setAutoRemove(false);
            workspace.setAutoRemove(false);
        }
    });
    QSignalSpy started(backend.get(), &DesktopCodexBackend::sessionReady);
    backend->start();
    QTRY_VERIFY_WITH_TIMEOUT(backend->isReady(), 15000);
    QVERIFY(backend->createSession());
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 15000);
    const auto a = started.front().front().toString();
    observer = backend->source(a);
    MaiConversationBinding observing;
    const auto observingScope = observing.activate({"codex", "owned", a.toStdString()});
    bool middleObserved = false;
    observer->open(observingScope, [&](MaiConversationEvent event) {
        if (const auto* delta = std::get_if<MaiConversationTextDelta>(&event.body))
            middleObserved |= delta->text.find("middle") != std::string::npos;
    });
    ConversationSourceView view;
    view.resize(900, 700);
    view.show();
    view.setSource(backend->source(a), {"codex", "owned", a.toStdString()});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    editor->setPlainText("Owned stream prompt");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    const auto body = [&]() -> MarkdownLabel* {
        for (auto* widget : view.findChildren<QWidget*>())
            if (auto* row = dynamic_cast<ConversationMessageView*>(widget))
                if (row->logicalMessageId() == "owned-stream-item")
                    return row->findChild<MarkdownLabel*>("messageMarkdownView");
        return nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(body() && body()->markdown() == "Owned prefix ", 15000);
    QVERIFY(backend->createSession());
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 2, 15000);
    const auto b = started.back().front().toString();
    QVERIFY(a != b);
    view.setSource(backend->source(b), {"codex", "owned", b.toStdString()});
    allow(2);
    QTRY_VERIFY_WITH_TIMEOUT(middleObserved, 15000);
    QVERIFY(backend->resumeSession(a));
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 3, 15000);
    view.setSource(backend->source(a), {"codex", "owned", a.toStdString()});
    const auto hasAwayText = [&] { return body() && body()->markdown() == "Owned prefix middle "; };
    QTest::qWait(250);
    if (const auto capture = qEnvironmentVariable("MAICHAT_OWNED_STREAM_REOPEN_CAPTURE"); !capture.isEmpty())
        QVERIFY(view.grab().save(capture));
    QTRY_VERIFY_WITH_TIMEOUT(hasAwayText(), 1500);
    allow(3);
    QTRY_VERIFY_WITH_TIMEOUT(body() && body()->markdown() == "Owned prefix middle tail", 15000);
    QCOMPARE(requests.load(), 1);
}
QTEST_MAIN(DesktopCodexRuntimeTest)
#include "DesktopCodexRuntimeTest.moc"
