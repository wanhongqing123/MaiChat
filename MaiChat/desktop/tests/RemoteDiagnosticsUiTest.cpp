// 文件作用：验证聊天顶栏移除远程排障入口后仍保留远程桌面和会话草稿。
// 运行边界：仅使用 Fake 客户端、临时 IM 数据库和独立诊断表单，不连接真实服务。
#include <QAction>
#include <QApplication>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <memory>
#include "app/RemoteIMApplication.h"
#include "diagnostics/RemoteDiagnosticsController.h"
#include "im/FakeRemoteIMClient.h"
#include "storage/LocalMessageDatabase.h"
#include "ui/MainWindow.h"
#include "ui/RemoteDiagnosticsDialog.h"

class RemoteDiagnosticsUiTest : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() { QStandardPaths::setTestModeEnabled(true); }

    void conversationSwitchKeepsDraftsWithoutRemoteDiagnosticsEntry() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        auto database = std::make_unique<LocalMessageDatabase>(
            directory.filePath(QStringLiteral("owned-im.db")));
        QVERIFY(database->isOpen());
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fake = client.get();
        RemoteIMApplication app(QStringLiteral("owned-diagnostics-ui"), std::move(client), std::move(database));
        app.addContact(QStringLiteral("owned-first"), QStringLiteral("Owned first"));
        app.addContact(QStringLiteral("owned-second"), QStringLiteral("Owned second"));
        app.selectPeer(QStringLiteral("owned-first"));
        MainWindow window(app);
        window.resize(1100, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* header = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
        auto* remote = window.findChild<QPushButton*>(QStringLiteral("remoteDesktopButton"));
        auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
        auto* conversations = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
        QVERIFY(header && remote && editor && conversations);
        QVERIFY(header->isAncestorOf(remote));
        QVERIFY(remote->isVisible());
        QVERIFY(!remote->icon().isNull());
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("moreButton")) == nullptr);
        for (auto* action : header->findChildren<QAction*>())
            QVERIFY(!action->text().contains(QStringLiteral("远程排障")));

        // Use the ordinary sidebar selection path, with a private SQLite file
        // and no service connection or remote-desktop/diagnostics request.
        const auto selectConversation = [&](const QString& peer) {
            for (int index = 0; index < conversations->count(); ++index) {
                auto* item = conversations->item(index);
                if (item->data(Qt::UserRole).toString() != peer) continue;
                conversations->scrollToItem(item);
                QTest::mouseClick(conversations->viewport(), Qt::LeftButton, Qt::NoModifier,
                                  conversations->visualItemRect(item).center());
                return true;
            }
            return false;
        };
        editor->setPlainText(QStringLiteral("Owned first draft"));
        QVERIFY(selectConversation(QStringLiteral("owned-second")));
        QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("owned-second"));
        QVERIFY(editor->toPlainText().isEmpty());
        editor->setPlainText(QStringLiteral("Owned second draft"));
        QVERIFY(selectConversation(QStringLiteral("owned-first")));
        QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("owned-first"));
        QCOMPARE(editor->toPlainText(), QStringLiteral("Owned first draft"));
        QVERIFY(selectConversation(QStringLiteral("owned-second")));
        QCOMPARE(editor->toPlainText(), QStringLiteral("Owned second draft"));
        QVERIFY(remote->isVisible());
        QVERIFY(window.findChild<QPushButton*>(QStringLiteral("moreButton")) == nullptr);
        QVERIFY(window.findChild<RemoteDiagnosticsController*>() == nullptr);
        QVERIFY(window.findChild<RemoteDiagnosticsDialog*>() == nullptr);
        QVERIFY(fake->lastText().isEmpty());
        QVERIFY(fake->lastFilePath().isEmpty());
        const auto screenshot = qEnvironmentVariable("MAICHAT_DIAGNOSTICS_UI_SCREENSHOT");
        if (!screenshot.isEmpty()) QVERIFY(window.grab().save(screenshot + "-window.png"));
    }

    void filteringOutTheSelectionDisablesConfirmation() {
        RemoteDiagnosticsDialog dialog("machine", {{"helper", "Same name", {}, {}}, {"other", "Same name", {}, {}}});
        dialog.show();
        auto* list = dialog.findChild<QListWidget*>("diagnosticsRecipients");
        auto* confirm = dialog.findChild<QPushButton*>("diagnosticsConfirm");
        auto* filter = dialog.findChild<QLineEdit*>("diagnosticsFilter");
        QVERIFY(list); QVERIFY(confirm); QVERIFY(filter); QVERIFY(!confirm->isEnabled());
        list->setCurrentRow(0); QVERIFY(confirm->isEnabled()); QVERIFY(list->item(0)->text().contains("helper"));
        filter->setText("other"); QVERIFY(!confirm->isEnabled());
        filter->clear(); QVERIFY(confirm->isEnabled());
    }
};
QTEST_MAIN(RemoteDiagnosticsUiTest)
#include "RemoteDiagnosticsUiTest.moc"
