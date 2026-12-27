// Purpose: exercise real Creator widgets against one owned authoritative store.
// Boundary: independent RED source; no model, account, network or product test
// hook.
#include <QApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>
#include <QThread>
#include <QTimer>
#include <QWheelEvent>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include "MaiMemoryStore.h"
#include "MaiSessionStore.h"
#include "agent/DesktopMaiAgentConversationSource.h"
#include "ui/ConversationSourceView.h"
#include "agent/AgentController.h"
#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLabel.h"
#include "ui/UiPalette.h"
#include "ui/ConversationMessageView.h"

namespace {

QString messageId(const QString& session, int index) {
    return QStringLiteral("msg_%1_%2").arg(session).arg(index, 4, 10, QLatin1Char('0'));
}

QString partId(const QString& session, int index) {
    return QStringLiteral("part_") + messageId(session, index);
}

struct ReadGate {
    std::thread::id guiThread = std::this_thread::get_id();
    std::mutex stateMutex;
    std::condition_variable changed;
    std::string session;
    bool olderOnly = false;
    std::atomic<bool> armed{false};
    std::atomic<bool> entered{false};
    std::atomic<bool> released{false};
    std::atomic<bool> timedOut{false};
    std::atomic<int> guiReads{0};
    std::atomic<int> heldPageReads{0};

    void arm(const QString& selected, bool onlyOlder = false) {
        session = selected.toStdString();
        olderOnly = onlyOlder;
        entered = false;
        released = false;
        timedOut = false;
        guiReads = 0;
        heldPageReads = 0;
        armed = true;
    }

    void traceRead() {
        if (armed && std::this_thread::get_id() == guiThread) ++guiReads;
    }

    void holdPage(const std::string& selected, const std::string& before, std::size_t limit) {
        if (!armed || selected != session || !limit ||
            (olderOnly && before.empty()))
            return;
        ++heldPageReads;
        entered = true;
        awaitRelease();
    }

    void awaitRelease() {
        changed.notify_all();
        // The forwarding backend mutex remains held here. GUI metadata reads
        // therefore expose a partial fix which moved only page I/O to a worker.
        std::unique_lock<std::mutex> lock(stateMutex);
        if (!changed.wait_for(lock, std::chrono::milliseconds(1500),
                              [this] { return released.load(); })) {
            timedOut = true;
            released = true;
            changed.notify_all();
        }
    }

    void release() {
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            released = true;
        }
        changed.notify_all();
    }
};

// History fixture state remains in this one backend. The gate models a slow read
// holding the same backend lock as metadata; it never returns invented history.
// Only the exercised history/control operations are forwarded. This fixture does
// not claim transparent support for unrelated optional imports or model tools.
class GatedHistoryStore final : public MaiSessionStore {
public:
    GatedHistoryStore(std::unique_ptr<MaiSessionStore> backend, std::shared_ptr<ReadGate> gate)
        : backend_(std::move(backend)), gate_(std::move(gate)) {}

    void putSession(const MaiSession& value) override {
        backend_->putSession(value);
    }
    bool getSession(const std::string& id, MaiSession& out) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        const bool found = backend_->getSession(id, out);
        return found;
    }
    std::vector<MaiSession> listSessions() const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        return backend_->listSessions();
    }
    bool removeSession(const std::string& id) override {
        return backend_->removeSession(id);
    }
    bool clearMessages(const std::string& id) override {
        std::lock_guard<std::mutex> lock(backendMutex_);
        return backend_->clearMessages(id);
    }
    void putMessage(const std::string& id, const MaiMessage& value) override {
        backend_->putMessage(id, value);
    }
    std::vector<MaiMessage> listMessages(const std::string& id) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        return backend_->listMessages(id);
    }
    std::vector<MaiMessage> listMessagesPage(const std::string& id, const std::string& before,
                                             std::size_t limit) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        auto result = backend_->listMessagesPage(id, before, limit);
        // Hold after capture so revision/cancellation cases exercise an actually
        // stale result, rather than changing data before its first read.
        gate_->holdPage(id, before, limit);
        return result;
    }
    bool getMessage(const std::string& id, const std::string& message,
                    MaiMessage& out) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        const bool found = backend_->getMessage(id, message, out);
        return found;
    }
    bool mutateSession(const std::string& id,
                       const std::function<void(MaiSession&)>& change) override {
        return backend_->mutateSession(id, change);
    }
    void recoverInterruptedTools(const std::string& error, std::int64_t completed) override {
        backend_->recoverInterruptedTools(error, completed);
    }
    MaiError lastWriteError() const override {
        return backend_->lastWriteError();
    }
    MaiError lastReadError() const override {
        return backend_->lastReadError();
    }
    MaiError lastProjectionError() const override {
        return backend_->lastProjectionError();
    }
    MaiResult<MaiMessage> readTurnMetadata(const std::string& id,
                                           const std::string& turn) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        return backend_->readTurnMetadata(id, turn);
    }
    bool getContextCheckpoint(const std::string& id, MaiContextCheckpoint& out) const override {
        gate_->traceRead();
        std::lock_guard<std::mutex> lock(backendMutex_);
        return backend_->getContextCheckpoint(id, out);
    }
    MaiError insertSpecialistTask(const MaiSpecialistTask& value) override {
        return backend_->insertSpecialistTask(value);
    }
    bool getSpecialistTask(const std::string& id, const std::string& owner,
                           MaiSpecialistTask& out) const override {
        return backend_->getSpecialistTask(id, owner, out);
    }
    MaiError deleteCompletedSpecialistTask(const std::string& id,
                                           const std::string& owner) override {
        return backend_->deleteCompletedSpecialistTask(id, owner);
    }
    MaiError appendSpecialistText(const std::string& id, const std::string& owner,
                                  const std::string& text, MaiMillis checked) override {
        return backend_->appendSpecialistText(id, owner, text, checked);
    }
    MaiError updateSpecialistProgress(const std::string& id, const std::string& owner,
                                      MaiMillis checked) override {
        return backend_->updateSpecialistProgress(id, owner, checked);
    }
    MaiError recoverStatusCheckFailures() override {
        return backend_->recoverStatusCheckFailures();
    }
    MaiError finishSpecialistTask(const std::string& id, const std::string& owner,
                                  MaiSpecialistTaskStatus status, const std::string& text,
                                  const std::string& path, MaiMillis finished) override {
        return backend_->finishSpecialistTask(id, owner, status, text, path, finished);
    }
    std::vector<MaiSpecialistTask> listActiveSpecialistTasks(std::size_t limit) const override {
        return backend_->listActiveSpecialistTasks(limit);
    }
    std::vector<MaiSpecialistTask> listUnnotifiedSpecialistTasks(std::size_t limit) const override {
        return backend_->listUnnotifiedSpecialistTasks(limit);
    }
    MaiResult<std::string> reserveSpecialistNotification(const std::string& id,
                                                         const std::string& owner,
                                                         const std::string& message,
                                                         MaiMillis at) override {
        return backend_->reserveSpecialistNotification(id, owner, message, at);
    }
    MaiError markSpecialistNotified(const std::string& id, const std::string& owner,
                                    const std::string& message, MaiMillis at) override {
        return backend_->markSpecialistNotified(id, owner, message, at);
    }
    MaiError markSpecialistResultAlreadyDelivered(const std::string& id, const std::string& owner,
                                                  MaiMillis at) override {
        return backend_->markSpecialistResultAlreadyDelivered(id, owner, at);
    }

private:
    std::unique_ptr<MaiSessionStore> backend_;
    std::shared_ptr<ReadGate> gate_;
    mutable std::mutex backendMutex_;
};

struct OwnedHistory {
    QTemporaryDir directory;
    const QString first = QStringLiteral("owned_creator_a");
    const QString second = QStringLiteral("owned_creator_b");
    std::shared_ptr<ReadGate> gate = std::make_shared<ReadGate>();
    std::unique_ptr<MaiSessionStore> prepared;

    explicit OwnedHistory(int count = 121) {
        auto backend = makeMaiMemoryStore();
        for (const QString& selected : {first, second}) {
            MaiSession session;
            session.id = selected.toStdString();
            session.directory = directory.path().toStdString();
            session.created = session.updated = 1;
            backend->putSession(session);
            for (int index = 0; index < count; ++index) {
                MaiMessage message;
                message.id = messageId(selected, index).toStdString();
                message.role = MaiRole::Assistant;
                message.created = message.completed = index + 1;
                message.parts.push_back({partId(selected, index).toStdString(),
                                         MaiTextPart{QStringLiteral("Owned %1 row %2\n\n")
                                                         .arg(selected)
                                                         .arg(index)
                                                         .toStdString() +
                                                     std::string(220, 'x')},
                                         index + 1});
                backend->putMessage(session.id, message);
            }
        }
        prepared = std::make_unique<GatedHistoryStore>(std::move(backend), gate);
    }
};

void sendUpwardWheel(MarkdownView& view) {
    const QPointF local(view.viewport()->rect().center());
    QWheelEvent wheel(local, view.viewport()->mapToGlobal(local.toPoint()), {}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view.viewport(), &wheel);
}

bool drainHistoryWorker(AgentController& controller) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    controller.readOnWorker(&controller, [](MaiAgent&) {}, [done] { done->store(true); });
    QElapsedTimer deadline;
    deadline.start();
    while (!done->load() && deadline.elapsed() < 5000) QTest::qWait(1);
    return done->load();
}


// Retained views are not necessarily the active timeline. Inspect the real
// ordered widgets by logical ID, independent of the private row-key encoding.
ConversationMessageView* row(MarkdownView& view, const QString& session, int index) {
    const QString id = messageId(session, index);
    for (auto* widget : view.orderedWidgets())
        if (auto* entry = dynamic_cast<ConversationMessageView*>(widget);
            entry && entry->logicalMessageId() == id) return entry;
    return nullptr;
}
}  // namespace

class CreatorAutomaticHistoryTest final : public QObject {
    Q_OBJECT
private slots:
    void blockedHistoryReadKeepsTheGuiResponsive_data();
    void blockedHistoryReadKeepsTheGuiResponsive();
    void upwardWheelLoadsOneOlderPageAndRetainsItsPixelAnchor();
    void heldCompletionCannotRestoreASupersededPage_data();
    void heldCompletionCannotRestoreASupersededPage();
    void modifiedWheelsAndNonUpwardThumbsDoNotFetchHistory();
};

void CreatorAutomaticHistoryTest::blockedHistoryReadKeepsTheGuiResponsive_data() {
    QTest::addColumn<bool>("warm");
    QTest::newRow("cold-open") << false;
    QTest::newRow("retained-warm-open") << true;
}

void CreatorAutomaticHistoryTest::blockedHistoryReadKeepsTheGuiResponsive() {
    QFETCH(bool, warm);
    OwnedHistory fixture;
    QVERIFY(fixture.directory.isValid());
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    ConversationSourceView panel;
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    if (warm) {
        bindMaiAgentConversation(panel, controller, "fixture", fixture.first.toStdString());
        QTRY_VERIFY(row(*view, fixture.first, 81));
        bindMaiAgentConversation(panel, controller, "fixture", fixture.second.toStdString());
        QTRY_VERIFY(row(*view, fixture.second, 81));
    }
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    int ticksDuringRead = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, this, [&] {
        if (fixture.gate->entered && !fixture.gate->released && ++ticksDuringRead >= 5)
            fixture.gate->release();
    });
    heartbeat.start();
    bindMaiAgentConversation(panel, controller, "fixture", fixture.first.toStdString());
    QTRY_VERIFY(fixture.gate->entered.load());
    QTRY_VERIFY(fixture.gate->released.load());
    QTRY_VERIFY(row(*view, fixture.first, 81));
    QVERIFY2(!fixture.gate->timedOut,
             "A held history read blocked GUI heartbeat "
             "until the watchdog released it");
    QVERIFY2(ticksDuringRead >= 5,
             "The real Creator GUI must process heartbeat "
             "events while its read is pending");
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QCOMPARE(fixture.gate->heldPageReads.load(), 1);
    auto* retry = panel.findChild<QPushButton*>("conversationLoadEarlier");
    QVERIFY(retry && !retry->isVisible());
}

void CreatorAutomaticHistoryTest::upwardWheelLoadsOneOlderPageAndRetainsItsPixelAnchor() {
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    ConversationSourceView panel;
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    bindMaiAgentConversation(panel, controller, "fixture", fixture.first.toStdString());
    QTRY_VERIFY(row(*view, fixture.first, 81));
    auto* bar = view->verticalScrollBar();
    bar->setValue(qMin(100, bar->maximum()));
    QTest::qWait(60);
    QVERIFY(!row(*view, fixture.first, 41));
    fixture.gate->arm(fixture.first, true);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    sendUpwardWheel(*view);
    QPointer<ConversationMessageView> original = row(*view, fixture.first, 81);
    QVERIFY(original);
    QTRY_VERIFY_WITH_TIMEOUT(fixture.gate->entered.load(), 1000);
    for (int index = 0; index < 4; ++index) sendUpwardWheel(*view);
    QTest::qWait(30);
    QCOMPARE(fixture.gate->heldPageReads.load(), 1);
    // Later real wheel events represent a newer reading position. Compare the
    // prepend against that position, rather than restoring the first gesture.
    // The former first row gains a divider above its body. Its outer frame
    // must move up by that inset to leave the text itself at the same pixel.
    const QPointer<MarkdownLabel> body = original->findChild<MarkdownLabel*>();
    QVERIFY(body && body->isVisible());
    QVERIFY(!original->property("showMessageDivider").toBool());
    const int expectedY = body->mapTo(view->viewport(), QPoint()).y();
    fixture.gate->release();
    QTRY_VERIFY(row(*view, fixture.first, 41));
    QTRY_VERIFY(original && original->isVisible() && original->property("showMessageDivider").toBool());
    QTRY_VERIFY(body && body->isVisible() && qAbs(body->mapTo(view->viewport(), QPoint()).y() - expectedY) <= 2);
    qInfo() << "owned wheel anchor text" << expectedY << body->mapTo(view->viewport(), QPoint()).y();
    QVERIFY(original && original->isVisible());
    QVERIFY(!fixture.gate->timedOut);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::heldCompletionCannotRestoreASupersededPage_data() {
    QTest::addColumn<QString>("action");
    QTest::newRow("switch") << QStringLiteral("switch");
    QTest::newRow("detach") << QStringLiteral("detach");
    QTest::newRow("destroy") << QStringLiteral("destroy");
}


void CreatorAutomaticHistoryTest::heldCompletionCannotRestoreASupersededPage() {
    QFETCH(QString, action);
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(), std::move(fixture.prepared), {});
    auto panel = std::make_unique<ConversationSourceView>();
    panel->resize(1000, 700);
    panel->show();
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    bindMaiAgentConversation(*panel, controller, "fixture", fixture.first.toStdString());
    QTRY_VERIFY(fixture.gate->entered.load());
    if (action == "switch")
        bindMaiAgentConversation(*panel, controller, "fixture", fixture.second.toStdString());
    else if (action == "detach")
        panel->detachSource();
    else
        panel.reset();
    fixture.gate->release();
    QVERIFY(drainHistoryWorker(controller));
    QVERIFY(!fixture.gate->timedOut);
    if (!panel) return;
    auto* view = panel->findChild<MarkdownView*>();
    QVERIFY(view);
    if (action == "switch") QTRY_VERIFY(row(*view, fixture.second, 120));
    else QVERIFY(view->orderedWidgets().isEmpty());
    QVERIFY(!row(*view, fixture.first, 120));
}

void CreatorAutomaticHistoryTest::modifiedWheelsAndNonUpwardThumbsDoNotFetchHistory() {
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    ConversationSourceView panel;
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    bindMaiAgentConversation(panel, controller, "fixture", fixture.first.toStdString());
    QTRY_VERIFY(row(*view, fixture.first, 81));
    fixture.gate->arm(fixture.first, true);
    fixture.gate->release();
    auto* bar = view->verticalScrollBar();
    bar->setValue(100);
    struct Control {
        Qt::KeyboardModifiers modifiers;
        QPoint pixels;
        QPoint angle;
    };
    const Control controls[] = {
        {Qt::ControlModifier, {}, {0, 120}},
        {Qt::ShiftModifier, {}, {0, 120}},
        {Qt::NoModifier, {}, {120, 20}},
        {Qt::NoModifier, {120, 20}, {0, 120}},
    };
    for (const auto& control : controls) {
        const QPointF point(view->viewport()->rect().center());
        QWheelEvent wheel(point, view->viewport()->mapToGlobal(point.toPoint()), control.pixels,
                          control.angle, Qt::NoButton, control.modifiers, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &wheel);
        QTest::qWait(30);
        QCOMPARE(fixture.gate->heldPageReads.load(), 0);
    }
    bar->setValue(50);
    bar->setSliderDown(true);
    bar->setSliderPosition(100);
    bar->setSliderDown(false);
    QTest::qWait(30);
    QCOMPARE(fixture.gate->heldPageReads.load(), 0);
    bar->setSliderDown(true);
    bar->setSliderDown(false);
    QTest::qWait(30);
    QCOMPARE(fixture.gate->heldPageReads.load(), 0);
    QVERIFY(bar->maximum() > 500);
    bar->setValue(500);
    bar->setSliderDown(true);
    bar->setSliderPosition(100);
    bar->setSliderDown(false);
    QTRY_COMPARE(fixture.gate->heldPageReads.load(), 1);
    QTRY_VERIFY(row(*view, fixture.first, 41));
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    UiPalette::apply(application);
    CreatorAutomaticHistoryTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "CreatorAutomaticHistoryTest.moc"
