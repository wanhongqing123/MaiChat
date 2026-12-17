// 文件作用：用真实远程会话输入框验证 MIME
// 图片接收；不读写系统剪贴板或调用供应商。
#include <QApplication>
#include <QDir>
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
  void emptyComposerAndOfflineDraftStayQuiet();
  void receivesImageMimeAndSendsWithoutText();
  void outgoingImageUsesLocalPreviewUntilReceipt();
  void imageRetryAndEarlyPushKeepOneMessage();
  void receivesLocalFileDropAndKeepsText();
  void pastedImageDraftSurvivesPanelReopen();
  void clearedImagesDoNotReappear();
  void droppedFilesRespectAttachmentLimit();
};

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
  if (const auto path = qEnvironmentVariable("MAICHAT_FAILED_IMAGE_SHOT"); !path.isEmpty())
    QVERIFY(panel.grab().save(path));
  editor->clear();
  QVERIFY(!panel.findChild<QPushButton *>("remoteAgentRecoverDraftButton")->isVisible());
  QTest::mouseClick(panel.findChild<QLabel *>("messageStatusLabel"), Qt::LeftButton);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageStatusLabel"));
  QVERIFY(panel.findChild<QLabel *>("draftImageThumbnail"));
  QCOMPARE(editor->toPlainText(), QString("Image caption"));
}

void RemoteComposerAttachmentTest::imageRetryAndEarlyPushKeepOneMessage() {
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
  drop(panel.findChild<QTextEdit *>("remoteAgentComposer"), mime);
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
  QJsonObject message{{"id", "msg_final"}, {"role", "user"}, {"parts", QJsonArray{part}}};
  panel.receivePayload(owner(), "event", {{"ok", true}, {"messages", QJsonArray{message}}});
  QTRY_COMPARE(panel.findChildren<QLabel *>("messageImageLabel").size(), 1);
  panel.receivePayload(owner(), "event", {{"type", "command_result"},
      {"request_id", sent["requestId"]}, {"result", QJsonObject{{"ok", true}, {"user_message_id", "msg_final"}}}});
  QCOMPARE(downloads, 0);
  QTRY_COMPARE(panel.findChildren<QLabel *>("messageImageLabel").size(), 1);
  QTRY_VERIFY(!panel.findChild<QLabel *>("messageImageLabel")->pixmap().isNull());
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
