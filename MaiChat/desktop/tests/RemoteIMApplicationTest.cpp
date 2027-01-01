// 文件作用：验证桌面端 IM 发收消息、附件、状态和会话切换。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include "RemoteToolTestData.h"
#include "OwnedHistoryOpenProbe.h"
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QUrl>
#include <QMutex>
#include <QMutexLocker>
#include <QSignalSpy>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPointer>
#include <QTemporaryDir>
#include <QTest>
#include <QEventLoop>
#include <QThreadPool>
#include <QSemaphore>
#include <QElapsedTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <QTimer>
#include <QScopeGuard>
#include <QThread>
#include <algorithm>
#include <memory>
#include "../../../MaiAgent/third_party/sqlite/sqlite3.h"

#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "im/TimSdkApi.h"
#include "im/TimSdkRemoteIMClient.h"
#include "storage/LocalMessageDatabase.h"

namespace {
// Owned transport exposes the raw boundary without a SDK, network, credentials
// or downloads. Its DTOs exercise the application's real persistence/fence path.
class OwnedMetadataTransport final : public RemoteIMClient {
public:
    RemoteDiagnostics::AccountTag currentAccount() const override { return account; }
    bool hasExplicitLiveReadiness() const override { return true; }
    void withLiveMetadataBoundary(const std::function<void(LiveMetadataBoundary)>& publish) override {
        publish({7, sequence});
    }
    void connectToService(int sdk, const QString& user, const QString&, RemoteIMCompletion done) override {
        account = {quint64(sdk), user};
        if (done) done(true, {});
    }
    void disconnectFromService(RemoteIMCompletion done) override {
        account = {};
        if (done) done(true, {});
    }
    void deleteContact(const QString&, RemoteIMCompletion done) override { if (done) done(true, {}); }
    void joinedGroups(RemoteIMGroupsCompletion done) override { if (done) done(true, {}, {}); }
    void sendText(const QString&, const QString&, RemoteIMSendCompletion done) override {
        if (done) done(false, QStringLiteral("unused_owned_transport_operation"), {});
    }
    void sendImage(const QString&, const QString&, RemoteIMSendCompletion done) override {
        if (done) done(false, QStringLiteral("unused_owned_transport_operation"), {});
    }
    void sendVoice(const QString&, const QString&, int, RemoteIMSendCompletion done) override {
        if (done) done(false, QStringLiteral("unused_owned_transport_operation"), {});
    }
    void sendMachineTextWithQuote(const QString&, const QString&, const RemoteIMQuote&, bool,
                                  RemoteIMSendCompletion done) override {
        if (done) done(true, {}, {remoteSendId, 1700000000123LL});
    }
    quint64 sequence = 0;
    QString remoteSendId;
    RemoteDiagnostics::AccountTag account;
};

bool settleOwnedApplicationIo(RemoteIMApplication& app) {
    // Test driver only: settle the bounded startup handoff/refresh before a
    // fixture targets an exact later write-session open ordinal.
    for (int pass = 0; pass < 4; ++pass) {
        QCoreApplication::processEvents();
        for (auto* pool : app.findChildren<QThreadPool*>())
            if (!pool->waitForDone(5000)) return false;
        QCoreApplication::processEvents();
    }
    return true;
}

// The product is fully asynchronous. This wait belongs only to the test driver,
// with owned callback state so a timeout cannot leave dangling stack references.
int loadHistoryForTest(RemoteIMApplication& app, const QString& peer) {
    struct Result {
        int count = -1;
        bool complete = false;
    };
    auto result = std::make_shared<Result>();
    auto canceled = std::make_shared<std::atomic_bool>(false);
    QEventLoop loop;
    const QPointer<QEventLoop> target(&loop);
    app.loadEarlierMessages(
        peer,
        [result, target](int count, const QString& error) {
            result->count = error.isEmpty() ? count : -1;
            result->complete = true;
            if (target) target->quit();
        },
        canceled);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    if (!result->complete) loop.exec();
    if (!result->complete) canceled->store(true);
    return result->count;
}

// Hold only SDK completions so the real parser and application can consume both
// arrival orders. No avatar downloader, account service or real SDK is invoked.
class AvatarTimSdkApi final : public TimSdkApi {
public:
    int init(quint64, const QString&) override {
        return 0;
    }
    void uninit() override {}
    int login(const QString&, const QString&, TimSdkCompletion completion) override {
        if (completion) completion(0, {}, {});
        return 0;
    }
    int logout(TimSdkCompletion completion) override {
        if (completion) completion(0, {}, {});
        return 0;
    }
    int sendMessage(const QString&, int, const QString&, TimSdkCompletion) override {
        return -1;
    }
    int getConversationList(TimSdkCompletion completion) override {
        conversations.append(std::move(completion));
        return 0;
    }
    int getFriendList(TimSdkCompletion completion) override {
        ++friendRequests;
        friends.append(std::move(completion));
        return 0;
    }
    int getUserProfiles(const QString& request, TimSdkCompletion completion) override {
        profileRequests.append(QJsonDocument::fromJson(request.toUtf8()).object());
        QJsonArray profiles;
        const auto ids = QJsonDocument::fromJson(request.toUtf8())
                             .object()
                             .value(QStringLiteral("friendship_getprofilelist_param_identifier_array"))
                             .toArray();
        for (const auto& id : ids) {
            const QString user = id.toString();
            if (user == QStringLiteral("peer")) ++peerProfileRequests;
            profiles.append(QJsonObject{
                {QStringLiteral("user_profile_identifier"), user},
                {QStringLiteral("user_profile_nick_name"), QStringLiteral("SDK profile")},
                {QStringLiteral("user_profile_face_url"),
                 user == QStringLiteral("peer") ? (peerProfileAvatar.isNull() ? friendAvatar : peerProfileAvatar)
                                                : QString()}});
        }
        if (completion) completion(0, {}, encode(profiles));
        return 0;
    }
    int modifySelfProfile(const QString&, TimSdkCompletion completion) override {
        if (completion) completion(0, {}, {});
        return 0;
    }
    int getJoinedGroupList(TimSdkCompletion completion) override {
        if (completion) completion(0, {}, QStringLiteral("[]"));
        return 0;
    }
    int deleteFriend(const QString&, TimSdkCompletion) override {
        return -1;
    }
    int deleteConversation(const QString&, int, TimSdkCompletion) override {
        return -1;
    }
    int getMessageList(const QString&, int, const QString&, TimSdkCompletion completion) override {
        if (completion) completion(0, {}, QStringLiteral("[]"));
        return 0;
    }
    void addReceiveMessageCallback(TimSdkReceiveMessagesCallback) override {}
    void removeReceiveMessageCallback() override {}

    void finishFriends() {
        QJsonArray rows;
        if (includeAcceptedPeer) rows.append(friendRow(QStringLiteral("peer"), friendAvatar));
        if (includeUnacceptedFriend)
            rows.append(friendRow(QStringLiteral("unaccepted-peer"),
                                  QStringLiteral("https://avatar.example.invalid/unaccepted.png")));
        auto pending = std::move(friends);
        friends.clear();
        for (auto& completion : pending)
            if (completion) completion(0, {}, encode(rows));
    }
    void finishConversations(const QString& avatar) {
        const QJsonArray rows{QJsonObject{{QStringLiteral("conv_id"), QStringLiteral("peer")},
                                          {QStringLiteral("conv_type"), 1},
                                          {QStringLiteral("conv_show_name"), QStringLiteral("Cached conversation")},
                                          {QStringLiteral("conv_face_url"), avatar}}};
        auto pending = std::move(conversations);
        conversations.clear();
        for (auto& completion : pending)
            if (completion) completion(0, {}, encode(rows));
    }

    QString friendAvatar = QStringLiteral("https://avatar.example.invalid/fresh-profile.png");
    QString peerProfileAvatar;
    int friendRequests = 0;
    int peerProfileRequests = 0;
    bool includeUnacceptedFriend = false;
    bool includeAcceptedPeer = true;
    QList<QJsonObject> profileRequests;
    QList<TimSdkCompletion> friends, conversations;

private:
    static QString encode(const QJsonArray& values) {
        return QString::fromUtf8(QJsonDocument(values).toJson(QJsonDocument::Compact));
    }
    static QJsonObject friendRow(const QString& user, const QString& avatar) {
        return {{QStringLiteral("friend_profile_identifier"), user},
                {QStringLiteral("friend_profile_user_profile"),
                 QJsonObject{{QStringLiteral("user_profile_nick_name"), QStringLiteral("SDK friend")},
                             {QStringLiteral("user_profile_face_url"), avatar}}}};
    }
};

QString contactAvatar(const ChatState& state, const QString& user) {
    for (const auto& contact : state.contacts())
        if (contact.userId == user) return contact.avatarUrl;
    return {};
}

bool seedPagedHistory(const QString& path) {
    LocalMessageDatabase database(path);
    if (!database.isOpen()) return false;
    database.upsertContact(RemoteIMContact{QStringLiteral("phone-user"), QStringLiteral("Phone")});
    for (int i = 1; i <= 85; ++i) {
        RemoteIMMessage message;
        message.id = QStringLiteral("m%1").arg(i);
        message.fromUserId = QStringLiteral("phone-user");
        message.toUserId = QStringLiteral("desktop-user");
        message.direction = RemoteIMMessageDirection::Incoming;
        message.status = RemoteIMMessageStatus::Received;
        message.createdAtMillis = i;
        message.text = QStringLiteral("message-%1").arg(i);
        if (!database.insertMessageIfAbsent(message, message.fromUserId)) return false;
    }
    return true;
}

// These paths are always supplied by an owned QTemporaryDir. The trigger forces
// the real tool-card write to fail after raw fragments have been persisted.
bool toolTestSql(const QString& path, const char* sql) {
    sqlite3* database = nullptr;
    if (sqlite3_open_v2(path.toUtf8().constData(), &database, SQLITE_OPEN_READWRITE, nullptr) != SQLITE_OK) {
        if (database) sqlite3_close(database);
        return false;
    }
    const bool ok = sqlite3_exec(database, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(database);
    return ok;
}

bool failToolCardWrites(const QString& path) {
    return toolTestSql(path,
        "CREATE TRIGGER fail_tool_card_write BEFORE INSERT ON messages "
        "WHEN NEW.tool_card_json<>'' BEGIN SELECT RAISE(FAIL,'private tool-card fixture'); END;");
}

bool seedFailingToolRestore(const QString& path) {
    LocalMessageDatabase database(path);
    if (!database.isOpen()) return false;
    const auto scope = QString::fromUtf8(QJsonDocument(QJsonArray{QStringLiteral("123456"), QStringLiteral("owner")})
        .toJson(QJsonDocument::Compact));
    for (const auto& frame : remoteToolFrames(remoteToolEvent("tool_completed", 1), "restore-failure")) {
        if (!database.persistToolFrame(scope, QStringLiteral("peer"), frame)) return false;
    }
    return failToolCardWrites(path);
}
}  // namespace


namespace {
struct OwnedPreparationReadGate {
    explicit OwnedPreparationReadGate(const QString& file)
        : databasePath(QFileInfo(file).canonicalFilePath()) {
        active = this;
        installed = sqlite3_auto_extension(reinterpret_cast<void (*)()>(attach)) == SQLITE_OK;
    }
    ~OwnedPreparationReadGate() {
        enabled.store(false); release.release(16);
        sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(attach));
        active = nullptr;
    }
    static int attach(sqlite3* database, char**, const sqlite3_api_routines*) {
        auto* probe = active;
        if (probe && QFileInfo(QString::fromUtf8(sqlite3_db_filename(database, "main"))).canonicalFilePath() == probe->databasePath)
            sqlite3_trace_v2(database, SQLITE_TRACE_STMT, trace, probe);
        return SQLITE_OK;
    }
    static int trace(unsigned, void* context, void* statement, void*) {
        auto* probe = static_cast<OwnedPreparationReadGate*>(context);
        if (!probe->enabled.load()) return 0;
        char* expanded = sqlite3_expanded_sql(static_cast<sqlite3_stmt*>(statement));
        const QByteArray sql = expanded ? QByteArray(expanded) : QByteArray{};
        sqlite3_free(expanded);
        if (sql.contains("FROM im_group_messages WHERE group_id =")) {
            if (sql.contains("LIMIT 151")) ++probe->groupPreparations;
            else ++probe->groupOrdinary;
            if (sql.contains("'foreground-group'")) return 0;
            if (!probe->holdGroups && !(probe->holdGroupPreparation && sql.contains("LIMIT 151"))) return 0;
        } else if (!sql.contains("LIMIT 151")) return 0;
        ++probe->entered;
        probe->release.acquire();
        return 0;
    }
    static OwnedPreparationReadGate* active;
    QString databasePath;
    bool installed = false;
    std::atomic_bool enabled{true};
    std::atomic_int entered{0}, groupPreparations{0}, groupOrdinary{0};
    bool holdGroups = false;
    bool holdGroupPreparation = false;
    QSemaphore release;
};
OwnedPreparationReadGate* OwnedPreparationReadGate::active = nullptr;
}

class RemoteIMApplicationTest : public QObject {
    Q_OBJECT

private slots:
    void toolFramesMergePersistAndNeverTriggerAgentAdmission();
    void toolRestoreErrorCanDisconnectWithoutAnnouncingReady();
    void toolRestoreErrorCanDeleteApplication();
    void toolRestoreErrorRejectsOldSuccessAfterSameAccountReconnect();
    void toolRestoreDuringIngressCanDeleteApplication();
    void avatarPreparationCropsWithoutChangingOriginalAndRejectsOversizedInput();
    void avatarPreparationReadsTinyWebp();
    void avatarPreparationPreservesHundredMegapixelPolicy();
    void avatarUpdateRejectsCanceledOrInvalidAccountBeforeSdk();
    void friendAvatarRemainsAuthoritativeAcrossConversationArrival_data();
    void friendAvatarRemainsAuthoritativeAcrossConversationArrival();
    void accountFriendRefreshAlsoRefreshesSdkAvatar();
    void acceptedPeerProfileRefreshDoesNotDependOnSdkFriendship();
    void friendRequestWaitsForRemoteAcceptance();
    void maiChatFriendListFiltersHistoryAndDeletionKeepsMessages();
    void activityIsIndependentFromContentAndExplicitStopClosesIt();
    void sendsTextThroughClientAndMarksSent();
    void nativeTrialUsesSameChatEntryAndConfirmsAfterPersistence();
    void relayUsesCustomC2CAndDisplaysOnlyVerifiedReplies();
    void sendsTextToExplicitPeerWithoutChangingSelection();
    void sendsStructuredApprovalDecisionAndMarksSent();
    void sendsFileThroughClientAndMarksSent();
    void voiceStaysInSelectedConversation();
    void sendsVideoWithParsedMetadataAndGeneratedCover();
    void refusesUnsupportedVideoContainers();
    void receivesIncomingTextIntoSelectedConversation();
    void deletesContactThroughClientAfterRemoteSuccess();
    void keepsContactWhenRemoteDeletionFails();
    void persistsMessagesAcrossRestart();
    void mergesRoamingMessagesWithoutDuplicates();
    void cascadesLocalHistoryOnContactDeletion();
    void adoptsSentRemoteIdSoRoamingDoesNotDuplicate();
    void loadsRecentPageOnStartAndPagesEarlier();
    void initialRoamingSelectionLoadsRecentLocalPage();
    void olderRoamingMessageDoesNotSkipUnloadedLocalHistory();
    void historyPreparationKeepsTheUiResponsiveAndRejectsAClearedPage();
    void historyOpenObserverNormalizesOwnedPathSpellings();
    void startupMetadataUsesWorkerSqlAndKeepsTheOwnerResponsive();
    void privateIngressWaitsForDurabilityAndClearKeepsTheStoreEmpty();
    void privateMetadataFenceWaitsForCommitAndRejectsStaleReceipts_data();
    void privateMetadataFenceWaitsForCommitAndRejectsStaleReceipts();
    void privateSendAckWaitsForDurability_data();
    void privateSendAckWaitsForDurability();
    void announcementObserverClearCannotReviveTheDurableRow();
    void privateSendAccumulatesWorkerOpenFailures_data();
    void privateSendAccumulatesWorkerOpenFailures();
    void toolRestoreUsesWorkerSqlBeforeAnnouncingReady();
    void toolIngressUsesWorkerSqlAndRetainsClearAndOwnerEpochs_data();
    void toolIngressUsesWorkerSqlAndRetainsClearAndOwnerEpochs();
    void toolContactFailureKeepsAReplayableVisibleCard();
    void toolBatchContinuationKeepsEachPeersOriginalClearEpoch();
    void preparedLocalGroupHistoryCannotReviveChangedOwner_data();
    void preparedLocalGroupHistoryCannotReviveChangedOwner();
    void backgroundPreparationReservesAWorkerForForeground();
    void groupPreparationReservesForegroundAndLimitsTheVisibleWindow();
    void groupPreparationReusesPagesUntilAnotherConnectionWrites();
    void preparationPrefersTheRecentPeerOverAlphabeticalOrder();
    void oversizedGroupPreparationStillPublishesTheOrdinaryPage();
    void selectingThePreparingConversationDoesNotWait_data();
    void selectingThePreparingConversationDoesNotWait();
    void selectedPeerFallsBackAfterPreparationBudgetRejection();
    void historyBudgetDoesNotLeaveTheNewestSelectionAtItsPreview();
    void contactDeletionHydratesAutomaticallySelectedConversation();
    void sameTimeHistoryKeepsDatabaseOrderAndLiveArrivalOrder();
    void liveTiesKeepArrivalOrderDuringFirstHydration();
    void liveChannelCountsUnreadRoamingDoesNot();
    void clearMessagesKeepsContactAndPersists();
    void selectingKnownPeerUsesLocalRefreshSignal();
    void broadcastDeliversOneMessagePerRecipientAndSkipsDuplicates();
    void broadcastNamesTheRecipientsThatFailed();
    void broadcastDoesNotDependOnTheSelectedConversation();
    void forwardsTextWithoutChangingTheSelectedConversation();
    void forwardsDownloadedImageAndRejectsMissingAttachment();
    void rejectsInternalAttachmentPlaceholderAsPlainText();
    void rejectsUnsupportedVoiceBeforeQueueing();
    void disconnectsActiveImOnAccountExit();
    void groupChatIsSeparateFromDirectMessagesAndSurvivesRestart();
    void membershipRemovalHidesGroupWithoutErasingHistory();
    void selfEchoBeforeAckWithClockSkewKeepsOneGroupMessage();
    void mixedLocalAndServerGroupSequencesHaveStableOrder();
    void groupUnreadAndPreviewArriveBeforeLazyHistoryAndClearOnOpen();
};

void RemoteIMApplicationTest::friendAvatarRemainsAuthoritativeAcrossConversationArrival_data() {
    QTest::addColumn<bool>("friendFirst");
    QTest::newRow("fresh-friend-before-stale-conversation") << true;
    QTest::newRow("stale-conversation-before-fresh-friend") << false;
}

void RemoteIMApplicationTest::friendAvatarRemainsAuthoritativeAcrossConversationArrival() {
    QFETCH(bool, friendFirst);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-avatar.sqlite"));
    const QString fresh = QStringLiteral("https://avatar.example.invalid/fresh-profile.png");
    const QString stale = QStringLiteral("https://avatar.example.invalid/stale-conversation.png");
    {
        auto api = std::make_unique<AvatarTimSdkApi>();
        auto* sdk = api.get();
        auto client = std::make_unique<TimSdkRemoteIMClient>(std::move(api));
        RemoteIMApplication app(QStringLiteral("owner"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(path));
        app.connectToService(123456, QStringLiteral("owned-unused-signature"));
        QVERIFY(app.connectionReady());
        QVERIFY(!sdk->friends.isEmpty() && !sdk->conversations.isEmpty());
        if (friendFirst) {
            sdk->finishFriends();
            QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
            sdk->finishConversations(stale);
        } else {
            sdk->finishConversations(stale);
            QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), stale);
            sdk->finishFriends();
        }
        // Check the real final application state, rather than each SDK signal
        // separately: a stale conversation avatar must stay a fallback.
        QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
    }
    LocalMessageDatabase reopened(path);
    QVERIFY(reopened.isOpen());
    ChatState restored(QStringLiteral("owner"));
    reopened.loadRecentInto(restored, 1);
    QCOMPARE(contactAvatar(restored, QStringLiteral("peer")), fresh);
}

void RemoteIMApplicationTest::accountFriendRefreshAlsoRefreshesSdkAvatar() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-account-avatar.sqlite"));
    const QString oldAvatar = QStringLiteral("https://avatar.example.invalid/old-profile.png");
    const QString fresh = QStringLiteral("https://avatar.example.invalid/refreshed-profile.png");
    {
        auto api = std::make_unique<AvatarTimSdkApi>();
        auto* sdk = api.get();
        sdk->friendAvatar = oldAvatar;
        sdk->includeUnacceptedFriend = true;
        auto client = std::make_unique<TimSdkRemoteIMClient>(std::move(api));
        RemoteIMApplication app(QStringLiteral("owner"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(path));
        int accountRequests = 0;
        RemoteIMApplication::AccountFriendOperations operations;
        operations.list = [&accountRequests](auto completion) {
            ++accountRequests;
            completion({RemoteIMApplication::AccountFriend{QStringLiteral("m_peer"), QStringLiteral("Account Friend"),
                                                           QStringLiteral("peer")}},
                       {});
        };
        app.setAccountFriendOperations(std::move(operations));
        app.connectToService(123456, QStringLiteral("owned-unused-signature"));
        QVERIFY(app.connectionReady());
        sdk->finishFriends();
        sdk->finishConversations(oldAvatar);
        QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), oldAvatar);
        const int beforeAccount = accountRequests;
        const int beforeSdk = sdk->friendRequests + sdk->peerProfileRequests;
        sdk->friendAvatar = fresh;
        app.refreshFriendList();
        QCOMPARE(accountRequests, beforeAccount + 1);
        QVERIFY2(sdk->friendRequests + sdk->peerProfileRequests > beforeSdk,
                 "Account friendship refresh must also refresh SDK profile avatars");
        sdk->finishFriends();
        QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
        QVERIFY(app.isAcceptedFriend(QStringLiteral("peer")));
        QVERIFY(!app.isAcceptedFriend(QStringLiteral("unaccepted-peer")));
        QCOMPARE(app.maiChatAccountForImId(QStringLiteral("peer")), QStringLiteral("m_peer"));
        for (const auto& contact : app.chatState().contacts())
            if (contact.userId == QStringLiteral("peer"))
                QCOMPARE(contact.displayName, QStringLiteral("Account Friend"));
    }
    LocalMessageDatabase reopened(path);
    QVERIFY(reopened.isOpen());
    ChatState restored(QStringLiteral("owner"));
    reopened.loadRecentInto(restored, 1);
    QCOMPARE(contactAvatar(restored, QStringLiteral("peer")), fresh);
}

void RemoteIMApplicationTest::acceptedPeerProfileRefreshDoesNotDependOnSdkFriendship() {
    const QString oldAvatar = QStringLiteral("https://avatar.example.invalid/old-nonfriend.png");
    const QString fresh = QStringLiteral("https://avatar.example.invalid/fresh-nonfriend.png");
    auto api = std::make_unique<AvatarTimSdkApi>();
    auto* sdk = api.get();
    sdk->includeAcceptedPeer = false;  // 合法的账号已接受、TIM 异步同步尚未完成状态。
    sdk->friendAvatar = oldAvatar;
    sdk->peerProfileAvatar = oldAvatar;
    RemoteIMApplication app(QStringLiteral("owner"), std::make_unique<TimSdkRemoteIMClient>(std::move(api)));
    app.chatState().upsertContact({QStringLiteral("peer"), QStringLiteral("Cached peer"), oldAvatar});
    RemoteIMApplication::AccountFriendOperations operations;
    operations.list = [](auto completion) {
        completion({{QStringLiteral("m_peer"), QStringLiteral("Account Friend"), QStringLiteral("peer")}}, {});
    };
    app.setAccountFriendOperations(std::move(operations));
    app.connectToService(123456, QStringLiteral("owned-unused-signature"));
    QVERIFY(app.connectionReady());
    sdk->finishFriends();
    QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), oldAvatar);
    const int before = sdk->peerProfileRequests;
    sdk->peerProfileAvatar = fresh;
    app.refreshFriendList();
    QVERIFY2(sdk->peerProfileRequests > before, "Accepted non-SDK friends need an explicit profile refresh");
    QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
    QVERIFY(sdk->profileRequests.last().value(QStringLiteral("friendship_getprofilelist_param_force_update")).toBool());
    QCOMPARE(
        sdk->profileRequests.last().value(QStringLiteral("friendship_getprofilelist_param_identifier_array")).toArray(),
        QJsonArray{QStringLiteral("peer")});
    sdk->finishConversations(oldAvatar);
    QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
    // 后到的 SDK 好友快照也不能把已显式刷新的一般 profile 降级为旧头像。
    sdk->includeAcceptedPeer = true;
    app.client().refreshFriendList();
    sdk->finishFriends();
    QCOMPARE(contactAvatar(app.chatState(), QStringLiteral("peer")), fresh);
    QVERIFY(app.isAcceptedFriend(QStringLiteral("peer")));
    for (const auto& contact : app.chatState().contacts())
        if (contact.userId == QStringLiteral("peer")) QCOMPARE(contact.displayName, QStringLiteral("Account Friend"));
}

void RemoteIMApplicationTest::
    avatarPreparationCropsWithoutChangingOriginalAndRejectsOversizedInput() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("original.png"));
    QImage original(1200, 600, QImage::Format_ARGB32);
    original.fill(Qt::transparent);
    {
        QPainter painter(&original);
        painter.fillRect(QRect(0, 0, 300, 600), Qt::red);
        painter.fillRect(QRect(300, 0, 600, 600), Qt::green);
        painter.fillRect(QRect(900, 0, 300, 600), Qt::blue);
    }
    QVERIFY(original.save(path, "PNG"));
    QFile source(path);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray before = source.readAll();
    source.close();
    const QByteArray prepared = RemoteIMApplication::prepareAvatarJpeg(path);
    QVERIFY(prepared.startsWith(QByteArray::fromHex("ffd8")));
    QVERIFY(prepared.size() < 2000000);
    const QImage avatar = QImage::fromData(prepared, "JPEG");
    QCOMPARE(avatar.size(), QSize(512, 512));
    QVERIFY(!avatar.hasAlphaChannel());
    for (const QPoint point : {QPoint(4, 4), QPoint(256, 256), QPoint(507, 507)}) {
        const QColor color = avatar.pixelColor(point);
        QVERIFY(color.green() > 240);
        QVERIFY(color.red() < 15 && color.blue() < 15);
    }
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), before);
    source.close();
    const QString large = directory.filePath(QStringLiteral("too-large.png"));
    QFile oversized(large);
    QVERIFY(oversized.open(QIODevice::WriteOnly));
    QVERIFY(oversized.resize(20LL * 1024 * 1024 + 1));
    oversized.close();
    QVERIFY(RemoteIMApplication::prepareAvatarJpeg(large).isEmpty());
    QVERIFY(RemoteIMApplication::prepareAvatarJpeg(directory.filePath(QStringLiteral("missing")))
                .isEmpty());
}

void RemoteIMApplicationTest::avatarPreparationReadsTinyWebp() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned.webp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray bytes = QByteArray::fromHex(
        "524946461e000000574542505650384c110000002f0fc0020007d0b1b6b4b1ff8188e87f0000");
    QCOMPARE(file.write(bytes), qint64(38));
    file.close();
    const QByteArray prepared = RemoteIMApplication::prepareAvatarJpeg(path);
    QVERIFY(!prepared.isEmpty());
    const QImage image = QImage::fromData(prepared, "JPEG");
    QCOMPARE(image.size(), QSize(512, 512));
    const QColor center = image.pixelColor(256, 256);
    QVERIFY(qAbs(center.red() - 45) <= 3);
    QVERIFY(qAbs(center.green() - 99) <= 3);
    QVERIFY(qAbs(center.blue() - 141) <= 3);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), bytes);
}

void RemoteIMApplicationTest::avatarPreparationPreservesHundredMegapixelPolicy() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-100mp.png"));
    {
        QImage gray(10000, 10000, QImage::Format_Grayscale8);
        QVERIFY(!gray.isNull());
        gray.fill(QColor(127, 127, 127));
        QVERIFY(gray.save(path, "PNG"));
    }
    const QByteArray prepared = RemoteIMApplication::prepareAvatarJpeg(path);
    QVERIFY(!prepared.isEmpty());
    const QImage image = QImage::fromData(prepared, "JPEG");
    QCOMPARE(image.size(), QSize(512, 512));
    const QColor center = image.pixelColor(256, 256);
    QVERIFY(qAbs(center.red() - 127) <= 3);
    QVERIFY(qAbs(center.green() - 127) <= 3);
    QVERIFY(qAbs(center.blue() - 127) <= 3);
}

void RemoteIMApplicationTest::avatarUpdateRejectsCanceledOrInvalidAccountBeforeSdk() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto *fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.setAccountProfileProvider([] {
        return RemoteIMApplication::AccountProfile{
            true, QStringLiteral("public-account"), QStringLiteral("owner"), {}, {}, {}};
    });
    app.setAvatarAccessProvider([] {
        return RemoteIMApplication::AvatarAccess{
            QStringLiteral("public-account"), QStringLiteral("other-owner"),
            QStringLiteral("test-generation"), QStringLiteral("invalid-local-fixture"),
            QStringLiteral("test-token")};
    });
    app.connectToService(123456, QStringLiteral("test-sig"));
    bool finished = false;
    app.updateAvatar(QStringLiteral("missing.png"), {}, [&](const auto &result) {
        finished = true;
        QVERIFY(!result.updated);
        QCOMPARE(result.errorCode, QStringLiteral("not_authenticated"));
    });
    QVERIFY(finished);
    app.setAvatarAccessProvider([] {
        return RemoteIMApplication::AvatarAccess{
            QStringLiteral("public-account"), QStringLiteral("owner"),
            QStringLiteral("test-generation"), QStringLiteral("invalid-local-fixture"),
            QStringLiteral("test-token")};
    });
    finished = false;
    app.updateAvatar(QStringLiteral("missing.png"), std::make_shared<std::atomic_bool>(true),
                     [&](const auto &result) {
                         finished = true;
                         QVERIFY(!result.updated);
                         QCOMPARE(result.errorCode, QStringLiteral("canceled"));
                     });
    QVERIFY(finished);
    finished = false;
    app.updateAvatar(QStringLiteral("missing.png"), {}, [&](const auto &result) {
        finished = true;
        QVERIFY(!result.updated);
        QCOMPARE(result.errorCode, QStringLiteral("invalid_image"));
    });
    QTRY_VERIFY(finished);
    QVERIFY(fake->lastAvatarUrl().isEmpty());
}

void RemoteIMApplicationTest::preparedLocalGroupHistoryCannotReviveChangedOwner_data() {
    QTest::addColumn<bool>("membership");
    QTest::newRow("account-changed") << false;
    QTest::newRow("membership-removed") << true;
}
void RemoteIMApplicationTest::preparedLocalGroupHistoryCannotReviveChangedOwner() {
    QFETCH(bool, membership);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-prepared-group.db"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMGroup group;
    fake->createGroup(QStringLiteral("Owned group"), {QStringLiteral("friend")},
                      [&](bool ok, const QString&, const auto& value) { QVERIFY(ok); group = value; });
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.upsertGroup(group));
        for (int index = 1; index <= 25; ++index) {
            RemoteIMGroupMessage row;
            row.id = QStringLiteral("owned-row-%1").arg(index, 4, 10, QLatin1Char('0'));
            row.groupId = group.groupId;
            row.senderId = QStringLiteral("friend");
            row.text = QStringLiteral("Owned persisted row");
            row.createdAtMillis = index;
            row.sequence = index;
            QVERIFY(database.insertGroupMessageIfAbsent(row));
        }
    }
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, QStringLiteral("owned-fake-signature"));
    QTRY_COMPARE(app.groupMessages(group.groupId).size(), 20);
    auto* pool = app.findChild<QThreadPool*>();
    QVERIFY(pool);
    pool->setMaxThreadCount(1);
    QSemaphore entered, release;
    pool->start([&] { entered.release(); release.acquire(); });
    const auto finish = qScopeGuard([&] {
        release.release();
        for (auto* ownedPool : app.findChildren<QThreadPool*>()) ownedPool->waitForDone();
    });
    QVERIFY(entered.tryAcquire(1, 2000));
    bool done = false;
    int count = -1;
    QString error;
    app.loadEarlierGroupMessages(group.groupId, [&](int rows, const QString& value) {
        count = rows; error = value; done = true;
    });
    release.release();
    QVERIFY(pool->waitForDone(2000));
    QVERIFY(!done); // the actual local DTO is prepared; owner completion is queued
    if (membership) {
        fake->removeGroupForTest(group.groupId);
        app.refreshGroups();
        QTRY_VERIFY(app.groups().isEmpty());
    } else {
        app.setAccountProfileProvider(
            [] { return RemoteIMApplication::AccountProfile{true, "new-account", "owner", {}, {}, {}}; });
    }
    QTRY_VERIFY(done);
    QCOMPARE(count, 0);
    QCOMPARE(error, QStringLiteral("identity_changed"));
    QCOMPARE(app.groupMessages(group.groupId).size(), membership ? 0 : 20);
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    LocalMessageDatabase database(path);
    QCOMPARE(database.groupMessageCount(group.groupId), 25);
}

void RemoteIMApplicationTest::groupChatIsSeparateFromDirectMessagesAndSurvivesRestart() {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("messages.sqlite"));
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fake = client.get();
        RemoteIMApplication app(QStringLiteral("owner"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(path));
        app.connectToService(123456, QStringLiteral("sig"));
        app.addContact(QStringLiteral("friend-a"), QStringLiteral("Friend A"));
        RemoteIMGroup created;
        app.createGroup(QStringLiteral("Project group"), {QStringLiteral("friend-a")},
                        [&](bool ok, const QString&, const RemoteIMGroup& group) {
            QVERIFY(ok);
            created = group;
        });
        QTRY_VERIFY(!created.groupId.isEmpty());
        QCOMPARE(app.groups().size(), 1);
        QCOMPARE(app.selectedGroupId(), created.groupId);
        QVERIFY(app.sendGroupText(created.groupId, QStringLiteral("hello group")));
        QTRY_COMPARE(fake->lastGroupId(), created.groupId);
        QCOMPARE(fake->lastGroupText(), QStringLiteral("hello group"));
        fake->emitIncomingGroupText(created.groupId, QStringLiteral("friend-a"),
                                    QStringLiteral("reply"), QStringLiteral("remote-reply#0"));
        QTRY_COMPARE(app.groupMessages(created.groupId).size(), 2);
        QVERIFY(app.chatState().messagesWith(QStringLiteral("friend-a")).isEmpty());
        const auto contacts = app.chatState().contacts();
        QVERIFY(std::none_of(contacts.cbegin(), contacts.cend(),
            [&](const RemoteIMContact& contact) { return contact.userId == created.groupId; }));
        QCOMPARE(app.groupUnreadCount(created.groupId), 0);
        app.clearSelectedGroup();
        fake->emitIncomingGroupText(created.groupId, QStringLiteral("friend-a"),
                                    QStringLiteral("second reply"), QStringLiteral("remote-reply-2#0"));
        QTRY_COMPARE(app.groupUnreadCount(created.groupId), 1);
        app.selectGroup(created.groupId);
        QCOMPARE(app.groupUnreadCount(created.groupId), 0);
    }
    RemoteIMApplication reopened(QStringLiteral("owner"), std::make_unique<FakeRemoteIMClient>(),
                                 std::make_unique<LocalMessageDatabase>(path));
    QTRY_VERIFY(reopened.localMetadataReady());
    QCOMPARE(reopened.groups().size(), 1);
    QTRY_COMPARE(reopened.groupMessages(reopened.groups().first().groupId).size(), 3);
    QVERIFY(reopened.chatState().messages().isEmpty());
}

void RemoteIMApplicationTest::membershipRemovalHidesGroupWithoutErasingHistory() {
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("group.sqlite"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, QStringLiteral("sig"));
    app.addContact(QStringLiteral("friend"), QStringLiteral("Friend"));
    RemoteIMGroup created;
    app.createGroup(QStringLiteral("Team"), {QStringLiteral("friend")},
                    [&](bool ok, const QString&, const RemoteIMGroup& group) {
        QVERIFY(ok);
        created = group;
    });
    QTRY_VERIFY(!created.groupId.isEmpty());
    app.clearSelectedGroup();
    emit fake->groupUnreadReceived(created.groupId, 2);
    emit fake->groupsReceived({RemoteIMGroup{created.groupId, created.name, 2, false, 0}});
    QCOMPARE(app.groupUnreadCount(created.groupId), 2);
    app.selectGroup(created.groupId);
    QCOMPARE(app.groupUnreadCount(created.groupId), 0);
    QCOMPARE(fake->lastMarkedGroupId(), created.groupId);
    fake->emitIncomingGroupText(created.groupId, QStringLiteral("friend"),
                                QStringLiteral("archive me"), QStringLiteral("stable-group-message#0"));
    QTRY_COMPARE(app.groupMessages(created.groupId).size(), 1);
    fake->removeGroupForTest(created.groupId);
    QTRY_VERIFY(app.groups().isEmpty());
    QCOMPARE(app.selectedGroupId(), QString());
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.groupMessageCount(created.groupId), 1);
}

void RemoteIMApplicationTest::selfEchoBeforeAckWithClockSkewKeepsOneGroupMessage() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.connectToService(123456, QStringLiteral("sig"));
    app.addContact(QStringLiteral("friend"), QStringLiteral("Friend"));
    RemoteIMGroup group;
    app.createGroup(QStringLiteral("Team"), {QStringLiteral("friend")},
                    [&](bool ok, const QString&, const RemoteIMGroup& created) {
        QVERIFY(ok);
        group = created;
    });
    QTRY_VERIFY(!group.groupId.isEmpty());
    emit fake->groupsReceived({RemoteIMGroup{group.groupId, group.name, 2, true}});
    QVERIFY(app.groups().first().pendingActivation);
    fake->deferNextSend();
    QVERIFY(app.sendGroupText(group.groupId, QStringLiteral("activate")));
    QCOMPARE(app.groupMessages(group.groupId).size(), 1);
    RemoteIMGroupMessage echo;
    echo.id = QStringLiteral("fake-remote-1#0");
    echo.groupId = group.groupId;
    echo.senderId = QStringLiteral("owner");
    echo.text = QStringLiteral("activate");
    echo.createdAtMillis = QDateTime::currentMSecsSinceEpoch() + 60000;
    echo.sequence = 77;
    echo.fromSelf = true;
    emit fake->groupMessagesReceived({echo}, true);
    QCOMPARE(app.groupMessages(group.groupId).size(), 2);
    fake->finishDeferredSend();
    QTRY_COMPARE(app.groupMessages(group.groupId).size(), 1);
    const auto result = app.groupMessages(group.groupId).first();
    QCOMPARE(result.id, echo.id);
    QCOMPARE(result.sequence, echo.sequence);
    QVERIFY(!result.pending);
    QVERIFY(!app.groups().first().pendingActivation);
}

void RemoteIMApplicationTest::mixedLocalAndServerGroupSequencesHaveStableOrder() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    emit fake->groupsReceived({RemoteIMGroup{QStringLiteral("group"), QStringLiteral("Group"), 3}});
    const RemoteIMGroupMessage sequenceOne{
        QStringLiteral("z"), QStringLiteral("group"), QStringLiteral("a"),
        QStringLiteral("one"), 1000, 1};
    const RemoteIMGroupMessage sequenceTwo{
        QStringLiteral("a"), QStringLiteral("group"), QStringLiteral("b"),
        QStringLiteral("two"), 1000, 2};
    const RemoteIMGroupMessage noSequence{
        QStringLiteral("m"), QStringLiteral("group"), QStringLiteral("owner"),
        QStringLiteral("local"), 1000, 0, true, true};
    emit fake->groupMessagesReceived({sequenceOne, sequenceTwo, noSequence}, false);
    const auto messages = app.groupMessages(QStringLiteral("group"));
    QCOMPARE(messages.size(), 3);
    QCOMPARE(messages.at(0).id, QStringLiteral("m"));
    QCOMPARE(messages.at(1).id, QStringLiteral("z"));
    QCOMPARE(messages.at(2).id, QStringLiteral("a"));
}

void RemoteIMApplicationTest::groupUnreadAndPreviewArriveBeforeLazyHistoryAndClearOnOpen() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.connectToService(123456, QStringLiteral("sig"));
    const QString id = QStringLiteral("@TGS#new");
    const RemoteIMGroupMessage preview{QStringLiteral("sdk-preview#0"), id,
        QStringLiteral("friend"), QStringLiteral("offline message"), 1700000000000LL, 1};
    emit fake->groupUnreadReceived(id, 2);
    emit fake->groupMessagesReceived({preview}, false);
    emit fake->groupsReceived({RemoteIMGroup{id, QStringLiteral("New group"), 3, false, 0}});
    QCOMPARE(app.groupUnreadCount(id), 2);
    QCOMPARE(app.groupMessages(id).size(), 1);
    QCOMPARE(app.groupMessages(id).first().text, QStringLiteral("offline message"));
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    QVERIFY(!app.hasLoadedGroupHistory(id));
    app.selectGroup(id);
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
    QCOMPARE(fake->lastMarkedGroupId(), id);
    QCOMPARE(app.groupUnreadCount(id), 0);
}

void RemoteIMApplicationTest::friendRequestWaitsForRemoteAcceptance() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.setFriendAccountResolver([](const QString& phone,
                                    RemoteIMApplication::FriendAccountResolution completion) {
        QCOMPARE(phone, QStringLiteral("+8613900000002"));
        completion(QStringLiteral("peer"), {});
    });
    QSignalSpy sent(&app, &RemoteIMApplication::friendRequestSent);
    app.requestFriend(QStringLiteral("+86 13900000002"), QStringLiteral("Peer"));
    QTRY_COMPARE(sent.size(), 1);
    QCOMPARE(fake->lastFriendRequestId(), QStringLiteral("peer"));
    QVERIFY(app.chatState().contacts().isEmpty());
    emit fake->contactsReceived({RemoteIMContact{QStringLiteral("peer"), QStringLiteral("Peer")}});
    QTRY_COMPARE(app.chatState().contacts().size(), 1);
}

void RemoteIMApplicationTest::maiChatFriendListFiltersHistoryAndDeletionKeepsMessages() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("friend-im"), QStringLiteral("Friend"));
    app.addContact(QStringLiteral("ghost-im"), QStringLiteral("Past chat"));
    app.selectPeer(QStringLiteral("friend-im"));
    app.sendText(QStringLiteral("hello"));
    RemoteIMApplication::AccountFriendOperations operations;
    operations.list = [](auto completion) {
        completion({RemoteIMApplication::AccountFriend{
            QStringLiteral("m_friend"), QStringLiteral("好友昵称"),
            QStringLiteral("friend-im")}}, {});
    };
    QString requestedAccount;
    operations.send = [&requestedAccount](const QString& account, RemoteIMCompletion completion) {
        requestedAccount = account;
        completion(true, {});
    };
    operations.remove = [](const QString& account, RemoteIMCompletion completion) {
        QCOMPARE(account, QStringLiteral("m_friend"));
        completion(true, {});
    };
    app.setAccountFriendOperations(std::move(operations));
    QTRY_VERIFY(app.isAcceptedFriend(QStringLiteral("friend-im")));
    QCOMPARE(app.chatState().contacts().first().displayName, QStringLiteral("好友昵称"));
    emit fake->contactsReceived({RemoteIMContact{
        QStringLiteral("friend-im"), QStringLiteral("旧 IM 昵称")}});
    QCOMPARE(app.chatState().contacts().first().displayName, QStringLiteral("好友昵称"));
    QVERIFY(!app.isAcceptedFriend(QStringLiteral("ghost-im")));
    app.requestFriend(QStringLiteral("m_other"), {});
    QCOMPARE(requestedAccount, QStringLiteral("m_other"));
    QVERIFY(fake->lastFriendRequestId().isEmpty());
    app.deleteContact(QStringLiteral("friend-im"));
    QVERIFY(!app.isAcceptedFriend(QStringLiteral("friend-im")));
    QCOMPARE(app.chatState().contacts().size(), 2);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("friend-im")).size(), 1);
}

void RemoteIMApplicationTest::activityIsIndependentFromContentAndExplicitStopClosesIt() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Peer"));
    QSignalSpy changed(&app, &RemoteIMApplication::activityChanged);
    RemoteIMActivitySignal signal{QStringLiteral("run-1"), RemoteIMActivityKind::MachineThinking,
                                  true, 1000, 1};
    emit fake->activityReceived(QStringLiteral("peer"), signal);
    QCOMPARE(app.activityForPeer(QStringLiteral("peer")).activityId, QStringLiteral("run-1"));
    QVERIFY(app.chatState().messagesWith(QStringLiteral("peer")).isEmpty());
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("peer")), 0);
    signal.sequence = 2;
    emit fake->activityReceived(QStringLiteral("peer"), signal);
    QCOMPARE(changed.size(), 1); // Heartbeats must not cause UI rebuilds.
    emit fake->activityReceived(QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("old-run"), RemoteIMActivityKind::HumanTyping, false, 1000, 3});
    QTRY_VERIFY_WITH_TIMEOUT(app.activityForPeer(QStringLiteral("peer")).activityId.isEmpty(), 1800);
    signal.activityId = QStringLiteral("run-2");
    emit fake->activityReceived(QStringLiteral("peer"), signal);
    emit fake->incomingText(QStringLiteral("peer"), QStringLiteral("answer"));
    QCOMPARE(app.activityForPeer(QStringLiteral("peer")).activityId, QStringLiteral("run-2"));
    signal.sequence = 3;
    emit fake->activityReceived(QStringLiteral("peer"), signal);
    QCOMPARE(app.activityForPeer(QStringLiteral("peer")).activityId, QStringLiteral("run-2"));
    emit fake->activityReceived(QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("run-2"), RemoteIMActivityKind::MachineThinking,
                               false, 1000, 2});
    QCOMPARE(app.activityForPeer(QStringLiteral("peer")).activityId, QStringLiteral("run-2"));
    emit fake->activityReceived(QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("run-2"), RemoteIMActivityKind::MachineThinking,
                               false, 1000, 4});
    QVERIFY(app.activityForPeer(QStringLiteral("peer")).activityId.isEmpty());
    signal.sequence = 5;
    emit fake->activityReceived(QStringLiteral("peer"), signal);
    QVERIFY(app.activityForPeer(QStringLiteral("peer")).activityId.isEmpty());
}

void RemoteIMApplicationTest::sendsTextThroughClientAndMarksSent() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    QSignalSpy stateSpy(&app, &RemoteIMApplication::stateChanged);

    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.sendText(QStringLiteral("hello"));

    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastText(), QStringLiteral("hello"));
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
    QVERIFY(stateSpy.count() >= 2);
}

void RemoteIMApplicationTest::disconnectsActiveImOnAccountExit() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.connectToService(1600148979, QStringLiteral("server-signed-user-sig"));
    QVERIFY(app.isConnected());
    QCOMPARE(fake->connectedUserId(), QStringLiteral("desktop-user"));

    bool completed = false;
    app.disconnectFromService([&completed](bool ok, const QString&) {
        completed = ok;
    });
    QVERIFY(completed);
    QVERIFY(!app.isConnected());
    QVERIFY(fake->connectedUserId().isEmpty());
}

void RemoteIMApplicationTest::sendsTextToExplicitPeerWithoutChangingSelection() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("selected"), QStringLiteral("Selected"));
    app.addContact(QStringLiteral("target"), QStringLiteral("Target"));
    app.selectPeer(QStringLiteral("selected"));

    QVERIFY(app.sendTextTo(QStringLiteral("target"), QStringLiteral("hello target")));

    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("selected"));
    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("target"));
    QCOMPARE(fakeClient->lastText(), QStringLiteral("hello target"));
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("target")).size(), 1);
    QVERIFY(app.chatState().messagesWith(QStringLiteral("selected")).isEmpty());
}

void RemoteIMApplicationTest::sendsStructuredApprovalDecisionAndMarksSent() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));

    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.sendApprovalDecision(
        QStringLiteral("approval-desktop-1"),
        RemoteIMApprovalAction::ApprovePrefix);

    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastApprovalToken(), QStringLiteral("approval-desktop-1"));
    QCOMPARE(fakeClient->lastApprovalAction(), RemoteIMApprovalAction::ApprovePrefix);
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().text, QStringLiteral("审批操作：同意并记住"));
    QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
    QVERIFY(messages.first().hasApprovalDecision);
    QCOMPARE(messages.first().approvalDecision.token, QStringLiteral("approval-desktop-1"));
    QCOMPARE(messages.first().approvalDecision.action, RemoteIMApprovalAction::ApprovePrefix);
}

void RemoteIMApplicationTest::voiceStaysInSelectedConversation() {
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>());
    app.connectToService(123456, "test-sig");
    app.addContact("phone-user", "iPhone");
    app.selectPeer("phone-user");
    QTemporaryDir dir;
    QFile voice(dir.filePath("studio-voice-3s.m4a"));
    QVERIFY(voice.open(QIODevice::WriteOnly));
    voice.write("fixture");
    voice.close();
    QVERIFY(!app.sendVoiceTo("other", voice.fileName(), 3));
    QVERIFY(!app.sendVoiceTo("phone-user", voice.fileName(), 0));
    QVERIFY(app.sendVoiceTo("phone-user", voice.fileName(), 3));
    const auto rows = app.chatState().messagesWith("phone-user");
    QCOMPARE(rows.size(), 1);
    QVERIFY(rows.first().hasVoice && !rows.first().hasFile);
    QCOMPARE(rows.first().voice.durationSeconds, 3);
    QCOMPARE(rows.first().voice.localPath, voice.fileName());
    QCOMPARE(rows.first().status, RemoteIMMessageStatus::Sent);
}

void RemoteIMApplicationTest::sendsFileThroughClientAndMarksSent() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));

    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString filePath = dir.filePath(QStringLiteral("report.md"));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("# hello");
    file.close();

    app.sendFile(filePath);

    QCOMPARE(fakeClient->lastFilePeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastFilePath(), filePath);
    QCOMPARE(fakeClient->lastFileName(), QStringLiteral("report.md"));
    QVERIFY(fakeClient->lastCaption().isEmpty());
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QVERIFY(messages.first().hasFile);
    QCOMPARE(messages.first().file.fileName, QStringLiteral("report.md"));
    QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
}

namespace {

void appendU32(QByteArray& out, quint32 value) {
    out.append(static_cast<char>((value >> 24) & 0xFF));
    out.append(static_cast<char>((value >> 16) & 0xFF));
    out.append(static_cast<char>((value >> 8) & 0xFF));
    out.append(static_cast<char>(value & 0xFF));
}

QByteArray box(const char* type, const QByteArray& content) {
    QByteArray out;
    appendU32(out, static_cast<quint32>(8 + content.size()));
    out.append(type, 4);
    out.append(content);
    return out;
}

// 一个最小但结构正确的 mp4：只有 moov/mvhd + moov/trak/tkhd，够解出时长和尺寸。
QByteArray minimalMp4(quint32 timescale, quint32 duration, quint32 width, quint32 height) {
    QByteArray mvhd;
    appendU32(mvhd, 0);
    appendU32(mvhd, 0);
    appendU32(mvhd, 0);
    appendU32(mvhd, timescale);
    appendU32(mvhd, duration);
    appendU32(mvhd, 0x00010000);

    QByteArray tkhd;
    appendU32(tkhd, 0);
    for (int i = 0; i < 5; ++i) appendU32(tkhd, 0);
    for (int i = 0; i < 2; ++i) appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0x00010000);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0x00010000);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0);
    appendU32(tkhd, 0x40000000);
    appendU32(tkhd, width << 16);
    appendU32(tkhd, height << 16);

    QByteArray ftypContent;
    ftypContent.append("isom", 4);
    appendU32(ftypContent, 512);
    ftypContent.append("isomiso2avc1mp41", 16);

    return box("ftyp", ftypContent) + box("moov", box("mvhd", mvhd) + box("trak", box("tkhd", tkhd)));
}

QString writeVideo(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) return QString();
    file.write(bytes);
    file.close();
    return path;
}

}  // namespace

void RemoteIMApplicationTest::sendsVideoWithParsedMetadataAndGeneratedCover() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));

    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // 用 960x540（小于封面 1080 的最长边上限），封面尺寸才应当与画面尺寸一一对应。
    const QByteArray bytes = minimalMp4(600, 600 * 9, 960, 540);
    const QString videoPath =
        writeVideo(dir.filePath(QStringLiteral("screen-record.mp4")), bytes);
    QVERIFY(!videoPath.isEmpty());

    app.sendVideo(videoPath, QStringLiteral("录屏在这"));
    QCOMPARE(fakeClient->lastCaption(), QStringLiteral("录屏在这"));
    QVERIFY(fakeClient->lastTextPeerId().isEmpty());

    QCOMPARE(fakeClient->lastVideoPeerId(), QStringLiteral("phone-user"));
    const RemoteIMVideoPayload sent = fakeClient->lastVideo();
    // SDK 的九个必填字段必须全部备齐，否则对端收到的是一条打不开的空视频。
    QVERIFY(sent.isValid());
    QCOMPARE(sent.videoPath, videoPath);
    QCOMPARE(sent.videoType, QStringLiteral("mp4"));
    QCOMPARE(sent.videoSizeBytes, qint64(bytes.size()));
    QCOMPARE(sent.durationSeconds, 9);
    QVERIFY(QFileInfo::exists(sent.coverPath));
    QVERIFY(sent.coverSizeBytes > 0);
    QCOMPARE(sent.coverWidth, 960);
    QCOMPARE(sent.coverHeight, 540);

    // 本地回显是真正的视频附件：气泡据此显示封面 + 时长并支持点击播放。
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& echoed = messages.first();
    QVERIFY(echoed.hasVideo);
    QVERIFY(!echoed.hasFile);
    QCOMPARE(echoed.video.localPath, videoPath);
    QCOMPARE(echoed.video.fileName, QStringLiteral("screen-record.mp4"));
    QCOMPARE(echoed.video.durationSeconds, 9);
    QCOMPARE(echoed.video.sizeBytes, qint64(bytes.size()));
    // 封面路径必须落到回显里，否则气泡只能画一块黑底。
    QCOMPARE(echoed.video.coverPath, sent.coverPath);
    QVERIFY(QFileInfo::exists(echoed.video.coverPath));
    QCOMPARE(echoed.text, QStringLiteral("录屏在这"));
    QCOMPARE(echoed.status, RemoteIMMessageStatus::Sent);
}

void RemoteIMApplicationTest::refusesUnsupportedVideoContainers() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    QSignalSpy errorSpy(&app, &RemoteIMApplication::errorMessage);

    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // mkv 之类 IM 各端播不了的容器要在本端就拦下，别等传完 100MB 再被服务端打回。
    const QString videoPath = writeVideo(dir.filePath(QStringLiteral("clip.mkv")),
                                         minimalMp4(600, 600, 640, 360));
    QVERIFY(!videoPath.isEmpty());

    app.sendVideo(videoPath);

    QCOMPARE(errorSpy.count(), 1);
    QVERIFY(fakeClient->lastVideoPeerId().isEmpty());
    QVERIFY(app.chatState().messagesWith(QStringLiteral("phone-user")).isEmpty());
}

void RemoteIMApplicationTest::receivesIncomingTextIntoSelectedConversation() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));

    fakeClient->emitIncomingText(QStringLiteral("phone-user"), QStringLiteral("from phone"));

    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().text, QStringLiteral("from phone"));
    QCOMPARE(messages.first().direction, RemoteIMMessageDirection::Incoming);
}

void RemoteIMApplicationTest::deletesContactThroughClientAfterRemoteSuccess() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("remove me"));

    app.deleteContact(QStringLiteral(" phone-user "));

    QCOMPARE(fakeClient->lastDeletedContactId(), QStringLiteral("phone-user"));
    QVERIFY(app.chatState().contacts().isEmpty());
    QVERIFY(app.chatState().messagesWith(QStringLiteral("phone-user")).isEmpty());
}

void RemoteIMApplicationTest::keepsContactWhenRemoteDeletionFails() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    fakeClient->failNext(QStringLiteral("network failed"));
    QSignalSpy errorSpy(&app, &RemoteIMApplication::errorMessage);

    app.deleteContact(QStringLiteral("phone-user"));

    QCOMPARE(app.chatState().contacts().size(), 1);
    QCOMPARE(errorSpy.count(), 1);
    QCOMPARE(errorSpy.takeFirst().at(0).toString(), QStringLiteral("network failed"));
}

void RemoteIMApplicationTest::persistsMessagesAcrossRestart() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fakeClient = client.get();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(dbPath));
        app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
        app.sendText(QStringLiteral("hello"));
        fakeClient->emitIncomingText(QStringLiteral("phone-user"), QStringLiteral("from phone"));
    }

    // 重启：新 app + 同一库文件，历史（含消息状态）应完整恢复。
    RemoteIMApplication restarted(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>(),
                                  std::make_unique<LocalMessageDatabase>(dbPath));
    restarted.selectPeer(QStringLiteral("phone-user"));
    QTRY_COMPARE(restarted.chatState().messageCountWith(QStringLiteral("phone-user")), 2);
    const QList<RemoteIMMessage> messages = restarted.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 2);
    const auto sent = std::find_if(messages.cbegin(), messages.cend(), [](const RemoteIMMessage& message) {
        return message.text == QStringLiteral("hello");
    });
    const auto received = std::find_if(messages.cbegin(), messages.cend(), [](const RemoteIMMessage& message) {
        return message.text == QStringLiteral("from phone");
    });
    QVERIFY(sent != messages.cend());
    QVERIFY(received != messages.cend());
    QCOMPARE(sent->status, RemoteIMMessageStatus::Sent);
    QCOMPARE(restarted.chatState().contacts().size(), 1);
}

void RemoteIMApplicationTest::mergesRoamingMessagesWithoutDuplicates() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");

    RemoteIMMessage roamed;
    roamed.id = QStringLiteral("sdk-100#0");
    roamed.fromUserId = QStringLiteral("phone-user");
    roamed.toUserId = QStringLiteral("desktop-user");
    roamed.direction = RemoteIMMessageDirection::Incoming;
    roamed.status = RemoteIMMessageStatus::Received;
    roamed.createdAtMillis = 1000;
    roamed.text = QStringLiteral("roamed once");

    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fakeClient = client.get();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(dbPath));
        // 同一条 SDK 消息重复投递（实时 + 漫游），按 id 只展示一次。
        emit fakeClient->messagesReceived({roamed});
        emit fakeClient->messagesReceived({roamed});
        QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 1);
    }

    // 重启后 SDK 再次漫游同一条消息：本地库已有，不重复。
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication restarted(QStringLiteral("desktop-user"), std::move(client),
                                  std::make_unique<LocalMessageDatabase>(dbPath));
    emit fakeClient->messagesReceived({roamed});
    QTRY_COMPARE(restarted.chatState().messagesWith(QStringLiteral("phone-user")).size(), 1);
}

void RemoteIMApplicationTest::cascadesLocalHistoryOnContactDeletion() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fakeClient = client.get();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(dbPath));
        fakeClient->emitIncomingText(QStringLiteral("phone-user"), QStringLiteral("remove me"));
        app.deleteContact(QStringLiteral("phone-user"));
    }

    RemoteIMApplication restarted(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>(),
                                  std::make_unique<LocalMessageDatabase>(dbPath));
    QTRY_VERIFY(restarted.localMetadataReady());
    QVERIFY(restarted.chatState().messagesWith(QStringLiteral("phone-user")).isEmpty());
    QVERIFY(restarted.chatState().contacts().isEmpty());
}

void RemoteIMApplicationTest::adoptsSentRemoteIdSoRoamingDoesNotDuplicate() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");
    QString adoptedId;
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(dbPath));
        app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
        app.sendText(QStringLiteral("hello"));
        QTRY_VERIFY(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id.startsWith(QStringLiteral("fake-remote-")));
        const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
        QCOMPARE(messages.size(), 1);
        adoptedId = messages.first().id;
        // Fake 客户端回执 fake-remote-<n>#0：临时 UUID 已被替换成稳定 id。
        QVERIFY(adoptedId.startsWith(QStringLiteral("fake-remote-")));
        QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
    }

    // 重启后 SDK 漫游重投同一条已发消息（相同稳定 id）：不重复显示。
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication restarted(QStringLiteral("desktop-user"), std::move(client),
                                  std::make_unique<LocalMessageDatabase>(dbPath));
    RemoteIMMessage roamed;
    roamed.id = adoptedId;
    roamed.fromUserId = QStringLiteral("desktop-user");
    roamed.toUserId = QStringLiteral("phone-user");
    roamed.direction = RemoteIMMessageDirection::Outgoing;
    roamed.status = RemoteIMMessageStatus::Sent;
    roamed.createdAtMillis = 1;
    roamed.text = QStringLiteral("hello");
    emit fakeClient->messagesReceived({roamed});
    QTRY_COMPARE(restarted.chatState().messagesWith(QStringLiteral("phone-user")).size(), 1);
}

void RemoteIMApplicationTest::loadsRecentPageOnStartAndPagesEarlier() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");
    {
        LocalMessageDatabase db(dbPath);
        for (const QString& peer : {QStringLiteral("phone-user"), QStringLiteral("background-user")}) {
            db.upsertContact(RemoteIMContact{peer, peer});
            const int count = peer == QStringLiteral("phone-user") ? 450 : 60;
            for (int i = 1; i <= count; ++i) {
                RemoteIMMessage message;
                message.id = peer + QStringLiteral("-m%1").arg(i);
                message.fromUserId = peer;
                message.toUserId = QStringLiteral("desktop-user");
                message.direction = RemoteIMMessageDirection::Incoming;
                message.status = RemoteIMMessageStatus::Received;
                message.createdAtMillis = i;
                message.text = QStringLiteral("msg-%1").arg(i);
                QVERIFY(db.insertMessageIfAbsent(message, peer));
            }
        }
    }

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(dbPath));
    // 最近会话在原读取池预热最多150条；选择只投影已有数据，旧页仍按40条续读。
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 150);
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("background-user")).size(), 60);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id,
             QStringLiteral("phone-user-m301"));
    QVERIFY(app.hasEarlierMessages(QStringLiteral("phone-user")));

    app.selectPeer(QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 150);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id,
             QStringLiteral("phone-user-m301"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("background-user")).size(), 60);
    // 漫游重复最后一条不增加消息；反复切换复用已加载页，不叠加或重置历史。
    const RemoteIMMessage last = app.chatState().messagesWith(QStringLiteral("phone-user")).last();
    emit fakeClient->messagesReceived({last});
    app.selectPeer(QStringLiteral("background-user"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("background-user")).size(), 60);
    app.selectPeer(QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 150);

    int total = 150;
    while (app.hasEarlierMessages(QStringLiteral("phone-user"))) {
        const int loaded = loadHistoryForTest(app, QStringLiteral("phone-user"));
        QVERIFY(loaded > 0 && loaded <= 40);
        total += loaded;
        QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), total);
    }
    QCOMPARE(total, 450);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id,
             QStringLiteral("phone-user-m1"));
    QCOMPARE(loadHistoryForTest(app, QStringLiteral("phone-user")), 0);
    app.selectPeer(QStringLiteral("background-user"));
    app.selectPeer(QStringLiteral("phone-user"));
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 450);
}

void RemoteIMApplicationTest::initialRoamingSelectionLoadsRecentLocalPage() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("messages.db"));
    QVERIFY(seedPagedHistory(path));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_VERIFY(app.localMetadataReady());
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 85);
    const auto preview = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(preview.size(), 85);
    emit fake->messagesReceived(preview);
    QTRY_COMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 85);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id, QStringLiteral("m1"));
}

void RemoteIMApplicationTest::historyPreparationKeepsTheUiResponsiveAndRejectsAClearedPage() {
    QTemporaryDir directory;
    const QString path = directory.filePath("async-history.db");
    QVERIFY(seedPagedHistory(path));
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    auto* pool = app.findChild<QThreadPool*>();
    QVERIFY(pool);
    pool->setMaxThreadCount(1);
    HistoryOpenProbe opens(path);
    QVERIFY(opens.registered);
    auto gate = std::make_shared<QSemaphore>();
    auto started = std::make_shared<std::atomic_bool>(false);
    auto blocked = QtConcurrent::run(pool, [gate, started] {
        started->store(true);
        gate->acquire();
    });
    const auto releaseOnFailure = qScopeGuard([&] {
        gate->release();
        // Startup and clear also own persistence sessions now. Their SQLite
        // handles must close before this stack-owned forwarding VFS disappears.
        for (auto* ownedPool : app.findChildren<QThreadPool*>()) ownedPool->waitForDone();
        opens.report();
    });
    QTRY_VERIFY(started->load());
    bool finished = false;
    QString error;
    QElapsedTimer enqueue;
    enqueue.start();
    app.loadEarlierMessages("phone-user", [&](int, const QString& value) {
        error = value;
        finished = true;
    });
    QVERIFY(enqueue.elapsed() < 40);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    heartbeat.start();
    QTest::qWait(60);
    QVERIFY(ticks >= 3);
    QVERIFY(!finished);  // the queued SQL did not run on this UI thread
    QCOMPARE(opens.ownerOpens.load(), 0);
    gate->release();
    QVERIFY(pool->waitForDone(2000));  // test driver only; do not dispatch the prepared page yet
    opens.report();                    // actual owned xOpen spellings must be visible even on a failed match
    QVERIFY(opens.workerOpens.load() > 0);
    app.clearMessagesWith("phone-user");
    QTRY_VERIFY(finished);
    QCOMPARE(error, QStringLiteral("identity_changed"));
    QCOMPARE(app.chatState().messageCountWith("phone-user"), 0);
    QVERIFY(!app.hasEarlierMessages("phone-user"));
}

void RemoteIMApplicationTest::historyOpenObserverNormalizesOwnedPathSpellings() {
    const QString expected = QStringLiteral("c:/owned/async-history.db");
    QCOMPARE(HistoryOpenProbe::key(QStringLiteral("C:\\Owned\\async-history.db"), true), expected);
    QCOMPARE(HistoryOpenProbe::key(QStringLiteral("file:///C:/Owned/async-history.db"), true), expected);
    QCOMPARE(HistoryOpenProbe::key(QStringLiteral("\\\\?\\C:\\Owned\\async-history.db"), true), expected);
    QVERIFY(HistoryOpenProbe::key(QStringLiteral("C:/other/async-history.db"), true) != expected);
    QVERIFY(HistoryOpenProbe::key(QStringLiteral("/Owned/async-history.db"), false) !=
            HistoryOpenProbe::key(QStringLiteral("/owned/async-history.db"), false));
}

void RemoteIMApplicationTest::startupMetadataUsesWorkerSqlAndKeepsTheOwnerResponsive() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-startup.db"));
    QVERIFY(seedPagedHistory(path));
    OwnedImSqlProbe sql(path);
    auto database = std::make_unique<LocalMessageDatabase>(path);
    HistoryOpenProbe opens(path);
    QVERIFY(opens.registered);
    sql.heldSql = "from contact_groups";
    sql.hold.store(true);
    sql.enabled.store(true);
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(), std::move(database));
    const auto finish = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
        opens.report();
    });
    QCOMPARE(sql.ownerReads.load(), 0);
    QCOMPARE(opens.ownerOpens.load(), 0);
    QTRY_VERIFY(sql.entered.available() > 0);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    QEventLoop loop;
    QTimer::singleShot(60, &loop, &QEventLoop::quit);
    heartbeat.start();
    loop.exec();
    QVERIFY(ticks >= 4);
    QVERIFY(app.chatState().contacts().isEmpty());
    sql.release.release();
    QTRY_COMPARE(app.chatState().messagesWith("phone-user").size(), 85);
    QVERIFY(sql.workerReads.load() > 0);
    QVERIFY(opens.workerOpens.load() > 0);
}

void RemoteIMApplicationTest::privateIngressWaitsForDurabilityAndClearKeepsTheStoreEmpty() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-private-write.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    OwnedImSqlProbe sql(path);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    const auto finish = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    app.connectToService(123456, "owned-unused-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", "Owned peer");
    app.addContact("selected", "Owned selection");
    app.selectPeer("selected");
    QSignalSpy persisted(&app, &RemoteIMApplication::sessionImMessagePersisted);
    QSignalSpy ready(&app, &RemoteIMApplication::sessionImMessageReady);
    QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
    sql.heldSql = "insert or ignore into messages";
    sql.hold.store(true);
    sql.enabled.store(true);
    RemoteIMMessage row;
    row.id = "owned-private-durable";
    row.fromUserId = "peer";
    row.toUserId = "owner";
    row.text = "Owned source bytes";
    row.direction = RemoteIMMessageDirection::Incoming;
    row.createdAtMillis = 1700000000000LL;
    QElapsedTimer elapsed;
    elapsed.start();
    emit fake->liveMessagesReceived({row});
    QVERIFY(elapsed.elapsed() < 40);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QTRY_VERIFY(sql.entered.available() > 0);
    QCOMPARE(persisted.size(), 0);
    QCOMPARE(ready.size(), 0);
    QCOMPARE(incoming.size(), 0);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    QEventLoop loop;
    QTimer::singleShot(60, &loop, &QEventLoop::quit);
    heartbeat.start();
    loop.exec();
    QVERIFY(ticks >= 4);
    app.clearMessagesWith("peer");
    sql.release.release();
    auto* writes = app.findChild<QThreadPool*>(QStringLiteral("messagePersistencePool"));
    QVERIFY(writes);
    QVERIFY(writes->waitForDone(5000));
    QCoreApplication::processEvents();
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    QCOMPARE(app.chatState().unreadCount("peer"), 0);
    QCOMPARE(ready.size(), 0);
    QCOMPARE(incoming.size(), 0);
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.loadRecentMessages("peer", 10).size(), 0);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QVERIFY(sql.workerWrites.load() > 0);
}

void RemoteIMApplicationTest::privateMetadataFenceWaitsForCommitAndRejectsStaleReceipts_data() {
    QTest::addColumn<QString>("scenario");
    QTest::newRow("durable-early-ready-and-duplicate") << QStringLiteral("duplicate");
    QTest::newRow("failed-storage-does-not-announce-ready") << QStringLiteral("reject");
    QTest::newRow("accepted-original-file-rejects-new-owner-ui") << QStringLiteral("owner");
}

void RemoteIMApplicationTest::privateMetadataFenceWaitsForCommitAndRejectsStaleReceipts() {
    QFETCH(QString, scenario);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-metadata-fence.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    OwnedImSqlProbe sql(path);
    auto client = std::make_unique<OwnedMetadataTransport>();
    auto* transport = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    QString account = QStringLiteral("first");
    const auto installProfile = [&] {
        app.setAccountProfileProvider([&] {
            return RemoteIMApplication::AccountProfile{true, account, QStringLiteral("owner"), {}, {}, {}};
        });
    };
    installProfile();
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("peer", "Owned peer");
    app.addContact("selected", "Owned selection");
    const auto cleanup = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    QSignalSpy persisted(&app, &RemoteIMApplication::sessionImMessagePersisted);
    QSignalSpy ready(&app, &RemoteIMApplication::sessionImMessageReady);
    QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
    sql.heldSql = "insert or ignore into messages";
    sql.hold.store(scenario != "reject");
    sql.rejectMessages.store(scenario == "reject");
    sql.enabled.store(true);
    RemoteIMMessage row;
    row.id = "owned-metadata-row";
    row.fromUserId = "peer";
    row.toUserId = "owner";
    row.text = "Owned raw source";
    row.direction = RemoteIMMessageDirection::Incoming;
    row.status = RemoteIMMessageStatus::Received;
    row.createdAtMillis = 1700000000000LL;
    transport->sequence = 1;
    emit transport->liveMessageAnnounced(901, row, 1, 7);
    emit transport->liveMessageReady(901, row); // readiness arrives before commit
    emit transport->liveMessagesReceived({row, row});
    emit transport->liveMetadataBatchFinished(1, true, 7);
    const auto source = app.imHistorySource("peer");
    QVERIFY(source.has_value());
    bool fenced = false;
    bool fenceOk = false;
    app.awaitIMHistoryMetadataFence(*source, {}, [&](bool ok, const QString&) {
        fenced = true;
        fenceOk = ok;
    });
    bool heldFreshFinished = false;
    bool heldFreshOk = false;
    QString heldFreshError;
    QVERIFY(!fenced);
    if (scenario != "reject") {
        QTRY_VERIFY(sql.entered.available() > 0);
        QCOMPARE(persisted.size(), 0);
        QCOMPARE(ready.size(), 0);
        QCOMPARE(incoming.size(), 0);
        QVERIFY(!fenced);
        if (scenario == "owner") {
            account = QStringLiteral("second");
            installProfile();
            const auto heldFreshSource = app.imHistorySource("peer");
            QVERIFY(heldFreshSource.has_value());
            app.awaitIMHistoryMetadataFence(*heldFreshSource, {}, [&](bool ok, const QString& error) {
                heldFreshOk = ok;
                heldFreshError = error;
                heldFreshFinished = true;
            });
            // Process normal owner events while the actual first INSERT is
            // still held. A fresh authority may not skip the accepted write.
            QEventLoop window;
            QTimer::singleShot(60, &window, &QEventLoop::quit);
            window.exec();
            QVERIFY(!heldFreshFinished);
        }
        sql.release.release();
    }
    QTRY_VERIFY(fenced);
    QCOMPARE(fenceOk, scenario == "duplicate");
    if (scenario == "duplicate") {
        QTRY_COMPARE(ready.size(), 1);
        QTRY_COMPARE(incoming.size(), 1);
        QCOMPARE(persisted.size(), 1);
        QVERIFY(persisted.first().at(1).toBool());
        QVERIFY(persisted.first().at(2).toBool());
        QCOMPARE(app.chatState().unreadCount("peer"), 1);
        QCOMPARE(app.chatState().messageCountWith("peer"), 1);
        emit transport->liveMessagesReceived({row});
    } else if (scenario == "reject") {
        QTRY_COMPARE(persisted.size(), 1);
        QVERIFY(!persisted.first().at(1).toBool());
        QCOMPARE(ready.size(), 0);
        QCOMPARE(incoming.size(), 0);
        QCOMPARE(app.chatState().unreadCount("peer"), 0);
    }
    auto* writes = app.findChild<QThreadPool*>(QStringLiteral("messagePersistencePool"));
    QVERIFY(writes);
    QVERIFY(writes->waitForDone(5000));
    QCoreApplication::processEvents();
    if (scenario == "owner") {
        QTRY_VERIFY(heldFreshFinished);
        QVERIFY2(heldFreshOk, qPrintable(heldFreshError));
        QCOMPARE(persisted.size(), 0);
        QCOMPARE(ready.size(), 0);
        QCOMPARE(incoming.size(), 0);
        QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    } else if (scenario == "duplicate") {
        QCOMPARE(incoming.size(), 1);
        QCOMPARE(app.chatState().unreadCount("peer"), 1);
    }
    QCOMPARE(sql.ownerWrites.load(), 0);
    sql.enabled.store(false); // independent inspection is the test driver
    LocalMessageDatabase independent(path);
    QCOMPARE(independent.loadRecentMessages("peer", 10).size(), scenario == "reject" ? 0 : 1);
    if (scenario == "owner") {
        const auto freshSource = app.imHistorySource("peer");
        QVERIFY(freshSource.has_value());
        bool freshFinished = false;
        bool freshOk = false;
        QString freshError;
        app.awaitIMHistoryMetadataFence(*freshSource, {}, [&](bool ok, const QString& error) {
            freshOk = ok;
            freshError = error;
            freshFinished = true;
        });
        QTRY_VERIFY(freshFinished);
        QVERIFY2(freshOk, qPrintable(freshError));
        QCOMPARE(persisted.size(), 0);
        QCOMPARE(ready.size(), 0);
        QCOMPARE(incoming.size(), 0);
        QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    }
}

void RemoteIMApplicationTest::privateSendAckWaitsForDurability_data() {
    QTest::addColumn<bool>("reject");
    QTest::newRow("durable-ack") << false;
    QTest::newRow("storage-failure") << true;
}

void RemoteIMApplicationTest::privateSendAckWaitsForDurability() {
    QFETCH(bool, reject);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-private-send.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    OwnedImSqlProbe sql(path);
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto cleanup = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    app.addContact("peer", "Owned peer");
    sql.heldSql = "insert or ignore into messages";
    sql.hold.store(!reject);
    sql.rejectMessages.store(reject);
    sql.enabled.store(true);
    app.sendText("Owned outgoing bytes");
    QCOMPARE(app.chatState().messagesWith("peer").size(), 1);
    if (!reject) {
        QTRY_VERIFY(sql.entered.available() > 0);
        QCOMPARE(app.chatState().messagesWith("peer").first().status, RemoteIMMessageStatus::Pending);
        QVERIFY(!app.chatState().messagesWith("peer").first().id.startsWith("fake-remote-"));
        sql.release.release();
    }
    QTRY_COMPARE(app.chatState().messagesWith("peer").first().status,
                 reject ? RemoteIMMessageStatus::Failed : RemoteIMMessageStatus::Sent);
    if (!reject) QVERIFY(app.chatState().messagesWith("peer").first().id.startsWith("fake-remote-"));
    auto* writes = app.findChild<QThreadPool*>(QStringLiteral("messagePersistencePool"));
    QVERIFY(writes);
    QVERIFY(writes->waitForDone(5000));
    QCOMPARE(sql.ownerWrites.load(), 0);
    sql.enabled.store(false);
    LocalMessageDatabase independent(path);
    const auto rows = independent.loadRecentMessages("peer", 10);
    QCOMPARE(rows.size(), reject ? 0 : 1);
    if (!reject) {
        QCOMPARE(rows.first().status, RemoteIMMessageStatus::Sent);
        QCOMPARE(rows.first().id, app.chatState().messagesWith("peer").first().id);
    }
}

void RemoteIMApplicationTest::announcementObserverClearCannotReviveTheDurableRow() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-reentrant-clear.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    auto client = std::make_unique<OwnedMetadataTransport>();
    auto* transport = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("peer", "Owned peer");
    QVERIFY(settleOwnedApplicationIo(app));
    QSignalSpy persisted(&app, &RemoteIMApplication::sessionImMessagePersisted);
    QSignalSpy ready(&app, &RemoteIMApplication::sessionImMessageReady);
    QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
    int announcements = 0;
    connect(&app, &RemoteIMApplication::sessionImMessageAnnounced, &app,
        [&](quint64, const RemoteIMMessage& row, quint64, quint64) {
            ++announcements;
            app.clearMessagesWith(row.fromUserId);
        });
    RemoteIMMessage row;
    row.id = "owned-announcement-clear-row";
    row.fromUserId = "peer";
    row.toUserId = "owner";
    row.text = "Owned announcement bytes";
    row.direction = RemoteIMMessageDirection::Incoming;
    row.status = RemoteIMMessageStatus::Received;
    transport->sequence = 1;
    emit transport->liveMessageAnnounced(951, row, 1, 7);
    // A delayed ready/visible callback still belongs to the pre-clear ingress.
    emit transport->liveMessageReady(951, row);
    emit transport->liveMessagesReceived({row});
    emit transport->liveMetadataBatchFinished(1, true, 7);
    QVERIFY(settleOwnedApplicationIo(app));
    LocalMessageDatabase independent(path);
    const auto durable = independent.loadRecentMessages("peer", 10);
    qInfo() << "owned announcement/clear durable rows=" << durable.size();
    QCOMPARE(durable.size(), 0);
    QCOMPARE(announcements, 1);
    QCOMPARE(ready.size(), 0);
    QCOMPARE(incoming.size(), 0);
    QCOMPARE(persisted.size(), 0);
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
}

void RemoteIMApplicationTest::privateSendAccumulatesWorkerOpenFailures_data() {
    QTest::addColumn<int>("rejectedOpen");
    QTest::addColumn<bool>("stableRemoteId");
    QTest::newRow("successful-open-control") << 0 << true;
    QTest::newRow("first-message-session") << 1 << false;
    QTest::newRow("adopt-id-session") << 2 << true;
    QTest::newRow("time-session") << 3 << true;
    QTest::newRow("status-session") << 4 << true;
    QTest::newRow("barrier-session-control") << 5 << true;
}

void RemoteIMApplicationTest::privateSendAccumulatesWorkerOpenFailures() {
    QFETCH(int, rejectedOpen);
    QFETCH(bool, stableRemoteId);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-send-open-failure.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    auto client = std::make_unique<OwnedMetadataTransport>();
    auto* transport = client.get();
    transport->remoteSendId = stableRemoteId ? QStringLiteral("owned-durable-remote-id") : QString();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("peer", "Owned peer");
    QVERIFY(settleOwnedApplicationIo(app));
    HistoryOpenProbe opens(path);
    QVERIFY(opens.registered);
    opens.rejectWorkerWriteOrdinal.store(rejectedOpen);
    const auto cleanup = qScopeGuard([&] {
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
        opens.report();
    });
    bool finished = false;
    bool succeeded = false;
    RemoteIMSendReceipt receipt;
    QVERIFY(app.sendMachineTextTo("peer", "Owned machine bytes",
        [&](bool ok, const QString&, const RemoteIMSendReceipt& value) {
            succeeded = ok;
            receipt = value;
            finished = true;
        }));
    QTRY_VERIFY(finished);
    QCOMPARE(succeeded, rejectedOpen == 0);
    if (rejectedOpen) {
        QVERIFY(opens.rejectedWorkerOpens.load() > 0);
        QVERIFY(receipt.remoteMessageId.isEmpty());
    } else {
        QCOMPARE(opens.rejectedWorkerOpens.load(), 0);
        QCOMPARE(receipt.remoteMessageId, transport->remoteSendId);
    }
    QCOMPARE(opens.ownerOpens.load(), 0);
    QVERIFY(opens.workerWriteOpenAttempts.load() >= (stableRemoteId ? 5 : 4));
}

void RemoteIMApplicationTest::toolRestoreUsesWorkerSqlBeforeAnnouncingReady() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-tool-restore.db"));
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fake = client.get();
        RemoteIMApplication seed("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
        seed.connectToService(123456, "owned-unused-signature");
        emit fake->liveMessagesReceived(remoteToolFrames(remoteToolEvent("tool_started", 0), "restore-seed"));
        QTRY_COMPARE(seed.chatState().messageCountWith("peer"), 1);
    }
    OwnedImSqlProbe sql(path);
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>(), std::make_unique<LocalMessageDatabase>(path));
    HistoryOpenProbe opens(path);
    QVERIFY(opens.registered);
    QSignalSpy connections(&app, &RemoteIMApplication::connectionChanged);
    const auto readyCount = [&] {
        int count = 0;
        for (const auto& signal : connections) if (signal.first().toBool()) ++count;
        return count;
    };
    const auto cleanup = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
        opens.report();
    });
    sql.heldSql = "tool_card_json<>''";
    sql.hold.store(true);
    sql.enabled.store(true);
    app.connectToService(123456, "owned-unused-signature");
    QCOMPARE(sql.ownerReads.load(), 0);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QCOMPARE(opens.ownerOpens.load(), 0);
    QTRY_VERIFY(sql.entered.available() > 0);
    QCOMPARE(readyCount(), 0);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    QEventLoop sample;
    QTimer::singleShot(60, &sample, &QEventLoop::quit);
    heartbeat.start();
    sample.exec();
    QVERIFY(ticks >= 4);
    QCOMPARE(readyCount(), 0);
    sql.release.release();
    QTRY_COMPARE(readyCount(), 1);
    QTRY_VERIFY(app.localMetadataReady());
    QCOMPARE(sql.ownerReads.load(), 0);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QVERIFY(sql.workerReads.load() > 0);
    QVERIFY(opens.workerOpens.load() > 0);
}

void RemoteIMApplicationTest::toolIngressUsesWorkerSqlAndRetainsClearAndOwnerEpochs_data() {
    QTest::addColumn<QString>("scenario");
    QTest::newRow("durable-and-duplicate") << QStringLiteral("durable");
    QTest::newRow("clear-while-raw-write-held") << QStringLiteral("clear");
    QTest::newRow("owner-change-keeps-original-file") << QStringLiteral("owner");
}

void RemoteIMApplicationTest::toolIngressUsesWorkerSqlAndRetainsClearAndOwnerEpochs() {
    QFETCH(QString, scenario);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-tool-ingress.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    OwnedImSqlProbe sql(path);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    QString account = QStringLiteral("first");
    const auto installProfile = [&] {
        app.setAccountProfileProvider([&] {
            return RemoteIMApplication::AccountProfile{true, account, QStringLiteral("owner"), {}, {}, {}};
        });
    };
    installProfile();
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("selected", "Owned selection");
    QVERIFY(settleOwnedApplicationIo(app));
    QSignalSpy announced(&app, &RemoteIMApplication::sessionImMessageAnnounced);
    QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
    const auto cleanup = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    sql.heldSql = "insert or ignore into tool_event_frames";
    sql.hold.store(true);
    sql.enabled.store(true);
    const auto frames = remoteToolFrames(remoteToolEvent("tool_started", 0), "owned-live-start");
    QElapsedTimer enqueue;
    enqueue.start();
    emit fake->liveMessagesReceived(frames);
    QVERIFY(enqueue.elapsed() < 40);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QTRY_VERIFY(sql.entered.available() > 0);
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    QCOMPARE(app.chatState().unreadCount("peer"), 0);
    int ticks = 0;
    QTimer heartbeat;
    heartbeat.setInterval(5);
    connect(&heartbeat, &QTimer::timeout, [&] { ++ticks; });
    QEventLoop sample;
    QTimer::singleShot(60, &sample, &QEventLoop::quit);
    heartbeat.start();
    sample.exec();
    QVERIFY(ticks >= 4);
    if (scenario == "clear") app.clearMessagesWith("peer");
    if (scenario == "owner") {
        account = QStringLiteral("second");
        installProfile();
    }
    sql.release.release();
    if (scenario == "durable") {
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), 1);
        QCOMPARE(app.chatState().unreadCount("peer"), 1);
        emit fake->liveMessagesReceived(frames);
    }
    QVERIFY(settleOwnedApplicationIo(app));
    QCOMPARE(app.chatState().messageCountWith("peer"), scenario == "durable" ? 1 : 0);
    QCOMPARE(app.chatState().unreadCount("peer"), scenario == "durable" ? 1 : 0);
    QCOMPARE(announced.size(), 0);
    QCOMPARE(incoming.size(), 0);
    QCOMPARE(sql.ownerReads.load(), 0);
    QCOMPARE(sql.ownerWrites.load(), 0);
    QVERIFY(sql.workerWrites.load() > 0);
    sql.enabled.store(false);
    LocalMessageDatabase independent(path);
    independent.setToolScope(QString::fromUtf8(QJsonDocument(QJsonArray{QStringLiteral("123456"), QStringLiteral("owner")})
                                                 .toJson(QJsonDocument::Compact)));
    QCOMPARE(independent.loadToolCards().size(), scenario == "clear" ? 0 : 1);
}

void RemoteIMApplicationTest::toolContactFailureKeepsAReplayableVisibleCard() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-tool-contact-failure.db"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("selected", "Owned selection");
    QVERIFY(settleOwnedApplicationIo(app));
    QVERIFY(toolTestSql(path,
        "CREATE TRIGGER reject_tool_contact BEFORE INSERT ON contacts WHEN NEW.user_id='peer' "
        "BEGIN SELECT RAISE(FAIL,'owned contact refusal'); END;"));
    QSignalSpy errors(&app, &RemoteIMApplication::errorMessage);
    const auto frames = remoteToolFrames(remoteToolEvent("tool_started", 0), "owned-contact-replay");
    emit fake->liveMessagesReceived(frames);
    QTRY_COMPARE(errors.size(), 1);
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    QCOMPARE(app.chatState().unreadCount("peer"), 0);
    QVERIFY(toolTestSql(path, "DROP TRIGGER reject_tool_contact;"));
    emit fake->liveMessagesReceived(frames);
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 1);
    const int unread = app.chatState().unreadCount("peer");
    emit fake->liveMessagesReceived(frames);
    QVERIFY(settleOwnedApplicationIo(app));
    QCOMPARE(app.chatState().messageCountWith("peer"), 1);
    QCOMPARE(app.chatState().unreadCount("peer"), unread);
    QCOMPARE(errors.size(), 1);
}

void RemoteIMApplicationTest::toolBatchContinuationKeepsEachPeersOriginalClearEpoch() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-tool-batch-clear.db"));
    { LocalMessageDatabase database(path); QVERIFY(database.isOpen()); }
    OwnedImSqlProbe sql(path);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    app.connectToService(123456, "owned-unused-signature");
    app.addContact("selected", "Owned selection");
    QVERIFY(settleOwnedApplicationIo(app));
    const auto framesFor = [](const QString& call, const QString& peer) {
        auto event = remoteToolEvent("tool_started", 0);
        event["itemId"] = call;
        event["messageId"] = call + "-event";
        auto item = event.value("item").toObject();
        item["id"] = call;
        event["item"] = item;
        auto frames = remoteToolFrames(event, call + "-transfer");
        for (auto& frame : frames) frame.fromUserId = peer;
        return frames;
    };
    QSignalSpy announced(&app, &RemoteIMApplication::sessionImMessageAnnounced);
    QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
    const auto cleanup = qScopeGuard([&] {
        sql.release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    sql.heldSql = "insert or ignore into tool_event_frames";
    sql.hold.store(true);
    sql.enabled.store(true);
    auto batch = framesFor("old-first", "peer");
    batch.append(framesFor("old-tail", "peer"));
    batch.append(framesFor("other-tail", "other-peer"));
    emit fake->liveMessagesReceived(batch);
    QTRY_VERIFY(sql.entered.available() > 0);
    app.clearMessagesWith("peer");
    sql.release.release();
    QTRY_COMPARE(app.chatState().messageCountWith("other-peer"), 1);
    QVERIFY(settleOwnedApplicationIo(app));
    sql.enabled.store(false);
    LocalMessageDatabase independent(path);
    independent.setToolScope(QString::fromUtf8(QJsonDocument(QJsonArray{QStringLiteral("123456"), QStringLiteral("owner")})
                                                 .toJson(QJsonDocument::Compact)));
    const auto persisted = independent.loadToolCards();
    int peerRows = 0;
    int otherRows = 0;
    for (const auto& row : persisted) {
        if (row.fromUserId == "peer") ++peerRows;
        if (row.fromUserId == "other-peer") ++otherRows;
    }
    qInfo() << "owned clear/batch durable samePeer=" << peerRows << "differentPeer=" << otherRows;
    QCOMPARE(otherRows, 1);
    QCOMPARE(peerRows, 0);
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    QCOMPARE(app.chatState().unreadCount("peer"), 0);
    emit fake->liveMessagesReceived(framesFor("fresh-after-clear", "peer"));
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 1);
    QCOMPARE(app.chatState().unreadCount("peer"), 1);
    QCOMPARE(app.chatState().messageCountWith("other-peer"), 1);
    QCOMPARE(announced.size(), 0);
    QCOMPARE(incoming.size(), 0);
}


namespace {
bool seedPreparationGroup(LocalMessageDatabase& database, const QString& group, int count) {
    if (!database.upsertGroup({group, group, 2})) return false;
    for (int index = 1; index <= count; ++index) {
        RemoteIMGroupMessage row;
        row.groupId = group;
        row.id = group + QStringLiteral("-%1").arg(index, 4, 10, QLatin1Char('0'));
        row.senderId = "friend";
        row.text = "Owned local history";
        row.createdAtMillis = index;
        row.sequence = index;
        if (!database.insertGroupMessageIfAbsent(row)) return false;
    }
    return true;
}
} // namespace

void RemoteIMApplicationTest::groupPreparationReservesForegroundAndLimitsTheVisibleWindow() {
    QTemporaryDir directory;
    const QString path = directory.filePath("group-slots.db");
    {
        LocalMessageDatabase db(path);
        for (int index = 0; index < 4; ++index)
            QVERIFY(seedPreparationGroup(db, QStringLiteral("warm-%1").arg(index), 155));
        QVERIFY(seedPreparationGroup(db, "foreground-group", 30));
    }
    OwnedPreparationReadGate gate(path);
    gate.holdGroups = true;
    QVERIFY(gate.installed);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    const auto release = qScopeGuard([&] {
        gate.enabled.store(false); gate.release.release(16);
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    QTRY_VERIFY(gate.entered.load() > 0);
    app.selectGroup("foreground-group");
    QTRY_COMPARE_WITH_TIMEOUT(app.groupMessages("foreground-group").size(), 20, 1500);
    QCOMPARE(gate.entered.load(), 1);
    gate.release.release(8);
    for (int index = 0; index < 4; ++index)
        QTRY_COMPARE(app.groupMessages(QStringLiteral("warm-%1").arg(index)).size(), 20);
    QCOMPARE(gate.groupPreparations.load(), 4);
    QCOMPARE(fake->groupHistoryRequestCount(), 0);
}

void RemoteIMApplicationTest::preparationPrefersTheRecentPeerOverAlphabeticalOrder() {
    QTemporaryDir directory;
    const QString path = directory.filePath("peer-order.db");
    {
        LocalMessageDatabase db(path);
        for (int peer = 1; peer <= 5; ++peer) {
            const QString id = QStringLiteral("peer-%1").arg(peer);
            QVERIFY(db.upsertContact({id, id}));
            for (int index = 1; index <= 5; ++index) {
                RemoteIMMessage row;
                row.id = id + QString::number(index);
                row.fromUserId = id; row.toUserId = "desktop-user";
                row.text = "owned recent row";
                row.createdAtMillis = peer * 100 + index;
                QVERIFY(db.insertMessageIfAbsent(row, id));
            }
        }
    }
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.chatState().messageCountWith("peer-5"), 5);
    QTRY_COMPARE(app.chatState().messageCountWith("peer-2"), 5);
    QCOMPARE(app.chatState().messageCountWith("peer-1"), 1);
}

void RemoteIMApplicationTest::oversizedGroupPreparationStillPublishesTheOrdinaryPage() {
    QTemporaryDir directory;
    const QString path = directory.filePath("group-budget.db");
    LocalMessageDatabase db(path);
    QVERIFY(seedPreparationGroup(db, "large", 40));
    for (int index = 41; index <= 150; ++index) {
        RemoteIMGroupMessage row;
        row.groupId = "large"; row.senderId = "friend";
        row.id = QStringLiteral("large-%1").arg(index);
        row.createdAtMillis = index;
        row.text = QString(20000, QLatin1Char('x'));
        QVERIFY(db.insertGroupMessageIfAbsent(row));
    }
    OwnedPreparationReadGate gate(path);
    QVERIFY(gate.installed);
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_COMPARE(app.groupMessages("large").size(), 20);
    QCOMPARE(app.groupMessages("large").first().createdAtMillis, 131);
    QCOMPARE(gate.groupPreparations.load(), 1);
    app.loadEarlierGroupMessages("large");
    QTRY_COMPARE(app.groupMessages("large").size(), 40);
    QCOMPARE(app.groupMessages("large").first().createdAtMillis, 111);
    QCOMPARE(gate.groupOrdinary.load(), 1);
}

void RemoteIMApplicationTest::selectingThePreparingConversationDoesNotWait_data() {
    QTest::addColumn<bool>("group");
    QTest::newRow("group") << true;
    QTest::newRow("peer") << false;
}

void RemoteIMApplicationTest::selectingThePreparingConversationDoesNotWait() {
    QFETCH(bool, group);
    QTemporaryDir directory;
    const QString path = directory.filePath("foreground-joins-preparation.db");
    if (group) {
        LocalMessageDatabase db(path);
        QVERIFY(seedPreparationGroup(db, "warm", 162));
    } else {
        QVERIFY(seedPagedHistory(path));
    }
    OwnedPreparationReadGate gate(path);
    gate.holdGroupPreparation = true;
    QVERIFY(gate.installed);
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    auto* pool = app.findChild<QThreadPool*>();
    const auto release = qScopeGuard([&] {
        gate.enabled.store(false); gate.release.release(16);
        for (auto* owned : app.findChildren<QThreadPool*>()) owned->waitForDone();
    });
    QTRY_COMPARE(gate.entered.load(), 1);
    const auto size = [&] { return group ? int(app.groupMessages("warm").size())
                                        : app.chatState().messageCountWith("phone-user"); };
    if (group) app.selectGroup("warm");
    else app.selectPeer("phone-user");
    QTRY_COMPARE_WITH_TIMEOUT(size(), group ? 20 : 40, 1200);
    // A late result must not replace this foreground cursor or add extra rows.
    gate.enabled.store(false);
    gate.release.release(16);
    QVERIFY(pool->waitForDone(2000));
    QCoreApplication::processEvents();
    QCOMPARE(size(), group ? 20 : 40);
    if (group) app.loadEarlierGroupMessages("warm");
    else app.loadEarlierMessages("phone-user", {});
    QTRY_COMPARE(size(), group ? 40 : 80);
}

void RemoteIMApplicationTest::groupPreparationReusesPagesUntilAnotherConnectionWrites() {
    QTemporaryDir directory;
    const QString path = directory.filePath("group-revision.db");
    LocalMessageDatabase db(path);
    QVERIFY(seedPreparationGroup(db, "warm", 165));
    OwnedPreparationReadGate gate(path);
    QVERIFY(gate.installed);
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto release = qScopeGuard([&] {
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    QTRY_COMPARE(app.groupMessages("warm").size(), 20);
    QCOMPARE(gate.groupPreparations.load(), 1);
    for (int count = 40; count <= 120; count += 20) {
        app.loadEarlierGroupMessages("warm");
        QTRY_COMPARE(app.groupMessages("warm").size(), count);
        QCOMPARE(app.groupMessages("warm").first().sequence, 166 - count);
    }
    QCOMPARE(gate.groupOrdinary.load(), 0);
    // Same row ID and timestamp, different delivery state in the next page.
    QVERIFY(db.updateGroupMessageStatus("warm-0041", false, true));
    app.loadEarlierGroupMessages("warm");
    QTRY_COMPARE(app.groupMessages("warm").size(), 140);
    QCOMPARE(gate.groupOrdinary.load(), 1);
    QVERIFY(app.groupMessages("warm").at(15).failed);
    app.loadEarlierGroupMessages("warm");
    QTRY_COMPARE(app.groupMessages("warm").size(), 160);
    app.loadEarlierGroupMessages("warm");
    QTRY_COMPARE(app.groupMessages("warm").size(), 165);
    QVERIFY(!app.hasEarlierGroupMessages("warm"));
}

void RemoteIMApplicationTest::backgroundPreparationReservesAWorkerForForeground() {
    QTemporaryDir directory;
    const QString path = directory.filePath("owned-preparation-admission.db");
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.isOpen());
        for (int peer = 1; peer <= 5; ++peer) {
            const QString id = QStringLiteral("peer-%1").arg(peer);
            database.upsertContact(RemoteIMContact{id, id});
            for (int index = 1; index <= 60; ++index) {
                RemoteIMMessage message;
                message.id = id + QStringLiteral("-%1").arg(index, 3, 10, QLatin1Char('0'));
                message.fromUserId = id; message.toUserId = "desktop-user";
                message.createdAtMillis = index; message.text = "owned admission record";
                QVERIFY(database.insertMessageIfAbsent(message, id));
            }
        }
    }
    OwnedPreparationReadGate gate(path);
    QVERIFY(gate.installed);
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto release = qScopeGuard([&] {
        gate.enabled.store(false); gate.release.release(16);
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    QTRY_VERIFY(app.localMetadataReady());
    QTRY_VERIFY(gate.entered.load() > 0);
    app.selectPeer("peer-5");
    qInfo() << "owned preparation admission workers" << app.findChild<QThreadPool*>()->maxThreadCount()
            << "background blocked" << gate.entered.load();
    QTRY_VERIFY_WITH_TIMEOUT(app.chatState().messageCountWith("peer-5") >= 40, 1500);
}

void RemoteIMApplicationTest::selectedPeerFallsBackAfterPreparationBudgetRejection() {
    QTemporaryDir directory;
    const QString path = directory.filePath("owned-preparation-budget.db");
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.isOpen());
        database.upsertContact(RemoteIMContact{"peer", "Owned peer"});
        for (int index = 1; index <= 150; ++index) {
            RemoteIMMessage message;
            message.id = QStringLiteral("owned-%1").arg(index, 3, 10, QLatin1Char('0'));
            message.fromUserId = "peer"; message.toUserId = "desktop-user";
            message.createdAtMillis = index; message.text = QString(20000, QLatin1Char('x'));
            QVERIFY(database.insertMessageIfAbsent(message, "peer"));
        }
    }
    OwnedPreparationReadGate gate(path);
    QVERIFY(gate.installed);
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    const auto release = qScopeGuard([&] {
        gate.enabled.store(false); gate.release.release(16);
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    QTRY_VERIFY(app.localMetadataReady());
    QTRY_VERIFY(gate.entered.load() > 0);
    app.selectPeer("peer");
    gate.enabled.store(false); gate.release.release(16);
    QTRY_VERIFY_WITH_TIMEOUT(app.chatState().messageCountWith("peer") >= 40, 1500);
}

void RemoteIMApplicationTest::historyBudgetDoesNotLeaveTheNewestSelectionAtItsPreview() {
    QTemporaryDir directory;
    const QString path = directory.filePath("history-budget.db");
    {
        LocalMessageDatabase database(path);
        QVERIFY(database.isOpen());
        for (int peer = 1; peer <= 5; ++peer) {
            const QString id = QStringLiteral("peer-%1").arg(peer);
            database.upsertContact(RemoteIMContact{id, id});
            for (int index = 1; index <= 45; ++index) {
                RemoteIMMessage message;
                message.id = id + QStringLiteral("-%1").arg(index);
                message.fromUserId = id;
                message.toUserId = "desktop-user";
                message.createdAtMillis = index;
                message.text = "owned history budget fixture";
                QVERIFY(database.insertMessageIfAbsent(message, id));
            }
        }
    }
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QTRY_VERIFY(app.localMetadataReady());
    auto* pool = app.findChild<QThreadPool*>();
    QVERIFY(pool);
    pool->setMaxThreadCount(1);
    auto gate = std::make_shared<QSemaphore>();
    auto started = std::make_shared<std::atomic_bool>(false);
    pool->start([gate, started] { started->store(true); gate->acquire(); });
    const auto release = qScopeGuard([&] { gate->release(); pool->waitForDone(); });
    QTRY_VERIFY(started->load());
    for (int peer = 1; peer <= 5; ++peer) app.selectPeer(QStringLiteral("peer-%1").arg(peer));
    QCOMPARE(app.chatState().messageCountWith("peer-5"), 1);
    gate->release();
    QTRY_COMPARE(app.chatState().messageCountWith("peer-5"), 40);
}

void RemoteIMApplicationTest::olderRoamingMessageDoesNotSkipUnloadedLocalHistory() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("messages.db"));
    QVERIFY(seedPagedHistory(path));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    app.selectPeer(QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messageCountWith(QStringLiteral("phone-user")), 40);
    LocalMessageDatabase database(path);
    const auto oldest = database.loadMessagesBefore(QStringLiteral("phone-user"), 2, QStringLiteral("m2"), 1);
    QCOMPARE(oldest.size(), 1);
    emit fake->messagesReceived(oldest);
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 41);
    // A separately received old item is not the continuation cursor of the loaded DB page.
    QCOMPARE(loadHistoryForTest(app, QStringLiteral("phone-user")), 40);
    QVERIFY(app.hasEarlierMessages(QStringLiteral("phone-user")));
    QCOMPARE(loadHistoryForTest(app, QStringLiteral("phone-user")), 5);
    QVERIFY(!app.hasEarlierMessages(QStringLiteral("phone-user")));
    const auto all = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(all.size(), 85);
    for (int i = 0; i < all.size(); ++i) QCOMPARE(all.at(i).id, QStringLiteral("m%1").arg(i + 1));
}

void RemoteIMApplicationTest::contactDeletionHydratesAutomaticallySelectedConversation() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("messages.db"));
    QVERIFY(seedPagedHistory(path));
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    app.addContact(QStringLiteral("temporary-peer"), QStringLiteral("Temporary"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 85);
    app.deleteContact(QStringLiteral("temporary-peer"));
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 85);
}

void RemoteIMApplicationTest::sameTimeHistoryKeepsDatabaseOrderAndLiveArrivalOrder() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("messages.db"));
    LocalMessageDatabase database(path);
    database.upsertContact(RemoteIMContact{QStringLiteral("phone-user"), QStringLiteral("Phone")});
    RemoteIMMessage message;
    message.fromUserId = QStringLiteral("phone-user");
    message.toUserId = QStringLiteral("desktop-user");
    message.direction = RemoteIMMessageDirection::Incoming;
    message.status = RemoteIMMessageStatus::Received;
    message.createdAtMillis = 100;
    message.text = QStringLiteral("Same-time history fixture");
    for (int i = 1; i <= 60; ++i) {
        message.id = QStringLiteral("m%1").arg(i, 4, 10, QLatin1Char('0'));
        QVERIFY(database.insertMessageIfAbsent(message, message.fromUserId));
    }
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    app.selectPeer(QStringLiteral("phone-user"));
    QTRY_COMPARE(app.chatState().messageCountWith(QStringLiteral("phone-user")), 40);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id, QStringLiteral("m0021"));
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).last().id, QStringLiteral("m0060"));
    QCOMPARE(loadHistoryForTest(app, QStringLiteral("phone-user")), 20);
    auto all = app.chatState().messagesWith(QStringLiteral("phone-user"));
    for (int i = 0; i < 60; ++i)
        QCOMPARE(all.at(i).id, QStringLiteral("m%1").arg(i + 1, 4, 10, QLatin1Char('0')));
    // The database's deterministic tie order must not replace live arrival order.
    for (const QString& id : {QStringLiteral("z-live"), QStringLiteral("a-live")}) {
        message.id = id;
        emit fake->liveMessagesReceived({message});
    }
    QTRY_COMPARE(app.chatState().messageCountWith(QStringLiteral("phone-user")), 62);
    all = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(all.at(60).id, QStringLiteral("z-live"));
    QCOMPARE(all.at(61).id, QStringLiteral("a-live"));
    QVERIFY(app.chatState().updateMessageTime(QStringLiteral("m0001"), 101));
    QVERIFY(app.chatState().updateMessageTime(QStringLiteral("m0001"), 100));
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).first().id, QStringLiteral("m0001"));
}

void RemoteIMApplicationTest::liveTiesKeepArrivalOrderDuringFirstHydration() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("messages.db"));
    QVERIFY(seedPagedHistory(path));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(path));
    RemoteIMMessage message;
    message.fromUserId = QStringLiteral("phone-user");
    message.toUserId = QStringLiteral("desktop-user");
    message.direction = RemoteIMMessageDirection::Incoming;
    message.status = RemoteIMMessageStatus::Received;
    message.createdAtMillis = 1000;
    message.text = QStringLiteral("Live arrival fixture");
    message.id = QStringLiteral("z-live");
    RemoteIMMessage next = message;
    next.id = QStringLiteral("a-live");
    emit fake->liveMessagesReceived({message, next});
    QTRY_VERIFY(app.chatState().messageCountWith(QStringLiteral("phone-user")) >= 2 &&
                app.chatState().messagesWith(QStringLiteral("phone-user")).last().id == QStringLiteral("a-live"));
    const auto all = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(all.at(all.size() - 2).id, QStringLiteral("z-live"));
    QCOMPARE(all.last().id, QStringLiteral("a-live"));
}

void RemoteIMApplicationTest::liveChannelCountsUnreadRoamingDoesNot() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    // 漫游/历史恢复通道不产生红点。
    RemoteIMMessage roamed;
    roamed.id = QStringLiteral("sdk-1#0");
    roamed.fromUserId = QStringLiteral("mac-user");
    roamed.toUserId = QStringLiteral("desktop-user");
    roamed.direction = RemoteIMMessageDirection::Incoming;
    roamed.status = RemoteIMMessageStatus::Received;
    roamed.createdAtMillis = 1000;
    roamed.text = QStringLiteral("history");
    emit fakeClient->messagesReceived({roamed});
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("mac-user")), 0);

    // 实时推送的新消息计红点；同 id 重复投递（实时重发/漫游重投）不重复累计。
    RemoteIMMessage live = roamed;
    live.id = QStringLiteral("sdk-2#0");
    live.text = QStringLiteral("fresh");
    emit fakeClient->liveMessagesReceived({live});
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("mac-user")), 1);
    emit fakeClient->liveMessagesReceived({live});
    emit fakeClient->messagesReceived({live});
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("mac-user")), 1);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("mac-user")).size(), 2);

    // 当前选中会话（phone-user）的实时消息不计红点。
    RemoteIMMessage onScreen = roamed;
    onScreen.id = QStringLiteral("sdk-3#0");
    onScreen.fromUserId = QStringLiteral("phone-user");
    onScreen.text = QStringLiteral("on screen");
    emit fakeClient->liveMessagesReceived({onScreen});
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("phone-user")), 0);

    // 打开会话即清零。
    app.selectPeer(QStringLiteral("mac-user"));
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("mac-user")), 0);
}

void RemoteIMApplicationTest::clearMessagesKeepsContactAndPersists() {
    QTemporaryDir dir;
    const QString dbPath = dir.filePath("messages.db");
    {
        auto client = std::make_unique<FakeRemoteIMClient>();
        auto* fakeClient = client.get();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client),
                                std::make_unique<LocalMessageDatabase>(dbPath));
        fakeClient->emitIncomingText(QStringLiteral("phone-user"), QStringLiteral("clear me"));
        QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 1);

        app.clearMessagesWith(QStringLiteral("phone-user"));

        QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 0);
        QCOMPARE(app.chatState().contacts().size(), 1);
        QVERIFY(!app.hasEarlierMessages(QStringLiteral("phone-user")));
    }

    // 重启后本地库里的消息同样已删，联系人保留。
    RemoteIMApplication restarted(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>(),
                                  std::make_unique<LocalMessageDatabase>(dbPath));
    QTRY_VERIFY(restarted.localMetadataReady());
    QVERIFY(restarted.chatState().messagesWith(QStringLiteral("phone-user")).isEmpty());
    QCOMPARE(restarted.chatState().contacts().size(), 1);
    QCOMPARE(restarted.chatState().contacts().first().userId, QStringLiteral("phone-user"));
}

void RemoteIMApplicationTest::selectingKnownPeerUsesLocalRefreshSignal() {
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("peer-a"), QStringLiteral("A"));
    app.addContact(QStringLiteral("peer-b"), QStringLiteral("B"));
    QSignalSpy stateSpy(&app, &RemoteIMApplication::stateChanged);
    QSignalSpy selectionSpy(&app, &RemoteIMApplication::selectionChanged);

    app.selectPeer(QStringLiteral("peer-a"));

    QCOMPARE(stateSpy.count(), 0);
    QCOMPARE(selectionSpy.count(), 1);
    QCOMPARE(selectionSpy.takeFirst().at(0).toString(), QStringLiteral("peer-a"));
}

void RemoteIMApplicationTest::broadcastDeliversOneMessagePerRecipientAndSkipsDuplicates() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    app.addContact(QStringLiteral("carol"), QStringLiteral("Carol"));

    // 同一个人在「选中的联系人」和「选中的分组」里各出现一次是很常见的；
    // 不去重他就会收到两条一模一样的消息。空串同样要被丢掉。
    const int sent = app.broadcastText(
        {QStringLiteral("alice"), QStringLiteral("bob"), QStringLiteral("alice"),
         QString(), QStringLiteral("  "), QStringLiteral("carol")},
        QStringLiteral("周会推迟到明天"));
    QCOMPARE(sent, 3);

    // 群发不是一条「群消息」：每个人的会话里各有一条独立消息，
    // 收件人看到的和平时的私聊消息毫无区别。
    for (const QString& peer : {QStringLiteral("alice"), QStringLiteral("bob"), QStringLiteral("carol")}) {
        const QList<RemoteIMMessage> messages = app.chatState().messagesWith(peer);
        QCOMPARE(messages.size(), 1);
        QCOMPARE(messages.first().text, QStringLiteral("周会推迟到明天"));
        QCOMPARE(messages.first().toUserId, peer);
        QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
    }
}

void RemoteIMApplicationTest::broadcastNamesTheRecipientsThatFailed() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    QSignalSpy finishedSpy(&app, &RemoteIMApplication::broadcastFinished);

    fakeClient->failNext(QStringLiteral("network down"));
    const int sent = app.broadcastText(
        {QStringLiteral("alice"), QStringLiteral("bob")}, QStringLiteral("发版了"));
    QCOMPARE(sent, 2);

    // 部分失败只说一句「部分失败」是没法补救的——必须说出是谁没收到，
    // 用户才知道该单独补发给谁。
    QCOMPARE(finishedSpy.count(), 1);
    QCOMPARE(finishedSpy.first().at(0).toInt(), 2);
    QCOMPARE(finishedSpy.first().at(1).toStringList(), QStringList({QStringLiteral("alice")}));

    // 失败的那条留在会话里并标成失败，不会凭空消失。
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("alice")).first().status,
             RemoteIMMessageStatus::Failed);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("bob")).first().status,
             RemoteIMMessageStatus::Sent);
}

void RemoteIMApplicationTest::broadcastDoesNotDependOnTheSelectedConversation() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    // 当前打开的是 alice 的会话，但群发的对象里没有她。
    app.selectPeer(QStringLiteral("alice"));

    QCOMPARE(app.broadcastText({QStringLiteral("bob")}, QStringLiteral("只发给 bob")), 1);

    // 普通发送走「发给当前选中的人」，群发不能沿用这条隐含约定：
    // 沿用的话消息会发错人，而且是发给一个用户没勾选的人。
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("bob")).size(), 1);
    QVERIFY(app.chatState().messagesWith(QStringLiteral("alice")).isEmpty());
}

void RemoteIMApplicationTest::forwardsTextWithoutChangingTheSelectedConversation() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    app.selectPeer(QStringLiteral("alice"));

    RemoteIMMessage source;
    source.fromUserId = QStringLiteral("alice");
    source.toUserId = QStringLiteral("desktop-user");
    source.text = QStringLiteral("需要转发的正文");
    source.hasQuote = true;
    source.quote.digest = QStringLiteral("不应继承的引用");
    source.hasApprovalRequest = true;

    QVERIFY(app.forwardMessage(source, QStringLiteral(" bob ")));

    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("alice"));
    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("bob"));
    QCOMPARE(fakeClient->lastText(), QStringLiteral("需要转发的正文"));
    const QList<RemoteIMMessage> forwarded = app.chatState().messagesWith(QStringLiteral("bob"));
    QCOMPARE(forwarded.size(), 1);
    QCOMPARE(forwarded.first().status, RemoteIMMessageStatus::Sent);
    QVERIFY(!forwarded.first().hasQuote);
    QVERIFY(!forwarded.first().hasApprovalRequest);
}

void RemoteIMApplicationTest::forwardsDownloadedImageAndRejectsMissingAttachment() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = dir.filePath(QStringLiteral("photo.png"));
    QFile image(imagePath);
    QVERIFY(image.open(QIODevice::WriteOnly));
    image.write("not-an-image-but-a-readable-forwarding-payload");
    image.close();

    RemoteIMMessage source;
    source.fromUserId = QStringLiteral("alice");
    source.toUserId = QStringLiteral("desktop-user");
    source.text = QStringLiteral("配文仍然跟着图片");
    source.hasImage = true;
    source.captionAbove = true;
    source.image = RemoteIMImageAttachment{imagePath, 640, 480, image.size()};

    QVERIFY(app.forwardMessage(source, QStringLiteral("bob")));
    QCOMPARE(fakeClient->lastImagePeerId(), QStringLiteral("bob"));
    QCOMPARE(fakeClient->lastCaption(), source.text);
    QVERIFY(fakeClient->lastCaptionAbove());
    QCOMPARE(fakeClient->lastImagePath(), imagePath);
    const QList<RemoteIMMessage> forwarded = app.chatState().messagesWith(QStringLiteral("bob"));
    QCOMPARE(forwarded.size(), 1);
    QVERIFY(forwarded.first().hasImage);
    QCOMPARE(forwarded.first().text, QStringLiteral("配文仍然跟着图片"));
    QVERIFY(forwarded.first().captionAbove);

    source.image.localPath = dir.filePath(QStringLiteral("deleted.png"));
    QSignalSpy errorSpy(&app, &RemoteIMApplication::errorMessage);
    QVERIFY(!app.forwardMessage(source, QStringLiteral("bob")));
    QCOMPARE(errorSpy.count(), 1);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("bob")).size(), 1);
}

void RemoteIMApplicationTest::rejectsInternalAttachmentPlaceholderAsPlainText() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));

    RemoteIMMessage degraded;
    degraded.fromUserId = QStringLiteral("alice");
    degraded.toUserId = QStringLiteral("desktop-user");
    degraded.text = QStringLiteral("[图片消息] private-photo.png");
    // 下载失败的历史退化消息没有附件标记；占位串仍不能被当作普通正文转发。
    QVERIFY(!degraded.hasImage);
    QVERIFY(!app.forwardMessage(degraded, QStringLiteral("bob")));
    QVERIFY(fakeClient->lastTextPeerId().isEmpty());
    QVERIFY(app.chatState().messagesWith(QStringLiteral("bob")).isEmpty());
}

void RemoteIMApplicationTest::rejectsUnsupportedVoiceBeforeQueueing() {
    RemoteIMApplication app(QStringLiteral("desktop-user"),
                            std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    QSignalSpy errorSpy(&app, &RemoteIMApplication::errorMessage);

    RemoteIMMessage voice;
    voice.fromUserId = QStringLiteral("alice");
    voice.toUserId = QStringLiteral("desktop-user");
    voice.text = QStringLiteral("[语音消息 3s]");
    voice.hasVoice = true;
    voice.voice = RemoteIMVoiceAttachment{QStringLiteral("/tmp/voice.amr"), 3};

    QVERIFY(!app.forwardMessage(voice, QStringLiteral("bob")));
    QCOMPARE(errorSpy.count(), 1);
    QVERIFY(app.chatState().messagesWith(QStringLiteral("bob")).isEmpty());
}


void RemoteIMApplicationTest::toolFramesMergePersistAndNeverTriggerAgentAdmission() {
    QTemporaryDir directory;
    const auto path = directory.filePath("tools.db");
    auto delta = remoteToolFrames(remoteToolEvent("tool_output_delta", 1, QString(2500, QChar('x'))), "output", 1000);
    QVERIFY(delta.size() > 1);
    {
        auto client = std::make_unique<FakeRemoteIMClient>(); auto* fake = client.get();
        RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
        app.connectToService(123456, "test-signature"); QTRY_VERIFY(app.connectionReady());
        app.selectPeer("other");
        QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
        QSignalSpy announced(&app, &RemoteIMApplication::sessionImMessageAnnounced);
        const auto start = remoteToolFrames(remoteToolEvent("tool_started", 0), "start");
        emit fake->liveMessagesReceived(start);
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), 1);
        QCOMPARE(app.chatState().unreadCount("peer"), 1);
        emit fake->liveMessagesReceived(start);
        emit fake->liveMessagesReceived({delta.first()});
        QVERIFY(settleOwnedApplicationIo(app));
        QCOMPARE(app.chatState().messageCountWith("peer"), 1);
        QCOMPARE(app.chatState().unreadCount("peer"), 1);
        QCOMPARE(incoming.count(), 0); QCOMPARE(announced.count(), 0);
    }
    {
        auto client = std::make_unique<FakeRemoteIMClient>(); auto* fake = client.get();
        RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
        app.connectToService(123456, "test-signature"); QTRY_VERIFY(app.connectionReady());
        QSignalSpy incoming(&app, &RemoteIMApplication::incomingMessageArrived);
        for (int index = 1; index < delta.size(); ++index) emit fake->liveMessagesReceived({delta.at(index)});
        const auto done = remoteToolFrames(remoteToolEvent("tool_completed", 2, QString(2500, QChar('x'))), "done");
        emit fake->liveMessagesReceived(done);
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), 1);
        QTRY_VERIFY(app.chatState().messagesWith("peer").first().toolCardPresentation &&
                    app.chatState().messagesWith("peer").first().toolCardPresentation->card.value("completed").toBool());
        const auto message = app.chatState().messagesWith("peer").first(); QVERIFY(message.hasToolCard);
        const auto card = QJsonDocument::fromJson(message.toolCardJson.toUtf8()).object();
        QVERIFY(card.value("completed").toBool()); QCOMPARE(card.value("output").toString(), QString(2500, QChar('x')));
        QCOMPARE(incoming.count(), 0);
        emit fake->messagesReceived(done); // roaming replay does not add another row
        QVERIFY(settleOwnedApplicationIo(app));
        QCOMPARE(app.chatState().messageCountWith("peer"), 1);
        app.disconnectFromService();
        auto stale = done.first(); stale.toolFrameGeneration = 99;
        emit fake->liveMessagesReceived({stale});
        app.connectToService(654321, "test-signature"); QTRY_VERIFY(app.connectionReady());
        QCOMPARE(app.chatState().messageCountWith("peer"), 0);
        emit fake->liveMessagesReceived({stale});
        QVERIFY(settleOwnedApplicationIo(app));
        QCOMPARE(app.chatState().messageCountWith("peer"), 0);
    }
}

void RemoteIMApplicationTest::toolRestoreErrorCanDisconnectWithoutAnnouncingReady() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("restore-disconnect.db");
    QVERIFY(seedFailingToolRestore(path));
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QSignalSpy ready(&app, &RemoteIMApplication::connectionChanged);
    int errors = 0;
    connect(&app, &RemoteIMApplication::errorMessage, this, [&] {
        ++errors;
        app.disconnectFromService();
    });
    app.connectToService(123456, "test-signature");
    QTRY_COMPARE(errors, 1);
    QVERIFY(!app.connectionReady());
    for (const auto& arguments : ready) QVERIFY(!arguments.first().toBool());
    QCOMPARE(app.chatState().messageCountWith("peer"), 0);
}

void RemoteIMApplicationTest::toolRestoreErrorCanDeleteApplication() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("restore-delete.db");
    QVERIFY(seedFailingToolRestore(path));
    auto* app = new RemoteIMApplication("owner", std::make_unique<FakeRemoteIMClient>(),
                                       std::make_unique<LocalMessageDatabase>(path));
    const QPointer<RemoteIMApplication> lifetime(app);
    QSignalSpy ready(app, &RemoteIMApplication::connectionChanged);
    int errors = 0;
    connect(app, &RemoteIMApplication::errorMessage, this, [&, app] {
        ++errors;
        delete app;
    });
    app->connectToService(123456, "test-signature");
    QTRY_COMPARE(errors, 1);
    QVERIFY(lifetime.isNull());
    for (const auto& arguments : ready) QVERIFY(!arguments.first().toBool());
}

void RemoteIMApplicationTest::toolRestoreErrorRejectsOldSuccessAfterSameAccountReconnect() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("restore-same-account.db");
    QVERIFY(seedFailingToolRestore(path));
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>(),
                            std::make_unique<LocalMessageDatabase>(path));
    QSignalSpy ready(&app, &RemoteIMApplication::connectionChanged);
    int errors = 0;
    bool removedFailure = false;
    connect(&app, &RemoteIMApplication::errorMessage, this, [&] {
        ++errors;
        if (errors != 1) return;
        removedFailure = toolTestSql(path, "DROP TRIGGER fail_tool_card_write");
        app.disconnectFromService([&](bool ok, const QString&) {
            if (ok && removedFailure) app.connectToService(123456, "same-account-new-generation");
        });
    });
    app.connectToService(123456, "first-generation");
    QTRY_COMPARE(errors, 1);
    QVERIFY(removedFailure);
    QTRY_VERIFY(app.connectionReady());
    const auto announcedReady = [&] {
        int count = 0;
        for (const auto& arguments : ready) if (arguments.first().toBool()) ++count;
        return count;
    };
    // Transport readiness precedes the asynchronous local restore. Wait for
    // its actual public completion signal, keeping the exact one-generation
    // assertion rather than racing the intervening worker callback.
    QTRY_COMPARE(announcedReady(), 1); // only the nested new generation, never the old callback
    QCOMPARE(app.chatState().messageCountWith("peer"), 1);
    QVERIFY(QJsonDocument::fromJson(app.chatState().messagesWith("peer").first().toolCardJson.toUtf8())
        .object().value("completed").toBool());
}

void RemoteIMApplicationTest::toolRestoreDuringIngressCanDeleteApplication() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("ingress-restore-delete.db");
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    auto* app = new RemoteIMApplication("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path));
    const QPointer<RemoteIMApplication> lifetime(app);
    QSignalSpy startupReady(app, &RemoteIMApplication::connectionChanged);
    QString measuredPhase = QStringLiteral("startup");
    bool previousMetadataReady = app->localMetadataReady();
    const auto cleanupProbeOwner = qScopeGuard([&] {
        if (lifetime) delete app;
    });
    connect(app, &RemoteIMApplication::stateChanged, this, [&] {
        if (!lifetime) return;
        int readySignals = 0;
        for (const auto& signal : startupReady) if (signal.first().toBool()) ++readySignals;
        const bool metadataReady = app->localMetadataReady();
        qInfo() << "owned destructive stateChanged phase=" << measuredPhase
                << "metadataReadyBefore=" << previousMetadataReady << "metadataReadyAfter=" << metadataReady
                << "publicReady=" << readySignals << "peerRows=" << app->chatState().messageCountWith("peer");
        previousMetadataReady = metadataReady;
    });
    app->connectToService(123456, "test-signature");
    QTRY_VERIFY(app->connectionReady());
    QTRY_VERIFY([&] {
        for (const auto& signal : startupReady) if (signal.first().toBool()) return true;
        return false;
    }());
    QTRY_VERIFY(app->localMetadataReady());
    // Finish the constructor snapshot and the connected refresh before fault
    // injection. No event from the measured error phases is drained here.
    QVERIFY(settleOwnedApplicationIo(*app));
    QVERIFY(app->localMetadataReady());
    measuredPhase = QStringLiteral("first-failure");
    QVERIFY(failToolCardWrites(path));
    int errors = 0;
    connect(app, &RemoteIMApplication::errorMessage, this, [&, app] {
        if (++errors == 2) delete app;
    });
    // First failed live write leaves durable raw data and invalidates reducer restore.
    emit fake->liveMessagesReceived(remoteToolFrames(remoteToolEvent("tool_started", 0), "first-failure"));
    QTRY_COMPARE(errors, 1);
    QVERIFY(lifetime);
    measuredPhase = QStringLiteral("destructive-tail");
    QSignalSpy incoming(app, &RemoteIMApplication::incomingMessageArrived);
    QSignalSpy changed(app, &RemoteIMApplication::stateChanged);
    auto batch = remoteToolFrames(remoteToolEvent("tool_output_delta", 1), "later-ingress");
    RemoteIMMessage after;
    after.id = "must-not-continue-old-batch"; after.fromUserId = "peer"; after.toUserId = "owner";
    after.text = "ordinary row after destructive tool error";
    batch.append(after);
    emit fake->liveMessagesReceived(batch);
    QTRY_COMPARE(errors, 2);
    QVERIFY(lifetime.isNull());
    QCOMPARE(incoming.count(), 0);
    QCOMPARE(changed.count(), 0);
}

void RemoteIMApplicationTest::relayUsesCustomC2CAndDisplaysOnlyVerifiedReplies() {
    struct Transport final : FakeRemoteIMClient {
        QByteArray custom;
        void sendCustomMessage(const QString& peer, const QByteArray& data, RemoteIMSendCompletion done) override {
            QCOMPARE(peer, "bob");
            custom = data;
            done(true, {}, {"transport-id", 1});
        }
    };
    QTemporaryDir dir;
    auto client = std::make_unique<Transport>();
    auto* wire = client.get();
    RemoteIMApplication app("alice", std::move(client),
                            std::make_unique<LocalMessageDatabase>(dir.filePath("relay.sqlite")));
    app.connectToService(123456, "test-sig");
    app.addContact("bob", "Bob");
    QVERIFY(!app.hasSessionRelay());
    int replies = 0;
    QString request;
    app.installSessionRelay([&](QString action, QJsonObject body, RemoteIMApplication::RelayReply done) {
        if (action=="prepare") {
            request = body["id"].toString();
            QCOMPARE(body["peer"].toString(), "bob");
            QCOMPARE(body["source_session"].toString(), "source");
            done(200, {{"frame", QJsonObject{{"ns","maichat.session.relay"},{"v",1},
                {"id",request},{"share","grant"},{"kind","input"},{"text",body["text"]}}}});
        } else if (action=="receive") {
            ++replies;
            const auto frame=body["frame"].toObject();
            if (frame["text"]!="answer") return done(403,{});
            done(200,{{"display",true},{"replyTo",request}});
        } else done(200,{});
    });
    bool sent=false;
    app.sendSessionInput("bob","grant","question","source",[&](bool ok,const QString&){sent=ok;});
    QVERIFY(sent && !request.isEmpty());
    QCOMPARE(QJsonDocument::fromJson(wire->custom).object()["id"].toString(),request);
    QVERIFY(wire->lastText().isEmpty());
    QJsonObject result{{"ns","maichat.session.relay"},{"v",1},{"kind","result"},{"share","grant"},
                       {"id","reply"},{"replyTo",request},{"text","invalid"}};
    auto send=[&]{ emit wire->customMessageReceived("bob",QJsonDocument(result).toJson(QJsonDocument::Compact)); };
    send();
    QVERIFY(app.chatState().messagesWith("bob").isEmpty());
    result["text"]="answer";
    send();send();
    QTRY_COMPARE(app.chatState().messagesWith("bob").size(),1);
    const auto row=app.chatState().messagesWith("bob").first();
    QCOMPARE(row.origin,RemoteIMMessageOrigin::Machine);
    QVERIFY(row.text.endsWith("answer"));
    QCOMPARE(replies,3);
    QVERIFY(wire->lastText().isEmpty());
}

QTEST_MAIN(RemoteIMApplicationTest)
#include "RemoteIMApplicationTest.moc"

// The ordinary composer is identical for both adapters. The explicit trial
// must not fall back to the fake Tencent client even after a lost response.
void RemoteIMApplicationTest::nativeTrialUsesSameChatEntryAndConfirmsAfterPersistence() {
    QTemporaryDir dir;
    const auto path = dir.filePath("trial.sqlite");
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* other = client.get();
    int sends = 0, acks = 0, settings = 0;
    int unreadQueries = 0;
    bool readOnPhone = false;
    bool pinned=false;
    auto post = [&](std::string op, std::string payload, DesktopChatReply done) {
        const auto body = QJsonDocument::fromJson(QByteArray::fromStdString(payload)).object();
        if (op == "connect") {
            done(200,R"({"ok":true,"user_id":"owner"})");
        } else if (op == "watch") {
            done(200,R"({"cursor":"profile","profiles":{},"status":{}})");
        } else if (op == "preferences") {
            done(200,pinned ? R"({"rooms":[{"room":"direct:peer","pinned":true,"muted":false}]})" : R"({"rooms":[]})");
        } else if (op == "conversations") {
            ++unreadQueries;
            // A stale snapshot with zero unread must not clear a later delivery.
            const std::string latest = readOnPhone ? "mi_in" : "mi_old";
            done(200, R"({"more":false,"conversations":[{"room":"direct:peer","unread":0,"last":{"id":")"
                + latest + R"(","operation":"in","group_id":"","sender":"peer","receiver":"owner","kind":"text","content":"back","created":123001}}]})");
        } else if (op == "set-preferences") {
            pinned=body["pinned"].toBool();
            done(200,R"({"ok":true})");
        } else if (op == "recall") {
            done(200,R"({"ok":true})");
        } else if (op == "send") {
            ++sends;
            QCOMPARE(body["receiver"].toString(), "peer");
            QVERIFY(!body["operation"].toString().isEmpty());
            if (sends == 1) done(200, R"({"ok":true,"id":"mi_out","created":123000})");
            else done(503, "{}");
        } else if (op == "blocked") {
            done(200, R"({"users":["blocked"]})");
        } else if (op == "poll") {
            done(200, R"({"more":false,"messages":[{"operation":"in","group_id":"","delivery_id":"mail","id":"mi_in","sender":"peer","receiver":"owner","kind":"text","content":"back","created":123001}]})");
        } else if (op == "ack") {
            QCOMPARE(body["ids"].toArray().first().toString(), "mail");
            ++acks;
            done(200, "{}");
        }
    };
    DesktopIMBindings bindings;
    bindings.post = std::move(post);
    bindings.account = [](std::string method, std::string route, std::string, DesktopChatReply done) {
        QCOMPARE(method, std::string("GET"));
        QCOMPARE(route, std::string("/v1/friends"));
        done(200, R"({"friends":[{"account_id":"a","im_user_id":"peer","nickname":"Peer"}]})");
    };
    RemoteIMApplication app("owner", std::move(client), std::make_unique<LocalMessageDatabase>(path),
                            nullptr, std::move(bindings));
    app.connectToService(123456, "unused");
    // Neither list may silently fall back to the platform client.
    app.imClient().Friends().GetFriendList({[&](const auto& rows) {
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows.front().userID, std::string("peer"));
        ++settings;
    }, {}});
    app.imClient().Friends().GetBlackList({[&](const auto& rows) {
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows.front(), std::string("blocked"));
        ++settings;
    }, {}});
    QCOMPARE(settings, 2);
    QVERIFY(other->connectedUserId().isEmpty());
    QVERIFY(app.connectionReady());
    app.changePreference("peer",false,true);
    QVERIFY(app.pinned("direct:peer"));
    app.addContact("peer", "Peer");
    app.chatState().setPeerViewSuspended(true);
    int notifications = 0;
    const auto token = app.imClient().Events().AddAdvancedMsgListener([&](const IM::ReceivedMessage& item) {
        QCOMPARE(item.messageID, std::string("mi_in"));
        QCOMPARE(item.sender, std::string("peer"));
        QCOMPARE(item.content.text, std::string("back"));
        ++notifications;
    });
    app.sendText("one");
    app.sendText("two");
    QCOMPARE(sends, 2);
    QVERIFY(other->lastTextPeerId().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(acks > 0, 4000);
    QTRY_COMPARE(app.chatState().messagesWith("peer").size(), 3);
    QTRY_COMPARE(notifications, 1);
    QTRY_COMPARE(app.chatState().unreadCount("peer"), 1);
    QTRY_VERIFY_WITH_TIMEOUT(unreadQueries > 0, 2500);
    QCOMPARE(app.chatState().unreadCount("peer"), 1);
    readOnPhone = true;
    QTRY_COMPARE_WITH_TIMEOUT(app.chatState().unreadCount("peer"), 0, 6000);
    app.imClient().Events().RemoveAdvancedMsgListener(token);
    const auto list = app.chatState().messagesWith("peer");
    QVERIFY(std::any_of(list.begin(),list.end(),[](const auto& m){return m.id=="mi_in" && m.text=="back";}));
    app.recallNative("mi_out");
    const auto wasRecalled=[&] {
        const auto after=app.chatState().messagesWith("peer");
        return std::any_of(after.begin(),after.end(),[](const auto& m){return m.id=="mi_out" && m.text==QStringLiteral("消息已撤回");});
    };
    QTRY_VERIFY(wasRecalled());
}
