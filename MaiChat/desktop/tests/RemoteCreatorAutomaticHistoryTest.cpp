// Owned remote Creator history regressions. Only the existing panel/handler APIs
// are exercised; all pages, transport delays and outbox paths belong to this test.
#include <QApplication>
#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QList>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QTimer>
#include <QWheelEvent>

#include <memory>
#include <utility>

#include "agent/RemoteAgentPanel.h"
#include "markdown/MarkdownView.h"
#include "ui/UiPalette.h"

namespace {

struct HistoryRequest {
    QJsonObject owner;
    QString before;
    int limit = 0;
    RemoteAgentPanel::Completion completion;
};

QJsonObject ownedRemote(const QString& id) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("device_slot"), QStringLiteral("owned_remote_history")},
            {QStringLiteral("login_session_id"), QStringLiteral("owned_history_login")},
            {QStringLiteral("online"), true}};
}

QString ownedMessageId(int index) {
    return QStringLiteral("owned-msg-%1").arg(index, 3, 10, QLatin1Char('0'));
}

QJsonObject ownedMessage(int index) {
    const QString id = ownedMessageId(index);
    return {{QStringLiteral("id"), id},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("created"), index + 1},
            {QStringLiteral("completed"), index + 1},
            {QStringLiteral("parts"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("id"), id + QStringLiteral("-text")},
                 {QStringLiteral("kind"), QStringLiteral("text")},
                 {QStringLiteral("text"),
                  QStringLiteral("Owned history %1\n\n").arg(index) +
                      QStringLiteral(
                          "A complete owned paragraph keeps the reading viewport measurable.\n\n")
                          .repeated(12)}}}}};
}

QJsonObject ownedPage(int first, int last) {
    QJsonArray messages;
    // Match the existing keyset contract: newest first, cursor in the final row.
    for (int index = last; index >= first; --index) messages.append(ownedMessage(index));
    return {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), messages}};
}

void recordHistory(RemoteAgentPanel& panel, QList<HistoryRequest>& requests) {
    panel.setHistoryHandler([&requests](const QJsonObject& owner, const QString& before, int limit,
                                        RemoteAgentPanel::Completion completion) {
        requests.append(HistoryRequest{owner, before, limit, std::move(completion)});
    });
}

void deliverPage(RemoteAgentPanel& panel, const HistoryRequest& request, int first, int last) {
    // Use the actual owner object passed to the embedding callback. A panel-local
    // request-generation marker can round-trip here without a wire protocol change.
    panel.receivePayload(request.owner, QStringLiteral("history_page"), ownedPage(first, last));
    if (request.completion) request.completion({});
}

void scrollUp(MarkdownView& view) {
    const QPointF position(view.viewport()->rect().center());
    QWheelEvent wheel(position, view.viewport()->mapToGlobal(position.toPoint()), {},
                      QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view.viewport(), &wheel);
}

}  // namespace

class RemoteCreatorAutomaticHistoryTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        UiPalette::apply(*qApp);
    }
    void historyHasNoLoadEarlierButton();
    void upwardWheelFetchesOnePageAndRetainsTheVisibleMessageOffset();
    void pendingReadKeepsInputResponsiveAndRejectsAnOldOwnerCompletion();
    void returningToTheSameOwnerRejectsItsSupersededPage();
    void destroyedPanelDropsItsPendingCompletion();
    void modifiedWheelsAndNonUpwardThumbsDoNotRequestHistory();
    void permissionFailureWithoutErrorOffersAReadableRetry();
};

void RemoteCreatorAutomaticHistoryTest::historyHasNoLoadEarlierButton() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(panel, requests);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(ownedRemote(QStringLiteral("ses_owned_no_history_button")));
    QCOMPARE(requests.size(), 1);
    const HistoryRequest initial = requests.first();
    deliverPage(panel, initial, 10, 17);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->contains(ownedMessageId(10)));
    for (auto* button : panel.findChildren<QPushButton*>()) {
        QVERIFY2(button->text() != QStringLiteral("查看更早消息") &&
                     button->text() != QStringLiteral("加载更早消息") &&
                     button->toolTip() != QStringLiteral("按页查看会话中更早的消息"),
                 "Remote Creator must page while reading upward without retaining a manual history "
                 "button");
    }
}

void RemoteCreatorAutomaticHistoryTest::
    upwardWheelFetchesOnePageAndRetainsTheVisibleMessageOffset() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(panel, requests);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(ownedRemote(QStringLiteral("ses_owned_scroll_history")));
    QCOMPARE(requests.size(), 1);
    const HistoryRequest initial = requests.first();
    QCOMPARE(initial.before, QString());
    QCOMPARE(initial.limit, 8);
    deliverPage(panel, initial, 10, 17);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->contains(ownedMessageId(10)));
    auto* bar = view->verticalScrollBar();
    QTRY_VERIFY(bar->maximum() > view->viewport()->height());
    bar->setValue(qMin(100, bar->maximum()));
    QTest::qWait(50);
    QCOMPARE(requests.size(), 1);  // Programmatic layout/positioning is not a reading gesture.

    scrollUp(*view);
    QTRY_COMPARE_WITH_TIMEOUT(requests.size(), 2, 1500);
    QCOMPARE(requests.last().before, ownedMessageId(10));
    QCOMPARE(requests.last().limit, 8);
    const QString anchor = ownedMessageId(10);
    QVERIFY(view->itemRect(anchor).bottom() > bar->value());
    QVERIFY(view->itemRect(anchor).top() < bar->value() + view->viewport()->height());
    for (int attempt = 0; attempt < 6; ++attempt) scrollUp(*view);
    QTest::qWait(50);
    QCOMPARE(requests.size(), 2);  // The first older page remains held at the transport boundary.
    const qreal expectedOffset = view->itemRect(anchor).top() - bar->value();
    const HistoryRequest older = requests.last();
    deliverPage(panel, older, 2, 9);
    QTRY_VERIFY(view->contains(ownedMessageId(2)));
    QTRY_VERIFY(qAbs(view->itemRect(anchor).top() - bar->value() - expectedOffset) <= 2.0);
    QVERIFY(!view->isAtBottom());
    for (int index = 2; index <= 17; ++index) QVERIFY(view->contains(ownedMessageId(index)));
    QCOMPARE(requests.size(), 2);
}

void RemoteCreatorAutomaticHistoryTest::
    pendingReadKeepsInputResponsiveAndRejectsAnOldOwnerCompletion() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(panel, requests);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QJsonObject first = ownedRemote(QStringLiteral("ses_owned_first"));
    const QJsonObject second = ownedRemote(QStringLiteral("ses_owned_second"));
    panel.openSession(first);
    QCOMPARE(requests.size(), 1);
    const HistoryRequest stale = requests.first();
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, &panel, [&ticks] { ++ticks; });
    heartbeat.start();
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && view);
    editor->setFocus();
    QTest::keyClicks(editor, QStringLiteral("owned draft while history waits"));
    QTRY_VERIFY_WITH_TIMEOUT(ticks >= 3, 1000);
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft while history waits"));

    panel.openSession(second);
    QCOMPARE(requests.size(), 2);
    const HistoryRequest current = requests.last();
    stale.completion(QStringLiteral("Owned stale history failure"));
    panel.receivePayload(stale.owner, QStringLiteral("history_page"), ownedPage(10, 17));
    QCoreApplication::processEvents();
    QCOMPARE(panel.session().value(QStringLiteral("id")).toString(),
             second.value(QStringLiteral("id")).toString());
    QVERIFY(!view->contains(ownedMessageId(10)));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("remoteAgentStatus"));
    QVERIFY(status);
    QVERIFY(!status->text().contains(QStringLiteral("Owned stale history failure")));
    scrollUp(*view);
    QTest::qWait(30);
    QCOMPARE(requests.size(), 2);  // An old error must not release the new owner's in-flight read.
    deliverPage(panel, current, 100, 100);
    QTRY_VERIFY(view->contains(ownedMessageId(100)));
    QVERIFY(!view->contains(ownedMessageId(10)));
}

void RemoteCreatorAutomaticHistoryTest::destroyedPanelDropsItsPendingCompletion() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    auto panel =
        std::make_unique<RemoteAgentPanel>(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(*panel, requests);
    panel->resize(1000, 720);
    panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(panel.get()));
    panel->openSession(ownedRemote(QStringLiteral("ses_owned_destroyed")));
    QCOMPARE(requests.size(), 1);
    const auto completion = requests.first().completion;
    QVERIFY(bool(completion));
    QPointer<RemoteAgentPanel> guard(panel.get());
    panel.reset();
    QVERIFY(guard.isNull());
    completion(QStringLiteral("Owned completion after panel destruction"));
    QCoreApplication::
        processEvents();  // The real panel callback must safely discard its dead recipient.
}

void RemoteCreatorAutomaticHistoryTest::returningToTheSameOwnerRejectsItsSupersededPage() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(panel, requests);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    const QJsonObject first = ownedRemote(QStringLiteral("ses_owned_aba_first"));
    const QJsonObject second = ownedRemote(QStringLiteral("ses_owned_aba_second"));
    panel.openSession(first);
    QCOMPARE(requests.size(), 1);
    const HistoryRequest superseded = requests.first();
    panel.openSession(second);
    QCOMPARE(requests.size(), 2);
    panel.openSession(first);
    QCOMPARE(requests.size(), 3);
    const HistoryRequest current = requests.last();
    auto* view = panel.findChild<MarkdownView*>();
    auto* status = panel.findChild<QLabel*>(QStringLiteral("remoteAgentStatus"));
    QVERIFY(view && status);

    // A->B->A has the same server owner key as the original request. Only its
    // local read identity distinguishes an old page from the current A read.
    // Return the captured handler owner rather than reconstructing an untagged
    // owner, so the real embedding path can preserve an opaque generation.
    superseded.completion(QStringLiteral("Owned superseded A read failed"));
    panel.receivePayload(superseded.owner, QStringLiteral("history_page"), ownedPage(10, 17));
    QCoreApplication::processEvents();
    QCOMPARE(panel.session().value(QStringLiteral("id")).toString(),
             first.value(QStringLiteral("id")).toString());
    QVERIFY(!status->text().contains(QStringLiteral("Owned superseded A read failed")));
    QVERIFY2(!view->contains(ownedMessageId(10)),
             "A superseded same-owner history page must not fill the new A view");
    scrollUp(*view);
    QTest::qWait(30);
    QCOMPARE(requests.size(),
             3);  // The superseded page cannot release the current single-flight read.

    deliverPage(panel, current, 100, 100);
    QTRY_VERIFY(view->contains(ownedMessageId(100)));
    QVERIFY(!view->contains(ownedMessageId(10)));
    QCOMPARE(requests.size(), 3);
}

void RemoteCreatorAutomaticHistoryTest::modifiedWheelsAndNonUpwardThumbsDoNotRequestHistory() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    recordHistory(panel, requests);
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(ownedRemote(QStringLiteral("ses_owned_shared_trigger")));
    QCOMPARE(requests.size(), 1);
    deliverPage(panel, requests.first(), 10, 17);
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QTRY_VERIFY(view->contains(ownedMessageId(10)));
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
        QCOMPARE(requests.size(), 1);
    }
    bar->setValue(50);
    bar->setSliderDown(true);
    bar->setSliderPosition(100);
    bar->setSliderDown(false);
    QTest::qWait(30);
    QCOMPARE(requests.size(), 1);
    bar->setSliderDown(true);
    bar->setSliderDown(false);
    QTest::qWait(30);
    QCOMPARE(requests.size(), 1);
    QVERIFY(bar->maximum() > 500);
    bar->setValue(500);
    bar->setSliderDown(true);
    bar->setSliderPosition(100);
    bar->setSliderDown(false);
    QTRY_COMPARE(requests.size(), 2);
    QCOMPARE(requests.last().before, ownedMessageId(10));
    QCOMPARE(requests.last().limit, 8);
    deliverPage(panel, requests.last(), 2, 9);
    QTRY_VERIFY(view->contains(ownedMessageId(2)));
}

void RemoteCreatorAutomaticHistoryTest::permissionFailureWithoutErrorOffersAReadableRetry() {
    QTemporaryDir spool;
    QList<HistoryRequest> requests;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("owned-permission.json")));
    recordHistory(panel, requests);
    QJsonObject command;
    QJsonObject commandOwner;
    int decisions = 0;
    panel.setCommandHandler(
        [&](const QJsonObject& owner, const QJsonObject& value, RemoteAgentPanel::Completion done) {
            if (value.value(QStringLiteral("action")) == QStringLiteral("permission")) {
                command = value;
                commandOwner = owner;
                ++decisions;
            }
            done({});
        });
    panel.resize(1000, 720);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.openSession(ownedRemote(QStringLiteral("ses_owned_permission_failure")));
    QCOMPARE(requests.size(), 1);
    auto payload = ownedPage(0, 0);
    payload.insert(
        QStringLiteral("permissions"),
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("per_owned_readable_failure")},
                               {QStringLiteral("tool"), QStringLiteral("owned_no_execution")},
                               {QStringLiteral("allowForSession"), false}}});
    panel.receivePayload(requests.first().owner, QStringLiteral("history_page"), payload);
    auto* approve = panel.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"));
    QVERIFY(approve && approve->isEnabled());
    QTest::mouseClick(approve, Qt::LeftButton);
    QCOMPARE(decisions, 1);
    QCOMPARE(command.value(QStringLiteral("id")).toString(),
             QStringLiteral("per_owned_readable_failure"));
    const QString request = command.value(QStringLiteral("requestId")).toString();
    QVERIFY(!request.isEmpty());
    panel.receivePayload(commandOwner, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), request},
                          {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), false}}}});
    bool readable = false;
    for (const auto* label : panel.findChildren<QLabel*>())
        readable |= label->text().contains(QStringLiteral("所属设备未接受此决定")) &&
                    !label->text().contains(QStringLiteral("???"));
    QVERIFY(readable);
    QTRY_VERIFY(
        panel.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) &&
        panel.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton"))->isEnabled());
    QCOMPARE(decisions, 1);  // Failure does not resend a decision or execute a tool.
}

QTEST_MAIN(RemoteCreatorAutomaticHistoryTest)
#include "RemoteCreatorAutomaticHistoryTest.moc"
