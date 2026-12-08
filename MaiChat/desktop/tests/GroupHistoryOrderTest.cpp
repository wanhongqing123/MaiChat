// Cache-only order/keyset candidate. Only an owned temporary SQLite database
// and the existing disconnected FakeRemoteIMClient are used. No GUI, model or
// SDK.
#include <QCoreApplication>
#include <QEventLoop>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QSemaphore>
#include <QScopeGuard>
#include <QtConcurrent/QtConcurrentRun>
#include <QDebug>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>
#include <QUuid>

#include <limits>
#include <memory>

#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "model/RemoteIMGroup.h"
#include "storage/LocalMessageDatabase.h"
#include "OwnedHistoryOpenProbe.h"

namespace {
const QString kGroup = QStringLiteral("owned-group-history-order");

QString messageId(int index) {
    return QStringLiteral("owned-group-row-%1").arg(index, 4, 10, QLatin1Char('0'));
}

QStringList expectedIds(int first, int last) {
    QStringList result;
    for (int index = first; index <= last; ++index) result.append(messageId(index));
    return result;
}

QStringList actualIds(const QList<RemoteIMGroupMessage>& messages) {
    QStringList result;
    for (const auto& message : messages) result.append(message.id);
    return result;
}

bool seed(const QString& path, bool sameMillisecond) {
    LocalMessageDatabase database(path);
    if (!database.isOpen()) return false;
    // These are opaque owned DB identities, not fabricated Tencent IDs or wire
    // frames. This fixture never connects the fake client or requests SDK data.
    database.upsertGroup({kGroup, QStringLiteral("Owned group"), 2, false, 0});
    for (int index = 1; index <= 61; ++index) {
        RemoteIMGroupMessage row;
        row.id = messageId(index);
        row.groupId = kGroup;
        row.senderId = QStringLiteral("owned-member");
        row.text = QStringLiteral("Owned chronological source %1").arg(index);
        row.createdAtMillis = 1700000000000LL + (sameMillisecond ? 0 : index);
        row.sequence = index;
        if (!database.insertGroupMessageIfAbsent(row)) return false;
    }
    return database.groupMessageCount(kGroup) == 61;
}

QString loadHistory(RemoteIMApplication& app, const QString& group) {
    struct Result {
        bool done = false;
        QString error;
    };
    auto result = std::make_shared<Result>();
    QEventLoop loop;
    const QPointer<QEventLoop> owner(&loop);
    auto canceled = std::make_shared<std::atomic_bool>(false);
    app.loadEarlierGroupMessages(
        group,
        [owner, result](int, const QString& error) {
            result->done = true;
            result->error = error;
            if (owner) owner->quit();
        },
        canceled);
    QTimer::singleShot(6000, &loop, &QEventLoop::quit);
    if (!result->done) loop.exec();
    if (!result->done) {
        canceled->store(true);
        return QStringLiteral("test_history_timeout");
    }
    return result->error;
}

void addKeysetRows() {
    QTest::addColumn<bool>("sameMillisecond");
    QTest::newRow("distinct-timestamps") << false;
    QTest::newRow("same-millisecond-id-keyset") << true;
}

void observe(const char* phase, const QList<RemoteIMGroupMessage>& messages) {
    const auto ids = actualIds(messages);
    qInfo().noquote() << phase << "count=" << messages.size() << "ids=" << ids.join(QLatin1Char(','));
}
}  // namespace

class GroupHistoryOrderTest final : public QObject {
    Q_OBJECT
private slots:
    void databaseKeysetReturnsTheTwoExpectedAscendingPages_data() {
        addKeysetRows();
    }
    void databaseKeysetReturnsTheTwoExpectedAscendingPages();
    void applicationPreservesTheEarlierPageOrder_data() {
        addKeysetRows();
    }
    void applicationPreservesTheEarlierPageOrder();
    void applicationAdvancesThreePagesWithoutDuplicateReadsOrCursorStall_data() {
        addKeysetRows();
    }
    void applicationAdvancesThreePagesWithoutDuplicateReadsOrCursorStall();
    void isolatedRoamingRowDoesNotAdvanceTheDatabaseCursor();
    void groupPreparationUsesWorkerAndRejectsPreparedOldOwner_data();
    void groupPreparationUsesWorkerAndRejectsPreparedOldOwner();
    void initialGroupPageUsesTheSameWorkerReader();
};

void GroupHistoryOrderTest::initialGroupPageUsesTheSameWorkerReader() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-initial-group.db"));
    QVERIFY(seed(path, false));
    auto database = std::make_unique<LocalMessageDatabase>(path);
    HistoryOpenProbe probe(path);
    QVERIFY(probe.registered);
    RemoteIMApplication app(QStringLiteral("owned-account"), std::make_unique<FakeRemoteIMClient>(),
                            std::move(database));
    auto* pool = app.findChild<QThreadPool*>();
    QVERIFY(pool);
    const auto finish = qScopeGuard([&] {
        pool->waitForDone();
        probe.report();
    });
    QVERIFY(app.groupMessages(kGroup).isEmpty());
    QTRY_COMPARE(actualIds(app.groupMessages(kGroup)), expectedIds(42, 61));
    QCOMPARE(probe.ownerOpens.load(), 0);
    QVERIFY(probe.workerOpens.load() > 0);
}

void GroupHistoryOrderTest::groupPreparationUsesWorkerAndRejectsPreparedOldOwner_data() {
    QTest::addColumn<bool>("cancel");
    QTest::newRow("retained-account-changed") << false;
    QTest::newRow("cancel-prepared") << true;
}

void GroupHistoryOrderTest::groupPreparationUsesWorkerAndRejectsPreparedOldOwner() {
    QFETCH(bool, cancel);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-group-worker.db"));
    QVERIFY(seed(path, false));
    RemoteIMApplication app(QStringLiteral("owned-account"), std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.groupMessages(kGroup).size(), 20);
    QString account = QStringLiteral("account-a");
    app.setAccountProfileProvider([&] {
        return RemoteIMApplication::AccountProfile{true, account, QStringLiteral("owned-account"), {}, {}, {}};
    });
    auto* pool = app.findChild<QThreadPool*>();
    QVERIFY(pool);
    pool->setMaxThreadCount(1);
    HistoryOpenProbe probe(path);
    QVERIFY(probe.registered);
    QSemaphore entered, release;
    pool->start([&] {
        entered.release();
        release.acquire();
    });
    const auto finish = qScopeGuard([&] {
        release.release();
        pool->waitForDone();
        probe.report();
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    bool done = false;
    QString error;
    int count = -1;
    auto canceled = std::make_shared<std::atomic_bool>(false);
    QElapsedTimer clock;
    clock.start();
    app.loadEarlierGroupMessages(
        kGroup,
        [&](int rows, const QString& value) {
            count = rows;
            error = value;
            done = true;
        },
        canceled);
    QVERIFY(clock.elapsed() < 40);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    heartbeat.start();
    QTest::qWait(60);
    QVERIFY(ticks >= 3);
    QVERIFY(!done);
    QCOMPARE(probe.ownerOpens.load(), 0);
    release.release();
    QVERIFY(pool->waitForDone(2000));  // actual DTO captured, GUI completion still queued
    QVERIFY(probe.workerOpens.load() > 0);
    if (cancel)
        canceled->store(true);
    else
        account = QStringLiteral("account-b");
    QTRY_VERIFY(done);
    QCOMPARE(count, 0);
    QCOMPARE(error, cancel ? QStringLiteral("canceled") : QStringLiteral("identity_changed"));
    QTRY_COMPARE(actualIds(app.groupMessages(kGroup)), expectedIds(42, 61));
    QVERIFY(app.hasEarlierGroupMessages(kGroup));
}

void GroupHistoryOrderTest::isolatedRoamingRowDoesNotAdvanceTheDatabaseCursor() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-roaming.db"));
    QVERIFY(seed(path, false));
    LocalMessageDatabase reader(path);
    const auto all = reader.groupMessagesBefore(kGroup, std::numeric_limits<qint64>::max(), QStringLiteral("~"), 61);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.groupMessages(kGroup).size(), 20);
    emit fake->groupMessagesReceived({all.first()}, false);
    QCOMPARE(app.groupMessages(kGroup).first().id, messageId(1));
    QVERIFY(loadHistory(app, kGroup).isEmpty());
    QCOMPARE(app.groupMessages(kGroup).size(), 41);
    QCOMPARE(actualIds(app.groupMessages(kGroup).mid(1)), expectedIds(22, 61));
    for (int page = 0; page < 3 && app.hasEarlierGroupMessages(kGroup); ++page)
        QVERIFY(loadHistory(app, kGroup).isEmpty());
    QCOMPARE(actualIds(app.groupMessages(kGroup)), expectedIds(1, 61));
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
}

void GroupHistoryOrderTest::databaseKeysetReturnsTheTwoExpectedAscendingPages() {
    QFETCH(bool, sameMillisecond);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-order.db"));
    QVERIFY(seed(path, sameMillisecond));
    LocalMessageDatabase database(path);
    QVERIFY(database.isOpen());
    const auto recent =
        database.groupMessagesBefore(kGroup, std::numeric_limits<qint64>::max(), QStringLiteral("~"), 20);
    observe("database-recent-control", recent);
    QCOMPARE(actualIds(recent), expectedIds(42, 61));
    const auto page = database.groupMessagesBefore(kGroup, recent.first().createdAtMillis, recent.first().id, 20);
    observe("database-earlier-control", page);
    QCOMPARE(actualIds(page), expectedIds(22, 41));
}

void GroupHistoryOrderTest::applicationPreservesTheEarlierPageOrder() {
    QFETCH(bool, sameMillisecond);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-order.db"));
    QVERIFY(seed(path, sameMillisecond));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(actualIds(app.groupMessages(kGroup)), expectedIds(42, 61));
    QVERIFY(app.hasEarlierGroupMessages(kGroup));
    QCOMPARE(fake->groupHistoryRequestCount(), 0);

    // Await the actual ordinary async production completion before inspecting DTOs.
    // Never sort its result in the fixture: that would hide the prepend bug.
    QVERIFY(loadHistory(app, kGroup).isEmpty());
    const auto all = app.groupMessages(kGroup);
    observe("application-after-one-earlier-page", all);
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    QCOMPARE(all.size(), 40);
    QCOMPARE(actualIds(all.mid(0, 20)), expectedIds(22, 41));
    QCOMPARE(actualIds(all.mid(20)), expectedIds(42, 61));
    QCOMPARE(actualIds(all), expectedIds(22, 61));
}

void GroupHistoryOrderTest::applicationAdvancesThreePagesWithoutDuplicateReadsOrCursorStall() {
    QFETCH(bool, sameMillisecond);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-order.db"));
    QVERIFY(seed(path, sameMillisecond));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.groupMessages(kGroup).size(), 20);
    QList<qsizetype> counts{app.groupMessages(kGroup).size()};
    for (int page = 0; page < 3; ++page) {
        QVERIFY(loadHistory(app, kGroup).isEmpty());
        counts.append(app.groupMessages(kGroup).size());
        observe("application-cursor-progress", app.groupMessages(kGroup));
    }
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    QCOMPARE(counts, QList<qsizetype>({20, 40, 60, 61}));
    QCOMPARE(actualIds(app.groupMessages(kGroup)), expectedIds(1, 61));
    QVERIFY(!app.hasEarlierGroupMessages(kGroup));
}

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    QTemporaryDir settings;
    if (!settings.isValid()) return 2;
    QCoreApplication::setOrganizationName(QStringLiteral("MaiChatOwnedGroupOrderTests"));
    QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, settings.path());
    GroupHistoryOrderTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "GroupHistoryOrderTest.moc"
