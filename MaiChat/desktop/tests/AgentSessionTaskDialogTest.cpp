#include "agent/AgentSessionTaskDialog.h"

#include <QDateTime>
#include <QDateTimeEdit>
#include <QCalendarWidget>
#include <QWindow>
#include <QDir>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QComboBox>
#include <QTextEdit>
#include <QtTest>

namespace {
QJsonObject metadata(qint64 revision = 1) {
    return {{QStringLiteral("task_id"), QStringLiteral("owned-task")},
            {QStringLiteral("title"), QStringLiteral("Owned task")},
            {QStringLiteral("status"), QStringLiteral("scheduled")},
            {QStringLiteral("revision"), revision},
            {QStringLiteral("execute_at_utc_ms"), QDateTime::currentMSecsSinceEpoch() + 300000},
            {QStringLiteral("repeat_interval_seconds"), 90}};
}

bool openTaskDetails(QWidget& view) {
    auto* list = view.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    if (!list || !list->currentItem()) return false;
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      list->visualItemRect(list->currentItem()).center());
    return true;
}

QJsonObject listed(const QJsonArray& tasks = {}) {
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("tasks"), tasks},
            {QStringLiteral("next_offset"), tasks.size()},
            {QStringLiteral("has_more"), false}};
}
bool captureTaskFixture(QWidget& widget, const QString& name) {
    const auto directory = qEnvironmentVariable("MAICHAT_AGENT_EVIDENCE_DIR");
    if (directory.isEmpty()) return true;
    if (!QDir().mkpath(directory)) return false;
    QCoreApplication::processEvents();
    return widget.grab().save(QDir(directory).filePath(name + QStringLiteral(".png")));
}
}  // namespace

class AgentSessionTaskDialogTest : public QObject {
    Q_OBJECT
private slots:
    void noFetchUntilVisible();
    void originalUtf8IsReassembledBeforeEditing();
    void revisionChangeNeverEnablesPartialEditing();
    void failedSavePreservesDraftAndRetryIdentity();
    void lateCallbackCannotTouchDestroyedDialog();
    void titleOnlyEditKeepsOriginalInstructionBytes();
    void intervalOnlyEditKeepsLongExistingTitle();
    void clickingTaskOpensDetailsAndCancellationRequiresConfirmation();
    void listDismissesOutsideButEditorAndCalendarKeepDraft();
    void enterOpensSelectedTaskWithoutTriggeringDialogDefault();
};

void AgentSessionTaskDialogTest::enterOpensSelectedTaskWithoutTriggeringDialogDefault() {
    const auto task = metadata();
    int mutations = 0;
    const QByteArray instruction("Owned keyboard task");
    AgentSessionTaskDialog dialog(QStringLiteral("Owned session"),
        [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            const auto action = request.value(QStringLiteral("action")).toString();
            if (action == QStringLiteral("session_task_list")) done(listed({task}));
            else if (action == QStringLiteral("session_task_get"))
                done({{QStringLiteral("ok"), true}, {QStringLiteral("task"), task},
                      {QStringLiteral("instruction_base64"), QString::fromLatin1(instruction.toBase64())},
                      {QStringLiteral("instruction_total_bytes"), instruction.size()},
                      {QStringLiteral("complete"), true}, {QStringLiteral("next_offset_bytes"), 0}});
            else {
                ++mutations;
                done({{QStringLiteral("ok"), true}});
            }
        });
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    list->setCurrentRow(0);
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Return);
    auto* title = dialog.findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"));
    QTRY_VERIFY(title->isVisible());
    QCOMPARE(title->text(), task.value(QStringLiteral("title")).toString());
    QCOMPARE(mutations, 0);
}

void AgentSessionTaskDialogTest::clickingTaskOpensDetailsAndCancellationRequiresConfirmation() {
    QJsonObject task = metadata();
    int cancellations = 0;
    const QByteArray source("Owned task instruction");
    AgentSessionTaskDialog dialog(QStringLiteral("Owned session"),
        [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            const auto action = request.value(QStringLiteral("action")).toString();
            if (action == QStringLiteral("session_task_list")) done(listed({task}));
            else if (action == QStringLiteral("session_task_get"))
                done({{QStringLiteral("ok"), true}, {QStringLiteral("task"), task},
                      {QStringLiteral("instruction_base64"), QString::fromLatin1(source.toBase64())},
                      {QStringLiteral("instruction_total_bytes"), source.size()},
                      {QStringLiteral("next_offset_bytes"), 0}, {QStringLiteral("complete"), true}});
            else if (action == QStringLiteral("session_task_cancel")) {
                ++cancellations;
                QCOMPARE(request.value(QStringLiteral("task_id")).toString(), QStringLiteral("owned-task"));
                task.insert(QStringLiteral("status"), QStringLiteral("canceled"));
                done({{QStringLiteral("ok"), true}});
            }
        });
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, list->visualItemRect(list->item(0)).center());
    auto* instruction = dialog.findChild<QTextEdit*>(QStringLiteral("agentScheduledTaskInstruction"));
    QTRY_VERIFY(instruction->isVisible());
    auto* cancel = dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskCancel"));
    QVERIFY(cancel && cancel->isVisible() && cancel->isEnabled());
    cancel->click();
    QCOMPARE(cancellations, 0);
    auto* keep = dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskKeep"));
    auto* confirm = dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskConfirmCancel"));
    QVERIFY(keep && keep->isVisible() && confirm && confirm->isVisible());
    keep->click();
    QCOMPARE(cancellations, 0);
    QVERIFY(!confirm->isVisible());
    cancel->click();
    confirm->click();
    QTRY_COMPARE(cancellations, 1);
    QTRY_VERIFY(list->isVisible());
    QVERIFY(captureTaskFixture(dialog, QStringLiteral("task-compact-canceled")));
}

void AgentSessionTaskDialogTest::listDismissesOutsideButEditorAndCalendarKeepDraft() {
    QWidget owner;
    owner.resize(320, 250);
    owner.show();
    QVERIFY(QTest::qWaitForWindowExposed(&owner));
    AgentSessionTaskDialog dialog(QStringLiteral("Owned session"),
        [](const QJsonObject&, AgentSessionTaskDialog::Completion done) { done(listed()); }, &owner);
    dialog.show();
    dialog.move(owner.geometry().topRight() + QPoint(30, 0));
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QTRY_VERIFY(dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew"))->isEnabled());
    QTest::mouseClick(owner.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
    QTRY_VERIFY(!dialog.isVisible());
    dialog.show();
    dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew"))->click();
    auto* title = dialog.findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"));
    title->setText(QStringLiteral("Keep this editor draft"));
    auto* due = dialog.findChild<QDateTimeEdit*>(QStringLiteral("agentScheduledTaskTime"));
    QTest::mouseClick(due, Qt::LeftButton, Qt::NoModifier, QPoint(due->width() - 8, due->height() / 2));
    QTRY_VERIFY(QApplication::activePopupWidget());
    QVERIFY(dialog.isVisible());
    QTest::keyClick(QApplication::activePopupWidget(), Qt::Key_Escape);
    QTest::mouseClick(owner.windowHandle(), Qt::LeftButton, Qt::NoModifier, QPoint(10, 10));
    QVERIFY(dialog.isVisible());
    QCOMPARE(title->text(), QStringLiteral("Keep this editor draft"));
    QVERIFY(captureTaskFixture(dialog, QStringLiteral("task-compact-draft")));
}

void AgentSessionTaskDialogTest::noFetchUntilVisible() {
    int calls = 0;
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            ++calls;
            QCOMPARE(request.value(QStringLiteral("action")).toString(), QStringLiteral("session_task_list"));
            done(listed());
        });
    QCoreApplication::processEvents();
    QCOMPARE(calls, 0);
    dialog.show();
    QTRY_COMPARE(calls, 1);
    QVERIFY(dialog.findChild<QLabel*>(QStringLiteral("agentScheduledTaskError"))->text().isEmpty());
    QVERIFY(captureTaskFixture(dialog, QStringLiteral("task-list-empty")));
}

void AgentSessionTaskDialogTest::originalUtf8IsReassembledBeforeEditing() {
    const QByteArray original = QByteArray::fromHex("f09f9880") + " owned\ntext";
    int pages = 0;
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            if (request.value(QStringLiteral("action")) == QStringLiteral("session_task_list")) {
                done(listed(QJsonArray{metadata()}));
                return;
            }
            QCOMPARE(request.value(QStringLiteral("action")).toString(), QStringLiteral("session_task_get"));
            QCOMPARE(request.value(QStringLiteral("expected_revision")).toInteger(), qint64(1));
            const auto offset = request.value(QStringLiteral("instruction_offset_bytes")).toInteger();
            const auto bytes = offset == 0 ? original.first(2) : original.sliced(2);
            ++pages;
            done({{QStringLiteral("ok"), true},
                  {QStringLiteral("task"), metadata()},
                  {QStringLiteral("instruction_base64"), QString::fromLatin1(bytes.toBase64())},
                  {QStringLiteral("instruction_total_bytes"), original.size()},
                  {QStringLiteral("next_offset_bytes"), offset == 0 ? 2 : 0},
                  {QStringLiteral("complete"), offset != 0}});
        });
    dialog.show();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    QVERIFY(captureTaskFixture(dialog, QStringLiteral("task-list-owned")));
    list->setCurrentRow(0);
    QVERIFY(openTaskDetails(dialog));
    auto* instruction = dialog.findChild<QTextEdit*>(QStringLiteral("agentScheduledTaskInstruction"));
    QTRY_COMPARE(instruction->toPlainText(), QString::fromUtf8(original));
    QCOMPARE(pages, 2);
    QVERIFY(!instruction->isReadOnly());
    QVERIFY(dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->isEnabled());
    QCOMPARE(dialog.findChild<QSpinBox*>(QStringLiteral("agentScheduledTaskInterval"))->value(), 90);
    QCOMPARE(dialog.findChild<QComboBox*>(QStringLiteral("agentScheduledTaskRepeatUnit"))->currentData().toInt(), 1);
    QVERIFY(captureTaskFixture(dialog, QStringLiteral("task-editor-complete")));
}

void AgentSessionTaskDialogTest::revisionChangeNeverEnablesPartialEditing() {
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            if (request.value(QStringLiteral("action")) == QStringLiteral("session_task_list")) {
                done(listed(QJsonArray{metadata()}));
                return;
            }
            done({{QStringLiteral("ok"), true},
                  {QStringLiteral("task"), metadata(2)},
                  {QStringLiteral("instruction_base64"), QStringLiteral("eA==")},
                  {QStringLiteral("instruction_total_bytes"), 1},
                  {QStringLiteral("next_offset_bytes"), 0},
                  {QStringLiteral("complete"), true}});
        });
    dialog.show();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    list->setCurrentRow(0);
    QVERIFY(openTaskDetails(dialog));
    QVERIFY(!dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->isEnabled());
    QVERIFY(dialog.findChild<QTextEdit*>(QStringLiteral("agentScheduledTaskInstruction"))->toPlainText().isEmpty());
    QVERIFY(!dialog.findChild<QLabel*>(QStringLiteral("agentScheduledTaskError"))->text().isEmpty());
}

void AgentSessionTaskDialogTest::failedSavePreservesDraftAndRetryIdentity() {
    QList<QJsonObject> writes;
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            if (request.value(QStringLiteral("action")) == QStringLiteral("session_task_list")) {
                done(listed());
                return;
            }
            writes.append(request);
            done({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Owned failure")}});
        });
    dialog.show();
    QTRY_VERIFY(dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew"))->isEnabled());
    dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew"))->click();
    auto* title = dialog.findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"));
    auto* instruction = dialog.findChild<QTextEdit*>(QStringLiteral("agentScheduledTaskInstruction"));
    title->setText(QStringLiteral("Owned title"));
    instruction->setPlainText(QStringLiteral("Owned draft\nKeep complete text"));
    auto* save = dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"));
    save->click();
    QCOMPARE(writes.size(), 1);
    QCOMPARE(instruction->toPlainText(), QStringLiteral("Owned draft\nKeep complete text"));
    QVERIFY(save->isEnabled());
    save->click();
    QCOMPARE(writes.size(), 2);
    QCOMPARE(writes[0].value(QStringLiteral("requestId")), writes[1].value(QStringLiteral("requestId")));
    title->setText(QStringLiteral("Edited owned title"));
    save->click();
    QCOMPARE(writes.size(), 3);
    QVERIFY(writes[2].value(QStringLiteral("requestId")) != writes[1].value(QStringLiteral("requestId")));
}

void AgentSessionTaskDialogTest::lateCallbackCannotTouchDestroyedDialog() {
    AgentSessionTaskDialog::Completion pending;
    auto dialog = std::make_unique<AgentSessionTaskDialog>(
        QStringLiteral("Owned session"),
        [&](const QJsonObject&, AgentSessionTaskDialog::Completion done) { pending = std::move(done); });
    dialog->show();
    QTRY_VERIFY(bool(pending));
    dialog.reset();
    pending(listed(QJsonArray{metadata()}));
}

void AgentSessionTaskDialogTest::titleOnlyEditKeepsOriginalInstructionBytes() {
    const QByteArray original("first\r\nsecond\r\n");
    const auto task = metadata();
    QJsonObject saved;
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            const auto action = request.value(QStringLiteral("action")).toString();
            if (action == QStringLiteral("session_task_list")) {
                done(listed(QJsonArray{task}));
                return;
            }
            if (action == QStringLiteral("session_task_get")) {
                done({{QStringLiteral("ok"), true},
                      {QStringLiteral("task"), task},
                      {QStringLiteral("instruction_base64"), QString::fromLatin1(original.toBase64())},
                      {QStringLiteral("instruction_total_bytes"), original.size()},
                      {QStringLiteral("next_offset_bytes"), 0},
                      {QStringLiteral("complete"), true}});
                return;
            }
            saved = request;
            done({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Owned error")}});
        });
    dialog.show();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    list->setCurrentRow(0);
    QVERIFY(openTaskDetails(dialog));
    QTRY_VERIFY(dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->isEnabled());
    dialog.findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"))->setText(QStringLiteral("Retitled"));
    dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->click();
    QCOMPARE(saved.value(QStringLiteral("title")).toString(), QStringLiteral("Retitled"));
    QVERIFY(!saved.contains(QStringLiteral("instruction")));
    QVERIFY(!saved.contains(QStringLiteral("execute_at_utc_ms")));
    QVERIFY(!saved.contains(QStringLiteral("repeat_interval_seconds")));
    QCOMPARE(saved.value(QStringLiteral("expected_revision")).toInteger(), qint64(1));
}

void AgentSessionTaskDialogTest::intervalOnlyEditKeepsLongExistingTitle() {
    auto task = metadata();
    const QString originalTitle(200, QLatin1Char('A'));
    task.insert(QStringLiteral("title"), originalTitle);
    QJsonObject saved;
    AgentSessionTaskDialog dialog(
        QStringLiteral("Owned session"), [&](const QJsonObject& request, AgentSessionTaskDialog::Completion done) {
            if (request.value(QStringLiteral("action")) == QStringLiteral("session_task_list")) {
                done(listed(QJsonArray{task}));
                return;
            }
            if (request.value(QStringLiteral("action")) == QStringLiteral("session_task_get")) {
                done({{QStringLiteral("ok"), true},
                      {QStringLiteral("task"), task},
                      {QStringLiteral("instruction_base64"), QStringLiteral("T3duZWQ=")},
                      {QStringLiteral("instruction_total_bytes"), 5},
                      {QStringLiteral("next_offset_bytes"), 0},
                      {QStringLiteral("complete"), true}});
                return;
            }
            saved = request;
            done({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("Owned error")}});
        });
    dialog.show();
    auto* list = dialog.findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QTRY_COMPARE(list->count(), 1);
    list->setCurrentRow(0);
    QVERIFY(openTaskDetails(dialog));
    QTRY_VERIFY(dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->isEnabled());
    QCOMPARE(dialog.findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"))->text(), originalTitle);
    dialog.findChild<QSpinBox*>(QStringLiteral("agentScheduledTaskInterval"))->setValue(91);
    dialog.findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"))->click();
    QCOMPARE(saved.value(QStringLiteral("repeat_interval_seconds")).toInteger(), qint64(91));
    QVERIFY(!saved.contains(QStringLiteral("title")));
    QVERIFY(!saved.contains(QStringLiteral("instruction")));
}

QTEST_MAIN(AgentSessionTaskDialogTest)
#include "AgentSessionTaskDialogTest.moc"
