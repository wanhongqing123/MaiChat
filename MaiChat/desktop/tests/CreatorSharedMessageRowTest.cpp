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
#include <QTimer>
#include <QDynamicPropertyChangeEvent>
#include <QSignalSpy>
#include <QScopeGuard>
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
        tool.input = index == 3
                         ? "{\"cmd\":\"printf OWNED_COMMAND\",\"workdir\":\"/owned/requested\",\"yield_time_ms\":15000}"
                         : "Owned input; no execution";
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
  QString responseInput;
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
      panel.setCommandHandler([this](const QJsonObject &owner,
                                     const QJsonObject &command,
                                     RemoteAgentPanel::Completion done) {
        if (command.value("action") != "get_tool_detail") {
          done({});
          return;
        }
        fieldReads.append(command);
        if (responseInput.isEmpty()) {
          done({});
          return;
        }
        const QString field = command.value("field").toString();
        const QString text = field == "input"    ? responseInput
                             : field == "output" ? QStringLiteral("Owned output")
                                                 : QString();
        const int bytes = text.toUtf8().size();
        const QJsonObject result{{"ok", true},
                                 {"requestId", command.value("requestId")},
                                 {"sessionId", owner.value("id")},
                                 {"messageId", command.value("messageId")},
                                 {"partId", command.value("partId")},
                                 {"callId", "call_owned_run_3"},
                                 {"tool", "exec_command"},
                                 {"state", "completed"},
                                 {"field", field},
                                 {"detailRevision", command.value("detailRevision")},
                                 {"offset", command.value("offset")},
                                 {"sourceBytesRead", bytes},
                                 {"totalBytes", bytes},
                                 {"hasMore", false},
                                 {"nextOffset", 0},
                                 {"textIsValidUtf8", true},
                                 {"text", text}};
        done({});
        const auto id = command.value("requestId");
        QTimer::singleShot(0, &panel, [this, owner, id, result] {
          panel.receivePayload(owner, "event",
                               {{"type", "command_result"},
                                {"command_id", id},
                                {"request_id", id},
                                {"result", result}});
        });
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
  void localColdOwnerDoesNotStampItsIntermediateText();
  void unchangedCompletionDoesNotClearAndRestoreTheSameTimestamp();
  void toolCardMatchesImPresentation_data();
  void toolCardMatchesImPresentation();
  void collapsedRunsCreateFieldsOnlyForTheChosenMember_data();
  void collapsedRunsCreateFieldsOnlyForTheChosenMember();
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


namespace {
class OwnedTimestampObserver final : public QObject {
public:
  QWidget* root = nullptr;
  QString source;
  int changes = 0;
  int nonempty = 0;
  bool eventFilter(QObject* object, QEvent* event) override {
    if (event->type() == QEvent::DynamicPropertyChange &&
        static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName() == "messageTimestamp") {
      auto* body = dynamic_cast<MarkdownLabel*>(object);
      if (body && root->isAncestorOf(body) && body->markdown() == source) {
        ++changes;
        nonempty += !body->property("messageTimestamp").toString().isEmpty();
      }
    }
    return false;
  }
};
}

void CreatorSharedMessageRowTest::localColdOwnerDoesNotStampItsIntermediateText() {
  LocalFixture fixture(true);
  OwnedTimestampObserver observer;
  observer.root = &fixture.panel;
  observer.source = kAssistantSource;
  qApp->installEventFilter(&observer);
  const auto detach = qScopeGuard([&] { qApp->removeEventFilter(&observer); });
  QVERIFY(fixture.open());
  auto* view = fixture.panel.findChild<MarkdownView*>();
  QTRY_VERIFY(view->contains("prt_owned_z_tail"));
  QCOMPARE(observer.nonempty, 0); // The full owner already declares a later visible tail.
}

void CreatorSharedMessageRowTest::unchangedCompletionDoesNotClearAndRestoreTheSameTimestamp() {
  LocalFixture fixture;
  QSignalSpy ready(&fixture.panel, &AgentChatPanel::historyPageReady);
  QVERIFY(fixture.open());
  QTRY_COMPARE(ready.size(), 1);
  auto* row = concreteRow(fixture.panel, kAssistant);
  QVERIFY(row);
  auto* body = row->findChild<MarkdownLabel*>("messageMarkdownView");
  QVERIFY(body);
  const QString timestamp = body->property("messageTimestamp").toString();
  QVERIFY(!timestamp.isEmpty());
  OwnedTimestampObserver observer;
  observer.root = &fixture.panel;
  observer.source = kAssistantSource;
  qApp->installEventFilter(&observer);
  const auto detach = qScopeGuard([&] { qApp->removeEventFilter(&observer); });
  QSignalSpy refreshed(&fixture.panel, &AgentChatPanel::sessionListChanged);
  // Redeliver completion metadata for an already-completed owned store. The
  // real handler still performs its canonical worker read; no turn is executed.
  emit fixture.controller.turnFinished(kSession);
  QTRY_COMPARE(refreshed.size(), 1);
  QCOMPARE(concreteRow(fixture.panel, kAssistant), row);
  QCOMPARE(body->property("messageTimestamp").toString(), timestamp);
  QCOMPARE(observer.changes, 0);
}

void CreatorSharedMessageRowTest::toolCardMatchesImPresentation_data() {
  QTest::addColumn<bool>("remote");
  QTest::addColumn<int>("aspect");
  for (int aspect = 0; aspect < 4; ++aspect) {
    QTest::newRow(qPrintable(QStringLiteral("local-%1").arg(aspect)))
        << false << aspect;
    QTest::newRow(qPrintable(QStringLiteral("remote-%1").arg(aspect)))
        << true << aspect;
  }
}
void CreatorSharedMessageRowTest::toolCardMatchesImPresentation() {
  QFETCH(bool, remote);
  QFETCH(int, aspect);
  const QString input = QStringLiteral("{\"cmd\":\"printf "
                                       "OWNED_COMMAND\",\"workdir\":\"/owned/"
                                       "requested\",\"yield_time_ms\":15000}");
  auto verify = [&](QWidget &panel) {
    auto *view = panel.findChild<MarkdownView *>();
    QVERIFY(view);
    if (aspect == 0) {
      QCOMPARE(view->theme().viewMargin, UiZoom::s(28));
      return;
    }
    checkOwnedSixToolRun(panel);
    AgentToolDetailRow *selected = nullptr;
    for (auto *widget : panel.findChildren<QWidget *>())
      if (auto *detail = dynamic_cast<AgentToolDetailRow *>(widget);
          detail && detail->property("sourceToolPartId") == "prt_owned_run_3")
        selected = detail;
    QVERIFY(selected);
    auto *fields = selected->findChild<QWidget *>("remoteAgentToolFields");
    QVERIFY(fields);
    QTRY_VERIFY(selected->findChild<QWidget *>("remoteAgentToolFields")
                    ->isVisibleTo(&panel));
    QTest::qWait(
        50); // Let the actual timeline assign the expanded field geometry.
    if (aspect == 1) {
      QLabel *field = nullptr;
      for (auto *label :
           selected->findChildren<QLabel *>("remoteAgentToolFieldText"))
        if (label->property("detailField") == "input")
          field = label;
      QVERIFY(field);
      QTRY_VERIFY(field->parentWidget()->width() > 20 &&
                  field->parentWidget()->height() > 5);
      // Capture the host surface: grabbing a transparent section alone
      // omits the ancestor's gray background and paints palette white.
      const QPixmap frame = panel.grab();
      const QPoint point = field->parentWidget()->mapTo(
          &panel, QPoint(field->parentWidget()->width() - 4,
                         field->parentWidget()->height() / 2));
      QVERIFY(panel.rect().contains(point));
      const QColor color = frame.toImage().pixelColor(
          qRound(point.x() * frame.devicePixelRatio()),
          qRound(point.y() * frame.devicePixelRatio()));
      qInfo() << "owned command field background" << color;
      QCOMPARE(color, QColor(245, 245, 245));
    } else if (aspect == 2) {
      QLabel *field = nullptr;
      for (auto *label :
           selected->findChildren<QLabel *>("remoteAgentToolFieldText"))
        if (label->property("detailField") == "input")
          field = label;
      QVERIFY(field);
      QTRY_VERIFY(field->text().contains("OWNED_COMMAND"));
      QCOMPARE(
          field->text(),
          QStringLiteral(
              "printf OWNED_COMMAND\n\n{\n    \"yield_time_ms\": 15000\n}"));
    } else {
      auto *label = selected->findChild<QPushButton *>("remoteAgentToolDisclosure");
      QVERIFY(label);
      QVERIFY2(label->text().startsWith(QStringLiteral("⌘  Shell")), qPrintable(label->text()));
    }
    const QString capture =
        qEnvironmentVariable("MAICHAT_COMMAND_PARITY_CAPTURE_DIR");
    if (!capture.isEmpty()) {
      QVERIFY(QDir().mkpath(capture));
      QVERIFY(panel.grab().save(capture + QStringLiteral("/%1-%2.png")
                                              .arg(remote ? "remote" : "local")
                                              .arg(aspect)));
    }
  };
  if (!remote) {
    LocalFixture fixture(true);
    QVERIFY(fixture.open());
    verify(fixture.panel);
    MaiMessage original;
    QVERIFY(fixture.controller.agent().getMessage(
        kSession.toStdString(), kAssistant.toStdString(), original));
    for (const auto &part : original.parts)
      if (part.id == "prt_owned_run_3")
        QCOMPARE(QString::fromStdString(std::get<MaiToolPart>(part.body).input),
                 input);
  } else {
    RemoteFixture fixture(true);
    fixture.responseInput = input;
    QVERIFY(fixture.open());
    verify(fixture.panel);
  }
}


void CreatorSharedMessageRowTest::
    collapsedRunsCreateFieldsOnlyForTheChosenMember_data() {
  QTest::addColumn<bool>("remote");
  QTest::newRow("local") << false;
  QTest::newRow("remote") << true;
}
void CreatorSharedMessageRowTest::
    collapsedRunsCreateFieldsOnlyForTheChosenMember() {
  QFETCH(bool, remote);
  const auto verify = [](QWidget &panel) {
    QTRY_COMPARE(
        panel.findChildren<QPushButton *>("agentToolGroupDisclosure").size(),
        1);
    auto *outer = panel.findChild<QPushButton *>("agentToolGroupDisclosure");
    auto *card = dynamic_cast<RemoteIMToolCardWidget *>(outer->parentWidget());
    QVERIFY(card);
    QCOMPARE(card->detailCount(), 1);
    QCOMPARE(card->findChildren<QWidget *>("remoteAgentToolFields").size(), 0);
    outer->click();
    QCOMPARE(card->detailCount(), 6);
    QCOMPARE(card->findChildren<QWidget *>("remoteAgentToolFields").size(), 0);
    AgentToolDetailRow *selected = nullptr;
    for (auto *widget : card->findChildren<QWidget *>())
      if (auto *detail = dynamic_cast<AgentToolDetailRow *>(widget);
          detail && detail->property("sourceToolPartId") == "prt_owned_run_3")
        selected = detail;
    QVERIFY(selected);
    auto *member =
        selected->findChild<QPushButton *>("remoteAgentToolDisclosure");
    QVERIFY(member);
    member->click();
    QTRY_COMPARE(card->findChildren<QWidget *>("remoteAgentToolFields").size(),
                 1);
    auto *fields = selected->findChild<QWidget *>("remoteAgentToolFields");
    QVERIFY(fields);
    QTRY_VERIFY(fields->isVisibleTo(&panel));
    QLabel *input = nullptr;
    for (auto *label :
         selected->findChildren<QLabel *>("remoteAgentToolFieldText"))
      if (label->property("detailField") == "input")
        input = label;
    QVERIFY(input);
    QTRY_VERIFY(input->text().contains("OWNED_COMMAND"));
    input->setSelection(0, qMin(2, input->text().size()));
    const QString selection = input->selectedText();
    member->click();
    outer->click();
    outer->click();
    member->click();
    QTRY_VERIFY(fields->isVisibleTo(&panel));
    QCOMPARE(selected->findChild<QWidget *>("remoteAgentToolFields"), fields);
    QCOMPARE(input->selectedText(), selection);
    QCOMPARE(card->findChildren<QWidget *>("remoteAgentToolFields").size(), 1);
  };
  if (remote) {
    RemoteFixture fixture(true);
    fixture.responseInput =
        QStringLiteral("{\"cmd\":\"printf OWNED_COMMAND\"}");
    QVERIFY(fixture.open());
    verify(fixture.panel);
    QTRY_COMPARE(fixture.fieldReads.size(), 3);
    for (const auto &read : fixture.fieldReads)
      QCOMPARE(read.value("partId").toString(),
               QStringLiteral("prt_owned_run_3"));
  } else {
    LocalFixture fixture(true);
    QVERIFY(fixture.open());
    verify(fixture.panel);
  }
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
