// Run this executable as the external CLI fixture as well as the test client.
// No installed account, external login, network or platform shell is required.
#include "connector/HostCodexSource.h"
#include "ui/CodexStatus.h"
#include <QCoreApplication>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QScopeGuard>
#include <QUrl>
#include <QDir>
#include <QTemporaryDir>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTest>
#include <iostream>

namespace {
int fixture() {
    const auto send = [](const QJsonObject& o) {
        std::cout << QJsonDocument(o).toJson(QJsonDocument::Compact).toStdString() << std::endl;
    };
    QJsonObject thread{{"id", "host-thread"}, {"name", "Fixture"}, {"originator", "maichat_connector"}};
    const QJsonObject second{{"id", "second-thread"}, {"name", "Second"}, {"originator", "maichat_connector"},
                             {"modelProvider", "openai"}, {"model", "fixture"}};
    // Same display name and source as an owned thread. Neither is evidence
    // that this client created it. A legacy record may have no originator.
    const QJsonObject foreign{{"id","external"},{"name","Fixture"},{"originator","codex_app"}};
    const QJsonObject legacy{{"id","unknown"},{"preview","MaiChat connection test"}};
    const QJsonObject similar{{"id","similar"},{"originator","maichat_connector_other"}};
    const QJsonObject turn{{"id", "real-turn"}, {"status", "inProgress"}, {"startedAt", 1700000000}};
    const auto shellSample = [](bool completed) {
        QJsonObject item{{"id","git-call"},{"type","commandExecution"},{"status","inProgress"},
                         {"command","git rev-parse --show-toplevel\ngit branch --show-current"},{"cwd","/work/project"}};
        if (completed) {
            item["status"] = "completed";
            item["aggregatedOutput"] = "/work/project\nmain\n";
            item["exitCode"] = 0;
            item["durationMs"] = 100;
        }
        return item;
    };
    const bool localReport = qEnvironmentVariableIsSet("MAICHAT_TEST_STATUS_ACCOUNT");
    const QString authMode = qEnvironmentVariable("MAICHAT_CONNECTOR_LOGIN_TEST");
    bool signedIn = authMode.isEmpty() || authMode == "wrong-home";
    int catalogs = 0;
    QJsonObject snapshot;
    QSet<QString> loaded;
    QSet<QString> cleared;
    for (std::string line; std::getline(std::cin, line);) {
        const auto j = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto p = j["params"].toObject();
        const auto method = j["method"].toString();
        const bool other = p["threadId"] == "second-thread" || j["id"] == 18 || method == "thread/start";
        const auto tid = other ? "second-thread" : "host-thread";
        const auto turnId = other ? "second-turn" : "real-turn";
        auto reply = [&](const QJsonObject& value) { send({{"id", j["id"]}, {"result", value}}); };
        auto notify = [&](const QString& method, QJsonObject args) {
            args["threadId"] = tid;
            args["turnId"] = turnId;
            send({{"method", method}, {"params", args}});
        };
        // Newly opened and restored threads must never use the default interrupting policy.
        if ((method == "thread/start" || method == "thread/resume") &&
            p["config"].toObject()["features.instant_interrupt"] != QJsonValue(false))
            return 12;
        if (method == "initialize")
            reply({{"userAgent", "maichat_connector/0.177.4 (test; owned fixture)"},
                   {"codexHome", authMode == "wrong-home" ? QDir::tempPath() : qEnvironmentVariable("CODEX_HOME")}});
        else if (method == "account/read" && p["refreshToken"] == false) {
            if (signedIn)
                reply({{"account", QJsonObject{{"type","chatgpt"},{"email","fixture@example.invalid"},{"planType","pro"}}}});
            else
                reply({{"account", QJsonValue::Null}, {"requiresOpenaiAuth",authMode != "custom"}});
        } else if (method == "account/login/start" && p["type"] == "chatgpt") {
            reply({{"type","chatgpt"}, {"loginId","attempt"},
                   {"authUrl", authMode == "unsafe" ? "https://auth.openai.com.invalid/login"
                                                   : "https://auth.openai.com/example"}});
            notify("account/login/completed",{{"loginId","stale"},{"success",true}});
            if (authMode == "pending") continue;
            signedIn = authMode == "login";
            notify("account/login/completed",{{"loginId","attempt"},{"success",authMode != "failed"}});

        } else if (method == "account/rateLimits/read" && !loaded.contains(p["threadId"].toString())) {
            // The real CLI resolves the provider against a loaded thread, not its catalog row.
            send({{"id",j["id"]},{"error",QJsonObject{{"code",-32602},{"message","thread not found"}}}});
        } else if (method == "account/rateLimits/read" &&
                   (p["threadId"] == "second-thread" || (localReport && p["threadId"] == "host-thread"))) {
            reply({{"rateLimits", QJsonObject{
                {"primary", QJsonObject{{"windowDurationMins", 300}}},
                {"secondary", QJsonObject{{"usedPercent",64},{"windowDurationMins",10080},{"resetsAt",1800000000}}}}}});
        } else if (method == "thread/delete") {
            if (p["threadId"] != "host-thread") send({{"id", j["id"]}, {"error", QJsonObject{{"code", -32602}}}});
            else {
                notify("thread/deleted", {});
                reply({});
            }
        } else if (method == "thread/name/set") {
            if (p["threadId"] != "host-thread" || p["name"] == "decline" || p["name"].toString().isEmpty()) {
                send({{"id", j["id"]}, {"error", QJsonObject{{"code", -32602}}}});
            } else {
                thread["name"] = p["name"];
                notify("thread/name/updated", {{"threadName", p["name"]}});
                reply({});
            }
        } else if (method == "thread/list") {
            if (!p.contains("cursor")) ++catalogs;
            // Fail the second page once after the user returns to the tab.
            if (qEnvironmentVariableIsSet("MAICHAT_TEST_EXTERNAL_PAGE") && catalogs == 2 && p.contains("cursor"))
                send({{"id", j["id"]}, {"error", QJsonObject{{"code", -32603}}}});
            else if (qEnvironmentVariableIsSet("MAICHAT_TEST_EXTERNAL_PAGE") && !p.contains("cursor"))
                reply({{"data", QJsonArray{foreign,legacy}},{"nextCursor","older-threads"}});
            else
                reply({{"data", QJsonArray{foreign,thread,similar,legacy,second}}});
        }
        else if (method == "thread/start" && qEnvironmentVariableIsSet("MAICHAT_PHONE_CREATE")) {
            // The main-window fixture requests a managed thread without
            // ever changing a tool preference.
            if (p["dynamicTools"].toArray().size() != 20) {
                send({{"id", j["id"]}, {"error", QJsonObject{{"code", -32602}}}});
                continue;
            }
            auto created = second;
            created["id"] = "phone-thread";
            created["name"] = "Phone";
            created["cwd"] = p["cwd"];
            reply({{"thread", created}, {"model", "fixture"}});
        }
        else if (method == "thread/resume" || method == "thread/start") {
            loaded.insert(tid);
            reply({{"thread", other ? second : thread}, {"model", "fixture"},
                   {"modelProvider", (other || localReport) ? "openai" : "test-provider"}, {"cwd", "/work/project"},
                   {"instructionSources", QJsonArray{"/work/hidden/AGENTS.md", "/work/README.md"}},
                   {"collaborationMode", QJsonObject{{"mode", "default"}}},
                   {"approvalPolicy","untrusted"}, {"sandbox",QJsonObject{{"type","readOnly"}}}});
            notify("thread/tokenUsage/updated", {{"tokenUsage", QJsonObject{
                {"last", QJsonObject{{"totalTokens",other ? 18000 : 37800},{"inputTokens",37000},{"outputTokens",800}}},
                {"total", QJsonObject{{"totalTokens",130000}}},{"modelContextWindow",997500}}}});
        } else if (method == "thread/settings/update") {
            reply({});
            notify("thread/settings/updated", {{"threadSettings",p}});
        }
        else if (method == "model/list")
            reply({{"data", QJsonArray{QJsonObject{{"model", "fixture"}, {"displayName", "Test"}}}}});
        else if (method == "thread/revert" && p["beforeTurnId"] == "older") {
            cleared.insert(tid);
            reply({{"thread", other ? second : thread}});
        } else if (method == "thread/compact/start") reply({});
        else if (method == "thread/goal/get" || method == "thread/goal/set" || method == "thread/goal/clear")
            reply({{"goal", QJsonObject{{"objective", p["objective"]}, {"status", p["status"]}}}});
        else if (method == "thread/sample" && p["expectedTurnId"] == "older")
            reply({{"text", p["prompt"]}, {"sourceTurnId", "older"}});
        else if (method == "thread/turns/list") {
            if (!snapshot.isEmpty()) {
                reply({{"data", QJsonArray{snapshot}}});
                continue;
            }
            if (cleared.contains(tid)) {
                reply({{"data", QJsonArray{}}});
                continue;
            }
            QJsonObject item{{"id", "prev"}, {"type", "agentMessage"}, {"text", "saved answer"}};
            QJsonObject old{
                {"id", "older"}, {"status", "completed"}, {"items", QJsonArray{item}}, {"startedAt", 1699999000}};
            if (qEnvironmentVariableIsSet("MAICHAT_HOST_SHELL_SAMPLE"))
                old.insert("items", QJsonArray{item, shellSample(true)});
            if (p["cursor"] == "opaque")
                reply({{"data", QJsonArray{}}});
            else
                reply({{"data", QJsonArray{old}}, {"nextCursor", "opaque"}});
        } else if (method == "turn/start") {
            if (qEnvironmentVariableIsSet("MAICHAT_EXPECT_VOICE") && !other) {
                const auto input = p["input"].toArray();
                const auto audio = input.first().toObject();
                if (input.size() != 1 || audio["type"] != "audio" ||
                    audio["url"].toString() != "data:audio/mp4;base64," + qEnvironmentVariable("MAICHAT_EXPECT_VOICE"))
                    return 92;
            } else if (qEnvironmentVariableIsSet("MAICHAT_EXPECT_IMAGE") && !other) {
                const auto input = p["input"].toArray();
                const auto image = input.at(0).toObject();
                const auto url = image["url"].toString();
                const auto prompt = input.size() > 1 ? input.at(1).toObject()["text"].toString() : QString();
                const bool textValid = qEnvironmentVariableIsSet("MAICHAT_EXPECT_DOCUMENT")
                    ? prompt.startsWith("test input\n[附件] .maichat/session-attachments/") && prompt.endsWith("-notes.md")
                    : prompt == "test input";
                if (image["type"] != "image" || !url.startsWith("data:image/png;base64,") ||
                    !QByteArray::fromBase64(url.section(',', 1).toLatin1()).startsWith("\x89PNG") ||
                    (qEnvironmentVariableIsSet("MAICHAT_EXPECT_IMAGE_ONLY") ? input.size() != 1 :
                     input.size() != 2 || !textValid)) return 91;
            }
            auto running = turn;
            running["id"] = turnId;
            reply({{"turn", running}});
            notify("turn/started", {{"turn", running}});
            QJsonObject user{{"type", "userMessage"},
                             {"clientId", p["clientUserMessageId"]},
                             {"id", "user"},
                             {"content", p["input"]}};
            notify("item/completed", {{"item", user}});
            // A newly subscribed viewer can only see work from a live turn.
            // Leave the older, local-only answer in thread/turns/list.
            if (qEnvironmentVariableIsSet("MAICHAT_HOST_LIVE_SHELL_SAMPLE")) {
                notify("item/started", {{"item",shellSample(false)}});
                notify("item/completed", {{"item",shellSample(true)}});
            }
            const QJsonObject ai{{"type", "agentMessage"}, {"id", "assistant"}, {"text", ""}};
            notify("item/started", {{"item", ai}});
            notify("item/agentMessage/delta", {{"itemId", "assistant"}, {"delta", other ? "stream B" : "stream"}});
            const auto prompt = p["input"].toArray().at(0).toObject()["text"].toString();
            if (p["input"].toArray().last().toObject()["text"] == "image-echo-fixture") {
                const QJsonObject replyItem{{"type","agentMessage"},{"id","assistant"},{"text","Image received"}};
                notify("item/completed", {{"item", replyItem}});
                snapshot = running;
                snapshot["status"] = "completed";
                snapshot["items"] = QJsonArray{user, replyItem};
                notify("turn/completed", {{"turn", snapshot}});
                continue;
            }
            if (prompt == "search-fixture") {
                QJsonObject search{{"type", "webSearch"}, {"id", "web"}, {"query", "Codex Automations"}};
                notify("item/started", {{"item", search}});
                notify("item/completed", {{"item", search}});
                QJsonObject failed{{"type", "webSearch"}, {"id", "failed"}, {"status", "failed"}};
                notify("item/completed", {{"item", failed}});
                snapshot = running;
                snapshot["status"] = "completed";
                snapshot["items"] = QJsonArray{user, search, failed};
                notify("turn/completed", {{"turn", snapshot}});
                continue;
            }
            if (prompt.startsWith("boundary-")) {
                QJsonObject first{{"type","agentMessage"},{"id","assistant"},{"text","progress"},{"phase","commentary"}};
                QJsonObject tool{{"type","commandExecution"},{"id","cmd"},{"status","completed"},{"command","pwd"}};
                QJsonObject second{{"type","agentMessage"},{"id","step2"},{"text","checking"},{"phase","partial_answer"}};
                QJsonObject later=tool;
                later["id"]="cmd2";
                // Exercise the same two outcomes as the portable Agent fixture.
                tool["status"]="declined";
                later["exitCode"]=7;
                QJsonObject last{{"type","agentMessage"},{"id","final"},{"text","done"},{"phase","final_answer"}};
                const bool snapshotOnly = prompt == "boundary-snapshot";
                const bool success = snapshotOnly || prompt == "boundary-completed";
                if (!snapshotOnly) {
                    notify("item/completed", {{"item",first}});
                    notify("item/completed", {{"item",first}});
                    notify("item/completed", {{"item",tool}});
                    notify("item/completed", {{"item",second}});
                    notify("item/completed", {{"item",later}});
                    if (success) notify("item/completed", {{"item",last}});
                }
                snapshot = running;
                snapshot["items"] = QJsonArray{user,first,tool,second,later,last};
                snapshot["status"] = snapshotOnly ? QString("completed") : prompt.mid(9);
                if (!success) {
                    last["text"]="unfinished draft";
                    last["status"]="inProgress";
                    snapshot["items"]=QJsonArray{user,first,tool,second,later,last};
                }
                if (snapshot["status"] != "inProgress") {
                    // Some hosts omit items from the final turn event.
                    auto end = snapshot;
                    if (!snapshotOnly && snapshot["status"] == "completed") end.remove("items");
                    notify("turn/completed", {{"turn",end}});
                    notify("turn/completed", {{"turn",end}});
                    notify("item/completed", {{"item",first}});
                }
                continue;
            }
            send(
                {{"id", other ? 18 : 17},
                 {"method", "item/commandExecution/requestApproval"},
                 {"params",
                  QJsonObject{{"threadId", tid}, {"turnId", turnId}, {"itemId", "cmd"}, {"command", "fixture only"}}}});
        } else if (j["id"] == 17 && j["result"].toObject()["decision"] == "accept") {
            QString answer = "A finished";
            if (qEnvironmentVariableIsSet("MAICHAT_CONNECTOR_WSS_TEST") && qEnvironmentVariableIsSet("MAICHAT_EXPECT_IMAGE_ONLY"))
                answer += QString(80 * 1024, 'x');
            if (qEnvironmentVariableIsSet("MAICHAT_CONNECTOR_WSS_TEST") && qEnvironmentVariableIsSet("MAICHAT_EXPECT_DOCUMENT"))
                answer += "\n" + QStringLiteral("结果🟢 | \"A\" \\\n").repeated(8400) + QStringLiteral("末行");
            notify("item/completed",
                   {{"item", QJsonObject{{"id", "assistant"}, {"type", "agentMessage"}, {"text", answer}}}});
            notify("turn/completed", {{"turn", QJsonObject{{"id", turnId}, {"status", "completed"}}}});
        } else if (j["id"] == 17 && j["result"].toObject()["decision"] == "decline") {
            notify("serverRequest/resolved", {{"requestId", 17}});
            notify("item/completed",
                   {{"item", QJsonObject{{"id", "assistant"}, {"type", "agentMessage"}, {"text", "denied"}}}});
            QJsonArray questions{QJsonObject{{"id", "q1"}, {"question", "Which?"}, {"header", "Test"}}};
            send({{"id", "ask"},
                  {"method", "item/tool/requestUserInput"},
                  {"params", QJsonObject{{"threadId", "host-thread"},
                                         {"turnId", "real-turn"},
                                         {"itemId", "ask"},
                                         {"questions", questions}}}});
        } else if (j["id"] == "ask" &&
                   j["result"].toObject()["answers"].toObject()["q1"].toObject()["answers"].toArray() ==
                       QJsonArray{"here"}) {
            notify("item/completed",
                   {{"item", QJsonObject{{"id", "response"}, {"type", "agentMessage"}, {"text", "answered"}}}});
        } else if (method == "turn/steer" && p["expectedTurnId"] == "real-turn") {
            reply({{"turnId", "real-turn"}});
            notify("item/completed", {{"item", QJsonObject{{"id", "user2"},
                                                           {"type", "userMessage"},
                                                           {"clientId", p["clientUserMessageId"]},
                                                           {"content", p["input"]}}}});
        } else if (method == "turn/interrupt" && p["turnId"] == turnId) {
            reply({});
            notify("turn/completed", {{"turn", QJsonObject{{"id", turnId}, {"status", "interrupted"}}}});
        }
    }
    return 0;
}
} // namespace
class HostCodexConnectorTest final : public QObject {
    Q_OBJECT
  private slots:
    void cleanup() {
        // Allow the process pipes to drain before destroying the Qt event loop.
        QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().empty(), 5000);
    }
    void discoverInstalledCli() {
        // Compare against the shell's known installation under a GUI-style
        // PATH. Finding the program must not run it or open a user session.
        const auto expected = qEnvironmentVariable("MAICHAT_EXPECT_HOST_CLI");
        if (expected.isEmpty()) QSKIP("Requires a known Codex installation");
        QVERIFY(QFileInfo(expected).isExecutable());
        QVERIFY(QFileInfo(HostCodexTransport::locate()) == QFileInfo(expected));
    }
#ifdef Q_OS_WIN
    void windowsProfileRequiresLocalAppData() {
        const auto original = qgetenv("LOCALAPPDATA");
        const auto restore = qScopeGuard([&] { qputenv("LOCALAPPDATA", original); });
        QTemporaryDir local;
        QVERIFY(local.isValid());
        for (const auto& base : {QByteArray("relative"), QByteArray()}) {
            qputenv("LOCALAPPDATA", base);
            QVERIFY(HostCodexTransport::defaultWorkspace("test").isEmpty());
        }
        qputenv("LOCALAPPDATA", local.path().toUtf8());
        QCOMPARE(HostCodexTransport::defaultWorkspace("test"),
                 local.filePath("MaiChat/Connector/9f86d081884c7d659a2feaa0/workspace"));
        // A failed profile creation must never launch a child under the system home.
        QFile blocker(local.filePath("MaiChat"));
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        HostCodexTransport transport;
        QSignalSpy error(&transport, &HostCodexTransport::closed);
        transport.start(QCoreApplication::applicationFilePath(), false, {}, "test");
        QCOMPARE(error.size(), 1);
        QVERIFY(!transport.findChild<QProcess*>());
    }
    void windowsPackagedDiscovery() {
        // An executable on PATH must not override the packaged connector.
        const auto expected = QDir(QCoreApplication::applicationDirPath()).filePath("connector/bin/codex.exe");
        QTemporaryDir bin;
        QVERIFY(bin.isValid());
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), bin.filePath("codex.exe")));
        const auto oldPath = qgetenv("PATH");
        const auto restore = qScopeGuard([oldPath] { qputenv("PATH", oldPath); });
        QVERIFY(qputenv("PATH", bin.path().toUtf8()));
        QCOMPARE(HostCodexTransport::locate(), QFileInfo(expected).isExecutable() ? expected : QString());
    }
#endif
#ifdef Q_OS_MACOS
    void packagedMacDiscoveryIgnoresPath() {
        QTemporaryDir wrong;
        QVERIFY(wrong.isValid());
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(), wrong.filePath("codex")));
        const auto path = qgetenv("PATH");
        const auto restore = qScopeGuard([path] { qputenv("PATH", path); });
        qputenv("PATH", wrong.path().toUtf8());
        const auto app = QCoreApplication::applicationDirPath();
        const auto relative = QDir(app).dirName() == "MacOS" ? "../Resources/connector/bin/codex" : "connector/bin/codex";
        const auto expected = QDir::cleanPath(QDir(app).filePath(relative));
        QCOMPARE(HostCodexTransport::locate(), QFileInfo(expected).isExecutable() ? expected : QString());
    }
#endif
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    void rejectForeignConnectorHome() {
        qputenv("MAICHAT_CONNECTOR_LOGIN_TEST", "wrong-home");
        const auto restore = qScopeGuard([] { qunsetenv("MAICHAT_CONNECTOR_LOGIN_TEST"); });
        HostCodexConnection host("test");
        QSignalSpy state(&host, &HostCodexConnection::connectedChanged);
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_VERIFY(!state.isEmpty());
        QVERIFY(!state.first().first().toBool());
        QVERIFY(!host.ready());
        QVERIFY(catalog.isEmpty());
    }

    void separateConnectorAccounts() {
        QTemporaryDir parent;
        QVERIFY(parent.isValid());
        const auto saved = QProcessEnvironment::systemEnvironment();
        const auto restore = qScopeGuard([&] {
            for (const auto& key : {"CODEX_HOME", "CODEX_SQLITE_HOME", "CODEX_THREAD_ID", "OPENAI_API_KEY"})
                if (saved.contains(key)) qputenv(key, saved.value(key).toUtf8());
                else qunsetenv(key);
        });
        qputenv("CODEX_HOME", parent.filePath(".codex").toUtf8());
        qputenv("CODEX_SQLITE_HOME", parent.filePath("CodexAgent").toUtf8());
        qputenv("CODEX_THREAD_ID", "other-thread");
        qputenv("OPENAI_API_KEY", "fixture");
        QVERIFY(HostCodexTransport::defaultWorkspace({}).isEmpty());
        QStringList homes;
        for (const auto& account : {"fixture-a", "fixture-b", "fixture-a"}) {
            HostCodexTransport transport;
            transport.start(QCoreApplication::applicationFilePath(), false, {}, account);
            auto* child = transport.findChild<QProcess*>();
            QVERIFY(child && child->waitForStarted(5000));
            const auto env = child->processEnvironment();
            const auto workspace = HostCodexTransport::defaultWorkspace(account);
            const auto home = QFileInfo(workspace).absolutePath() + "/home";
            QVERIFY(QDir(workspace).exists() && QDir(home).exists());
            QCOMPARE(child->workingDirectory(), workspace);
            QCOMPARE(env.value("CODEX_HOME"), home);
            QCOMPARE(env.value("CODEX_SQLITE_HOME"), home);
            QCOMPARE(env.value("PWD"), workspace);
            QVERIFY(!env.contains("CODEX_THREAD_ID") && !env.contains("OPENAI_API_KEY"));
            QVERIFY(home != qEnvironmentVariable("CODEX_HOME") && home != qEnvironmentVariable("CODEX_SQLITE_HOME"));
            homes << home;
            transport.stop();
        }
        QVERIFY(homes[0] != homes[1]);
        QCOMPARE(homes[0], homes[2]);
        QVERIFY(!QFileInfo::exists(parent.filePath(".codex")));
        QVERIFY(!QFileInfo::exists(parent.filePath("CodexAgent")));
    }
#ifdef Q_OS_MACOS
    void packagedMacUsesSeparateProfile() {
#else
    void packagedWindowsUsesSeparateProfile() {
#endif
        const QString program = qEnvironmentVariable("MAICHAT_EXPECT_HOST_CLI");
        if (program.isEmpty()) QSKIP("Requires an isolated packaged Codex");
        QCOMPARE(HostCodexTransport::locate(), program);
        const QString workspace = HostCodexTransport::defaultWorkspace("test");
        QVERIFY(!workspace.isEmpty());
        QVERIFY(workspace != HostCodexTransport::defaultWorkspace("test-2"));
        const QString profile = QFileInfo(workspace).absolutePath() + "/home";
        // Never run the real CLI without a clean, disposable profile.
        QVERIFY(QFile::exists(profile + "/maichat-loopback-only"));
        HostCodexTransport transport;
        QSignalSpy messages(&transport, &HostCodexTransport::message);
        connect(&transport, &HostCodexTransport::connected, this, [&] {
            QVERIFY(transport.send({{"id", "probe"}, {"method", "initialize"},
                {"params", QJsonObject{{"clientInfo", QJsonObject{{"name","maichat_connector"},{"version","1"}}}}}}));
        });
        transport.start(program, false, {}, "test");
        auto* child = transport.findChild<QProcess*>();
        QVERIFY(child);
        QCOMPARE(child->program(), program);
        QCOMPARE(child->workingDirectory(), workspace);
        QCOMPARE(child->processEnvironment().value("CODEX_HOME"), profile);
        QCOMPARE(child->processEnvironment().value("CODEX_SQLITE_HOME"), profile);
        QVERIFY(!child->processEnvironment().contains("CODEX_THREAD_ID"));
        QVERIFY(!child->processEnvironment().contains("OPENAI_API_KEY"));
        QTRY_VERIFY_WITH_TIMEOUT(!messages.isEmpty(), 12000);
        const auto result = messages.first().first().toJsonObject()["result"].toObject();
        QCOMPARE(QFileInfo(result["codexHome"].toString()).canonicalFilePath(), QFileInfo(profile).canonicalFilePath());
        QVERIFY(result["userAgent"].toString().contains("0.177.4"));
        QVERIFY(child->processId() > 0);
        qInfo() << "Packaged connector PID" << child->processId() << "profile and cwd verified";
        transport.stop();
    }
#endif
    void missingProgram() {
        HostCodexConnection s("owner");
        QSignalSpy changed(&s, &HostCodexConnection::connectedChanged);
        s.connectHost("relative", false);
        QCOMPARE(changed.size(), 1);
        QVERIFY(!changed.front().first().toBool());
    }
    void accountHandshake_data() {
        QTest::addColumn<QString>("mode");
        for (auto name : {"login", "custom", "pending", "unsafe", "failed", "still-signed-out"})
            QTest::newRow(name) << QString::fromLatin1(name);
    }
    void accountHandshake() {
        QFETCH(QString, mode);
        qputenv("MAICHAT_CONNECTOR_LOGIN_TEST", mode.toUtf8());
        const auto restore = qScopeGuard([] { qunsetenv("MAICHAT_CONNECTOR_LOGIN_TEST"); });
        HostCodexConnection host("owner");
        int launches = 0;
        host.openLoginUrl = [&](const QUrl& url) {
            ++launches;
            return url.host() == "auth.openai.com";
        };
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
        QSignalSpy change(&host, &HostCodexConnection::connectedChanged);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        if (mode == "pending") {
            QTRY_COMPARE_WITH_TIMEOUT(launches, 1, 5000);
            QVERIFY(!host.ready());
            host.disconnectHost();
        }
        QTRY_VERIFY_WITH_TIMEOUT(!change.empty(), 5000);
        QCOMPARE(launches, mode == "custom" || mode == "unsafe" ? 0 : 1);
        const bool expected = mode == "login" || mode == "custom";
        QCOMPARE(host.ready(), expected);
        if (expected) QTRY_COMPARE_WITH_TIMEOUT(catalog.size(), 1, 5000);
        else QVERIFY(catalog.empty());
        host.disconnectHost();
    }
    void renameUsesOwnedThreadWithoutSelectingOrSending() {
        HostCodexConnection host("owner");
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
        QSignalSpy changed(&host, &HostCodexConnection::titleChanged);
        QSignalSpy selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        host.registerThread(catalog.first().first().toJsonArray().first().toObject());
        auto src = host.source("host-thread");
        QVERIFY(src);
        const auto check = [&](const QString& title, HostCodexSource::Audience audience, bool expected) {
            QJsonObject result;
            src->runCommand("rename", title, [&](auto r) { result = r; }, audience);
            QTRY_VERIFY(!result.isEmpty());
            QCOMPARE(result["ok"].toBool(), expected);
        };
        using Audience = HostCodexSource::Audience;
        check("blocked", Audience::Shared, false);
        check("  ", Audience::Owner, false);
        check(QString(97, 'x'), Audience::Owner, false);
        check("decline", Audience::Owner, false);
        QCOMPARE(changed.size(), 0);
        check("  Project notes  ", Audience::Owner, true);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(changed.first().at(0).toString(), QString("host-thread"));
        QCOMPARE(changed.first().at(1).toString(), QString("Project notes"));
        host.refresh();
        QTRY_COMPARE(catalog.size(), 2);
        const auto rows = catalog.last().first().toJsonArray();
        QCOMPARE(rows.first().toObject()["name"].toString(), QString("Project notes"));
        QCOMPARE(rows.last().toObject()["name"].toString(), QString("Second"));
        QCOMPARE(selected.size(), 0);
        host.disconnectHost();
    }
    void deleteRequiresOwnedThreadAndNativeAcknowledgement() {
        HostCodexConnection host("owner");
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
        QSignalSpy deleted(&host, &HostCodexConnection::threadDeleted);
        QSignalSpy notice(&host, &HostCodexConnection::notice);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        for (const auto& row : catalog.first().first().toJsonArray()) host.registerThread(row.toObject());
        host.deleteThread("external");
        QVERIFY(!notice.isEmpty());
        notice.clear();
        host.deleteThread("second-thread");
        QTRY_VERIFY(!notice.isEmpty());
        QVERIFY(host.source("second-thread") && !host.source("second-thread")->busy());
        QVERIFY(deleted.isEmpty());
        host.deleteThread("host-thread");
        QTRY_COMPARE(deleted.size(), 1);
        QVERIFY(!host.session("host-thread"));
        QVERIFY(host.session("second-thread"));
        host.refresh();
        QTRY_COMPARE(catalog.size(), 2);
        QCOMPARE(catalog.last().first().toJsonArray().size(), 1);
        host.disconnectHost();
    }
    void onlyMaiChatThreadsReachCatalog() {
        HostCodexConnection host("owner");
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage);
        QSignalSpy opening(&host, &HostCodexConnection::openingChanged);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        const auto rows = catalog.first().first().toJsonArray();
        QCOMPARE(rows.size(), 2);
        QCOMPARE(rows.at(0).toObject()["id"].toString(), QString("host-thread"));
        QCOMPARE(rows.at(1).toObject()["id"].toString(), QString("second-thread"));
        host.registerThread({{"id","external"},{"originator","codex_app"}});
        host.selectThread("external");
        QVERIFY(!host.session("external"));
        QCOMPARE(opening.size(), 0);
        host.disconnectHost();
    }
    void codexLimitsUseTheSameNumbersForCoreAndConnector() {
        const auto core = CodexStatus::Window::fromCore({{"used_percent", 12.5}, {"window_minutes", 300}});
        const auto connector = CodexStatus::Window::fromConnector({{"usedPercent", 12.5}, {"windowDurationMins", 300}});
        QCOMPARE(core.line(), QString("5h limit: 87.5% left"));
        QCOMPARE(core.line(), connector.line());
        QVERIFY(CodexStatus::Window::fromCore({{"window_minutes", 300}}).line().isEmpty());
        QVERIFY(CodexStatus::Window::fromCore({{"used_percent", 50}}).line().isEmpty());
        const auto exhausted = CodexStatus::Window::fromCore({{"used_percent", 105.1}, {"window_minutes", 10080}});
        QCOMPARE(exhausted.line(), QString("Weekly limit: 0% left"));
    }
    void codexStatusUsesOnlyReportedFields() {
        CodexStatus status;
        status.model = "gpt-6.1-sol";
        status.effort = "high";
        status.provider = "openai";
        status.directory = "/work/project";
        status.threadName = "Project";
        status.session = "owned-thread";
        status.context = "84% left (132K used / 828K)";
        status.mode = "build";
        status.policy = CodexStatus::fromPolicyCode("full_access");
        const auto embedded = status.markdown();
        QVERIFY(embedded.contains("**Model:** GPT-6.1-Sol (reasoning high)"));
        QVERIFY(embedded.startsWith("## OpenAI Codex\n"));
        QVERIFY(!embedded.contains("**Status:** Idle"));
        QVERIFY(embedded.contains("**Permissions:** Full Access"));
        QVERIFY(embedded.contains("**Collaboration mode:** Default"));
        QVERIFY(embedded.contains("**Context window:** 84% left (132K used / 828K)"));
        status.mode = "default";
        status.policy = MaiConversationPermissionPolicy::FullAccess;
        QCOMPARE(status.markdown(), embedded);
        status.policy = CodexStatus::fromPolicyCode("unknown");
        status.mode.clear();
        status.context.clear();
        status.threadName = "name\\path\n- **Account:** [bad](url)";
        const auto unreported = status.markdown();
        QVERIFY(!unreported.contains("Full Access") && !unreported.contains("**Account:**"));
        QVERIFY(!unreported.contains("[bad](url)") && !unreported.contains("84%"));
        QVERIFY(unreported.contains("**Permissions:** Not reported"));
        QVERIFY(unreported.contains("**Context window:** Waiting for usage"));
    }
    void ownerStatusRestoresCatalogThreadBeforeQuotaRead() {
        HostCodexConnection host("owner");
        host.formatUsage = [](MaiConversationUsage& usage) { usage.summary = std::to_string(usage.total); };
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage), selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        const auto row = catalog.first().first().toJsonArray().at(1).toObject();
        host.registerThread(row);
        auto source = host.source("second-thread");
        QVERIFY(source);
        auto port = host.session("second-thread")->port(MaiConversationSession::Access::OwnerRelay);
        QVERIFY(port);
        port->open({{"host-codex", "owner", "second-thread"}, 1}, [](auto) {});
        QString report;
        source->runCommand("status", {}, [&](QJsonObject r) { report = r["text"].toString(); },
                           HostCodexSource::Audience::Owner);
        QTRY_VERIFY(!report.isEmpty());
        QVERIFY(report.contains("**Account:** fixture@example.invalid"));
        QVERIFY(report.contains("Weekly limit: 36% left"));
        QVERIFY(report.contains("**Permissions:** Ask"));
        QVERIFY(report.contains("**Collaboration mode:** Default"));
        QVERIFY(report.contains("**Context window:** 18000"));
        QCOMPARE(selected.size(), 0);
        host.disconnectHost();
    }
    void localStatusIncludesReportedLimitsButSharedStatusDoesNot() {
        HostCodexConnection host("owner");
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage), selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        host.selectThread("second-thread");
        QTRY_COMPARE(selected.size(), 1);
        auto source = host.source("second-thread");
        QVERIFY(source);
        auto client = host.session("second-thread")->port(MaiConversationSession::Access::Local);
        client->open({{"host-codex","owner","second-thread"}, 1}, [](auto) {});
        QString local, shared;
        source->runCommand("status", {}, [&](QJsonObject r) { local = r["text"].toString(); },
                           HostCodexSource::Audience::Owner);
        QTRY_VERIFY(!local.isEmpty());
        QVERIFY(local.contains("**Account:** fixture@example.invalid (Pro)"));
        QVERIFY(local.contains("**Usage:** https://chatgpt.com/settings/usage"));
        QVERIFY(local.contains("### Limits") && local.contains("Weekly limit: 36% left (resets "));
        QVERIFY(!local.contains("5h limit") && !local.contains("/work/hidden"));
        source->runCommand("status", {}, [&](QJsonObject r) { shared = r["text"].toString(); });
        QVERIFY(shared.contains("**Session:** second-thread"));
        QVERIFY(!shared.contains("**Account:**") && !shared.contains("example.invalid") && !shared.contains("### Limits"));
        QVERIFY(!shared.contains("chatgpt.com/settings/usage") && !shared.contains("Weekly limit"));
        host.disconnectHost();
    }
    void connectorCommandsAreThreadScoped() {
        HostCodexConnection host("owner");
        QSignalSpy catalog(&host, &HostCodexConnection::catalogPage), selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(catalog.size(), 1);
        host.selectThread("host-thread");
        QTRY_COMPARE(selected.size(), 1);
        const auto source = host.source("host-thread");
        QVERIFY(source);
        auto client = host.session("host-thread")->port(MaiConversationSession::Access::Local);
        client->open({{"host-codex","owner","host-thread"}, 1}, [](auto) {});
        const auto run = [&](const QString& name, QString arg, bool success, const QString& output) {
            QJsonObject result;
            source->runCommand(name, arg, [&](const QJsonObject& r) { result = r; });
            QTRY_VERIFY(!result.isEmpty());
            QCOMPARE(result["ok"].toBool(), success);
            if (success) QVERIFY(result["text"].toString().contains(output));
        };
        run("status", {}, true, "## OpenAI Codex (v0.177.4)");
        run("status", {}, true, "**Agents.md:** AGENTS.md");
        run("status", {}, true, "**Model:** fixture");
        run("status", {}, true, "**Model provider:** test-provider");
        run("status", {}, true, "**Directory:** /work/project");
        run("status", {}, true, "**Session:** host-thread");
        run("models", {}, true, "fixture");
        run("model", "unknown", false, {});
        run("model", "fixture", true, "fixture");
        run("mode", "plan", true, "Plan");
        QJsonObject mode;
        source->runCommand("mode", {}, [&](QJsonObject r) { mode = r; });
        QTRY_COMPARE(mode["mode"].toString(), QString("plan"));
        run("mode", "invalid", false, {});
        run("status", {}, true, "**Collaboration mode:** Plan");
        run("build", {}, true, "Build");
        run("goal", "review changes", true, "review changes");
        run("goal", "pause", true, "paused");
        run("btw", "side question", true, "side question");
        run("compact", {}, true, "压缩");
        run("interrupt", {}, false, {});
        run("diff", "--no-index", false, {});
        run("clear", "other-thread", false, {});
        run("clear", {}, true, "清空");
        QCOMPARE(selected.size(), 1);
        QCOMPARE(host.source("host-thread"), source);
        host.disconnectHost();
    }

    void webSearchLifecycle() {
        HostCodexConnection host("owner");
        QSignalSpy rows(&host, &HostCodexConnection::catalogPage), selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 1);
        host.selectThread("host-thread");
        QTRY_COMPARE(selected.size(), 1);
        auto src = host.source("host-thread");
        MaiConversationScope scope{{"host-codex", "owner", "host-thread"}, 3};
        std::vector<MaiConversationPart> tools;
        std::optional<MaiConversationHistoryResult> page;
        src->open(scope, [&](const MaiConversationEvent& e) {
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body)) {
                if (m->parts.front().kind == MaiConversationPartKind::Tool) tools.push_back(m->parts.front());
            }
            if (auto* h = std::get_if<MaiConversationHistoryResult>(&e.body)) page = *h;
        });
        src->dispatch({scope,"search",MaiConversationSend{"search-fixture"}});
        QTRY_COMPARE(tools.size(), std::size_t(3));
        QCOMPARE(tools[0].toolState, MaiConversationToolState::Running);
        QCOMPARE(tools[1].toolState, MaiConversationToolState::Completed);
        QCOMPARE(tools[1].text, std::string("Codex Automations"));
        QCOMPARE(tools[2].toolState, MaiConversationToolState::Failed);
        src->dispatch({scope,"read",MaiConversationHistoryRead{}});
        QTRY_VERIFY(page.has_value());
        QCOMPARE(page->messages.size(), std::size_t(3));
        QCOMPARE(page->messages[1].parts.front().toolState, MaiConversationToolState::Completed);
        QCOMPARE(page->messages[2].parts.front().toolState, MaiConversationToolState::Failed);
        host.disconnectHost();
    }
    void replyBoundary_data() {
        QTest::addColumn<QString>("status");
        for (auto status : {"completed", "snapshot", "failed", "interrupted", "inProgress"})
            QTest::newRow(status) << QString(status);
    }

    void replyBoundary() {
        QFETCH(QString, status);
        HostCodexConnection host("owner");
        QSignalSpy rows(&host, &HostCodexConnection::catalogPage), selected(&host, &HostCodexConnection::selected);
        host.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 1);
        host.selectThread("host-thread");
        QTRY_COMPARE(selected.size(), 1);
        auto src = host.source("host-thread");
        MaiConversationScope scope{{"host-codex", "owner", "host-thread"}, 5};
        int tools = 0, deltas = 0, ended = 0, receipts = 0;
        std::vector<MaiConversationMessage> replies;
        std::vector<std::string> liveOrder;
        std::optional<MaiConversationHistoryResult> page;
        const auto reply = [](const MaiConversationMessage& m) {
            return m.role == MaiConversationRole::Assistant && m.parts.front().kind == MaiConversationPartKind::Text;
        };
        src->open(scope, [&](const MaiConversationEvent& e) {
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body)) {
                if (reply(*m)) replies.push_back(*m);
                liveOrder.push_back(m->id);
                if (m->parts.front().kind == MaiConversationPartKind::Tool) ++tools;
            }
            if (auto* h = std::get_if<MaiConversationHistoryResult>(&e.body)) page = *h;
            receipts += std::holds_alternative<MaiConversationInputReceipt>(e.body);
            deltas += std::holds_alternative<MaiConversationTextDelta>(e.body);
            ended += std::holds_alternative<MaiConversationTurnOutcome>(e.body);
        });
        src->dispatch({scope,"prompt",MaiConversationSend{"boundary-" + status.toStdString()}});
        const bool success = status=="completed" || status=="snapshot";
        if (status!="inProgress") QTRY_COMPARE(ended,1);
        QTRY_COMPARE(tools,2);
        QCOMPARE(receipts,1);
        src->dispatch({scope,"read",MaiConversationHistoryRead{}});
        QTRY_VERIFY(page.has_value());
        QCOMPARE(deltas,0);
        std::vector<std::string> expected{"real-turn/user","real-turn/assistant","real-turn/cmd",
                                         "real-turn/step2","real-turn/cmd2"};
        if (success) expected.push_back("real-turn/final");
        QCOMPARE(liveOrder,expected);
        QCOMPARE(page->messages.size(),expected.size());
        QCOMPARE(page->messages.at(2).parts.front().toolState, MaiConversationToolState::Declined);
        QCOMPARE(page->messages.at(4).parts.front().toolState, MaiConversationToolState::Failed);
        QCOMPARE(replies.size(),size_t(success ? 3 : 2));
        QCOMPARE(replies[0].parts.front().text,std::string("progress"));
        QCOMPARE(replies[1].parts.front().text,std::string("checking"));
        if (success) QCOMPARE(replies[2].parts.front().text,std::string("done"));
        for (size_t n=0;n<expected.size();++n) {
            const auto& item=page->messages[n];
            QCOMPARE(item.id,expected[n]);
            if (n) QVERIFY(item.createdMillis>page->messages[n-1].createdMillis);
            if (reply(item)) {
                QCOMPARE(item.createdMillis,replies[(n-1)/2].createdMillis);
                QCOMPARE(item.parts.front().text,replies[(n-1)/2].parts.front().text);
                QVERIFY(item.completedMillis>0);
            }
        }
        host.disconnectHost();
    }

    void independentHostRoundTrip() {
        HostCodexConnection s("owner");
        QSignalSpy rows(&s, &HostCodexConnection::catalogPage), selection(&s, &HostCodexConnection::selected);
        s.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 1);
        QCOMPARE(rows[0][0].toJsonArray().size(), 2);
        s.selectThread("host-thread");
        QTRY_COMPARE(selection.size(), 1);
        MaiConversationScope scope{{"host-codex", "owner", "host-thread"}, 5};
        int streamed = 0, denied = 0, ended = 0, errors = 0;
        QStringList receipts;
        std::string ticket, question;
        bool answered = false;
        MaiConversationHistoryResult page;
        auto src = s.source(QString::fromStdString(scope.identity.conversationId));
        QVERIFY(src);
        src->open(scope, [&](const MaiConversationEvent& e) {
            if (auto* a = std::get_if<MaiConversationApproval>(&e.body)) ticket = a->permissionId;
            if (auto* r = std::get_if<MaiConversationInputReceipt>(&e.body))
                receipts.append(QString::fromStdString(r->requestId));
            if (auto* h = std::get_if<MaiConversationHistoryResult>(&e.body)) page = *h;
            if (auto* delta = std::get_if<MaiConversationTextDelta>(&e.body)) streamed += delta->text == "stream";
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body)) denied += m->parts[0].text == "denied";
            if (auto* t = std::get_if<MaiConversationTurnOutcome>(&e.body))
                ended += t->state == MaiConversationTurnState::Canceled;
            if (auto* q = std::get_if<MaiConversationQuestion>(&e.body)) question = q->questionId;
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body)) answered |= m->parts[0].text == "answered";
            errors += std::holds_alternative<MaiConversationFailure>(e.body);
        });
        src->dispatch({scope, "read", MaiConversationHistoryRead{}});
        QTRY_COMPARE(page.messages.size(), size_t(1));
        QCOMPARE(page.nextCursor, std::string("opaque"));
        QCOMPARE(page.messages[0].parts[0].text, std::string("saved answer"));
        auto stale = scope;
        stale.generation--;
        src->dispatch({stale, "stale", MaiConversationSend{"not sent"}});
        src->dispatch({scope, "one", MaiConversationSend{"first"}});
        QTRY_VERIFY(!ticket.empty());
        QCOMPARE(streamed, 0);
        QCOMPARE(receipts, QStringList{"one"});
        src->dispatch({scope, "deny", MaiConversationPermissionDecision{ticket, "decline"}});
        QTRY_VERIFY(!question.empty());
        QCOMPARE(denied, 0);
        src->dispatch({scope, "answer", MaiConversationQuestionAnswer{question, {{"here"}}}});
        // An accepted question may produce text before a later interruption.
        src->dispatch({scope, "again", MaiConversationPermissionDecision{ticket, "accept"}});
        QCOMPARE(errors, 1);
        src->dispatch({scope, "two", MaiConversationSend{"second"}});
        QTRY_COMPARE(receipts.size(), 2);
        QCOMPARE(receipts.back(), QString("two"));
        src->dispatch({scope, "cancel", MaiConversationInterrupt{"real-turn"}});
        QTRY_COMPARE(ended, 1);
        QVERIFY(!answered && !denied && !streamed);
        s.disconnectHost();
        QVERIFY(!src->capabilities().send);
        s.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 2);
        src->dispatch({scope, "old", MaiConversationSend{"stale"}});
        QTest::qWait(30);
        QCOMPARE(receipts.size(), 2);
        s.disconnectHost();
    }
    void parallelApprovalsAndStops() {
        HostCodexConnection c("owner");
        QSignalSpy rows(&c, &HostCodexConnection::catalogPage), selected(&c, &HostCodexConnection::selected);
        c.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 1);
        c.selectThread("host-thread");
        QTRY_COMPARE(selected.size(), 1);
        auto a = c.source("host-thread");
        QVERIFY(a);
        MaiConversationScope sa{{"host-codex", "owner", "host-thread"}, 1},
            sb{{"host-codex", "owner", "second-thread"}, 2};
        std::string ticketA, ticketB, streamA, streamB;
        int bad = 0, completed = 0, canceled = 0, rejected = 0;
        a->open(sa, [&](const MaiConversationEvent& e) {
            if (e.scope.identity.conversationId != "host-thread") ++bad;
            if (auto* delta = std::get_if<MaiConversationTextDelta>(&e.body)) streamA += delta->text;
            if (auto* item = std::get_if<MaiConversationApproval>(&e.body)) ticketA = item->permissionId;
            if (auto* t = std::get_if<MaiConversationTurnOutcome>(&e.body)) {
                if (t->state == MaiConversationTurnState::Completed && t->turnId == "real-turn")
                    ++completed;
                else
                    ++bad;
            }
        });
        a->dispatch({sa, "same-input", MaiConversationSend{"A"}});
        QTRY_VERIFY(!ticketA.empty());
        QVERIFY(!c.releaseIdleThread("host-thread"));
        QTemporaryDir dir;
        c.createThread(dir.path());
        QTRY_COMPARE(selected.size(), 2);
        auto b = c.source("second-thread");
        QVERIFY(b && a != b);
        b->open(sb, [&](const MaiConversationEvent& e) {
            if (e.scope.identity.conversationId != "second-thread") ++bad;
            if (auto* delta = std::get_if<MaiConversationTextDelta>(&e.body)) streamB += delta->text;
            if (auto* item = std::get_if<MaiConversationApproval>(&e.body)) ticketB = item->permissionId;
            if (std::holds_alternative<MaiConversationFailure>(e.body)) ++rejected;
            if (auto* t = std::get_if<MaiConversationTurnOutcome>(&e.body)) {
                if (t->state == MaiConversationTurnState::Canceled && t->turnId == "second-turn")
                    ++canceled;
                else
                    ++bad;
            }
        });
        b->dispatch({sb, "same-input", MaiConversationSend{"B"}});
        QTRY_VERIFY(!ticketB.empty());
        QVERIFY(ticketA != ticketB && a->busy() && b->busy());
        QVERIFY(streamA.empty() && streamB.empty());
        b->dispatch({sb, "cross", MaiConversationPermissionDecision{ticketA, "accept"}});
        b->dispatch({sb, "wrong-turn", MaiConversationInterrupt{"real-turn"}});
        QCOMPARE(rejected, 2);
        b->dispatch({sb, "stop", MaiConversationInterrupt{"second-turn"}});
        QTRY_COMPARE(canceled, 1);
        QVERIFY(!b->busy() && a->busy() && c.hasActiveThreads());
        c.selectThread("host-thread");
        QCOMPARE(c.source("host-thread").get(), a.get());
        a->dispatch({sa, "approve", MaiConversationPermissionDecision{ticketA, "accept"}});
        QTRY_COMPARE(completed, 1);
        QVERIFY(!c.hasActiveThreads());
        QCOMPARE(bad, 0);
        c.disconnectHost();
        QVERIFY(!a->capabilities().send && !b->capabilities().send);
    }

    void isolatedInstalledCli() {
        const auto program = qEnvironmentVariable("MAICHAT_ISOLATED_HOST_CLI");
        if (program.isEmpty()) QSKIP("Requires an isolated external Codex fixture");
        QTemporaryDir home;
        QVERIFY(home.isValid());
        const auto socket = qEnvironmentVariable("MAICHAT_ISOLATED_HOST_SOCKET");
        const bool attach = !socket.isEmpty();
        const auto root = qEnvironmentVariable("CODEX_HOME");
        QFile config(root + "/config.toml");
        QVERIFY(!root.isEmpty() && QFileInfo::exists(root + "/maichat-loopback-only"));
        QVERIFY(config.open(QIODevice::ReadOnly));
        QVERIFY(config.readAll().contains("base_url=\"http://127.0.0.1:"));
        HostCodexConnection owner("test");
        if (attach) {
            // Run a separate client first and hold its supplier response
            // until the connector has observed the in-progress turn.
            QSignalSpy catalog(&owner, &HostCodexConnection::catalogPage),
                selected(&owner, &HostCodexConnection::selected);
            owner.connectHost(program, true, socket);
            QTRY_COMPARE_WITH_TIMEOUT(catalog.size(), 1, 16000);
            owner.createThread(home.path());
            QTRY_COMPARE_WITH_TIMEOUT(selected.size(), 1, 12000);
            MaiConversationScope other{{"host-codex", "test", selected.front().front().toString().toStdString()},
                                       44};
            auto own = owner.source(QString::fromStdString(other.identity.conversationId));
            QVERIFY(own);
            own->open(other, [](const auto&) {});
            own->dispatch({other, "original", MaiConversationSend{"ping"}});
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(root + "/started"), 12000);
        }
        HostCodexConnection s("test");
        QSignalSpy rows(&s, &HostCodexConnection::catalogPage), selection(&s, &HostCodexConnection::selected);
        connect(&s, &HostCodexConnection::notice, this, [](const QString& t) { qWarning() << t; });
        connect(&s, &HostCodexConnection::connectedChanged, this, [](bool, const QString& t) { qInfo() << t; });
        s.connectHost(program, attach, socket);
        QTRY_VERIFY_WITH_TIMEOUT(!rows.isEmpty(), 16000);
        if (attach) {
            const auto data = rows.front().front().toJsonArray();
            QVERIFY(!data.isEmpty());
            s.selectThread(data[0].toObject().value("id").toString());
        } else
            s.createThread(home.path());
        QTRY_COMPARE_WITH_TIMEOUT(selection.size(), 1, 25000);
        MaiConversationScope scope{{"host-codex", "test", selection.front().front().toString().toStdString()}, 1};
        const auto nativeId = QString::fromStdString(scope.identity.conversationId);
        const auto session = s.session(nativeId);
        QVERIFY(session);
        auto src = session->port(MaiConversationSession::Access::Local);
        if (qEnvironmentVariableIsSet("MAICHAT_ISOLATED_QUEUED")) {
            // The fixture emits a partial answer, then waits for our release.
            // A steer must neither truncate that answer nor get lost at the boundary.
            int receipts = 0;
            bool live = false, failed = false, canceled = false;
            src->open(scope, [&](const MaiConversationEvent& event) {
                if (auto* active = std::get_if<MaiConversationActivity>(&event.body))
                    live = active->running;
                if (auto* r = std::get_if<MaiConversationInputReceipt>(&event.body);
                    r && r->requestId == "follow") ++receipts;
                if (auto* result = std::get_if<MaiConversationTurnOutcome>(&event.body))
                    canceled = result->state == MaiConversationTurnState::Canceled;
                failed |= std::holds_alternative<MaiConversationFailure>(event.body);
            });
            if (attach) src->dispatch({scope, "history", MaiConversationHistoryRead{}});
            else src->dispatch({scope, "initial", MaiConversationSend{"owned-start"}});
            QTRY_VERIFY_WITH_TIMEOUT(live && QFileInfo::exists(root + "/started"), 15000);
            src->dispatch({scope, "follow", MaiConversationSend{"owned-supplement"}});
            QTest::qWait(900);
            QVERIFY(!failed && live && !QFileInfo::exists(root + "/premature"));
            if (qEnvironmentVariableIsSet("MAICHAT_ISOLATED_STOP_QUEUED")) {
                src->dispatch({scope, "stop", MaiConversationInterrupt{}});
                QTRY_VERIFY_WITH_TIMEOUT(canceled && !live, 10000);
                QCOMPARE(receipts, 0);
                QVERIFY(!QFileInfo::exists(root + "/premature"));
                QVERIFY(!QFileInfo::exists(root + "/followed"));
                s.disconnectHost();
                return;
            }
            QFile release(root + "/release");
            QVERIFY(release.open(QIODevice::WriteOnly));
            release.close();
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(root + "/followed"), 15000);
            QTRY_VERIFY_WITH_TIMEOUT(receipts == 1 && !live, 10000);
            QVERIFY(!failed && !QFileInfo::exists(root + "/premature"));
            s.disconnectHost();
            return;
        }
        if (qEnvironmentVariableIsSet("MAICHAT_ISOLATED_PARALLEL")) {
            // One real server, two native threads. The fixture holds A's
            // response until B has finished; sequential dispatch cannot pass.
            bool endedA = false, endedB = false, failed = false;
            std::string answerA, answerB;
            auto observe = [&](const MaiConversationEvent& event, std::string& answer, bool& ended) {
                if (auto* msg = std::get_if<MaiConversationMessage>(&event.body);
                    msg && msg->role == MaiConversationRole::Assistant && msg->completedMillis)
                    answer = msg->parts.at(0).text;
                if (auto* result = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
                    failed |= result->state != MaiConversationTurnState::Completed;
                    ended = true;
                }
                failed |= std::holds_alternative<MaiConversationFailure>(event.body);
            };
            src->open(scope, [&](const auto& event) { observe(event, answerA, endedA); });
            src->dispatch({scope, "first", MaiConversationSend{"owned-concurrent-A"}});
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(root + "/started"), 10000);
            s.createThread(home.path());
            QTRY_COMPARE_WITH_TIMEOUT(selection.size(), 2, 10000);
            const auto id = selection.back().front().toString();
            QVERIFY(id.toStdString() != scope.identity.conversationId);
            auto second = s.session(id)->port(MaiConversationSession::Access::SameAccount);
            QVERIFY(second);
            MaiConversationScope other{{"host-codex", "test", id.toStdString()}, 2};
            second->open(other, [&](const auto& event) { observe(event, answerB, endedB); });
            second->dispatch({other, "second", MaiConversationSend{"owned-concurrent-B"}});
            QTRY_VERIFY_WITH_TIMEOUT(endedB, 12000);
            QVERIFY(!endedA && s.source(nativeId)->busy() && !s.source(id)->busy());
            QCOMPARE(answerB, std::string("Answer B"));
            QFile release(root + "/release");
            QVERIFY(release.open(QIODevice::WriteOnly));
            release.close();
            QTRY_VERIFY_WITH_TIMEOUT(endedA, 10000);
            QCOMPARE(answerA, std::string("Answer A"));
            QVERIFY(!failed && !s.hasActiveThreads());
            s.disconnectHost();

            // Both starts used home.path(). A new connection must recover two
            // independent histories, even when their working directories match.
            rows.clear();
            selection.clear();
            s.connectHost(program, false);
            QTRY_VERIFY_WITH_TIMEOUT(!rows.isEmpty(), 16000);
            const auto catalog = rows.front().front().toJsonArray();
            QCOMPARE(catalog.size(), 2);
            QSet<QString> remaining{nativeId, id};
            for (const auto& entry : catalog) {
                const auto row = entry.toObject();
                QCOMPARE(QDir(row["cwd"].toString()).canonicalPath(), QDir(home.path()).canonicalPath());
                const auto thread = row["id"].toString();
                QVERIFY(remaining.remove(thread));
                s.selectThread(thread);
                QTRY_COMPARE_WITH_TIMEOUT(selection.size(), 1, 12000);
                QCOMPARE(selection.takeFirst().front().toString(), thread);
                MaiConversationScope restored{{"host-codex", "test", thread.toStdString()}, 3};
                QVERIFY(s.session(thread));
                const auto port = s.session(thread)->port(MaiConversationSession::Access::Local);
                auto answers = std::make_shared<QStringList>();
                port->open(restored, [answers](const MaiConversationEvent& event) {
                    if (auto* page = std::get_if<MaiConversationHistoryResult>(&event.body))
                        for (const auto& message : page->messages)
                            if (message.role == MaiConversationRole::Assistant && !message.parts.empty())
                                answers->append(QString::fromStdString(message.parts.front().text));
                });
                port->dispatch({restored, "restored", MaiConversationHistoryRead{}});
                QTRY_COMPARE_WITH_TIMEOUT(answers->size(), 1, 10000);
                QCOMPARE(answers->first(), thread == nativeId ? QString("Answer A") : QString("Answer B"));
            }
            s.disconnectHost();
            return;
        }
        bool deltas = false, initial = false, failed = false;
        bool receipt = false, answer = false, terminal = false, history = false, live = false;
        bool observed = false;
        const bool steps = qEnvironmentVariableIsSet("MAICHAT_ISOLATED_STEPS");
        QStringList liveSteps, historySteps, viewerSteps;
        const auto record = [](QStringList& list, const MaiConversationMessage& row) {
            if (row.role != MaiConversationRole::Assistant || row.parts.empty()) return;
            const auto& part = row.parts.front();
            if (part.kind == MaiConversationPartKind::Tool) {
                if (part.toolState == MaiConversationToolState::Completed) list.append("tool");
            } else if (part.kind == MaiConversationPartKind::Text) list.append(QString::fromStdString(part.text));
        };
        int foreignReplies = 0;
        src->open(scope, [&](const MaiConversationEvent& e) {
            if (auto* d = std::get_if<MaiConversationTextDelta>(&e.body)) deltas |= d->text == "The loopback answer";
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body))
                answer |= m->parts[0].text == "The loopback answer";
            if (steps) {
                if (const auto* row = std::get_if<MaiConversationMessage>(&e.body)) record(liveSteps,*row);
                if (const auto* h = std::get_if<MaiConversationHistoryResult>(&e.body); h && h->requestId=="history")
                    for (const auto& row : h->messages) record(historySteps,row);
            }
            if (auto* r = std::get_if<MaiConversationInputReceipt>(&e.body)) receipt |= r->requestId == "probe";
            if (auto* t = std::get_if<MaiConversationTurnOutcome>(&e.body))
                terminal |= t->state == MaiConversationTurnState::Completed;
            if (auto* activity = std::get_if<MaiConversationActivity>(&e.body)) live |= activity->running;
            if (auto* h = std::get_if<MaiConversationHistoryResult>(&e.body)) {
                if (h->requestId == "snapshot") initial = attach ? !h->messages.empty() : h->messages.empty();
                if (h->requestId == "history") history = !h->messages.empty();
            }
            failed |= std::holds_alternative<MaiConversationFailure>(e.body);
        });
        auto viewer = session->port(MaiConversationSession::Access::ReadOnly);
        MaiConversationBinding client;
        viewer->open(client.activate(scope.identity), [&](const MaiConversationEvent& event) {
            if (const auto* m = std::get_if<MaiConversationMessage>(&event.body))
                observed |= m->role == MaiConversationRole::Assistant && m->parts[0].text == "The loopback answer";
            if (steps) if (const auto* row=std::get_if<MaiConversationMessage>(&event.body)) record(viewerSteps,*row);
            if (std::holds_alternative<MaiConversationHistoryResult>(event.body) ||
                std::holds_alternative<MaiConversationInputReceipt>(event.body)) ++foreignReplies;
        });
        src->dispatch({scope, "snapshot", MaiConversationHistoryRead{}});
        if (!attach)
            // The loopback supplier verifies Codex actually received pixels.
            src->dispatch({scope, "probe", MaiConversationSend{"ping", {
                "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII="}}});
        else {
            QTRY_VERIFY(initial && live);
            QFile release(root + "/release");
            QVERIFY(release.open(QIODevice::WriteOnly));
            release.close();
        }
        QTRY_VERIFY_WITH_TIMEOUT(terminal, 15000);
        QVERIFY(live);
        QVERIFY(answer);
        QVERIFY(!deltas);
        QCOMPARE(receipt, !attach);
        src->dispatch({scope, "history", MaiConversationHistoryRead{}});
        QTRY_VERIFY(history);
        QVERIFY(initial && observed);
        if (steps) {
            const QStringList expected{"first check","tool","second check","tool","The loopback answer"};
            QCOMPARE(liveSteps,expected);
            QCOMPARE(viewerSteps,expected);
            QCOMPARE(historySteps,expected);
            s.disconnectHost();
            return;
        }
        QCOMPARE(foreignReplies, 0);
        QVERIFY(!failed);
        if (!attach) {
            // All commands run against the installed CLI with only the
            // disposable loopback supplier. No second thread may be created.
            const auto call = [&](const QString& name, const QString& arg) {
                QJsonObject result;
                s.source(nativeId)->runCommand(name, arg, [&](QJsonObject value) { result = value; });
                QTRY_VERIFY_WITH_TIMEOUT(!result.isEmpty(), 15000);
                QVERIFY2(result["ok"].toBool(), qPrintable(name + " " + result["error"].toString()));
            };
            // Repository diffs are no longer a conversation command.
            QJsonObject removed;
            s.source(nativeId)->runCommand("diff", "--cached", [&](QJsonObject r) { removed = r; });
            QTRY_VERIFY(!removed.isEmpty());
            QVERIFY(!removed["ok"].toBool());
            call("plan", {});
            call("build", {});
            call("goal", {});
            call("btw", "side-question");
            call("clear", {});
            QVERIFY(!s.source(nativeId)->busy());
            terminal = answer = false;
            src->dispatch({scope, "post-clear", MaiConversationSend{"post-clear-marker"}});
            QTRY_VERIFY_WITH_TIMEOUT(terminal && answer, 15000);
            QCOMPARE(selection.size(), 1);
            QVERIFY(!failed);
            QJsonObject renamed;
            s.source(nativeId)->runCommand("rename", "Loopback notes", [&](auto r) { renamed = r; }, HostCodexSource::Audience::Owner);
            QTRY_VERIFY_WITH_TIMEOUT(renamed["ok"].toBool(), 10000);
        }
        s.disconnectHost();
        // The creator must survive a new catalog lookup with no in-memory
        // record of the successful start.
        rows.clear();
        s.connectHost(program, attach, socket);
        QTRY_VERIFY_WITH_TIMEOUT(!rows.isEmpty(), 16000);
        const auto restored = rows.front().front().toJsonArray();
        QCOMPARE(restored.size(), 1);
        QCOMPARE(restored.first().toObject()["id"].toString(), nativeId);
        QCOMPARE(restored.first().toObject()["originator"].toString(), QString("maichat_connector"));
        if (!attach) {
            QCOMPARE(restored.first().toObject()["name"].toString(), QString("Loopback notes"));
            // A phone can query the restored room before anyone opens it on
            // the computer. This must load only that thread, without a turn.
            selection.clear();
            s.registerThread(restored.first().toObject());
            QJsonObject renameResult;
            s.source(nativeId)->runCommand("rename", "Catalog notes", [&](auto r) { renameResult = r; },
                                           HostCodexSource::Audience::Owner);
            QTRY_VERIFY_WITH_TIMEOUT(renameResult["ok"].toBool(), 10000);
            auto relay = s.session(nativeId)->port(MaiConversationSession::Access::OwnerRelay);
            ++scope.generation;
            relay->open(scope, [](auto) {});
            QJsonObject report;
            s.source(nativeId)->runCommand("status", {}, [&](auto result) { report = result; },
                                           HostCodexSource::Audience::Owner);
            QTRY_VERIFY_WITH_TIMEOUT(!report.isEmpty(), 12000);
            QVERIFY(report["ok"].toBool());
            const auto body = report["text"].toString();
            QVERIFY(body.contains("**Session:** " + nativeId));
            QVERIFY(body.contains("**Thread name:** Catalog notes"));
            QVERIFY(body.contains("**Collaboration mode:** Default"));
            QVERIFY(!body.contains("**Account:**") && !body.contains("### Limits"));
            QVERIFY(selection.isEmpty());
            s.selectThread(nativeId);
            QTRY_COMPARE_WITH_TIMEOUT(selection.size(), 1, 12000);
            auto reopened = s.session(nativeId)->port(MaiConversationSession::Access::Local);
            ++scope.generation;
            QStringList inputs;
            reopened->open(scope, [&](const MaiConversationEvent& event) {
                if (const auto* page = std::get_if<MaiConversationHistoryResult>(&event.body))
                    for (const auto& msg : page->messages)
                        if (msg.role == MaiConversationRole::User && !msg.parts.empty())
                            inputs.append(QString::fromStdString(msg.parts.front().text));
            });
            reopened->dispatch({scope, "after-restart", MaiConversationHistoryRead{}});
            QTRY_COMPARE_WITH_TIMEOUT(inputs, QStringList{"post-clear-marker"}, 10000);
            reopened->close();
            // Only the disposable loopback thread created by this test is eligible.
            QSignalSpy deleted(&s, &HostCodexConnection::threadDeleted);
            s.deleteThread(nativeId);
            QTRY_COMPARE_WITH_TIMEOUT(deleted.size(), 1, 10000);
            QVERIFY(!s.session(nativeId));
            s.disconnectHost();
            rows.clear();
            s.connectHost(program, false);
            QTRY_VERIFY_WITH_TIMEOUT(!rows.isEmpty(), 16000);
            QVERIFY(rows.first().first().toJsonArray().isEmpty());
        }
        s.disconnectHost();
    }
};
int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "app-server") return fixture();
#ifdef Q_OS_WIN
    // The real CLI probes provide their own marked profile. Normal fake-host tests
    // must not leave account trees under the signed-in Windows user's AppData.
    QTemporaryDir local;
    if (!local.isValid()) return 1;
    if (!qEnvironmentVariableIsSet("MAICHAT_EXPECT_HOST_CLI") &&
        !qEnvironmentVariableIsSet("MAICHAT_ISOLATED_HOST_CLI"))
        qputenv("LOCALAPPDATA", local.path().toUtf8());
#endif
    QCoreApplication app(argc, argv);
    HostCodexConnectorTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "HostCodexConnectorTest.moc"
