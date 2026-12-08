// Cache-only host contract candidate. Real MainWindow binder, common menu,
// BroadcastDialog and ordinary App sender; only source preparation is held.
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDialog>
#include <QLabel>
#include <QLayout>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QUuid>

#include <functional>
#include <memory>
#include <utility>

#include "MaiMemoryStore.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "markdown/MarkdownLabel.h"
#include "ui/BroadcastDialog.h"
#include "ui/ConversationMessageView.h"
#include "ui/MainWindow.h"
#include "ui/UiPalette.h"
#include "widgets/ActionPopup.h"

namespace {
const QString kTarget = QStringLiteral("owned-host-receiver");
const QString kSource = QStringLiteral("owned-core-logical-message");
const QString kBody = QStringLiteral(
    "Owned **prepared** content\n\n```cpp\n\tint value = 1;\n```");
using Completion = std::function<void(RemoteIMMessage, const QString &)>;

RemoteIMMessage payload() {
  RemoteIMMessage value;
  value.id
      .clear(); // Prepared ordinary content has no fabricated SDK source ID.
  value.text = kBody;
  return value;
}

struct Fixture {
  FakeRemoteIMClient *fake = nullptr;
  std::unique_ptr<RemoteIMApplication> app;
  std::unique_ptr<MainWindow> host;
  std::unique_ptr<ConversationMessageView> row;
  Completion held;
  int preparations = 0;

  Fixture() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    fake = client.get();
    app = std::make_unique<RemoteIMApplication>(
        QStringLiteral("owned-host-account"), std::move(client));
    app->addContact(kTarget, QStringLiteral("Owned receiver"));
    // Explicitly prepared memory authority prevents this host fixture from
    // opening a normal Creator database or obtaining any account credentials.
    host =
        std::make_unique<MainWindow>(*app, 0, std::function<QString()>{},
                                     std::function<QPair<QString, QString>()>{},
                                     nullptr, nullptr, makeMaiMemoryStore());
    host->resize(1000, 800);
    host->show();
    ConversationMessageView::Presentation display;
    display.message.id = QStringLiteral("owned-core-source-part");
    display.logicalMessageId = kSource;
    display.message.text =
        QStringLiteral("Owned source row before preparation");
    display.availableWidth = 720;
    row = std::make_unique<ConversationMessageView>(
        display, ConversationMessageView::Actions{}, host.get());
    row->setGeometry(80, 160, 720, 180);
    bind();
    row->show();
    if (row->layout())
      row->layout()->activate();
    QCoreApplication::processEvents();
  }

  void bind() {
    ConversationMessageView::Actions source;
    // Source authority deliberately stays true: only the real row/binder's
    // epoch lease can reject stale work after a same-source reactivation.
    source.isCurrent = [] { return true; };
    host->bindConversationHostActions(row.get(), std::move(source),
                                      [this](Completion completed) {
                                        ++preparations;
                                        held = std::move(completed);
                                      });
  }
};

bool belongsTo(QWidget *widget, MainWindow *host) {
  // Independent QDialog windows still have a QObject owner. QWidget's visual
  // ancestor walk intentionally stops at a window and cannot qualify modals.
  for (QObject* owner = widget; owner; owner = owner->parent())
    if (owner == host) return true;
  return false;
}

// Observe actual dialog Shows, including a wrong picker briefly opened then
// closed by the bounded watchdog. No production predicate is copied here.
struct DialogWatch final : QObject {
  MainWindow *host;
  int pickers = 0, warnings = 0;
  QString warning;
  explicit DialogWatch(MainWindow *owner) : host(owner) {
    qApp->installEventFilter(this);
  }
  ~DialogWatch() override { qApp->removeEventFilter(this); }
  bool eventFilter(QObject *watched, QEvent *event) override {
    auto *widget = qobject_cast<QWidget *>(watched);
    if (event->type() == QEvent::Show && belongsTo(widget, host)) {
      if (qobject_cast<BroadcastDialog *>(widget))
        ++pickers;
      if (widget->objectName() == QStringLiteral("appMessageDialog")) {
        ++warnings;
        if (auto *body =
                widget->findChild<QLabel *>(QStringLiteral("appMessageBody")))
          warning = body->text();
      }
    }
    return false;
  }
};

void dismissOwnedModals(MainWindow *host) {
  for (auto *widget : QApplication::topLevelWidgets()) {
    if (auto *popup = dynamic_cast<ActionPopup *>(widget))
      popup->close();
    else if (auto *dialog = qobject_cast<QDialog *>(widget);
             dialog && belongsTo(dialog, host))
      dialog->reject();
  }
}

struct DriveResult {
  bool found = false, timedOut = false;
  QString error;
};

DriveResult invokeActualForwardMenu(Fixture &fixture) {
  DriveResult result;
  auto *body = fixture.row->findChild<MarkdownLabel *>(
      QStringLiteral("messageMarkdownView"));
  if (!body) {
    result.error =
        QStringLiteral("Owned concrete row has no production Markdown body");
    return result;
  }
  QObject timers;
  QTimer watchdog;
  watchdog.setSingleShot(true);
  QObject::connect(&watchdog, &QTimer::timeout, &timers, [&] {
    result.timedOut = true;
    dismissOwnedModals(fixture.host.get());
  });
  watchdog.start(1500);
  QTimer::singleShot(0, &timers, [&] {
    ActionPopup *popup = nullptr;
    for (auto *widget : QApplication::topLevelWidgets())
      if (auto *candidate = dynamic_cast<ActionPopup *>(widget);
          candidate && candidate->isVisible())
        popup = candidate;
    if (!popup) {
      result.error = QStringLiteral("Actual shared ActionPopup did not open");
      return;
    }
    auto *action =
        popup->findChild<QAction *>(QStringLiteral("messageForwardAction"));
    if (!action || !action->isEnabled()) {
      result.error = QStringLiteral("Actual shared forward action unavailable");
      popup->close();
      return;
    }
    result.found = true;
    // Closing exits the stack popup only when this event handler returns;
    // its real QAction is still alive and dispatches the actual host closure.
    popup->close();
    action->trigger();
  });
  const QPoint point = body->rect().center();
  QContextMenuEvent event(QContextMenuEvent::Mouse, point,
                          body->mapToGlobal(point));
  QApplication::sendEvent(body, &event);
  watchdog.stop();
  return result;
}

enum class PickMutation { None, Rebind, RemoveContact };

DriveResult finishThroughActualPicker(Fixture &fixture,
                                      const Completion &completed,
                                      PickMutation mutation) {
  DriveResult result;
  QObject timers;
  QTimer watchdog;
  watchdog.setSingleShot(true);
  QObject::connect(&watchdog, &QTimer::timeout, &timers, [&] {
    result.timedOut = true;
    dismissOwnedModals(fixture.host.get());
  });
  watchdog.start(1500);
  QTimer::singleShot(0, &timers, [&] {
    auto *picker =
        qobject_cast<BroadcastDialog *>(QApplication::activeModalWidget());
    if (!picker || !belongsTo(picker, fixture.host.get())) {
      result.error = QStringLiteral("Real host BroadcastDialog did not open");
      return;
    }
    result.found = true;
    auto *recipients =
        picker->findChild<QListWidget *>(QStringLiteral("broadcastRecipients"));
    auto *send =
        picker->findChild<QPushButton *>(QStringLiteral("broadcastSend"));
    if (!recipients || recipients->count() != 1 || !send) {
      result.error = QStringLiteral("Owned one-contact picker is not ready");
      picker->reject();
      return;
    }
    recipients->item(0)->setCheckState(Qt::Checked);
    if (picker->selectedPeerIds() != QStringList{kTarget} ||
        !send->isEnabled()) {
      result.error =
          QStringLiteral("Ordinary contact selection did not enable Forward");
      picker->reject();
      return;
    }
    if (mutation == PickMutation::Rebind)
      fixture.bind();
    if (mutation == PickMutation::RemoveContact)
      fixture.app->deleteContact(kTarget);
    // Removed-contact feedback is an actual nested AppMessageDialog. Its
    // normal button is driven on the next turn, rather than bypassing exec.
    QTimer::singleShot(0, &timers, [&] {
      auto *warning =
          qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (warning &&
          warning->objectName() == QStringLiteral("appMessageDialog")) {
        if (auto *close = warning->findChild<QPushButton *>(
                QStringLiteral("appMessageConfirm")))
          close->click();
      }
    });
    send->click();
  });
  completed(payload(), {}); // The public source contract completes on GUI.
  watchdog.stop();
  return result;
}
} // namespace

class CreatorHostBindingTest final : public QObject {
  Q_OBJECT
private slots:
  void stalePreparationCannotOpenPickerAfterSameRowReactivation();
  void pickerRejectsInvalidLeaseOrRemovedContact_data();
  void pickerRejectsInvalidLeaseOrRemovedContact();
  void validPreparedContentUsesTheRealPickerAndOrdinarySenderExactlyOnce();
};

void CreatorHostBindingTest::
    stalePreparationCannotOpenPickerAfterSameRowReactivation() {
  Fixture fixture;
  DialogWatch dialogs(fixture.host.get());
  const auto menu = invokeActualForwardMenu(fixture);
  QVERIFY2(menu.found && !menu.timedOut && menu.error.isEmpty(),
           qPrintable(menu.error));
  QCOMPARE(fixture.preparations, 1);
  QVERIFY(fixture.held);
  Completion oldCompletion = fixture.held;
  const auto oldLease = fixture.row->actionLease();
  QVERIFY(oldLease());
  fixture.bind();
  fixture.bind(); // Same retained row/source, two real binding epochs.
  QVERIFY(!oldLease());
  QVERIFY(fixture.row->actionLease()());
  // If stale preparation incorrectly opens a modal, this timer ends it and
  // DialogWatch still records the failure. No hang can masquerade as success.
  QTimer watchdog;
  watchdog.setSingleShot(true);
  QObject::connect(&watchdog, &QTimer::timeout,
                   [&] { dismissOwnedModals(fixture.host.get()); });
  watchdog.start(1500);
  oldCompletion(payload(), {});
  watchdog.stop();
  QCOMPARE(dialogs.pickers, 0);
  QCOMPARE(dialogs.warnings, 0);
  QVERIFY(fixture.fake->lastText().isEmpty());
  QVERIFY(fixture.app->chatState().messagesWith(kTarget).isEmpty());
}

void CreatorHostBindingTest::pickerRejectsInvalidLeaseOrRemovedContact_data() {
  QTest::addColumn<bool>("removeContact");
  QTest::newRow("row-rebound-during-picker") << false;
  QTest::newRow("accepted-contact-removed-during-picker") << true;
}

void CreatorHostBindingTest::pickerRejectsInvalidLeaseOrRemovedContact() {
  QFETCH(bool, removeContact);
  Fixture fixture;
  DialogWatch dialogs(fixture.host.get());
  const auto menu = invokeActualForwardMenu(fixture);
  QVERIFY2(menu.found && !menu.timedOut && menu.error.isEmpty(),
           qPrintable(menu.error));
  QVERIFY(fixture.held);
  const auto picker = finishThroughActualPicker(
      fixture, fixture.held,
      removeContact ? PickMutation::RemoveContact : PickMutation::Rebind);
  QVERIFY2(picker.found && !picker.timedOut && picker.error.isEmpty(),
           qPrintable(picker.error));
  QCOMPARE(dialogs.pickers, 1);
  QCOMPARE(dialogs.warnings, removeContact ? 1 : 0);
  if (removeContact)
    QVERIFY(dialogs.warning.contains(QStringLiteral("联系人关系已变更")));
  QVERIFY(fixture.fake->lastText().isEmpty());
  QVERIFY(fixture.app->chatState().messagesWith(kTarget).isEmpty());
}

void CreatorHostBindingTest::
    validPreparedContentUsesTheRealPickerAndOrdinarySenderExactlyOnce() {
  Fixture fixture;
  DialogWatch dialogs(fixture.host.get());
  const auto first = invokeActualForwardMenu(fixture);
  QVERIFY2(first.found && !first.timedOut && first.error.isEmpty(),
           qPrintable(first.error));
  const auto duplicate = invokeActualForwardMenu(fixture);
  QVERIFY2(duplicate.found && !duplicate.timedOut && duplicate.error.isEmpty(),
           qPrintable(duplicate.error));
  QCOMPARE(fixture.preparations,
           1); // Real host pending gate, not a fixture guard.
  QVERIFY(fixture.held);
  Completion completed = fixture.held;
  const auto picker =
      finishThroughActualPicker(fixture, completed, PickMutation::None);
  QVERIFY2(picker.found && !picker.timedOut && picker.error.isEmpty(),
           qPrintable(picker.error));
  QCOMPARE(fixture.fake->lastTextPeerId(), kTarget);
  QCOMPARE(fixture.fake->lastText(), kBody);
  QCOMPARE(fixture.fake->lastOrigin(), RemoteIMMessageOrigin::Human);
  const auto accepted = fixture.app->chatState().messagesWith(kTarget);
  QCOMPARE(accepted.size(), 1);
  QCOMPARE(accepted.first().text, kBody);
  QCOMPARE(accepted.first().direction, RemoteIMMessageDirection::Outgoing);
  QCOMPARE(accepted.first().status, RemoteIMMessageStatus::Sent);
  QVERIFY(!accepted.first().id.isEmpty());
  QVERIFY(accepted.first().id != kSource);
  QTimer duplicateWatchdog;
  duplicateWatchdog.setSingleShot(true);
  QObject::connect(&duplicateWatchdog, &QTimer::timeout,
                   [&] { dismissOwnedModals(fixture.host.get()); });
  duplicateWatchdog.start(1500);
  completed(payload(),
            {}); // Actual host once gate must suppress duplicate completion.
  duplicateWatchdog.stop();
  QCOMPARE(fixture.app->chatState().messagesWith(kTarget).size(), 1);
  QCOMPARE(dialogs.pickers, 1);
  QCOMPARE(dialogs.warnings, 0);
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
      QStringLiteral("MaiChatOwnedHostBindingTests"));
  QCoreApplication::setApplicationName(
      QUuid::createUuid().toString(QUuid::WithoutBraces));
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     settings.path());
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                     settings.path());
  UiPalette::apply(application);
  CreatorHostBindingTest test;
  return QTest::qExec(&test, argc, argv);
}

#include "CreatorHostBindingTest.moc"
