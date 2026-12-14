// Run this executable as the external CLI fixture as well as the test client.
// No installed account, external login, network or platform shell is required.
#include "connector/HostCodexSource.h"
#include <QCoreApplication>
#include <QFile>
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
    const QJsonObject thread{{"id", "host-thread"}, {"name", "Fixture"}};
    const QJsonObject turn{{"id", "real-turn"}, {"status", "inProgress"}, {"startedAt", 1700000000}};
    for (std::string line; std::getline(std::cin, line);) {
        const auto j = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto p = j["params"].toObject();
        const auto method = j["method"].toString();
        auto reply = [&](const QJsonObject& value) { send({{"id", j["id"]}, {"result", value}}); };
        auto notify = [&](const QString& method, QJsonObject args) {
            args["threadId"] = "host-thread";
            args["turnId"] = "real-turn";
            send({{"method", method}, {"params", args}});
        };
        if (method == "initialize")
            reply({});
        else if (method == "thread/list")
            reply({{"data", QJsonArray{thread}}});
        else if (method == "thread/resume" || method == "thread/start")
            reply({{"thread", thread}, {"model", "fixture"}});
        else if (method == "model/list")
            reply({{"data", QJsonArray{QJsonObject{{"model", "fixture"}, {"displayName", "Test"}}}}});
        else if (method == "thread/turns/list") {
            QJsonObject item{{"id", "prev"}, {"type", "agentMessage"}, {"text", "saved answer"}};
            QJsonObject old{
                {"id", "older"}, {"status", "completed"}, {"items", QJsonArray{item}}, {"startedAt", 1699999000}};
            if (p["cursor"] == "opaque")
                reply({{"data", QJsonArray{}}});
            else
                reply({{"data", QJsonArray{old}}, {"nextCursor", "opaque"}});
        } else if (method == "turn/start") {
            reply({{"turn", turn}});
            notify("turn/started", {{"turn", turn}});
            QJsonObject user{{"type", "userMessage"},
                             {"clientId", p["clientUserMessageId"]},
                             {"id", "user"},
                             {"content", p["input"]}};
            notify("item/completed", {{"item", user}});
            const QJsonObject ai{{"type", "agentMessage"}, {"id", "assistant"}, {"text", ""}};
            notify("item/started", {{"item", ai}});
            notify("item/agentMessage/delta", {{"itemId", "assistant"}, {"delta", "stream"}});
            send({{"id", 17},
                  {"method", "item/commandExecution/requestApproval"},
                  {"params", QJsonObject{{"threadId", "host-thread"},
                                         {"turnId", "real-turn"},
                                         {"itemId", "cmd"},
                                         {"command", "fixture only"}}}});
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
        } else if (method == "turn/interrupt" && p["turnId"] == "real-turn") {
            reply({});
            notify("turn/completed", {{"turn", QJsonObject{{"id", "real-turn"}, {"status", "interrupted"}}}});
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
    void missingProgram() {
        HostCodexSource s("owner");
        QSignalSpy changed(&s, &HostCodexSource::connectedChanged);
        s.connectHost("relative", false);
        QCOMPARE(changed.size(), 1);
        QVERIFY(!changed.front().first().toBool());
    }
    void independentHostRoundTrip() {
        HostCodexSource s("owner");
        QSignalSpy rows(&s, &HostCodexSource::catalogPage), selection(&s, &HostCodexSource::selected);
        s.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 1);
        QCOMPARE(rows[0][0].toJsonArray().size(), 1);
        s.selectThread("host-thread");
        QTRY_COMPARE(selection.size(), 1);
        MaiConversationScope scope{{"host-codex", "owner", "host-thread"}, 5};
        int streamed = 0, denied = 0, ended = 0, errors = 0;
        QStringList receipts;
        std::string ticket, question;
        bool answered = false;
        MaiConversationHistoryResult page;
        s.open(scope, [&](const MaiConversationEvent& e) {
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
        s.dispatch({scope, "read", MaiConversationHistoryRead{}});
        QTRY_COMPARE(page.messages.size(), size_t(1));
        QCOMPARE(page.nextCursor, std::string("opaque"));
        QCOMPARE(page.messages[0].parts[0].text, std::string("saved answer"));
        auto stale = scope;
        stale.generation--;
        s.dispatch({stale, "stale", MaiConversationSend{"not sent"}});
        s.dispatch({scope, "one", MaiConversationSend{"first"}});
        QTRY_VERIFY(!ticket.empty());
        QCOMPARE(streamed, 1);
        QCOMPARE(receipts, QStringList{"one"});
        s.dispatch({scope, "deny", MaiConversationPermissionDecision{ticket, "decline"}});
        QTRY_COMPARE(denied, 1);
        QTRY_VERIFY(!question.empty());
        s.dispatch({scope, "answer", MaiConversationQuestionAnswer{question, {{"here"}}}});
        QTRY_VERIFY(answered);
        s.dispatch({scope, "again", MaiConversationPermissionDecision{ticket, "accept"}});
        QCOMPARE(errors, 1);
        s.dispatch({scope, "two", MaiConversationSend{"second"}});
        QTRY_COMPARE(receipts.size(), 2);
        QCOMPARE(receipts.back(), QString("two"));
        s.dispatch({scope, "cancel", MaiConversationInterrupt{"real-turn"}});
        QTRY_COMPARE(ended, 1);
        s.disconnectHost();
        QVERIFY(!s.capabilities().send);
        s.connectHost(QCoreApplication::applicationFilePath(), false);
        QTRY_COMPARE(rows.size(), 2);
        s.dispatch({scope, "old", MaiConversationSend{"stale"}});
        QTest::qWait(30);
        QCOMPARE(receipts.size(), 2);
        s.disconnectHost();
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
        HostCodexSource owner("fixture");
        if (attach) {
            // Run a separate client first and hold its supplier response
            // until the connector has observed the in-progress turn.
            QSignalSpy catalog(&owner, &HostCodexSource::catalogPage), selected(&owner, &HostCodexSource::selected);
            owner.connectHost(program, true, socket);
            QTRY_COMPARE_WITH_TIMEOUT(catalog.size(), 1, 16000);
            owner.createThread(home.path());
            QTRY_COMPARE_WITH_TIMEOUT(selected.size(), 1, 12000);
            MaiConversationScope other{{"host-codex", "fixture", selected.front().front().toString().toStdString()},
                                       44};
            owner.open(other, [](const auto&) {});
            owner.dispatch({other, "original", MaiConversationSend{"ping"}});
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(root + "/started"), 12000);
        }
        HostCodexSource s("test");
        QSignalSpy rows(&s, &HostCodexSource::catalogPage), selection(&s, &HostCodexSource::selected);
        connect(&s, &HostCodexSource::notice, this, [](const QString& t) { qWarning() << t; });
        connect(&s, &HostCodexSource::connectedChanged, this, [](bool, const QString& t) { qInfo() << t; });
        s.connectHost(program, attach, socket);
        QTRY_VERIFY_WITH_TIMEOUT(!rows.isEmpty(), 16000);
        if (attach) {
            const auto data = rows.front().front().toJsonArray();
            QVERIFY(!data.isEmpty());
            s.selectThread(data[0].toObject().value("id").toString());
        } else
            s.createThread(home.path());
        QTRY_COMPARE_WITH_TIMEOUT(selection.size(), 1, 12000);
        MaiConversationScope scope{{"host-codex", "test", selection.front().front().toString().toStdString()}, 1};
        bool deltas = false, initial = false, failed = false;
        bool receipt = false, answer = false, terminal = false, history = false, live = false;
        s.open(scope, [&](const MaiConversationEvent& e) {
            if (auto* d = std::get_if<MaiConversationTextDelta>(&e.body)) deltas |= d->text == "The loopback answer";
            if (auto* m = std::get_if<MaiConversationMessage>(&e.body))
                answer |= m->parts[0].text == "The loopback answer";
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
        s.dispatch({scope, "snapshot", MaiConversationHistoryRead{}});
        if (!attach)
            s.dispatch({scope, "probe", MaiConversationSend{"ping"}});
        else {
            QTRY_VERIFY(initial && live);
            QFile release(root + "/release");
            QVERIFY(release.open(QIODevice::WriteOnly));
            release.close();
        }
        QTRY_VERIFY_WITH_TIMEOUT(terminal, 15000);
        QVERIFY(live);
        QVERIFY(answer);
        QVERIFY(deltas);
        QCOMPARE(receipt, !attach);
        s.dispatch({scope, "history", MaiConversationHistoryRead{}});
        QTRY_VERIFY(history);
        QVERIFY(initial);
        QVERIFY(!failed);
        s.disconnectHost();
    }
};
int main(int argc, char** argv) {
    if (argc > 1 && std::string(argv[1]) == "app-server") return fixture();
    QCoreApplication app(argc, argv);
    HostCodexConnectorTest t;
    return QTest::qExec(&t, argc, argv);
}
#include "HostCodexConnectorTest.moc"
