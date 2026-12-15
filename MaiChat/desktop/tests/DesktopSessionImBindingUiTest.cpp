#include <QCryptographicHash>
// A retained MaiAgent peer binding must never silently activate a Codex conversation.
// These cases do not start a model turn or send an IM message.
#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSettings>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTimer>
#include <QUuid>
#include <QtTest>

#include <memory>

#include "agent/AgentController.h"
#include "agent/AgentChatPanel.h"
#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "ui/MainWindow.h"

namespace {

class OwnedSettings {
public:
    OwnedSettings()
        : organization_(QCoreApplication::organizationName()), application_(QCoreApplication::applicationName()),
          format_(QSettings::defaultFormat()), testMode_(QStandardPaths::isTestModeEnabled()) {
        QCoreApplication::setOrganizationName(QStringLiteral("MaiChatSessionImUiTests"));
        QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_.path());
        QStandardPaths::setTestModeEnabled(true);
    }
    ~OwnedSettings() {
        QSettings::setDefaultFormat(format_);
        QStandardPaths::setTestModeEnabled(testMode_);
        QCoreApplication::setOrganizationName(organization_);
        QCoreApplication::setApplicationName(application_);
    }
private:
    QString organization_, application_;
    QSettings::Format format_;
    bool testMode_;
    QTemporaryDir directory_;
};

struct Fixture {
    OwnedSettings settings;
    QTemporaryDir historyDirectory;
    FakeRemoteIMClient* im = new FakeRemoteIMClient;
    RemoteIMApplication app{QStringLiteral("owned-ui-owner"), std::unique_ptr<RemoteIMClient>(im),
        std::make_unique<LocalMessageDatabase>(historyDirectory.filePath(QStringLiteral("owned-ui-history.db")))};
    std::unique_ptr<MainWindow> window;

    Fixture() {
        app.addContact(QStringLiteral("owned-ui-friend"), QStringLiteral("Owned Friend"));
        app.addContact(QStringLiteral("owned-ui-other"), QStringLiteral("Other Friend"));
        app.connectToService(123, QStringLiteral("owned-unused-signature"));
    }
    void show() {
        window = std::make_unique<MainWindow>(app);
        window->resize(1100, 750);
        window->show();
        app.selectPeer(QStringLiteral("owned-ui-friend"));
    }
};
}  // namespace

class DesktopSessionImBindingUiTest final : public QObject {
    Q_OBJECT
private slots:
    void oldBindingIsInertAndPreserved() {
        Fixture f;
        QTRY_VERIFY(f.app.isConnected());
        const auto key = QStringLiteral("imSessionBindings/") + QString::fromLatin1(
            QCryptographicHash::hash("123:owned-ui-owner", QCryptographicHash::Sha256).toHex());
        const QVariantMap stored{{"owned-ui-friend", "old-mai-session"}};
        QSettings().setValue(key, stored);
        for (int i = 0; i < 2; ++i) {
            f.show();
            QVERIFY(QTest::qWaitForWindowExposed(f.window.get()));
            QVERIFY(!f.window->findChild<AgentController*>());
            for (auto* object : f.window->findChildren<QObject*>())
                QVERIFY(!object->inherits("DesktopSessionImBridge"));
            QVERIFY(!f.window->findChild<QPushButton*>("composerSessionBindingButton"));
            auto* editor = f.window->findChild<QTextEdit*>("messageEditor");
            QVERIFY(editor);
            editor->setPlainText("owned draft");
            f.app.selectPeer("owned-ui-other");
            f.app.selectPeer("owned-ui-friend");
            QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft"));
            QVERIFY(f.im->lastText().isEmpty());
            f.window.reset();
            QCOMPARE(QSettings().value(key).toMap(), stored);
        }
    }
};

QTEST_MAIN(DesktopSessionImBindingUiTest)
#include "DesktopSessionImBindingUiTest.moc"
