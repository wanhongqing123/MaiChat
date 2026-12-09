// Owned offscreen geometry/intent control. No window show, desktop capture,
// account credentials, SDK connection or model request.
#include <QApplication>
#include <QDir>
#include <QLayout>
#include <QListWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QTextEdit>
#include <QWheelEvent>
#include <QPushButton>
#include <QPointer>
#include <QResizeEvent>
#include <QScopeGuard>
#include <QThreadPool>
#include <QSet>

#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "storage/LocalMessageDatabase.h"
#include "ui/MainWindow.h"

class GroupAutomaticHistoryTest final : public QObject {
    Q_OBJECT
private slots:
    void upwardIntentLoadsAndKeepsTheCurrentRow_data();
    void upwardIntentLoadsAndKeepsTheCurrentRow();
    void exhaustedLocalPagesRemainRenderedAfterReentry();
};

void GroupAutomaticHistoryTest::exhaustedLocalPagesRemainRenderedAfterReentry() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-reentry.db"));
    const QString group = QStringLiteral("owned-cached-group");
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.upsertGroup({group, QStringLiteral("Owned cached group"), 2, false, 0}));
        for (int index = 1; index <= 40; ++index) {
            RemoteIMGroupMessage row;
            row.id = QStringLiteral("owned-cached-row-%1").arg(index, 4, 10, QLatin1Char('0'));
            row.groupId = group;
            row.senderId = QStringLiteral("owned-peer");
            row.text = QStringLiteral("Owned cached row %1").arg(index);
            row.createdAtMillis = 1700000000000LL;
            row.sequence = index;
            QVERIFY(database.insertGroupMessageIfAbsent(row));
        }
    }
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    fake->deferNextGroupHistory();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto finish = qScopeGuard([&] {
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned peer"));
    MainWindow window(app);
    window.resize(1200, 800);
    QTRY_COMPARE(app.groupMessages(group).size(), 20);
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list);
    const auto find = [&](const QString& id) -> QListWidgetItem* {
        for (int index = 0; index < list->count(); ++index)
            if (list->item(index)->data(Qt::UserRole).toString() == id) return list->item(index);
        return nullptr;
    };
    QVERIFY(find(group));
    QVERIFY(find(QStringLiteral("owned-peer")));
    list->setCurrentItem(find(group));
    bool done = false;
    QString error;
    app.loadEarlierGroupMessages(group, [&](int, const QString& value) { error = value; done = true; });
    QTRY_VERIFY(done);
    QVERIFY(error.isEmpty());
    QCOMPARE(app.groupMessages(group).size(), 40);
    QVERIFY(!app.hasEarlierGroupMessages(group));
    const auto renderedIds = [&] {
        QSet<QString> ids;
        auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("groupMessageScroll"));
        if (!scroll || !scroll->widget() || !scroll->widget()->layout()) return ids;
        auto* layout = scroll->widget()->layout();
        for (int index = 0; index < layout->count(); ++index) {
            auto* row = layout->itemAt(index)->widget();
            if (row && !row->property("groupMessageId").toString().isEmpty())
                ids.insert(row->property("groupMessageId").toString());
        }
        return ids;
    };
    QTRY_COMPARE(renderedIds().size(), 40);
    list->setCurrentItem(find(QStringLiteral("owned-peer")));
    list->setCurrentItem(find(group));
    QTRY_COMPARE(renderedIds().size(), 40);
    QVERIFY(renderedIds().contains(QStringLiteral("owned-cached-row-0001")));
    QVERIFY(renderedIds().contains(QStringLiteral("owned-cached-row-0040")));
    QCOMPARE(app.groupMessages(group).size(), 40);
    QVERIFY(!app.hasEarlierGroupMessages(group));
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
}

void GroupAutomaticHistoryTest::upwardIntentLoadsAndKeepsTheCurrentRow_data() {
    QTest::addColumn<QString>("scenario");
    QTest::newRow("source-anchor") << QStringLiteral("anchor");
    QTest::newRow("newer-gesture") << QStringLiteral("gesture");
    QTest::newRow("owner-aba") << QStringLiteral("aba");
}

void GroupAutomaticHistoryTest::upwardIntentLoadsAndKeepsTheCurrentRow() {
    QFETCH(QString, scenario);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned.db"));
    const QString group = QStringLiteral("owned-ui-group");
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.isOpen());
        database.upsertGroup({group, QStringLiteral("Owned group"), 2, false, 0});
        for (int index = 1; index <= 61; ++index) {
            RemoteIMGroupMessage row;
            row.id = QStringLiteral("row-%1").arg(index, 4, 10, QLatin1Char('0'));
            row.groupId = group;
            row.senderId = QStringLiteral("member");
            row.text = QStringLiteral("Owned source %1 ").arg(index) + QStringLiteral("readable text ").repeated(5);
            row.createdAtMillis = index;
            row.sequence = index;
            QVERIFY(database.insertGroupMessageIfAbsent(row));
        }
    }
    RemoteIMApplication app(QStringLiteral("owned-account"), std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned peer"));
    MainWindow window(app);
    window.resize(1200, 800);
    QTRY_COMPARE(app.groupMessages(group).size(), 20);
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list);
    QListWidgetItem* item = nullptr;
    for (int index = 0; index < list->count(); ++index)
        if (list->item(index)->data(Qt::UserRole).toString() == group) item = list->item(index);
    QVERIFY(item);
    list->setCurrentItem(item);
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("groupMessageScroll"));
    QVERIFY(scroll);
    auto* contents = scroll->widget();
    QVERIFY(contents);
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("groupMessageEditor"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("owned draft"));
    QVERIFY(!window.findChild<QPushButton*>(QStringLiteral("groupLoadEarlierButton")));
    // Resolve the owned hidden hierarchy using real layouts; never call show.
    const auto settle = [&] {
        for (int pass = 0; pass < 6; ++pass) {
            if (window.layout()) window.layout()->activate();
            for (auto* child : window.findChildren<QWidget*>()) {
                if (child->layout()) child->layout()->activate();
                QCoreApplication::sendPostedEvents(child, QEvent::LayoutRequest);
            }
        }
        const QSize oldScroll = scroll->size();
        scroll->resize(640, 400);
        QResizeEvent scrollResize(scroll->size(), oldScroll);
        QApplication::sendEvent(scroll, &scrollResize);
        const QSize oldContents = contents->size();
        contents->resize(
            scroll->viewport()->width(),
            qMax(scroll->viewport()->height(), contents->layout()->totalHeightForWidth(scroll->viewport()->width())));
        // Hidden widgets defer native resize delivery. Send the owned real
        // resize event to its QScrollArea filter; never invent a scrollbar range.
        QResizeEvent contentsResize(contents->size(), oldContents);
        QApplication::sendEvent(contents, &contentsResize);
        contents->layout()->activate();
        QCoreApplication::processEvents();
    };
    settle();
    scroll->verticalScrollBar()->setValue(0);
    QCoreApplication::processEvents();
    QWidget* anchor = nullptr;
    for (auto* row : contents->findChildren<QWidget*>(QStringLiteral("groupMessageRow"), Qt::FindDirectChildrenOnly))
        if (row->property("groupMessageId") == QStringLiteral("row-0042")) anchor = row;
    QVERIFY(anchor);
    const QPointer<QWidget> same(anchor);
    const int before = anchor->mapTo(scroll->viewport(), QPoint()).y();
    qInfo() << "owned group before" << scroll->verticalScrollBar()->value() << scroll->verticalScrollBar()->maximum()
            << contents->size() << scroll->viewport()->size() << before;
    const QPointF point(scroll->viewport()->rect().center());
    QString expectedId = QStringLiteral("row-0042");
    int expectedTop = before;
    bool steered = false;
    connect(&app, &RemoteIMApplication::groupLocalHistoryFinished, &window, [&](const QString& id, bool ok) {
        if (scenario == QStringLiteral("anchor") || id != group || !ok || app.groupMessages(group).size() != 40 ||
            steered)
            return;
        steered = true;
        // Resolve this data update synchronously without dispatching the queued
        // restore timer, then create a newer actual input/page-owner transition.
        contents->layout()->activate();
        const QSize old = contents->size();
        contents->resize(scroll->viewport()->width(),
                         contents->layout()->totalHeightForWidth(scroll->viewport()->width()));
        QResizeEvent resized(contents->size(), old);
        QApplication::sendEvent(contents, &resized);
        contents->layout()->activate();
        if (scenario == QStringLiteral("gesture")) {
            QWheelEvent down(point, point, {}, QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(scroll->viewport(), &down);
        } else {
            QListWidgetItem* peer = nullptr;
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->data(Qt::UserRole) == QStringLiteral("owned-peer")) peer = list->item(i);
            QVERIFY(peer);
            list->setCurrentItem(peer);
            list->setCurrentItem(item);
        }
        for (int i = 0; i < contents->layout()->count(); ++i) {
            auto* row = contents->layout()->itemAt(i)->widget();
            if (!row || row->property("groupMessageId").toString().isEmpty()) continue;
            const int y = row->mapTo(scroll->viewport(), QPoint()).y();
            if (y + row->height() > 0) {
                expectedId = row->property("groupMessageId").toString();
                expectedTop = y;
                break;
            }
        }
    });
    QWheelEvent wheel(point, point, {}, QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scroll->viewport(), &wheel);
    QTRY_COMPARE(app.groupMessages(group).size(), 40);
    settle();
    QVERIFY(same);
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft"));
    qInfo() << "owned group after" << scroll->verticalScrollBar()->value() << scroll->verticalScrollBar()->maximum()
            << contents->size() << scroll->viewport()->size() << anchor->mapTo(scroll->viewport(), QPoint()).y();
    QWidget* current = nullptr;
    for (auto* row : contents->findChildren<QWidget*>(QStringLiteral("groupMessageRow"), Qt::FindDirectChildrenOnly))
        if (row->property("groupMessageId") == expectedId) current = row;
    QVERIFY(current);
    QCOMPARE(current->mapTo(scroll->viewport(), QPoint()).y(), expectedTop);
    if (scenario != QStringLiteral("anchor")) QVERIFY(steered);
    QTest::qWait(30);
    QCOMPARE(app.groupMessages(group).size(), 40);  // no restore/range auto-drain
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QTemporaryDir settings;
    QCoreApplication::setOrganizationName(QStringLiteral("MaiChatOwnedGroupUI"));
    QCoreApplication::setApplicationName(QStringLiteral("never-show"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    GroupAutomaticHistoryTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "GroupAutomaticHistoryTest.moc"
