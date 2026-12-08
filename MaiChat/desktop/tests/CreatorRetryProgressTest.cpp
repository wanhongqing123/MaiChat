// Purpose: observe real Core retry events through the desktop Controller/Panel.
// All requests, waits and the counter-only tool are owned in-process fixtures.
#include <QApplication>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEvent>
#include <QLabel>
#include <QMetaMethod>
#include <QPushButton>
#include <QSignalSpy>
#include <QScreen>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

#include "MaiTool.h"
#include "agent/AgentChatPanel.h"
#include "agent/AgentController.h"
#include "markdown/MarkdownView.h"
#include "ui/UiPalette.h"

namespace {

struct RetryState {
    std::atomic<int> calls{0};
    std::atomic<int> tools{0};
    std::atomic<int> retries{0};
    std::atomic<bool> releaseFailure{false};
    std::atomic<bool> releaseResult{false};
    std::atomic<bool> callerOwnsRetryBudget{true};
    std::mutex mutex;
    std::condition_variable changed;
    MaiEvent lastRetry;
    bool terminalFailure = false;
    bool connectionWait = false;
    long delayMs = 3000;

    bool wait(const std::atomic<bool>& released, const std::atomic<bool>& canceled) {
        std::unique_lock<std::mutex> lock(mutex);
        while (!released.load() && !canceled.load())
            changed.wait_for(lock, std::chrono::milliseconds(10));
        return !canceled.load();
    }

    MaiEvent retryEvent() {
        std::lock_guard<std::mutex> lock(mutex);
        return lastRetry;
    }
};

class OwnedRetryTool final : public MaiTool {
public:
    explicit OwnedRetryTool(std::shared_ptr<RetryState> state) : state_(std::move(state)) {}
    std::string name() const override {
        return "owned_retry_counter";
    }
    std::string description() const override {
        return "Count one owned local operation.";
    }
    std::string parametersSchema() const override {
        return R"({"type":"object"})";
    }
    bool requiresApproval(const std::string&) const override {
        return false;
    }
    MaiToolResult execute(const std::string&, const MaiToolContext&) override {
        ++state_->tools;
        return MaiToolResult::success("Owned operation completed once");
    }

private:
    std::shared_ptr<RetryState> state_;
};

class ControlledRetryModel final : public MaiModelClient {
public:
    explicit ControlledRetryModel(std::shared_ptr<RetryState> state) : state_(std::move(state)) {}
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink,
                    const std::atomic<bool>& cancel) override {
        if (!request.callerManagesRetries) state_->callerOwnsRetryBudget = false;
        const int call = ++state_->calls;
        if (call == 1) {
            if (sink.onToolCall)
                sink.onToolCall({"owned_completed_call", "owned_retry_counter", "{}"});
            return {};
        }
        if (call == 2) {
            if (!state_->wait(state_->releaseFailure, cancel))
                return {MaiErrorCode::Canceled, "Owned cancellation"};
            // Existing Core recovery, not this model or UI, owns the next call.
            return MaiError{MaiErrorCode::Network, "Owned recoverable interruption"}
                .withRetryAdvice(
                    {5, state_->delayMs, -1, false, state_->connectionWait, state_->delayMs});
        }
        if (!state_->wait(state_->releaseResult, cancel))
            return {MaiErrorCode::Canceled, "Owned cancellation"};
        if (state_->terminalFailure)
            return {MaiErrorCode::Protocol, "Owned terminal failure without retry advice"};
        if (sink.onText) sink.onText("Owned recovered answer");
        return {};
    }

private:
    std::shared_ptr<RetryState> state_;
};

bool waitFor(const std::function<bool()>& condition, int timeout = 5000) {
    QElapsedTimer deadline;
    deadline.start();
    while (!condition() && deadline.elapsed() < timeout) QTest::qWait(1);
    return condition();
}

class RetryHarness {
public:
    QTemporaryDir workspace;
    std::shared_ptr<RetryState> state = std::make_shared<RetryState>();
    std::unique_ptr<AgentController> controller;
    std::unique_ptr<AgentChatPanel> panel;
    QString first;
    QString second;
    QString turn;
    MaiEventBus::Token token = 0;

    RetryHarness(bool terminalFailure, bool longWait, bool connectionWait,
                 bool createPanel = true) {
        state->terminalFailure = terminalFailure;
        state->connectionWait = connectionWait;
        state->delayMs = longWait ? 30000 : 3000;
        const auto observed = state;
        controller = std::make_unique<AgentController>(
            std::make_unique<ControlledRetryModel>(state), QString(),
            [observed](MaiToolRegistry& registry) {
                registry.add(std::make_unique<OwnedRetryTool>(observed));
            });
        first = controller->createSession(workspace.path(), QStringLiteral("Owned retry owner"));
        second = controller->createSession(workspace.path(), QStringLiteral("Owned other owner"));
        token = controller->agent().eventBus().subscribe([observed](const MaiEvent& event) {
            if (event.type != MaiEventType::ModelRequestRetrying) return;
            {
                std::lock_guard<std::mutex> lock(observed->mutex);
                observed->lastRetry = event;
            }
            ++observed->retries;
        });
        if (createPanel) {
            panel = std::make_unique<AgentChatPanel>(*controller);
            panel->resize(1050, 760);
            panel->show();
        }
    }

    ~RetryHarness() {
        if (controller->agent().isBusy(first.toStdString())) controller->interrupt(first);
        state->releaseFailure = true;
        state->releaseResult = true;
        state->changed.notify_all();
        controller->agent().waitIdle();
        controller->agent().eventBus().unsubscribe(token);
        panel.reset();
        controller.reset();
    }

    bool open(const QString& owner) {
        QSignalSpy ready(panel.get(), SIGNAL(historyPageReady(QString)));
        panel->openSession(owner);
        return waitFor([&] {
            for (const auto& event : ready)
                if (!event.isEmpty() && event.front().toString() == owner) return true;
            return false;
        });
    }

    bool start() {
        if (!controller->sendPrompt(
                first, QStringLiteral("Owned instruction; complete the counter then recover")))
            return false;
        turn = QString::fromStdString(controller->agent().activeTurnId(first.toStdString()));
        if (!waitFor([&] { return state->calls.load() == 2; })) return false;
        state->releaseFailure = true;
        state->changed.notify_all();
        return waitFor([&] { return state->retries.load() >= 1; });
    }

    int userMessages() const {
        int count = 0;
        for (const auto& message : controller->agent().listMessages(first.toStdString()))
            count += message.role == MaiRole::User;
        return count;
    }
};

QString visibleRetryText(const AgentChatPanel& panel) {
    for (const auto* row : panel.findChildren<QWidget*>(QStringLiteral("agentThinkingCard"))) {
        if (!row->isVisible()) continue;
        for (const auto* label : row->findChildren<QLabel*>())
            if (label->isVisible() &&
                (label->text().startsWith(QStringLiteral("正在重新连接")) ||
                 label->text().startsWith(QStringLiteral("正在等待网络连接"))))
                return label->text();
    }
    return {};
}

bool drainController(AgentController& controller) {
    QCoreApplication::sendPostedEvents(&controller, QEvent::MetaCall);
    auto done = std::make_shared<std::atomic<bool>>(false);
    QMetaObject::invokeMethod(&controller, [done] { done->store(true); }, Qt::QueuedConnection);
    return waitFor([done] { return done->load(); });
}

struct ForwardedProgress {
    QString owner;
    QString turn;
    int attempt;
    int limit;
    qint64 delayMs;
    bool waitingForConnection;
    Qt::HANDLE thread;
};

}  // namespace

// DirectConnection records the producer thread. AutoConnection would itself
// move delivery and could mask a broken Controller bridge.
class RetryProgressReceiver final : public QObject {
    Q_OBJECT
public:
    std::mutex mutex;
    std::vector<ForwardedProgress> events;
public slots:
    void observe(const QString& owner, const QString& turn, int attempt, int limit, qint64 delayMs,
                 bool waitingForConnection) {
        std::lock_guard<std::mutex> lock(mutex);
        events.push_back({owner, turn, attempt, limit, delayMs, waitingForConnection,
                          QThread::currentThreadId()});
    }
};

class CreatorRetryProgressTest final : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        UiPalette::apply(*qApp);
    }
    void controllerForwardsActualCoreRetryOnTheGuiThread();
    void activityShowsRecoveryWithoutResendingTheUserOrTool_data();
    void activityShowsRecoveryWithoutResendingTheUserOrTool();
    void recoveryStatusStaysWithItsOwnerAndRejectsAnOldTurn();
};

void CreatorRetryProgressTest::controllerForwardsActualCoreRetryOnTheGuiThread() {
    RetryHarness fixture(false, true, false, false);
    QVERIFY(fixture.workspace.isValid() && !fixture.first.isEmpty());
    RetryProgressReceiver receiver;
    const int signal = fixture.controller->metaObject()->indexOfSignal(
        "modelRequestRetrying(QString,QString,int,int,qint64,bool)");
    if (signal >= 0) {
        const int slot =
            receiver.metaObject()->indexOfSlot("observe(QString,QString,int,int,qint64,bool)");
        QVERIFY(slot >= 0);
        QVERIFY(QObject::connect(fixture.controller.get(),
                                 fixture.controller->metaObject()->method(signal), &receiver,
                                 receiver.metaObject()->method(slot), Qt::DirectConnection));
    }
    QVERIFY2(fixture.start(),
             "Owned Core fixture must actually emit ModelRequestRetrying before bridge checks");
    const MaiEvent original = fixture.state->retryEvent();
    QCOMPARE(original.turnId, fixture.turn.toStdString());
    QVERIFY2(original.modelRetry.has_value(),
             "The actual Core retry event must carry typed modelRetry data");
    QCOMPARE(original.modelRetry->attempt, 1);
    QCOMPARE(original.modelRetry->limit, 5);
    QCOMPARE(original.modelRetry->delayMs, fixture.state->delayMs);
    QVERIFY(!original.modelRetry->waitingForConnection);
    QVERIFY2(signal >= 0,
             "Core emitted retry progress, but AgentController exposes no GUI progress signal");
    QVERIFY(drainController(*fixture.controller));
    {
        std::lock_guard<std::mutex> lock(receiver.mutex);
        QCOMPARE(receiver.events.size(), std::size_t(1));
        QCOMPARE(receiver.events.front().owner, fixture.first);
        QCOMPARE(receiver.events.front().turn, fixture.turn);
        QCOMPARE(receiver.events.front().attempt, original.modelRetry->attempt);
        QCOMPARE(receiver.events.front().limit, original.modelRetry->limit);
        QCOMPARE(receiver.events.front().delayMs,
                 static_cast<qint64>(original.modelRetry->delayMs));
        QCOMPARE(receiver.events.front().waitingForConnection,
                 original.modelRetry->waitingForConnection);
        QCOMPARE(receiver.events.front().thread, QThread::currentThreadId());
    }
    // CLI detail is not a numeric authority. Preserve the genuine typed event
    // while changing only that presentation text; bridge delivery must be equal.
    MaiEvent localized = original;
    localized.detail = "Owned opaque presentation text without retry numbers";
    fixture.controller->agent().eventBus().publish(localized);
    QVERIFY(drainController(*fixture.controller));
    {
        std::lock_guard<std::mutex> lock(receiver.mutex);
        QCOMPARE(receiver.events.size(), std::size_t(2));
        QCOMPARE(receiver.events.back().attempt, original.modelRetry->attempt);
        QCOMPARE(receiver.events.back().limit, original.modelRetry->limit);
        QCOMPARE(receiver.events.back().delayMs, static_cast<qint64>(original.modelRetry->delayMs));
        QCOMPARE(receiver.events.back().waitingForConnection,
                 original.modelRetry->waitingForConnection);
    }
    QCOMPARE(fixture.state->tools.load(), 1);
    QCOMPARE(fixture.userMessages(), 1);
}

void CreatorRetryProgressTest::activityShowsRecoveryWithoutResendingTheUserOrTool_data() {
    QTest::addColumn<QString>("outcome");
    QTest::newRow("success") << QStringLiteral("success");
    QTest::newRow("final-failure") << QStringLiteral("final-failure");
    QTest::newRow("cancel") << QStringLiteral("cancel");
    QTest::newRow("connection-wait") << QStringLiteral("connection-wait");
}

void CreatorRetryProgressTest::activityShowsRecoveryWithoutResendingTheUserOrTool() {
    QFETCH(QString, outcome);
    const bool cancel =
        outcome == QStringLiteral("cancel") || outcome == QStringLiteral("connection-wait");
    const bool connectionWait = outcome == QStringLiteral("connection-wait");
    RetryHarness fixture(outcome == QStringLiteral("final-failure"), cancel, connectionWait);
    QVERIFY(fixture.workspace.isValid() && !fixture.first.isEmpty());
    QVERIFY(QTest::qWaitForWindowExposed(fixture.panel.get()));
    QVERIFY(fixture.open(fixture.first));
    QVERIFY2(fixture.start(), "Owned model/tool fixture must reach actual Core retry wait");
    const MaiEvent actualRetry = fixture.state->retryEvent();
    QVERIFY2(actualRetry.modelRetry.has_value(),
             "Actual Core retry progress must contain typed fields");
    QCOMPARE(actualRetry.modelRetry->attempt, 1);
    QCOMPARE(actualRetry.modelRetry->limit, connectionWait ? 0 : 5);
    QCOMPARE(actualRetry.modelRetry->delayMs, fixture.state->delayMs);
    QCOMPARE(actualRetry.modelRetry->waitingForConnection, connectionWait);
    auto* editor = fixture.panel->findChild<QTextEdit*>(QStringLiteral("agentPromptEditor"));
    auto* stop = fixture.panel->findChild<QPushButton*>(QStringLiteral("agentStopButton"));
    QVERIFY(editor && stop);
    const QString expected = connectionWait ? QStringLiteral("正在等待网络连接，恢复后自动继续")
                                            : QStringLiteral("正在重新连接 1/5，稍后自动继续");
    QTRY_COMPARE_WITH_TIMEOUT(visibleRetryText(*fixture.panel), expected, 1500);
    QVERIFY(fixture.controller->agent().isBusy(fixture.first.toStdString()));
    QVERIFY(stop->isVisible() && stop->isEnabled());
    QVERIFY(editor->isEnabled() && !editor->isReadOnly());
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, this, [&] { ++ticks; });
    heartbeat.start();
    QTest::keyClicks(editor, QStringLiteral("owned draft while reconnection waits"), Qt::NoModifier,
                     0);
    QTRY_VERIFY(ticks >= 3);
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft while reconnection waits"));
    const QString captureDirectory = qEnvironmentVariable("MAICHAT_RETRY_CAPTURE_DIR");
    if (!captureDirectory.isEmpty()) {
        QVERIFY(QDir().mkpath(captureDirectory));
        QTest::qWait(16);
        const QPoint origin = fixture.panel->mapToGlobal(QPoint());
        const QPixmap image = fixture.panel->screen()->grabWindow(
            0, origin.x(), origin.y(), fixture.panel->width(), fixture.panel->height());
        QVERIFY(image.save(QDir(captureDirectory).filePath(outcome + QStringLiteral("-recovering.png"))));
    }
    QCOMPARE(fixture.state->calls.load(), 2);
    QCOMPARE(fixture.state->tools.load(), 1);
    QCOMPARE(fixture.userMessages(), 1);
    if (cancel) {
        stop->click();
    } else {
        QTRY_COMPARE_WITH_TIMEOUT(fixture.state->calls.load(), 3, 5000);
        fixture.state->releaseResult = true;
        fixture.state->changed.notify_all();
    }
    QTRY_VERIFY(!fixture.controller->agent().isBusy(fixture.first.toStdString()));
    QVERIFY(drainController(*fixture.controller));
    QTRY_VERIFY(visibleRetryText(*fixture.panel).isEmpty());
    QTRY_VERIFY(!stop->isVisible());
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft while reconnection waits"));
    QCOMPARE(fixture.state->tools.load(), 1);
    QCOMPARE(fixture.userMessages(), 1);
    QCOMPARE(fixture.state->calls.load(), cancel ? 2 : 3);
    QVERIFY(fixture.state->callerOwnsRetryBudget.load());
    const auto result = fixture.controller->agent().getTurnOutcome(fixture.first.toStdString());
    QVERIFY(result);
    QCOMPARE(result.value().status, cancel ? MaiTurnStatus::Interrupted
                                    : outcome == QStringLiteral("success")
                                        ? MaiTurnStatus::Completed
                                        : MaiTurnStatus::Failed);
}

void CreatorRetryProgressTest::recoveryStatusStaysWithItsOwnerAndRejectsAnOldTurn() {
    RetryHarness fixture(false, true, false);
    QVERIFY(QTest::qWaitForWindowExposed(fixture.panel.get()));
    QVERIFY(fixture.open(fixture.first));
    QVERIFY(fixture.start());
    QVERIFY2(fixture.state->retryEvent().modelRetry.has_value(),
             "Owner checks require a real typed Core retry event");
    const QString expected = QStringLiteral("正在重新连接 1/5，稍后自动继续");
    QTRY_COMPARE_WITH_TIMEOUT(visibleRetryText(*fixture.panel), expected, 1500);
    const MaiEvent oldRetry = fixture.state->retryEvent();
    QVERIFY(fixture.open(fixture.second));
    QVERIFY(visibleRetryText(*fixture.panel).isEmpty());
    fixture.controller->agent().eventBus().publish(oldRetry);
    QVERIFY(drainController(*fixture.controller));
    QVERIFY(visibleRetryText(*fixture.panel).isEmpty());
    QVERIFY(fixture.open(fixture.first));
    QTRY_COMPARE(visibleRetryText(*fixture.panel), expected);
    QVERIFY(fixture.controller->interrupt(fixture.first));
    QTRY_VERIFY(!fixture.controller->agent().isBusy(fixture.first.toStdString()));
    QVERIFY(drainController(*fixture.controller));
    QTRY_VERIFY(visibleRetryText(*fixture.panel).isEmpty());
    QVERIFY(fixture.controller->sendPrompt(fixture.first,
                                           QStringLiteral("Owned explicit replacement turn")));
    const QString current = QString::fromStdString(
        fixture.controller->agent().activeTurnId(fixture.first.toStdString()));
    QVERIFY(!current.isEmpty() && current != fixture.turn);
    QTRY_COMPARE(fixture.state->calls.load(), 3);
    fixture.controller->agent().eventBus().publish(oldRetry);
    QVERIFY(drainController(*fixture.controller));
    QVERIFY2(visibleRetryText(*fixture.panel).isEmpty(),
             "Old retry progress must not label a replacement turn");
    fixture.state->releaseResult = true;
    fixture.state->changed.notify_all();
    QTRY_VERIFY(!fixture.controller->agent().isBusy(fixture.first.toStdString()));
    QCOMPARE(fixture.state->tools.load(), 1);
}

QTEST_MAIN(CreatorRetryProgressTest)
#include "CreatorRetryProgressTest.moc"
