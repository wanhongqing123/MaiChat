// Remote tool details use the real panel and an owned synthetic command transport.
// No command is executed: captured reads are answered through receivePayload.
#include <QAbstractButton>
#include <QApplication>
#include <QClipboard>
#include <QFontDatabase>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QFrame>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QImage>
#include <QPushButton>
#include <QProgressBar>
#include <QTemporaryDir>
#include <QThreadPool>
#include "../../History/MaiReceivedCommand.h"
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QScrollBar>
#include <QtTest>
#include <memory>

#include "agent/RemoteAgentPanel.h"
#include "MaiSessionRecordCodec.h"
#include "agent/AgentContextUsagePresentation.h"
#include "agent/AgentToolGroupWidget.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLabel.h"
#include "ui/UiZoom.h"

namespace {
bool captureReplyFixture(QWidget& widget, const QString& name) {
    const QString output = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (output.isEmpty()) return true;
    return QDir().mkpath(output) && widget.grab().save(QDir(output).filePath(name + QStringLiteral(".png")));
}

bool chooseReply(MarkdownView& view, const QString& id, const std::function<void()>& beforeClick = {}) {
    bool offered = false;
    bool captured = true;
    QTimer driver;
    driver.setSingleShot(true);
    QObject::connect(&driver, &QTimer::timeout, [&] {
        auto* popup = QApplication::activePopupWidget();
        if (!popup) return;
        for (auto* button : popup->findChildren<QToolButton*>()) {
            if (button->text() != QStringLiteral("引用")) continue;
            offered = true;
            captured = captureReplyFixture(*popup, QStringLiteral("reply-menu-remote"));
            if (beforeClick) beforeClick();
            button->click();
            return;
        }
        popup->close();
    });
    driver.start(80);
    MarkdownLabel* body = nullptr;
    for (auto* widget : view.orderedWidgets()) {
        if (widget->property("sourceItemId") != id || !view.contains(id)) continue;
        body = widget->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
        break;
    }
    if (!body) return false;
    const QPoint point = body->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, body->mapToGlobal(point));
    QApplication::sendEvent(body, &event);
    return offered && captured;
}

QJsonObject replyMessage(const QString& id, int created) {
    return {{QStringLiteral("id"), id}, {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("created"), created}, {QStringLiteral("parts"), QJsonArray{QJsonObject{
                {QStringLiteral("kind"), QStringLiteral("text")},
                {QStringLiteral("text"), QStringLiteral("Owned original ") + id}}}}};
}

const QString kRevision(64, QLatin1Char('a'));
const QString kNewRevision(64, QLatin1Char('b'));

QJsonObject owner(const QString& id = QStringLiteral("session-detail"),
                  const QString& login = QStringLiteral("login-detail")) {
    return {{QStringLiteral("id"), id}, {QStringLiteral("device_slot"), QStringLiteral("owned-mac")},
            {QStringLiteral("login_session_id"), login}, {QStringLiteral("online"), true},
            {QStringLiteral("account_id"), QStringLiteral("owned-account")},
            {QStringLiteral("generation"), 7}};
}

QJsonObject part(const QString& revision = kRevision) {
    return {{QStringLiteral("id"), QStringLiteral("part-detail")}, {QStringLiteral("kind"), QStringLiteral("tool")},
            {QStringLiteral("tool"), QStringLiteral("file_grep")}, {QStringLiteral("state"), QStringLiteral("completed")},
            {QStringLiteral("callId"), QStringLiteral("call-detail")},
            {QStringLiteral("detailsAvailable"), true}, {QStringLiteral("detailRevision"), revision}};
}

void snapshot(RemoteAgentPanel& panel, const QJsonObject& current, const QJsonObject& tool = part(),
              const QString& kind = QStringLiteral("history_page")) {
    // The visual fragment must not become the owner ID sent to the read API.
    const QJsonObject message{{QStringLiteral("id"), QStringLiteral("msg-visual-fragment")},
                              {QStringLiteral("source_message_id"), QStringLiteral("msg-source")},
                              {QStringLiteral("role"), QStringLiteral("assistant")},
                              {QStringLiteral("created"), 1000}, {QStringLiteral("parts"), QJsonArray{tool}}};
    panel.receivePayload(current, kind, {{QStringLiteral("ok"), true},
                                        {QStringLiteral("messages"), QJsonArray{message}}});
}

struct Read {
    QJsonObject owner;
    QJsonObject command;
};

MaiModelContextUsage measuredContext() {
    MaiModelContextUsage usage;
    usage.model = "gpt-6.1-sol";
    usage.provider = "owned-provider-fingerprint";
    usage.latestSampling.total = {16000, MaiUsageValueSource::Provider};
    usage.latestSampling.input = {15000, MaiUsageValueSource::Provider};
    usage.latestSampling.output = {1000, MaiUsageValueSource::Provider};
    usage.latestSampling.cachedInput = {14000, MaiUsageValueSource::Provider};
    usage.turn.total = {48000, MaiUsageValueSource::Derived};
    usage.thread.total = {999999, MaiUsageValueSource::Derived};
    usage.windowTokens = 20000;
    usage.windowSource = MaiContextWindowSource::Configuration;
    usage.samplingValid = true;
    return usage;
}

QJsonObject contextPage(const MaiModelContextUsage& usage) {
    const auto encoded = MaiSessionRecordCodec::encodeContextUsage(usage);
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("contextUsage"), encoded ? QString::fromStdString(encoded.value()) : QString()}};
}

struct Fixture {
    QTemporaryDir directory;
    RemoteAgentPanel panel{nullptr, directory.filePath(QStringLiteral("outbox.json"))};
    QJsonObject current = owner();
    QList<Read> reads;
    explicit Fixture(bool renderInitial = true) {
        panel.resize(1000, 800);
        panel.setToolDetailScope(QStringLiteral("owned-account"), 7);
        panel.setCommandHandler([this](const QJsonObject& remote, const QJsonObject& command,
                                       RemoteAgentPanel::Completion done) {
            if (command.value(QStringLiteral("action")) == QStringLiteral("get_tool_detail"))
                reads.append({remote, command});
            done({});
        });
        panel.openSession(current);
        if (renderInitial) snapshot(panel, current);
        panel.show();
        QCoreApplication::processEvents();
    }
    QList<QWidget*> activeRoots() {
        auto* view = panel.findChild<MarkdownView*>();
        return view ? view->orderedWidgets() : QList<QWidget*>{};
    }
    QAbstractButton* groupButton() {
        for (auto* root : activeRoots())
            if (auto* button = root->findChild<QAbstractButton*>("agentToolGroupDisclosure")) return button;
        return nullptr;
    }
    QAbstractButton* itemButton() {
        for (auto* root : activeRoots())
            if (auto* button = root->findChild<QAbstractButton*>("remoteAgentToolDisclosure")) return button;
        return nullptr;
    }
    QLabel* text(const QString& field) {
        for (auto* root : activeRoots())
            for (auto* label : root->findChildren<QLabel*>("remoteAgentToolFieldText"))
                if (label->property("detailField").toString() == field) return label;
        return nullptr;
    }
    QAbstractButton* more(const QString& field) {
        for (auto* root : activeRoots())
            for (auto* button : root->findChildren<QAbstractButton*>("remoteAgentToolFieldMore"))
                if (button->property("detailField").toString() == field) return button;
        return nullptr;
    }
    Read read(const QString& field, int last = 0) const {
        for (int index = reads.size() - 1 - last; index >= 0; --index)
            if (reads[index].command.value(QStringLiteral("field")) == field) return reads[index];
        return {};
    }
};

QJsonObject page(const Read& read, const QString& text, qint64 total = -1) {
    const auto& command = read.command;
    const qint64 offset = command.value(QStringLiteral("offset")).toInteger();
    const qint64 count = text.toUtf8().size();
    if (total < 0) total = offset + count;
    const bool more = offset + count < total;
    return {{QStringLiteral("ok"), true}, {QStringLiteral("requestId"), command.value(QStringLiteral("requestId"))},
            {QStringLiteral("sessionId"), read.owner.value(QStringLiteral("id"))},
            {QStringLiteral("messageId"), command.value(QStringLiteral("messageId"))},
            {QStringLiteral("partId"), command.value(QStringLiteral("partId"))},
            {QStringLiteral("callId"), QStringLiteral("call-detail")},
            {QStringLiteral("tool"), QStringLiteral("file_grep")}, {QStringLiteral("state"), QStringLiteral("completed")},
            {QStringLiteral("field"), command.value(QStringLiteral("field"))},
            {QStringLiteral("detailRevision"), command.value(QStringLiteral("detailRevision"))},
            {QStringLiteral("offset"), offset}, {QStringLiteral("sourceBytesRead"), count},
            {QStringLiteral("totalBytes"), total}, {QStringLiteral("hasMore"), more},
            {QStringLiteral("nextOffset"), more ? offset + count : 0},
            {QStringLiteral("textIsValidUtf8"), true}, {QStringLiteral("text"), text}};
}

void deliver(RemoteAgentPanel& panel, const Read& read, const QJsonObject& result,
             const QJsonObject& remote = {}) {
    const auto id = read.command.value(QStringLiteral("requestId"));
    panel.receivePayload(remote.isEmpty() ? read.owner : remote, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), id}, {QStringLiteral("request_id"), id},
                          {QStringLiteral("result"), result}});
}
}

class RemoteToolDetailTest final : public QObject {
    Q_OBJECT
private slots:
    void externalToolsNeverClaimBuiltinOrigin() {
        const auto origin = AgentToolOrigin::External;
        QCOMPARE(agentToolGroupTitle({"completed","completed"}, {"webSearch","webSearch"}, origin),
                 QStringLiteral("工具调用 2 次 · 已完成"));
        QCOMPARE(agentToolGroupTitle({"completed","error","completed"}, {"webSearch","commandExecution","dynamicToolCall"}, origin),
                 QStringLiteral("工具调用 2 次 · Shell 执行 1 次 · 有失败"));
        QCOMPARE(agentToolGroupTitle({"running"}, {"exec_command"}, origin),
                 QStringLiteral("Shell 执行 1 次 · 运行中"));
        QCOMPARE(agentToolGroupTitle({"completed"}, {"file_read"}, AgentToolOrigin::NativeAgent),
                 QStringLiteral("内置工具调用 1 次 · 已完成"));
    }
    void replyUsesClickedMessageAndPersistsOwnerCommand();
    void connectorQuoteUsesTextAfterSwitch();
    void replyCancelAndOwnerChangeKeepDraftWithoutLeakingReference_data();
    void replyCancelAndOwnerChangeKeepDraftWithoutLeakingReference();
    void actualContextUsesOwnerSamplingAndPreservesUnknown();
    void contextClearsAcrossSessionLoginAndAccount();
    void terminalPresenceRequestsOwnerContextOnce();
    void ownerContextCommandRejectsOldModelAndCoalescesToolBatches();
    void groupSummaryCategories_data();
    void groupSummaryCategories();
    void groupChevronCentersAndRoutesClicks_data();
    void groupChevronCentersAndRoutesClicks();
    void legacyGroupSummaryKeepsStatusPriority();
    void unifiedExecDetailsKeepNativeFields_data();
    void unifiedExecDetailsKeepNativeFields();
    void disclosureReadsOnlySelectedToolAndPagesOriginalSource();
    void expandedToolDetailsUseTheReadingColumn();
    void wrongBindingAndWrongPageDoNotConsumeTheCorrectRead();
    void androidCommandOnlyEnvelopeKeepsTheSameRequestBinding();
    void busyRefreshLocksCurrentStateBeforeTheNextSnapshot();
    void sameStateRevisionRefreshRejectsOldPages();
    void historyStartedBeforeLiveUpdateCannotRollToolDetailsBack();
    void coordinatorHistoryGenerationKeepsTheCurrentLiveGuard();
    void accountAndGenerationChangesDiscardOldDetails();
    void transportReplacementDiscardsPendingReads();
    void switchOwnerAndReconnectNeverReplayOldRead();
    void offlineCacheAndLegacyInlineRemainReadable();
    void receivedCommandsSurviveRestartButNotOwnerRotation();
    void receivedFieldsRejectMissingAuthorityAndRegressingPages();
    void busyAndInvalidUtf8PagesRemainExplicit();
};

void RemoteToolDetailTest::connectorQuoteUsesTextAfterSwitch() {
    Fixture f(false);
    QList<QJsonObject> prompts;
    f.panel.setCommandHandler([&](const QJsonObject&, const QJsonObject& command, RemoteAgentPanel::Completion done) {
        if (command["action"] == "prompt") prompts.append(command);
        done({});
    });
    f.current = owner("hcx_test");
    f.panel.openSession(f.current);
    f.panel.receivePayload(f.current, "history_page",
        {{"ok", true}, {"messages", QJsonArray{replyMessage("msg_original", 1)}}});
    auto* view = f.panel.findChild<MarkdownView*>();
    auto* editor = f.panel.findChild<QTextEdit*>("remoteAgentComposer");
    auto* send = f.panel.findChild<QPushButton*>("remoteAgentSendButton");
    auto* strip = f.panel.findChild<QWidget*>("remoteAgentQuoteStrip");
    QVERIFY(view && editor && send && strip);
    editor->setPlainText("question");
    QVERIFY(chooseReply(*view, "msg_original"));
    QVERIFY(strip->isVisible());
    f.panel.openSession(owner("other"));
    QVERIFY(!strip->isVisible() && editor->toPlainText().isEmpty());
    f.panel.openSession(f.current);
    QVERIFY(strip->isVisible());
    send->click();
    QTRY_COMPARE(prompts.size(), 1);
    QVERIFY(!prompts.first().contains("quoteMessageId"));
    QCOMPARE(prompts.first()["text"].toString(), QStringLiteral("> Owned original msg_original\n\nquestion"));
    QVERIFY(!strip->isVisible());
}

void RemoteToolDetailTest::replyUsesClickedMessageAndPersistsOwnerCommand() {
    Fixture f(false);
    QList<QJsonObject> prompts;
    f.panel.setCommandHandler([&](const QJsonObject&, const QJsonObject& command, RemoteAgentPanel::Completion done) {
        if (command.value(QStringLiteral("action")) == QStringLiteral("prompt")) prompts.append(command);
        done({});
    });
    f.panel.receivePayload(f.current, QStringLiteral("history_page"),
        {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{
            replyMessage(QStringLiteral("msg_owned_first"), 1), replyMessage(QStringLiteral("msg_owned_second"), 2)}}});
    auto* view = f.panel.findChild<MarkdownView*>();
    auto* editor = f.panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* send = f.panel.findChild<QPushButton*>(QStringLiteral("remoteAgentSendButton"));
    QVERIFY(view && editor && send);
    QVERIFY(view->contains(QStringLiteral("msg_owned_second")));
    editor->setPlainText(QStringLiteral("Owned retained draft"));
    view->selectAll();
    QVERIFY(chooseReply(*view, QStringLiteral("msg_owned_second")));
    auto* strip = f.panel.findChild<QWidget*>(QStringLiteral("remoteAgentQuoteStrip"));
    QVERIFY(strip && strip->isVisible());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned retained draft"));
    QVERIFY(captureReplyFixture(f.panel, QStringLiteral("reply-composer-remote")));
    send->click();
    QTRY_COMPARE(prompts.size(), 1);
    QCOMPARE(prompts.first().value(QStringLiteral("quoteMessageId")).toString(), QStringLiteral("msg_owned_second"));
    QCOMPARE(prompts.first().value(QStringLiteral("text")).toString(), QStringLiteral("Owned retained draft"));
    QVERIFY(!strip->isVisible());
    QFile queued(f.directory.filePath(QStringLiteral("outbox.json")));
    QVERIFY(queued.open(QIODevice::ReadOnly));
    const auto outbox = QJsonDocument::fromJson(queued.readAll()).object().value(QStringLiteral("outbox")).toArray();
    QCOMPARE(outbox.size(), 1);
    QCOMPARE(outbox.first().toObject().value(QStringLiteral("action")).toObject()
                 .value(QStringLiteral("quoteMessageId")).toString(), QStringLiteral("msg_owned_second"));
}

void RemoteToolDetailTest::replyCancelAndOwnerChangeKeepDraftWithoutLeakingReference_data() {
    QTest::addColumn<QString>("replacement");
    QTest::newRow("owner") << QStringLiteral("owner");
    QTest::newRow("account") << QStringLiteral("account");
    QTest::newRow("transport") << QStringLiteral("transport");
}

void RemoteToolDetailTest::replyCancelAndOwnerChangeKeepDraftWithoutLeakingReference() {
    QFETCH(QString, replacement);
    Fixture f(false);
    f.panel.receivePayload(f.current, QStringLiteral("history_page"),
        {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{
            replyMessage(QStringLiteral("msg_owned_reply"), 1)}}});
    auto* view = f.panel.findChild<MarkdownView*>();
    auto* editor = f.panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(view && editor);
    editor->setPlainText(QStringLiteral("Keep this draft"));
    QVERIFY(chooseReply(*view, QStringLiteral("msg_owned_reply")));
    auto* strip = f.panel.findChild<QWidget*>(QStringLiteral("remoteAgentQuoteStrip"));
    auto* cancel = f.panel.findChild<QPushButton*>(QStringLiteral("remoteAgentQuoteCancel"));
    QVERIFY(strip && strip->isVisible() && cancel);
    cancel->click();
    QVERIFY(!strip->isVisible());
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep this draft"));
    // The old popup remains open during a source/login replacement. Its Reply
    // command must retain the old owner fence instead of binding the new page.
    QVERIFY(chooseReply(*view, QStringLiteral("msg_owned_reply"), [&] {
        if (replacement == QStringLiteral("owner"))
            f.panel.openSession(owner(QStringLiteral("other-session"), QStringLiteral("other-login")));
        else if (replacement == QStringLiteral("account"))
            f.panel.setToolDetailScope(QStringLiteral("other-account"), 8);
        else
            f.panel.setCommandHandler([](const QJsonObject&, const QJsonObject&, RemoteAgentPanel::Completion done) {
                done({});
            });
    }));
    QVERIFY(!strip->isVisible());
    f.panel.openSession(f.current);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep this draft"));
    QVERIFY(!strip->isVisible());
}

void RemoteToolDetailTest::actualContextUsesOwnerSamplingAndPreservesUnknown() {
    Q_INIT_RESOURCE(resources);
    Fixture fixture(false);
    auto* origin = fixture.panel.findChild<QLabel*>("sessionOriginIcon");
    QVERIFY(origin && origin->isVisible() && !origin->pixmap().isNull());
    QCOMPARE(origin->accessibleName(), QString("远端电脑会话"));
    const auto desktop = origin->pixmap().toImage();
    auto mobile = fixture.current;
    mobile["device_slot"] = "ios_phone";
    fixture.panel.openSession(mobile);
    QCOMPARE(origin->accessibleName(), QString("远端手机会话"));
    QCoreApplication::processEvents();
    QVERIFY(captureReplyFixture(fixture.panel, QStringLiteral("remote-origin")));
    QVERIFY(origin->pixmap().toImage() != desktop);
    auto offline = mobile;
    offline["online"] = false;
    fixture.panel.updateSession(offline);
    QVERIFY(origin->accessibleName().contains("离线"));
    fixture.panel.openSession(fixture.current);
    QCOMPARE(origin->pixmap().toImage(), desktop);
    auto* label = fixture.panel.findChild<QLabel*>(QStringLiteral("remoteAgentContextSize"));
    auto* bar = fixture.panel.findChild<QProgressBar*>(QStringLiteral("remoteAgentContextUsageBar"));
    QVERIFY(label);
    QVERIFY(bar);
    auto usage = measuredContext();
    fixture.panel.receivePayload(fixture.current, QStringLiteral("history_page"), contextPage(usage));
    QCOMPARE(label->text(), QStringLiteral("50% left (16K used / 20K)"));
    QCOMPARE(bar->value(), 50);
    QVERIFY(!bar->isHidden());
    QVERIFY(label->toolTip().contains(QStringLiteral("999,999")));
    QVERIFY(label->toolTip().contains(QStringLiteral("缓存")));
    usage.latestSampling.total = {16000, MaiUsageValueSource::Derived};
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), contextPage(usage));
    QVERIFY(label->text().startsWith(QStringLiteral("推算")));
    usage.latestSampling.total = {0, MaiUsageValueSource::Provider};
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), contextPage(usage));
    QCOMPARE(bar->value(), 0);
    QVERIFY(!bar->isHidden());
    QVERIFY(label->text().contains(QStringLiteral("100% left")));
    usage.latestSampling.total.source = MaiUsageValueSource::Missing;
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), contextPage(usage));
    QVERIFY(bar->isHidden());
    QVERIFY(!label->text().contains(QLatin1Char('%')));
    usage = measuredContext();
    usage.windowTokens = 0;
    usage.windowSource = MaiContextWindowSource::Missing;
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), contextPage(usage));
    QVERIFY(label->text().contains(QStringLiteral("窗口未知")));
    QVERIFY(bar->isHidden());
    usage = measuredContext();
    usage.samplingValid = false;
    usage.windowNumber = 2;
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), contextPage(usage));
    QVERIFY(bar->isHidden());
    QVERIFY(!label->text().contains(QLatin1Char('%')));
    fixture.panel.receivePayload(fixture.current, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}});
    QVERIFY(bar->isHidden());
    QVERIFY(!label->text().contains(QLatin1Char('%')));
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("contextUsage"), QString(16385, QLatin1Char('x'))}});
    QVERIFY(bar->isHidden());
}

void RemoteToolDetailTest::contextClearsAcrossSessionLoginAndAccount() {
    Fixture fixture(false);
    auto* label = fixture.panel.findChild<QLabel*>(QStringLiteral("remoteAgentContextSize"));
    auto* bar = fixture.panel.findChild<QProgressBar*>(QStringLiteral("remoteAgentContextUsageBar"));
    QVERIFY(label);
    QVERIFY(bar);
    const auto page = contextPage(measuredContext());
    fixture.panel.receivePayload(fixture.current, QStringLiteral("history_page"), page);
    QVERIFY(!bar->isHidden());
    const auto second = owner(QStringLiteral("second-context"));
    fixture.panel.openSession(second);
    QVERIFY(bar->isHidden());
    fixture.panel.receivePayload(fixture.current, QStringLiteral("snapshot"), page);
    QVERIFY(bar->isHidden());
    fixture.panel.receivePayload(second, QStringLiteral("snapshot"), page);
    QVERIFY(!bar->isHidden());
    const auto replacement = owner(QStringLiteral("second-context"), QStringLiteral("replacement-login"));
    fixture.panel.updateSession(replacement);
    QVERIFY(bar->isHidden());
    fixture.panel.receivePayload(second, QStringLiteral("snapshot"), page);
    QVERIFY(bar->isHidden());
    fixture.panel.openSession(replacement);
    fixture.panel.receivePayload(replacement, QStringLiteral("snapshot"), page);
    QVERIFY(!bar->isHidden());
    fixture.panel.setToolDetailScope(QStringLiteral("another-account"), 8);
    QVERIFY(bar->isHidden());
    fixture.panel.receivePayload(replacement, QStringLiteral("snapshot"), page);
    QVERIFY(bar->isHidden());
}

void RemoteToolDetailTest::terminalPresenceRequestsOwnerContextOnce() {
    QTemporaryDir directory;
    RemoteAgentPanel panel(nullptr, directory.filePath(QStringLiteral("outbox.json")));
    QList<Read> reads;
    panel.setToolDetailScope(QStringLiteral("owned-account"), 7);
    panel.setCommandHandler([&](const QJsonObject& remote, const QJsonObject& command,
                               RemoteAgentPanel::Completion done) {
        reads.append({remote, command});
        done({});
    });
    auto current = owner();
    panel.openSession(current);
    QCOMPARE(reads.size(), 1);
    const auto result = [&](const Read& read) {
        auto value = contextPage(measuredContext());
        value.insert(QStringLiteral("session"), read.owner.value(QStringLiteral("id")));
        value.insert(QStringLiteral("model"), QStringLiteral("gpt-6.1-sol"));
        value.insert(QStringLiteral("reasoningEffort"), QStringLiteral("medium"));
        value.insert(QStringLiteral("wire"), QStringLiteral("responses"));
        deliver(panel, read, value);
    };
    result(reads.last());
    current.insert(QStringLiteral("busy"), true);
    panel.updateSession(current);
    current.insert(QStringLiteral("busy"), false);
    panel.updateSession(current);
    QCOMPARE(reads.size(), 2);
    QCOMPARE(reads.last().command.value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    panel.updateSession(current);
    QCOMPARE(reads.size(), 2);
    const auto previous = reads.last();
    auto replacement = owner(QStringLiteral("session-detail"), QStringLiteral("new-context-login"));
    panel.updateSession(replacement);
    result(previous);
    auto* bar = panel.findChild<QProgressBar*>(QStringLiteral("remoteAgentContextUsageBar"));
    QVERIFY(bar);
    QVERIFY(bar->isHidden());
}

void RemoteToolDetailTest::ownerContextCommandRejectsOldModelAndCoalescesToolBatches() {
    QTemporaryDir directory;
    RemoteAgentPanel panel(nullptr, directory.filePath(QStringLiteral("outbox.json")));
    QList<Read> reads;
    panel.setToolDetailScope(QStringLiteral("owned-account"), 7);
    panel.setCommandHandler([&](const QJsonObject& remote, const QJsonObject& command,
                               RemoteAgentPanel::Completion done) {
        reads.append({remote, command});
        done({});
    });
    const auto current = owner();
    panel.openSession(current);
    const auto reply = [&](const Read& read, const QString& model, bool measured = true) {
        auto usage = measuredContext();
        usage.model = model.toStdString();
        auto value = measured ? contextPage(usage) : QJsonObject{{QStringLiteral("ok"), true}};
        value.insert(QStringLiteral("session"), current.value(QStringLiteral("id")));
        value.insert(QStringLiteral("model"), model);
        value.insert(QStringLiteral("reasoningEffort"), QStringLiteral("high"));
        value.insert(QStringLiteral("wire"), QStringLiteral("responses"));
        deliver(panel, read, value);
    };
    QCOMPARE(reads.size(), 1);
    reply(reads.last(), QStringLiteral("gpt-6.1-sol"));
    auto* label = panel.findChild<QLabel*>(QStringLiteral("remoteAgentContextSize"));
    auto* bar = panel.findChild<QProgressBar*>(QStringLiteral("remoteAgentContextUsageBar"));
    QVERIFY(label && bar);
    QVERIFY(!bar->isHidden());
    // Current service history omits metadata; an asynchronous page must not
    // erase a newer authoritative response from the owner command transport.
    panel.receivePayload(current, QStringLiteral("history_page"), {{QStringLiteral("ok"), true}});
    QVERIFY(!bar->isHidden());
    auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelOption-deepseek-flash"));
    QVERIFY(option && option->isEnabled());
    option->click();
    QCOMPARE(reads.size(), 2);
    QVERIFY(bar->isHidden());
    panel.receivePayload(current, QStringLiteral("snapshot"), contextPage(measuredContext()));
    QVERIFY(bar->isHidden());
    reply(reads.last(), QStringLiteral("deepseek-flash"));
    QVERIFY(!bar->isHidden());
    panel.receivePayload(current, QStringLiteral("snapshot"), contextPage(measuredContext()));
    QVERIFY(bar->isHidden()); // Late old-model metadata cannot regain a percentage.
    snapshot(panel, current, part(), QStringLiteral("event"));
    QCOMPARE(reads.size(), 3);
    snapshot(panel, current, part(), QStringLiteral("event"));
    QCOMPARE(reads.size(), 3);
    auto another = part();
    another.insert(QStringLiteral("id"), QStringLiteral("next-tool"));
    snapshot(panel, current, another, QStringLiteral("event"));
    QCOMPARE(reads.size(), 3); // Coalesced behind the first pending owner read.
    reply(reads.last(), QStringLiteral("deepseek-flash"));
    QCOMPARE(reads.size(), 4);
    reply(reads.last(), QStringLiteral("deepseek-flash"), false);
    QVERIFY(bar->isHidden()); // An old owner response without usage stays unknown.
    QVERIFY(!label->text().contains(QLatin1Char('%')));
    QJsonArray manyTools;
    for (int index = 0; index < 150; ++index) {
        auto tool = part();
        tool.insert(QStringLiteral("id"), QStringLiteral("many-tool-%1").arg(index));
        manyTools.append(tool);
    }
    const QJsonObject longLoop{{QStringLiteral("ok"), true},
        {QStringLiteral("messages"), QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("many-tools-message")},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("parts"), manyTools}}}}};
    panel.receivePayload(current, QStringLiteral("event"), longLoop);
    QCOMPARE(reads.size(), 5);
    reply(reads.last(), QStringLiteral("deepseek-flash"));
    panel.receivePayload(current, QStringLiteral("event"), longLoop);
    QCOMPARE(reads.size(), 5); // More than 128 tool parts must not churn on repeats.
    panel.receivePayload(current, QStringLiteral("snapshot"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("contextUsage"), QStringLiteral("invalid")}});
    QVERIFY(bar->isHidden());
}

void RemoteToolDetailTest::groupSummaryCategories_data() {
    QTest::addColumn<QStringList>("tools");
    QTest::addColumn<QStringList>("states");
    QTest::addColumn<QString>("title");
    QTest::newRow("pure-built-in")
        << QStringList{"file_read", "curl", "openssl", "ssh_exec", "desktop_browser", "computer", "ffmpeg", "git"}
        << QStringList(8, QStringLiteral("completed")) << QStringLiteral("内置工具调用 8 次 · 已完成");
    QTest::newRow("ssh-exec-is-built-in")
        << QStringList{"ssh_exec"} << QStringList{"completed"} << QStringLiteral("内置工具调用 1 次 · 已完成");
    QTest::newRow("exec-command-is-shell")
        << QStringList{"exec_command"} << QStringList{"completed"} << QStringLiteral("Shell 执行 1 次 · 已完成");
    QTest::newRow("write-stdin-is-shell")
        << QStringList{"write_stdin"} << QStringList{"completed"} << QStringLiteral("Shell 执行 1 次 · 已完成");
    QTest::newRow("active-unified-exec-pair")
        << QStringList{"exec_command", "write_stdin"} << QStringList{"completed", "completed"}
        << QStringLiteral("Shell 执行 2 次 · 已完成");
    QTest::newRow("shell-input-session-is-shell")
        << QStringList{"shell_input"} << QStringList{"completed"} << QStringLiteral("Shell 执行 1 次 · 已完成");
    QTest::newRow("historical-shell-session-pair")
        << QStringList{"shell", "shell_input"} << QStringList{"completed", "completed"}
        << QStringLiteral("Shell 执行 2 次 · 已完成");
    // Retired process tool names still occur in persisted transcripts.
    QTest::newRow("pure-shell-executors")
        << QStringList{"shell", "desktop_process_start", "desktop_process_read", "desktop_process_write", "desktop_process_stop"}
        << QStringList(5, QStringLiteral("completed")) << QStringLiteral("Shell 执行 5 次 · 已完成");
    QTest::newRow("mixed-completed")
        << QStringList{"file_read", "curl", "openssl", "ssh_exec", "desktop_browser", "computer", "shell", "desktop_process_read"}
        << QStringList(8, QStringLiteral("completed")) << QStringLiteral("内置工具调用 6 次 · Shell 执行 2 次 · 已完成");
    QTest::newRow("mixed-failure")
        << QStringList{"ssh_exec", "curl", "exec_command"} << QStringList{"completed", "completed", "error"}
        << QStringLiteral("内置工具调用 2 次 · Shell 执行 1 次 · 有失败");
    QTest::newRow("shell-name-prefix-is-not-a-family-match")
        << QStringList{"desktop_process_status", "shell_extra", "exec_command_extra", "write_stdin_extra"}
        << QStringList(4, QStringLiteral("completed")) << QStringLiteral("内置工具调用 4 次 · 已完成");
    QTest::newRow("missing-name-keeps-legacy-summary")
        << QStringList{""} << QStringList{"completed"} << QStringLiteral("工具调用 1 次 · 已完成");
    QTest::newRow("partial-missing-name-keeps-legacy-summary")
        << QStringList{"shell", ""} << QStringList{"completed", "completed"} << QStringLiteral("工具调用 2 次 · 已完成");
}

void RemoteToolDetailTest::groupSummaryCategories() {
    QFETCH(QStringList, tools);
    QFETCH(QStringList, states);
    QFETCH(QString, title);
    Fixture f(false);
    QJsonArray parts;
    for (int i = 0; i < tools.size(); ++i) {
        auto tool = part();
        tool.insert(QStringLiteral("id"), QStringLiteral("owned-category-%1").arg(i));
        tool.insert(QStringLiteral("callId"), QStringLiteral("owned-category-call-%1").arg(i));
        tool.insert(QStringLiteral("tool"), tools[i]);
        tool.insert(QStringLiteral("state"), states[i]);
        parts.append(tool);
    }
    const QJsonObject message{{QStringLiteral("id"), QStringLiteral("msg-visual-fragment")},
                              {QStringLiteral("role"), QStringLiteral("assistant")},
                              {QStringLiteral("parts"), parts}};
    f.panel.receivePayload(f.current, QStringLiteral("history_page"),
                           {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    QAbstractButton* button = nullptr;
    QTRY_VERIFY((button = f.groupButton()) != nullptr);
    QCOMPARE(button->text(), QStringLiteral("⌘  %1").arg(title));
    auto* arrow = button->findChild<QWidget*>(QStringLiteral("agentToolGroupChevron"));
    QVERIFY(arrow);
    auto* group = static_cast<AgentToolGroupWidget*>(button->parentWidget());
    QVERIFY(!group->isExpanded());
    button->click();
    QCOMPARE(button->text(), QStringLiteral("⌘  %1").arg(title));
    QVERIFY(group->isExpanded());
    QCOMPARE(f.reads.size(), 0);
    button->click();
    QCOMPARE(button->text(), QStringLiteral("⌘  %1").arg(title));
    QVERIFY(!group->isExpanded());
    f.panel.resize(560, 700);
    QCoreApplication::processEvents();
    QVERIFY(button->isVisible());
    const QPoint position = button->mapTo(&f.panel, QPoint());
    QVERIFY2(position.x() >= 0 && position.x() + button->width() <= f.panel.width(),
             "A narrow panel must keep the entire category disclosure inside the reading area.");
    const QString capture = qEnvironmentVariable("MAICHAT_TOOL_GROUP_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(f.panel.grab().save(QDir(capture).filePath(QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png"))));
    }
}

void RemoteToolDetailTest::groupChevronCentersAndRoutesClicks_data() {
    QTest::addColumn<qreal>("factor");
    QTest::addColumn<bool>("remote");
    for (const qreal factor : {0.8, 1.0, 1.3, 2.0}) {
        const QByteArray suffix = QByteArray::number(qRound(factor * 100));
        QTest::newRow(("local-" + suffix).constData()) << factor << false;
        QTest::newRow(("remote-" + suffix).constData()) << factor << true;
    }
}

void RemoteToolDetailTest::groupChevronCentersAndRoutesClicks() {
    QFETCH(qreal, factor);
    QFETCH(bool, remote);
    struct RestoreZoom {
        qreal previous = UiZoom::factor();
        ~RestoreZoom() {
            UiZoom::setFactor(previous);
        }
    } restoreZoom;
    UiZoom::setFactor(factor);

    std::unique_ptr<Fixture> remoteFixture;
    AgentToolGroupWidget local(QStringLiteral("owned-centered-group"));
    AgentToolGroupWidget* group = &local;
    QAbstractButton* button = nullptr;
    if (remote) {
        remoteFixture = std::make_unique<Fixture>();
        QTRY_VERIFY((button = remoteFixture->groupButton()) != nullptr);
        group = static_cast<AgentToolGroupWidget*>(button->parentWidget());
    } else {
        local.setTitle(QStringLiteral("Owned tool summary"));
        local.addDetail(new QLabel(QStringLiteral("Owned detail")));
        local.resize(UiZoom::s(600), UiZoom::s(180));
        local.show();
        button = local.disclosureButton();
    }
    QVERIFY(QTest::qWaitForWindowExposed(button->window()));
    auto* arrow = button->findChild<QWidget*>(QStringLiteral("agentToolGroupChevron"));
    QVERIFY(arrow);
    QVERIFY(arrow->testAttribute(Qt::WA_TransparentForMouseEvents));
    QCoreApplication::processEvents();

    // Measure the painted mark itself, so font baselines cannot pass merely
    // because the indicator widget's rectangle happens to be centered.
    const auto inkBounds = [arrow] {
        const QImage image = arrow->grab().toImage();
        QRect ink;
        for (int y = 0; y < image.height(); ++y) {
            for (int x = 0; x < image.width(); ++x) {
                const QColor color = image.pixelColor(x, y);
                if (color.alpha() > 32 && color.red() < 190 && color.green() < 190 && color.blue() < 190)
                    ink = ink.united(QRect(x, y, 1, 1));
            }
        }
        const qreal ratio = image.devicePixelRatio();
        return QRectF(ink.x() / ratio, ink.y() / ratio, ink.width() / ratio, ink.height() / ratio);
    };
    const QRect originalButton = button->geometry();
    const QString originalTitle = button->text();
    const QPoint originalClick = arrow->mapTo(button, arrow->rect().center());
    const QPoint originalGlobalClick = button->mapToGlobal(originalClick);
    QVERIFY(button->rect().contains(originalClick));
    QVERIFY(!button->childAt(originalClick));
    QSignalSpy clicks(button, &QAbstractButton::clicked);
    QPointF firstCenter;
    for (int state = 0; state < 3; ++state) {
        QCOMPARE(group->isExpanded(), state == 1);
        const QRectF ink = inkBounds();
        QVERIFY(!ink.isEmpty());
        QVERIFY(qMax(ink.width(), ink.height()) >= UiZoom::s(9));
        const QPointF center = ink.center();
        const QPointF expected = QRectF(arrow->rect()).center();
        QVERIFY2(qAbs(center.x() - expected.x()) <= 1 && qAbs(center.y() - expected.y()) <= 1,
                 "Both chevrons must paint around the original indicator center.");
        if (state == 0)
            firstCenter = center;
        else
            QVERIFY(qAbs(center.x() - firstCenter.x()) <= 1 && qAbs(center.y() - firstCenter.y()) <= 1);
        const QPointF buttonCenter = QPointF(arrow->mapTo(button, QPoint())) + center;
        QVERIFY(button->rect().contains(buttonCenter.toPoint()));
        QVERIFY(qAbs(buttonCenter.y() - QRectF(button->rect()).center().y()) <= 1);
        QCOMPARE(button->geometry(), originalButton);
        QCOMPARE(button->mapToGlobal(originalClick), originalGlobalClick);
        QCOMPARE(button->text(), originalTitle);
        if (state == 2) break;
        const QString capture = qEnvironmentVariable("MAICHAT_TOOL_GROUP_CAPTURE_DIR");
        if (!capture.isEmpty()) {
            QVERIFY(QDir().mkpath(capture));
            const QString name = QStringLiteral("chevron-%1-%2.png")
                                     .arg(QString::fromLatin1(QTest::currentDataTag()),
                                          state == 1 ? QStringLiteral("expanded") : QStringLiteral("collapsed"));
            QVERIFY(button->window()->grab().save(QDir(capture).filePath(name)));
        }
        // Dispatch through the window at the same physical button location in
        // both states; the decorative child must never take the click itself.
        auto* window = button->window();
        QTest::mouseClick(window->windowHandle(), Qt::LeftButton, Qt::NoModifier,
                          window->mapFromGlobal(button->mapToGlobal(originalClick)));
        QCoreApplication::processEvents();
        QCOMPARE(clicks.count(), state + 1);
    }
    if (remoteFixture) QCOMPARE(remoteFixture->reads.size(), 0);
}

void RemoteToolDetailTest::legacyGroupSummaryKeepsStatusPriority() {
    QCOMPARE(agentToolGroupTitle({"completed", "error", "pending", "running"}),
             QStringLiteral("工具调用 4 次 · 运行中"));
    QCOMPARE(agentToolGroupTitle({"completed", "error", "pending"}), QStringLiteral("工具调用 3 次 · 等待授权"));
    QCOMPARE(agentToolGroupTitle({"canceled", "error"}), QStringLiteral("工具调用 2 次 · 有失败"));
    QCOMPARE(agentToolGroupTitle({"completed", "canceled"}), QStringLiteral("工具调用 2 次 · 部分取消"));
    QCOMPARE(agentToolGroupTitle({"canceled"}), QStringLiteral("工具调用 1 次 · 已取消"));
    QCOMPARE(agentToolGroupTitle({"interrupted", "cancelled"}), QStringLiteral("工具调用 2 次 · 已取消"));
    QCOMPARE(agentToolGroupTitle({"declined", "declined"}), QStringLiteral("工具调用 2 次 · 已拒绝"));
    QCOMPARE(agentToolGroupTitle({"failed", "completed"}), QStringLiteral("工具调用 2 次 · 有失败"));
    QCOMPARE(agentToolGroupTitle({"completed", "unrecognized"}), QStringLiteral("工具调用 2 次 · 状态未知"));
    QCOMPARE(agentToolGroupTitle({" Completed "}), QStringLiteral("工具调用 1 次 · 已完成"));
    QCOMPARE(agentToolGroupTitle({"completed", "error"}, {"shell"}), QStringLiteral("工具调用 2 次 · 有失败"));
    QCOMPARE(agentToolGroupTitle({"pending", "error"}, {"shell", "curl"}),
             QStringLiteral("内置工具调用 1 次 · Shell 执行 1 次 · 等待授权"));
    QCOMPARE(agentToolGroupTitle({"running", "pending"}, {"shell", "desktop_process_stop"}),
             QStringLiteral("Shell 执行 2 次 · 运行中"));
}

void RemoteToolDetailTest::unifiedExecDetailsKeepNativeFields_data() {
    QTest::addColumn<QString>("toolName");
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("output");
    QTest::newRow("exec-command-running")
        << QStringLiteral("exec_command")
        << QStringLiteral(R"({"cmd":"owned fixture only","tty":true,"yield_time_ms":1000})")
        << QStringLiteral(R"({"chunk_id":"owned-start","wall_time_seconds":0.25,"output":"native-ready\n","session_id":42})");
    QTest::newRow("write-stdin-completed")
        << QStringLiteral("write_stdin")
        << QStringLiteral(R"({"session_id":42,"chars":"owned input\n","yield_time_ms":1000})")
        << QStringLiteral(R"({"chunk_id":"owned-done","wall_time_seconds":0.01,"output":"native-input:owned input\n","exit_code":0})");
}

void RemoteToolDetailTest::unifiedExecDetailsKeepNativeFields() {
    QFETCH(QString, toolName);
    QFETCH(QString, input);
    QFETCH(QString, output);
    Fixture f(false);
    auto tool = part();
    tool.insert(QStringLiteral("tool"), toolName);
    snapshot(f.panel, f.current, tool);
    QVERIFY(f.groupButton());
    QCOMPARE(f.groupButton()->text(), QStringLiteral("⌘  Shell 执行 1 次 · 已完成"));
    f.groupButton()->click();
    QVERIFY(f.itemButton());
    f.itemButton()->click();
    QCOMPARE(f.reads.size(), 3);
    for (const QString& field : {QStringLiteral("input"), QStringLiteral("output"), QStringLiteral("error")}) {
        const auto read = f.read(field);
        QCOMPARE(read.command.value(QStringLiteral("messageId")).toString(), QStringLiteral("msg-source"));
        QCOMPARE(read.command.value(QStringLiteral("partId")).toString(), QStringLiteral("part-detail"));
        auto result = page(read, field == QStringLiteral("input") ? input
                                 : field == QStringLiteral("output") ? output : QString());
        result.insert(QStringLiteral("tool"), toolName);
        deliver(f.panel, read, result);
    }
    QVERIFY(f.text(QStringLiteral("input")) && f.text(QStringLiteral("output")));
    if (toolName == QStringLiteral("exec_command")) {
        QCoreApplication::processEvents();
        QVERIFY(captureReplyFixture(f.panel, QStringLiteral("creator-shell")));
        auto* copy = f.panel.findChild<QPushButton*>("hostShellCopy");
        QVERIFY(copy && copy->isVisible() && copy->isEnabled());
        QVERIFY(f.itemButton()->text().contains(QStringLiteral("已运行 owned fixture only")));
        QVERIFY(f.text("cwd") && !f.text("cwd")->isVisible());
        QCOMPARE(f.text("output")->font().family(), QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
        if (QGuiApplication::platformName() == "offscreen") {
            copy->click();
            QCOMPARE(QApplication::clipboard()->text(), QStringLiteral("owned fixture only"));
        }
        QCOMPARE(f.text("input")->text(), QStringLiteral("owned fixture only"));
        const auto options = f.text("input")->toolTip();
        QVERIFY(options.contains("tty") && options.contains("yield_time_ms") && options.contains("1000"));
        QVERIFY(!options.contains("cmd"));
    } else {
        QCOMPARE(f.text(QStringLiteral("input"))->text(), input);
    }
    QVERIFY(f.text(QStringLiteral("cwd")));
    QCOMPARE(f.text(QStringLiteral("cwd"))->text(), QStringLiteral("未提供"));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), output);
    auto* transcript = f.panel.findChild<MarkdownView*>();
    QVERIFY(transcript);
    transcript->selectAll();
    QVERIFY(!transcript->selectedText().contains(QStringLiteral("chunk_id")));
    QVERIFY(!transcript->selectedText().contains(QStringLiteral("native-input")));
}

void RemoteToolDetailTest::disclosureReadsOnlySelectedToolAndPagesOriginalSource() {
    Fixture f;
    QCOMPARE(f.reads.size(), 0);
    QVERIFY(f.groupButton());
    QTest::mouseClick(f.groupButton(), Qt::LeftButton);
    QCOMPARE(f.reads.size(), 0);
    QVERIFY2(f.itemButton(), "An individual tool disclosure must expose its own lazy read.");
    QTest::mouseClick(f.itemButton(), Qt::LeftButton);
    QCOMPARE(f.reads.size(), 3);
    for (const Read& read : f.reads) {
        QCOMPARE(read.command.value(QStringLiteral("messageId")).toString(), QStringLiteral("msg-source"));
        QCOMPARE(read.command.value(QStringLiteral("partId")).toString(), QStringLiteral("part-detail"));
        QCOMPARE(read.command.value(QStringLiteral("limit")).toInt(), 4096);
        QCOMPARE(read.command.value(QStringLiteral("offset")).toInt(), 0);
    }
    const QString first(4096, QLatin1Char('x'));
    const QString full = QString(70 * 1024, QLatin1Char('x')) + QStringLiteral("TAIL");
    const Read initial = f.read(QStringLiteral("output"));
    deliver(f.panel, initial, page(initial, first, full.toUtf8().size()));
    QVERIFY(f.text(QStringLiteral("output")));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), first);
    QVERIFY(f.text(QStringLiteral("output"))->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
    auto* more = f.more(QStringLiteral("output"));
    QVERIFY(more && more->isVisible());
    for (int offset = 4096; offset < full.size(); offset += 4096) {
        more->click();
        const Read next = f.read(QStringLiteral("output"));
        QCOMPARE(next.command.value(QStringLiteral("offset")).toInt(), offset);
        QCOMPARE(next.command.value(QStringLiteral("detailRevision")).toString(), kRevision);
        deliver(f.panel, next, page(next, full.mid(offset, 4096), full.toUtf8().size()));
    }
    QCOMPARE(f.text(QStringLiteral("output"))->text(), full);
    QVERIFY(!f.more(QStringLiteral("output"))->isVisible());
    const auto* view = f.panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(!view->selectedText().contains(QStringLiteral("TAIL")));
    QFile outbox(f.directory.filePath(QStringLiteral("outbox.json")));
    if (outbox.open(QIODevice::ReadOnly)) QVERIFY(!outbox.readAll().contains("get_tool_detail"));
    const QString capture = qEnvironmentVariable("MAICHAT_REMOTE_DETAIL_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        // Use an additional owned record for the visual receipt so a 70 KiB
        // fixture does not obscure the three ordinary first-page sections.
        Fixture visual;
        QVERIFY(visual.groupButton()); QTest::mouseClick(visual.groupButton(), Qt::LeftButton);
        QVERIFY(visual.itemButton()); QTest::mouseClick(visual.itemButton(), Qt::LeftButton);
        const Read input = visual.read(QStringLiteral("input"));
        const Read output = visual.read(QStringLiteral("output"));
        const Read error = visual.read(QStringLiteral("error"));
        deliver(visual.panel, input, page(input, QStringLiteral("{\"pattern\":\"owned proof\",\"path\":\"fixture.txt\"}")));
        deliver(visual.panel, output, page(output, QStringLiteral("fixture.txt:12: owned proof line\nfixture.txt:27: another owned result\nOnly synthetic fixture data is displayed.")));
        deliver(visual.panel, error, page(error, {}));
        QCoreApplication::processEvents();
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(visual.panel.grab().save(QDir(capture).filePath(QStringLiteral("remote-tool-detail-owned.png"))));
    }
}

void RemoteToolDetailTest::expandedToolDetailsUseTheReadingColumn() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read output = f.read(QStringLiteral("output"));
    deliver(f.panel, output, page(output, QStringLiteral("A readable owned tool result, with sufficient space for ordinary text.")));
    QCoreApplication::processEvents();
    auto* text = f.text(QStringLiteral("output"));
    QVERIFY(text);
    QVERIFY2(text->width() >= f.panel.width() / 2,
             "Expanded tool details must use the reading column, not a narrow metadata-width strip.");
    f.panel.resize(480, 800);
    QCoreApplication::processEvents();
    QVERIFY(text->width() <= f.panel.width());
}

void RemoteToolDetailTest::wrongBindingAndWrongPageDoNotConsumeTheCorrectRead() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read requested = f.read(QStringLiteral("output"));
    QVERIFY(!requested.command.isEmpty());
    const auto correct = page(requested, QStringLiteral("OWNED_RESULT"));
    const auto requestId = requested.command.value(QStringLiteral("requestId"));
    for (const QString& outer : {QStringLiteral("request_id"), QStringLiteral("command_id")}) {
        QJsonObject envelope{{QStringLiteral("type"), QStringLiteral("command_result")},
                             {QStringLiteral("command_id"), requestId}, {QStringLiteral("request_id"), requestId},
                             {QStringLiteral("result"), correct}};
        envelope.insert(outer, QStringLiteral("wrong"));
        f.panel.receivePayload(requested.owner, QStringLiteral("event"), envelope);
    }
    for (const QString& field : {QStringLiteral("requestId"), QStringLiteral("sessionId"),
                                 QStringLiteral("messageId"), QStringLiteral("partId"),
                                 QStringLiteral("callId"), QStringLiteral("tool"), QStringLiteral("state"),
                                 QStringLiteral("field"), QStringLiteral("detailRevision")}) {
        auto wrong = correct; wrong.insert(field, QStringLiteral("wrong"));
        deliver(f.panel, requested, wrong);
    }
    auto wrong = correct; wrong.insert(QStringLiteral("offset"), 1); deliver(f.panel, requested, wrong);
    for (const QString& field : {QStringLiteral("device_slot"), QStringLiteral("login_session_id")}) {
        auto remote = requested.owner; remote.insert(field, QStringLiteral("wrong"));
        deliver(f.panel, requested, correct, remote);
    }
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("OWNED_RESULT")));
    deliver(f.panel, requested, correct);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("OWNED_RESULT"));
}

void RemoteToolDetailTest::androidCommandOnlyEnvelopeKeepsTheSameRequestBinding() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read read = f.read(QStringLiteral("output"));
    const auto correct = page(read, QStringLiteral("ANDROID_OWNER_RESULT"));
    const auto id = read.command.value(QStringLiteral("requestId"));
    // AndroidSessionSyncCoordinator publishes exactly type/command_id/result;
    // Desktop's prompt-only request_id projection does not apply to this read.
    QJsonObject envelope{{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), id}, {QStringLiteral("result"), correct}};
    auto conflict = envelope;
    conflict.insert(QStringLiteral("request_id"), QStringLiteral("different-optional-request"));
    f.panel.receivePayload(read.owner, QStringLiteral("event"), conflict);
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("ANDROID_OWNER_RESULT")));
    f.panel.receivePayload(read.owner, QStringLiteral("event"), envelope);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("ANDROID_OWNER_RESULT"));
}

void RemoteToolDetailTest::busyRefreshLocksCurrentStateBeforeTheNextSnapshot() {
    Fixture f;
    auto running = part(); running.insert(QStringLiteral("state"), QStringLiteral("running"));
    snapshot(f.panel, f.current, running);
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read original = f.read(QStringLiteral("output"));
    // An ordinary first read still requires the snapshot's Running identity.
    deliver(f.panel, original, page(original, QStringLiteral("UNCONFIRMED_COMPLETED")));
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("UNCONFIRMED_COMPLETED")));
    auto busy = page(original, {});
    busy.insert(QStringLiteral("ok"), false);
    busy.insert(QStringLiteral("errorCode"), QStringLiteral("busy"));
    busy.insert(QStringLiteral("error"), QStringLiteral("detail_changed"));
    deliver(f.panel, original, busy);
    QVERIFY(f.more(QStringLiteral("output"))); f.more(QStringLiteral("output"))->click();
    const Read output = f.read(QStringLiteral("output"));
    auto malformed = page(output, QStringLiteral("MALFORMED_FIRST_PAGE"));
    malformed.insert(QStringLiteral("detailRevision"), QString(64, QLatin1Char('c')));
    malformed.insert(QStringLiteral("state"), QStringLiteral("error"));
    malformed.insert(QStringLiteral("sourceBytesRead"), 4000);
    deliver(f.panel, output, malformed);
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("MALFORMED_FIRST_PAGE")));
    auto completed = page(output, QStringLiteral("COMPLETED_BEFORE_SNAPSHOT"));
    completed.insert(QStringLiteral("detailRevision"), kNewRevision);
    deliver(f.panel, output, completed);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("COMPLETED_BEFORE_SNAPSHOT"));
    auto* metadata = f.panel.findChild<QAbstractButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(metadata && metadata->text().contains(QStringLiteral("已完成")));
    QVERIFY(f.groupButton()->text().contains(QStringLiteral("已完成")));
    QVERIFY(f.groupButton()->text().contains(QStringLiteral("内置工具调用")));

    const Read input = f.read(QStringLiteral("input"));
    auto wrongState = page(input, QStringLiteral("WRONG_REFRESH_STATE"));
    wrongState.insert(QStringLiteral("detailRevision"), kNewRevision);
    wrongState.insert(QStringLiteral("state"), QStringLiteral("running"));
    deliver(f.panel, input, wrongState);
    QVERIFY(!f.text(QStringLiteral("input"))->text().contains(QStringLiteral("WRONG_REFRESH_STATE")));
    auto wrongRevision = page(input, QStringLiteral("WRONG_REFRESH_REVISION"));
    wrongRevision.insert(QStringLiteral("detailRevision"), kRevision);
    deliver(f.panel, input, wrongRevision);
    QVERIFY(!f.text(QStringLiteral("input"))->text().contains(QStringLiteral("WRONG_REFRESH_REVISION")));
    auto correct = page(input, QStringLiteral("CURRENT_INPUT"));
    correct.insert(QStringLiteral("detailRevision"), kNewRevision);
    deliver(f.panel, input, correct);
    QCOMPARE(f.text(QStringLiteral("input"))->text(), QStringLiteral("CURRENT_INPUT"));
}

void RemoteToolDetailTest::sameStateRevisionRefreshRejectsOldPages() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read old = f.read(QStringLiteral("output"));
    auto* button = f.itemButton();
    snapshot(f.panel, f.current, part(kNewRevision), QStringLiteral("event"));
    QCOMPARE(f.itemButton(), button);
    QCOMPARE(f.reads.size(), 6);
    const Read current = f.read(QStringLiteral("output"));
    QCOMPARE(current.command.value(QStringLiteral("detailRevision")).toString(), kNewRevision);
    deliver(f.panel, old, page(old, QStringLiteral("OLD_LATE_PAGE")));
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("OLD_LATE_PAGE")));
    deliver(f.panel, current, page(current, QStringLiteral("NEW_SAME_STATE")));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("NEW_SAME_STATE"));
}

void RemoteToolDetailTest::historyStartedBeforeLiveUpdateCannotRollToolDetailsBack() {
    Fixture f;
    auto running = part(); running.insert(QStringLiteral("state"), QStringLiteral("running"));
    snapshot(f.panel, f.current, running);
    int historyReads = 0;
    QJsonObject historyOwner;
    f.panel.setHistoryHandler([&](const QJsonObject& requested, const QString&, int, RemoteAgentPanel::Completion done) {
        historyOwner = requested;
        ++historyReads;
        done({});
    });
    auto offline = f.current; offline.insert(QStringLiteral("online"), false);
    f.panel.updateSession(offline);
    f.panel.updateSession(f.current);
    QCOMPARE(historyReads, 1);
    // The prior SQL/history request is still in flight when the completed
    // point update arrives. Its later Running snapshot must not retire this.
    snapshot(f.panel, f.current, part(kNewRevision), QStringLiteral("event"));
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read current = f.read(QStringLiteral("output"));
    deliver(f.panel, current, page(current, QStringLiteral("LIVE_COMPLETED_RESULT")));
    const int commands = f.reads.size();
    snapshot(f.panel, historyOwner, running);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("LIVE_COMPLETED_RESULT"));
    QCOMPARE(f.reads.size(), commands);
    auto* metadata = f.panel.findChild<QAbstractButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(metadata && metadata->text().contains(QStringLiteral("已完成")));

    // Another explicit reconnect starts a fresh request. That newer snapshot
    // remains authoritative; this is not a permanent ban on history pages.
    f.panel.updateSession(offline);
    f.panel.updateSession(f.current);
    QCOMPARE(historyReads, 2);
    const QString thirdRevision(64, QLatin1Char('c'));
    snapshot(f.panel, historyOwner, part(thirdRevision));
    const Read fresh = f.read(QStringLiteral("output"));
    QCOMPARE(fresh.command.value(QStringLiteral("detailRevision")).toString(), thirdRevision);
    deliver(f.panel, fresh, page(fresh, QStringLiteral("FRESH_RECONNECT_RESULT")));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("FRESH_RECONNECT_RESULT"));
}

void RemoteToolDetailTest::coordinatorHistoryGenerationKeepsTheCurrentLiveGuard() {
    Fixture f;
    auto running = part(); running.insert(QStringLiteral("state"), QStringLiteral("running"));
    snapshot(f.panel, f.current, running);
    struct HistoryRead {
        QJsonObject request;
        DesktopSessionSyncCoordinator::Completion complete;
    };
    QList<HistoryRead> history;
    QHash<QString, int> delivered;
    QStringList completed;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& request,
            DesktopSessionSyncCoordinator::Completion complete) {
            if (path == QStringLiteral("session-sync/history")) history.append({request, std::move(complete)});
            else complete({}, {});
        }, []() -> AgentController* { return nullptr; }, nullptr,
        QStringLiteral("owned-history-viewer"), QStringLiteral("Owned history viewer"));
    coordinator.setPayloadHandler([&](const QJsonObject& remote, const QString& kind, const QJsonObject& payload) {
        if (kind == QStringLiteral("history_page")) ++delivered[remote.value(QStringLiteral("id")).toString()];
        f.panel.receivePayload(remote, kind, payload);
    });
    coordinator.setCatalogHandler([&](const QJsonArray& catalog) {
        for (const auto& value : catalog)
            if (value.toObject().value(QStringLiteral("id")) == f.current.value(QStringLiteral("id")))
                f.panel.updateSession(value.toObject());
    });
    f.panel.setHistoryHandler([&](const QJsonObject& remote, const QString& before, int limit,
                                 RemoteAgentPanel::Completion done) {
        coordinator.requestRemoteHistory(remote, before, limit,
            [&, done](const QJsonObject&, const QString& error) { completed.append(error); done(error); });
    });
    coordinator.acceptCatalog(QJsonArray{f.current});
    auto offline = f.current; offline.insert(QStringLiteral("online"), false);
    coordinator.acceptCatalog(QJsonArray{offline});
    coordinator.acceptCatalog(QJsonArray{f.current});
    QCOMPARE(history.size(), 1); // H1 has not replied.
    coordinator.connectionLost();
    coordinator.acceptCatalog(QJsonArray{f.current});
    QCOMPARE(history.size(), 2); // H2 belongs to the new selection/connection.
    snapshot(f.panel, f.current, part(kNewRevision), QStringLiteral("event"));
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read output = f.read(QStringLiteral("output"));
    deliver(f.panel, output, page(output, QStringLiteral("CURRENT_H2_LIVE_RESULT")));
    const auto historyPage = [](const QJsonObject& tool) {
        return QJsonObject{{QStringLiteral("ok"), true},
            {QStringLiteral("messages"), QJsonArray{QJsonObject{
                {QStringLiteral("id"), QStringLiteral("msg-visual-fragment")},
                {QStringLiteral("source_message_id"), QStringLiteral("msg-source")},
                {QStringLiteral("role"), QStringLiteral("assistant")}, {QStringLiteral("created"), 1000},
                {QStringLiteral("parts"), QJsonArray{tool}}}}}};
    };
    // Preserve actual serial WS response order. H1 arrives first; it must not
    // finish H2's pending read or clear H2's live-part protection before H2 arrives.
    history[0].complete(historyPage(running), {});
    history[1].complete(historyPage(running), {});
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("CURRENT_H2_LIVE_RESULT"));
    QCOMPARE(delivered.value(f.current.value(QStringLiteral("id")).toString()), 1);
    QCOMPARE(completed.size(), 2);
    QVERIFY(completed[0].contains(QStringLiteral("superseded")));
    QVERIFY(completed[1].isEmpty());

    // A newer H3 can update normally, while another room's read is independent.
    auto other = owner(QStringLiteral("other-history-room"));
    coordinator.acceptCatalog(QJsonArray{f.current, other});
    f.panel.updateSession(offline);
    f.panel.updateSession(f.current); // obtains the actual panel generation owner through its handler
    coordinator.requestRemoteHistory(other, {}, 10, [](const QJsonObject&, const QString&) {});
    QCOMPARE(history.size(), 4);
    const QString freshRevision(64, QLatin1Char('c'));
    history[2].complete(historyPage(part(freshRevision)), {});
    history[3].complete({{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}}, {});
    QCOMPARE(delivered.value(f.current.value(QStringLiteral("id")).toString()), 2);
    QCOMPARE(delivered.value(other.value(QStringLiteral("id")).toString()), 1);
    const Read fresh = f.read(QStringLiteral("output"));
    QCOMPARE(fresh.command.value(QStringLiteral("detailRevision")).toString(), freshRevision);
    deliver(f.panel, fresh, page(fresh, QStringLiteral("CURRENT_H3_RESULT")));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("CURRENT_H3_RESULT"));
}

void RemoteToolDetailTest::accountAndGenerationChangesDiscardOldDetails() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    Read old = f.read(QStringLiteral("output"));
    deliver(f.panel, old, page(old, QStringLiteral("ACCOUNT_A_CACHE")));
    for (const auto& scope : {qMakePair(QStringLiteral("other-account"), quint64(8)),
                              qMakePair(QStringLiteral("other-account"), quint64(9))}) {
        f.panel.setToolDetailScope(scope.first, scope.second);
        snapshot(f.panel, f.current);
        QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("ACCOUNT_A_CACHE")));
        QVERIFY(f.itemButton()); f.itemButton()->click();
        const Read current = f.read(QStringLiteral("output"));
        QVERIFY(current.command.value(QStringLiteral("requestId")) != old.command.value(QStringLiteral("requestId")));
        deliver(f.panel, old, page(old, QStringLiteral("STALE_SCOPE")));
        QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("STALE_SCOPE")));
        deliver(f.panel, current, page(current, QStringLiteral("CURRENT_SCOPE")));
        QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("CURRENT_SCOPE"));
        old = current;
    }
}

void RemoteToolDetailTest::transportReplacementDiscardsPendingReads() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read old = f.read(QStringLiteral("output"));
    const int count = f.reads.size();
    f.panel.setCommandHandler([&](const QJsonObject& current, const QJsonObject& command,
                                  RemoteAgentPanel::Completion done) {
        if (command.value(QStringLiteral("action")) == QStringLiteral("get_tool_detail"))
            f.reads.append({current, command});
        done({});
    });
    snapshot(f.panel, f.current);
    deliver(f.panel, old, page(old, QStringLiteral("OLD_TRANSPORT")));
    QVERIFY(f.itemButton()); f.itemButton()->click();
    QCOMPARE(f.reads.size(), count + 3);
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("OLD_TRANSPORT")));
    const Read current = f.read(QStringLiteral("output"));
    deliver(f.panel, current, page(current, QStringLiteral("NEW_TRANSPORT")));
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("NEW_TRANSPORT"));
}

void RemoteToolDetailTest::switchOwnerAndReconnectNeverReplayOldRead() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read old = f.read(QStringLiteral("output"));
    f.current = owner(QStringLiteral("session-B"));
    f.panel.openSession(f.current); snapshot(f.panel, f.current);
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read current = f.read(QStringLiteral("output"));
    deliver(f.panel, old, page(old, QStringLiteral("A_MUST_NOT_REACH_B")));
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("A_MUST_NOT_REACH_B")));
    auto replacement = f.current; replacement.insert(QStringLiteral("login_session_id"), QStringLiteral("new-login"));
    f.panel.updateSession(replacement);
    deliver(f.panel, current, page(current, QStringLiteral("OLD_LOGIN_MUST_NOT_APPLY")));
    QVERIFY(!f.text(QStringLiteral("output"))->text().contains(QStringLiteral("OLD_LOGIN_MUST_NOT_APPLY")));
    const int count = f.reads.size();
    f.panel.openSession(replacement); snapshot(f.panel, replacement);
    QCOMPARE(f.reads.size(), count);
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    QCOMPARE(f.reads.size(), count + 3);
}

void RemoteToolDetailTest::receivedFieldsRejectMissingAuthorityAndRegressingPages() {
    QTemporaryDir tmp;
    const auto path=tmp.filePath("commands.sqlite").toUtf8();
    QJsonArray scope{"owned","mac","login","room","epoch","msg","step",kRevision,"commandExecution","","completed"};
    const auto encoded=[&] { return QJsonDocument(scope).toJson(QJsonDocument::Compact); };
    const auto key=encoded();
    const char* prefix=R"({"text":"ab","total":4,"next":2})";
    const char* full=R"({"text":"abcd","total":4,"next":0})";
    QVERIFY(!mai_received_command_save(path,key,"input",R"({"text":"a","total":4,"next":0})"));
    QVERIFY(mai_received_command_save(path,key,"input",prefix));
    QVERIFY(mai_received_command_save(path,key,"input",full));
    QVERIFY(mai_received_command_save(path,key,"input",prefix));
    auto* loaded=mai_received_command_read(path,key,"input");
    QVERIFY(loaded);
    QCOMPARE(QByteArray(loaded),QByteArray(full));
    mai_received_command_free(loaded);
    QVERIFY(!mai_received_command_read(path,key,"output"));
    for (int i=0;i<scope.size();++i) {
        const auto previous=scope.at(i);
        scope[i]="other";
        QVERIFY(!mai_received_command_read(path,encoded(),"input"));
        scope[i]=previous;
    }
    scope[4]="";
    QVERIFY(!mai_received_command_save(path,encoded(),"output",full));
}

void RemoteToolDetailTest::receivedCommandsSurviveRestartButNotOwnerRotation() {
    auto actor=owner("owned-room",QUuid::createUuid().toString(QUuid::WithoutBraces));
    actor["invoke_epoch"]="epoch-A";
    auto tool=part();
    tool["tool"]="commandExecution";
    {
        Fixture f(false);
        f.panel.openSession(actor);
        snapshot(f.panel,actor,tool);
        QTRY_COMPARE(f.reads.size(),3);
        for (const auto& read:f.reads) {
            auto field=read.command["field"].toString();
            auto result=page(read,field=="input" ? "echo saved" : field=="output" ? "saved text" : "");
            result["tool"]="commandExecution";
            deliver(f.panel,read,result);
        }
        QVERIFY(QThreadPool::globalInstance()->waitForDone(4000));
    }
    Fixture reopened(false);
    reopened.panel.openSession(actor);
    snapshot(reopened.panel,actor,tool);
    QVERIFY(reopened.groupButton()); reopened.groupButton()->click();
    QVERIFY(reopened.itemButton()); reopened.itemButton()->click();
    QCOMPARE(reopened.reads.size(),0);
    QVERIFY(reopened.text("output"));
    QCOMPARE(reopened.text("output")->text(),QString("saved text"));
    actor["invoke_epoch"]="epoch-B";
    Fixture rotated(false);
    rotated.panel.openSession(actor);
    snapshot(rotated.panel,actor,tool);
    QTRY_COMPARE(rotated.reads.size(),3);
}

void RemoteToolDetailTest::offlineCacheAndLegacyInlineRemainReadable() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read output = f.read(QStringLiteral("output"));
    deliver(f.panel, output, page(output, QStringLiteral("CACHED_WHILE_OFFLINE")));
    auto offline = f.current; offline.insert(QStringLiteral("online"), false); f.panel.updateSession(offline);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QStringLiteral("CACHED_WHILE_OFFLINE"));
    const int count = f.reads.size();
    QVERIFY(f.more(QStringLiteral("input"))); f.more(QStringLiteral("input"))->click();
    QCOMPARE(f.reads.size(), count);
    f.panel.updateSession(f.current);
    QCOMPARE(f.reads.size(), count);
    f.more(QStringLiteral("input"))->click();
    QCOMPARE(f.reads.size(), count + 1);

    Fixture legacy;
    auto inlinePart = part();
    inlinePart.remove(QStringLiteral("detailRevision")); inlinePart.remove(QStringLiteral("detailsAvailable"));
    inlinePart.insert(QStringLiteral("input"), QStringLiteral("LEGACY_INPUT"));
    inlinePart.insert(QStringLiteral("output"), QStringLiteral("LEGACY_OUTPUT"));
    snapshot(legacy.panel, legacy.current, inlinePart);
    QVERIFY(legacy.groupButton()); legacy.groupButton()->click();
    QVERIFY(legacy.itemButton()); legacy.itemButton()->click();
    QCOMPARE(legacy.reads.size(), 0);
    QCOMPARE(legacy.text(QStringLiteral("input"))->text(), QStringLiteral("LEGACY_INPUT"));
    QCOMPARE(legacy.text(QStringLiteral("output"))->text(), QStringLiteral("LEGACY_OUTPUT"));
}

void RemoteToolDetailTest::busyAndInvalidUtf8PagesRemainExplicit() {
    Fixture f;
    QVERIFY(f.groupButton()); f.groupButton()->click();
    QVERIFY(f.itemButton()); f.itemButton()->click();
    const Read input = f.read(QStringLiteral("input"));
    auto result = page(input, QStringLiteral("unused"));
    result.insert(QStringLiteral("ok"), false); result.insert(QStringLiteral("errorCode"), QStringLiteral("busy"));
    result.insert(QStringLiteral("error"), QStringLiteral("Tool detail revision changed."));
    deliver(f.panel, input, result);
    QVERIFY(f.more(QStringLiteral("input"))->isVisible());
    const int count = f.reads.size();
    f.more(QStringLiteral("input"))->click();
    QCOMPARE(f.reads.size(), count + 3);
    for (int index = count; index < f.reads.size(); ++index)
        QCOMPARE(f.reads[index].command.value(QStringLiteral("offset")).toInt(), 0);
    const Read output = f.read(QStringLiteral("output"));
    const QByteArray bytes("bad\xff", 4);
    auto invalid = page(output, QString::fromUtf8(bytes));
    // A first-page refresh deliberately omitted the retired revision in its
    // request. The owner still returns the actual current SHA256 in its reply.
    invalid.insert(QStringLiteral("detailRevision"), kNewRevision);
    invalid.insert(QStringLiteral("sourceBytesRead"), 4); invalid.insert(QStringLiteral("totalBytes"), 4);
    invalid.insert(QStringLiteral("textIsValidUtf8"), false);
    invalid.insert(QStringLiteral("rawBase64"), QString::fromLatin1(bytes.toBase64()));
    deliver(f.panel, output, invalid);
    QCOMPARE(f.text(QStringLiteral("output"))->text(), QString::fromUtf8(bytes));
    QVERIFY(f.text(QStringLiteral("output"))->toolTip().contains(QStringLiteral("UTF-8")));
}

QTEST_MAIN(RemoteToolDetailTest)
#include "RemoteToolDetailTest.moc"
