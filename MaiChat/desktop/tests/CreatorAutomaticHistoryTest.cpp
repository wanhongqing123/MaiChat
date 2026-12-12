// Purpose: exercise real Creator widgets against one owned authoritative store.
// Boundary: independent RED source; no model, account, network or product test
// hook.
#include <QApplication>
#include <QElapsedTimer>
#include <QDataStream>
#include <QFile>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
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
#include "agent/CreatorToolSourceDisplay.h"
#include "MaiSessionStore.h"
#include "agent/AgentChatPanel.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "ui/DesktopAudioPlayback.h"
#include "CreatorMessageRowTestHelpers.h"
#include "agent/AgentController.h"
#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLabel.h"
#include "ui/UiPalette.h"

namespace {

QString messageId(const QString& session, int index) {
    return QStringLiteral("msg_%1_%2").arg(session).arg(index, 4, 10, QLatin1Char('0'));
}

QString partId(const QString& session, int index) {
    return QStringLiteral("part_") + messageId(session, index);
}

void expandOwnedToolMember(RemoteIMToolCardWidget& card, const QString& part) {
    // The outer run lists members; only the selected real part reads fields.
    // Keep the canonical I/O/lease controls on that actual user interaction.
    AgentToolDetailRow* selected = nullptr;
    for (auto* widget : card.findChildren<QWidget*>())
        if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget);
            detail && detail->property("sourceToolPartId").toString() == part)
            selected = detail;
    QVERIFY(selected);
    auto* button = selected->findChild<QPushButton*>("remoteAgentToolDisclosure");
    QVERIFY(button);
    button->click();
}

struct ReadGate {
    std::thread::id guiThread = std::this_thread::get_id();
    std::mutex stateMutex;
    std::condition_variable changed;
    std::string session;
    bool olderOnly = false;
    bool metadataOnly = false;
    bool messageOnly = false;
    std::string message;
    std::atomic<bool> armed{false};
    std::atomic<bool> entered{false};
    std::atomic<bool> released{false};
    std::atomic<bool> timedOut{false};
    std::atomic<int> guiReads{0};
    std::atomic<int> heldPageReads{0};
    std::atomic<int> heldMessageReads{0};
    std::atomic<int> clearCalls{0};
    std::atomic<int> clearedRemaining{-1};
    std::string clearedOwner;
    // Test-owned forwarding instrumentation, not a product callback or store.
    std::function<void(const std::string&, const std::string&, std::size_t)> pageCaptured;

    void arm(const QString& selected, bool onlyOlder = false) {
        session = selected.toStdString();
        olderOnly = onlyOlder;
        metadataOnly = false;
        messageOnly = false;
        entered = false;
        released = false;
        timedOut = false;
        guiReads = 0;
        heldPageReads = 0;
        heldMessageReads = 0;
        armed = true;
    }

    void traceRead() {
        if (armed && std::this_thread::get_id() == guiThread) ++guiReads;
    }

    void holdPage(const std::string& selected, const std::string& before, std::size_t limit) {
        if (!armed || metadataOnly || messageOnly || selected != session || limit != 40 ||
            (olderOnly && before.empty()))
            return;
        ++heldPageReads;
        entered = true;
        awaitRelease();
    }

    void armMetadata(const QString& selected) {
        arm(selected);
        metadataOnly = true;
    }

    void armMessage(const QString& selected, const QString& id) {
        arm(selected);
        message = id.toStdString();
        messageOnly = true;
    }

    void holdMessage(const std::string& selected, const std::string& id) {
        if (!armed || !messageOnly || selected != session || id != message ||
            entered.exchange(true))
            return;
        ++heldMessageReads;
        awaitRelease();
    }

    void holdMetadata(const std::string& selected) {
        if (!armed || !metadataOnly || selected != session || entered.exchange(true)) return;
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
        gate_->holdMetadata(id);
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
        ++gate_->clearCalls;
        const bool cleared = backend_->clearMessages(id);
        if (cleared) {
            gate_->clearedRemaining = static_cast<int>(backend_->listMessages(id).size());
            std::lock_guard<std::mutex> observation(gate_->stateMutex);
            gate_->clearedOwner = id;
        }
        return cleared;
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
        if (gate_->pageCaptured) gate_->pageCaptured(id, before, limit);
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
        gate_->holdMessage(id, message);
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
    MaiSessionStore* authority = nullptr;
    std::unique_ptr<MaiSessionStore> prepared;

    explicit OwnedHistory(int count = 121) {
        auto backend = makeMaiMemoryStore();
        authority = backend.get();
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

QString documentText(MarkdownView& view) {
    return CreatorMessageRowTestHelpers::documentText(view);
}

bool waitForHistoryItem(MarkdownView& view, const QString& id, int timeout = 1500) {
    QElapsedTimer deadline;
    deadline.start();
    while (!view.contains(id) && deadline.elapsed() < timeout) QTest::qWait(1);
    return view.contains(id);
}

bool drainHistoryWorker(AgentController& controller) {
    auto done = std::make_shared<std::atomic<bool>>(false);
    controller.readOnWorker(&controller, [](MaiAgent&) {}, [done] { done->store(true); });
    QElapsedTimer deadline;
    deadline.start();
    while (!done->load() && deadline.elapsed() < 5000) QTest::qWait(1);
    return done->load();
}

// Controller shutdown already discards ordinary queued read completions. Their
// capture lifetime releases the currently held read at that precise boundary,
// without a sleep, private-state access or a production teardown hook.
struct ReleaseReadWhenDiscarded {
    std::shared_ptr<ReadGate> gate;
    ~ReleaseReadWhenDiscarded() {
        gate->release();
    }
};

}  // namespace

class CreatorAutomaticHistoryTest final : public QObject {
    Q_OBJECT

private slots:
    void historyHasNoManualLoadEarlierButton();
    void blockedHistoryReadKeepsTheGuiResponsive_data();
    void blockedHistoryReadKeepsTheGuiResponsive();
    void upwardWheelLoadsOneOlderPageAndRetainsItsPixelAnchor();
    void heldCompletionCannotRestoreASupersededPage_data();
    void heldCompletionCannotRestoreASupersededPage();
    void deferredProjectionUsesTheRevisedAuthoritativeOwner();
    void queuedLabelFromAnEarlierPageCannotOverrideTheNewSession();
    void unrelatedOwnerUpdatesCannotStarveTheSelectedHistory();
    void selectedOwnerRevisionReplacesAnInFlightPage();
    void acceptedClearSurvivesUiLifetimeChanges_data();
    void acceptedClearSurvivesUiLifetimeChanges();
    void acceptedClearDoesNotEraseLaterCommittedInput();
    void modifiedWheelsAndNonUpwardThumbsDoNotFetchHistory();
    void releasingHeldThumbResumesOnlyTheFetchedPage();
    void metadataReadCannotStrandAnAlreadyFetchedPage();
    void upwardIntentSurvivesAnAcceptedMetadataRead();
    void queuedOlderIntentCannotOutliveItsQualification_data();
    void queuedOlderIntentCannotOutliveItsQualification();
    void typedToolFieldsUseTheBackgroundCanonicalReader_data();
    void typedToolFieldsUseTheBackgroundCanonicalReader();
    void commandPreviewCannotRestoreAnOlderCanonicalRevision();
    void warmMetadataCompletionCannotPauseManuallyResumedAudio();
};

void CreatorAutomaticHistoryTest::historyHasNoManualLoadEarlierButton() {
    OwnedHistory fixture;
    QVERIFY(fixture.directory.isValid());
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    QVERIFY2(!panel.findChild<QPushButton*>(QStringLiteral("agentLoadEarlierButton")),
             "Creator history must be automatic; the manual load-earlier widget must "
             "be removed");
}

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
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    if (warm) {
        panel.openSession(fixture.first);
        QTRY_VERIFY(view->contains(partId(fixture.first, 81)));
        panel.openSession(fixture.second);
        QTRY_VERIFY(view->contains(partId(fixture.second, 81)));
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
    panel.openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    QTRY_VERIFY(fixture.gate->released.load());
    QTRY_VERIFY(view->contains(partId(fixture.first, 81)));
    QVERIFY2(!fixture.gate->timedOut,
             "A held history read blocked GUI heartbeat "
             "until the watchdog released it");
    QVERIFY2(ticksDuringRead >= 5,
             "The real Creator GUI must process heartbeat "
             "events while its read is pending");
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QCOMPARE(fixture.gate->heldPageReads.load(), 1);
}

void CreatorAutomaticHistoryTest::upwardWheelLoadsOneOlderPageAndRetainsItsPixelAnchor() {
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(fixture.first);
    QTRY_VERIFY(view->contains(partId(fixture.first, 81)));
    auto* bar = view->verticalScrollBar();
    bar->setValue(qMin(100, bar->maximum()));
    QTest::qWait(60);
    QVERIFY(!view->contains(partId(fixture.first, 41)));
    fixture.gate->arm(fixture.first, true);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    sendUpwardWheel(*view);
    const QString anchor = partId(fixture.first, 81);
    QPointer<ConversationMessageView> original =
        CreatorMessageRowTestHelpers::fragment(*view, anchor);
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
    const qreal expectedBottom = view->itemRect(anchor).bottom() - bar->value();
    fixture.gate->release();
    QTRY_VERIFY(view->contains(partId(fixture.first, 41)));
    QTRY_VERIFY(original && original->isVisible() && original->property("showMessageDivider").toBool());
    QTRY_VERIFY(body && body->isVisible() && qAbs(body->mapTo(view->viewport(), QPoint()).y() - expectedY) <= 2);
    QTRY_VERIFY(qAbs(view->itemRect(anchor).bottom() - bar->value() - expectedBottom) <= 2.0);
    qInfo() << "owned wheel anchor text" << expectedY << body->mapTo(view->viewport(), QPoint()).y();
    QVERIFY(original && original->isVisible());
    QVERIFY(!fixture.gate->timedOut);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::heldCompletionCannotRestoreASupersededPage_data() {
    QTest::addColumn<QString>("action");
    QTest::newRow("switch") << QStringLiteral("switch");
    QTest::newRow("clear") << QStringLiteral("clear");
    QTest::newRow("destroy") << QStringLiteral("destroy");
}

void CreatorAutomaticHistoryTest::heldCompletionCannotRestoreASupersededPage() {
    QFETCH(QString, action);
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    auto panel = std::make_unique<AgentChatPanel>(controller);
    panel->resize(1000, 700);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get()));
    auto* view = panel->findChild<MarkdownView*>();
    QVERIFY(view);
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel->openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    int staleReady = 0;
    connect(
        panel.get(), &AgentChatPanel::historyPageReady, this,
        [&](const QString& selected) {
            if (selected == fixture.first) ++staleReady;
        },
        Qt::DirectConnection);
    int ticksDuringRead = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, this, [&] {
        if (fixture.gate->entered && !fixture.gate->released && ++ticksDuringRead >= 5)
            fixture.gate->release();
    });
    heartbeat.start();
    if (action == QStringLiteral("switch")) {
        panel->openSession(fixture.second);
    } else if (action == QStringLiteral("clear")) {
        auto* clear = panel->findChild<QPushButton*>(QStringLiteral("agentClearConversation"));
        QVERIFY(clear);
        clear->click();
    } else {
        panel.reset();
    }
    QTRY_VERIFY(fixture.gate->released.load());
    if (panel) {
        if (action == QStringLiteral("switch")) {
            QTRY_VERIFY(view->contains(partId(fixture.second, 120)));
            QVERIFY(!documentText(*view).contains(fixture.first));
        } else {
            QTRY_VERIFY(view->isEmpty());
        }
    }
    QTest::qWait(50);
    // Clear can publish its own ready(empty-page) notification, so inspect its
    // document above; switched/destroyed old generations must never notify.
    if (action != QStringLiteral("clear")) QCOMPARE(staleReady, 0);
    QVERIFY2(!fixture.gate->timedOut,
             "Switch/clear/destruction waited for the history backend on the GUI");
    QVERIFY(ticksDuringRead >= 5);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::deferredProjectionUsesTheRevisedAuthoritativeOwner() {
    OwnedHistory fixture(40);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    MaiMessage revised;
    QVERIFY(fixture.authority->getMessage(fixture.first.toStdString(),
                                          messageId(fixture.first, 0).toStdString(), revised));
    std::get<MaiTextPart>(revised.parts.front().body).text =
        "Owned authoritative revision after page capture";
    fixture.authority->putMessage(fixture.first.toStdString(), revised);
    fixture.gate->release();
    QTRY_VERIFY(view->contains(partId(fixture.first, 0)));
    QTRY_VERIFY(documentText(*view).contains(
        QStringLiteral("Owned authoritative revision after page capture")));
    QVERIFY(!fixture.gate->timedOut);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::queuedLabelFromAnEarlierPageCannotOverrideTheNewSession() {
    OwnedHistory fixture(2);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    auto* low = panel.findChild<QPushButton*>(QStringLiteral("agentEffortOption-low"));
    auto* high = panel.findChild<QPushButton*>(QStringLiteral("agentEffortOption-high"));
    QVERIFY(view && low && high);
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    bool switched = false;
    bool drained = false;
    bool oldLabelReachedNewPage = false;
    connect(low, &QPushButton::toggled, this, [&](bool checked) {
        if (switched && checked) oldLabelReachedNewPage = true;
    });
    connect(
        &panel, &AgentChatPanel::historyPageReady, this,
        [&](const QString& selected) {
            if (selected == fixture.first && !switched) {
                // This ready timer precedes the already-popped deferred label timer.
                // Canceling the runtime queue alone cannot revoke that posted closure.
                switched = true;
                panel.openSession(fixture.second);
            } else if (selected == fixture.second) {
                // Queue behind this page's deferred callbacks, then behind all their
                // worker reads. This observes the real late label without fixed sleeps.
                QTimer::singleShot(0, &panel, [&] {
                    controller.readOnWorker(&panel, [](MaiAgent&) {}, [&] { drained = true; });
                });
            }
        },
        Qt::DirectConnection);
    panel.openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    panel.setReasoningEffortLabel(QStringLiteral("low"));
    fixture.gate->release();
    QTRY_VERIFY(drained);
    QVERIFY(switched);
    QVERIFY(!fixture.gate->timedOut);
    QVERIFY(view->contains(partId(fixture.second, 1)));
    QVERIFY(!view->contains(partId(fixture.first, 1)));
    QVERIFY2(!oldLabelReachedNewPage,
             "A posted old-page label intent reached the newly selected session");
    QVERIFY(high->isChecked());
}

void CreatorAutomaticHistoryTest::unrelatedOwnerUpdatesCannotStarveTheSelectedHistory() {
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    struct Pulses {
        std::atomic<bool> enabled{true};
        std::atomic<bool> failed{false};
        std::atomic<int> pages{0};
        std::atomic<int> commits{0};
    };
    auto pulses = std::make_shared<Pulses>();
    const auto stop = qScopeGuard([pulses] { pulses->enabled = false; });
    const std::string selected = fixture.first.toStdString();
    const std::string other = fixture.second.toStdString();
    const std::string otherMessage = messageId(fixture.second, 0).toStdString();
    auto* authority = fixture.authority;
    auto* agent = &controller.agent();
    fixture.gate->arm(fixture.first);
    fixture.gate->release();
    fixture.gate->pageCaptured = [pulses, selected, other, otherMessage, authority, agent](
                                     const std::string& owner, const std::string&,
                                     std::size_t limit) {
        if (owner != selected || limit != 40) return;
        ++pulses->pages;
        if (!pulses->enabled) return;
        MaiMessage changed;
        if (!authority->getMessage(other, otherMessage, changed)) {
            pulses->failed = true;
            return;
        }
        std::get<MaiTextPart>(changed.parts.front().body).text =
            "Owned unrelated committed update " + std::to_string(++pulses->commits);
        authority->putMessage(other, changed);
        if (authority->lastWriteError()) {
            pulses->failed = true;
            return;
        }
        MaiEvent committed;
        committed.type = MaiEventType::MessageUpdated;
        committed.sessionId = other;
        committed.messageId = otherMessage;
        // The same authoritative backend was changed before this notification.
        // This executes in the actual page-read worker, never a GUI timer.
        agent->eventBus().publish(committed);
    };
    panel.openSession(fixture.first);
    const bool projected = waitForHistoryItem(*view, partId(fixture.first, 120));
    pulses->enabled = false;
    QVERIFY(!pulses->failed);
    QVERIFY(pulses->commits.load() >= 1);
    QVERIFY2(projected,
             "Unrelated owner B updates invalidated every A read and starved its first projection");
    QCOMPARE(pulses->pages.load(), 1);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
}

void CreatorAutomaticHistoryTest::selectedOwnerRevisionReplacesAnInFlightPage() {
    OwnedHistory fixture(40);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    auto pages = std::make_shared<std::atomic<int>>(0);
    auto failed = std::make_shared<std::atomic<bool>>(false);
    const auto owner = fixture.first.toStdString();
    const auto latest = messageId(fixture.first, 39).toStdString();
    auto* authority = fixture.authority;
    auto* agent = &controller.agent();
    fixture.gate->arm(fixture.first);
    fixture.gate->release();
    fixture.gate->pageCaptured = [owner, latest, authority, agent, pages, failed](
                                     const std::string& selected, const std::string&,
                                     std::size_t limit) {
        if (selected != owner || limit != 40 || ++*pages != 1) return;
        MaiMessage changed;
        if (!authority->getMessage(owner, latest, changed)) {
            *failed = true;
            return;
        }
        std::get<MaiTextPart>(changed.parts.front().body).text =
            "Owned latest authoritative replacement before delivery";
        authority->putMessage(owner, changed);
        MaiEvent committed;
        committed.type = MaiEventType::MessageUpdated;
        committed.sessionId = owner;
        committed.messageId = latest;
        agent->eventBus().publish(committed);
    };
    panel.openSession(fixture.first);
    QTRY_VERIFY(documentText(*view).contains(
        QStringLiteral("Owned latest authoritative replacement before delivery")));
    QVERIFY(!failed->load());
    QCOMPARE(pages->load(), 2);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
}

void CreatorAutomaticHistoryTest::acceptedClearSurvivesUiLifetimeChanges_data() {
    QTest::addColumn<QString>("action");
    QTest::newRow("switch-owner") << QStringLiteral("switch");
    QTest::newRow("destroy-panel") << QStringLiteral("destroy-panel");
    QTest::newRow("shutdown-controller") << QStringLiteral("shutdown-controller");
}

void CreatorAutomaticHistoryTest::acceptedClearSurvivesUiLifetimeChanges() {
    QFETCH(QString, action);
    OwnedHistory fixture(40);
    auto controller = std::make_unique<AgentController>(AgentController::ModelConfig{}, QString(),
                                                        std::move(fixture.prepared),
                                                        AgentController::ToolRegistrar{});
    auto panel = std::make_unique<AgentChatPanel>(*controller);
    panel->resize(1000, 700);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get()));
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel->openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    auto* clear = panel->findChild<QPushButton*>(QStringLiteral("agentClearConversation"));
    QVERIFY(clear && clear->isEnabled());
    clear->click();
    if (action == QStringLiteral("switch")) {
        panel->openSession(fixture.second);
    } else {
        panel.reset();
    }
    if (action == QStringLiteral("shutdown-controller")) {
        auto marker = std::make_shared<ReleaseReadWhenDiscarded>();
        marker->gate = fixture.gate;
        controller->readOnWorker(controller.get(), [](MaiAgent&) {}, [marker] {});
        marker.reset();
        // Discarding that queued ordinary read releases the blocked worker.
        // An accepted mutation must remain queued and finish before Agent reset.
        controller.reset();
    } else {
        fixture.gate->release();
        QVERIFY(drainHistoryWorker(*controller));
        QVERIFY2(fixture.authority->listMessages(fixture.first.toStdString()).empty(),
                 "The accepted clear was canceled together with its GUI read generation");
        QCOMPARE(fixture.authority->listMessages(fixture.second.toStdString()).size(),
                 std::size_t(40));
    }
    QCOMPARE(fixture.gate->clearCalls.load(), 1);
    QCOMPARE(fixture.gate->clearedRemaining.load(), 0);
    {
        std::lock_guard<std::mutex> lock(fixture.gate->stateMutex);
        QCOMPARE(fixture.gate->clearedOwner, fixture.first.toStdString());
    }
    QVERIFY(!fixture.gate->timedOut);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::acceptedClearDoesNotEraseLaterCommittedInput() {
    OwnedHistory fixture(40);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    fixture.gate->arm(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    auto* clear = panel.findChild<QPushButton*>(QStringLiteral("agentClearConversation"));
    QVERIFY(clear && clear->isEnabled());
    clear->click();
    MaiMessage later;
    later.id = "msg_zz_owned_later_user";
    later.role = MaiRole::User;
    later.created = later.completed = 1000;
    later.parts.push_back(
        {"part_owned_later_user", MaiTextPart{"Owned later input must survive"}, 1000});
    // Simulate a different already-authorized writer, using the same backend.
    // The input is committed and notified while the old read still owns worker.
    std::thread writer([&] {
        fixture.authority->putMessage(fixture.first.toStdString(), later);
        MaiEvent committed;
        committed.type = MaiEventType::MessageUpdated;
        committed.sessionId = fixture.first.toStdString();
        committed.messageId = later.id;
        controller.agent().eventBus().publish(committed);
    });
    writer.join();
    fixture.gate->release();
    QVERIFY(drainHistoryWorker(controller));
    MaiMessage preserved;
    QVERIFY2(fixture.authority->getMessage(fixture.first.toStdString(), later.id, preserved),
             "An older queued clear erased content committed after the clear was accepted");
    QCOMPARE(fixture.gate->clearCalls.load(), 0);
    QTRY_VERIFY(documentText(*view).contains(QStringLiteral("清空")));
    QVERIFY(!fixture.gate->timedOut);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::modifiedWheelsAndNonUpwardThumbsDoNotFetchHistory() {
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(fixture.first);
    QTRY_VERIFY(view->contains(partId(fixture.first, 81)));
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
    QTRY_VERIFY(view->contains(partId(fixture.first, 41)));
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::releasingHeldThumbResumesOnlyTheFetchedPage() {
    OwnedHistory fixture(80);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    panel.openSession(fixture.first);
    QVERIFY(waitForHistoryItem(*view, partId(fixture.first, 79)));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 6);
    fixture.gate->arm(fixture.first, true);
    fixture.gate->release();
    auto* bar = view->verticalScrollBar();
    bar->setSliderDown(true);
    QTest::qWait(50);
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 6);
    bar->setSliderDown(false);  // No movement resumes projection, never a new page.
    QTRY_COMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 40);
    QCOMPARE(fixture.gate->heldPageReads.load(), 0);
    QVERIFY(!view->contains(partId(fixture.first, 39)));
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::metadataReadCannotStrandAnAlreadyFetchedPage() {
    const QByteArray previousProfile = qgetenv("MAICHAT_SESSION_SWITCH_PROFILE");
    qputenv("MAICHAT_SESSION_SWITCH_PROFILE", "1");
    const auto restoreProfile = qScopeGuard([previousProfile] {
        if (previousProfile.isNull())
            qunsetenv("MAICHAT_SESSION_SWITCH_PROFILE");
        else
            qputenv("MAICHAT_SESSION_SWITCH_PROFILE", previousProfile);
    });
    OwnedHistory fixture(80);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, SIGNAL(historyPageReady(QString)));
    panel.openSession(fixture.first);
    QVERIFY(waitForHistoryItem(*view, partId(fixture.first, 79)));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 6);
    fixture.gate->armMetadata(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.refreshModelConfiguration();
    QTRY_VERIFY(fixture.gate->entered.load());
    qInfo("controlled_history_metadata entered=1 projected_owners=6");
    QCOMPARE(ready.size(), 0);
    bool released = false;
    // Deliberately keep real read0 active across the existing30ms first-fill
    // opportunity. A Qt release timer is the controlled workload, not an idle
    // sleep or another UI gesture that could accidentally restart projection.
    QTimer::singleShot(60, &panel, [&] {
        qInfo("controlled_history_metadata release=1");
        fixture.gate->release();
        released = true;
    });
    QTRY_VERIFY(released);
    QVERIFY(!fixture.gate->timedOut);
    QTRY_VERIFY(!ready.isEmpty());
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 40);
    QVERIFY(!view->contains(partId(fixture.first, 39)));
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::upwardIntentSurvivesAnAcceptedMetadataRead() {
    const QByteArray previousProfile = qgetenv("MAICHAT_SESSION_SWITCH_PROFILE");
    qputenv("MAICHAT_SESSION_SWITCH_PROFILE", "1");
    const auto restoreProfile = qScopeGuard([previousProfile] {
        if (previousProfile.isNull())
            qunsetenv("MAICHAT_SESSION_SWITCH_PROFILE");
        else
            qputenv("MAICHAT_SESSION_SWITCH_PROFILE", previousProfile);
    });
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, SIGNAL(historyPageReady(QString)));
    panel.openSession(fixture.first);
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(view->contains(partId(fixture.first, 81)));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 40);
    auto olderQueries = std::make_shared<std::atomic<int>>(0);
    const auto owner = fixture.first.toStdString();
    fixture.gate->pageCaptured = [owner, olderQueries](const std::string& selected,
                                                       const std::string& before,
                                                       std::size_t limit) {
        if (selected == owner && !before.empty() && limit == 40) ++*olderQueries;
    };
    view->verticalScrollBar()->setValue(100);
    fixture.gate->armMetadata(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.refreshModelConfiguration();
    QTRY_VERIFY(fixture.gate->entered.load());
    ready.clear();
    qInfo("controlled_history_up metadata_entered=1 owners=40");
    sendUpwardWheel(*view);
    bool inputDelivered = false;
    // Qt's zero-singleShot uses queued invocation. This sentinel is posted
    // after the trigger's queued availability check, while read0 stays held.
    QTimer::singleShot(0, &panel, [&] { inputDelivered = true; });
    QTRY_VERIFY(inputDelivered);
    QCOMPARE(olderQueries->load(), 0);
    QCOMPARE(ready.count(), 0);
    qInfo("controlled_history_up release_metadata=1");
    fixture.gate->release();
    // No second wheel, click or idle-precondition workaround follows release.
    QTRY_COMPARE(ready.count(), 1);
    QCOMPARE(olderQueries->load(), 1);
    QVERIFY(view->contains(partId(fixture.first, 41)));
    QVERIFY(!view->contains(partId(fixture.first, 40)));
    QCOMPARE(CreatorMessageRowTestHelpers::ownerIds(*view).size(), 80);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
}

void CreatorAutomaticHistoryTest::queuedOlderIntentCannotOutliveItsQualification_data() {
    QTest::addColumn<bool>("switchOwner");
    QTest::newRow("owner-reset") << true;
    QTest::newRow("downward-cancel") << false;
}

void CreatorAutomaticHistoryTest::queuedOlderIntentCannotOutliveItsQualification() {
    QFETCH(bool, switchOwner);
    OwnedHistory fixture;
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 700);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, SIGNAL(historyPageReady(QString)));
    panel.openSession(fixture.first);
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(view->contains(partId(fixture.first, 81)));
    auto olderQueries = std::make_shared<std::atomic<int>>(0);
    const auto owner = fixture.first.toStdString();
    fixture.gate->pageCaptured = [owner, olderQueries](const std::string& selected,
                                                       const std::string& before,
                                                       std::size_t limit) {
        if (selected == owner && !before.empty() && limit == 40) ++*olderQueries;
    };
    view->verticalScrollBar()->setValue(100);
    fixture.gate->armMetadata(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.refreshModelConfiguration();
    QTRY_VERIFY(fixture.gate->entered.load());
    sendUpwardWheel(*view);
    bool intentDelivered = false;
    QTimer::singleShot(0, &panel, [&] { intentDelivered = true; });
    QTRY_VERIFY(intentDelivered);
    if (switchOwner) {
        panel.openSession(fixture.second);
    } else {
        const QPointF point(view->viewport()->rect().center());
        QWheelEvent down(point, view->viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, -120),
                         Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view->viewport(), &down);
    }
    bool cancellationDelivered = false;
    QTimer::singleShot(0, &panel, [&] { cancellationDelivered = true; });
    QTRY_VERIFY(cancellationDelivered);
    fixture.gate->release();
    if (switchOwner) QTRY_VERIFY(view->contains(partId(fixture.second, 81)));
    QVERIFY(drainHistoryWorker(controller));
    // A deferred dispatcher can be posted by the completed metadata callback.
    // Drain that GUI turn and its worker work before asserting no old A I/O.
    bool dispatcherDelivered = false;
    QTimer::singleShot(0, &panel, [&] { dispatcherDelivered = true; });
    QTRY_VERIFY(dispatcherDelivered);
    QVERIFY(drainHistoryWorker(controller));
    QCOMPARE(olderQueries->load(), 0);
    QVERIFY(!view->contains(partId(fixture.first, 41)));
    QCOMPARE(panel.sessionId(), switchOwner ? fixture.second : fixture.first);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
}

void CreatorAutomaticHistoryTest::typedToolFieldsUseTheBackgroundCanonicalReader_data() {
    QTest::addColumn<QString>("action");
    QTest::newRow("read-more") << QStringLiteral("read-more");
    QTest::newRow("owner-switch") << QStringLiteral("switch");
    QTest::newRow("destroy") << QStringLiteral("destroy");
}

void CreatorAutomaticHistoryTest::typedToolFieldsUseTheBackgroundCanonicalReader() {
    QFETCH(QString, action);
    OwnedHistory fixture;
    const QString ownerMessage = messageId(fixture.first, 120);
    const QString toolPart = QStringLiteral("prt_owned_canonical_field");
    const std::string output = "OWNED_TOOL_FIELD\n" + std::string(9000, 'x');
    MaiMessage message;
    QVERIFY(fixture.authority->getMessage(fixture.first.toStdString(), ownerMessage.toStdString(),
                                          message));
    MaiToolPart tool;
    tool.tool = "exec_command";
    tool.callId = "owned_no_execution_call";
    tool.state = MaiToolState::Completed;
    tool.input = R"({"cmd":"owned fixture only","workdir":"owned_source_directory"})";
    tool.output = output;
    message.parts.push_back({toolPart.toStdString(), std::move(tool), message.created});
    fixture.authority->putMessage(fixture.first.toStdString(), message);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    auto panel = std::make_unique<AgentChatPanel>(controller);
    panel->resize(1000, 720);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get()));
    auto* view = panel->findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(panel.get(), &AgentChatPanel::historyPageReady);
    panel->openSession(fixture.first);
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(drainHistoryWorker(controller));
    auto* row = CreatorMessageRowTestHelpers::fragment(*view, toolPart);
    QVERIFY2(row, "The actual owned Core tool part must mount the concrete common message entity");
    auto* card = row->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    const auto oldLease = row->actionLease();
    fixture.gate->armMessage(fixture.first, ownerMessage);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    QTest::mouseClick(card->disclosureButton(), Qt::LeftButton);
    expandOwnedToolMember(*card, toolPart);
    QTRY_VERIFY(fixture.gate->entered.load());
    if (action == QStringLiteral("switch"))
        panel->openSession(fixture.second);
    else if (action == QStringLiteral("destroy"))
        panel.reset();
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, this, [&] {
        if (fixture.gate->entered && !fixture.gate->released && ++ticks >= 5)
            fixture.gate->release();
    });
    heartbeat.start();
    QTRY_VERIFY(fixture.gate->released.load());
    QVERIFY2(!fixture.gate->timedOut,
             "Canonical tool field I/O blocked GUI heartbeat until its watchdog");
    QVERIFY(ticks >= 5);
    QCOMPARE(fixture.gate->heldMessageReads.load(), 1);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(drainHistoryWorker(controller));
    if (action != QStringLiteral("read-more")) {
        QVERIFY(!oldLease());
        if (panel) {
            QTRY_VERIFY(view->contains(partId(fixture.second, 120)));
            QVERIFY(!CreatorMessageRowTestHelpers::fragment(*view, toolPart));
        }
        return;
    }
    const auto outputText = [row]() -> QLabel* {
        for (auto* label : row->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (label->property("detailField") == QStringLiteral("output")) return label;
        return nullptr;
    };
    QTRY_VERIFY(outputText() &&
                outputText()->text().startsWith(QStringLiteral("OWNED_TOOL_FIELD")));
    QCOMPARE(outputText()->text(), QString::fromUtf8(output.data(), 4096));
    QPushButton* more = nullptr;
    for (auto* button : row->findChildren<QPushButton*>(QStringLiteral("remoteAgentToolFieldMore")))
        if (button->property("detailField") == QStringLiteral("output")) more = button;
    QVERIFY(more && more->isVisible());
    QTest::mouseClick(more, Qt::LeftButton);
    QTRY_COMPARE(outputText()->text().size(), 8192);
    QTest::mouseClick(more, Qt::LeftButton);
    QTRY_COMPARE(outputText()->text(), QString::fromUtf8(output.data(), qsizetype(output.size())));
    QVERIFY(!more->isVisible());
    QCOMPARE(CreatorMessageRowTestHelpers::fragment(*view, toolPart), row);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
}

void CreatorAutomaticHistoryTest::commandPreviewCannotRestoreAnOlderCanonicalRevision() {
    OwnedHistory fixture(1);
    const auto message = messageId(fixture.first, 0);
    const QString part = QStringLiteral("prt_owned_command_preview_revision");
    MaiMessage source;
    QVERIFY(
        fixture.authority->getMessage(fixture.first.toStdString(), message.toStdString(), source));
    MaiToolPart tool;
    tool.tool = "exec_command";
    tool.callId = "owned_preview_no_execution";
    tool.state = MaiToolState::Completed;
    tool.output = R"({"chunk_id":"owned_old","output":"OLD_OWNED_STDOUT\n"})";
    source.parts.push_back({part.toStdString(), std::move(tool), 1});
    fixture.authority->putMessage(fixture.first.toStdString(), source);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(fixture.first);
    QTRY_COMPARE(ready.count(), 1);
    QVERIFY(drainHistoryWorker(controller));
    auto* row = CreatorMessageRowTestHelpers::fragment(*view, part);
    QVERIFY(row);
    auto* card = row->findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card);
    fixture.gate->armMessage(fixture.first, message);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    card->disclosureButton()->click();
    expandOwnedToolMember(*card, part);
    QTRY_VERIFY(fixture.gate->entered.load());
    auto& changed = std::get<MaiToolPart>(source.parts.back().body);
    changed.output = R"({"chunk_id":"owned_new","output":"NEW_OWNED_STDOUT\n"})";
    fixture.authority->putMessage(fixture.first.toStdString(), source);
    MaiEvent committed;
    committed.id = "evt_owned_command_preview_revision";
    committed.type = MaiEventType::MessagePartUpdated;
    committed.sessionId = fixture.first.toStdString();
    committed.messageId = message.toStdString();
    committed.partId = part.toStdString();
    controller.agent().eventBus().publish(committed);
    fixture.gate->release();
    QVERIFY(drainHistoryWorker(controller));
    QVERIFY(drainHistoryWorker(controller));
    const auto output = [row]() -> QLabel* {
        for (auto* field : row->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (field->property("detailField") == QStringLiteral("output")) return field;
        return nullptr;
    };
    QVERIFY(output());
    QVERIFY(!output()->text().contains(QStringLiteral("OLD_OWNED_STDOUT")));
    QPushButton* load = nullptr;
    for (auto* button : row->findChildren<QPushButton*>(QStringLiteral("remoteAgentToolFieldMore")))
        if (button->property("detailField") == QStringLiteral("output")) load = button;
    QVERIFY(load);
    load->click();
    QTRY_VERIFY(output()->text().contains(QStringLiteral("NEW_OWNED_STDOUT")));
    QVERIFY(!output()->text().contains(QStringLiteral("OLD_OWNED_STDOUT")));
    QVERIFY(!output()->text().contains(QStringLiteral("\\n")));
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
}

void CreatorAutomaticHistoryTest::warmMetadataCompletionCannotPauseManuallyResumedAudio() {
    OwnedHistory fixture(1);
    const auto path = fixture.directory.filePath(QStringLiteral("owned-warm-resume.wav"));
    {
        QFile wave(path);
        QVERIFY(wave.open(QIODevice::WriteOnly));
        QDataStream out(&wave);
        out.setByteOrder(QDataStream::LittleEndian);
        constexpr quint32 dataBytes = 16000 * 5 * 2;
        QVERIFY(out.writeRawData("RIFF", 4) == 4);
        out << quint32(36 + dataBytes);
        QVERIFY(out.writeRawData("WAVEfmt ", 8) == 8);
        out << quint32(16) << quint16(1) << quint16(1) << quint32(16000) << quint32(32000)
            << quint16(2) << quint16(16);
        QVERIFY(out.writeRawData("data", 4) == 4);
        out << dataBytes;
        const QByteArray silence(dataBytes, char(0));
        QCOMPARE(out.writeRawData(silence.constData(), silence.size()), silence.size());
        QCOMPARE(out.status(), QDataStream::Ok);
    }
    const auto message = messageId(fixture.first, 0);
    const QString part = QStringLiteral("prt_owned_warm_resume_audio");
    MaiMessage source;
    QVERIFY(
        fixture.authority->getMessage(fixture.first.toStdString(), message.toStdString(), source));
    MaiToolPart receipt;
    receipt.tool = "agent_send_media";
    receipt.callId = "owned_warm_resume_no_execution";
    receipt.state = MaiToolState::Completed;
    receipt.output =
        R"({"delivery":"current_ai_session","type":"audio","path":"owned-warm-resume.wav","mime_type":"audio/wav"})";
    source.parts.push_back({part.toStdString(), std::move(receipt), 1});
    fixture.authority->putMessage(fixture.first.toStdString(), source);
    AgentController controller(AgentController::ModelConfig{}, QString(),
                               std::move(fixture.prepared), {});
    AgentChatPanel panel(controller);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QSignalSpy ready(&panel, &AgentChatPanel::historyPageReady);
    panel.openSession(fixture.first);
    QTRY_COMPARE(ready.count(), 1);
    auto* row =
        CreatorMessageRowTestHelpers::fragment(*view, part + QStringLiteral("-agent-media"));
    QVERIFY(row);
    const QPointer<ConversationMessageView> original(row);
    auto* play = row->findChild<QPushButton*>(QStringLiteral("messageVoiceButton"));
    auto* audio = row->findChild<DesktopAudioPlayback*>();
    QVERIFY(play && audio);
    QTRY_COMPARE_WITH_TIMEOUT(audio->durationUs(), qint64(5000000), 3000);
    play->click();
    QTRY_VERIFY_WITH_TIMEOUT(
        audio->state() == DesktopAudioPlayback::State::Playing && audio->positionUs() > 100000,
        3000);
    const auto oldOwnerLease = row->actionLease();
    panel.openSession(fixture.second);
    QTRY_COMPARE(audio->state(), DesktopAudioPlayback::State::Paused);
    QTRY_COMPARE(ready.count(), 2);
    QVERIFY(!oldOwnerLease());
    const auto pausedAt = audio->positionUs();
    fixture.gate->armMetadata(fixture.first);
    const auto release = qScopeGuard([&] { fixture.gate->release(); });
    panel.openSession(fixture.first);
    QTRY_VERIFY(fixture.gate->entered.load());
    QCOMPARE(CreatorMessageRowTestHelpers::fragment(*view, part + QStringLiteral("-agent-media")),
             row);
    QCOMPARE(audio->state(), DesktopAudioPlayback::State::Paused);
    const auto activationLease = row->actionLease();
    QVERIFY(activationLease());
    play->click();
    QTRY_VERIFY_WITH_TIMEOUT(audio->state() == DesktopAudioPlayback::State::Playing &&
                                 audio->positionUs() > pausedAt + 50000,
                             1000);
    QVERIFY(!fixture.gate->released);
    QVERIFY(!fixture.gate->timedOut);
    const auto beforeWarmCompletion = audio->positionUs();
    fixture.gate->release();
    QTRY_COMPARE(ready.count(), 3);
    QVERIFY(original);
    QVERIFY(activationLease());  // Same-owner reconciliation is not another binding.
    QVERIFY(!oldOwnerLease());   // The old A->B->A lease stays permanently expired.
    QTRY_VERIFY_WITH_TIMEOUT(audio->state() == DesktopAudioPlayback::State::Playing &&
                                 audio->positionUs() > beforeWarmCompletion + 50000,
                             1000);
    QCOMPARE(fixture.gate->guiReads.load(), 0);
    QVERIFY(!fixture.gate->timedOut);
    audio->stop();
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    UiPalette::apply(application);
    CreatorAutomaticHistoryTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "CreatorAutomaticHistoryTest.moc"
