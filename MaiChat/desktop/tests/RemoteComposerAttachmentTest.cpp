// 文件作用：用真实远程会话输入框验证 MIME
// 图片接收；不读写系统剪贴板或调用供应商。
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QMimeData>
#include <QPushButton>
#include <QSplitterHandle>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QtTest>

#include "agent/RemoteAgentPanel.h"
#include "markdown/MarkdownLabel.h"
#include "markdown/MarkdownView.h"

namespace {
QJsonObject owner() {
  return {{"id", "owned-windows-session"},
          {"device_slot", "windows"},
          {"login_session_id", "owned-login"},
          {"online", true},
          {"busy", false}};
}
void drop(QTextEdit *editor, const QMimeData &mime) {
  auto *viewport = editor->viewport();
  QPointF position(viewport->width() / 2., viewport->height() / 2.);
  QDragEnterEvent enter(position.toPoint(), Qt::CopyAction, &mime,
                        Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(viewport, &enter);
  QDragMoveEvent move(position.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton,
                      Qt::NoModifier);
  QApplication::sendEvent(viewport, &move);
  QDropEvent event(position, Qt::CopyAction, &mime, Qt::LeftButton,
                   Qt::NoModifier);
  QApplication::sendEvent(viewport, &event);
}
void setup(RemoteAgentPanel &panel, QJsonObject &sent) {
  panel.setHistoryHandler([&panel](const QJsonObject &remote, const QString &,
                                   int, RemoteAgentPanel::Completion done) {
    panel.receivePayload(remote, "history_page",
                         {{"ok", true}, {"messages", QJsonArray{}}});
    done({});
  });
  panel.setCommandHandler([&](const QJsonObject &remote,
                              const QJsonObject &command,
                              RemoteAgentPanel::Completion done) {
    if (command.value("action") == "get_session") {
      panel.receivePayload(
          remote, "event",
          {{"type", "command_result"},
           {"request_id", command.value("requestId")},
           {"result", QJsonObject{{"ok", true},
                                  {"session", remote.value("id")},
                                  {"model", "deepseek-flash"},
                                  {"reasoningEffort", "high"},
                                  {"wire", "responses"}}}});
    } else
      sent = command;
    done({});
  });
  panel.resize(900, 700);
  panel.show();
  panel.openSession(owner());
}
} // namespace

class RemoteComposerAttachmentTest : public QObject {
  Q_OBJECT
private slots:
  void textAppearsBeforeRelayAndOwnerReceipt_data();
  void textAppearsBeforeRelayAndOwnerReceipt();
  void pendingTextOrderSurvivesRefreshAndLateAcks();
  void emptyComposerAndOfflineDraftStayQuiet();
  void historyLoadStaysQuietUntilFailure();
  void receivesImageMimeAndSendsWithoutText();
  void outgoingImageUsesLocalPreviewUntilReceipt();
  void imageRetryAndEarlyPushKeepOneMessage_data();
  void imageRetryAndEarlyPushKeepOneMessage();
  void receivesLocalFileDropAndKeepsText();
  void pastedImageDraftSurvivesPanelReopen();
  void clearedImagesDoNotReappear();
  void droppedFilesRespectAttachmentLimit();
};

namespace {
// Measure the first visible body paint, not just insertion into the layout.
// The test keeps both network callbacks blocked until this has happened.
struct FirstPromptPaint final : QObject {
  QElapsedTimer timer;
  qint64 elapsed = -1;
  bool eventFilter(QObject *object, QEvent *event) override {
    if (elapsed < 0 && event->type() == QEvent::Paint) {
      auto *body = qobject_cast<MarkdownLabel *>(object);
      if (body && body->markdown() == "Immediate text") elapsed = timer.elapsed();
    }
    return false;
  }
};
} // namespace

void RemoteComposerAttachmentTest::textAppearsBeforeRelayAndOwnerReceipt_data() {
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("ahead");
  QTest::newRow("short") << 8 << 0;
  QTest::newRow("long") << 300 << 0;
  QTest::newRow("owner-clock-ahead") << 12 << 60000;
}

void RemoteComposerAttachmentTest::textAppearsBeforeRelayAndOwnerReceipt() {
  QFETCH(int, count);
  QFETCH(int, ahead);
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *status = panel.findChild<QLabel *>("remoteAgentStatus");
  auto *view = panel.findChild<MarkdownView *>();
  QVERIFY(editor && status && view);
  QJsonArray history;
  const auto now = QDateTime::currentMSecsSinceEpoch();
  for (int i = 0; i < count; ++i) {
    const auto id = QString("cx%1").arg(count - i, 6, 10, QChar('0'));
    history.append(QJsonObject{{"id", id}, {"role", "assistant"},
      {"created", now + ahead - 50 * i},
      {"parts", QJsonArray{QJsonObject{{"id", id}, {"kind", "text"},
          {"text", "Earlier reply " + id}}}}});
  }
  panel.receivePayload(owner(), "event", {{"ok", true}, {"messages", history}});
  QCOMPARE(view->orderedWidgets().size(), count);
  RemoteAgentPanel::Completion relay;
  panel.setCommandHandler([&](const QJsonObject &, const QJsonObject &request,
                              RemoteAgentPanel::Completion done) {
    if (request["action"] != "prompt") return done({});
    sent = request;
    relay = std::move(done);
  });
  QTest::qWait(80);
  editor->setPlainText("Immediate text");
  FirstPromptPaint paint;
  paint.timer.start();
  qApp->installEventFilter(&paint);
  QTest::keyClick(editor, Qt::Key_Return);
  const auto keyTime = paint.timer.elapsed();
  QVERIFY(relay);
  QVERIFY(editor->toPlainText().isEmpty());
  const auto id = "msg_z_pending_" + sent["requestId"].toString();
  QVERIFY(view->contains(id));
  QTRY_VERIFY_WITH_TIMEOUT(paint.elapsed >= 0, 1000);
  qApp->removeEventFilter(&paint);
  const auto widgets = view->orderedWidgets();
  QVERIFY(!widgets.isEmpty());
  auto *tail = widgets.last();
  qInfo() << "Return ms" << keyTime << "first paint ms" << paint.elapsed;
  const auto capture = qEnvironmentVariable("MAICHAT_FAST_TEXT_SHOT");
  if (!capture.isEmpty()) QVERIFY(panel.grab().save(capture + QTest::currentDataTag() + ".png"));
  QCOMPARE(tail->property("sourceItemId").toString(), id);
  QVERIFY(tail->isVisible() && tail->geometry().intersects(view->viewport()->rect()));
  auto *body = tail->findChild<MarkdownLabel *>("messageMarkdownView");
  QVERIFY(body && body->markdown() == "Immediate text");
  editor->setPlainText("Keep this draft");
  relay({});
  QVERIFY(!status->isVisible());
  QVERIFY(view->contains(id));
  panel.receivePayload(owner(), "event", {{"type", "command_result"},
      {"request_id", sent["requestId"]}, {"result", QJsonObject{{"ok", true},
        {"user_message_id", "cx999999"}}}});
  QVERIFY(view->contains("cx999999"));
  // The canonical ID may arrive without an owner timestamp.
  QVERIFY(view->orderedWidgets().size() > count);
  QCOMPARE(view->orderedWidgets().at(count)->property("sourceItemId").toString(), QString("cx999999"));
  QVERIFY(!view->contains(id));
  QCOMPARE(editor->toPlainText(), QString("Keep this draft"));
}

// Two equal messages must survive reversed owner receipts without matching on
// text. Neither a live refresh nor a late relay ACK may displace the next draft.
void RemoteComposerAttachmentTest::pendingTextOrderSurvivesRefreshAndLateAcks() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *status = panel.findChild<QLabel *>("remoteAgentStatus");
  auto *view = panel.findChild<MarkdownView *>();
  QVERIFY(editor && status && view);
  QList<QString> requests;
  QList<RemoteAgentPanel::Completion> relays;
  panel.setCommandHandler([&](const QJsonObject &, const QJsonObject &request,
                              RemoteAgentPanel::Completion done) {
    if (request["action"] != "prompt") return done({});
    requests.append(request["requestId"].toString());
    relays.append(std::move(done));
  });
  const auto rowIds = [&] {
    QStringList ids;
    for (auto *row : view->orderedWidgets()) {
      const auto id = row->property("sourceItemId").toString();
      if (!id.isEmpty()) ids.append(id);
    }
    return ids;
  };
  const auto now = QDateTime::currentMSecsSinceEpoch() + 60000;
  const auto publish = [&](const QString &id, const QString &role, qint64 time) {
    const QJsonObject message{{"id", id}, {"created", time}, {"role", role},
      {"parts", QJsonArray{QJsonObject{{"kind", "text"}, {"text", "Same"}}}}};
    panel.receivePayload(owner(), "event", {{"ok", true}, {"messages", QJsonArray{message}}});
  };
  const auto accept = [&](int index, const QString &id) {
    panel.receivePayload(owner(), "event", {{"type", "command_result"},
        {"request_id", requests.at(index)}, {"result", QJsonObject{
        {"ok", true}, {"user_message_id", id}}}});
  };
  publish("cx01", "assistant", now);
  for (int i = 0; i != 2; ++i) {
    editor->setPlainText("Same");
    QTest::keyClick(editor, Qt::Key_Return);
  }
  QCOMPARE(requests.size(), 1);
  const auto initial = rowIds();
  QCOMPARE(initial.size(), 3);
  QCOMPARE(initial.first(), QString("cx01"));
  QCOMPARE(initial[1], "msg_z_pending_" + requests.first());
  editor->setPlainText("Do not replace");
  publish("cx01", "assistant", now);
  QCOMPARE(rowIds(), initial);
  auto other = owner();
  other["id"] = "another-session";
  // Hold history too. The original two rows must be restored locally.
  panel.setHistoryHandler([](const QJsonObject &, const QString &, int,
                             RemoteAgentPanel::Completion) {});
  panel.openSession(other);
  QVERIFY(rowIds().isEmpty());
  panel.openSession(owner());
  QCOMPARE(rowIds(), initial.mid(1));
  QVERIFY(!status->isVisible());
  publish("cx01", "assistant", now);
  QCOMPARE(rowIds(), initial);
  auto forwarded = relays.takeFirst();
  forwarded({});
  QCOMPARE(requests.size(), 2);
  QCOMPARE(initial[2], "msg_z_pending_" + requests.last());
  accept(1, "cx03");
  QCOMPARE(rowIds(), QStringList({"cx01", initial[1], "cx03"}));
  accept(0, "cx02");
  relays.takeFirst()({});
  QVERIFY(!status->isVisible());
  QCOMPARE(rowIds(), QStringList({"cx01", "cx02", "cx03"}));
  publish("cx02", "user", now + 1);
  publish("cx03", "user", now + 2);
  publish("cx04", "assistant", now + 3);
  QCOMPARE(rowIds(), QStringList({"cx01", "cx02", "cx03", "cx04"}));
  QCOMPARE(editor->toPlainText(), QString("Do not replace"));
}

void RemoteComposerAttachmentTest::outgoingImageUsesLocalPreviewUntilReceipt() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  auto *status = panel.findChild<QLabel *>("remoteAgentStatus");
  QVERIFY(editor && send && status);
  RemoteAgentPanel::Completion upload;
  panel.setCommandHandler([&](const QJsonObject &, const QJsonObject &request,
                              RemoteAgentPanel::Completion done) {
    if (request["action"] != "prompt") return done({});
    sent = request;
    upload = std::move(done);
  });
  QImage picture(80, 50, QImage::Format_RGB32);
  picture.fill(Qt::blue);
  QMimeData mime;
  mime.setImageData(picture);
  drop(editor, mime);
  editor->setPlainText("Image caption");
  send->click();
  QVERIFY(upload);
  const auto request = sent["requestId"].toString();
  QVERIFY(!request.isEmpty());
  // The server has not seen any bytes yet. Only local outbox data can supply the image.
  auto *thumb = panel.findChild<QLabel *>("messageImageLabel");
  QVERIFY(thumb);
  QTRY_VERIFY(!thumb->pixmap().isNull());
  const auto rows = panel.findChild<MarkdownView *>()->orderedWidgets();
  QCOMPARE(rows.size(), 1);
  QVERIFY(rows.first()->isAncestorOf(thumb));
  auto *caption = rows.first()->findChild<MarkdownLabel *>("messageMarkdownView");
  QVERIFY(caption && caption->markdown() == "Image caption");
  QVERIFY(!rows.first()->findChild<QLabel *>("messageTimeLabel"));
  auto prepared = sent;
  prepared.remove("local_files");
  prepared["attachments"] = QJsonArray{QJsonObject{{"attachment_id", "owned"}}};
  panel.rememberPreparedPrompt(request, prepared);
  upload({});
  QVERIFY(!status->isVisible() || !status->text().contains("已发出"));
  editor->setPlainText("New draft");
  auto receipt = [&](QJsonObject result) {
    panel.receivePayload(owner(), "event", {{"type", "command_result"},
        {"request_id", request}, {"result", result}});
  };
  receipt({{"ok", false}, {"error", "Rejected"}});
  QTRY_VERIFY(panel.findChild<QLabel *>("messageStatusLabel"));
  QCOMPARE(editor->toPlainText(), QString("New draft"));
  QVERIFY(panel.findChild<QLabel *>("messageImageLabel"));
  // A later owner reply must not jump ahead of the older failed upload.
  const QJsonObject later{{"id","later"}, {"created",QDateTime::currentMSecsSinceEpoch()+60000},
      {"role","assistant"}, {"parts",QJsonArray{QJsonObject{{"kind","text"},{"text","Later reply"}}}}};
  panel.receivePayload(owner(),"event",{{"ok",true},{"messages",QJsonArray{later}}});
  const auto merged = panel.findChild<MarkdownView *>()->orderedWidgets();
  QCOMPARE(merged.size(), 2);
  QCOMPARE(merged.back()->property("sourceItemId").toString(), QString("later"));
  QVERIFY(merged.front()->findChild<QLabel *>("messageStatusLabel"));
  if (const auto path = qEnvironmentVariable("MAICHAT_FAILED_IMAGE_SHOT"); !path.isEmpty())
    QVERIFY(panel.grab().save(path));
  editor->clear();
  QVERIFY(!panel.findChild<QPushButton *>("remoteAgentRecoverDraftButton")->isVisible());
  QTest::mouseClick(panel.findChild<QLabel *>("messageStatusLabel"), Qt::LeftButton);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageStatusLabel"));
  QVERIFY(panel.findChild<QLabel *>("draftImageThumbnail"));
  QCOMPARE(editor->toPlainText(), QString("Image caption"));
}

void RemoteComposerAttachmentTest::imageRetryAndEarlyPushKeepOneMessage_data() {
  QTest::addColumn<QString>("caption");
  QTest::newRow("photo") << QString();
  QTest::newRow("caption") << QString("Image caption");
}

void RemoteComposerAttachmentTest::imageRetryAndEarlyPushKeepOneMessage() {
  QFETCH(QString, caption);
  QTemporaryDir data;
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  int attempts = 0;
  panel.setCommandHandler([&](const QJsonObject &, const QJsonObject &request,
                              RemoteAgentPanel::Completion done) {
    if (request["action"] != "prompt") return done({});
    sent = request;
    done(++attempts == 1 ? "Connection dropped" : QString());
  });
  QImage picture(80, 50, QImage::Format_RGB32);
  picture.fill(Qt::blue);
  QMimeData mime;
  mime.setImageData(picture);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  drop(editor, mime);
  editor->setPlainText(caption);
  panel.findChild<QPushButton *>("remoteAgentSendButton")->click();
  const auto original = sent;
  QCOMPARE(attempts, 1);
  auto *badge = panel.findChild<QLabel *>("messageStatusLabel");
  QVERIFY(badge);
  QTest::mouseClick(badge, Qt::LeftButton);
  QTRY_COMPARE(attempts, 2);
  QCOMPARE(sent, original);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageStatusLabel"));
  auto prepared = sent;
  prepared.remove("local_files");
  prepared["attachments"] = QJsonArray{QJsonObject{{"attachment_id", "upload"}}};
  panel.rememberPreparedPrompt(sent["requestId"].toString(), prepared);
  int downloads = 0;
  panel.setDownloadHandler([&](const QJsonObject &, const QString &, auto) { ++downloads; });
  QJsonObject part{{"id", "photo"}, {"attachment_id", "upload"}, {"kind", "image"}};
  QJsonArray parts{part};
  if (!caption.isEmpty())
    parts.append(QJsonObject{{"id", "body"}, {"kind", "text"}, {"text", caption}});
  QJsonObject message{{"id", "msg_final"}, {"role", "user"}, {"parts", parts},
                      {"created", QDateTime::currentMSecsSinceEpoch()}};
  panel.receivePayload(owner(), "event", {{"ok", true}, {"messages", QJsonArray{message}}});
  QTRY_COMPARE(panel.findChildren<QLabel *>("messageImageLabel").size(), 1);
  panel.receivePayload(owner(), "event", {{"type", "command_result"},
      {"request_id", sent["requestId"]}, {"result", QJsonObject{{"ok", true}, {"user_message_id", "msg_final"}}}});
  QCOMPARE(downloads, 0);
  // A running-turn indicator is a timeline widget, not another message.
  QList<QWidget *> rows;
  for (auto *item : panel.findChild<MarkdownView *>()->orderedWidgets())
    if (!item->property("sourceItemId").toString().isEmpty()) rows.append(item);
  QCOMPARE(rows.size(), 1);
  QCOMPARE(rows.first()->property("sourceMessageId").toString(), QString("msg_final"));
  QCOMPARE(rows.first()->property("sourcePartId").toString(), QString("photo"));
  auto *body = rows.first()->findChild<MarkdownLabel *>("messageMarkdownView");
  QCOMPARE(bool(body), !caption.isEmpty());
  if (body) {
    QCOMPARE(body->markdown(), caption);
    QVERIFY(!body->property("messageTimestamp").toString().isEmpty());
    QVERIFY(!rows.first()->findChild<QLabel *>("messageTimeLabel"));
  }
  QTRY_COMPARE(panel.findChildren<QLabel *>("messageImageLabel").size(), 1);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageImageLabel")->pixmap().isNull());
}

void RemoteComposerAttachmentTest::historyLoadStaysQuietUntilFailure() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent, pending;
  RemoteAgentPanel::Completion finish;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *status = panel.findChild<QLabel *>("remoteAgentStatus");
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *view = panel.findChild<MarkdownView *>();
  QVERIFY(status && editor && view);
  // Hold the first page so a transient label cannot disappear before the check.
  panel.setHistoryHandler([&](const QJsonObject &room, const QString &, int,
                              RemoteAgentPanel::Completion done) {
    pending = room;
    finish = std::move(done);
  });
  auto remote = owner();
  remote["id"] = "hcx_first";
  panel.openSession(remote);
  QCOMPARE(pending["id"], remote["id"]);
  QVERIFY(finish);
  QCoreApplication::processEvents();
  if (const auto prefix = qEnvironmentVariable("MAICHAT_COMPOSER_CHECK"); !prefix.isEmpty())
    QVERIFY(panel.grab().save(prefix + "pending.png"));
  QVERIFY(status->isHidden());
  finish("History unavailable");
  QVERIFY(status->isVisible());
  if (const auto prefix = qEnvironmentVariable("MAICHAT_COMPOSER_CHECK"); !prefix.isEmpty())
    QVERIFY(panel.grab().save(prefix + "error.png"));
  QCOMPARE(status->text(), QString("History unavailable"));

  // Ordinary remote sessions share the same status area as connectors.
  remote["id"] = "second";
  panel.openSession(remote);
  QCOMPARE(pending["id"], remote["id"]);
  QVERIFY(status->isHidden());
  editor->setPlainText("Next draft");
  QCoreApplication::processEvents();
  const int pendingHeight = view->height();
  panel.receivePayload(pending, "history_page", {{"ok", true}, {"messages", QJsonArray{}}});
  finish({});
  QCoreApplication::processEvents();
  QVERIFY(status->isHidden());
  QCOMPARE(view->height(), pendingHeight);
  QCOMPARE(editor->toPlainText(), QString("Next draft"));
}

void RemoteComposerAttachmentTest::emptyComposerAndOfflineDraftStayQuiet() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  auto *status = panel.findChild<QLabel *>("remoteAgentStatus");
  QVERIFY(editor && send && status);
  auto offline = owner();
  offline["online"] = false;
  panel.updateSession(offline);
  editor->setFocus();
  QCoreApplication::processEvents();
  if (const auto prefix = qEnvironmentVariable("MAICHAT_COMPOSER_CHECK"); !prefix.isEmpty())
    QVERIFY(panel.grab().save(prefix + "offline.png"));
  QVERIFY(status->isHidden());
  QVERIFY(editor->placeholderText().isEmpty());
  editor->setPlainText("Offline draft");
  QVERIFY(!send->isEnabled());
  auto other = owner();
  other["id"] = "hcx_other";
  panel.openSession(other);
  QVERIFY(editor->toPlainText().isEmpty());
  QVERIFY(editor->placeholderText().isEmpty());
  panel.openSession(offline);
  QVERIFY(status->isHidden());
  QCOMPARE(editor->toPlainText(), QString("Offline draft"));
  QVERIFY(!send->isEnabled());
  panel.updateSession(owner());
  QVERIFY(send->isEnabled());
  QCOMPARE(editor->toPlainText(), QString("Offline draft"));
  QVERIFY(sent.isEmpty());
}

void RemoteComposerAttachmentTest::receivesImageMimeAndSendsWithoutText() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  QVERIFY(QTest::qWaitForWindowExposed(&panel));
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  QVERIFY(editor && send);
  QImage image(80, 50, QImage::Format_RGBA8888);
  image.fill(Qt::green);
  QMimeData mime;
  mime.setImageData(image);
  drop(editor, mime);
  QVERIFY2(
      send->isEnabled(),
      "Image MIME must become a sendable attachment, not be silently consumed");
  const auto evidence =
      qEnvironmentVariable("MAICHAT_REMOTE_ATTACHMENT_CAPTURE");
  if (!evidence.isEmpty())
    QVERIFY(panel.grab().save(evidence));
  QTest::mouseClick(send, Qt::LeftButton);
  const auto files = sent.value("local_files").toArray();
  QCOMPARE(files.size(), 1);
  QVERIFY(QFileInfo(files[0].toString()).isFile());
  QCOMPARE(QImage(files[0].toString()).size(), image.size());
  QCOMPARE(sent.value("action").toString(), QString("prompt"));
  QCOMPARE(sent.value("text").toString(), QString());
  auto *thumb = panel.findChild<QLabel *>("messageImageLabel");
  QVERIFY(thumb);
  QTRY_VERIFY(!thumb->pixmap().isNull());
  panel.receivePayload(owner(), "event", {{"type", "command_result"},
      {"request_id", sent["requestId"]}, {"result", QJsonObject{{"ok", true}, {"user_message_id", "msg_final"}}}});
  QTRY_COMPARE(panel.findChildren<QLabel *>("messageImageLabel").size(), 1);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageImageLabel")->pixmap().isNull());
}

void RemoteComposerAttachmentTest::receivesLocalFileDropAndKeepsText() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  QImage image(80, 50, QImage::Format_RGBA8888);
  image.fill(Qt::blue);
  const auto path = data.filePath("owned-image.png");
  QVERIFY(image.save(path));
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  QVERIFY(editor);
  editor->setPlainText("Owned accompanying text");
  QMimeData mime;
  mime.setUrls({QUrl::fromLocalFile(path)});
  drop(editor, mime);
  drop(editor, mime);
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  QVERIFY(send);
  QTest::mouseClick(send, Qt::LeftButton);
  const auto files = sent.value("local_files").toArray();
  QCOMPARE(files.size(), 1);
  QCOMPARE(files[0].toString(), QFileInfo(path).absoluteFilePath());
  QCOMPARE(sent.value("text").toString(), QString("Owned accompanying text"));
}

void RemoteComposerAttachmentTest::pastedImageDraftSurvivesPanelReopen() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  {
    RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
    setup(panel, sent);
    auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
    QVERIFY(editor);
    QImage image(30, 20, QImage::Format_RGBA8888);
    image.fill(Qt::red);
    QMimeData mime;
    mime.setImageData(image);
    drop(editor, mime);
    editor->setPlainText("Owned retained text");
  }
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  QVERIFY(send);
  QTest::mouseClick(send, Qt::LeftButton);
  const auto files = sent.value("local_files").toArray();
  QCOMPARE(files.size(), 1);
  QVERIFY(QFileInfo(files[0].toString()).isFile());
  QCOMPARE(sent.value("text").toString(), QString("Owned retained text"));
}
void RemoteComposerAttachmentTest::clearedImagesDoNotReappear() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  {
    RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
    setup(panel, sent);
    auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
    QVERIFY(editor && QTest::qWaitForWindowExposed(&panel));
    const int originalHeight = editor->height();
    QImage image(30, 20, QImage::Format_RGBA8888);
    image.fill(Qt::red);
    QMimeData mime;
    mime.setImageData(image);
    drop(editor, mime);
    auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
    QVERIFY(send && send->isEnabled());
    // The thumbnail owns its remove action. Showing and removing it must
    // leave both the chosen editor height and the top border drag area usable.
    auto *clear = panel.findChild<QPushButton *>("removeDraftImage");
    QTRY_VERIFY(clear && clear->isVisibleTo(&panel));
    QCoreApplication::processEvents();
    QCOMPARE(editor->height(), originalHeight);
    auto *split = panel.findChild<QSplitter *>("remoteAgentMessageComposerSplitter");
    QVERIFY(split);
    auto *handle = split->handle(1);
    const auto edge = editor->mapTo(split, QPoint(editor->width() / 2, 0));
    QCOMPARE(split->childAt(edge), handle);
    QTest::mousePress(handle, Qt::LeftButton, {}, handle->rect().center());
    const auto target = handle->rect().center() - QPoint(0, 80);
    QMouseEvent drag(QEvent::MouseMove, QPointF(target), QPointF(handle->mapToGlobal(target)),
                     Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &drag);
    QTest::mouseRelease(handle, Qt::LeftButton, {}, handle->rect().center());
    QCoreApplication::processEvents();
    const int resizedHeight = editor->height();
    QVERIFY(resizedHeight > originalHeight + 60);
    QTest::mouseClick(clear, Qt::LeftButton);
    QCoreApplication::processEvents();
    QCOMPARE(editor->height(), resizedHeight);
    QVERIFY(!send->isEnabled());
  }
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  QVERIFY(send && !send->isEnabled());
}

void RemoteComposerAttachmentTest::droppedFilesRespectAttachmentLimit() {
  QTemporaryDir data;
  QVERIFY(data.isValid());
  QJsonObject sent;
  QImage image(10, 10, QImage::Format_RGBA8888);
  image.fill(Qt::blue);
  QList<QUrl> files;
  for (int i = 0; i < 12; ++i) {
    const auto path = data.filePath(QString("owned-%1.png").arg(i));
    QVERIFY(image.save(path));
    files.append(QUrl::fromLocalFile(path));
  }
  RemoteAgentPanel panel(nullptr, data.filePath("outbox.json"));
  setup(panel, sent);
  auto *editor = panel.findChild<QTextEdit *>("remoteAgentComposer");
  QVERIFY(editor);
  QMimeData mime;
  mime.setUrls(files);
  drop(editor, mime);
  auto *send = panel.findChild<QPushButton *>("remoteAgentSendButton");
  QVERIFY(send && send->isEnabled());
  QTest::mouseClick(send, Qt::LeftButton);
  QCOMPARE(sent.value("local_files").toArray().size(), 10);
}

QTEST_MAIN(RemoteComposerAttachmentTest)
#include "RemoteComposerAttachmentTest.moc"
