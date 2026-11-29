#include "agent/AgentSessionTaskDialog.h"

#include <QDateTime>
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

QPushButton* button(QWidget& view, const QString& text) {
    for (auto* candidate : view.findChildren<QPushButton*>())
        if (candidate->text() == text) return candidate;
    return nullptr;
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
};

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
    QVERIFY(button(dialog, QStringLiteral("查看 / 修改")));
    button(dialog, QStringLiteral("查看 / 修改"))->click();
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
    button(dialog, QStringLiteral("查看 / 修改"))->click();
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
    QTRY_VERIFY(button(dialog, QStringLiteral("新建任务"))->isEnabled());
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
    button(dialog, QStringLiteral("查看 / 修改"))->click();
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
    button(dialog, QStringLiteral("查看 / 修改"))->click();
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
