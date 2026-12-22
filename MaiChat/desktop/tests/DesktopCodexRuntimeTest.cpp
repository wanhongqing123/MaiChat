#include "agent/DesktopCodexRuntime.h"
#include "agent/DesktopAgentIdentity.h"
#include "agent/DesktopCodexConversationSource.h"
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopSessionAttachments.h"
#include "agent/RemoteIMToolCardWidget.h"
#include <QLabel>
#include <QProgressBar>
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include "markdown/MarkdownLabel.h"
#include <QPushButton>
#include <QRegularExpression>
#include <QClipboard>
#include <QApplication>
#include <QPlainTextEdit>
#include <algorithm>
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
    void exerciseOwnedStream(bool overload, bool advice, int statusCode = 0, QString expected = {});
    Q_OBJECT
public:
    static void initMain() {
        if (!configureDesktopAgentIdentity("test")) qFatal("Failed to initialize owned identity");
    }
private slots:
    void routedCredentialsRemainAliveUntilCanceledAcquisitionRetires();
    void actualModuleDeliversAndRetiresAfterOwnerDeletion();
    void sourceRejectsOldActivationAndSurvivesConsumerDeletion();
    void sourceHandlesRuntimeOwnerDeletion();
    void actualModuleProjectsHostAuthenticatedSupplierAnswer_data();
    void actualModuleProjectsHostAuthenticatedSupplierAnswer();
    void nativeFileApprovalIsScopedAndRevocable();
    void sourceDrainsLargeBacklogInOrder();
    void nativeResyncFailureInvalidatesLaterCoreEvents();
    void historyResultDoesNotCrossReopen();
    void importedImagesStayScopedAcrossLiveAndHistory();
    void transcriptResyncFailureStillRoutesAnExplicitStop();
    void reopeningAnActiveThreadKeepsTextGeneratedWhileAway();
    void sharedWorkspaceBurstKeepsBothSessionsUsable() { exerciseOwnedStream(false,true); }
    void openAiRouteFailure_data();
    void openAiRouteFailure();
    void nativeOverloadFinishesOrResumes_data();
    void nativeOverloadFinishesOrResumes();
};
void DesktopCodexRuntimeTest::routedCredentialsRemainAliveUntilCanceledAcquisitionRetires() {
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires explicitly prepared owned native library");
    auto loading = QtConcurrent::run([library] {
        Loaded value;
        value.module = DesktopCodexModule::load(library, &value.error);
        return value;
    });
    QTRY_VERIFY_WITH_TIMEOUT(loading.isFinished(), 15000);
    const auto loaded = loading.result();
    QVERIFY2(loaded.module, qPrintable(loaded.error));
    if (!loaded.module->api().createRouted) QSKIP("No routed extension in this prepared library");
    QTemporaryDir home, workspace;
    QVERIFY(home.isValid() && workspace.isValid());
    QFile env(home.filePath("environments.toml"));
    QVERIFY(env.open(QIODevice::WriteOnly));
    env.write("default=\"none\"\ninclude_local=false\n");
    env.close();
    std::atomic<bool> entered{false}, returned{false};
    auto blocked = std::make_shared<MaiCodexCredentialBridge>(
        42, [] { return std::string(); },
        [&](bool, const std::atomic<bool>& canceled) {
            entered.store(true);
            while (!canceled.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            returned.store(true);
            return false;
        });
    auto unused = std::make_shared<MaiCodexCredentialBridge>(
        42, [] { return std::string(); }, [](bool, const std::atomic<bool>&) { return false; });
    const std::weak_ptr<MaiCodexCredentialBridge> weakBlocked = blocked, weakUnused = unused;
    auto runtime = std::make_unique<DesktopCodexRuntime>(loaded.module);
    const auto cleanup = qScopeGuard([&] {
        runtime.reset();
        QElapsedTimer timer;
        timer.start();
        while (DesktopCodexRuntime::pendingShutdownCount() && timer.elapsed() < 15000) QTest::qWait(10);
        if (DesktopCodexRuntime::pendingShutdownCount()) {
            home.setAutoRemove(false);
            workspace.setAutoRemove(false);
        }
    });
    QSignalSpy events(runtime.get(), &DesktopCodexRuntime::eventReady);
    QVERIFY(runtime->startRouted({{"storage_directory", home.path()},
                                  {"workspace", workspace.path()},
                                  {"account_generation", 42},
                                  {"credential_binding", "owned-blocked"},
                                  {"model", QJsonObject{{"id", "owned-blocked-model"},
                                                        {"base_url", "http://127.0.0.1:1/v1"},
                                                        {"wire_api", "responses"}}}},
                                 {{"owned-blocked", blocked}, {"owned-unused", unused}}));
    blocked.reset();
    unused.reset();
    const auto thread = [&] {
        for (const auto& event : events) {
            const auto value = QJsonDocument::fromJson(event.front().toByteArray()).object();
            if (value.value("kind").toString() == "session_started") return value.value("thread_id").toString();
        }
        return QString();
    };
    const auto ready = [&] {
        for (const auto& event : events)
            if (QJsonDocument::fromJson(event.front().toByteArray()).object().value("kind").toString() == "ready")
                return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(ready() || entered.load(), 15000);
    if (!entered.load()) {
        QVERIFY(runtime->dispatch({{"command", "start"}, {"request_id", "owned-blocked-start"}}));
        QTRY_VERIFY_WITH_TIMEOUT(!thread().isEmpty() || entered.load(), 10000);
        if (!entered.load())
            QVERIFY(runtime->dispatch({{"command", "send"},
                                       {"request_id", "owned-blocked-input"},
                                       {"thread_id", thread()},
                                       {"text", "Owned cancellation control"}}));
    }
    QTRY_VERIFY_WITH_TIMEOUT(entered.load(), 10000);
    QVERIFY(!weakBlocked.expired() && !weakUnused.expired());
    runtime->close();
    runtime.reset();
    QTRY_VERIFY_WITH_TIMEOUT(returned.load(), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
    QTRY_VERIFY(weakBlocked.expired() && weakUnused.expired());
}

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
void DesktopCodexRuntimeTest::nativeFileApprovalIsScopedAndRevocable() {
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    const auto helper = qEnvironmentVariable("MAICHAT_CODEX_TEST_HELPER");
    if (library.isEmpty() || helper.isEmpty()) QSKIP("Requires native engine and executor");
    auto loading = QtConcurrent::run([library] {
        Loaded result;
        result.module = DesktopCodexModule::load(library, &result.error);
        return result;
    });
    QTRY_VERIFY_WITH_TIMEOUT(loading.isFinished(), 15000);
    const auto loaded = loading.result();
    QVERIFY2(loaded.module, qPrintable(loaded.error));
    QTemporaryDir home, workspace;
    QVERIFY(home.isValid() && workspace.isValid());
    // The original command handler recognizes apply_patch and requests an
    // actual Core file grant. Never invoke a user shell or read user files.
    httplib::Server server;
    std::atomic<int> requests{0};
    server.Post("/v1/responses", [&](const httplib::Request&, httplib::Response& response) {
        const int index = requests++;
        const int step = index / 2;
        const auto id = QString::number(index);
        QJsonObject item{{"id", "item-" + id}};
        if (index % 2 == 0) {
            const auto diff = step == 0 ? QStringLiteral("*** Add File: owned.txt\n+0")
                : QStringLiteral("*** Update File: owned.txt\n@@\n-%1\n+%2").arg(step - 1).arg(step);
            const auto cmd = QStringLiteral("apply_patch <<'PATCH'\n*** Begin Patch\n%1\n*** End Patch\nPATCH").arg(diff);
            const QJsonObject args{{"cmd", cmd}, {"login", false}};
            item.insert("type", "function_call");
            item.insert("name", "exec_command");
            item.insert("call_id", "call-" + id);
            item.insert("arguments", QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
        } else {
            item.insert("type", "message");
            item.insert("role", "assistant");
            item.insert("content", QJsonArray{QJsonObject{{"type", "output_text"}, {"text", "Done"}}});
        }
        QByteArray stream;
        const QJsonObject result{{"id", "response-" + id}};
        for (const auto& event : QJsonArray{QJsonObject{{"type", "response.created"}, {"response", result}},
                                            QJsonObject{{"type", "response.output_item.done"}, {"item", item}},
                                            QJsonObject{{"type", "response.completed"}, {"response", result}}})
            stream += "data: " + QJsonDocument(event.toObject()).toJson(QJsonDocument::Compact) + "\n\n";
        response.set_content(stream.toStdString(), "text/event-stream");
    });
    const auto port = server.bind_to_any_port("127.0.0.1");
    QVERIFY(port > 0);
    std::thread serverThread([&] { server.listen_after_bind(); });
    const auto stopServer = qScopeGuard([&] { server.stop(); serverThread.join(); });
    auto runtime = std::make_unique<DesktopCodexRuntime>(loaded.module);
    QString thread;
    bool ready = false;
    const auto cleanup = qScopeGuard([&] {
        runtime.reset();
        QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
    });
    QVERIFY(runtime->supportsPermissionSettings());
    auto credentials = std::make_shared<MaiCodexCredentialBridge>(
        88, [] { return std::string("owned-local-test"); }, [](bool, const std::atomic<bool>&) { return true; });
    connect(runtime.get(), &DesktopCodexRuntime::eventReady, runtime.get(), [&](const QByteArray& bytes) {
        const auto packet = QJsonDocument::fromJson(bytes).object();
        if (packet["kind"] == "ready") ready = true;
        if (packet["kind"] == "session_started") thread = packet["thread_id"].toString();
    });
    const QJsonObject model{{"id", "owned-model"}, {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)},
                            {"wire_api", "responses"}};
    QVERIFY(runtime->start({{"storage_directory", home.path()}, {"workspace", workspace.path()},
                            {"helper_executable", helper}, {"account_generation", 88}, {"model", model}}, credentials));
    QTRY_VERIFY_WITH_TIMEOUT(ready, 15000);
    QVERIFY(runtime->dispatch({{"command", "start"}, {"request_id", "owned-start"}}));
    QTRY_VERIFY_WITH_TIMEOUT(!thread.isEmpty(), 15000);
    DesktopCodexConversationSource source(*runtime, "owned", thread.toStdString());
    const MaiConversationScope scope{{"codex", "owned", thread.toStdString()}, 1};
    using Policy = MaiConversationPermissionPolicy;
    std::optional<Policy> policy;
    MaiConversationApproval approval;
    int prompts = 0;
    bool complete = false;
    source.open(scope, [&](MaiConversationEvent event) {
        if (const auto* value = std::get_if<MaiConversationPermissionState>(&event.body)) policy = value->policy;
        if (const auto* value = std::get_if<MaiConversationApproval>(&event.body)) {
            approval = *value;
            ++prompts;
        }
        if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body))
            complete = outcome->state == MaiConversationTurnState::Completed;
    });
    QTRY_VERIFY_WITH_TIMEOUT(policy == Policy::Ask, 5000);
    const Policy steps[] = {Policy::Assisted, Policy::Assisted, Policy::Ask, Policy::FullAccess};
    for (int step = 0; step < 4; ++step) {
        const auto id = std::to_string(step);
        if (policy != steps[step]) {
            source.dispatch({scope, "select-" + id, MaiConversationPermissionSelect{steps[step]}});
            QTRY_VERIFY_WITH_TIMEOUT(policy == steps[step], 5000);
        }
        complete = false;
        approval = {};
        source.dispatch({scope, "send-" + id, MaiConversationSend{"Change the owned file"}});
        if (step == 0 || step == 2) {
            QTRY_VERIFY_WITH_TIMEOUT(!approval.permissionId.empty(), 15000);
            using Kind = MaiConversationPermissionChoiceKind;
            const auto kind = step == 0 ? Kind::Remember : Kind::Approve;
            const auto& choices = approval.choices;
            const auto choice = std::find_if(choices.begin(), choices.end(), [kind](auto& c) { return c.kind == kind; });
            QVERIFY(choice != choices.end());
            source.dispatch({scope, "decide-" + id, MaiConversationPermissionDecision{approval.permissionId, choice->key}});
        }
        QTRY_VERIFY_WITH_TIMEOUT(complete, 15000);
        QCOMPARE(prompts, step < 2 ? 1 : 2);
        QFile file(workspace.filePath("owned.txt"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll().trimmed(), QByteArray::number(step));
    }
    QCOMPARE(requests.load(), 8);
}

void DesktopCodexRuntimeTest::actualModuleProjectsHostAuthenticatedSupplierAnswer_data() {
    QTest::addColumn<bool>("recoverAfterUnauthorized");
    QTest::addColumn<bool>("requestQuestion");
    QTest::addColumn<bool>("localEnvironment");
    QTest::addColumn<bool>("requestApproval");
    QTest::addColumn<int>("imageCount");
    QTest::newRow("direct-host-credential") << false << false << false << false << 0;
    QTest::newRow("401-refresh-through-host-only") << true << false << false << false << 0;
    QTest::newRow("original-live-question-through-neutral-source") << false << true << false << false << 0;
    QTest::newRow("normal-bundled-local-environment") << false << false << true << false << 0;
    QTest::newRow("original-approval-through-shared-ui") << false << false << true << true << 0;
    QTest::newRow("routed-host-model-picker") << false << false << false << false << 1;
    QTest::newRow("routed-images-only") << false << false << false << false << 2;
}
void DesktopCodexRuntimeTest::actualModuleProjectsHostAuthenticatedSupplierAnswer() {
    QFETCH(bool, recoverAfterUnauthorized);
    QFETCH(bool, requestQuestion);
    QFETCH(bool, localEnvironment);
    QFETCH(bool, requestApproval);
    QFETCH(int, imageCount);
    const bool routedModels = imageCount > 0;
    const bool captioned = imageCount == 1;
    const auto helper = qEnvironmentVariable("MAICHAT_CODEX_TEST_HELPER");
    if (localEnvironment && helper.isEmpty()) QSKIP("Requires the real bundled owned executor helper");
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires an explicitly prepared owned Codex native library");
#ifdef Q_OS_WIN
    // A packaged test exercises the actual engine and PowerShell, including
    // the no-system-rg case. Only this test process sees the fixture paths.
    const auto parentPath = qgetenv("PATH");
    const auto tools = QDir(QCoreApplication::applicationDirPath()).filePath("connector/codex-path");
    const bool checkRg = requestApproval && (QFileInfo::exists(tools + "/rg.exe") ||
                                              qEnvironmentVariableIsSet("MAICHAT_CODEX_TEST_BUNDLED_RG"));
    if (checkRg) QVERIFY(QFileInfo(tools + "/rg.exe").isExecutable());
#endif
    auto loading = QtConcurrent::run([library] {
        Loaded result;
        result.module = DesktopCodexModule::load(library, &result.error);
        return result;
    });
    QTRY_VERIFY_WITH_TIMEOUT(loading.isFinished(), 15000);
    const auto loaded = loading.result();
    QVERIFY2(loaded.module, qPrintable(loaded.error));
    if (routedModels && !loaded.module->api().createRouted)
        QSKIP("This prepared library has no routed model extension");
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
            body.value("model").toString() != (routedModels ? "owned-qt-model-second" : "owned-qt-model") ||
            body.value("reasoning").toObject().value("effort").toString() != (routedModels ? "low" : "high") ||
            rawBody.contains("owned-qt-supplier-key") || rawBody.contains("owned-qt-refreshed-key") ||
            rawBody.contains("owned-login-poison") || rawBody.contains("owned-env-must-not-be-used"))
            correctRequest.store(false);
        if (routedModels) {
            int gotPixels = 0;
            for (auto item : body["input"].toArray())
                for (auto part : item.toObject()["content"].toArray()) {
                    const auto content = part.toObject();
                    const auto url = content["image_url"].toString();
                    if (content["type"] == "input_image" && url.startsWith("data:image/") &&
                        QByteArray::fromBase64(url.section(',',1).toLatin1()).size() > 20) ++gotPixels;
                }
            qInfo("loopback image present=%d text=%d staged-reference=%d",gotPixels,
                  rawBody.contains("Owned Qt prompt"),rawBody.contains(".maichat/session-attachments"));
            // Core may include its generated LocalImage tag. Never reveal
            // the selected file name or send a path in place of the pixels.
            if (gotPixels != imageCount || rawBody.contains("Owned Qt prompt") != captioned ||
                rawBody.contains("private-original.png") || rawBody.contains("[图片 ×"))
                correctRequest = false;
        }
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
            auto command = QStringLiteral("Write-Output 'Owned approved execution'");
            if (checkRg) {
                const auto dir = QDir::toNativeSeparators(tools).replace("'", "''");
                // With -CommandType, PowerShell can enumerate every matching
                // application. Only the first path wins command resolution.
                command = QStringLiteral(
                    "$dir = '%1'; "
                    "if (($env:Path -split ';')[0] -ne $dir) { throw 'path order' }; "
                    "if ((Get-Command rg.exe -CommandType Application | Select-Object -First 1).Source "
                    "-ne (Join-Path $dir 'rg.exe')) "
                    "{ throw 'unexpected ripgrep' }; "
                    "rg --version; if ($LASTEXITCODE -ne 0) { throw 'rg failed' }; "
                    "Write-Output 'Owned approved execution'").arg(dir);
            }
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
    server.Post("/other/v1/responses", [&](const httplib::Request& request, httplib::Response& response) {
        ++modelRequests;
        const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(request.body)).object();
        if (!routedModels || request.get_header_value("Authorization") != "Bearer owned-qt-other-key" ||
            body.value("model").toString() != "owned-qt-other")
            correctRequest.store(false);
        response.set_content(
            "data: {\"type\":\"response.created\",\"response\":{\"id\":\"owned-other-response\"}}\n\n"
            "data: "
            "{\"type\":\"response.output_item.done\",\"item\":{\"id\":\"owned-other-answer\",\"type\":\"message\","
            "\"role\":\"assistant\",\"content\":[{\"type\":\"output_text\",\"text\":\"Owned other provider "
            "answer\"}]}}\n\n"
            "data: "
            "{\"type\":\"response.completed\",\"response\":{\"id\":\"owned-other-response\",\"usage\":{\"input_"
            "tokens\":0,\"input_tokens_details\":null,\"output_tokens\":0,\"output_tokens_details\":null,\"total_"
            "tokens\":0}}}\n\n",
            "text/event-stream");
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
                                                    {"reasoning_effort", "high"},
                                                    {"context_window", 1048576}}}};
    if (localEnvironment) nativeOptions.insert("helper_executable", helper);
    if (routedModels) {
        auto second = nativeOptions.value("model").toObject();
        second.insert("id", "owned-qt-model-second");
        second.insert("supports_images",true);
        second.insert("reasoning_efforts", QJsonArray{"low", "high"});
        auto other = second;
        other.insert("id", "owned-qt-other");
        other.insert("base_url", QString("http://127.0.0.1:%1/other/v1").arg(port));
        nativeOptions.insert("credential_binding", "owned-provider");
        nativeOptions.insert("model_routes",
                             QJsonArray{QJsonObject{{"credential_binding", "owned-provider"}, {"model", second}},
                                        QJsonObject{{"credential_binding", "owned-other-provider"}, {"model", other}}});
        auto different = std::make_shared<MaiCodexCredentialBridge>(
            88, [] { return std::string("owned-qt-other-key"); },
            [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); });
        QVERIFY(runtime->startRouted(nativeOptions,
                                     {{"owned-provider", credentials}, {"owned-other-provider", different}}));
    } else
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
    if (requestApproval || requestQuestion) {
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
        if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body))
            if (page->requestId == "owned-history-first" || page->requestId == "owned-history-second")
                historyPages.push_back(*page);
        if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
            if (!routedModels)
                QCOMPARE(receipt->requestId, std::string("owned-input"));
            else
                QVERIFY(!receipt->requestId.empty());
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
    std::unique_ptr<ConversationSourceView> modelUi;
    if (routedModels) {
        modelUi = std::make_unique<ConversationSourceView>();
        modelUi->resize(1000, 720);
        modelUi->show();
        auto local = std::make_shared<DesktopCodexConversationSource>(*runtime, "owned", nativeThread);
        local->setImageWorkspace([&workspace] { return workspace.path(); });
        modelUi->enableFileReferences();
        modelUi->setSource(local, {"codex", "owned", nativeThread});
        auto* picker = modelUi->findChild<QPushButton*>("conversationModelPicker");
        auto* effort = modelUi->findChild<QPushButton*>("conversationEffortPicker");
        auto* editor = modelUi->findChild<ComposerTextEdit*>("conversationSourceComposer");
        QVERIFY(picker && effort && editor);
        QTRY_VERIFY_WITH_TIMEOUT(picker->isEnabled() && modelUi->findChildren<QPushButton*>(QRegularExpression("^conversationModelOption-")).size() == 2, 5000);
        editor->setPlainText("Owned draft survives model selection");
        modelUi->findChild<QPushButton*>("conversationSourceMore")->click();
        picker->click();
        auto* pickerOption = modelUi->findChild<QPushButton*>("conversationModelOption-owned-qt-model-second");
        QVERIFY(pickerOption && pickerOption->isVisible());
        pickerOption->click();
        QTRY_VERIFY_WITH_TIMEOUT(picker->isEnabled() && picker->property("selectedValue").toString() == "owned-qt-model-second",
                                 5000);
        modelUi->findChild<QPushButton*>("conversationSourceMore")->click();
        effort->click();
        auto* effortOption = modelUi->findChild<QPushButton*>("conversationEffortOption-low");
        QVERIFY(effortOption && effortOption->isVisible());
        effortOption->click();
        QTRY_VERIFY_WITH_TIMEOUT(effort->isEnabled() && effort->property("selectedValue").toString() == "low", 5000);
        QCOMPARE(editor->toPlainText(), QString("Owned draft survives model selection"));
        QImage picture(160,100,QImage::Format_RGB32);
        picture.fill(Qt::blue);
        if (QGuiApplication::platformName() == "offscreen") {
            QApplication::clipboard()->setImage(picture);
            editor->paste();
        } else {
            const auto file = home.filePath("private-original.png");
            QVERIFY(picture.save(file));
            modelUi->appendFiles({file});
        }
        QTRY_VERIFY(modelUi->findChild<QLabel*>("draftImageThumbnail"));
        if (captioned) {
            editor->setPlainText("Owned Qt prompt");
        } else {
            editor->clear();
            picture.fill(Qt::darkGreen);
            const auto second = home.filePath("private-second.png");
            QVERIFY(picture.save(second));
            modelUi->appendFiles({second});
            QTRY_COMPARE(modelUi->findChildren<QLabel*>("draftImageThumbnail").size(), imageCount);
        }
        auto* send = modelUi->findChild<QPushButton*>("conversationSourceSend");
        QVERIFY(send);
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QTRY_VERIFY_WITH_TIMEOUT(editor->toPlainText().isEmpty(), 5000);
    } else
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
        auto* editor = approvalUi->findChild<ComposerTextEdit*>("conversationSourceComposer");
        QTRY_VERIFY(editor->placeholderText().contains(QStringLiteral("回答")));
        editor->setPlainText("2");
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(questionClosed, 15000);
    }
    QTRY_VERIFY_WITH_TIMEOUT(completed, 20000);
    QVERIFY(answer);
    if (routedModels) {
        if (const auto path = qEnvironmentVariable("MAICHAT_OWNED_MODEL_UI_CAPTURE"); !path.isEmpty())
            QVERIFY(modelUi->grab().save(path));
        // The model receiving pixels does not guarantee that the local row did.
        QTRY_COMPARE_WITH_TIMEOUT(modelUi->findChildren<QLabel*>("messageImageLabel").size(), imageCount, 1500);
        for (auto* label : modelUi->findChildren<QLabel*>("messageImageLabel"))
            QTRY_VERIFY(!label->pixmap().isNull());
        for (auto* label : modelUi->findChildren<MarkdownLabel*>("messageMarkdownView"))
            QVERIFY(!label->markdown().contains("[图片 ×"));
        QVERIFY(runtime->dispatch(
            {{"command", "start"}, {"request_id", "owned-other-start"}, {"model_route", "owned-qt-other"}}));
        const auto otherReady = [&] {
            for (const auto& event : events) {
                const auto value = QJsonDocument::fromJson(event.front().toByteArray()).object();
                if (value.value("kind").toString() == "session_started" &&
                    value.value("request_id").toString() == "owned-other-start")
                    return value;
            }
            return QJsonObject{};
        };
        QTRY_VERIFY_WITH_TIMEOUT(!otherReady().isEmpty(), 5000);
        const auto otherThread = otherReady().value("thread_id").toString().toStdString();
        QVERIFY(otherThread != nativeThread);
        DesktopCodexConversationSource other(*runtime, "owned", otherThread);
        MaiConversationScope otherScope{{"codex", "owned", otherThread}, 89};
        bool finishedOther = false;
        other.open(otherScope, [&](MaiConversationEvent event) {
            if (const auto* end = std::get_if<MaiConversationTurnOutcome>(&event.body))
                finishedOther = end->state == MaiConversationTurnState::Completed;
        });
        QTRY_VERIFY_WITH_TIMEOUT(other.capabilities().send, 5000);
        other.dispatch({otherScope, "owned-other-input", MaiConversationSend{"Owned other provider prompt", {}, {}}});
        QTRY_VERIFY_WITH_TIMEOUT(finishedOther, 15000);
        other.close();
        QVERIFY(correctRequest.load());
    }
    QVERIFY(!receiptMessage.empty());
    QCOMPARE(receiptMessage, userMessage);
    QVERIFY(correctRequest.load());
    QVERIFY(acquisitions.load() > 0);
    QCOMPARE(modelRequests.load(),
             recoverAfterUnauthorized || requestQuestion || requestApproval || routedModels ? 2 : 1);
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
#ifdef Q_OS_WIN
        if (checkRg) {
            QVERIFY(toolPages.front().text.find("ripgrep ") != std::string::npos);
            QCOMPARE(qgetenv("PATH"), parentPath);
        }
#endif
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
                if (label->property("detailField").toString() == "output" &&
                    label->text().contains("Owned approved execution"))
                    return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(visibleOutput(), 5000);
        if (const auto capture = qEnvironmentVariable("MAICHAT_OWNED_TOOL_UI_CAPTURE"); !capture.isEmpty())
            QVERIFY(approvalUi->grab().save(capture));
    }
    if (!requestApproval && !requestQuestion && !recoverAfterUnauthorized && !localEnvironment && !routedModels) {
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
        otherOwner.credentials = std::make_shared<MaiCodexCredentialBridge>(
            89, [] { return std::string("owned-unused-other-account"); },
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
    if (routedModels) {
        owner.credentialRoutes = {
            {"owned-provider", freshCredentials},
            {"owned-other-provider", std::make_shared<MaiCodexCredentialBridge>(
                                         88, [] { return std::string("owned-unused-other-on-history"); },
                                         [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); })}};
    }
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
    if (routedModels) {
        QTRY_COMPARE_WITH_TIMEOUT(sharedView.findChildren<QLabel*>("messageImageLabel").size(), imageCount, 3000);
        for (auto* label : sharedView.findChildren<QLabel*>("messageImageLabel"))
            QTRY_VERIFY(!label->pixmap().isNull());
        for (auto* label : sharedView.findChildren<MarkdownLabel*>("messageMarkdownView"))
            QVERIFY(!label->markdown().contains("[图片 ×"));
        if (const auto path = qEnvironmentVariable("MAICHAT_OWNED_MODEL_UI_CAPTURE"); !path.isEmpty()) {
            sharedView.resize(1000, 800);
            sharedView.show();
            QTest::qWait(60);
            QVERIFY(sharedView.grab().save(path + ".reopened.png"));
        }
        auto* model = sharedView.findChild<QPushButton*>("conversationModelPicker");
        auto* effort = sharedView.findChild<QPushButton*>("conversationEffortPicker");
        QVERIFY(model && effort);
        QTRY_COMPARE_WITH_TIMEOUT(model->property("selectedValue").toString(), QString("owned-qt-model-second"), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(effort->property("selectedValue").toString(), QString("low"), 5000);
    }
    QCOMPARE(backendErrors.size(), 0);
    QCOMPARE(modelRequests.load(),
             recoverAfterUnauthorized || requestQuestion || requestApproval || routedModels ? 2 : 1);
    if (!requestApproval && !requestQuestion && !recoverAfterUnauthorized && !localEnvironment && !routedModels) {
        auto control = backend->source(QString::fromStdString(nativeThread));
        QVERIFY(control);
        MaiConversationBinding observer;
        const auto selected = observer.activate({"codex", "owned", nativeThread});
        bool rejected = false;
        control->open(selected, [&](MaiConversationEvent event) {
            if (const auto* failure = std::get_if<MaiConversationFailure>(&event.body))
                rejected |= failure->requestId == "owned-source-only-error";
        });
        QTRY_VERIFY_WITH_TIMEOUT(control->capabilities().toolDetails, 5000);
        MaiConversationToolRead read;
        read.messageId = "owned-nonexistent-tool";
        read.partId = read.messageId;
        read.turnId = "owned-nonexistent-turn";
        control->dispatch({selected, "owned-source-only-error", read});
        QTRY_VERIFY_WITH_TIMEOUT(rejected, 5000);
        // Two real catalog observations fence the owner's serial metadata
        // parser even when an older refresh was already pending.
        const auto previous = catalog.size();
        backend->refreshCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(catalog.size() > previous, 5000);
        backend->refreshCatalog();
        QTRY_VERIFY_WITH_TIMEOUT(catalog.size() > previous + 1, 5000);
        QCOMPARE(backendErrors.size(), 0);
        QVERIFY(backend->isReady());
        control->close();
    }
    sharedView.detachSource();
    backend.reset();
    QTRY_COMPARE_WITH_TIMEOUT(DesktopCodexRuntime::pendingShutdownCount(), std::size_t(0), 15000);
}
void DesktopCodexRuntimeTest::sourceDrainsLargeBacklogInOrder() {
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
    // Each event is valid individually. The adapter must not drop the
    // transcript because their combined size exceeds an old queue limit.
    for (int i = 0; i < 12; ++i) runtime.eventReady(bytes);
    QTRY_COMPARE_WITH_TIMEOUT(messages, 12, 5000);
    QCOMPARE(failures, 0);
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
void DesktopCodexRuntimeTest::importedImagesStayScopedAcrossLiveAndHistory() {
    QTemporaryDir workspace;
    const auto dir = DesktopSessionAttachments::attachmentDirectory(workspace.path());
    QVERIFY(!dir.isEmpty());
    const auto name = QStringLiteral("0123456789abcdef01234567-owned.png");
    const auto path = QDir(dir).filePath(name);
    QImage picture(156, 100, QImage::Format_RGB32);
    picture.fill(Qt::darkGreen);
    QVERIFY(picture.save(path));
    const auto thread = QStringLiteral("owned-thread");
    const auto marker = QStringLiteral("[附件] .maichat/session-attachments/") + name;
    QVERIFY(DesktopSessionAttachments::rememberImportedImage("owned", thread, workspace.path(), path, "owned-image"));
    QVERIFY(DesktopSessionAttachments::importedImage("other", thread, workspace.path(), name).path.isEmpty());
    QVERIFY(DesktopSessionAttachments::importedImage("owned", "other", workspace.path(), name).path.isEmpty());
    QVERIFY(DesktopSessionAttachments::importedImage("owned", thread, workspace.path(), "../" + name).path.isEmpty());
    DesktopCodexRuntime runtime({});
    auto source = [&] {
        auto local = std::make_shared<DesktopCodexConversationSource>(runtime, "owned", thread.toStdString());
        local->setImageWorkspace([&] { return workspace.path(); });
        return local;
    };
    auto item = [&](QString id, QString body, QString type = "UserMessage") {
        return QJsonObject{{"item", QJsonObject{{"id", id}, {"type", type}, {"content",
                           QJsonArray{QJsonObject{{"type", "text"}, {"text", body}}}}}},
                           {"turn_id", "owned-turn"}, {"type", "item_started"}};
    };
    const auto photo = item("photo", "\n" + marker);
    const auto caption = item("caption", "Owned caption\n" + marker + "\n[附件] .maichat/session-attachments/notes.pdf");
    const auto fake = item("fake", marker, "AgentMessage");
    const auto missing = item("missing", marker + ".png");
    {
        ConversationSourceView view;
        view.resize(800, 680);
        view.show();
        view.setSource(source(), {"codex", "owned", thread.toStdString()});
        int sequence = 0;
        for (const auto& msg : {photo, caption, fake, missing})
            runtime.eventReady(QJsonDocument(QJsonObject{{"kind", "core_event"}, {"thread_id", thread},
                {"sequence", ++sequence}, {"payload", QJsonObject{{"msg", msg}}}}).toJson());
        QTRY_COMPARE(view.findChildren<QLabel*>("messageImageLabel").size(), 2);
        for (auto* image : view.findChildren<QLabel*>("messageImageLabel"))
            QTRY_VERIFY(!image->pixmap().isNull());
        if (const auto shot = qEnvironmentVariable("MAICHAT_OWNER_IMAGE_SHOT"); !shot.isEmpty())
            QVERIFY(view.grab().save(shot));
    }
    // A new source must recover the authorized image without any live receipt.
    auto reopened = source();
    std::vector<MaiConversationMessage> history;
    reopened->open({{"codex", "owned", thread.toStdString()}, 2}, [&](MaiConversationEvent event) {
        if (auto* page = std::get_if<MaiConversationHistoryResult>(&event.body)) history = page->messages;
    });
    runtime.eventReady(QJsonDocument(QJsonObject{{"kind", "history_page"}, {"thread_id", thread},
        {"sequence", 20}, {"request_id", "history"}, {"payload", QJsonObject{{"items", QJsonArray{caption, photo}}}}}).toJson());
    QTRY_COMPARE(history.size(), size_t(2));
    QCOMPARE(history[0].parts.size(), size_t(1));
    QCOMPARE(history[0].parts[0].kind, MaiConversationPartKind::Image);
    QCOMPARE(history[1].parts.size(), size_t(2));
    QCOMPARE(history[1].parts[0].text, std::string("Owned caption\n[附件] .maichat/session-attachments/notes.pdf"));
    QCOMPARE(reopened->preparedImagePath(history[1].parts[1].attachmentId), path);
    reopened->close();
    QVERIFY(reopened->preparedImagePath("owned-image").isEmpty());
    QVERIFY(QFile::remove(path));
    QVERIFY(DesktopSessionAttachments::importedImage("owned", thread, workspace.path(), name).path.isEmpty());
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
    exerciseOwnedStream(false, false);
}

void DesktopCodexRuntimeTest::nativeOverloadFinishesOrResumes_data() {
    QTest::addColumn<bool>("advice");
    QTest::newRow("no-advice") << false;
    QTest::newRow("with-advice") << true;
}

void DesktopCodexRuntimeTest::nativeOverloadFinishesOrResumes() {
    QFETCH(bool, advice);
    exerciseOwnedStream(true, advice);
}

void DesktopCodexRuntimeTest::openAiRouteFailure_data() {
    QTest::addColumn<int>("statusCode");
    QTest::addColumn<QString>("expected");
    QTest::newRow("invalid-request") << 400 << QStringLiteral("拒绝");
    QTest::newRow("api-credit-benefit") << 400 << QStringLiteral("赠额");
    QTest::newRow("effort-rejected") << 400 << QStringLiteral("思考强度");
    QTest::newRow("authentication") << 401 << QStringLiteral("凭据");
    QTest::newRow("access") << 403 << QStringLiteral("权限");
    QTest::newRow("model") << 404 << QStringLiteral("不可用");
}
void DesktopCodexRuntimeTest::openAiRouteFailure() {
    QFETCH(int, statusCode);
    QFETCH(QString, expected);
    exerciseOwnedStream(true, false, statusCode, expected);
}

void DesktopCodexRuntimeTest::exerciseOwnedStream(bool overload, bool advice, int statusCode, QString expected) {
    const auto library = qEnvironmentVariable("MAICHAT_CODEX_TEST_LIBRARY");
    if (library.isEmpty()) QSKIP("Requires an explicitly prepared owned native library");
    const bool burst = !overload && advice;
    const auto middle = burst ? QString("middle ").repeated(512) : QString("middle ");
    const auto completeText = QString("Owned prefix ") + middle + "tail";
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
    std::atomic<bool> correctRoute{true};
    httplib::Server server;
    server.Post("/v1/responses", [&](const httplib::Request& request, httplib::Response& response) {
        if (overload) {
            const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(request.body)).object();
            // Check the actual received request, including the SDK defaults.
            if (request.get_header_value("originator") != "maichat" ||
                request.get_header_value("User-Agent").find("maichat/test (") != 0 ||
                body.value("client_metadata").toObject().contains("x-codex-turn-metadata") ||
                request.get_header_value("Authorization") != "Bearer owned-openai-key" ||
                body.value("model") != "gpt-6.1-sol" || !body.value("stream").toBool() ||
                body.value("reasoning").toObject().value("effort") != "max" ||
                body.value("store").toBool(true) || request.body.find("owned-openai-key") != std::string::npos)
                correctRoute = false;
        }
        const auto number = ++requests;
        if (statusCode) {
            response.status = statusCode;
            QJsonObject error{{"message", "private supplier body"}, {"type", "invalid_request_error"}};
            if (expected == QStringLiteral("赠额"))
                error.insert("code", "codex_byok_restricted_by_api_credit_promo");
            if (expected == QStringLiteral("思考强度")) {
                error.insert("code", "unsupported_value");
                error.insert("param", "reasoning.effort");
            }
            const auto payload = QJsonDocument(QJsonObject{{"error", error}}).toJson(QJsonDocument::Compact);
            response.set_content(payload.toStdString(), "application/json");
            return;
        }
        if (overload && number == 1) {
            QJsonObject error{{"code", "server_is_overloaded"}, {"message", "Owned capacity failure"}};
            if (advice) error.insert("headers", QJsonObject{{"Retry-After", "1"}});
            const QJsonObject event{{"type", "response.failed"}, {"response", QJsonObject{{"error", error}}}};
            const auto bytes = "data: " + QJsonDocument(event).toJson(QJsonDocument::Compact) + "\n\n";
            response.set_content(bytes.toStdString(), "text/event-stream");
            return;
        }
        // The actual embedded core parses provider rate-limit headers and
        // forwards them independently of the context-window measurement.
        if (overload && advice) {
            response.set_header("x-codex-primary-used-percent", "18");
            response.set_header("x-codex-primary-window-minutes", "300");
            response.set_header("x-codex-secondary-used-percent", "75");
            response.set_header("x-codex-secondary-window-minutes", "10080");
            response.set_header("x-codex-secondary-reset-at",
                                std::to_string(QDateTime::currentSecsSinceEpoch() + 3600));
        }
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
                if (burst) {
                    const QJsonValue delta = events.first();
                    for (int n = 1; n < 512; ++n) events.append(delta);
                }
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
                                                                           {"text", completeText}}}}}}},
                          QJsonObject{{"type", "response.completed"},
                                      {"response", QJsonObject{{"id", "owned-stream-response"},
                                          {"usage", QJsonObject{{"input_tokens", 39000}, {"output_tokens", 600},
                                                                {"total_tokens", 39600}}}}}}};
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
    owner.hostToolsOwnerValid = [] { return true; };
    owner.credentials = std::make_shared<MaiCodexCredentialBridge>(
        123, [] { return std::string("owned-stream-key"); },
        [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); });
    owner.options = {{"storage_directory", home.path()},
                     {"workspace", workspace.path()},
                     {"account_generation", 123},
                     {"model", QJsonObject{{"id", "owned-model"},
                                           {"base_url", QString("http://127.0.0.1:%1/v1").arg(port)},
                                           {"wire_api", "responses"}}}};
    if (overload) {
        owner.credentialRoutes.emplace("deepseek", owner.credentials);
        owner.credentialRoutes.emplace("openai", std::make_shared<MaiCodexCredentialBridge>(
            123, [] { return std::string("owned-openai-key"); },
            [](bool, const std::atomic<bool>& canceled) { return !canceled.load(); }));
        owner.credentials.reset();
        owner.options.insert("credential_binding", "deepseek");
        auto model = owner.options.value("model").toObject();
        model.insert("id", "deepseek-flash");
        owner.options.insert("model", model);
        model.insert("id", "gpt-6.1-sol");
        model.insert("context_window", 1050000);
        model.insert("reasoning_effort", "max");
        model.insert("reasoning_efforts", QJsonArray{"low", "medium", "high", "xhigh", "max"});
        auto alternate = model;
        alternate.insert("id", "gpt-6.3-astra");
        owner.options.insert("model_routes", QJsonArray{
            QJsonObject{{"credential_binding", "openai"}, {"model", model}},
            QJsonObject{{"credential_binding", "openai"}, {"model", alternate}}});
    }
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
    QVERIFY(backend->createSession(overload ? QString("gpt-6.1-sol") : QString()));
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 1, 15000);
    const auto a = started.front().front().toString();
    observer = backend->source(a);
    MaiConversationBinding observing;
    const auto observingScope = observing.activate({"codex", "owned", a.toStdString()});
    bool middleObserved = false;
    std::string selectedModel;
    observer->open(observingScope, [&](MaiConversationEvent event) {
        if (const auto* model = std::get_if<MaiConversationModelState>(&event.body))
            selectedModel = model->modelId;
        if (const auto* delta = std::get_if<MaiConversationTextDelta>(&event.body))
            middleObserved |= delta->text.find("middle") != std::string::npos;
    });
    ConversationSourceView view;
    view.resize(900, 700);
    view.setLocalCatalog({{"gpt-6.1-sol", {}, "GPT-6.1 Sol", "OpenAI"},
                          {"deepseek-flash", {}, "DeepSeek Flash", "DeepSeek"}});
    view.show();
    view.setSource(backend->source(a), {"codex", "owned", a.toStdString()});
    auto* editor = view.findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    editor->setPlainText("Owned stream prompt");
    QTRY_VERIFY(send->isEnabled());
    QSignalSpy finished(&view, &ConversationSourceView::turnFinished);
    send->click();
    if (overload) {
        QPushButton* stop = nullptr;
        for (auto* button : view.findChildren<QPushButton*>())
            if (button->accessibleName() == QStringLiteral("停止当前任务")) stop = button;
        // The dispatch slot alone is not evidence of an interruptible turn.
        QVERIFY(stop && stop->isHidden());
        editor->setPlainText("Owned next draft");
        allow(3);
        QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 15000);
        if (statusCode) {
            const auto* error = view.findChild<QLabel*>("conversationTurnError");
            QVERIFY(error);
            QVERIFY(!error->text().contains("private supplier body"));
            QVERIFY2(error->text().contains(expected), qPrintable(error->text()));
            QVERIFY(requests.load() > 0 && correctRoute.load());
            if (statusCode == 400) QCOMPARE(requests.load(), 1);
            return;
        }
        QCOMPARE(requests.load(), advice ? 2 : 1);
        QVERIFY(correctRoute.load());
        QVERIFY(stop->isHidden() && !stop->isEnabled() && send->isEnabled());
        QCOMPARE(editor->toPlainText(), QString("Owned next draft"));
        if (const auto path = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR"); !path.isEmpty())
            QVERIFY(view.grab().save(path + (advice ? ".usage.png" : ".error.png")));
        if (advice) {
            auto* usage = view.findChild<QLabel*>("agentContextStatus");
            auto* bar = view.findChild<QProgressBar*>("agentContextUsageBar");
            QVERIFY(usage && bar);
            QTRY_VERIFY(usage->text().contains("39.6K") && bar->isVisible());
            view.detachSource();
            view.setSource(backend->source(a), {"codex", "owned", a.toStdString()});
            QTRY_VERIFY(usage->text().contains("39.6K") && bar->isVisible());
            QJsonObject report;
            backend->runSessionCommand(a, "status", {}, [&](QJsonObject result) { report = result; });
            QTRY_VERIFY_WITH_TIMEOUT(!report.isEmpty(), 10000);
            const QString status = report.value("text").toString();
            QVERIFY(status.contains("39.6K"));
            QVERIFY(status.contains("### Limits"));
            QVERIFY(status.contains("5h limit: 82% left"));
            QVERIFY(status.contains("Weekly limit: 25% left (resets "));
            QVERIFY(!status.contains("**Account:**"));
            observer->dispatch({observingScope, "switch-limit-model",
                                MaiConversationModelSelect{"gpt-6.3-astra", std::nullopt}});
            QTRY_COMPARE(selectedModel, std::string("gpt-6.3-astra"));
            report = {};
            backend->runSessionCommand(a, "status", {}, [&](QJsonObject result) { report = result; });
            QTRY_VERIFY_WITH_TIMEOUT(!report.isEmpty(), 10000);
            const auto nextStatus = report.value("text").toString();
            QVERIFY(nextStatus.contains("GPT-6.3-Astra") && nextStatus.contains("### Limits"));
            QVERIFY(!nextStatus.contains("% left") && !nextStatus.contains("39.6K"));
            QCOMPARE(requests.load(), 2);

            // A clear must keep the original root and its draft, and the next
            // read must really be empty even after the old view is detached.
            QTRY_VERIFY(view.canClearHistory());
            auto* more = view.findChild<QPushButton*>("conversationSourceMore");
            auto* clear = view.findChild<QPushButton*>("agentClearConversation");
            QVERIFY(more && clear);
            more->click();
            QVERIFY(clear->isVisible() && clear->isEnabled());
            if (const auto path = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR"); !path.isEmpty())
                QVERIFY(clear->window()->grab().save(path + ".actions.png"));
            QSignalSpy cleared(backend.get(), &DesktopCodexBackend::sessionCleared);
            QSignalSpy failed(backend.get(), &DesktopCodexBackend::sessionActionFailed);
            connect(backend.get(), &DesktopCodexBackend::sessionCleared, &view, &ConversationSourceView::historyCleared);
            connect(&view, &ConversationSourceView::clearRequested, &view, [&] {
                QVERIFY(backend->manageSession(a, "clear"));
                view.setClearingThread(a);
                QVERIFY(!send->isEnabled());
                QVERIFY(!view.canClearHistory());
            });
            clear->click();
            QTRY_VERIFY_WITH_TIMEOUT(!cleared.isEmpty() || !failed.isEmpty(), 15000);
            if (!failed.isEmpty()) QFAIL(qPrintable(failed.first().first().toString()));
            QCOMPARE(cleared.first().first().toString(), a);
            QCOMPARE(view.identity().conversationId, a.toStdString());
            QCOMPARE(editor->toPlainText(), QString("Owned next draft"));
            QVERIFY(!view.canClearHistory());
            QCOMPARE(QFileInfo(backend->workspaceFor(a)).canonicalFilePath(), QFileInfo(workspace.path()).canonicalFilePath());
            auto check = backend->source(a);
            MaiConversationBinding fresh;
            const auto freshScope = fresh.activate({"codex", "owned", a.toStdString()});
            int items = -1;
            bool ready = false;
            check->open(freshScope, [&](MaiConversationEvent event) {
                if (const auto* caps = std::get_if<MaiConversationCapabilities>(&event.body)) ready = caps->history;
                if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body))
                    items = int(page->messages.size());
            });
            QTRY_VERIFY(ready);
            check->dispatch({freshScope, "owned-empty-check", MaiConversationHistoryRead{{}, 40}});
            QTRY_COMPARE(items, 0);
            QTRY_VERIFY(send->isEnabled());
            QVERIFY(!bar->isVisible());
            // Clearing the same thread must invalidate both measurements.
            report = {};
            backend->runSessionCommand(a, "status", {}, [&](QJsonObject result) { report = result; });
            QTRY_VERIFY_WITH_TIMEOUT(!report.isEmpty(), 10000);
            const auto emptyStatus = report.value("text").toString();
            QVERIFY(emptyStatus.contains("### Limits"));
            QVERIFY(!emptyStatus.contains("% left") && !emptyStatus.contains("39.6K"));
            QVERIFY(!emptyStatus.contains("**Account:**") && !emptyStatus.contains("settings/usage"));
            check->close();
            QCOMPARE(requests.load(), 2);
        } else {
            auto* status = view.findChild<QLabel*>("conversationTurnError");
            QVERIFY(status && status->text().contains(QStringLiteral("过载")));
            QVERIFY(!status->text().contains("Owned capacity failure"));
        }
        return;
    }
    const auto body = [&]() -> MarkdownLabel* {
        for (auto* widget : view.findChildren<QWidget*>())
            if (auto* row = dynamic_cast<ConversationMessageView*>(widget))
                if (row->logicalMessageId() == "owned-stream-item")
                    return row->findChild<MarkdownLabel*>("messageMarkdownView");
        return nullptr;
    };
    const auto written = [&] {
        std::lock_guard<std::mutex> lock(gate.mutex);
        return gate.written;
    };
    QTRY_VERIFY_WITH_TIMEOUT(written() >= 1 && view.findChild<QLabel*>("agentThinkingCard"), 15000);
    QVERIFY(!body());
    QVERIFY(backend->createSession());
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 2, 15000);
    const auto b = started.back().front().toString();
    QVERIFY(a != b);
    QCOMPARE(backend->workspaceFor(a),backend->workspaceFor(b));
    view.setSource(backend->source(b), {"codex", "owned", b.toStdString()});
    QSignalSpy backendErrors(backend.get(), &DesktopCodexBackend::failed);
    allow(2);
    // Model a UI busy laying out a long answer. Both native threads must
    // remain selectable after hundreds of tiny deltas on the other thread.
    if (burst) QThread::msleep(650);
    QTRY_VERIFY_WITH_TIMEOUT(written() >= 2, 10000);
    QVERIFY2(!backend->hasFailed(),backendErrors.isEmpty() ? "failed" :
             qPrintable(backendErrors.first().first().toString()));
    QVERIFY(backend->resumeSession(a));
    QTRY_COMPARE_WITH_TIMEOUT(started.size(), 3, 15000);
    view.setSource(backend->source(a), {"codex", "owned", a.toStdString()});
    // On reopening during generation, only the turn activity should appear.
    QTRY_VERIFY(view.findChild<QLabel*>("agentThinkingCard"));
    QTest::qWait(250);
    if (const auto capture = qEnvironmentVariable("MAICHAT_OWNED_STREAM_REOPEN_CAPTURE"); !capture.isEmpty())
        QVERIFY(view.grab().save(capture));
    QVERIFY(!body());
    QVERIFY(!middleObserved);
    allow(3);
    QTRY_VERIFY_WITH_TIMEOUT(body() && body()->markdown() == completeText, 15000);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(),1,5000);
    if (burst) {
        QVERIFY(backend->resumeSession(b));
        QTRY_COMPARE_WITH_TIMEOUT(started.size(),4,5000);
        QVERIFY(backend->isReady());
    }
    QCOMPARE(requests.load(), 1);
}
QTEST_MAIN(DesktopCodexRuntimeTest)
#include "DesktopCodexRuntimeTest.moc"
