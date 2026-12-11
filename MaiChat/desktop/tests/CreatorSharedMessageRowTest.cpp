// Shared source-adapter regression fixture. Uses production panels and an owned memory backend /
// the ordinary remote-history callback. No prompt, model, account or SDK call.
#include <QAbstractButton>
#include <QApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QDir>
#include <QLayout>
#include <QImage>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <memory>
#include <utility>

#include "MaiMemoryStore.h"
#include "MaiMessage.h"
#include "MaiSession.h"
#include "MaiSessionStore.h"
#include "agent/AgentChatPanel.h"
#include "agent/AgentController.h"
#include "agent/RemoteAgentPanel.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"
#include "ui/ConversationMessageView.h"
#include "ui/UiPalette.h"
#include "ui/UiZoom.h"

namespace {
const QString kSession = QStringLiteral("ses_owned_shared_rows");
const QString kUser = QStringLiteral("msg_owned_shared_0001");
const QString kAssistant = QStringLiteral("msg_owned_shared_0002");
const QString kUserSource = QStringLiteral("OWNED_SHARED_USER_SOURCE");
const QString kAssistantSource =
    QStringLiteral("OWNED_SHARED_ASSISTANT_SOURCE");

QString plainDocument(MarkdownView *view) {
  view->selectAll();
  const QString text = view->selectedText();
  view->clearSelection();
  return text;
}

bool containsSource(QWidget &root, const QString &source) {
  for (auto *body : root.findChildren<MarkdownLabel *>())
    if (body->markdown() == source && body->isVisibleTo(&root))
      return true;
  for (auto *view : root.findChildren<MarkdownView *>())
    if (plainDocument(view).contains(source))
      return true;
  return false;
}

ConversationMessageView *concreteRow(QWidget &root, const QString &logicalId) {
  // The production class deliberately has no Q_OBJECT. findChildren<T*> /
  // qobject_cast<T*> would not establish this concrete C++ type correctly.
  for (auto *widget : root.findChildren<QWidget *>()) {
    auto *row = dynamic_cast<ConversationMessageView *>(widget);
    if (row && row->logicalMessageId() == logicalId && row->isVisibleTo(&root))
      return row;
  }
  return nullptr;
}

bool containsCompletedElapsedCopy(const QString &text) {
  // Inspect rendered owned metadata, never source text or error prose. These
  // sources contain none of the completion/copy labels being rejected.
  return text.contains(QStringLiteral("复制")) &&
         (text.contains(QStringLiteral("用时")) ||
          text.contains(QStringLiteral("耗时")) ||
          text.contains(QStringLiteral("思考了")));
}

QStringList legacyFooters(QWidget &root) {
  QStringList found;
  for (auto *button : root.findChildren<QAbstractButton *>()) {
    if (!button->isVisibleTo(&root))
      continue;
    if (button->objectName() == QStringLiteral("agentQuoteAction") ||
        (button->text().contains(QChar(0x21a9)) &&
         button->text().contains(QStringLiteral("引用"))))
      found.append(button->objectName() + QStringLiteral(":") + button->text());
    if (containsCompletedElapsedCopy(button->text()))
      found.append(button->text());
  }
  for (auto *label : root.findChildren<QLabel *>())
    if (label->isVisibleTo(&root) &&
        containsCompletedElapsedCopy(label->text()))
      found.append(label->text());
  for (auto *view : root.findChildren<MarkdownView *>()) {
    const QString text = plainDocument(view);
    if (containsCompletedElapsedCopy(text))
      found.append(text);
  }
  return found;
}

std::unique_ptr<MaiSessionStore> ownedStore(const QString &workspace, bool toolRun = false) {
  auto store = makeMaiMemoryStore();
  MaiSession session;
  session.id = kSession.toStdString();
  session.directory = workspace.toStdString();
  session.created = 1000;
  session.updated = 8000;
  store->putSession(session);
  for (const bool assistant : {false, true}) {
    MaiMessage message;
    message.id = (assistant ? kAssistant : kUser).toStdString();
    message.role = assistant ? MaiRole::Assistant : MaiRole::User;
    message.created = assistant ? 2000 : 1000;
    message.completed = assistant ? 8000 : 1000;
    message.parts.push_back(
        {assistant ? "prt_owned_shared_assistant" : "prt_owned_shared_user",
         MaiTextPart{
             (assistant ? kAssistantSource : kUserSource).toStdString()},
         message.created});
    if (assistant && toolRun) {
      for (int index = 0; index < 6; ++index) {
        MaiToolPart tool;
        tool.tool = index == 4 ? "write_stdin" : "exec_command";
        tool.callId = "call_owned_run_" + std::to_string(index);
        tool.state = MaiToolState::Completed;
        tool.input = "Owned input; no execution";
        tool.output = "Owned output; no execution";
        message.parts.push_back({"prt_owned_run_" + std::to_string(index), tool, 2001 + index});
      }
      message.parts.push_back({"prt_owned_z_tail", MaiTextPart{"OWNED_RUN_TAIL"}, 2010});
    }
    store->putMessage(session.id, message);
  }
  return store;
}

struct LocalFixture {
  QTemporaryDir workspace;
  bool toolRun = false;
  explicit LocalFixture(bool tools = false) : toolRun(tools) {}
  AgentController controller{AgentController::ModelConfig{},
                             QString(),
                             ownedStore(workspace.path(), toolRun),
                             {}};
  AgentChatPanel panel{controller};

  bool open() {
    if (!workspace.isValid())
      return false;
    panel.resize(900, 700);
    panel.show();
    panel.openSession(kSession);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
      if (containsSource(panel, kUserSource) &&
          containsSource(panel, kAssistantSource))
        return true;
      QTest::qWait(1);
    }
    return false;
  }
};

struct RemoteFixture {
  QTemporaryDir directory;
  bool toolRun = false;
  QList<QJsonObject> fieldReads;
  explicit RemoteFixture(bool tools = false) : toolRun(tools) {}
  QJsonObject requestedOwner;
  int reads = 0;
  RemoteAgentPanel::Completion completed;
  RemoteAgentPanel panel{
      nullptr, directory.filePath(QStringLiteral("owned-outbox.json"))};

  bool open() {
    if (!directory.isValid())
      return false;
    if (toolRun) {
      panel.setToolDetailScope("owned-run-account", 7);
      panel.setCommandHandler([this](const QJsonObject&, const QJsonObject& command, RemoteAgentPanel::Completion done) {
        if (command.value("action") == "get_tool_detail") fieldReads.append(command);
        done({}); // owned transport observation only; no SDK/model/tool is executed
      });
    }
    panel.setHistoryHandler([this](const QJsonObject &owner,
                                   const QString &before, int limit,
                                   RemoteAgentPanel::Completion completion) {
      ++reads;
      if (!before.isEmpty() || limit <= 0)
        return;
      requestedOwner = owner;
      completed = std::move(completion);
    });
    const QJsonObject owner{
        {QStringLiteral("id"), kSession},
        {QStringLiteral("device_slot"), QStringLiteral("owned_shared_desktop")},
        {QStringLiteral("login_session_id"),
         QStringLiteral("owned_shared_login")},
        {QStringLiteral("online"), true},
        {QStringLiteral("busy"), false}};
    panel.resize(900, 700);
    panel.show();
    panel.openSession(owner);
    if (reads != 1 || requestedOwner.isEmpty())
      return false;
    QJsonArray messages;
    // Existing history API is newest-first; preserve its returned request
    // owner/generation verbatim rather than forging a second identity.
    for (const bool assistant : {true, false}) {
      const QString id = assistant ? kAssistant : kUser;
      QJsonArray sourceParts{QJsonObject{
          {"id", assistant ? "prt_owned_shared_assistant" : "prt_owned_shared_user"},
          {"kind", "text"}, {"text", assistant ? kAssistantSource : kUserSource}}};
      if (assistant && toolRun) {
        for (int index = 0; index < 6; ++index) sourceParts.append(QJsonObject{
          {"id", QStringLiteral("prt_owned_run_%1").arg(index)}, {"kind", "tool"},
          {"tool", index == 4 ? "write_stdin" : "exec_command"}, {"state", "completed"},
          {"detailsAvailable", true}, {"detailRevision", QString(64, QLatin1Char('a'))},
          {"callId", QStringLiteral("call_owned_run_%1").arg(index)}});
        sourceParts.append(QJsonObject{{"id", "prt_owned_z_tail"}, {"kind", "text"}, {"text", "OWNED_RUN_TAIL"}});
      }
      messages.append(QJsonObject{
          {QStringLiteral("id"), id},
          {QStringLiteral("role"),
           assistant ? QStringLiteral("assistant") : QStringLiteral("user")},
          {QStringLiteral("created"), assistant ? 2000 : 1000},
          {QStringLiteral("completed"), assistant ? 8000 : 1000},
          {QStringLiteral("parts"), sourceParts}});
    }
    panel.receivePayload(requestedOwner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("messages"), messages},
                          {QStringLiteral("busy"), false},
                          {QStringLiteral("turnId"), QString()}});
    if (completed)
      completed({});
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 5000) {
      if (containsSource(panel, kUserSource) &&
          containsSource(panel, kAssistantSource))
        return true;
      QTest::qWait(1);
    }
    return false;
  }
};

void checkConcreteRows(QWidget &root) {
  for (const bool assistant : {false, true}) {
    const QString id = assistant ? kAssistant : kUser;
    const QString source = assistant ? kAssistantSource : kUserSource;
    auto *row = concreteRow(root, id);
    QVERIFY2(
        row,
        qPrintable(QStringLiteral(
                       "Actual source %1 must mount ConversationMessageView, "
                       "not legacy paint or an empty factory")
                       .arg(id)));
    auto *body =
        row->findChild<MarkdownLabel *>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    QCOMPARE(body->markdown(), source);
    QVERIFY(!body->property("messageTimestamp").toString().isEmpty());
    QCOMPARE(row->objectName(), assistant
                                    ? QStringLiteral("messageRowIncoming")
                                    : QStringLiteral("messageRowOutgoing"));
    QCOMPARE(row->property("showMessageDivider").toBool(), assistant);
    QCOMPARE(row->layout()->contentsMargins().top(), assistant ? UiZoom::s(10) : 0);
    if (assistant) {
      const QImage pixels = row->grab().toImage();
      int linePixels = 0;
      for (int x = 8; x < pixels.width() - 8; ++x) {
        const QColor color = pixels.pixelColor(x, 0);
        if (qAbs(color.red() - 237) <= 1 && qAbs(color.green() - 237) <= 1 && qAbs(color.blue() - 237) <= 1)
          ++linePixels;
      }
      QVERIFY2(linePixels > pixels.width() * 0.8, "A real painted separator must span the same row as IM");
    }
  }
  const QString capture = qEnvironmentVariable("MAICHAT_DIVIDER_CAPTURE_DIR");
  if (!capture.isEmpty()) {
    QVERIFY(QDir().mkpath(capture));
    const QString kind = dynamic_cast<AgentChatPanel*>(&root) ? "local" : "remote";
    QVERIFY(root.grab().save(capture + "/" + kind + "-creator.png"));
  }
}
} // namespace

class CreatorSharedMessageRowTest final : public QObject {
  Q_OBJECT
private slots:
  void ordinaryImControlUsesTheConcreteSharedRow();
  void localCreatorMountsConcreteSharedRows();
  void remoteCreatorMountsConcreteSharedRows();
  void localCompletedRowsHaveNoLegacyFooters();
  void remoteCompletedRowsHaveNoLegacyFooters();
  void localCreatorCoalescesSixRealToolParts();
  void remoteCreatorCoalescesSixRealToolParts();
};

void CreatorSharedMessageRowTest::ordinaryImControlUsesTheConcreteSharedRow() {
  // This is the exact production row now used by MainWindow, with ordinary
  // IM DTO input. No MainWindow/account startup or mock row factory is used.
  ConversationMessageView::Presentation value;
  value.message.id = kAssistant;
  value.logicalMessageId = kAssistant;
  value.message.text = kAssistantSource;
  value.message.direction = RemoteIMMessageDirection::Incoming;
  value.timestamp = QStringLiteral("12:34");
  value.availableWidth = 720;
  ConversationMessageView row(value, {});
  row.resize(720, 200);
  row.show();
  auto *body =
      row.findChild<MarkdownLabel *>(QStringLiteral("messageMarkdownView"));
  QVERIFY(body);
  QCOMPARE(body->markdown(), kAssistantSource);
  QCOMPARE(body->property("messageTimestamp").toString(), value.timestamp);
  QCOMPARE(row.logicalMessageId(), kAssistant);
  QVERIFY(legacyFooters(row).isEmpty());
}

void CreatorSharedMessageRowTest::localCreatorMountsConcreteSharedRows() {
  LocalFixture fixture;
  QVERIFY2(fixture.open(), "Owned local user and completed assistant must "
                           "really be rendered before type checks");
  checkConcreteRows(fixture.panel);
}

void CreatorSharedMessageRowTest::remoteCreatorMountsConcreteSharedRows() {
  RemoteFixture fixture;
  QVERIFY2(fixture.open(),
           "Owned remote history must really be rendered before type checks");
  checkConcreteRows(fixture.panel);
  QCOMPARE(fixture.reads, 1);
}

void CreatorSharedMessageRowTest::localCompletedRowsHaveNoLegacyFooters() {
  LocalFixture fixture;
  QVERIFY2(
      fixture.open(),
      "Absence of a footer is not proof when no owned history has rendered");
  const auto legacy = legacyFooters(fixture.panel);
  QVERIFY2(legacy.isEmpty(), qPrintable(legacy.join(QStringLiteral(" | "))));
}

void CreatorSharedMessageRowTest::remoteCompletedRowsHaveNoLegacyFooters() {
  RemoteFixture fixture;
  QVERIFY2(
      fixture.open(),
      "Absence of a footer is not proof when no owned history has rendered");
  const auto legacy = legacyFooters(fixture.panel);
  QVERIFY2(legacy.isEmpty(), qPrintable(legacy.join(QStringLiteral(" | "))));
  QCOMPARE(fixture.reads, 1);
}

static void checkOwnedSixToolRun(QWidget& panel) {
  QTRY_COMPARE(panel.findChildren<QPushButton*>("agentToolGroupDisclosure").size(), 1);
  auto* button = panel.findChild<QPushButton*>("agentToolGroupDisclosure");
  QTRY_VERIFY(button->text().contains(QStringLiteral("Shell 执行 6 次")));
  QTest::qWait(20); // Observe completed owned layout before image capture.
  qInfo() << "owned_six_run_geometry" << button->parentWidget()->size()
          << "full_status_visible" << button->text().contains(QStringLiteral("已完成"));
  auto* card = dynamic_cast<RemoteIMToolCardWidget*>(button->parentWidget());
  QVERIFY(card);
  QCOMPARE(card->detailCount(), 1);
  QVERIFY(containsSource(panel, kAssistantSource));
  QVERIFY(containsSource(panel, "OWNED_RUN_TAIL"));
  auto* group = dynamic_cast<ConversationMessageView*>(card->parentWidget()->parentWidget());
  QVERIFY(group);
  QCOMPARE(group->logicalMessageId(), kAssistant);
  QCOMPARE(group->toolPartIds().size(), 6);
  const QString capture = qEnvironmentVariable("MAICHAT_DIVIDER_CAPTURE_DIR");
  if (!capture.isEmpty()) {
    QVERIFY(QDir().mkpath(capture));
    const QString kind = dynamic_cast<AgentChatPanel*>(&panel) ? "local" : "remote";
    QVERIFY(panel.grab().save(capture + "/" + kind + "-six-tool-run.png"));
  }
  button->click();
  QCOMPARE(card->detailCount(), 6);
  AgentToolDetailRow* selected = nullptr;
  for (auto* widget : card->findChildren<QWidget*>())
    if (auto* detail = dynamic_cast<AgentToolDetailRow*>(widget);
        detail && detail->property("sourceToolPartId") == "prt_owned_run_3") selected = detail;
  QVERIFY(selected);
  auto* member = selected->findChild<QPushButton*>("remoteAgentToolDisclosure");
  QVERIFY(member);
  member->click();
}

void CreatorSharedMessageRowTest::localCreatorCoalescesSixRealToolParts() {
  LocalFixture fixture(true);
  QVERIFY(fixture.open());
  checkOwnedSixToolRun(fixture.panel);
}

void CreatorSharedMessageRowTest::remoteCreatorCoalescesSixRealToolParts() {
  RemoteFixture fixture(true);
  QVERIFY(fixture.open());
  checkOwnedSixToolRun(fixture.panel);
  QTRY_COMPARE(fixture.fieldReads.size(), 3);
  QSet<QString> parts;
  for (const auto& read : fixture.fieldReads) {
    QCOMPARE(read.value("messageId").toString(), kAssistant);
    parts.insert(read.value("partId").toString());
  }
  QCOMPARE(parts, QSet<QString>{QStringLiteral("prt_owned_run_3")});
}

int main(int argc, char **argv) {
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
    qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication application(argc, argv);
  QTemporaryDir settings;
  if (!settings.isValid())
    return 2;
  QStandardPaths::setTestModeEnabled(true);
  QCoreApplication::setOrganizationName(
      QStringLiteral("MaiChatOwnedSharedRowTests"));
  QCoreApplication::setApplicationName(
      QUuid::createUuid().toString(QUuid::WithoutBraces));
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     settings.path());
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                     settings.path());
  UiPalette::apply(application);
  CreatorSharedMessageRowTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "CreatorSharedMessageRowTest.moc"
