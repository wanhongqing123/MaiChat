// 文件作用：验证桌面端腾讯 IM SDK 发收消息、附件字段和状态同步。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include "RemoteToolTestData.h"
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QSet>
#include <QTest>
#include <QTemporaryDir>
#include <QFile>
#include <QCoreApplication>
#include <QThread>
#include <atomic>
#include <memory>
#include <thread>

#include "im/TimSdkApi.h"
#include "im/TimSdkRemoteIMClient.h"

namespace {

class FakeTimSdkApi final : public TimSdkApi {
public:
    int init(quint64 sdkAppId, const QString& jsonConfig) override {
        initializedSdkAppId = sdkAppId;
        initConfig = jsonConfig;
        return initResult;
    }

    void uninit() override { uninitCalled = true; }

    int login(const QString& userId, const QString& userSig, TimSdkCompletion completion) override {
        loginUserId = userId;
        loginUserSig = userSig;
        if (completion) completion(loginCode, loginCode == 0 ? QString() : QStringLiteral("login failed"), QString());
        return loginResult;
    }

    int logout(TimSdkCompletion completion) override {
        logoutCalled = true;
        if (completion) completion(0, QString(), QString());
        return 0;
    }

    int sendMessage(const QString& conversationId,
                    int conversationType,
                    const QString& jsonMessage,
                    TimSdkCompletion completion) override {
        lastConversationId = conversationId;
        lastConversationType = conversationType;
        lastJsonMessage = jsonMessage;
        if (completion) completion(sendCode, sendCode == 0 ? QString() : QStringLiteral("send failed"), sendPayload);
        return sendResult;
    }

    int getConversationList(TimSdkCompletion completion) override {
        conversationListRequested = true;
        ++conversationListRequestCount;
        if (completion) completion(0, QString(), conversationListPayload);
        return 0;
    }

    void setConversationEventCallback(TimSdkConversationEventCallback callback) override {
        conversationEventCallback = std::move(callback);
    }

    int createGroup(const QString& request, TimSdkCompletion completion) override {
        createGroupRequest = request;
        if (completion) completion(createGroupCode,
                                   createGroupCode == 0 ? QString() : QStringLiteral("create failed"),
                                   createGroupPayload);
        return 0;
    }

    int getJoinedGroupList(TimSdkCompletion completion) override {
        joinedGroupRequested = true;
        if (completion) completion(0, {}, joinedGroupPayload);
        return 0;
    }

    int getGroupInfoList(const QString& request, TimSdkCompletion completion) override {
        groupInfoRequest = request;
        if (completion) completion(0, {}, groupInfoPayload);
        return 0;
    }

    int cleanConversationUnread(const QString& conversationId,
                                TimSdkCompletion completion) override {
        markedConversationId = conversationId;
        if (completion) completion(0, {}, {});
        return 0;
    }

    int getFriendList(TimSdkCompletion completion) override {
        friendListRequested = true;
        if (deferFriendList) {
            deferredFriendLists.append(std::move(completion));
            return 0;
        }
        if (completion) completion(0, QString(), friendListPayload);
        return 0;
    }

    int getUserProfiles(const QString& request, TimSdkCompletion completion) override {
        profileRequest = request;
        profileRequests.append(QJsonDocument::fromJson(request.toUtf8()).object());
        if (deferUserProfiles)
            deferredUserProfiles.append(std::move(completion));
        else if (completion)
            completion(profileCode, {}, profilePayload);
        return 0;
    }

    int modifySelfProfile(const QString& request, TimSdkCompletion completion) override {
        selfProfileRequest = request;
        ++selfProfileModificationCount;
        if (deferProfileModification) deferredProfileModification = std::move(completion);
        else if (completion) completion(profileModificationCode, {}, {});
        return profileModificationReturn;
    }

    void setSelfInfoUpdatedCallback(TimSdkReceiveMessagesCallback callback) override {
        selfInfoCallback = std::move(callback);
    }

    QString profileRequest;
    QList<QJsonObject> profileRequests;
    QList<TimSdkCompletion> deferredUserProfiles;
    bool deferUserProfiles = false;
    int profileCode = 0;
    QString selfProfileRequest;
    int selfProfileModificationCount = 0;
    int profileModificationCode = 0;
    int profileModificationReturn = 0;
    bool deferProfileModification = false;
    TimSdkCompletion deferredProfileModification;
    QString profilePayload;
    TimSdkReceiveMessagesCallback selfInfoCallback;
    TimSdkConversationEventCallback conversationEventCallback;

    int deleteFriend(const QString& jsonRequest, TimSdkCompletion completion) override {
        operations.append(QStringLiteral("deleteFriend"));
        deleteFriendRequest = jsonRequest;
        if (completion) completion(deleteFriendCode,
                                   deleteFriendCode == 0 ? QString() : QStringLiteral("delete friend failed"),
                                   QString());
        return deleteFriendCode;
    }

    int addFriend(const QString& jsonRequest, TimSdkCompletion completion) override {
        addFriendRequest = jsonRequest;
        if (completion) completion(addFriendCode, {}, {});
        return 0;
    }

    int getFriendApplications(const QString& jsonRequest, TimSdkCompletion completion) override {
        getApplicationsRequest = jsonRequest;
        if (completion) completion(0, {}, applicationPayload);
        return 0;
    }

    int decideFriendApplication(const QString& jsonRequest, TimSdkCompletion completion) override {
        decideApplicationRequest = jsonRequest;
        if (completion) completion(0, {}, {});
        return 0;
    }

    int deleteConversation(const QString& conversationId,
                           int conversationType,
                           TimSdkCompletion completion) override {
        operations.append(QStringLiteral("deleteConversation"));
        deletedConversationId = conversationId;
        deletedConversationType = conversationType;
        if (completion)
            completion(deleteConversationCode,
                       deleteConversationCode == 0 ? QString() : QStringLiteral("delete conversation failed"),
                       QString());
        return deleteConversationCode;
    }

    TimSdkReceiveMessagesCallback recallCallback;
    QJsonObject revoked;
    int revokeCode = 0;
    bool hasRecallAPI() const override { return true; }
    void setRecallCallback(TimSdkReceiveMessagesCallback callback) override { recallCallback = std::move(callback); }
    int recallRequest(RecallOperation op, const QString& room, int type, const QString& json,
                      TimSdkCompletion completion) override {
        if (op == RecallOperation::Locate) {
            completion(0, {}, QString::fromUtf8(QJsonDocument(found).toJson()));
        } else {
            revoked = QJsonDocument::fromJson(json.toUtf8()).object();
            if (revoked["message_conv_id"] != room || revoked["message_conv_type"] != type) revokeCode = -1;
            completion(revokeCode, {}, {});
        }
        return 0;
    }
    bool receiptAvailable = false;
    QJsonArray found, receiptRows, receiptsSent;
    TimSdkCompletion heldLookup;
    bool holdLookup = false;
    bool hasReceiptAPI() const override { return receiptAvailable; }
    int receiptRequest(ReceiptOperation op, const QString& json, TimSdkCompletion completion) override {
        if (op == ReceiptOperation::Find && holdLookup) {
            heldLookup = std::move(completion);
            return 0;
        }
        if (op == ReceiptOperation::Send) receiptsSent = QJsonDocument::fromJson(json.toUtf8()).array();
        const auto rows = op == ReceiptOperation::Find ? found : receiptRows;
        completion(0, {}, QString::fromUtf8(QJsonDocument(rows).toJson()));
        return 0;
    }

    int getMessageList(const QString& conversationId,
                       int conversationType,
                       const QString& jsonRequest,
                       TimSdkCompletion completion) override {
        historyConversationId = conversationId;
        historyConversationType = conversationType;
        historyRequest = jsonRequest;
        historyRequests.append(QJsonDocument::fromJson(jsonRequest.toUtf8()).object());
        if (holdHistoryCallbacks) {
            heldHistoryCallbacks.append(std::move(completion));
        } else if (completion) {
            const auto payload = historyPayloads.isEmpty() ? historyPayload : historyPayloads.takeFirst();
            completion(0, QString(), payload);
        }
        return 0;
    }

    void addReceiveMessageCallback(TimSdkReceiveMessagesCallback callback) override {
        receiveCallback = std::move(callback);
    }

    void removeReceiveMessageCallback() override { receiveCallback = nullptr; }

    void emitMessages(const QJsonArray& messages) {
        emitPayload(QString::fromUtf8(QJsonDocument(messages).toJson(QJsonDocument::Compact)));
    }
    void emitPayload(const QString& payload) {
        if (receiveCallback) {
            receiveCallback(payload);
        }
        QCoreApplication::processEvents();
    }

    int initResult = 0;
    int loginResult = 0;
    int loginCode = 0;
    int addFriendCode = 0;
    int sendResult = 0;
    int sendCode = 0;
    int createGroupCode = 0;
    quint64 initializedSdkAppId = 0;
    QString initConfig;
    QString loginUserId;
    QString loginUserSig;
    QString lastConversationId;
    int lastConversationType = 0;
    QString lastJsonMessage;
    QString createGroupRequest;
    QString createGroupPayload;
    QString joinedGroupPayload = QStringLiteral("[]");
    QString groupInfoRequest;
    QString groupInfoPayload;
    QString markedConversationId;
    bool joinedGroupRequested = false;
    QString sendPayload;
    bool conversationListRequested = false;
    int conversationListRequestCount = 0;
    bool friendListRequested = false;
    bool deferFriendList = false;
    QList<TimSdkCompletion> deferredFriendLists;
    int deleteFriendCode = 0;
    int deleteConversationCode = 0;
    QString deleteFriendRequest;
    QString addFriendRequest;
    QString getApplicationsRequest;
    QString decideApplicationRequest;
    QString applicationPayload;
    QString deletedConversationId;
    int deletedConversationType = 0;
    QStringList operations;
    QString conversationListPayload;
    QString friendListPayload;
    QString historyConversationId;
    int historyConversationType = 0;
    QString historyRequest;
    QString historyPayload;
    QList<QString> historyPayloads;
    QList<QJsonObject> historyRequests;
    QList<TimSdkCompletion> heldHistoryCallbacks;
    bool holdHistoryCallbacks = false;
    bool logoutCalled = false;
    bool uninitCalled = false;
    TimSdkReceiveMessagesCallback receiveCallback;
};

QJsonObject firstElement(const QString& jsonMessage) {
    const QJsonObject message = QJsonDocument::fromJson(jsonMessage.toUtf8()).object();
    return message.value(QStringLiteral("message_elem_array")).toArray().first().toObject();
}

QJsonObject messageMetadata(const QString& jsonMessage) {
    const QJsonObject message = QJsonDocument::fromJson(jsonMessage.toUtf8()).object();
    const QString metadataText =
        message.value(QStringLiteral("message_cloud_custom_str")).toString();
    return QJsonDocument::fromJson(metadataText.toUtf8()).object();
}

}  // namespace

class TimSdkRemoteIMClientTest : public QObject {
    Q_OBJECT

private slots:
    void loginAndConversationRefreshNeverRequestMessageHistory();
    void sdkDeliveredToolPartsRemainCompleteWithoutHistoryPull();
    void sdkDeliveredTextAndToolFramesNeverRequestHistory();
    void sdkDeliveryRejectsOldCallbacksAfterAccountOrProfileChange();
    void incompleteAndRepeatedToolDeliveryNeverRequestsMissingParts();
    void toolCustomFramesStaySeparateInSdkDeliveryWithoutHistoryPull();
    void avatarUpdateWaitsForSdkAndRejectsOldLoginCallbacks();
    void loadsAndUpdatesOwnAvatarWithoutAddingSelfAsContact();
    void sparseSelfUpdateDoesNotDiscardInitialAvatar();
    void staleInitialProfileCannotReplaceNewAvatar_data();
    void staleInitialProfileCannotReplaceNewAvatar();
    void activityUsesOnlineCustomTransportWithoutHistory();
    void obsoleteFriendSessionFramesAreIgnored();
    void connectsThroughSdkAndSendsTextAndImage();
    void sendsApprovalDecisionAsV2CloudInteraction();
    void sendsMachineApprovalRequestAndResolutionAsV2CloudInteractions();
    void refusesInvalidMachineApprovalBeforeSdkDispatch();
    void studioPacketsBypassOrdinaryHistory();
    void customC2CUsesAuthenticatedSenderAndBypassesChat();
    void commonQueriesAreScopedAndNeverDeliverHistory();
    void recallResolvesTheOriginalSdkObjectAndRejectsOldLogins();
    void receiptsStayInOneConversationAndLogin();
    void sendsImageWithTextAsSingleMultiElemMessage();
    void explainsTencentMediaSizeErrors();
    void sendsVideoWithEverySdkRequiredField();
    void sendsVideoWithTextAsSingleMultiElemMessage();
    void machineQuotedTextUsesExistingMetadataEnvelope();
    void machineImageAndFilePreserveNativeElementsCaptionAndQuote();
    void machineVideoPreservesRequiredFieldsAndQuote();
    void unsupportedMachineMediaNeverFallsBackToHumanSend();
    void refusesVideoWithoutDurationOrCover();
    void deletesFriendAndConversationThroughSdk();
    void requestsAndAcceptsFriendThroughSdk();
    void fetchesContactsAndConversationsWithoutHistoryAfterLogin();
    void friendAvatarCallbacksStayOnOwnerAndIgnoreStaleWork();
    void explicitPeerProfilesAreForcedBoundedAndRestrictedToRequestedIds();
    void explicitPeerProfileGenerationsAndAuthorityStayWithinLogin();
    void emitsIncomingTextAndImageFromSdkMessages();
    void emitsIncomingApprovalRequestFromV2CloudMetadata();
    void emitsIncomingApprovalResolutionFromV2CloudMetadata();
    void acceptsNewerCloudMetadataVersionAndIgnoresUnknownKeys();
    void emitsIncomingGenericFileWithRealMimeType();
    void ordinaryFileDescriptorsStayBoundToTheirNativeElement();
    void mergesCaptionIntoGenericFileMessage();
    void acceptsSdkDeliveredFileWithoutHistoryPull();
    void emitsIncomingVoiceWithLocalPath();
    void emitsIncomingVideoWithLocalPath();
    void mergesCaptionIntoIncomingVideoMessage();
    void rejectsMissingCredentials();
    void createsWorkGroupWithExactActivationAndKeepsGroupTrafficOutOfDirectChat();
    void updatesGroupUnreadAfterConversationSyncCompletes();
    void sdkDeliveredGroupMessagesKeepTheirSequenceWithoutHistoryPull();
    void reportsCreatedGroupWhenActivationFailsWithoutCreatingAgain();
    void liveReadinessPreservesEnvelopeOrderAndRejectsOldConnection();
    void rawMetadataBoundaryPrecedesQueuedParseAndCompletesWithoutMediaDownload();
};

void TimSdkRemoteIMClientTest::loginAndConversationRefreshNeverRequestMessageHistory() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->holdHistoryCallbacks = true;
    fake->conversationListPayload = QStringLiteral(
        "[{\"conv_id\":\"owned-peer\",\"conv_type\":1,"
        "\"conv_face_url\":\"https://example.invalid/owned.png\"},"
        "{\"conv_id\":\"owned-group\",\"conv_type\":2,\"conv_unread_num\":2}]");
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy contacts(&client, &RemoteIMClient::contactsReceived);
    bool loggedIn = false;
    client.connectToService(123456, QStringLiteral("owned-owner"), QStringLiteral("owned-signature"),
                            [&](bool ok, const QString&) { loggedIn = ok; });
    QVERIFY(loggedIn);
    QTRY_VERIFY(!contacts.isEmpty());
    QVERIFY(fake->conversationListRequested);
    QCOMPARE(fake->historyRequests.size(), 0);
    QVERIFY(fake->conversationEventCallback);
    const int lists = fake->conversationListRequestCount;
    fake->conversationEventCallback(4, {});
    QTRY_VERIFY(fake->conversationListRequestCount > lists);
    QCOMPARE(fake->historyRequests.size(), 0);
    client.disconnectFromService({});
    client.connectToService(123456, QStringLiteral("owned-owner"), QStringLiteral("owned-reconnect"), {});
    QTRY_VERIFY(fake->conversationListRequestCount > lists + 1);
    QCOMPARE(fake->historyRequests.size(), 0);
    QVERIFY(fake->heldHistoryCallbacks.isEmpty());
}

void TimSdkRemoteIMClientTest::avatarUpdateWaitsForSdkAndRejectsOldLoginCallbacks() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto *fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("test-sig"), {});
    QSignalSpy profileChanges(&client, &RemoteIMClient::selfProfileReceived);
    fake->deferProfileModification = true;
    bool finished = false;
    bool updated = false;
    client.setSelfAvatar(QStringLiteral("https://example.invalid/avatars/new.jpg"),
                         [&](bool ok, const QString &) {
                             finished = true;
                             updated = ok;
                         });
    QVERIFY(!finished);
    QVERIFY(profileChanges.isEmpty());
    const auto request = QJsonDocument::fromJson(fake->selfProfileRequest.toUtf8()).object();
    QCOMPARE(request.size(), 1);
    QCOMPARE(request.value(QStringLiteral("user_profile_item_face_url")).toString(),
             QStringLiteral("https://example.invalid/avatars/new.jpg"));
    auto commit = std::move(fake->deferredProfileModification);
    commit(0, {}, {});
    QVERIFY(finished && updated);
    QCOMPARE(profileChanges.size(), 1);
    commit(0, {}, {});
    QCOMPARE(profileChanges.size(), 1);
    finished = false;
    updated = true;
    client.setSelfAvatar(QStringLiteral("https://example.invalid/avatars/late.jpg"),
                         [&](bool ok, const QString &) {
                             finished = true;
                             updated = ok;
                         });
    auto stale = std::move(fake->deferredProfileModification);
    client.disconnectFromService({});
    fake->deferProfileModification = false;
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("new-sig"), {});
    const int beforeStale = profileChanges.size();
    stale(0, {}, {});
    QVERIFY(finished && !updated);
    QCOMPARE(profileChanges.size(), beforeStale);
    const int sent = fake->selfProfileModificationCount;
    client.setSelfAvatar(QStringLiteral("https://example.invalid/avatar?signature=forbidden"),
                         [&](bool ok, const QString &) { QVERIFY(!ok); });
    QCOMPARE(fake->selfProfileModificationCount, sent);
    bool accountStillCurrent = true;
    fake->deferProfileModification = true;
    finished = false;
    client.setSelfAvatar(
        QStringLiteral("https://example.invalid/avatars/guarded.jpg"),
        [&](bool ok, const QString &) {
            finished = true;
            updated = ok;
        },
        [&] { return accountStillCurrent; });
    auto guarded = std::move(fake->deferredProfileModification);
    accountStillCurrent = false;
    guarded(0, {}, {});
    QVERIFY(finished && !updated);
    QCOMPARE(profileChanges.size(), beforeStale);
    const int beforeGuardedSend = fake->selfProfileModificationCount;
    client.setSelfAvatar(
        QStringLiteral("https://example.invalid/avatars/not-sent.jpg"),
        [&](bool ok, const QString &) { QVERIFY(!ok); }, [] { return false; });
    QCOMPARE(fake->selfProfileModificationCount, beforeGuardedSend);
}

void TimSdkRemoteIMClientTest::loadsAndUpdatesOwnAvatarWithoutAddingSelfAsContact() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->profilePayload = QString::fromUtf8(
        R"([{"user_profile_identifier":"owner","user_profile_nick_name":"Owner","user_profile_face_url":"https://examp)"
            R"(le.com/first.jpg"}])");
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy profiles(&client, &RemoteIMClient::selfProfileReceived);
    QSignalSpy contacts(&client, &RemoteIMClient::contactsReceived);
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    QCOMPARE(profiles.size(), 1);
    QCOMPARE(profiles.last().at(2).toString(), QStringLiteral("https://example.com/first.jpg"));
    QCOMPARE(contacts.size(), 0);
    const QJsonObject request = QJsonDocument::fromJson(fake->profileRequest.toUtf8()).object();
    QVERIFY(request.value(QStringLiteral("friendship_getprofilelist_param_force_update")).toBool());
    QVERIFY(bool(fake->selfInfoCallback));
    fake->selfInfoCallback(QString::fromUtf8(
        R"({"user_profile_identifier":"owner","user_profile_face_url":"https://example.com/new.jpg"})"));
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.last().at(2).toString(), QStringLiteral("https://example.com/new.jpg"));
    fake->selfInfoCallback(QString::fromUtf8(
        R"({"user_profile_identifier":"other","user_profile_face_url":"https://example.com/other.jpg"})"));
    QCOMPARE(profiles.size(), 2);
    client.disconnectFromService({});
    QVERIFY(!fake->selfInfoCallback);
}

void TimSdkRemoteIMClientTest::sparseSelfUpdateDoesNotDiscardInitialAvatar() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->deferUserProfiles = true;
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy profiles(&client, &RemoteIMClient::selfProfileReceived);
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    QCOMPARE(fake->deferredUserProfiles.size(), 1);
    // 登录后的权限/昵称推送可以抢在完整资料回执前到达，不能让未变更的头像永远缺失。
    fake->selfInfoCallback(QString::fromUtf8(
        R"({"user_profile_identifier":"owner","user_profile_nick_name":"New Name"})"));
    fake->deferredUserProfiles.takeFirst()(0, {}, QString::fromUtf8(
        R"([{"user_profile_identifier":"owner","user_profile_nick_name":"Old Name","user_profile_face_url":"https://example.invalid/owned.jpg"}])"));
    QVERIFY(!profiles.isEmpty());
    QCOMPARE(profiles.last().at(1).toString(), QStringLiteral("New Name"));
    QCOMPARE(profiles.last().at(2).toString(), QStringLiteral("https://example.invalid/owned.jpg"));
}

void TimSdkRemoteIMClientTest::staleInitialProfileCannotReplaceNewAvatar_data() {
    QTest::addColumn<QString>("newAvatar");
    QTest::newRow("changed") << QStringLiteral("https://example.invalid/new.jpg");
    QTest::newRow("explicitly-cleared") << QString();
}

void TimSdkRemoteIMClientTest::staleInitialProfileCannotReplaceNewAvatar() {
    QFETCH(QString, newAvatar);
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->deferUserProfiles = true;
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy profiles(&client, &RemoteIMClient::selfProfileReceived);
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    const QJsonObject push{{QStringLiteral("user_profile_identifier"), QStringLiteral("owner")},
                           {QStringLiteral("user_profile_face_url"), newAvatar}};
    fake->selfInfoCallback(QString::fromUtf8(QJsonDocument(push).toJson(QJsonDocument::Compact)));
    fake->deferredUserProfiles.takeFirst()(0, {}, QString::fromUtf8(
        R"([{"user_profile_identifier":"owner","user_profile_nick_name":"Owner","user_profile_face_url":"https://example.invalid/old.jpg"}])"));
    QCOMPARE(profiles.last().at(1).toString(), QStringLiteral("Owner"));
    QCOMPARE(profiles.last().at(2).toString(), newAvatar);
    // 登出后即使旧查询回调仍到达，也不能更新其它账号。
    client.disconnectFromService({});
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    auto stale = fake->deferredUserProfiles.takeFirst();
    client.disconnectFromService({});
    const int before = profiles.size();
    stale(0, {}, QString::fromUtf8(QJsonDocument(push).toJson(QJsonDocument::Compact)));
    QCOMPARE(profiles.size(), before);
}

void TimSdkRemoteIMClientTest::obsoleteFriendSessionFramesAreIgnored() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "owner", "test-sig", {});
    QSignalSpy messages(&client, &RemoteIMClient::liveMessagesReceived);
    const QJsonObject wire{{"message_conv_type",1},{"message_sender","peer"},{"message_conv_id","peer"},
        {"message_elem_array",QJsonArray{QJsonObject{{"elem_type",3},
            {"custom_elem_data",R"({"namespace":"maichat-friend-session","version":1,"text":"obsolete"})"}}}}};
    fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QCoreApplication::processEvents();
    QCOMPARE(messages.size(), 0);
}

// 临时活动状态走在线自定义消息，不落入历史，也不能污染普通消息列表。
void TimSdkRemoteIMClientTest::activityUsesOnlineCustomTransportWithoutHistory() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("test-sig"), {});
    client.sendActivity(QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("typing:1"), RemoteIMActivityKind::HumanTyping,
                                true, 12000, 1}, {});
    auto wire = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QVERIFY(wire.value(QStringLiteral("message_is_online_msg")).toBool());
    QVERIFY(wire.value(QStringLiteral("message_is_excluded_from_unread_count")).toBool());
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("elem_type")).toInt(), 3);
    // 使用与 iOS/JS 一致的独立线格式样本，不靠本端编码器自编码再自解码。
    QJsonObject element{{QStringLiteral("elem_type"), 3},
        {QStringLiteral("custom_elem_data"), QStringLiteral(
            "{\"namespace\":\"multi-ai-code-activity\",\"version\":2,\"activityId\":\"machine:1\","
            "\"sequence\":1,\"kind\":\"machine-tool\",\"active\":true,"
            "\"startedAtMs\":1700000000000,\"taskStartedAtMs\":1699999995000,"
            "\"ttlMs\":12000}")}};
    wire[QStringLiteral("message_sender")] = QStringLiteral("peer");
    wire[QStringLiteral("message_elem_array")] = QJsonArray{element};
    int activityCount = 0;
    connect(&client, &RemoteIMClient::activityReceived, this,
            [&](const QString& peer, const RemoteIMActivitySignal& signal) {
        QCOMPARE(peer, QStringLiteral("peer"));
        QCOMPARE(signal.kind, RemoteIMActivityKind::MachineTool);
        QCOMPARE(signal.startedAtMs, 1700000000000);
        QCOMPARE(signal.taskStartedAtMs, 1699999995000);
        ++activityCount;
    });
    QSignalSpy messages(&client, &RemoteIMClient::liveMessagesReceived);
    fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QCOMPARE(activityCount, 1);
    QCOMPARE(messages.size(), 0);

    // v1 和不完整 v2 帧属于已退役活动协议；接收方不能替它们编造时间戳。
    element[QStringLiteral("custom_elem_data")] = QStringLiteral(
        "{\"namespace\":\"multi-ai-code-activity\",\"version\":1,\"activityId\":\"machine:old\","
        "\"sequence\":1,\"kind\":\"machine-thinking\",\"active\":true,"
        "\"startedAtMs\":1700000000000,\"taskStartedAtMs\":1699999995000,"
        "\"ttlMs\":12000}");
    wire[QStringLiteral("message_elem_array")] = QJsonArray{element};
    fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QCOMPARE(activityCount, 1);

    element[QStringLiteral("custom_elem_data")] = QStringLiteral(
        "{\"namespace\":\"multi-ai-code-activity\",\"version\":2,\"activityId\":\"machine:incomplete\","
        "\"sequence\":1,\"kind\":\"machine-thinking\",\"active\":true,\"ttlMs\":12000}");
    wire[QStringLiteral("message_elem_array")] = QJsonArray{element};
    fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QCOMPARE(activityCount, 1);
}

// 模拟 SDK 登录后发送文本和图片，核对真实传给 SDK 的字段和回调顺序。
void TimSdkRemoteIMClientTest::connectsThroughSdkAndSendsTextAndImage() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));

    bool connected = false;
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"),
                            [&](bool ok, const QString&) { connected = ok; });

    QVERIFY(connected);
    QCOMPARE(fake->initializedSdkAppId, 123456ULL);
    QCOMPARE(fake->loginUserId, QStringLiteral("desktop-user"));
    QCOMPARE(fake->loginUserSig, QStringLiteral("sig-value"));
    QVERIFY(fake->receiveCallback != nullptr);

    bool textSent = false;
    RemoteIMSendReceipt sentReceipt;
    fake->sendPayload = QStringLiteral(
        "{\"message_msg_id\":\"sdk-sent-1\",\"message_server_time\":1700000001}");
    client.sendText(QStringLiteral("phone-user"), QStringLiteral("hello\nworld"),
                    [&](bool ok, const QString&, const RemoteIMSendReceipt& receipt) {
                        textSent = ok;
                        sentReceipt = receipt;
                    });
    QVERIFY(textSent);
    // 发送回执带 SDK 稳定 id 与服务端顺序（和漫游/实时投递使用同一排序键）。
    QCOMPARE(sentReceipt.remoteMessageId, QStringLiteral("sdk-sent-1#0"));
    QCOMPARE(sentReceipt.createdAtMillis, Q_INT64_C(1700000001) * 1000);
    QCOMPARE(fake->lastConversationId, QStringLiteral("phone-user"));
    QCOMPARE(fake->lastConversationType, 1);
    QJsonObject elem = firstElement(fake->lastJsonMessage);
    QCOMPARE(elem.value(QStringLiteral("elem_type")).toInt(), 0);
    QCOMPARE(elem.value(QStringLiteral("text_elem_content")).toString(), QStringLiteral("hello\nworld"));
    QJsonObject metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("namespace")).toString(), QStringLiteral("multi-ai-code"));
    QCOMPARE(metadata.value(QStringLiteral("version")).toInt(), 2);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("human"));

    // Voice owns one real sound element and a normal stable receipt.
    QTemporaryDir audioDir;
    QFile recording(audioDir.filePath("voice.m4a"));
    QVERIFY(recording.open(QIODevice::WriteOnly));
    QCOMPARE(recording.write("fixture"), 7);
    recording.close();
    RemoteIMSendReceipt audioReceipt;
    client.sendVoice("phone-user", recording.fileName(), 3,
        [&](bool ok, const QString&, const RemoteIMSendReceipt& r) { if (ok) audioReceipt = r; });
    QCOMPARE(audioReceipt.remoteMessageId, QStringLiteral("sdk-sent-1#0"));
    const auto sound = firstElement(fake->lastJsonMessage);
    QCOMPARE(sound["elem_type"].toInt(), 2);
    QCOMPARE(sound["sound_elem_file_size"].toInt(), 7);
    QCOMPARE(sound["sound_elem_file_time"].toInt(), 3);
    QCOMPARE(sound["sound_elem_file_path"].toString(), recording.fileName());
    QCOMPARE(QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object()["message_elem_array"].toArray().size(), 1);

    // 远程桌面和控制帧复用文本传输，但 AICLI 接收方不能把它们误作用户聊天输入。
    client.sendMachineText(QStringLiteral("phone-user"), QStringLiteral("protocol-frame"), {});
    metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("machine"));

    bool imageSent = false;
    client.sendImage(QStringLiteral("phone-user"), QStringLiteral("/tmp/outgoing.png"),
                     [&](bool ok, const QString&, const RemoteIMSendReceipt&) { imageSent = ok; });
    QVERIFY(imageSent);
    QCOMPARE(fake->lastConversationId, QStringLiteral("phone-user"));
    elem = firstElement(fake->lastJsonMessage);
    QCOMPARE(elem.value(QStringLiteral("elem_type")).toInt(), 1);
    QCOMPARE(elem.value(QStringLiteral("image_elem_orig_path")).toString(), QStringLiteral("/tmp/outgoing.png"));
    QCOMPARE(elem.value(QStringLiteral("image_elem_level")).toInt(), 0);
    metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
}

void TimSdkRemoteIMClientTest::sendsApprovalDecisionAsV2CloudInteraction() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));

    bool sent = false;
    client.sendApprovalDecision(
        QStringLiteral("phone-user"),
        QStringLiteral("approval-desktop-1"),
        RemoteIMApprovalAction::ApproveOnce,
        [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });

    QVERIFY(sent);
    QCOMPARE(
        firstElement(fake->lastJsonMessage).value(QStringLiteral("text_elem_content")).toString(),
        QStringLiteral("审批操作：同意本次"));
    const QJsonObject metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("version")).toInt(), 2);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
    const QJsonObject interaction = metadata.value(QStringLiteral("interaction")).toObject();
    QCOMPARE(interaction.value(QStringLiteral("kind")).toString(),
             QStringLiteral("approval-decision"));
    QCOMPARE(interaction.value(QStringLiteral("token")).toString(),
             QStringLiteral("approval-desktop-1"));
    QCOMPARE(interaction.value(QStringLiteral("action")).toString(),
             QStringLiteral("approve-once"));
}

void TimSdkRemoteIMClientTest::sendsMachineApprovalRequestAndResolutionAsV2CloudInteractions() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    const RemoteIMApprovalRequest request{
        QStringLiteral("approval-owned-1"),
        {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::ApprovePrefix, RemoteIMApprovalAction::Reject}};
    fake->sendPayload = QStringLiteral("{\"message_msg_id\":\"sdk-approval-1\",\"message_server_time\":1700000001}");
    bool sent = false;
    RemoteIMSendReceipt sentReceipt;
    client.sendMachineApprovalRequest(QStringLiteral("owned-peer"), QStringLiteral("Review the pending operation"),
                                      request, [&](bool ok, const QString&, const RemoteIMSendReceipt& receipt) {
                                          sent = ok;
                                          sentReceipt = receipt;
                                      });
    QVERIFY(sent);
    QCOMPARE(sentReceipt.remoteMessageId, QStringLiteral("sdk-approval-1#0"));
    QCOMPARE(sentReceipt.createdAtMillis, Q_INT64_C(1700000001) * 1000);
    QCOMPARE(fake->lastConversationId, QStringLiteral("owned-peer"));
    QCOMPARE(fake->lastConversationType, 1);
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("elem_type")).toInt(), 0);
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("text_elem_content")).toString(),
             QStringLiteral("Review the pending operation"));
    // 独立协议样本锁定机器来源、动作集合及持久文本；不能自编码再自解码掩盖字段错误。
    const auto expected = QJsonDocument::fromJson(R"({"namespace":"multi-ai-code","version":2,
        "origin":"machine","interaction":{"kind":"approval-request","token":"approval-owned-1",
        "actions":["approve-once","approve-prefix","reject"]}})")
                              .object();
    QCOMPARE(messageMetadata(fake->lastJsonMessage), expected);
    const auto wire = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(wire.value(QStringLiteral("message_elem_array")).toArray().size(), 1);
    QVERIFY(!wire.value(QStringLiteral("message_is_online_msg")).toBool());

    const RemoteIMApprovalRequest onceOnly{QStringLiteral("approval-once-only"),
                                           {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}};
    client.sendMachineApprovalRequest(QStringLiteral("owned-peer"), QStringLiteral("Review once"), onceOnly, {});
    QCOMPARE(messageMetadata(fake->lastJsonMessage)
                 .value(QStringLiteral("interaction"))
                 .toObject()
                 .value(QStringLiteral("actions"))
                 .toArray(),
             QJsonArray({QStringLiteral("approve-once"), QStringLiteral("reject")}));

    for (const auto action : {RemoteIMApprovalAction::Resolved, RemoteIMApprovalAction::AutoDeclined}) {
        client.sendMachineApprovalResolved(QStringLiteral("owned-peer"), QStringLiteral("Pending approval has ended"),
                                           {request.token, action}, {});
        const QString outcome =
            action == RemoteIMApprovalAction::Resolved ? QStringLiteral("resolved") : QStringLiteral("auto-declined");
        const auto expectedResolution =
            QJsonDocument::fromJson(
                QStringLiteral("{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"machine\","
                               "\"interaction\":{\"kind\":\"approval-resolved\",\"token\":\"approval-owned-1\","
                               "\"outcome\":\"%1\"}}")
                    .arg(outcome)
                    .toUtf8())
                .object();
        QCOMPARE(messageMetadata(fake->lastJsonMessage), expectedResolution);
    }

    fake->sendCode = 17;
    bool failed = false;
    client.sendMachineApprovalRequest(QStringLiteral("owned-peer"), QStringLiteral("Review once"), onceOnly,
                                      [&](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
                                          failed = !ok && !error.isEmpty() && receipt.remoteMessageId.isEmpty();
                                      });
    QVERIFY(failed);
}

void TimSdkRemoteIMClientTest::refusesInvalidMachineApprovalBeforeSdkDispatch() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    const RemoteIMApprovalRequest valid{QStringLiteral("approval-owned-2"),
                                        {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}};
    int failures = 0;
    const auto rejected = [&](bool ok, const QString& error, const RemoteIMSendReceipt& receipt) {
        QVERIFY(!ok);
        QVERIFY(!error.isEmpty());
        QVERIFY(receipt.remoteMessageId.isEmpty());
        ++failures;
    };
    const QList<RemoteIMApprovalRequest> invalid{
        {QStringLiteral("approval-"), valid.actions},
        {QStringLiteral("approval-bad.token"), valid.actions},
        {QStringLiteral("approval-") + QString(192, QLatin1Char('x')), valid.actions},
        {valid.token, {RemoteIMApprovalAction::Reject}},
        {valid.token,
         {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}},
        {valid.token, {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Resolved}},
        {valid.token, {RemoteIMApprovalAction::ApproveOnce, static_cast<RemoteIMApprovalAction>(999)}}};
    for (const auto& request : invalid) {
        client.sendMachineApprovalRequest(QStringLiteral("owned-peer"), QStringLiteral("Review"), request, rejected);
        QVERIFY(fake->lastJsonMessage.isEmpty());
    }
    for (const auto action : {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::ApprovePrefix,
                              RemoteIMApprovalAction::Reject, static_cast<RemoteIMApprovalAction>(999)}) {
        client.sendMachineApprovalResolved(QStringLiteral("owned-peer"), QStringLiteral("Ended"), {valid.token, action},
                                           rejected);
        QVERIFY(fake->lastJsonMessage.isEmpty());
    }
    client.sendMachineApprovalResolved(QStringLiteral("owned-peer"), QStringLiteral("Ended"),
                                       {QStringLiteral("bad-token"), RemoteIMApprovalAction::Resolved}, rejected);
    client.sendMachineApprovalRequest({}, QStringLiteral("Review"), valid, rejected);
    client.sendMachineApprovalRequest(QStringLiteral("owned-peer"), QStringLiteral("  "), valid, rejected);
    QCOMPARE(failures, invalid.size() + 7);
    QVERIFY(fake->lastJsonMessage.isEmpty());
}

// 图片和配文必须作为同一 SDK 消息提交，避免收件人看到两张分离卡片。
void TimSdkRemoteIMClientTest::studioPacketsBypassOrdinaryHistory() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "owner", "test-sig", {});
    QSignalSpy studio(&client, &RemoteIMClient::studioReceived);
    QSignalSpy messages(&client, &RemoteIMClient::liveMessagesReceived);
    bool success = false;
    const QByteArray frame=R"({"ns":"maistudio.session","v":1,"kind":"list","text":"sessions"})";
    auto completion=[&](bool ok,const QString&){success=ok;};
    client.sendStudio("ms_test",frame,{}, {},completion);
    QVERIFY(success);
    QCOMPARE(fake->lastConversationId,"ms_test");
    QCOMPARE(firstElement(fake->lastJsonMessage)["elem_type"].toInt(),3);
    QCOMPARE(firstElement(fake->lastJsonMessage)["custom_elem_data"].toString().toUtf8(),frame);
    QJsonObject wire{{"message_conv_type",1},{"message_sender","ms_test"},{"message_conv_id","ms_test"},
                     {"message_elem_array",QJsonArray{firstElement(fake->lastJsonMessage)}}};
    auto publish=[&]{fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));};
    publish();
    QTRY_COMPARE(studio.size(),1);
    const QByteArray metadata=R"({"namespace":"multi-ai-code","version":2,"origin":"human","studio":{"ns":"maistudio.session","v":1},"attachment":{"kind":"image","name":"原图.png","size":42}})";
    client.sendStudio("ms_test",metadata,"/tmp/owned.png","原图.png",completion);
    QVERIFY(success);
    const auto sent=QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(sent["message_elem_array"].toArray().size(),1);
    auto elem=firstElement(fake->lastJsonMessage);
    QCOMPARE(elem["elem_type"].toInt(),4);
    QCOMPARE(elem["file_elem_file_name"].toString(),"原图.png");
    QCOMPARE(sent["message_cloud_custom_str"].toString().toUtf8(),metadata);
    elem["file_elem_file_size"]=42;
    wire["message_cloud_custom_str"]=sent["message_cloud_custom_str"];
    wire["message_elem_array"]=QJsonArray{elem};
    publish();
    QTRY_COMPARE(studio.size(),2);
    wire["message_is_from_self"]=true; publish();
    wire["message_is_from_self"]=false;
    wire.remove("message_sender"); publish();
    wire["message_sender"]="ms_test";wire["message_conv_type"]=2;publish();
    wire["message_conv_type"]=1;wire["message_elem_array"]=QJsonArray{elem,elem};publish();
    QTest::qWait(50);
    QCOMPARE(studio.size(),2);
    QCOMPARE(messages.size(),0);
}

void TimSdkRemoteIMClientTest::sendsImageWithTextAsSingleMultiElemMessage() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);

    bool sent = false;
    client.sendImageWithText(QStringLiteral("phone-user"), QStringLiteral("/tmp/outgoing.png"), QStringLiteral("看这张图"),
                             false,
                             [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });
    QVERIFY(sent);
    QCOMPARE(fake->lastConversationId, QStringLiteral("phone-user"));
    QCOMPARE(fake->lastConversationType, 1);

    // 图片 + 配文合并成一条多元素消息：message_elem_array = [图片元素, 文本元素]。
    const QJsonObject message = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    const QJsonArray elems = message.value(QStringLiteral("message_elem_array")).toArray();
    QCOMPARE(elems.size(), 2);
    const QJsonObject imageElem = elems.at(0).toObject();
    QCOMPARE(imageElem.value(QStringLiteral("elem_type")).toInt(), 1);
    QCOMPARE(imageElem.value(QStringLiteral("image_elem_orig_path")).toString(), QStringLiteral("/tmp/outgoing.png"));
    QCOMPARE(imageElem.value(QStringLiteral("image_elem_level")).toInt(), 0);
    const QJsonObject textElem = elems.at(1).toObject();
    QCOMPARE(textElem.value(QStringLiteral("elem_type")).toInt(), 0);
    QCOMPARE(textElem.value(QStringLiteral("text_elem_content")).toString(), QStringLiteral("看这张图"));

    // 配文在上时，元素顺序**不能**跟着变：把文本元素放到附件前面，已经装出去的
    // 旧客户端（判到第一个元素是文本就 return）会把附件整条丢掉，而它们不会因为
    // 我们改了源码就自动变好。排版改由 cloudCustomData 的可选键承载，
    // 老客户端不认识就忽略，一张图都不会丢。
    sent = false;
    client.sendImageWithText(QStringLiteral("phone-user"), QStringLiteral("/tmp/outgoing.png"),
                             QStringLiteral("看这张图"), true,
                             [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });
    QVERIFY(sent);
    const QJsonObject aboveMessage =
        QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    const QJsonArray aboveElems =
        aboveMessage.value(QStringLiteral("message_elem_array")).toArray();
    QCOMPARE(aboveElems.size(), 2);
    QCOMPARE(aboveElems.at(0).toObject().value(QStringLiteral("elem_type")).toInt(), 1);
    QCOMPARE(aboveElems.at(1).toObject().value(QStringLiteral("elem_type")).toInt(), 0);

    const QJsonObject aboveMeta =
        QJsonDocument::fromJson(
            aboveMessage.value(QStringLiteral("message_cloud_custom_str")).toString().toUtf8())
            .object();
    QCOMPARE(aboveMeta.value(QStringLiteral("captionAbove")).toBool(), true);

    // 配文在下是默认，元数据里干脆不写这个键——老客户端连见都见不到。
    sent = false;
    client.sendImageWithText(QStringLiteral("phone-user"), QStringLiteral("/tmp/outgoing.png"),
                             QStringLiteral("看这张图"), false,
                             [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });
    QVERIFY(sent);
    const QJsonObject belowMeta =
        QJsonDocument::fromJson(
            QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object()
                .value(QStringLiteral("message_cloud_custom_str")).toString().toUtf8())
            .object();
    QVERIFY(!belowMeta.contains(QStringLiteral("captionAbove")));
}

namespace {

RemoteIMVideoPayload samplePayload() {
    RemoteIMVideoPayload video;
    video.videoPath = QStringLiteral("/tmp/screen-record.mp4");
    video.videoType = QStringLiteral("mp4");
    video.videoSizeBytes = 8 * 1024 * 1024;
    video.durationSeconds = 42;
    video.coverPath = QStringLiteral("/tmp/cover-1.jpg");
    video.coverType = QStringLiteral("jpg");
    video.coverSizeBytes = 51200;
    video.coverWidth = 1920;
    video.coverHeight = 1080;
    return video;
}

}  // namespace

void TimSdkRemoteIMClientTest::explainsTencentMediaSizeErrors() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "desktop-user", "sig-value", nullptr);
    fake->sendCode = 7005;
    QString error;
    const auto failed = [&](bool ok, const QString& detail, const RemoteIMSendReceipt&) {
        QVERIFY(!ok);
        error = detail;
    };
    client.sendFile("peer", "/tmp/owned.txt", "owned.txt", failed);
    QVERIFY(error.contains("文件") && error.contains("100 MB") && error.contains("7005"));
    client.sendImage("peer", "/tmp/owned.png", failed);
    QVERIFY(error.contains("图片") && error.contains("28 MB"));
    client.sendVideo("peer", samplePayload(), failed);
    QVERIFY(error.contains("视频") && error.contains("100 MB"));
    fake->sendCode = 7006;
    client.sendFile("peer", "/tmp/owned.txt", "owned.txt", failed);
    QCOMPARE(error, QString("send failed"));
}

void TimSdkRemoteIMClientTest::sendsVideoWithEverySdkRequiredField() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    bool sent = false;
    client.sendVideo(QStringLiteral("phone-user"), samplePayload(),
                     [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });

    QVERIFY(sent);
    QCOMPARE(fake->lastConversationId, QStringLiteral("phone-user"));
    QCOMPARE(fake->lastConversationType, 1);
    const QJsonObject elem = firstElement(fake->lastJsonMessage);
    // TIMElemType::kTIMElem_Video == 9。发错枚举 SDK 不会报错，只会发出一条对端解不出的消息。
    QCOMPARE(elem.value(QStringLiteral("elem_type")).toInt(), 9);
    QCOMPARE(elem.value(QStringLiteral("video_elem_video_path")).toString(),
             QStringLiteral("/tmp/screen-record.mp4"));
    QCOMPARE(elem.value(QStringLiteral("video_elem_video_type")).toString(), QStringLiteral("mp4"));
    QCOMPARE(elem.value(QStringLiteral("video_elem_video_size")).toInt(), 8 * 1024 * 1024);
    QCOMPARE(elem.value(QStringLiteral("video_elem_video_duration")).toInt(), 42);
    QCOMPARE(elem.value(QStringLiteral("video_elem_image_path")).toString(),
             QStringLiteral("/tmp/cover-1.jpg"));
    QCOMPARE(elem.value(QStringLiteral("video_elem_image_type")).toString(), QStringLiteral("jpg"));
    QCOMPARE(elem.value(QStringLiteral("video_elem_image_size")).toInt(), 51200);
    QCOMPARE(elem.value(QStringLiteral("video_elem_image_width")).toInt(), 1920);
    QCOMPARE(elem.value(QStringLiteral("video_elem_image_height")).toInt(), 1080);
    // 尺寸字段必须是整数字面量：SDK 那边用 jsoncpp 的 asUInt() 读，
    // 序列化成 8388608.0 这种带小数点的形式会读废。
    QVERIFY(fake->lastJsonMessage.contains(QStringLiteral("\"video_elem_video_size\":8388608")));
    const QJsonObject metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
}

void TimSdkRemoteIMClientTest::sendsVideoWithTextAsSingleMultiElemMessage() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);

    bool sent = false;
    client.sendVideoWithText(QStringLiteral("phone-user"), samplePayload(), QStringLiteral("录屏在这"), false,
                             [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });

    QVERIFY(sent);
    const QJsonObject message = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    const QJsonArray elems = message.value(QStringLiteral("message_elem_array")).toArray();
    QCOMPARE(elems.size(), 2);
    QCOMPARE(elems.at(0).toObject().value(QStringLiteral("elem_type")).toInt(), 9);
    QCOMPARE(elems.at(1).toObject().value(QStringLiteral("elem_type")).toInt(), 0);
    QCOMPARE(elems.at(1).toObject().value(QStringLiteral("text_elem_content")).toString(),
             QStringLiteral("录屏在这"));
}

void TimSdkRemoteIMClientTest::machineQuotedTextUsesExistingMetadataEnvelope() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    const RemoteIMQuote quote{QStringLiteral("owned-source#0"), QStringLiteral("owned-friend"),
                              QStringLiteral("owned source text"), QStringLiteral("text")};
    bool sent = false;
    client.sendMachineTextWithQuote(QStringLiteral("owned-friend"), QStringLiteral("owned reply"), quote, true,
        [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });
    QVERIFY(sent);
    const QJsonObject metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("namespace")).toString(), QStringLiteral("multi-ai-code"));
    QCOMPARE(metadata.value(QStringLiteral("version")).toInt(), 2);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("machine"));
    const QJsonObject wireQuote = metadata.value(QStringLiteral("quote")).toObject();
    QCOMPARE(wireQuote.value(QStringLiteral("msgId")).toString(), quote.msgId);
    QCOMPARE(wireQuote.value(QStringLiteral("sender")).toString(), quote.senderId);
    QCOMPARE(wireQuote.value(QStringLiteral("digest")).toString(), quote.digest);
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("text_elem_content")).toString(),
             QStringLiteral("owned reply"));
}

void TimSdkRemoteIMClientTest::machineImageAndFilePreserveNativeElementsCaptionAndQuote() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    const RemoteIMQuote quote{QStringLiteral("owned-source#0"), QStringLiteral("owned-friend"),
                              QStringLiteral("owned source caption"), QStringLiteral("image")};
    client.sendImageWithText(QStringLiteral("owned-friend"), QStringLiteral("/owned/result.png"),
                            QStringLiteral("owned image caption"), true, {});
    const QJsonObject humanImage = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(messageMetadata(fake->lastJsonMessage).value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
    bool imageSent = false;
    client.sendMachineImageWithText(QStringLiteral("owned-friend"), QStringLiteral("/owned/result.png"),
        QStringLiteral("owned image caption"), true, quote, true,
        [&](bool ok, const QString&, const RemoteIMSendReceipt&) { imageSent = ok; });
    QVERIFY(imageSent);
    const QJsonObject image = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(image.value(QStringLiteral("message_elem_array")), humanImage.value(QStringLiteral("message_elem_array")));
    auto metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("machine"));
    QVERIFY(metadata.value(QStringLiteral("captionAbove")).toBool());
    QCOMPARE(metadata.value(QStringLiteral("quote")).toObject().value(QStringLiteral("msgId")).toString(), quote.msgId);

    client.sendFileWithText(QStringLiteral("owned-friend"), QStringLiteral("/owned/report.pdf"),
                           QStringLiteral("report.pdf"), QStringLiteral("owned file caption"), false, {});
    const QJsonObject humanFile = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(messageMetadata(fake->lastJsonMessage).value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
    bool fileSent = false;
    client.sendMachineFileWithText(QStringLiteral("owned-friend"), QStringLiteral("/owned/report.pdf"),
        QStringLiteral("report.pdf"), QStringLiteral("owned file caption"), false, quote, true,
        [&](bool ok, const QString&, const RemoteIMSendReceipt&) { fileSent = ok; });
    QVERIFY(fileSent);
    const QJsonObject file = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(file.value(QStringLiteral("message_elem_array")), humanFile.value(QStringLiteral("message_elem_array")));
    metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("machine"));
    QVERIFY(!metadata.contains(QStringLiteral("captionAbove")));
    QCOMPARE(metadata.value(QStringLiteral("quote")).toObject().value(QStringLiteral("digest")).toString(), quote.digest);
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("file_elem_file_name")).toString(),
             QStringLiteral("report.pdf"));
}

void TimSdkRemoteIMClientTest::machineVideoPreservesRequiredFieldsAndQuote() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    const RemoteIMQuote quote{QStringLiteral("owned-video-source#0"), QStringLiteral("owned-friend"),
                              QStringLiteral("owned video request"), QStringLiteral("video")};
    client.sendVideoWithText(QStringLiteral("owned-friend"), samplePayload(), QStringLiteral("owned video"), true, {});
    const QJsonObject human = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(messageMetadata(fake->lastJsonMessage).value(QStringLiteral("origin")).toString(), QStringLiteral("human"));
    bool sent = false;
    client.sendMachineVideoWithText(QStringLiteral("owned-friend"), samplePayload(), QStringLiteral("owned video"),
        true, quote, true, [&](bool ok, const QString&, const RemoteIMSendReceipt&) { sent = ok; });
    QVERIFY(sent);
    const QJsonObject machine = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(machine.value(QStringLiteral("message_elem_array")), human.value(QStringLiteral("message_elem_array")));
    const QJsonObject metadata = messageMetadata(fake->lastJsonMessage);
    QCOMPARE(metadata.value(QStringLiteral("origin")).toString(), QStringLiteral("machine"));
    QVERIFY(metadata.value(QStringLiteral("captionAbove")).toBool());
    QCOMPARE(metadata.value(QStringLiteral("quote")).toObject().value(QStringLiteral("msgId")).toString(), quote.msgId);
    QCOMPARE(firstElement(fake->lastJsonMessage).value(QStringLiteral("video_elem_video_duration")).toInt(), 42);
}

void TimSdkRemoteIMClientTest::unsupportedMachineMediaNeverFallsBackToHumanSend() {
    class HumanOnlyClient final : public RemoteIMClient {
    public:
        int humanCalls = 0;
        void connectToService(int, const QString&, const QString&, RemoteIMCompletion) override {}
        void disconnectFromService(RemoteIMCompletion) override {}
        void deleteContact(const QString&, RemoteIMCompletion) override {}
        void sendText(const QString&, const QString&, RemoteIMSendCompletion) override { ++humanCalls; }
        void sendImage(const QString&, const QString&, RemoteIMSendCompletion) override { ++humanCalls; }
        void sendVoice(const QString&, const QString&, int, RemoteIMSendCompletion) override { ++humanCalls; }
    } client;
    int failures = 0;
    auto failure = [&](bool ok, const QString& error, const RemoteIMSendReceipt&) {
        QVERIFY(!ok);
        QVERIFY(!error.isEmpty());
        ++failures;
    };
    client.sendMachineImageWithText(QStringLiteral("friend"), QStringLiteral("/owned/result.png"), {}, false, {}, false, failure);
    client.sendMachineFileWithText(QStringLiteral("friend"), QStringLiteral("/owned/report.pdf"), {}, {}, false, {}, false, failure);
    client.sendMachineVideoWithText(QStringLiteral("friend"), samplePayload(), {}, false, {}, false, failure);
    client.sendMachineTextWithQuote(QStringLiteral("friend"), QStringLiteral("owned reply"), {}, false, failure);
    client.sendMachineApprovalRequest(
        QStringLiteral("friend"), QStringLiteral("Review"),
        {QStringLiteral("approval-unsupported"), {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}},
        failure);
    client.sendMachineApprovalResolved(QStringLiteral("friend"), QStringLiteral("Ended"),
                                       {QStringLiteral("approval-unsupported"), RemoteIMApprovalAction::Resolved},
                                       failure);
    QCOMPARE(failures, 6);
    QCOMPARE(client.humanCalls, 0);
}

void TimSdkRemoteIMClientTest::refusesVideoWithoutDurationOrCover() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->lastJsonMessage.clear();

    // 封面字段缺失时必须当场失败并说明原因。放行的话 SDK 照发不误，
    // 对端收到的是一条打不开的空视频——这类静默失败最难查。
    RemoteIMVideoPayload broken = samplePayload();
    broken.coverPath.clear();
    bool ok = true;
    QString error;
    client.sendVideo(QStringLiteral("phone-user"), broken,
                     [&](bool sent, const QString& message, const RemoteIMSendReceipt&) {
                         ok = sent;
                         error = message;
                     });

    QVERIFY(!ok);
    QVERIFY(!error.isEmpty());
    QVERIFY(fake->lastJsonMessage.isEmpty());
}

void TimSdkRemoteIMClientTest::deletesFriendAndConversationThroughSdk() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);

    bool deleted = false;
    client.deleteContact(QStringLiteral(" phone-user "), [&](bool ok, const QString&) {
        deleted = ok;
    });

    QVERIFY(deleted);
    QCOMPARE(fake->operations, QStringList({QStringLiteral("deleteFriend"), QStringLiteral("deleteConversation")}));
    const QJsonObject request = QJsonDocument::fromJson(fake->deleteFriendRequest.toUtf8()).object();
    QCOMPARE(request.value(QStringLiteral("friendship_delete_friend_param_friend_type")).toInt(), 1);
    QCOMPARE(request.value(QStringLiteral("friendship_delete_friend_param_identifier_array")).toArray(),
             QJsonArray({QStringLiteral("phone-user")}));
    QCOMPARE(fake->deletedConversationId, QStringLiteral("phone-user"));
    QCOMPARE(fake->deletedConversationType, 1);
}

void TimSdkRemoteIMClientTest::requestsAndAcceptsFriendThroughSdk() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->applicationPayload = QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("pendency_page_pendency_info_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("friend_add_pendency_info_type"), 0},
                {QStringLiteral("friend_add_pendency_info_identifier"), QStringLiteral("u-friend")},
                {QStringLiteral("friend_add_pendency_info_nick_name"), QStringLiteral("好友")},
                {QStringLiteral("friend_add_pendency_info_add_wording"), QStringLiteral("你好")}
            }
        }}
    }).toJson(QJsonDocument::Compact));
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    const QJsonObject profile = QJsonDocument::fromJson(fake->selfProfileRequest.toUtf8()).object();
    QCOMPARE(profile.value(QStringLiteral("user_profile_item_add_permission")).toInt(), 2);
    fake->addFriendCode = 30539;
    bool sent = false;
    client.requestFriend(QStringLiteral("u-friend"), [&](bool ok, const QString&) { sent = ok; });
    QVERIFY(sent);
    const QJsonObject add = QJsonDocument::fromJson(fake->addFriendRequest.toUtf8()).object();
    QCOMPARE(add.value(QStringLiteral("friendship_add_friend_param_identifier")).toString(),
             QStringLiteral("u-friend"));
    QCOMPARE(add.value(QStringLiteral("friendship_add_friend_param_friend_type")).toInt(), 1);
    QList<RemoteIMFriendRequest> requests;
    client.friendRequests([&](bool ok, const QString&, const QList<RemoteIMFriendRequest>& found) {
        QVERIFY(ok);
        requests = found;
    });
    QCOMPARE(requests.size(), 1);
    QCOMPARE(requests.front().userId, QStringLiteral("u-friend"));
    bool accepted = false;
    client.decideFriendRequest(QStringLiteral("u-friend"), true,
                               [&](bool ok, const QString&) { accepted = ok; });
    QVERIFY(accepted);
    const QJsonObject decision = QJsonDocument::fromJson(fake->decideApplicationRequest.toUtf8()).object();
    QCOMPARE(decision.value(QStringLiteral("friend_response_identifier")).toString(),
             QStringLiteral("u-friend"));
    QCOMPARE(decision.value(QStringLiteral("friend_response_action")).toInt(), 1);
}

// 登录后联系人、会话和历史分别由 SDK 回灌；重复或异步回执不得改变当前账号归属。
void TimSdkRemoteIMClientTest::fetchesContactsAndConversationsWithoutHistoryAfterLogin() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->friendListPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{
            {QStringLiteral("friend_profile_identifier"), QStringLiteral("phone-user")},
            {QStringLiteral("friend_profile_remark"), QStringLiteral("手机")},
            {QStringLiteral("friend_profile_user_profile"), QJsonObject{
                {QStringLiteral("user_profile_nick_name"), QStringLiteral("iPhone")},
                {QStringLiteral("user_profile_face_url"), QStringLiteral("https://example.com/iphone.png")}
            }}
        }
    }).toJson(QJsonDocument::Compact));
    fake->conversationListPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{
            {QStringLiteral("conv_id"), QStringLiteral("phone-user")},
            {QStringLiteral("conv_type"), 1},
            {QStringLiteral("conv_face_url"), QStringLiteral("https://example.com/conversation.png")}
        }
    }).toJson(QJsonDocument::Compact));
    fake->historyPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{
            {QStringLiteral("message_is_from_self"), true},
            {QStringLiteral("message_sender"), QStringLiteral("desktop-user")},
            {QStringLiteral("message_conv_id"), QStringLiteral("phone-user")},
            {QStringLiteral("message_server_time"), 1700000000},
            {QStringLiteral("message_elem_array"), QJsonArray{
                QJsonObject{
                    {QStringLiteral("elem_type"), 0},
                    {QStringLiteral("text_elem_content"), QStringLiteral("我发过的历史")}
                }
            }}
        },
        QJsonObject{
            {QStringLiteral("message_is_from_self"), false},
            {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
            {QStringLiteral("message_conv_id"), QStringLiteral("phone-user")},
            {QStringLiteral("message_server_time"), 1700000000},
            {QStringLiteral("message_elem_array"), QJsonArray{
                QJsonObject{
                    {QStringLiteral("elem_type"), 0},
                    {QStringLiteral("text_elem_content"), QStringLiteral("历史消息")}
                }
            }}
        }
    }).toJson(QJsonDocument::Compact));
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy contactsSpy(&client, &RemoteIMClient::contactsReceived);
    QSignalSpy messagesSpy(&client, &RemoteIMClient::messagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);

    QVERIFY(fake->friendListRequested);
    QVERIFY(fake->conversationListRequested);
    QCOMPARE(fake->historyRequests.size(), 0);

    QCOMPARE(contactsSpy.count(), 2);
    const QList<RemoteIMContact> friendContacts = qvariant_cast<QList<RemoteIMContact>>(contactsSpy.takeFirst().at(0));
    QCOMPARE(friendContacts.size(), 1);
    QCOMPARE(friendContacts.first().userId, QStringLiteral("phone-user"));
    QCOMPARE(friendContacts.first().displayName, QStringLiteral("手机"));
    QCOMPARE(friendContacts.first().avatarUrl, QStringLiteral("https://example.com/iphone.png"));
    const QList<RemoteIMContact> conversationContacts =
        qvariant_cast<QList<RemoteIMContact>>(contactsSpy.takeFirst().at(0));
    QCOMPARE(conversationContacts.size(), 1);
    QCOMPARE(conversationContacts.first().userId, QStringLiteral("phone-user"));
    QCOMPARE(conversationContacts.first().avatarUrl,
             QStringLiteral("https://example.com/iphone.png"));
    QCOMPARE(messagesSpy.count(), 0);
}

// SDK completions may arrive on a vendor worker or after a newer request/login.
// Consume actual contact signals so stale work cannot poison the owner-thread cache.
void TimSdkRemoteIMClientTest::friendAvatarCallbacksStayOnOwnerAndIgnoreStaleWork() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->deferFriendList = true;
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy contactsSpy(&client, &RemoteIMClient::contactsReceived);
    std::atomic<bool> wrongThread{false};
    connect(
        &client, &RemoteIMClient::contactsReceived, &client,
        [&client, &wrongThread](const QList<RemoteIMContact>&) {
            if (QThread::currentThread() != client.thread()) wrongThread = true;
        },
        Qt::DirectConnection);
    const auto payload = [](const QString& avatar) {
        return QString::fromUtf8(
            QJsonDocument(
                QJsonArray{QJsonObject{{QStringLiteral("friend_profile_identifier"), QStringLiteral("phone-user")},
                                       {QStringLiteral("friend_profile_user_profile"),
                                        QJsonObject{{QStringLiteral("user_profile_face_url"), avatar}}}}})
                .toJson(QJsonDocument::Compact));
    };
    const auto latestAvatar = [&contactsSpy] {
        return qvariant_cast<QList<RemoteIMContact>>(contactsSpy.last().at(0)).first().avatarUrl;
    };
    const QString fresh = QStringLiteral("https://avatar.example.invalid/latest-request.png");
    const QString stale = QStringLiteral("https://avatar.example.invalid/stale-request.png");
    const QString fallback = QStringLiteral("https://avatar.example.invalid/new-login-fallback.png");
    const QString nextProfile = QStringLiteral("https://avatar.example.invalid/new-login-profile.png");

    client.connectToService(123456, QStringLiteral("owner-a"), QStringLiteral("owned-signature"), nullptr);
    client.refreshFriendList();
    QCOMPARE(fake->deferredFriendLists.size(), 2);
    auto older = fake->deferredFriendLists.takeFirst();
    auto newest = fake->deferredFriendLists.takeFirst();
    std::thread completed([newest, freshPayload = payload(fresh)] { newest(0, {}, freshPayload); });
    completed.join();
    QTRY_COMPARE(contactsSpy.count(), 1);
    QCOMPARE(latestAvatar(), fresh);
    older(0, {}, payload(stale));
    QCoreApplication::processEvents();
    QCOMPARE(contactsSpy.count(), 1);
    QCOMPARE(latestAvatar(), fresh);

    client.refreshFriendList();
    QCOMPARE(fake->deferredFriendLists.size(), 1);
    auto oldLogin = fake->deferredFriendLists.takeFirst();
    client.disconnectFromService(nullptr);
    fake->conversationListPayload = QString::fromUtf8(
        QJsonDocument(QJsonArray{QJsonObject{{QStringLiteral("conv_id"), QStringLiteral("phone-user")},
                                             {QStringLiteral("conv_type"), 1},
                                             {QStringLiteral("conv_face_url"), fallback}}})
            .toJson(QJsonDocument::Compact));
    client.connectToService(123456, QStringLiteral("owner-b"), QStringLiteral("owned-signature"), nullptr);
    QCOMPARE(fake->deferredFriendLists.size(), 1);
    QTRY_COMPARE(contactsSpy.count(), 2);
    // A new login cannot inherit the prior login's authoritative avatar.
    QCOMPARE(latestAvatar(), fallback);
    oldLogin(0, {}, payload(stale));
    QCoreApplication::processEvents();
    QCOMPARE(contactsSpy.count(), 2);
    auto currentLogin = fake->deferredFriendLists.takeFirst();
    std::thread nextCompleted([currentLogin, nextPayload = payload(nextProfile)] { currentLogin(0, {}, nextPayload); });
    nextCompleted.join();
    QTRY_COMPARE(contactsSpy.count(), 3);
    QCOMPARE(latestAvatar(), nextProfile);
    client.refreshFriendList();
    QCOMPARE(fake->deferredFriendLists.size(), 1);
    auto missingAvatar = fake->deferredFriendLists.takeFirst();
    missingAvatar(0, {}, payload(QString()));
    QTRY_COMPARE(contactsSpy.count(), 4);
    // Empty friend data is still non-clearing; later conversation sync cannot
    // undo the last nonempty friend avatar from this login.
    QVERIFY(fake->conversationEventCallback);
    fake->conversationEventCallback(4, {});
    QTRY_COMPARE(contactsSpy.count(), 5);
    QCOMPARE(latestAvatar(), nextProfile);
    QVERIFY(!wrongThread.load());
}

// SDK 入站文本和图片转换为相同会话的两类消息，并保留方向及时间顺序。
void TimSdkRemoteIMClientTest::explicitPeerProfilesAreForcedBoundedAndRestrictedToRequestedIds() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("owned-signature"), nullptr);
    fake->profileRequests.clear();
    fake->deferUserProfiles = true;
    QSignalSpy contacts(&client, &RemoteIMClient::contactsReceived);
    std::atomic<bool> wrongThread{false};
    connect(
        &client, &RemoteIMClient::contactsReceived, &client,
        [&](const QList<RemoteIMContact>&) {
            if (QThread::currentThread() != client.thread()) wrongThread = true;
        },
        Qt::DirectConnection);
    QStringList ids{QString(), QStringLiteral("owner"), QStringLiteral(" peer-0 "), QStringLiteral("peer-0")};
    for (int index = 1; index <= 100; ++index) ids.append(QStringLiteral("peer-%1").arg(index));
    std::thread caller([&] { client.refreshUserProfiles(ids); });
    caller.join();
    QTRY_COMPARE(fake->profileRequests.size(), 2);
    QSet<QString> sent;
    for (const auto& request : fake->profileRequests) {
        QVERIFY(request.value(QStringLiteral("friendship_getprofilelist_param_force_update")).toBool());
        const auto batch = request.value(QStringLiteral("friendship_getprofilelist_param_identifier_array")).toArray();
        QVERIFY(!batch.isEmpty() && batch.size() <= 100);
        for (const auto& value : batch) {
            const QString id = value.toString();
            QVERIFY(!id.isEmpty() && id != QStringLiteral("owner") && !sent.contains(id));
            sent.insert(id);
        }
    }
    QCOMPARE(sent.size(), 101);
    const QString fresh = QStringLiteral("https://avatar.example.invalid/explicit.png");
    QJsonArray profiles;
    for (const QString& id : {QStringLiteral("peer-0"), QStringLiteral("not-requested"), QStringLiteral("owner")})
        profiles.append(QJsonObject{{QStringLiteral("user_profile_identifier"), id},
                                    {QStringLiteral("user_profile_face_url"), fresh}});
    auto completion = fake->deferredUserProfiles.takeFirst();
    const QString payload = QString::fromUtf8(QJsonDocument(profiles).toJson(QJsonDocument::Compact));
    std::thread worker([completion, payload] { completion(0, {}, payload); });
    worker.join();
    QTRY_COMPARE(contacts.size(), 1);
    const auto received = qvariant_cast<QList<RemoteIMContact>>(contacts.last().at(0));
    QCOMPARE(received.size(), 1);
    QCOMPARE(received.first().userId, QStringLiteral("peer-0"));
    QCOMPARE(received.first().avatarUrl, fresh);
    QVERIFY(!wrongThread.load());
    // 同步回调期间登出也必须阻断下一批；只在入口核对一次不足以保护旧 peer 名单。
    fake->deferUserProfiles = false;
    fake->profilePayload = payload;
    fake->profileRequests.clear();
    connect(
        &client, &RemoteIMClient::contactsReceived, &client,
        [&client](const QList<RemoteIMContact>&) { client.disconnectFromService(nullptr); }, Qt::DirectConnection);
    client.refreshUserProfiles(ids);
    QCOMPARE(fake->profileRequests.size(), 1);
}

void TimSdkRemoteIMClientTest::explicitPeerProfileGenerationsAndAuthorityStayWithinLogin() {
    const QString peer = QStringLiteral("phone-user");
    const QString fresh = QStringLiteral("https://avatar.example.invalid/forced.png");
    const QString stale = QStringLiteral("https://avatar.example.invalid/stale.png");
    const QString fallback = QStringLiteral("https://avatar.example.invalid/new-login.png");
    const auto profile = [peer](const QString& avatar) {
        return QString::fromUtf8(
            QJsonDocument(QJsonArray{QJsonObject{{QStringLiteral("user_profile_identifier"), peer},
                                                 {QStringLiteral("user_profile_face_url"), avatar}}})
                .toJson(QJsonDocument::Compact));
    };
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->deferFriendList = true;
    fake->conversationListPayload =
        QString::fromUtf8(QJsonDocument(QJsonArray{QJsonObject{{QStringLiteral("conv_id"), peer},
                                                               {QStringLiteral("conv_type"), 1},
                                                               {QStringLiteral("conv_face_url"), stale}}})
                              .toJson(QJsonDocument::Compact));
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy contacts(&client, &RemoteIMClient::contactsReceived);
    const auto latest = [&] { return qvariant_cast<QList<RemoteIMContact>>(contacts.last().at(0)).first().avatarUrl; };
    client.connectToService(123456, QStringLiteral("owner-a"), QStringLiteral("owned-signature"), nullptr);
    QTRY_COMPARE(contacts.size(), 1);
    QCOMPARE(latest(), stale);
    fake->deferUserProfiles = true;
    client.refreshUserProfiles({peer});
    client.refreshUserProfiles({peer});
    QCOMPARE(fake->deferredUserProfiles.size(), 2);
    auto older = fake->deferredUserProfiles.takeFirst();
    auto newest = fake->deferredUserProfiles.takeFirst();
    newest(0, {}, profile(fresh));
    QTRY_COMPARE(contacts.size(), 2);
    QCOMPARE(latest(), fresh);
    older(0, {}, profile(stale));
    QCoreApplication::processEvents();
    QCOMPARE(contacts.size(), 2);
    auto friendSnapshot = fake->deferredFriendLists.takeFirst();
    friendSnapshot(
        0, {},
        QString::fromUtf8(
            QJsonDocument(QJsonArray{QJsonObject{{QStringLiteral("friend_profile_identifier"), peer},
                                                 {QStringLiteral("friend_profile_user_profile"),
                                                  QJsonObject{{QStringLiteral("user_profile_face_url"), stale}}}}})
                .toJson(QJsonDocument::Compact)));
    QTRY_COMPARE(contacts.size(), 3);
    QCOMPARE(latest(), fresh);
    fake->conversationEventCallback(4, {});
    QTRY_COMPARE(contacts.size(), 4);
    QCOMPARE(latest(), fresh);
    client.refreshUserProfiles({peer});
    fake->deferredUserProfiles.takeFirst()(0, {}, profile(QString()));
    QTRY_COMPARE(contacts.size(), 5);
    QCOMPARE(latest(), fresh);  // Empty profiles do not clear the last nonempty explicit URL.
    client.refreshUserProfiles({peer});
    fake->deferredUserProfiles.takeFirst()(17, {}, profile(stale));
    QCoreApplication::processEvents();
    QCOMPARE(contacts.size(), 5);
    client.refreshUserProfiles({peer});
    auto removedFromList = fake->deferredUserProfiles.takeFirst();
    client.refreshUserProfiles({});
    removedFromList(0, {}, profile(stale));
    QCoreApplication::processEvents();
    QCOMPARE(contacts.size(), 5);
    client.refreshUserProfiles({peer});
    auto previousLogin = fake->deferredUserProfiles.takeFirst();
    client.disconnectFromService(nullptr);
    fake->deferUserProfiles = false;
    fake->conversationListPayload.replace(stale, fallback);
    client.connectToService(123456, QStringLiteral("owner-b"), QStringLiteral("owned-signature"), nullptr);
    QTRY_COMPARE(contacts.size(), 6);
    QCOMPARE(latest(), fallback);
    previousLogin(0, {}, profile(fresh));
    QCoreApplication::processEvents();
    QCOMPARE(contacts.size(), 6);
    fake->profileCode = 17;
    client.refreshUserProfiles({peer});
    QCoreApplication::processEvents();
    QCOMPARE(contacts.size(), 6);  // Failed new-login metadata can keep its ordinary conversation fallback.
}

void TimSdkRemoteIMClientTest::emitsIncomingTextAndImageFromSdkMessages() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    // 实时消息经 liveMessagesReceived 通道送出：与漫游（messagesReceived）同构、
    // 携带稳定 SDK 消息 id（<msg_id>#<elem下标>）供落库去重，但会累计未读红点。
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);
    QSignalSpy roamingSpy(&client, &RemoteIMClient::messagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-msg-1")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_cloud_custom_str"),
         QStringLiteral("{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"human\"}")},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 0},
                {QStringLiteral("text_elem_content"), QStringLiteral("hi")}
            },
            QJsonObject{
                {QStringLiteral("elem_type"), 1},
                {QStringLiteral("image_elem_orig_path"), QStringLiteral("/tmp/incoming.png")},
                {QStringLiteral("image_elem_orig_pic_width"), 640},
                {QStringLiteral("image_elem_orig_pic_height"), 480},
                {QStringLiteral("image_elem_orig_pic_size"), 128}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    // 图片 + 配文属于同一条 SDK 消息，合并成「一条」RemoteIMMessage（图片承载配文），
    // 稳定 id 锚定在图片元素上（#1），配文文本不再单独成条。
    QCOMPARE(messages.size(), 1);

    const RemoteIMMessage& image = messages.at(0);
    QCOMPARE(image.id, QStringLiteral("sdk-msg-1#1"));
    QCOMPARE(image.fromUserId, QStringLiteral("phone-user"));
    QCOMPARE(image.toUserId, QStringLiteral("desktop-user"));
    QCOMPARE(image.direction, RemoteIMMessageDirection::Incoming);
    QCOMPARE(image.origin, RemoteIMMessageOrigin::Human);
    QCOMPARE(image.text, QStringLiteral("hi"));
    QVERIFY(image.hasImage);
    QCOMPARE(image.image.localPath, QStringLiteral("/tmp/incoming.png"));
    QCOMPARE(image.image.width, 640);
    QCOMPARE(image.image.height, 480);
    QCOMPARE(image.image.sizeBytes, static_cast<qint64>(128));
    QCOMPARE(image.createdAtMillis, Q_INT64_C(1700000000) * 1000);
    // 实时推送不得串入漫游通道（否则未读红点永远不累计）。
    QCOMPARE(roamingSpy.count(), 0);
}

void TimSdkRemoteIMClientTest::emitsIncomingApprovalRequestFromV2CloudMetadata() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("multi-ai-code")},
        {QStringLiteral("message_msg_id"), QStringLiteral("approval-request-1")},
        {QStringLiteral("message_cloud_custom_str"), QStringLiteral(
            "{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"machine\","
            "\"interaction\":{\"kind\":\"approval-request\",\"token\":\"approval-desktop-2\","
            "\"actions\":[\"approve-once\",\"approve-prefix\",\"reject\"]}}")},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{
            {QStringLiteral("elem_type"), 0},
            {QStringLiteral("text_elem_content"), QStringLiteral("Codex 请求执行一条高风险命令")}
        }}}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    QVERIFY(messages.first().hasApprovalRequest);
    QCOMPARE(messages.first().approvalRequest.token, QStringLiteral("approval-desktop-2"));
    QVERIFY(messages.first().approvalRequest.actions
            == QList<RemoteIMApprovalAction>({RemoteIMApprovalAction::ApproveOnce,
                                              RemoteIMApprovalAction::ApprovePrefix,
                                              RemoteIMApprovalAction::Reject}));

    // 用户明确不兼容旧协议：v1 即使伪装成相同正文，也只能作为普通未知来源文本。
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("multi-ai-code")},
        {QStringLiteral("message_msg_id"), QStringLiteral("approval-request-v1")},
        {QStringLiteral("message_cloud_custom_str"), QStringLiteral(
            "{\"namespace\":\"multi-ai-code\",\"version\":1,\"origin\":\"machine\","
            "\"interaction\":{\"kind\":\"approval-request\",\"token\":\"approval-old\","
            "\"actions\":[\"approve-once\",\"reject\"]}}")},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{
            {QStringLiteral("elem_type"), 0},
            {QStringLiteral("text_elem_content"), QStringLiteral("旧审批协议")}
        }}}
    }});
    QCOMPARE(messagesSpy.count(), 1);
    const auto oldMessages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(oldMessages.size(), 1);
    QVERIFY(!oldMessages.first().hasApprovalRequest);
    QCOMPARE(oldMessages.first().origin, RemoteIMMessageOrigin::Unknown);
}

// 比我们新的协议版本必须被接受：认识的键照读，不认识的键忽略。
//
// 这条锁住的是「元数据可以加性扩展」这个性质。此前闸门是严格相等，
// 只要一端先升 version，另一端就把整块元数据丢掉——连 origin 一起丢，
// 而 origin 是自动回环阻断的依据，丢了会让 AI 消息被当成人类消息。
void TimSdkRemoteIMClientTest::acceptsNewerCloudMetadataVersionAndIgnoresUnknownKeys() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("multi-ai-code")},
        {QStringLiteral("message_msg_id"), QStringLiteral("future-version-1")},
        {QStringLiteral("message_cloud_custom_str"), QStringLiteral(
            "{\"namespace\":\"multi-ai-code\",\"version\":99,\"origin\":\"machine\","
            "\"captionAbove\":true,\"somethingWeHaveNeverHeardOf\":{\"a\":1}}")},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 1},
                {QStringLiteral("image_elem_orig_path"), QStringLiteral("C:/tmp/pic.png")},
                {QStringLiteral("image_elem_image_list"), QJsonArray{QJsonObject{
                    {QStringLiteral("image_type"), 0},
                    {QStringLiteral("image_url"), QStringLiteral("https://example.com/pic.png")},
                    {QStringLiteral("image_width"), 12},
                    {QStringLiteral("image_height"), 8},
                    {QStringLiteral("image_size"), 34}
                }}}
            },
            QJsonObject{
                {QStringLiteral("elem_type"), 0},
                {QStringLiteral("text_elem_content"), QStringLiteral("来自更新协议的配文")}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QVERIFY(!messages.isEmpty());
    // 认识的键照读——尤其是 origin，丢了它自动回环阻断就失效。
    QCOMPARE(messages.first().origin, RemoteIMMessageOrigin::Machine);
    // captionAbove 只对带附件的消息有意义（源码里是 hasAttachment && metadata.captionAbove），
    // 所以这条用例发的是图文消息，断言排版键也确实穿过了更高的版本号。
    QVERIFY(messages.first().captionAbove);
}

void TimSdkRemoteIMClientTest::emitsIncomingApprovalResolutionFromV2CloudMetadata() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("multi-ai-code")},
        {QStringLiteral("message_msg_id"), QStringLiteral("approval-resolution-1")},
        {QStringLiteral("message_cloud_custom_str"), QStringLiteral(
            "{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"machine\","
            "\"interaction\":{\"kind\":\"approval-resolved\","
            "\"token\":\"approval-desktop-resolved\",\"outcome\":\"auto-declined\"}}")},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{
            {QStringLiteral("elem_type"), 0},
            {QStringLiteral("text_elem_content"), QStringLiteral("该审批已自动拒绝")}
        }}}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    QVERIFY(messages.first().hasApprovalDecision);
    QCOMPARE(messages.first().approvalDecision.token,
             QStringLiteral("approval-desktop-resolved"));
    QCOMPARE(messages.first().approvalDecision.action,
             RemoteIMApprovalAction::AutoDeclined);
}

// 普通文件（非 md/html）曾被接收解析层的白名单直接丢弃：消息根本不会生成，
// 表现为发送端一切正常、接收端毫无反应。这里钉住「任意扩展名都能收下」。
void TimSdkRemoteIMClientTest::ordinaryFileDescriptorsStayBoundToTheirNativeElement() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy spy(&client, &RemoteIMClient::liveMessagesReceived);
    client.connectToService(123456, "desktop-user", "sig-value", nullptr);
    QTemporaryDir dir;
    const QString name = QStringLiteral("图片.png");
    QFile file(dir.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    const auto bytes = QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=");
    QCOMPARE(file.write(bytes), bytes.size());
    file.close();
    QJsonObject info{{"kind","image"},{"name",name},{"size",bytes.size()}};
    client.sendImage("phone-user",file.fileName(),{});
    QCOMPARE(messageMetadata(fake->lastJsonMessage)["attachment"].toObject(),info);
    client.sendFile("phone-user",file.fileName(),"report.pdf",{});
    QCOMPARE(messageMetadata(fake->lastJsonMessage)["attachment"].toObject(),
             (QJsonObject{{"kind","file"},{"name","report.pdf"},{"size",bytes.size()}}));

    // A malformed descriptor cannot replace file metadata or deliver a second row.
    for (int n=0;n<5;++n) {
        QJsonObject metadata{{"namespace","multi-ai-code"},{"version",2},{"origin","machine"},{"attachment",info}};
        if (n==3) metadata["version"]=3;
        if (n==4) metadata["padding"]=QString(1000,'a');
        const QJsonObject elem{{"elem_type",4},{"file_elem_file_name",n==1 ? QString("other.png") : name},
            {"file_elem_file_size",bytes.size()+(n==2)},{"file_elem_file_path",file.fileName()}};
        fake->emitMessages(QJsonArray{QJsonObject{{"message_sender","phone-user"},{"message_conv_type",1},
            {"message_msg_id",QString("ordinary-%1").arg(n)},{"message_elem_array",QJsonArray{elem}},
            {"message_cloud_custom_str",QString::fromUtf8(QJsonDocument(metadata).toJson(QJsonDocument::Compact))}}});
        QCOMPARE(spy.count(),1);
        const auto rows=spy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
        QCOMPARE(rows.size(),1);
        QCOMPARE(rows.first().hasImage,n==0);
        QCOMPARE(rows.first().hasFile,n!=0);
    }
}

void TimSdkRemoteIMClientTest::emitsIncomingGenericFileWithRealMimeType() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-file-1")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 4},
                {QStringLiteral("file_elem_file_path"), QStringLiteral("/tmp/maichat-20260811.log")},
                {QStringLiteral("file_elem_file_name"), QStringLiteral("maichat-20260811.log")},
                {QStringLiteral("file_elem_file_size"), 88966}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& file = messages.at(0);
    QVERIFY(file.hasFile);
    QCOMPARE(file.id, QStringLiteral("sdk-file-1#0"));
    QCOMPARE(file.file.localPath, QStringLiteral("/tmp/maichat-20260811.log"));
    QCOMPARE(file.file.fileName, QStringLiteral("maichat-20260811.log"));
    QCOMPARE(file.file.sizeBytes, static_cast<qint64>(88966));
    QCOMPARE(file.text, QStringLiteral("[文件消息] maichat-20260811.log"));
    // MIME 必须如实：谎报 text/markdown 会让 MainWindow 把它当文档去渲染，而不是走「另存为」。
    QCOMPARE(file.file.mimeType, QStringLiteral("text/plain"));
}

// 配文合并此前也挂在同一道白名单上：zip + 配文会退化成「只剩配文的纯文本消息」，附件整条消失。
void TimSdkRemoteIMClientTest::mergesCaptionIntoGenericFileMessage() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-file-2")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 4},
                {QStringLiteral("file_elem_file_path"), QStringLiteral("/tmp/logs.zip")},
                {QStringLiteral("file_elem_file_name"), QStringLiteral("logs.zip")},
                {QStringLiteral("file_elem_file_size"), 2048}
            },
            QJsonObject{
                {QStringLiteral("elem_type"), 0},
                {QStringLiteral("text_elem_content"), QStringLiteral("看下这个包")}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    // 附件 + 配文合并成一条，配文不再单独成条。
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& file = messages.at(0);
    QVERIFY(file.hasFile);
    QCOMPARE(file.text, QStringLiteral("看下这个包"));
    QCOMPARE(file.file.fileName, QStringLiteral("logs.zip"));
    QCOMPARE(file.file.mimeType, QStringLiteral("application/zip"));
}

// 漫游/历史是与实时并列的第二条接收路径，此前有一模一样的白名单，必须一起放开。
void TimSdkRemoteIMClientTest::acceptsSdkDeliveredFileWithoutHistoryPull() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->conversationListPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{
            {QStringLiteral("conv_id"), QStringLiteral("phone-user")},
            {QStringLiteral("conv_type"), 1}
        }
    }).toJson(QJsonDocument::Compact));
    fake->historyPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{
            {QStringLiteral("message_is_from_self"), false},
            {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
            {QStringLiteral("message_conv_id"), QStringLiteral("phone-user")},
            {QStringLiteral("message_msg_id"), QStringLiteral("sdk-history-file")},
            {QStringLiteral("message_cloud_custom_str"), QStringLiteral(
                "{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"human\","
                "\"quote\":{\"msgId\":\"history-quote\",\"sender\":\"owner\",\"kind\":\"text\",\"digest\":\"owned history context\"}}")},
            {QStringLiteral("message_server_time"), 1700000000},
            {QStringLiteral("message_elem_array"), QJsonArray{
                QJsonObject{
                    {QStringLiteral("elem_type"), 4},
                    {QStringLiteral("file_elem_file_path"), QStringLiteral("/tmp/report.pdf")},
                    {QStringLiteral("file_elem_file_name"), QStringLiteral("report.pdf")},
                    {QStringLiteral("file_elem_file_size"), 4096}
                }
            }}
        }
    }).toJson(QJsonDocument::Compact));
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);
    QSignalSpy announcements(&client, &RemoteIMClient::liveMessageAnnounced);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);

    fake->emitPayload(fake->historyPayload);
    QCOMPARE(fake->historyRequests.size(), 0);
    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& file = messages.at(0);
    QVERIFY(file.hasFile);
    QCOMPARE(file.id, QStringLiteral("sdk-history-file#0"));
    QCOMPARE(file.file.localPath, QStringLiteral("/tmp/report.pdf"));
    QCOMPARE(file.file.fileName, QStringLiteral("report.pdf"));
    QCOMPARE(file.file.mimeType, QStringLiteral("application/pdf"));
    QCOMPARE(file.text, QStringLiteral("[文件消息] report.pdf"));
    QVERIFY(file.hasQuote);
    QCOMPARE(file.quote.digest, QStringLiteral("owned history context"));
    QCOMPARE(announcements.size(), 1);
}

// 语音入站此前完全没有分支：elem_type 2 一个 if 都匹配不上，整条消息静默消失，
// 界面上什么都不出现——而 incomingVoice 信号、ChatState::receiveVoice、本地库的
// voice_* 列全都早就备好了，只差这一环。
void TimSdkRemoteIMClientTest::emitsIncomingVoiceWithLocalPath() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-voice-1")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 2},
                {QStringLiteral("sound_elem_file_path"), QStringLiteral("/tmp/voice-1.amr")},
                {QStringLiteral("sound_elem_file_time"), 7}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& voice = messages.at(0);
    QVERIFY(voice.hasVoice);
    QVERIFY(!voice.hasFile);
    QCOMPARE(voice.id, QStringLiteral("sdk-voice-1#0"));
    QCOMPARE(voice.voice.localPath, QStringLiteral("/tmp/voice-1.amr"));
    QCOMPARE(voice.voice.durationSeconds, 7);
    QCOMPARE(voice.text, QStringLiteral("[语音消息]"));
}

// 视频入站此前完全没有分支：elem_type 9 一个 if 都匹配不上，整条消息静默消失，
// 界面上什么都不出现。这条守住「收得到」。
void TimSdkRemoteIMClientTest::emitsIncomingVideoWithLocalPath() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-video-1")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 9},
                {QStringLiteral("video_elem_video_path"), QStringLiteral("/tmp/screen-record.mp4")},
                {QStringLiteral("video_elem_video_duration"), 42},
                {QStringLiteral("video_elem_video_size"), 8388608}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(messages.size(), 1);
    const RemoteIMMessage& video = messages.at(0);
    QVERIFY(video.hasVideo);
    QVERIFY(!video.hasFile);
    QCOMPARE(video.id, QStringLiteral("sdk-video-1#0"));
    QCOMPARE(video.video.localPath, QStringLiteral("/tmp/screen-record.mp4"));
    QCOMPARE(video.video.durationSeconds, 42);
    QCOMPARE(video.video.sizeBytes, static_cast<qint64>(8388608));
    // 视频元素不带文件名，得从路径抠出来，否则气泡上没有标题。
    QCOMPARE(video.video.fileName, QStringLiteral("screen-record.mp4"));
    QCOMPARE(video.text, QStringLiteral("[视频消息] screen-record.mp4"));
}

// 与图片/文件同样的坑：视频 + 配文若不合并，会退化成「只剩配文的纯文本消息」，
// 视频整条消失，而用户以为发到了。
void TimSdkRemoteIMClientTest::mergesCaptionIntoIncomingVideoMessage() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy messagesSpy(&client, &RemoteIMClient::liveMessagesReceived);

    client.connectToService(123456, QStringLiteral("desktop-user"), QStringLiteral("sig-value"), nullptr);
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_is_from_self"), false},
        {QStringLiteral("message_sender"), QStringLiteral("phone-user")},
        {QStringLiteral("message_msg_id"), QStringLiteral("sdk-video-2")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{
            QJsonObject{
                {QStringLiteral("elem_type"), 9},
                {QStringLiteral("video_elem_video_path"), QStringLiteral("/tmp/clip.mp4")},
                {QStringLiteral("video_elem_video_duration"), 7},
                {QStringLiteral("video_elem_video_size"), 1024}
            },
            QJsonObject{
                {QStringLiteral("elem_type"), 0},
                {QStringLiteral("text_elem_content"), QStringLiteral("看下这段录屏")}
            }
        }}
    }});

    QCOMPARE(messagesSpy.count(), 1);
    const auto messages = messagesSpy.takeFirst().at(0).value<QList<RemoteIMMessage>>();
    // 只应产生一条：视频带配文，而不是拆成「视频」+「文本」两条。
    QCOMPARE(messages.size(), 1);
    QVERIFY(messages.at(0).hasVideo);
    QCOMPARE(messages.at(0).text, QStringLiteral("看下这段录屏"));
    QCOMPARE(messages.at(0).video.durationSeconds, 7);
}

void TimSdkRemoteIMClientTest::rejectsMissingCredentials() {
    TimSdkRemoteIMClient client(std::make_unique<FakeTimSdkApi>());
    bool ok = true;
    QString error;

    client.connectToService(0, QStringLiteral("desktop-user"), QStringLiteral("sig-value"),
                            [&](bool result, const QString& message) {
                                ok = result;
                                error = message;
                            });

    QVERIFY(!ok);
    QVERIFY(error.contains(QStringLiteral("SDK AppID")));
}

void TimSdkRemoteIMClientTest::updatesGroupUnreadAfterConversationSyncCompletes() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->conversationListPayload = QStringLiteral("[]");
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy unread(&client, &RemoteIMClient::groupUnreadReceived);
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    QCOMPARE(fake->conversationListRequestCount, 1);
    QCOMPARE(unread.count(), 0);

    QVERIFY(fake->conversationEventCallback);
    fake->conversationListPayload = QStringLiteral(R"([{
        "conv_type":2,"conv_id":"@TGS#offline","conv_unread_num":1
    }])");
    fake->conversationEventCallback(4, {});  // kTIMConvEvent_Finish
    QCOMPARE(fake->conversationListRequestCount, 2);
    QCOMPARE(unread.count(), 1);
    QCOMPARE(unread.first().at(0).toString(), QStringLiteral("@TGS#offline"));
    QCOMPARE(unread.first().at(1).toInt(), 1);

    fake->conversationEventCallback(2, QStringLiteral(R"([{
        "conv_type":2,"conv_id":"@TGS#offline","conv_unread_num":2
    }])"));  // kTIMConvEvent_Update
    QCOMPARE(unread.count(), 2);
    QCOMPARE(unread.last().at(1).toInt(), 2);
}

void TimSdkRemoteIMClientTest::createsWorkGroupWithExactActivationAndKeepsGroupTrafficOutOfDirectChat() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->createGroupPayload = QStringLiteral(R"({"create_group_result_groupid":"@TGS#work-1"})");
    fake->joinedGroupPayload = QStringLiteral(R"([{
        "group_base_info_group_id":"@TGS#work-1",
        "group_base_info_group_name":"Project chat",
        "group_base_info_group_type":1,
        "group_base_info_self_info":{"group_self_info_unread_num":2}
    }])");
    fake->groupInfoPayload = QStringLiteral(R"([{
        "group_detail_info_group_id":"@TGS#work-1",
        "group_detail_info_group_name":"Project chat",
        "group_detail_info_member_num":3
    }])");
    fake->conversationListPayload = QStringLiteral(R"([{
        "conv_type":2,"conv_id":"@TGS#work-1","conv_show_name":"Project chat", "conv_unread_num":2,
        "conv_last_msg":{"message_conv_id":"@TGS#work-1","message_sender":"friend-a",
            "message_msg_id":"last-text","message_server_time":1700000000,
            "message_elem_array":[{"elem_type":0,"text_elem_content":"last group text"}]}
    }])");
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy directContacts(&client, &RemoteIMClient::contactsReceived);
    QSignalSpy groupUnread(&client, &RemoteIMClient::groupUnreadReceived);
    QSignalSpy groupPreview(&client, &RemoteIMClient::groupMessagesReceived);
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    QCOMPARE(directContacts.count(), 0);
    QCOMPARE(groupUnread.count(), 1);
    QCOMPARE(groupUnread.first().at(1).toInt(), 2);
    QCOMPARE(groupPreview.count(), 1);
    const auto preview = groupPreview.first().at(0).value<QList<RemoteIMGroupMessage>>();
    QCOMPARE(preview.size(), 1);
    QCOMPARE(preview.first().text, QStringLiteral("last group text"));
    QVERIFY(fake->historyConversationId.isEmpty());
    QList<RemoteIMGroup> joined;
    client.joinedGroups([&](bool ok, const QString&, const QList<RemoteIMGroup>& value) {
        QVERIFY(ok);
        joined = value;
    });
    QCOMPARE(joined.size(), 1);
    QCOMPARE(joined.first().memberCount, 3);
    QCOMPARE(joined.first().unreadCount, 2);
    QCOMPARE(QJsonDocument::fromJson(fake->groupInfoRequest.toUtf8()).array().first().toString(),
             QStringLiteral("@TGS#work-1"));
    bool marked = false;
    client.markGroupRead(QStringLiteral("@TGS#work-1"),
                         [&](bool ok, const QString&) { marked = ok; });
    QVERIFY(marked);
    QCOMPARE(fake->markedConversationId, QStringLiteral("group_@TGS#work-1"));

    bool created = false;
    RemoteIMGroup group;
    client.createGroup(QStringLiteral("Project chat"), {QStringLiteral("friend-a")},
                       [&](bool ok, const QString&, const RemoteIMGroup& value) {
        created = ok;
        group = value;
    });
    QVERIFY(created);
    QCOMPARE(group.groupId, QStringLiteral("@TGS#work-1"));
    QCOMPARE(group.memberCount, 2);
    QCOMPARE(fake->lastConversationType, 2);
    QCOMPARE(fake->lastConversationId, group.groupId);
    const auto createRequest = QJsonDocument::fromJson(fake->createGroupRequest.toUtf8()).object();
    QCOMPARE(createRequest.value(QStringLiteral("create_group_param_group_type")).toInt(), 1);
    QCOMPARE(createRequest.value(QStringLiteral("create_group_param_group_member_array")).toArray()
                 .first().toObject().value(QStringLiteral("group_member_info_identifier")).toString(),
             QStringLiteral("friend-a"));
    const auto activation = QJsonDocument::fromJson(fake->lastJsonMessage.toUtf8()).object();
    QCOMPARE(activation.value(QStringLiteral("message_is_excluded_from_unread_count")).toBool(), true);
    QCOMPARE(activation.value(QStringLiteral("message_excluded_from_last_message")).toBool(), true);
    QCOMPARE(activation.value(QStringLiteral("message_elem_array")).toArray().first().toObject()
                 .value(QStringLiteral("custom_elem_data")).toString().toUtf8(),
             QByteArray("{\"type\":\"maichat_group_activation\",\"v\":1}"));

    QSignalSpy groupMessages(&client, &RemoteIMClient::groupMessagesReceived);
    QSignalSpy directMessages(&client, &RemoteIMClient::liveMessagesReceived);
    QSignalSpy refresh(&client, &RemoteIMClient::groupMembershipChanged);
    fake->joinedGroupRequested = false;
    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_conv_type"), 2},
        {QStringLiteral("message_conv_id"), group.groupId},
        {QStringLiteral("message_sender"), QStringLiteral("friend-a")},
        {QStringLiteral("message_msg_id"), QStringLiteral("activation")},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{
            {QStringLiteral("elem_type"), 3},
            {QStringLiteral("custom_elem_data"), QStringLiteral("{\"type\":\"maichat_group_activation\",\"v\":1}")}
        }}}
    }});
    QTRY_COMPARE(refresh.count(), 1);
    QVERIFY(fake->joinedGroupRequested);
    QCOMPARE(groupMessages.count(), 0);
    QCOMPARE(directMessages.count(), 0);

    fake->emitMessages(QJsonArray{QJsonObject{
        {QStringLiteral("message_conv_type"), 2},
        {QStringLiteral("message_conv_id"), group.groupId},
        {QStringLiteral("message_sender"), QStringLiteral("friend-a")},
        {QStringLiteral("message_msg_id"), QStringLiteral("group-text-1")},
        {QStringLiteral("message_server_time"), 1700000000},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{
            {QStringLiteral("elem_type"), 0},
            {QStringLiteral("text_elem_content"), QStringLiteral("你好群聊")}
        }}}
    }});
    QTRY_COMPARE(groupMessages.count(), 1);
    QCOMPARE(directMessages.count(), 0);
    const auto messages = groupMessages.takeFirst().at(0).value<QList<RemoteIMGroupMessage>>();
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().groupId, group.groupId);
    QCOMPARE(messages.first().senderId, QStringLiteral("friend-a"));
    QCOMPARE(messages.first().text, QStringLiteral("你好群聊"));
}

void TimSdkRemoteIMClientTest::sdkDeliveredGroupMessagesKeepTheirSequenceWithoutHistoryPull() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->historyPayload = QStringLiteral(R"([
      {"message_conv_type":2,"message_conv_id":"group-1","message_sender":"friend-b",
       "message_msg_id":"latest","message_seq":44,"message_server_time":1700000100,
       "message_elem_array":[{"elem_type":0,"text_elem_content":"newer"}]},
      {"message_conv_type":2,"message_conv_id":"group-1","message_sender":"friend-b",
       "message_msg_id":"media","message_seq":43,"message_server_time":1700000099,
       "message_elem_array":[{"elem_type":1}]},
      {"message_conv_type":2,"message_conv_id":"group-1","message_sender":"owner",
       "message_msg_id":"older","message_seq":42,"message_server_time":1700000098,
       "message_is_from_self":true,
       "message_elem_array":[{"elem_type":0,"text_elem_content":"older"}]}
    ])");
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    QSignalSpy received(&client, &RemoteIMClient::groupMessagesReceived);
    fake->emitPayload(fake->historyPayload);
    QList<RemoteIMGroupMessage> messages;
    for (const auto& call : received) messages.append(call.at(0).value<QList<RemoteIMGroupMessage>>());
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.first().text, QStringLiteral("newer"));
    QCOMPARE(messages.first().sequence, qint64(44));
    QCOMPARE(messages.last().text, QStringLiteral("older"));
    QCOMPARE(messages.last().sequence, qint64(42));
    QVERIFY(messages.last().fromSelf);
    QCOMPARE(fake->historyRequests.size(), 0);
}

void TimSdkRemoteIMClientTest::reportsCreatedGroupWhenActivationFailsWithoutCreatingAgain() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    fake->createGroupPayload = QStringLiteral(R"({"create_group_result_groupid":"@TGS#partial"})");
    fake->sendCode = 500;
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("sig"), {});
    bool succeeded = true;
    RemoteIMGroup created;
    client.createGroup(QStringLiteral("Partial"), {QStringLiteral("friend-a")},
        [&](bool ok, const QString& error, const RemoteIMGroup& group) {
            succeeded = ok;
            QVERIFY(error.contains(QStringLiteral("激活失败")));
            created = group;
        });
    QVERIFY(!succeeded);
    QCOMPARE(created.groupId, QStringLiteral("@TGS#partial"));
    QCOMPARE(created.name, QStringLiteral("Partial"));
}

void TimSdkRemoteIMClientTest::liveReadinessPreservesEnvelopeOrderAndRejectsOldConnection() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, QStringLiteral("owner"), QStringLiteral("owned-sig"), {});
    QStringList events;
    QList<RemoteIMMessage> announced;
    connect(&client, &RemoteIMClient::liveMessageAnnounced, this,
        [&](quint64 id, const RemoteIMMessage& message) {
            QCOMPARE(message.origin, RemoteIMMessageOrigin::Human);
            announced.append(message);
            events.append(QStringLiteral("announce:%1:%2").arg(id).arg(message.id));
        });
    connect(&client, &RemoteIMClient::liveMessageReady, this,
        [&](quint64 id, const RemoteIMMessage& message) {
            events.append(QStringLiteral("ready:%1:%2").arg(id).arg(message.id));
        });
    const QJsonObject metadata{{QStringLiteral("namespace"), QStringLiteral("multi-ai-code")},
                               {QStringLiteral("version"), 2}, {QStringLiteral("origin"), QStringLiteral("human")},
                               {QStringLiteral("quote"), QJsonObject{{QStringLiteral("msgId"), QStringLiteral("quoted-id")},
                                   {QStringLiteral("sender"), QStringLiteral("owner")},
                                   {QStringLiteral("kind"), QStringLiteral("text")},
                                   {QStringLiteral("digest"), QStringLiteral("owned quoted context")}}}};
    QJsonObject wire{{QStringLiteral("message_sender"), QStringLiteral("friend")},
                     {QStringLiteral("message_msg_id"), QStringLiteral("owned-ready-order")},
                     {QStringLiteral("message_cloud_custom_str"), QString::fromUtf8(QJsonDocument(metadata).toJson())},
                     {QStringLiteral("message_elem_array"), QJsonArray{
                         QJsonObject{{QStringLiteral("elem_type"), 1},
                                     {QStringLiteral("image_elem_orig_path"), QStringLiteral("owned-image.png")}},
                         QJsonObject{{QStringLiteral("elem_type"), 4},
                                     {QStringLiteral("file_elem_file_path"), QStringLiteral("owned-file.txt")}}}}};
    fake->emitMessages({wire});
    QCOMPARE(announced.size(), 2);
    QVERIFY(announced.front().hasQuote);
    QCOMPARE(announced.front().quote.digest, QStringLiteral("owned quoted context"));
    QCOMPARE(events, QStringList({QStringLiteral("announce:1:owned-ready-order#0"),
                                  QStringLiteral("ready:1:owned-ready-order#0"),
                                  QStringLiteral("announce:2:owned-ready-order#1"),
                                  QStringLiteral("ready:2:owned-ready-order#1")}));
    const auto stale = fake->receiveCallback;
    client.disconnectFromService({});
    client.connectToService(456789, QStringLiteral("owner"), QStringLiteral("owned-second-sig"), {});
    stale(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QCoreApplication::processEvents();
    QCOMPARE(events.size(), 4);
}

void TimSdkRemoteIMClientTest::rawMetadataBoundaryPrecedesQueuedParseAndCompletesWithoutMediaDownload() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123, QStringLiteral("owner"), QStringLiteral("owned-unused-signature"), {});
    QSignalSpy announced(&client, &RemoteIMClient::liveMessageAnnounced);
    QSignalSpy finished(&client, &RemoteIMClient::liveMetadataBatchFinished);
    QSignalSpy ready(&client, &RemoteIMClient::liveMessageReady);
    const QJsonObject wire{{QStringLiteral("message_sender"), QStringLiteral("friend")},
        {QStringLiteral("message_msg_id"), QStringLiteral("owned-raw-metadata")},
        {QStringLiteral("message_cloud_custom_str"), QStringLiteral("{\"namespace\":\"multi-ai-code\",\"version\":2,\"origin\":\"human\"}")},
        {QStringLiteral("message_elem_array"), QJsonArray{QJsonObject{{QStringLiteral("elem_type"), 1}}}}};
    // Invoke the actual raw SDK boundary without the Fake helper's event flush.
    fake->receiveCallback(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    RemoteIMClient::LiveMetadataBoundary boundary;
    client.withLiveMetadataBoundary([&](auto value) { boundary = value; });
    QCOMPARE(boundary.sequence, quint64(1));
    QVERIFY(boundary.generation > 0);
    QCOMPARE(announced.size(), 0);
    QCOMPARE(finished.size(), 0);
    QCoreApplication::processEvents();
    QCOMPARE(announced.size(), 1);
    QCOMPARE(announced.first().at(2).toULongLong(), boundary.sequence);
    QCOMPARE(announced.first().at(3).toULongLong(), boundary.generation);
    QCOMPARE(finished.size(), 1);
    QCOMPARE(finished.first().at(0).toULongLong(), boundary.sequence);
    QCOMPARE(ready.size(), 0); // No URL/local file: metadata fence never waits on a download.
}


void TimSdkRemoteIMClientTest::toolCustomFramesStaySeparateInSdkDeliveryWithoutHistoryPull() {
    auto api = std::make_unique<FakeTimSdkApi>(); auto* fake = api.get();
    const auto frame = remoteToolFrames(remoteToolEvent("tool_started", 0), "start").first();
    QJsonObject wire{{"message_sender", "peer"}, {"message_conv_id", "peer"}, {"message_conv_type", 1},
        {"message_msg_id", "sdk-tool-id"}, {"message_server_time", 1700000000},
        {"message_elem_array", QJsonArray{
            QJsonObject{{"elem_type", 3}, {"custom_elem_data", frame.toolFrameJson}},
            QJsonObject{{"elem_type", 0}, {"text_elem_content", "must not become an Agent prompt"}}}}};
    fake->conversationListPayload = QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{{"conv_id", "peer"}, {"conv_type", 1}}
    }).toJson(QJsonDocument::Compact));
    fake->historyPayload = QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson(QJsonDocument::Compact));
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy live(&client, &RemoteIMClient::liveMessagesReceived);
    QSignalSpy history(&client, &RemoteIMClient::messagesReceived);
    QSignalSpy announced(&client, &RemoteIMClient::liveMessageAnnounced);
    QSignalSpy activity(&client, &RemoteIMClient::activityReceived);
    client.connectToService(123456, "owner", "test-signature", {});
    QCOMPARE(history.count(), 0);
    QCOMPARE(fake->historyRequests.size(), 0);
    fake->emitMessages({wire});
    QCOMPARE(live.count(), 1);
    const auto received = live.first().at(0).value<QList<RemoteIMMessage>>();
    QCOMPARE(received.size(), 1); QVERIFY(received.first().hasToolFrame);
    QCOMPARE(received.first().toolFrameJson, frame.toolFrameJson);
    QCOMPARE(received.first().id, QStringLiteral("sdk-tool-id#0"));
    QVERIFY(received.first().toolFrameGeneration > 0);
    QVERIFY(received.first().text.isEmpty());
    QCOMPARE(announced.count(), 0); QCOMPARE(activity.count(), 0);
}


namespace {
QJsonObject toolHistorySdkMessage(const RemoteIMMessage& frame, int order) {
    return QJsonObject{{"message_sender", "peer"}, {"message_conv_id", "peer"}, {"message_conv_type", 1},
        {"message_msg_id", QStringLiteral("tool-history-%1").arg(order)},
        {"message_server_time", 1700000000 + order}, {"message_seq", order + 1},
        {"message_elem_array", QJsonArray{QJsonObject{{"elem_type", 3}, {"custom_elem_data", frame.toolFrameJson}}}}};
}
QString toolHistoryPayload(const QJsonArray& messages) {
    return QString::fromUtf8(QJsonDocument(messages).toJson(QJsonDocument::Compact));
}
void enableToolHistoryConversation(FakeTimSdkApi* fake) {
    fake->conversationListPayload = toolHistoryPayload(QJsonArray{
        QJsonObject{{"conv_id", "peer"}, {"conv_type", 1}}
    });
}
RemoteIMMessage incompleteHistoryFrame() {
    auto frame = remoteToolFrames(remoteToolEvent("tool_completed", 1), "incomplete").first();
    auto object = QJsonDocument::fromJson(frame.toolFrameJson.toUtf8()).object();
    object["partCount"] = 128;
    frame.toolFrameJson = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
    return frame;
}
}

void TimSdkRemoteIMClientTest::sdkDeliveredToolPartsRemainCompleteWithoutHistoryPull() {
    auto api = std::make_unique<FakeTimSdkApi>(); auto* fake = api.get();
    enableToolHistoryConversation(fake);
    const auto frames = remoteToolFrames(remoteToolEvent("tool_completed", 2,
        QString(220 * 1024, QChar('x'))), "large-completed");
    QVERIFY(frames.size() > 40 && frames.size() <= 128);
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy live(&client, &RemoteIMClient::liveMessagesReceived);
    client.connectToService(123456, "owner", "test-signature", {});
    QJsonArray delivered;
    for (int index = 0; index < frames.size(); ++index)
        delivered.append(toolHistorySdkMessage(frames.at(index), index));
    fake->emitMessages(delivered);
    QSet<int> indices;
    int total = 0;
    for (const auto& call : live) {
        for (const auto& message : call.at(0).value<QList<RemoteIMMessage>>()) {
            QVERIFY(message.hasToolFrame);
            const auto frame = QJsonDocument::fromJson(message.toolFrameJson.toUtf8()).object();
            const int index = frame.value("partIndex").toInt(-1);
            QVERIFY(index >= 0 && index < frames.size());
            QCOMPARE(message.toolFrameJson, frames.at(index).toolFrameJson);
            indices.insert(index); ++total;
        }
    }
    QCOMPARE(total, frames.size());
    QCOMPARE(indices.size(), frames.size());
    QCOMPARE(fake->historyRequests.size(), 0);
}

void TimSdkRemoteIMClientTest::sdkDeliveredTextAndToolFramesNeverRequestHistory() {
    for (bool tool : {false, true}) {
        auto api = std::make_unique<FakeTimSdkApi>(); auto* fake = api.get();
        enableToolHistoryConversation(fake);
        auto wire = toolHistorySdkMessage(remoteToolFrames(remoteToolEvent("tool_completed", 0), "one-part").first(), 0);
        if (!tool) wire["message_elem_array"] = QJsonArray{QJsonObject{{"elem_type", 0}, {"text_elem_content", "ordinary text"}}};
        fake->historyPayloads = {toolHistoryPayload(QJsonArray{wire}), toolHistoryPayload(QJsonArray{wire})};
        TimSdkRemoteIMClient client(std::move(api));
        QSignalSpy live(&client, &RemoteIMClient::liveMessagesReceived);
        client.connectToService(123456, "owner", "test-signature", {});
        fake->emitMessages({wire});
        QCOMPARE(fake->historyRequests.size(), 0);
        QCOMPARE(live.count(), 1);
        QCOMPARE(fake->historyPayloads.size(), 2);
    }
}

void TimSdkRemoteIMClientTest::sdkDeliveryRejectsOldCallbacksAfterAccountOrProfileChange() {
    for (const auto& nextOwner : {QStringLiteral("owner"), QStringLiteral("other-owner")}) {
        auto api = std::make_unique<FakeTimSdkApi>(); auto* fake = api.get();
        enableToolHistoryConversation(fake);
        fake->holdHistoryCallbacks = true;
        TimSdkRemoteIMClient client(std::move(api));
        QSignalSpy live(&client, &RemoteIMClient::liveMessagesReceived);
        client.connectToService(123456, "owner", "test-signature", {});
        const auto old = fake->receiveCallback;
        QVERIFY(old);
        client.disconnectFromService({});
        client.connectToService(123456, nextOwner, "new-test-signature", {});
        const auto wire = toolHistorySdkMessage(incompleteHistoryFrame(), 0);
        old(toolHistoryPayload(QJsonArray{wire}));
        QCoreApplication::processEvents();
        QCOMPARE(live.count(), 0);
        fake->emitMessages({wire});
        QCOMPARE(live.count(), 1);
        QCOMPARE(fake->historyRequests.size(), 0);
        QVERIFY(fake->heldHistoryCallbacks.isEmpty());
    }
}

void TimSdkRemoteIMClientTest::incompleteAndRepeatedToolDeliveryNeverRequestsMissingParts() {
    auto api = std::make_unique<FakeTimSdkApi>(); auto* fake = api.get();
    enableToolHistoryConversation(fake);
    fake->holdHistoryCallbacks = true;
    TimSdkRemoteIMClient client(std::move(api));
    QSignalSpy live(&client, &RemoteIMClient::liveMessagesReceived);
    client.connectToService(123456, "owner", "test-signature", {});
    const auto frame = incompleteHistoryFrame();
    const auto wire = toolHistorySdkMessage(frame, 0);
    fake->emitMessages({wire, wire});
    QCOMPARE(live.count(), 2);
    for (const auto& call : live) {
        const auto messages = call.at(0).value<QList<RemoteIMMessage>>();
        QCOMPARE(messages.size(), 1);
        QVERIFY(messages.first().hasToolFrame);
        QCOMPARE(messages.first().toolFrameJson, frame.toolFrameJson);
    }
    QCoreApplication::processEvents();
    QCOMPARE(fake->historyRequests.size(), 0);
    QVERIFY(fake->heldHistoryCallbacks.isEmpty());
}

QTEST_MAIN(TimSdkRemoteIMClientTest)
#include "TimSdkRemoteIMClientTest.moc"

void TimSdkRemoteIMClientTest::customC2CUsesAuthenticatedSenderAndBypassesChat() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "owner", "test-sig", {});
    QSignalSpy custom(&client, &RemoteIMClient::customMessageReceived);
    QSignalSpy chat(&client, &RemoteIMClient::liveMessagesReceived);
    const QByteArray data = R"({"ns":"maichat.session.relay","v":1,"requestID":"r"})";
    bool ok = false;
    client.sendCustomMessage("peer", data, [&](bool accepted, const QString&, const RemoteIMSendReceipt&) {ok = accepted;});
    QVERIFY(ok);
    QCOMPARE(fake->lastConversationId, "peer");
    const auto elem = firstElement(fake->lastJsonMessage);
    QCOMPARE(elem["elem_type"].toInt(), 3);
    QJsonObject wire{{"message_conv_type",1},{"message_sender","peer"},{"message_conv_id","peer"},
                     {"message_elem_array",QJsonArray{elem}}};
    fake->emitPayload(QString::fromUtf8(QJsonDocument(QJsonArray{wire}).toJson()));
    QTRY_COMPARE(custom.size(),1);
    QCOMPARE(custom.first()[0].toString(),"peer");
    QCOMPARE(custom.first()[1].toByteArray(),data);
    QVERIFY(chat.isEmpty());
}

void TimSdkRemoteIMClientTest::recallResolvesTheOriginalSdkObjectAndRejectsOldLogins() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "owner", "test-sig", {});
    QTRY_VERIFY(client.supportsRecall());
    QJsonObject row{{"message_conv_id","peer"},{"message_conv_type",1},{"message_status",2},
                    {"message_sender","owner"},{"message_is_from_self",true},{"message_msg_id","id"},
                    {"message_elem_array",QJsonArray{QJsonObject{{"elem_type",0},{"text_elem_content","hello"}}}}};
    fake->found = {row};
    int success = 0, failures = 0;
    const auto done = [&](bool ok, const QString&) { ok ? ++success : ++failures; };
    client.recallMessage("other", {}, "id#0", done);
    QTRY_COMPARE(failures, 1);
    QVERIFY(fake->revoked.isEmpty());
    client.recallMessage("peer", {}, "id#0", done);
    QTRY_COMPARE(success, 1);
    QCOMPARE(fake->revoked, row);
    row["message_conv_type"] = 2;
    row["message_conv_id"] = "group";
    fake->found = {row};
    fake->revokeCode = 20016;
    client.recallMessage({}, "group", "id#0", done);
    QTRY_COMPARE(failures, 2);
    QCOMPARE(fake->revoked, row);
    QSignalSpy recalled(&client, &RemoteIMClient::messageRecalled);
    const auto callback = fake->recallCallback;
    const auto locator = QStringLiteral(R"([{"message_locator_conv_id":"group","message_locator_conv_type":2,"message_locator_seq":2}])");
    callback(locator);
    QTRY_COMPARE(recalled.size(), 1);
    QCOMPARE(recalled.first().at(0).toString(), QStringLiteral("id#0"));
    QCOMPARE(recalled.first().at(2).toString(), QStringLiteral("group"));
    fake->holdLookup = true;
    client.recallMessage({}, "group", "id#0", done);
    QVERIFY(fake->heldLookup);
    client.disconnectFromService({});
    client.connectToService(123456, "another", "test-sig", {});
    fake->heldLookup(0, {}, QString::fromUtf8(QJsonDocument(fake->found).toJson()));
    callback(locator);
    QCoreApplication::processEvents();
    QCOMPARE(recalled.size(), 1);
    QCOMPARE(failures, 2);
    QCOMPARE(success, 1);
}

void TimSdkRemoteIMClientTest::receiptsStayInOneConversationAndLogin() {
    auto api = std::make_unique<FakeTimSdkApi>();
    auto* fake = api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456, "owner", "test-sig", {});
    QJsonObject message{{"message_conv_id","peer"},{"message_conv_type",1},{"message_status",2},
                        {"message_sender","peer"},{"message_is_from_self",false},{"message_msg_id","incoming"},
                        {"message_elem_array",QJsonArray{QJsonObject{{"elem_type",0},{"text_elem_content","read"}}}}};
    int errors = 0, sends = 0, reads = 0;
    const auto failed = [&](IM::SendError, const std::string&) { ++errors; };
    client.queryReadReceipts({"sent#0"}, {{}, [&](IM::SendError error, const auto&) {
        QVERIFY(error == IM::SendError::Unsupported); ++errors;
    }});
    QCOMPARE(errors, 1);
    fake->receiptAvailable = true;
    fake->emitMessages({message});
    QVERIFY(!client.supportsReadReceipt("incoming#0"));
    message["message_need_read_receipt"] = true;
    fake->found = {message};
    fake->historyPayload = QString::fromUtf8(QJsonDocument(fake->found).toJson());
    client.queryHistory({"peer","",{},10}, {{}, failed});
    QVERIFY(!client.supportsReadReceipt("incoming#0"));
    fake->emitMessages({message});
    QTRY_VERIFY(client.supportsReadReceipt("incoming#0"));
    client.sendReadReceipts("other", "", "incoming#0", {{},failed});
    QCOMPARE(errors, 2);
    QVERIFY(fake->receiptsSent.isEmpty());
    client.sendReadReceipts("peer", "", "incoming#0", {[&](bool ok) { if (ok) ++sends; },failed});
    QCOMPARE(sends, 1);
    QCOMPARE(fake->receiptsSent, fake->found);
    QVERIFY(!client.supportsReadReceipt("incoming#0"));
    message["message_sender"] = "owner";
    message["message_is_from_self"] = true;
    message["message_msg_id"] = "sent";
    fake->found = {message};
    QJsonObject receipt{{"msg_receipt_conv_id","peer"},{"msg_receipt_conv_type",1},{"msg_receipt_msg_id","sent"},
                        {"msg_receipt_is_peer_read",true},{"msg_receipt_time_stamp",1700000000}};
    fake->receiptRows = {receipt};
    client.queryReadReceipts({"sent#0"}, {[&](const auto& rows) {
        QCOMPARE(rows.size(), size_t(1));
        QCOMPARE(rows.front().messageID, std::string("sent#0"));
        QCOMPARE(rows.front().readAtMillis, 1700000000000LL);
        QCOMPARE(rows.front().readCount, 1u);
        ++reads;
    },failed});
    QCOMPARE(reads, 1);
    receipt["msg_receipt_msg_id"] = "";
    fake->receiptRows = {receipt};
    client.queryReadReceipts({"sent#0"}, {{},failed});
    QCOMPARE(errors, 3);
    auto group = message;
    group["message_conv_type"] = 2;
    group["message_conv_id"] = "team";
    group["message_msg_id"] = "group";
    fake->found = {message, group};
    client.queryReadReceipts({"sent#0","group#0"}, {{},failed});
    QCOMPARE(errors, 4);
    fake->found = {group};
    fake->receiptRows = {QJsonObject{{"msg_receipt_conv_id","team"},{"msg_receipt_conv_type",2},
                                      {"msg_receipt_msg_id","group"},{"msg_receipt_read_count",5}}};
    client.queryReadReceipts({"group#0"}, {[&](const auto& rows) {
        QCOMPARE(rows.front().readCount, 5u);
        QCOMPARE(rows.front().readAtMillis, 0LL);
        ++reads;
    },failed});
    QCOMPARE(reads, 2);
    fake->holdLookup = true;
    client.queryReadReceipts({"group#0"}, {[&](const auto&) { ++reads; },failed});
    QVERIFY(fake->heldLookup);
    client.disconnectFromService({});
    fake->heldLookup(0, {}, QString::fromUtf8(QJsonDocument(fake->found).toJson()));
    QCOMPARE(reads, 2);
    QCOMPARE(errors, 4);
}

void TimSdkRemoteIMClientTest::commonQueriesAreScopedAndNeverDeliverHistory() {
    auto api=std::make_unique<FakeTimSdkApi>();
    auto* fake=api.get();
    TimSdkRemoteIMClient client(std::move(api));
    client.connectToService(123456,"owner","test-sig",{});
    QSignalSpy packets(&client,&RemoteIMClient::customMessageReceived);
    QSignalSpy live(&client,&RemoteIMClient::liveMessagesReceived);
    QJsonObject visible{{"message_sender","peer"},{"message_conv_id","peer"},{"message_conv_type",1},
        {"message_msg_id","first"},{"message_server_time",1700000000},
        {"message_elem_array",QJsonArray{QJsonObject{{"elem_type",0},{"text_elem_content","old"}}}}};
    auto hidden=visible;
    hidden["message_msg_id"]="control";
    hidden["message_elem_array"]=QJsonArray{QJsonObject{{"elem_type",3},
        {"custom_elem_data",R"({"ns":"maichat.session.relay","kind":"input"})"}}};
    fake->historyPayload=QString::fromUtf8(QJsonDocument(QJsonArray{hidden}).toJson());
    int errors=0, results=0;
    auto onError=[&](IM::SendError,const std::string&){ ++errors; };
    std::string cursor;
    client.queryHistory({"peer","","",1},{[&](const auto& page){
        QVERIFY(page.items.empty());
        QVERIFY(!page.isFinished);
        cursor=page.nextCursor;
        ++results;
    },onError});
    QVERIFY(!cursor.empty());
    client.queryHistory({"other","",cursor,2},{{},onError});
    QCOMPARE(errors,1);
    QCOMPARE(fake->historyRequests.size(),1);
    fake->historyPayload=QString::fromUtf8(QJsonDocument(QJsonArray{visible}).toJson());
    client.queryHistory({"peer","",cursor,2},{[&](const auto& page){
        QCOMPARE(page.items.size(),size_t(1));
        QCOMPARE(page.items[0].content.text,std::string("old"));
        QCOMPARE(page.items[0].messageID,std::string("first#0"));
        QVERIFY(page.isFinished);
        ++results;
    },onError});
    QCOMPARE(fake->historyRequests.last()["msg_getmsglist_param_last_msg"].toObject(),hidden);
    fake->conversationListPayload=QString::fromUtf8(QJsonDocument(QJsonArray{
        QJsonObject{{"conv_id","peer"},{"conv_type",1},{"conv_last_msg",visible},{"conv_unread_num",2}},
        QJsonObject{{"conv_id","team"},{"conv_type",2},{"conv_unread_num",3}}
    }).toJson());
    std::string next;
    client.queryConversations("",1,{[&](const auto& page) {
        QCOMPARE(page.items.size(),size_t(1));
        QCOMPARE(page.items[0].lastMessage.content.text,std::string("old"));
        next=page.nextCursor;
        ++results;
    },onError});
    client.queryConversations(next,1,{[&](const auto& page) {
        QVERIFY(page.isFinished);
        QCOMPARE(page.items.at(0).conversationID,std::string("group:team"));
        ++results;
    },onError});
    client.queryTotalUnread({[&](std::uint64_t total){ QCOMPARE(total,std::uint64_t(5));++results; },onError});
    QCOMPARE(results,5);
    QCOMPARE(errors,1);
    QCOMPARE(packets.size(),0);
    QCOMPARE(live.size(),0);
    client.disconnectFromService({});
    client.connectToService(123456,"replacement","test-sig",{});
    client.queryHistory({"peer","",cursor,2},{{},onError});
    QCOMPARE(errors,2);
    QCOMPARE(fake->historyRequests.size(),2);
}
