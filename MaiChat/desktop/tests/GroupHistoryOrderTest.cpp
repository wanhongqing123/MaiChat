// Owned SQLite order, cancellation and persistence controls. The existing
// FakeRemoteIMClient supplies in-process callbacks; no GUI, model or SDK joins.
#include <QCoreApplication>
#include <QEventLoop>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
#include <QThreadPool>
#include <QSemaphore>
#include <QScopeGuard>
#include <QSignalSpy>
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

// Observe executed SQLite mutations on the owned file, including connections
// opened later by I/O. No production delay hook or account database is involved.
class GroupWriteProbe {
public:
    explicit GroupWriteProbe(QString path) : path_(QFileInfo(path).canonicalFilePath()), owner_(QThread::currentThread()) {
        active_ = this;
        sqlite3_auto_extension(reinterpret_cast<void (*)()>(&install));
    }
    ~GroupWriteProbe() {
        sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(&install));
        active_ = nullptr;
    }
    std::atomic<int> ownerWrites{0}, workerWrites{0};
    QSemaphore entered, release;
    std::atomic_bool hold{true}, reject{false};
private:
    static int install(sqlite3* db, char**, const sqlite3_api_routines*) {
        sqlite3_set_authorizer(db, [](void* context, int operation, const char* table, const char*, const char*, const char*) {
            auto* probe = active_.load();
            const auto path = QFileInfo(QString::fromUtf8(sqlite3_db_filename(static_cast<sqlite3*>(context), "main")))
                                  .canonicalFilePath();
            return probe && path == probe->path_ && probe->reject.load() && operation == SQLITE_INSERT && table &&
                           QByteArray(table) == "im_group_messages" ? SQLITE_DENY : SQLITE_OK;
        }, db);
        sqlite3_trace_v2(db, SQLITE_TRACE_STMT, [](unsigned, void* context, void* statement, void*) {
            auto* probe = active_.load();
            if (!probe) return 0;
            auto* db = static_cast<sqlite3*>(context);
            const QString path = QFileInfo(QString::fromUtf8(sqlite3_db_filename(db, "main"))).canonicalFilePath();
            const QByteArray sql = QByteArray(sqlite3_sql(static_cast<sqlite3_stmt*>(statement))).trimmed().toLower();
            if (path != probe->path_ || !sql.contains("im_group_messages") ||
                !(sql.startsWith("insert") || sql.startsWith("update") || sql.startsWith("delete"))) return 0;
            if (QThread::currentThread() == probe->owner_) ++probe->ownerWrites;
            else {
                ++probe->workerWrites;
                if (probe->hold.exchange(false)) {
                    probe->entered.release();
                    probe->release.acquire();
                }
            }
            return 0;
        }, db);
        return SQLITE_OK;
    }
    QString path_;
    QThread* owner_;
    inline static std::atomic<GroupWriteProbe*> active_{nullptr};
};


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

bool seed(const QString& path, bool sameMillisecond, const QString& groupId = kGroup) {
    LocalMessageDatabase database(path);
    if (!database.isOpen()) return false;
    // These are opaque owned DB identities, not fabricated Tencent IDs or wire
    // frames. This fixture never connects the fake client or requests SDK data.
    database.upsertGroup({groupId, QStringLiteral("Owned group"), 2, false, 0});
    for (int index = 1; index <= 61; ++index) {
        RemoteIMGroupMessage row;
        row.id = messageId(index);
        row.groupId = groupId;
        row.senderId = QStringLiteral("owned-member");
        row.text = QStringLiteral("Owned chronological source %1").arg(index);
        row.createdAtMillis = 1700000000000LL + (sameMillisecond ? 0 : index);
        row.sequence = index;
        if (!database.insertGroupMessageIfAbsent(row)) return false;
    }
    return database.groupMessageCount(groupId) == 61;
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
    void onlineGroupReadsOnlyLocalPagesWhileSdkHistoryIsHeld_data() { addKeysetRows(); }
    void onlineGroupReadsOnlyLocalPagesWhileSdkHistoryIsHeld();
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
    void sdkIngressPersistsOffOwnerAndKeepsAcceptedWritesInTheOriginalFile();
    void liveDeliveryWaitsForDurability_data() {
        QTest::addColumn<bool>("reject");
        QTest::newRow("durable-receipt") << false;
        QTest::newRow("storage-rejected") << true;
    }
    void liveDeliveryWaitsForDurability();
    void repeatedLiveBatchCountsOnlyOneDurableUnread();
};

void GroupHistoryOrderTest::onlineGroupReadsOnlyLocalPagesWhileSdkHistoryIsHeld() {
    QFETCH(bool, sameMillisecond);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-online-local-group.db"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    QString group;
    fake->createGroup(QStringLiteral("Owned group"), {QStringLiteral("owned-peer")},
                      [&](bool ok, const QString&, const RemoteIMGroup& value) { QVERIFY(ok); group = value.groupId; });
    QVERIFY(!group.isEmpty());
    QVERIFY(seed(path, sameMillisecond, group));
    fake->deferNextGroupHistory();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto finish = qScopeGuard([&] {
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    app.connectToService(123456, QStringLiteral("owned-signature"));
    QTRY_COMPARE(app.groups().size(), 1);
    app.selectGroup(group);
    QTRY_COMPARE(actualIds(app.groupMessages(group)), expectedIds(42, 61));
    QTRY_VERIFY(app.hasLoadedGroupHistory(group));
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    app.clearSelectedGroup();
    app.selectGroup(group);
    app.ensureGroupHistory(group);
    app.refreshGroups();
    QCoreApplication::processEvents();
    QCOMPARE(actualIds(app.groupMessages(group)), expectedIds(42, 61));
    QVERIFY(loadHistory(app, group).isEmpty());
    QCOMPARE(actualIds(app.groupMessages(group)), expectedIds(22, 61));
    QVERIFY(loadHistory(app, group).isEmpty());
    QCOMPARE(actualIds(app.groupMessages(group)), expectedIds(2, 61));
    QVERIFY(loadHistory(app, group).isEmpty());
    QCOMPARE(actualIds(app.groupMessages(group)), expectedIds(1, 61));
    QVERIFY(!app.hasEarlierGroupMessages(group));
    QVERIFY(loadHistory(app, group).isEmpty());
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    QCOMPARE(fake->lastMarkedGroupId(), group);
}

void GroupHistoryOrderTest::repeatedLiveBatchCountsOnlyOneDurableUnread() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-duplicate-batch.db"));
    QVERIFY(seed(path, false));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client), std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.groupMessages(kGroup).size(), 20);
    RemoteIMGroupMessage message;
    message.id = QStringLiteral("owned-live-duplicate");
    message.groupId = kGroup;
    message.senderId = QStringLiteral("owned-member");
    message.text = QStringLiteral("One source, repeated delivery");
    message.createdAtMillis = 1800000000000LL;
    // Both repeated parts in one delivery and a second delivery can be queued
    // before the first receipt reaches the UI. Only the actual INSERT owns unread.
    emit fake->groupMessagesReceived({message, message}, true);
    emit fake->groupMessagesReceived({message}, true);
    auto* pool = app.findChild<QThreadPool*>(QStringLiteral("messagePersistencePool"));
    QVERIFY(pool);
    pool->waitForDone();
    QCoreApplication::processEvents();
    QTRY_COMPARE(app.groupUnreadCount(kGroup), 1);
    QCOMPARE(app.groupMessages(kGroup).size(), 21);
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.groupMessageCount(kGroup), 62);
}

void GroupHistoryOrderTest::liveDeliveryWaitsForDurability() {
    QFETCH(bool, reject);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-live-page.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    GroupWriteProbe probe(path);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client), std::make_unique<LocalMessageDatabase>(path));
    const auto finish = qScopeGuard([&] {
        probe.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    app.connectToService(123456, QStringLiteral("owned-fake-signature"));
    app.addContact(QStringLiteral("friend"), QStringLiteral("Owned friend"));
    fake->deferNextGroupHistory();
    RemoteIMGroup group;
    app.createGroup(QStringLiteral("Owned group"), {QStringLiteral("friend")},
                    [&](bool ok, const QString&, const auto& value) { QVERIFY(ok); group = value; });
    QTRY_VERIFY(!group.groupId.isEmpty());
    QTRY_VERIFY(app.hasLoadedGroupHistory(group.groupId));
    QSignalSpy errors(&app, &RemoteIMApplication::errorMessage);
    RemoteIMGroupMessage message;
    message.id = QStringLiteral("owned-live-durable-row");
    message.groupId = group.groupId;
    message.senderId = QStringLiteral("friend");
    message.text = QStringLiteral("Owned delivered bytes");
    message.createdAtMillis = 1700000000000LL;
    message.sequence = 19;
    probe.reject.store(reject);
    emit fake->groupMessagesReceived({message}, true);
    if (!reject) {
        QTRY_VERIFY(probe.entered.available() > 0);
        QVERIFY(app.groupMessages(group.groupId).isEmpty());
        app.ensureGroupHistory(group.groupId);
        QCOMPARE(fake->groupHistoryRequestCount(), 0);
        probe.release.release();
        QTRY_COMPARE(app.groupMessages(group.groupId).size(), 1);
    } else {
        QTRY_VERIFY(!errors.isEmpty());
        QVERIFY(app.groupMessages(group.groupId).isEmpty());
    }
    QCOMPARE(app.hasLoadedGroupHistory(group.groupId), true);
    QCOMPARE(probe.ownerWrites.load(), 0);
    if (!reject) QVERIFY(probe.workerWrites.load() > 0);
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.groupMessageCount(group.groupId), reject ? 0 : 1);
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
}

void GroupHistoryOrderTest::sdkIngressPersistsOffOwnerAndKeepsAcceptedWritesInTheOriginalFile() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-group-write.db"));
    QVERIFY(seed(path, false));
    GroupWriteProbe probe(path);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-account"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    QString account = QStringLiteral("first");
    app.setAccountProfileProvider([&] {
        return RemoteIMApplication::AccountProfile{true, account, QStringLiteral("owned-account"), {}, {}, {}};
    });
    const auto finish = qScopeGuard([&] {
        probe.release.release();
        const auto pools = app.findChildren<QThreadPool*>();
        for (auto* pool : pools) pool->waitForDone();
        qInfo() << "group actual SQL owner=" << probe.ownerWrites.load() << "worker=" << probe.workerWrites.load();
    });
    QTRY_COMPARE(app.groupMessages(kGroup).size(), 20);
    RemoteIMGroupMessage message;
    message.id = QStringLiteral("owned-live-write");
    message.groupId = kGroup;
    message.senderId = QStringLiteral("owned-member");
    message.text = QStringLiteral("Accepted source bytes");
    message.createdAtMillis = 1800000000000LL;
    QElapsedTimer elapsed;
    elapsed.start();
    emit fake->groupMessagesReceived({message}, true);
    QVERIFY(elapsed.elapsed() < 40);
    QCOMPARE(probe.ownerWrites.load(), 0);
    QTRY_VERIFY(probe.entered.available() > 0);
    QVERIFY(probe.entered.tryAcquire());
    int ticks = 0;
    QList<qint64> pulseTimes;
    QElapsedTimer heartbeatSample;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] {
        ++ticks;
        pulseTimes.append(heartbeatSample.elapsed());
    });
    // Exercise normal timer delivery while the actual SQLite write is held.
    // qWait manually pumps events and sleeps between polls; a 60ms boundary
    // can then observe only 15/30/45ms instead of four timer deliveries.
    // Keep the original 5ms heartbeat, 60ms window and >=4 assertion intact.
    QEventLoop sampleLoop;
    QTimer sampleWindow;
    sampleWindow.setSingleShot(true);
    sampleWindow.setTimerType(Qt::PreciseTimer);
    sampleWindow.setInterval(60);
    connect(&sampleWindow, &QTimer::timeout, &sampleLoop, &QEventLoop::quit);
    heartbeatSample.start();
    heartbeat.start();
    sampleWindow.start();
    sampleLoop.exec();
    heartbeat.stop();
    qInfo() << "owned group heartbeat ticks=" << ticks << "sampleMs=" << heartbeatSample.elapsed()
            << "pulseMs=" << pulseTimes;
    QVERIFY2(ticks >= 4, qPrintable(QStringLiteral("ticks=%1 sampleMs=%2")
                                      .arg(ticks).arg(heartbeatSample.elapsed())));
    // Persistence was accepted before the owner switch, so it must finish in
    // its original leased file. Its completion must not publish into the new UI.
    account = QStringLiteral("second");
    app.setAccountProfileProvider([&] {
        return RemoteIMApplication::AccountProfile{true, account, QStringLiteral("owned-account"), {}, {}, {}};
    });
    probe.release.release();
    auto* persistence = app.findChild<QThreadPool*>(QStringLiteral("messagePersistencePool"));
    QVERIFY(persistence);
    persistence->waitForDone();
    QCoreApplication::processEvents();
    QCOMPARE(app.groupUnreadCount(kGroup), 0);
    QVERIFY(!actualIds(app.groupMessages(kGroup)).contains(message.id));
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.groupMessageCount(kGroup), 62);
    QCOMPARE(probe.ownerWrites.load(), 0);
    QVERIFY(probe.workerWrites.load() > 0);
}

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
        for (auto* ownedPool : app.findChildren<QThreadPool*>()) ownedPool->waitForDone();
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
        for (auto* ownedPool : app.findChildren<QThreadPool*>()) ownedPool->waitForDone();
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
    QTRY_COMPARE(app.groupMessages(kGroup).first().id, messageId(1));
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
