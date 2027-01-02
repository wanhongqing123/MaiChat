// 文件作用：验证远端操作只落到所属桌面 Agent，会话快照不泄漏本机媒体路径。
#include <QJsonArray>
#include <QClipboard>
#include <QMimeData>
#include <QScrollArea>
#include <QCryptographicHash>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QAbstractButton>
#include "agent/RemoteIMToolCardWidget.h"
#include <QDir>
#include <QFrame>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QQueue>
#include <QSet>
#include <QScopeGuard>
#include <QScrollBar>
#include <QWheelEvent>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTextEdit>
#include <QTest>
#include <QTimer>
#include <QWindow>
#include <QUuid>
#include <QtConcurrent>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <utility>

#include "MaiTool.h"
#include "MaiIdGenerator.h"
#include "agent/AgentSessionTaskDialog.h"
#include "MaiSqliteStore.h"
#include "MaiSessionRecordCodec.h"
#include "MaiIMHistoryFormat.h"
#include "MaiSessionSchedule.h"
#include "MaiChatTools/DesktopRemoteSessionTools.h"
#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopSessionSyncHost.h"
#include "agent/DesktopSessionAttachments.h"
#include "agent/RemoteAgentPanel.h"
#include "markdown/MarkdownView.h"
#include "markdown/MarkdownLabel.h"
#include "ui/ComposerTextEdit.h"
#include "ui/UiZoom.h"
#include "ui/ImagePreviewDialog.h"

namespace {

QStringList publicationTestAccounts;

QString publicationTestAccount() {
    const auto account = QUuid::createUuid().toString(QUuid::WithoutBraces);
    publicationTestAccounts.append(account);
    return account;
}

class ImagePublicationTool final : public MaiTool {
public:
    explicit ImagePublicationTool(std::string path) : path_(std::move(path)) {}
    std::string name() const override { return "publication_image_fixture"; }
    std::string description() const override { return "Return an owned in-process image fixture"; }
    std::string parametersSchema() const override { return R"({"type":"object","properties":{}})"; }
    MaiToolResult execute(const std::string&, const MaiToolContext&) override {
        return MaiToolResult::successWithImages("Owned image result", {{path_, "image/png"}});
    }
private:
    std::string path_;
};

class ImagePublicationModel final : public MaiModelClient {
public:
    std::atomic_bool holdingAfterImage{false};
    std::atomic_bool release{false};
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic_bool& canceled) override {
        if (calls_++ == 0) {
            if (sink.onText) sink.onText("Before image");
            if (sink.onToolCall) sink.onToolCall({"image_fixture_call", "publication_image_fixture", "{}"});
        } else {
            if (sink.onText) sink.onText("After image");
            holdingAfterImage = true;
            while (!release && !canceled) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return {};
    }
    MaiWireApi wireApi() const override { return MaiWireApi::Responses; }
private:
    int calls_ = 0;
};

class ScheduledToolModel final : public MaiModelClient {
public:
    explicit ScheduledToolModel(std::string arguments) : arguments_(std::move(arguments)) {}

    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        if (calls_++ == 0 && sink.onToolCall)
            sink.onToolCall(MaiToolInvocation{"remote-schedule-create", "maichat_session_task_create", arguments_});
        else if (sink.onText)
            sink.onText("Scheduled on the owner device");
        return {};
    }

    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    std::string arguments_;
    int calls_ = 0;
};

// The owner stays busy without any network or paid model call. The native
// Agent receives the supplement while this first model operation is held.
class HeldSteeringModel final : public MaiModelClient {
public:
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>& cancel) override {
        entered.store(true);
        while (!release.load() && !cancel.load()) std::this_thread::sleep_for(std::chrono::milliseconds(2));
        if (!cancel.load() && sink.onText) sink.onText("Owner completed the task");
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
};

// 真正进入 question 闸门；模型不访问网络，子会话只在问答投影中暴露问题片段。
class TranscriptQuestionModel final : public MaiModelClient {
public:
    MaiError stream(const MaiModelRequest& request, const MaiStreamSink& sink, const std::atomic<bool>&) override {
        bool answered = false;
        for (const auto& message : request.messages) answered |= message.role == MaiModelRole::ToolResult;
        if (answered) {
            if (sink.onText) sink.onText("Private task result");
        } else {
            if (sink.onText) sink.onText("Private task analysis");
            if (sink.onToolCall)
                sink.onToolCall({"transcript-question", "question",
                                 R"({"question":"Which result should be kept?","options":["First","Second"]})"});
        }
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }
};

// 将原 assistant 留在一次未结束的 stream 内，使补充消息真实挤出最新二十条窗口。
// This setup writes ordinary transcript rows into the exact in-memory store
// supplied by the runner, only while its borrowed tool context is alive.
class OwnedPageHistoryTool final : public MaiTool {
public:
    std::string name() const override {
        return "owned_page_history_fixture";
    }
    std::string description() const override {
        return "Prepare owned transcript records for the coordinator fixture";
    }
    std::string parametersSchema() const override {
        return R"({"type":"object","properties":{"stage":{"type":"string","enum":["history","replan"]}},"required":["stage"],"additionalProperties":false})";
    }
    bool requiresApproval(const std::string&) const override {
        return false;
    }
    MaiToolResult execute(const std::string& arguments, const MaiToolContext& context) override {
        if (!context.toolOutputStore || !context.sessionAgent)
            return MaiToolResult::failure(MaiErrorCode::Internal, "The owned fixture store is unavailable.");
        const auto stage =
            QJsonDocument::fromJson(QByteArray::fromStdString(arguments)).object().value("stage").toString();
        if (stage == QStringLiteral("history")) {
            for (int index = 0; index < 21; ++index) {
                MaiMessage history;
                history.id = MaiIdGenerator::newMessageId();
                history.role = MaiRole::User;
                history.created = history.completed = MaiTime::getCurrentTime();
                history.parts.push_back({MaiIdGenerator::newPartId(),
                                         MaiTextPart{"Owned transcript record " + std::to_string(index)},
                                         history.created});
                context.toolOutputStore->putMessage(context.sessionId, history);
                if (const auto error = context.toolOutputStore->lastWriteError())
                    return MaiToolResult::failure(error.code(), error.message());
            }
            return MaiToolResult::success("Owned transcript records are ready.");
        }
        if (stage == QStringLiteral("replan")) {
            // Sampling has finished. Accept one real input at a tool boundary
            // so the following question is canceled by ordinary replan logic.
            const auto accepted = context.sessionAgent->submit(
                MaiSteerPrompt{context.sessionId, context.turnId, "outside-page-question-replan",
                               "Review the new input before asking the old question"});
            return accepted ? MaiToolResult::success("Owned input accepted before the old question.")
                            : MaiToolResult::failure(accepted.error().code(), accepted.error().message());
        }
        return MaiToolResult::failure(MaiErrorCode::InvalidInput, "Unknown owned fixture stage.");
    }
};

class PagedAssistantQuestionModel final : public MaiModelClient {
public:
    explicit PagedAssistantQuestionModel(bool ask) : ask_(ask) {}
    std::atomic<bool> entered{false};
    std::atomic<bool> emitTail{false};
    std::atomic<bool> tailSent{false};
    std::atomic<bool> release{false};
    std::atomic<const std::atomic_bool*> samplingSignal{nullptr};
    MaiError stream(const MaiModelRequest&, const MaiStreamSink& sink, const std::atomic<bool>& cancel) override {
        const int call = calls_++;
        if (call == 0) {
            if (sink.onToolCall)
                sink.onToolCall({"owned-history-setup", "owned_page_history_fixture", R"({"stage":"history"})"});
            return {};
        }
        if (call != 1) {
            if (sink.onText) sink.onText("Follow-up completed");
            return {};
        }
        samplingSignal = &cancel;
        if (sink.onText) sink.onText(std::string(1100, 'P'));
        entered = true;
        while (!release && !cancel) {
            if (emitTail.exchange(false)) {
                if (sink.onText) sink.onText(" Late streamed tail outside the latest page");
                tailSent = true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        if (ask_ && !cancel && sink.onToolCall) {
            sink.onToolCall({"owned-question-replan", "owned_page_history_fixture", R"({"stage":"replan"})"});
            sink.onToolCall({"outside-page-question", "question", R"({"question":"Keep the old result?"})"});
        }
        samplingSignal = nullptr;
        return {};
    }
    MaiWireApi wireApi() const override {
        return MaiWireApi::Responses;
    }

private:
    bool ask_;
    int calls_ = 0;
};

QJsonObject modelOwner(const QString& id, const QString& login = QStringLiteral("model-owner-login")) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("device_slot"), QStringLiteral("mac")},
            {QStringLiteral("device_name"), QStringLiteral("Model owner fixture")},
            {QStringLiteral("login_session_id"), login},
            {QStringLiteral("online"), true},
            {QStringLiteral("busy"), false}};
}

QJsonObject modelReceipt(const QJsonObject& owner, const QString& model) {
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("session"), owner.value(QStringLiteral("id"))},
            {QStringLiteral("model"), model},
            {QStringLiteral("reasoningEffort"), QStringLiteral("high")},
            {QStringLiteral("wire"), QStringLiteral("responses")}};
}

void deliverModelReceipt(RemoteAgentPanel& panel, const QJsonObject& owner,
                         const QJsonObject& command, const QJsonObject& result) {
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), command.value(QStringLiteral("requestId"))},
                          {QStringLiteral("request_id"), command.value(QStringLiteral("requestId"))},
                          {QStringLiteral("result"), result}});
}

// Existing scenarios model prompts/questions, so their fake owner explicitly
// answers the newly added configuration read before retaining the same business
// command counts. Model-selection tests below observe that exchange themselves.
void setBusinessCommandHandler(RemoteAgentPanel& panel, RemoteAgentPanel::CommandHandler handler,
                               bool taskPresence = false, bool handlePresence = true) {
    panel.setCommandHandler([&panel, handler = std::move(handler), taskPresence, handlePresence](
        const QJsonObject& owner, const QJsonObject& command, RemoteAgentPanel::Completion completion) {
        if (command.value(QStringLiteral("action")) == QStringLiteral("get_session")) {
            deliverModelReceipt(panel, owner, command, modelReceipt(owner, QStringLiteral("deepseek-flash")));
            completion({});
            return;
        }
        if (handlePresence && command.value("action") == QStringLiteral("session_task_list") &&
            command.value("limit").toInt() == 1) {
            QJsonArray tasks;
            if (taskPresence) tasks.append(QJsonObject{{"task_id", "owned_presence"}, {"title", "Owned task"},
                {"status", "scheduled"}, {"revision", 1}, {"execute_at_utc_ms", 2000000000000LL},
                {"repeat_interval_seconds", 0}, {"last_finished_at_utc_ms", 0}, {"last_outcome", ""},
                {"error", ""}, {"message_id", ""}});
            deliverModelReceipt(panel, owner, command, {{"ok", true}, {"requestId", command.value("requestId")},
                {"session_id", owner.value("id")}, {"tasks", tasks}, {"has_more", false}, {"next_offset", 0}});
            completion({});
            return;
        }
        handler(owner, command, std::move(completion));
    });
}

QPushButton* remoteModelOption(RemoteAgentPanel& panel, const QString& model) {
    auto* more = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentMoreActions"));
    if (!more) return nullptr;
    auto* actions = panel.findChild<QWidget*>(QStringLiteral("remoteAgentActionPanel"));
    if (!actions || !actions->isVisible()) QTest::mouseClick(more, Qt::LeftButton);
    auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelOption-") + model);
    if (!option || !option->isVisible()) {
        auto* section = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelSection"));
        if (!section) return nullptr;
        QTest::mouseClick(section, Qt::LeftButton);
        option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelOption-") + model);
    }
    return option;
}

}  // namespace

class DesktopSessionSyncHostTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void unreadFollowsOneCurrentInstallationAndRoom();
    void imagePublicationJournalKeepsTerminalReceipt();
    void remoteTemporaryImagesKeepOrderedStateRows();
    void coordinatorWaitsForPendingImagePublishBeforeUpload();
    void explicitImagePreparationWaitsForPendingAckWithoutModelOrHistoryScan();
    void explicitImageJournalRenewsByGenerationAndRejectsOldCompletion();
    void explicitImageSourceUsesOwnedCorePartAndRevokesOnClear();
    void explicitImagePendingOldLoginMustSettleBeforeRenew();
    void historyImagesNeverEnrollForUpload();
    void temporaryImageLocalTlsCachesAcrossExpiryAndOwnerOffline();
    void assistantToolImagePublishesPendingWhileTheTurnIsStillRunning();
    void appliesRemotePromptToTheExistingLocalSession();
    void legacyFriendCommandsAreIgnored();
    void remoteHostReadsAndPersistsOnlyTheTargetSessionModel();
    void remoteTaskManagementUsesOrdinaryAsyncOwnerStore();
    void coordinatorTaskCommandAcknowledgesOnlyFinalOwnerResult();
    void coordinatorTaskQueueFullReturnsBoundedOwnerBindings();
    void remoteTaskEntryWaitsForOwnerAndReadsCompleteInstruction();
    void remoteTaskReceiptsFenceOwnerScopeAndSameIdRetries();
    void remoteTaskDialogClosesOnOwnerScopeTransportAndOfflineChanges();
    void remoteHostRejectsInvalidAndBusyModelChangesWithoutMutation();
    void coordinatorModelCommandKeepsOwnerTupleAndRejectsOldLogin();
    void remoteHeaderUsesOwnerChoices();
    void remoteModelDisplayWaitsForOwnerAckAndSurvivesCatalogRefresh();
    void remoteOpenAiEffortsAndNormalizedModelPairWaitForOwnerAck_data();
    void remoteOpenAiEffortsAndNormalizedModelPairWaitForOwnerAck();
    void remoteModelReceiptsCannotCrossSessionOrLogin();
    void remoteLocalConfigurationKeepsCloudChoicesButDisablesEffort();
    void remoteModelFailureSurvivesNormalHistory_data();
    void remoteModelFailureSurvivesNormalHistory();
    void remoteSteeringBindsToTheOriginalOwnerTurn();
    void remotePromptQueuesWhileOwnerIsBusy();
    void remoteConnectorUsesOneCornerAction();
    void remoteStopFollowsMountedTurnAcrossRoomSwitch();
    void remotePanelSendsMoreBeforePriorReceiptAndStopsSeparately();
    void remotePromptCreatesScheduledTaskOnItsOwner();
    void resolvedSessionFileStaysInsideItsOwnerWorkspace();
    void omitsLocalMediaPathsFromRemoteHistory();
    void importedHistorySnapshotExposesOnlyDisplayProjection();
    void malformedImportedHistorySnapshotFailsToSafePlaceholder();
    void projectsOnlySafeCurlFailureSummaries_data();
    void projectsOnlySafeCurlFailureSummaries();
    void remoteToolDetailReadsPersistedFieldsWithoutExecuting();
    void remoteToolDetailMetadataTracksSameStateChanges();
    void remoteToolDetailMetadataAndInvalidEchoStayWithinWireBudget();
    void remotePanelDisplaysCurlFailureSummaryAndRefreshesIt();
    void coordinatorRoutesPhoneCommandToTheExistingDesktopSession();
    void maiimSessionInputAndReceiptRecovery();
    void maiimDeviceAndRoomActionsUseTypedResults();
    void maiimControlsStayBoundToTheOwnerAndTarget();
    void maiimDraftCannotTargetReplacementRoom();
    void coordinatorKeepsInputOrderDuringAttachmentPreparation_data();
    void coordinatorKeepsInputOrderDuringAttachmentPreparation();
    void coordinatorDropsPreparedInputWhenOwnerIsDestroyed();
    void coordinatorPublishesLocalMessagesToSharedRoom();
    void coordinatorSendsOnlyLiveChangesAfterRegistration();
    void coordinatorDeletesRoomWhenLocalSessionIsRemoved();
    void coordinatorReadsRemoteHistoryWithVerifiedChunks();
    void remotePanelShowsHistoryAndRoutesTextToOwner();
    void remoteBusyComposerQueuesInputsAndStopsSeparately();
    void remoteTransportCompletionPreservesNewDraft();
    void remoteQueueMatchesOwnerReceiptAndRetainsPrivateRecovery();
    void remoteIdleConsecutiveInputsDoNotWaitForTurnAcknowledgement();
    void remoteQueueStorageFailureRetainsDraft();
    void remoteLateInputReceiptDoesNotReplaceNewerOwnerTurn();
    void remoteConnectorStopsAfterFastCompletion_data();
    void remoteConnectorStopsAfterFastCompletion();
    void localReconnectDoesNotDeclareOtherDevicesOffline();
    void remoteImageDraftShowsRemovableThumbnails();
    void remotePanelRoutesAttachmentLinkToVerifiedDownload();
    void remotePanelDoesNotRepeatPendingHistory();
    void remotePanelKeepsCompleteHistoryAcrossEightMessagePages();
    void remotePanelReconcilesAfterReconnect();
    void remotePanelKeepsOwnPromptWhenRoomBroadcastsCanonicalMessage();
    void remotePanelPushCanArriveBeforeInitialPage();
    void sessionListKeepsLocalAndRemoteSelectionsSeparate();
    void sessionListSeparatesDevicesWithTheSameModel();
    void remoteLifecycleCreatesAndDeletesInRequestedWorkspace();
    void coordinatorCreatesFirstRemoteSessionAndMatchesLifecycleResult();
    void coordinatorAppliesPhoneLifecycleToDesktop();
    void sessionListOffersLifecycleActionsForRemoteDevice();
    void agentToolsReuseRemoteLifecycleCoordinator();
    void remotePermissionButtonsUseSharedWireDecisions();
    void ownerQuestionAnswersRequireMatchingConversationAndReceipt();
    void childQuestionProjectionKeepsRootHistoryAndPrivatePartsSeparate();
    void coordinatorPublishesChildQuestionChangesInRootRoom();
    void coordinatorBoundsMessageFramesAndRestoresFullQuestionState();
    void coordinatorPublishesUpdatedAssistantOutsideLatestPage();
    void remoteQuestionUsesNormalComposerAndExplicitAnswerReceipt();
    void remoteQuestionProjectionKeepsRootCursorAndStableDisplayRows();
    void remoteRejectedQuestionRecoveryKeepsItsQuestionBinding();
    void remoteQuestionPartsInterleaveWithLaterParentProgress();
    void remoteOldOwnerUpdatesStayOutsideRootHistoryCursor();
    void remoteNativeToolRunKeepsEachSource();
    void remoteConnectorUsesExternalToolLabels();
    void remoteToolGroupsKeepMetadataOutsideOrdinaryText();
    void remoteToolGroupsRetainExpandedObjectsDuringUpdatesAndPrepend();
    void remoteLegacyToolSnapshotsSplitAtQuestionsAndMediaWithoutLeakingDetails();
    void remoteQuestionAppendRetainsExistingTextSelectionAndToolGroup();
    void remoteChildQuestionProjectionRetainsLaterTextIdentityAndToolGroups();
};

void DesktopSessionSyncHostTest::unreadFollowsOneCurrentInstallationAndRoom() {
    DesktopSessionSyncCoordinator sync({}, [] { return nullptr; }, nullptr, "local", "Local");
    const QString key(64, 'a'), other(64, 'b');
    QJsonObject target{{"device_slot", "ios_phone"}, {"device_id", "phone"},
                             {"login_session_id", "login"}, {"session_epoch", "epoch"},
                             {"id", "sessionA"}, {"title", "Same title"}, {"notification_route", key}};
    auto sibling = target;
    sibling["id"] = "hcx_sessionB";
    sibling["notification_route"] = other;
    sync.acceptCatalog({target, sibling});
    QStringList notified;
    sync.setPayloadHandler([&](const QJsonObject& room, const QString& kind, const QJsonObject&) {
        QCOMPARE(kind, QString("unread"));
        notified.append(room["id"].toString());
    });
    const auto unread = [&](const QJsonObject& owner, int count) {
        sync.acceptInbox({QJsonObject{{"type", "room.unread"}, {"owner", owner},
                                      {"count", count}, {"notify", true}}});
    };
    unread(target, 2);
    QCOMPARE(sync.remoteSessions().first().toObject()["unread_count"].toInt(), 2);
    QCOMPARE(sync.notificationRoom(target).value("id").toString(), QString("sessionA"));
    const auto earlier = target;
    target["invoke_epoch"] = "actions";
    target["unread_count"] = 2;
    sync.acceptCatalog({target, sibling});
    QVERIFY(sync.notificationRoom(earlier).isEmpty());
    auto stale = target;
    stale["notification_route"] = other;
    unread(stale, 9);
    QCOMPARE(sync.remoteSessions().first().toObject()["unread_count"].toInt(), 2);
    stale = target;
    stale["device_id"] = "replaced";
    unread(stale, 5);
    QVERIFY(sync.notificationRoom(stale).isEmpty());
    unread(target, 2);
    unread(target, 1);
    unread(sibling, 1);
    QCOMPARE(notified, QStringList({"sessionA", "hcx_sessionB"}));
    QCOMPARE(sync.remoteSessions().first().toObject()["unread_count"].toInt(), 1);
    unread(target, 0);
    QVERIFY(!sync.remoteSessions().first().toObject().contains("unread_count"));
    QVERIFY(sync.notificationRoom(target).isEmpty());
    QCOMPARE(sync.notificationRoom(sibling).value("id").toString(), QString("hcx_sessionB"));
    auto duplicate = sync.remoteSessions().last().toObject();
    duplicate["id"] = "sessionC";
    sync.acceptCatalog({target, sync.remoteSessions().last(), duplicate});
    QVERIFY(sync.notificationRoom(sibling).isEmpty());
}

void DesktopSessionSyncHostTest::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
}

void DesktopSessionSyncHostTest::remoteTaskManagementUsesOrdinaryAsyncOwnerStore() {
    QTemporaryDir directory;
    AgentController controller(AgentController::ModelConfig{}, QString());
    const auto owner = controller.createSession(directory.path());
    const auto other = controller.createSession(directory.path());
    DesktopSessionSyncHost host(controller);
    const auto call = [&](const QString& session, const QJsonObject& request) {
        QJsonObject result;
        bool done = false;
        host.applyCommandAsync(session, request, this, [&](const QJsonObject& value) {
            result = value;
            done = true;
        });
        QElapsedTimer deadline;
        deadline.start();
        while (!done && deadline.elapsed() < 5000) QCoreApplication::processEvents();
        return result;
    };
    const QJsonObject create{{"action", "session_task_create"},
                             {"requestId", "remote-task-create"},
                             {"title", "Remote periodic task"},
                             {"instruction", "Keep the owner instruction"},
                             {"execute_at_utc_ms", double(QDateTime::currentMSecsSinceEpoch() + 3600000)},
                             {"repeat_interval_seconds", 60}};
    const auto created = call(owner, create);
    QVERIFY(created.value("ok").toBool());
    const auto task = created.value("task").toObject();
    QCOMPARE(call(owner, create).value("task"), created.value("task"));
    QCOMPARE(
        call(other, {{"action", "session_task_list"}, {"requestId", "other-list"}}).value("tasks").toArray().size(), 0);
    auto injected = create;
    injected.insert("session", other);
    QCOMPARE(call(owner, injected).value("errorCode").toString(), QStringLiteral("invalid_input"));
    QCOMPARE(
        call(other,
             {{"action", "session_task_cancel"}, {"requestId", "wrong-cancel"}, {"task_id", task.value("task_id")}})
            .value("errorCode")
            .toString(),
        QStringLiteral("not_found"));
    QVERIFY(call(owner,
                 {{"action", "session_task_cancel"}, {"requestId", "owner-cancel"}, {"task_id", task.value("task_id")}})
                .value("ok")
                .toBool());
    QVERIFY(controller.agent().listMessages(owner.toStdString()).empty());
}

void DesktopSessionSyncHostTest::coordinatorTaskCommandAcknowledgesOnlyFinalOwnerResult() {
    QTemporaryDir directory;
    AgentController controller(AgentController::ModelConfig{}, QString());
    const auto owner = controller.createSession(directory.path());
    int acknowledgements = 0;
    QList<QJsonObject> sent;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/ack")) ++acknowledgements;
            if (path == QStringLiteral("session-sync/send")) sent.append(body);
            QTimer::singleShot(0, &controller, [completion] { completion({}, {}); });
        },
        [&] { return &controller; });
    const QJsonObject envelope{
        {"id", 31},
        {"kind", "command"},
        {"session_id", owner},
        {"from_slot", "android_phone"},
        {"from_login_session_id", "phone-login"},
        {"client_message_id", "task-command-one"},
        {"payload", QJsonObject{{"action", "session_task_create"},
                                {"requestId", "request-task-one"},
                                {"title", "Owner task"},
                                {"instruction", "Owner instruction"},
                                {"execute_at_utc_ms", double(QDateTime::currentMSecsSinceEpoch() + 3600000)},
                                {"repeat_interval_seconds", 60}}}};
    coordinator.acceptInbox({envelope, envelope});
    QCOMPARE(acknowledgements, 0);
    QTRY_COMPARE_WITH_TIMEOUT(acknowledgements, 1, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!sent.isEmpty(), 5000);
    const auto outbound = sent.first();
    QCOMPARE(outbound.value("to_slot").toString(), QStringLiteral("android_phone"));
    QCOMPARE(outbound.value("to_login_session_id").toString(), QStringLiteral("phone-login"));
    QCOMPARE(outbound.value("session_id").toString(), owner);
    const auto payload = outbound.value("payload").toObject();
    const auto receipt =
        QJsonDocument::fromJson(QByteArray::fromBase64(payload.value("data_base64").toString().toLatin1())).object();
    QCOMPARE(receipt.value("command_id").toString(), QStringLiteral("task-command-one"));
    const auto result = receipt.value("result").toObject();
    QVERIFY(result.value("ok").toBool());
    QCOMPARE(result.value("requestId").toString(), QStringLiteral("request-task-one"));
    QCOMPARE(result.value("session_id").toString(), owner);
    QCOMPARE(result.value("task").toObject().value("repeat_interval_seconds").toInt(), 60);
    QVERIFY(controller.agent().listMessages(owner.toStdString()).empty());
}

void DesktopSessionSyncHostTest::coordinatorTaskQueueFullReturnsBoundedOwnerBindings() {
    QTemporaryDir directory;
    AgentController controller(AgentController::ModelConfig{}, QString());
    const auto owner = controller.createSession(directory.path());
    QList<QJsonObject> sent;
    int acknowledged = 0;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send")) sent.append(body);
            if (path == QStringLiteral("session-sync/ack")) ++acknowledged;
            completion({}, {});
        },
        [&] { return &controller; });
    const auto envelope = [&](int id, const QJsonValue& request) {
        return QJsonObject{{"id", id},
                           {"kind", "command"},
                           {"session_id", owner},
                           {"from_slot", "android_phone"},
                           {"from_login_session_id", "phone-login"},
                           {"client_message_id", QStringLiteral("task-queue-command-%1").arg(id)},
                           {"payload", QJsonObject{{"action", "session_task_list"}, {"requestId", request}}}};
    };
    QJsonArray pending;
    for (int id = 1; id <= 256; ++id) pending.append(envelope(id, QStringLiteral("task-queue-request-%1").arg(id)));
    // No GUI event processing: each memory-only read keeps its asynchronous
    // result queued, filling admission slots without sleeping or model calls.
    coordinator.acceptInbox(pending);
    QCOMPARE(acknowledged, 0);
    coordinator.acceptInbox({envelope(257, QStringLiteral("queue-full-request"))});
    QCOMPARE(acknowledged, 1);
    QCOMPARE(sent.size(), 1);
    const auto decode = [](const QJsonObject& message) {
        const auto chunk = message.value(QStringLiteral("payload")).toObject();
        return QJsonDocument::fromJson(
                   QByteArray::fromBase64(chunk.value(QStringLiteral("data_base64")).toString().toLatin1()))
            .object();
    };
    const auto receipt = decode(sent.first());
    const auto result = receipt.value(QStringLiteral("result")).toObject();
    QCOMPARE(receipt.value(QStringLiteral("command_id")).toString(), QStringLiteral("task-queue-command-257"));
    QCOMPARE(receipt.value(QStringLiteral("request_id")).toString(), QStringLiteral("queue-full-request"));
    QCOMPARE(result.value(QStringLiteral("requestId")).toString(), QStringLiteral("queue-full-request"));
    QCOMPARE(result.value(QStringLiteral("session_id")).toString(), owner);
    QCOMPARE(result.value(QStringLiteral("errorCode")).toString(), QStringLiteral("busy"));
    const QList<QJsonValue> malformed{QJsonValue(123),
                                      QJsonValue(QJsonObject{{"invalid", QString(70000, QLatin1Char('x'))}}),
                                      QJsonValue(QString(70000, QLatin1Char('r')))};
    for (int index = 0; index < malformed.size(); ++index) {
        coordinator.acceptInbox({envelope(258 + index, malformed[index])});
        QCOMPARE(sent.size(), 2 + index);
        const auto failed = decode(sent.last());
        const auto bound = failed.value(QStringLiteral("result")).toObject();
        QVERIFY(failed.value(QStringLiteral("request_id")).isString());
        QVERIFY(failed.value(QStringLiteral("request_id")).toString().isEmpty());
        QVERIFY(bound.value(QStringLiteral("requestId")).isString());
        QVERIFY(bound.value(QStringLiteral("requestId")).toString().isEmpty());
        QCOMPARE(bound.value(QStringLiteral("session_id")).toString(), owner);
        QVERIFY(QJsonDocument(failed).toJson(QJsonDocument::Compact).size() < 48 * 1024);
    }
    auto malformedTarget = envelope(261, QStringLiteral("bounded-request"));
    malformedTarget.insert(QStringLiteral("session_id"), QString(70000, QLatin1Char('s')));
    malformedTarget.insert(QStringLiteral("client_message_id"),
                           QJsonObject{{"invalid", QString(70000, QLatin1Char('c'))}});
    coordinator.acceptInbox({malformedTarget});
    const auto boundedTarget = decode(sent.last());
    QVERIFY(boundedTarget.value(QStringLiteral("command_id")).isString());
    QVERIFY(boundedTarget.value(QStringLiteral("command_id")).toString().isEmpty());
    const auto boundedResult = boundedTarget.value(QStringLiteral("result")).toObject();
    QVERIFY(boundedResult.value(QStringLiteral("session_id")).isString());
    QVERIFY(boundedResult.value(QStringLiteral("session_id")).toString().isEmpty());
    QCOMPARE(boundedResult.value(QStringLiteral("requestId")).toString(), QStringLiteral("bounded-request"));
    QVERIFY(QJsonDocument(boundedTarget).toJson(QJsonDocument::Compact).size() < 48 * 1024);
    QVERIFY(controller.agent().listMessages(owner.toStdString()).empty());
}

void DesktopSessionSyncHostTest::remoteTaskEntryWaitsForOwnerAndReadsCompleteInstruction() {
    QTemporaryDir directory;
    RemoteAgentPanel panel(nullptr, directory.filePath(QStringLiteral("remote-task-entry.json")));
    panel.resize(960, 700);
    panel.setToolDetailScope(QStringLiteral("owned-task-account"), 7);
    QList<QJsonObject> commands;
    QList<QJsonObject> owners;
    setBusinessCommandHandler(
        panel, [&](const QJsonObject& owner, const QJsonObject& command, RemoteAgentPanel::Completion completion) {
            owners.append(owner);
            commands.append(command);
            completion({});
        }, false, false);
    auto owner = modelOwner(QStringLiteral("ses_tasks_entry"));
    owner.insert(QStringLiteral("busy"), true);
    panel.openSession(owner);
    panel.show();
    auto* entry = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentTasksButton"));
    QVERIFY(entry && !entry->isVisible());
    QTRY_COMPARE(commands.size(), 1);
    const auto probe = commands.takeFirst();
    QCOMPARE(probe.value("limit").toInt(), 1);
    QCOMPARE(owners.takeFirst(), owner);
    const QJsonObject task{{"task_id", "task_owned_entry"},
                           {"title", "Owned periodic instruction"},
                           {"status", "scheduled"},
                           {"revision", 1},
                           {"execute_at_utc_ms", double(QDateTime::currentMSecsSinceEpoch() + 3600000)},
                           {"repeat_interval_seconds", 60},
                           {"last_finished_at_utc_ms", 0},
                           {"last_outcome", ""},
                           {"error", ""},
                           {"message_id", ""}};
    auto oldOwner = owner;
    oldOwner.insert("login_session_id", "old-task-login");
    const QJsonObject presence{{"ok", true}, {"requestId", probe.value("requestId")},
        {"session_id", owner.value("id")}, {"tasks", QJsonArray{task}}, {"next_offset", 0}, {"has_more", false}};
    deliverModelReceipt(panel, oldOwner, probe, presence);
    QVERIFY(!entry->isVisible());
    deliverModelReceipt(panel, owner, probe, presence);
    QTRY_VERIFY(entry->isVisible() && entry->isEnabled());
    QTest::mouseClick(entry, Qt::LeftButton);
    QTRY_COMPARE(commands.size(), 1);
    auto* dialog = panel.findChild<QDialog*>(QStringLiteral("agentSessionTaskDialog"));
    QVERIFY(dialog && dialog->isVisible());
    auto* list = dialog->findChild<QListWidget*>(QStringLiteral("agentScheduledTaskList"));
    QVERIFY(list);
    QCOMPARE(list->count(), 0);
    QVERIFY(!dialog->findChild<QPushButton*>(QStringLiteral("agentScheduledTaskNew")));
    const QJsonObject listed{{"ok", true},
                             {"requestId", commands.first().value("requestId")},
                             {"session_id", owner.value("id")},
                             {"tasks", QJsonArray{task}},
                             {"next_offset", 0},
                             {"has_more", false}};
    deliverModelReceipt(panel, oldOwner, commands.first(), listed);
    QCOMPARE(list->count(), 0);
    deliverModelReceipt(panel, owner, commands.first(), listed);
    QTRY_COMPARE(list->count(), 1);
    list->setCurrentRow(0);
    // The compact panel opens details from the task row itself.
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      list->visualItemRect(list->item(0)).center());
    QTRY_COMPARE(commands.size(), 2);
    QCOMPARE(commands.last().value("action").toString(), QStringLiteral("session_task_get"));
    auto* instruction = dialog->findChild<QTextEdit*>(QStringLiteral("agentScheduledTaskInstruction"));
    auto* save = dialog->findChild<QPushButton*>(QStringLiteral("agentScheduledTaskSave"));
    QVERIFY(instruction && save && !save->isEnabled());
    const QByteArray original = QByteArray(4095, 'x') + QStringLiteral("完整说明").toUtf8();
    const QJsonObject first{{"ok", true},
                            {"requestId", commands.last().value("requestId")},
                            {"session_id", owner.value("id")},
                            {"task", task},
                            {"instruction_offset_bytes", 0},
                            {"instruction_base64", QString::fromLatin1(original.left(4096).toBase64())},
                            {"instruction_total_bytes", original.size()},
                            {"next_offset_bytes", 4096},
                            {"complete", false}};
    auto flattened = first;
    flattened.remove("task");
    flattened.insert("task_id", task.value("task_id"));
    deliverModelReceipt(panel, owner, commands.last(), flattened);
    QVERIFY(instruction->toPlainText().isEmpty() && !save->isEnabled());
    deliverModelReceipt(panel, owner, commands.last(), first);
    QTRY_COMPARE(commands.size(), 3);
    QVERIFY(!save->isEnabled());
    QCOMPARE(commands.last().value("instruction_offset_bytes").toInt(), 4096);
    const QJsonObject second{{"ok", true},
                             {"requestId", commands.last().value("requestId")},
                             {"session_id", owner.value("id")},
                             {"task", task},
                             {"instruction_offset_bytes", 4096},
                             {"instruction_base64", QString::fromLatin1(original.mid(4096).toBase64())},
                             {"instruction_total_bytes", original.size()},
                             {"next_offset_bytes", 0},
                             {"complete", true}};
    deliverModelReceipt(panel, owner, commands.last(), second);
    QTRY_VERIFY(save->isEnabled());
    QCOMPARE(instruction->toPlainText(), QString::fromUtf8(original));
    auto* title = dialog->findChild<QLineEdit*>(QStringLiteral("agentScheduledTaskTitle"));
    QVERIFY(title);
    title->setText(QStringLiteral("Updated owner task draft"));
    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_COMPARE(commands.size(), 4);
    QCOMPARE(commands.last().value("action").toString(), QStringLiteral("session_task_update"));
    const auto retryIdentity = commands.last().value("requestId");
    const QJsonObject rejected{{"ok", false},
                               {"requestId", retryIdentity},
                               {"session_id", owner.value("id")},
                               {"errorCode", "busy"},
                               {"error", "Owner task changed; draft remains"}};
    deliverModelReceipt(panel, owner, commands.last(), rejected);
    QTRY_VERIFY(save->isEnabled());
    QCOMPARE(instruction->toPlainText(), QString::fromUtf8(original));
    QCOMPARE(title->text(), QStringLiteral("Updated owner task draft"));
    QCOMPARE(dialog->findChild<QLabel*>(QStringLiteral("agentScheduledTaskError"))->text(),
             QStringLiteral("Owner task changed; draft remains"));
    QTest::mouseClick(save, Qt::LeftButton);
    QTRY_COMPARE(commands.size(), 5);
    QCOMPARE(commands.last().value("requestId"), retryIdentity);
}

void DesktopSessionSyncHostTest::remoteTaskReceiptsFenceOwnerScopeAndSameIdRetries() {
    QTemporaryDir directory;
    RemoteAgentPanel panel(nullptr, directory.filePath(QStringLiteral("remote-task-receipts.json")));
    panel.setToolDetailScope(QStringLiteral("owned-task-account"), 4);
    QList<RemoteAgentPanel::Completion> transports;
    setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject&,
                                         RemoteAgentPanel::Completion completion) { transports.append(completion); });
    const auto owner = modelOwner(QStringLiteral("ses_task_receipts"));
    panel.openSession(owner);
    const QJsonObject request{{"action", "session_task_list"},
                              {"requestId", QUuid::createUuid().toString(QUuid::WithoutBraces)}};
    int firstCalls = 0, retryCalls = 0;
    panel.manageSessionTasks(request, [&](const QJsonObject&) { ++firstCalls; });
    QCOMPARE(transports.size(), 1);
    transports.first()({});
    QCOMPARE(firstCalls, 0);
    QJsonObject accepted;
    panel.manageSessionTasks(request, [&](const QJsonObject& result) {
        ++retryCalls;
        accepted = result;
    });
    QCOMPARE(transports.size(), 2);
    transports.first()(QStringLiteral("old transport attempt failed after retry"));
    QCOMPARE(firstCalls, 0);
    QCOMPARE(retryCalls, 0);
    const QJsonObject result{{"ok", true},
                             {"requestId", request.value("requestId")},
                             {"session_id", owner.value("id")},
                             {"tasks", QJsonArray{}},
                             {"next_offset", 0},
                             {"has_more", false}};
    auto wrongOwner = owner;
    wrongOwner.insert("login_session_id", "old-task-login");
    deliverModelReceipt(panel, wrongOwner, request, result);
    auto wrong = result;
    wrong.insert("requestId", "wrong-task-request");
    deliverModelReceipt(panel, owner, request, wrong);
    wrong = result;
    wrong.insert("session_id", "wrong-task-session");
    deliverModelReceipt(panel, owner, request, wrong);
    wrong = result;
    wrong.insert("oversize", QString(50000, QLatin1Char('x')));
    deliverModelReceipt(panel, owner, request, wrong);
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{"type", "command_result"},
                          {"command_id", request.value("requestId")},
                          {"request_id", "wrong-command"},
                          {"result", result}});
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{"type", "command_result"},
                          {"command_id", "wrong-command"},
                          {"request_id", request.value("requestId")},
                          {"result", result}});
    QCOMPARE(retryCalls, 0);
    deliverModelReceipt(panel, owner, request, result);
    QCOMPARE(retryCalls, 1);
    QCOMPARE(firstCalls, 0);
    QCOMPARE(accepted, result);
    // The same account's new login generation cannot adopt a pending old read.
    int staleCalls = 0;
    auto nextRequest = request;
    nextRequest.insert("requestId", QUuid::createUuid().toString(QUuid::WithoutBraces));
    panel.manageSessionTasks(nextRequest, [&](const QJsonObject&) { ++staleCalls; });
    panel.setToolDetailScope(QStringLiteral("owned-task-account"), 5);
    auto staleResult = result;
    staleResult.insert("requestId", nextRequest.value("requestId"));
    deliverModelReceipt(panel, owner, nextRequest, staleResult);
    transports.last()(QStringLiteral("late previous-generation failure"));
    QCOMPARE(staleCalls, 0);
}

void DesktopSessionSyncHostTest::remoteTaskDialogClosesOnOwnerScopeTransportAndOfflineChanges() {
    QTemporaryDir directory;
    auto panel =
        std::make_unique<RemoteAgentPanel>(nullptr, directory.filePath(QStringLiteral("remote-task-lifetime.json")));
    panel->resize(960, 700);
    panel->setToolDetailScope(QStringLiteral("owned-task-account"), 1);
    QList<RemoteAgentPanel::Completion> transports;
    const auto install = [&] {
        setBusinessCommandHandler(*panel,
                                  [&](const QJsonObject&, const QJsonObject&, RemoteAgentPanel::Completion completion) {
                                      transports.append(completion);
                                  }, true);
    };
    install();
    auto owner = modelOwner(QStringLiteral("ses_task_lifetime"));
    panel->openSession(owner);
    panel->show();
    auto* entry = panel->findChild<QPushButton*>(QStringLiteral("remoteAgentTasksButton"));
    QVERIFY(entry && entry->isEnabled());
    const auto open = [&]() -> QPointer<AgentSessionTaskDialog> {
        QTest::mouseClick(entry, Qt::LeftButton);
        for (auto* candidate : panel->findChildren<QDialog*>())
            if (candidate->objectName() == QStringLiteral("agentSessionTaskDialog") && candidate->isVisible())
                return static_cast<AgentSessionTaskDialog*>(candidate);
        return {};
    };
    auto dialog = open();
    QVERIFY(dialog);
    auto offline = owner;
    offline.insert("online", false);
    panel->updateSession(offline);
    QVERIFY(!dialog || !dialog->isVisible());
    QVERIFY(!entry->isEnabled());
    panel->updateSession(owner);
    dialog = open();
    QVERIFY(dialog);
    panel->setToolDetailScope(QStringLiteral("replacement-task-account"), 2);
    QVERIFY(!dialog || !dialog->isVisible());
    QVERIFY(!entry->isEnabled());
    panel->openSession(owner);
    dialog = open();
    QVERIFY(dialog);
    install();
    QVERIFY(!dialog || !dialog->isVisible());
    dialog = open();
    QVERIFY(dialog);
    auto replacement = owner;
    replacement.insert("login_session_id", "replacement-task-login");
    panel->updateSession(replacement);
    QVERIFY(!dialog || !dialog->isVisible());
    QVERIFY(!entry->isEnabled());
    panel->openSession(replacement);
    dialog = open();
    QVERIFY(dialog);
    panel->openSession(modelOwner(QStringLiteral("ses_task_other_owner")));
    QVERIFY(!dialog || !dialog->isVisible());
    dialog = open();
    QVERIFY(dialog);
    QCoreApplication::processEvents();
    panel.reset();
    QVERIFY(!dialog);
    for (const auto& transport : transports) transport(QStringLiteral("completion after panel destruction"));
}

void DesktopSessionSyncHostTest::cleanupTestCase() {
    QVERIFY(QStandardPaths::isTestModeEnabled());
    for (const auto& account : publicationTestAccounts) {
        const auto digest = QString::fromLatin1(QCryptographicHash::hash(account.toUtf8(),
            QCryptographicHash::Sha256).toHex().left(24));
        for (const auto location : {QStandardPaths::AppDataLocation, QStandardPaths::CacheLocation}) {
            const auto root = QDir(QStandardPaths::writableLocation(location)).absolutePath();
            const auto target = QDir::cleanPath(root + QStringLiteral("/session-attachments/") + digest);
            // Remove only the UUID accounts created by this run, under Qt's
            // explicit test-mode root; never remove preferences or user data.
            QVERIFY(target.startsWith(root + QStringLiteral("/session-attachments/")));
            QVERIFY(!QFileInfo::exists(target) || QDir(target).removeRecursively());
        }
    }
}

void DesktopSessionSyncHostTest::imagePublicationJournalKeepsTerminalReceipt() {
    const QString account = publicationTestAccount();
    DesktopSessionRoom room{QStringLiteral("windows"), QStringLiteral("original_login"), QStringLiteral("session")};
    const QString message = QStringLiteral("message"), part = QStringLiteral("part");
    QVERIFY(DesktopSessionAttachments::imagePublication(account, room, message, part).isEmpty());
    QVERIFY(DesktopSessionAttachments::enrollTemporaryImage(account, room, message, part));
    const auto pending = DesktopSessionAttachments::imagePublication(account, room, message, part);
    QCOMPARE(pending.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
    // A failed first attempt is terminal across adapter instances and login replacement.
    DesktopVideoCircleAccess access;
    access.accountId = account;
    const auto failed = DesktopSessionAttachments::uploadTemporaryImage(access, room, message, part, QString());
    QVERIFY(!failed.ok());
    room.login = QStringLiteral("replacement_login");
    QVERIFY(DesktopSessionAttachments::enrollTemporaryImage(account, room, message, part));
    QCOMPARE(DesktopSessionAttachments::imagePublication(account, room, message, part)
                 .value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
}

void DesktopSessionSyncHostTest::remoteTemporaryImagesKeepOrderedStateRows() {
    QTemporaryDir data;
    RemoteAgentPanel panel(nullptr, data.filePath(QStringLiteral("outbox.json")));
    const QJsonObject owner{{QStringLiteral("device_slot"), QStringLiteral("windows")},
        {QStringLiteral("login_session_id"), QStringLiteral("login")}, {QStringLiteral("id"), QStringLiteral("session")},
        {QStringLiteral("online"), false}};
    panel.openSession(owner);
    const QJsonObject image{{QStringLiteral("id"), QStringLiteral("image")},
        {QStringLiteral("kind"), QStringLiteral("image")},
        {QStringLiteral("remoteImage"), QJsonObject{{QStringLiteral("state"), QStringLiteral("pending")},
                                                 {QStringLiteral("retention"), QStringLiteral("temporary")}}}};
    const QJsonObject message{{QStringLiteral("id"), QStringLiteral("message")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("parts"), QJsonArray{
            QJsonObject{{QStringLiteral("id"), QStringLiteral("before")}, {QStringLiteral("kind"), QStringLiteral("text")},
                        {QStringLiteral("text"), QStringLiteral("Before image")}}, image,
            QJsonObject{{QStringLiteral("id"), QStringLiteral("after")}, {QStringLiteral("kind"), QStringLiteral("text")},
                        {QStringLiteral("text"), QStringLiteral("After image")}}}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
        {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QCOMPARE(view->itemCount(), 3);
    const auto cards = panel.findChildren<QLabel*>(QStringLiteral("messageImageLabel"));
    QCOMPARE(cards.size(), 1);
    // The shared message renderer exposes the state independently of localized copy.
    QCOMPARE(cards.first()->property("attachmentState").toString(), QStringLiteral("pending"));
    QVERIFY(!cards.first()->text().isEmpty());
    panel.receivePayload(owner, QStringLiteral("event"),
        {{QStringLiteral("messages"), QJsonArray{message}}});
    QCOMPARE(panel.findChildren<QLabel*>(QStringLiteral("messageImageLabel")), cards);
}

void DesktopSessionSyncHostTest::coordinatorWaitsForPendingImagePublishBeforeUpload() {
    QTemporaryDir workspace;
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const auto session = controller.createSession(workspace.path(), QStringLiteral("Image publication"));
    const auto account = publicationTestAccount();
    QList<DesktopSessionSyncCoordinator::Completion> pendingAcks;
    QString imageMessage, imagePart;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/presence")) {
                completion({{QStringLiteral("login_session_id"), QStringLiteral("owner_login")}}, {});
                return;
            }
            for (const auto& value : body.value(QStringLiteral("messages")).toArray()) {
                const auto message = value.toObject();
                for (const auto& item : message.value(QStringLiteral("parts")).toArray()) {
                    const auto part = item.toObject();
                    if (part.value(QStringLiteral("remoteImage")).toObject().value(QStringLiteral("state")) !=
                        QStringLiteral("pending")) continue;
                    imageMessage = message.value(QStringLiteral("id")).toString();
                    imagePart = part.value(QStringLiteral("id")).toString();
                    QVERIFY(!QJsonDocument(body).toJson().contains(workspace.path().toUtf8()));
                    pendingAcks.append(std::move(completion));
                    return;
                }
            }
            completion({}, {});
        }, [&] { return &controller; }, nullptr, QStringLiteral("image-test"), QStringLiteral("Desktop"));
    coordinator.setAttachmentAccessProvider([&] {
        DesktopVideoCircleAccess access;
        access.accountId = account;  // Missing credentials fail locally after the ACK; no HTTP.
        return access;
    });
    coordinator.start();
    coordinator.connectionReady();
    QVERIFY(controller.agent().submit(MaiSendPrompt{session.toStdString(), "Image event",
        {{workspace.filePath(QStringLiteral("private-screen.png")).toStdString(), "image/png"}}}));
    QTRY_VERIFY_WITH_TIMEOUT(!pendingAcks.isEmpty(), 3000);
    const auto room = coordinator.localRoom(session);
    auto state = [&] {
        return DesktopSessionAttachments::imagePublication(account, room, imageMessage, imagePart)
            .value(QStringLiteral("state")).toString();
    };
    QCOMPARE(state(), QStringLiteral("pending"));
    QTest::qWait(100);
    QCOMPARE(state(), QStringLiteral("pending"));
    pendingAcks.takeFirst()({}, {});
    QTRY_COMPARE_WITH_TIMEOUT(state(), QStringLiteral("failed"), 3000);
    // Later ordinary snapshots must retain the terminal journal receipt.
    coordinator.connectionLost();
    coordinator.connectionReady();
    QTest::qWait(400);
    QCOMPARE(state(), QStringLiteral("failed"));
}

void DesktopSessionSyncHostTest::explicitImagePreparationWaitsForPendingAckWithoutModelOrHistoryScan() {
    class NoModelCall final : public MaiModelClient {
    public:
        int calls = 0;
        MaiError stream(const MaiModelRequest&, const MaiStreamSink&, const std::atomic<bool>&) override {
            ++calls;
            return MaiError::make(MaiErrorCode::Internal, "No model may be called to prepare an image");
        }
        MaiWireApi wireApi() const override {
            return MaiWireApi::Responses;
        }
    };
    QTemporaryDir workspace;
    const QString database = workspace.filePath(QStringLiteral("owned-image-command.sqlite"));
    const QString source = workspace.filePath(QStringLiteral("old-owned.png"));
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(source));
    auto model = std::make_unique<NoModelCall>();
    auto* observed = model.get();
    AgentController controller(std::move(model), database);
    const QString session = controller.createSession(workspace.path(), QStringLiteral("Old single image"));
    MaiMessage message;
    message.id = "message_a";
    message.role = MaiRole::User;
    message.created = message.completed = 1000;
    const std::string part = "part_a";
    message.parts.push_back({part, MaiImagePart{source.toUtf8().toStdString(), "image/png"}, 1000});
    {
        auto store = makeMaiCurrentSessionStore(database.toUtf8().toStdString());
        QVERIFY(store);
        store.value()->putMessage(session.toUtf8().toStdString(), message);
        QVERIFY(!store.value()->lastWriteError().hasError());
    }
    const QString account = publicationTestAccount();
    QList<DesktopSessionSyncCoordinator::Completion> pendingAcks;
    QList<QJsonObject> results;
    QList<DesktopSessionSyncCoordinator::Completion> settledAcks;
    QString ownerLogin = QStringLiteral("login_a");
    bool recovering = false;
    const auto endpoint = qEnvironmentVariable("MAICHAT_IMAGE_TEST_ENDPOINT");
    const bool localTls = !endpoint.isEmpty();
    DesktopVideoCircleAccess access;
    access.accountId = account;
    if (localTls) {
        QVERIFY(endpoint.startsWith(QStringLiteral("https://localhost:")));
        QFile certificate(qEnvironmentVariable("MAICHAT_IMAGE_TEST_CA"));
        QVERIFY(certificate.open(QIODevice::ReadOnly));
        access.authBaseUrl = endpoint + QStringLiteral("/auth");
        access.mediaBaseUrl = endpoint;
        access.accountToken = QStringLiteral("author-token");
        access.caPem = certificate.readAll();
        access.proxyUrl = QStringLiteral("");
        access.signedUploadHostSuffix = QStringLiteral("localhost");
    }
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/presence")) {
                completion({{QStringLiteral("login_session_id"), ownerLogin}}, {});
                return;
            }
            if (path == QStringLiteral("session-sync/send")) {
                const auto chunk = body.value(QStringLiteral("payload")).toObject();
                QCOMPARE(chunk.value(QStringLiteral("chunk_count")).toInt(), 1);
                const auto bytes =
                    QByteArray::fromBase64(chunk.value(QStringLiteral("data_base64")).toString().toLatin1());
                QCOMPARE(QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex()),
                         chunk.value(QStringLiteral("sha256")).toString());
                const auto response = QJsonDocument::fromJson(bytes).object();
                if (response.value(QStringLiteral("type")).toString() == QStringLiteral("command_result"))
                    results.append(response.value(QStringLiteral("result")).toObject());
            }
            for (const auto& row : body.value(QStringLiteral("messages")).toArray())
                for (const auto& value : row.toObject().value(QStringLiteral("parts")).toArray()) {
                    const auto metadata = value.toObject().value(QStringLiteral("remoteImage")).toObject();
                    if (recovering && metadata.value(QStringLiteral("state")).toString() == QStringLiteral("failed") &&
                        metadata.value(QStringLiteral("generation")).toInteger(0) == 1) {
                        settledAcks.append(std::move(completion));
                        return;
                    }
                    if (metadata.value(QStringLiteral("state")).toString() == QStringLiteral("pending") &&
                        (!recovering || metadata.value(QStringLiteral("generation")).toInteger(0) >= 2)) {
                        QVERIFY(!QJsonDocument(body).toJson().contains(workspace.path().toUtf8()));
                        pendingAcks.append(std::move(completion));
                        return;
                    }
                }
            completion({}, {});
        },
        [&] { return &controller; });
    coordinator.setAttachmentAccessProvider([&] { return access; });
    coordinator.start();
    coordinator.connectionReady();
    const auto room = coordinator.localRoom(session);
    QVERIFY(DesktopSessionAttachments::imagePublication(account, room, QString::fromStdString(message.id),
                                                        QString::fromStdString(part))
                .isEmpty());
    coordinator.acceptInbox(QJsonArray{QJsonObject{
        {QStringLiteral("id"), 401},
        {QStringLiteral("kind"), QStringLiteral("command")},
        {QStringLiteral("session_id"), session},
        {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
        {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
        {QStringLiteral("client_message_id"), QStringLiteral("prepare-one")},
        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("prepare_image")},
                                                {QStringLiteral("requestId"), QStringLiteral("prepare-one")},
                                                {QStringLiteral("messageId"), QString::fromStdString(message.id)},
                                                {QStringLiteral("partId"), QString::fromStdString(part)}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(!pendingAcks.isEmpty(), 3000);
    QVERIFY(results.isEmpty());
    QCOMPARE(observed->calls, 0);
    QCOMPARE(DesktopSessionAttachments::imagePublication(account, room, QString::fromStdString(message.id),
                                                         QString::fromStdString(part))
                 .value(QStringLiteral("state"))
                 .toString(),
             QStringLiteral("pending"));
    pendingAcks.takeFirst()({}, {});
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 3000);
    if (localTls) {
        QVERIFY2(results.first().value(QStringLiteral("ok")).toBool(),
                 qPrintable(results.first().value(QStringLiteral("error")).toString()));
        const auto ready = results.first().value(QStringLiteral("remoteImage")).toObject();
        QCOMPARE(ready.value(QStringLiteral("state")).toString(), QStringLiteral("ready"));
        QVERIFY(!ready.contains(QStringLiteral("generation")));
        const auto downloaded = DesktopSessionAttachments::downloadTemporaryImage(
            access, room, QString::fromStdString(message.id), QString::fromStdString(part), ready);
        QVERIFY2(downloaded.ok(), qPrintable(downloaded.error));
        QCOMPARE(QImage(downloaded.path).size(), QSize(8, 8));
    } else {
        QVERIFY(!results.first().value(QStringLiteral("ok")).toBool());  // No credentials: local failure after ACK.
        QCOMPARE(results.first().value(QStringLiteral("errorCode")).toString(), QStringLiteral("image_upload_failed"));
        // Abandon a pending A publication, then request under current B. The
        // failed A generation must be ACKed before a B +1 pending can appear.
        QVERIFY(DesktopSessionAttachments::prepareTemporaryImage(account, room, QString::fromStdString(message.id),
                                                                 QString::fromStdString(part),
                                                                 QStringLiteral("abandoned-a"))
                    .ok());
        coordinator.connectionLost();
        ownerLogin = QStringLiteral("replacement-login");
        recovering = true;
        coordinator.connectionReady();
        const auto replacement = coordinator.localRoom(session);
        coordinator.acceptInbox(QJsonArray{QJsonObject{
            {QStringLiteral("id"), 402},
            {QStringLiteral("kind"), QStringLiteral("command")},
            {QStringLiteral("session_id"), session},
            {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
            {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
            {QStringLiteral("client_message_id"), QStringLiteral("prepare-recovery")},
            {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("prepare_image")},
                                                    {QStringLiteral("requestId"), QStringLiteral("prepare-recovery")},
                                                    {QStringLiteral("messageId"), QString::fromStdString(message.id)},
                                                    {QStringLiteral("partId"), QString::fromStdString(part)}}}}});
        QTRY_VERIFY_WITH_TIMEOUT(!settledAcks.isEmpty(), 3000);
        QCOMPARE(DesktopSessionAttachments::imagePublication(account, replacement, QString::fromStdString(message.id),
                                                             QString::fromStdString(part))
                     .value(QStringLiteral("generation"))
                     .toInteger(),
                 qint64(1));
        QCOMPARE(results.size(), 1);
        settledAcks.takeFirst()({}, {});
        QTRY_VERIFY_WITH_TIMEOUT(!pendingAcks.isEmpty(), 3000);
        const auto newPending = DesktopSessionAttachments::imagePublication(
            account, replacement, QString::fromStdString(message.id), QString::fromStdString(part));
        QCOMPARE(newPending.value(QStringLiteral("generation")).toInteger(), qint64(2));
        QCOMPARE(newPending.value(QStringLiteral("owner_login_session_id")).toString(), ownerLogin);
        QCOMPARE(results.size(), 1);
        pendingAcks.takeFirst()({}, {});
        QTRY_COMPARE_WITH_TIMEOUT(results.size(), 2, 3000);
        QCOMPARE(results.last().value(QStringLiteral("errorCode")).toString(), QStringLiteral("image_upload_failed"));
    }
    QCOMPARE(observed->calls, 0);
    QCOMPARE(controller.agent().listMessages(session.toUtf8().toStdString()).size(), std::size_t(1));
}

void DesktopSessionSyncHostTest::explicitImageJournalRenewsByGenerationAndRejectsOldCompletion() {
    const QString account = publicationTestAccount();
    const DesktopSessionRoom room{QStringLiteral("windows"), QStringLiteral("owned-login"),
                                  QStringLiteral("owned-session")};
    const QString message = QStringLiteral("owned-message"), part = QStringLiteral("owned-part");
    auto first =
        DesktopSessionAttachments::prepareTemporaryImage(account, room, message, part, QStringLiteral("request-one"));
    QVERIFY(first.ok());
    QCOMPARE(first.generation, qint64(0));
    QVERIFY(!first.metadata.contains(QStringLiteral("generation")));
    DesktopVideoCircleAccess access;
    access.accountId = account;
    auto failed = DesktopSessionAttachments::uploadTemporaryImage(access, room, message, part, {}, 0);
    QVERIFY(!failed.ok());
    QCOMPARE(failed.metadata.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
    QVERIFY(
        !DesktopSessionAttachments::prepareTemporaryImage(account, room, message, part, QStringLiteral("request-one"))
             .ok());
    auto renewed =
        DesktopSessionAttachments::prepareTemporaryImage(account, room, message, part, QStringLiteral("request-two"));
    QVERIFY(renewed.ok());
    QCOMPARE(renewed.generation, qint64(1));
    QCOMPARE(renewed.metadata.value(QStringLiteral("generation")).toInteger(), qint64(1));
    QCOMPARE(renewed.metadata.value(QStringLiteral("owner_login_session_id")).toString(), room.login);
    QVERIFY(!DesktopSessionAttachments::uploadTemporaryImage(access, room, message, part, {}, 0).ok());
    const auto canceled = DesktopSessionAttachments::uploadTemporaryImage(access, room, message, part, {}, 1, nullptr,
                                                                          [] { return false; });
    QCOMPARE(canceled.errorCode, QStringLiteral("image_scope_changed"));
    const auto current = DesktopSessionAttachments::imagePublication(account, room, message, part);
    QCOMPARE(current, renewed.metadata);  // Old generation/canceled worker cannot settle the new pending journal.
    const auto samePending = DesktopSessionAttachments::prepareTemporaryImage(account, room, message, part,
                                                                              QStringLiteral("request-concurrent"));
    QCOMPARE(samePending.metadata, current);
    QCOMPARE(samePending.generation, qint64(1));
    const QString liveMessage = QStringLiteral("live-message"), livePart = QStringLiteral("live-part");
    QVERIFY(DesktopSessionAttachments::enrollTemporaryImage(account, room, liveMessage, livePart));
    bool attached = false;
    const auto overlapped =
        DesktopSessionAttachments::uploadTemporaryImage(access, room, liveMessage, livePart, {}, 0, nullptr, [&] {
            if (!attached) {
                attached = true;
                const auto request = DesktopSessionAttachments::prepareTemporaryImage(
                    account, room, liveMessage, livePart, QStringLiteral("attached-live-request"));
                if (!request.ok()) return false;
            }
            return true;
        });
    QVERIFY(attached && !overlapped.ok());
    // The worker's older journal snapshot must not discard a request that
    // attached while I/O was outside the publication mutex.
    const auto duplicate = DesktopSessionAttachments::prepareTemporaryImage(account, room, liveMessage, livePart,
                                                                            QStringLiteral("attached-live-request"));
    QVERIFY(!duplicate.ok());
    QCOMPARE(duplicate.generation, qint64(0));
}

void DesktopSessionSyncHostTest::explicitImageSourceUsesOwnedCorePartAndRevokesOnClear() {
    QTemporaryDir workspace, managed;
    const QString source = managed.filePath(QStringLiteral("owned-old-workspace.png"));
    QImage pixels(8, 8, QImage::Format_RGB32);
    pixels.fill(Qt::green);
    QVERIFY(pixels.save(source));
    const QString database = workspace.filePath(QStringLiteral("owned-path.sqlite"));
    AgentController controller(AgentController::ModelConfig{}, database);
    const QString session = controller.createSession(workspace.path(), QStringLiteral("Stored image authority"));
    MaiMessage image;
    image.id = MaiIdGenerator::newMessageId();
    image.role = MaiRole::Assistant;
    image.created = image.completed = 1000;
    const auto part = MaiIdGenerator::newPartId();
    image.parts.push_back({part, MaiImagePart{source.toUtf8().toStdString(), "image/png"}, 1001});
    {
        auto store = makeMaiCurrentSessionStore(database.toUtf8().toStdString());
        QVERIFY(store);
        store.value()->putMessage(session.toUtf8().toStdString(), image);
        QVERIFY(!store.value()->lastWriteError().hasError());
    }
    std::function<bool()> afterDestruction;
    {
        DesktopSessionSyncHost host(controller);
        host.setImagePublicationScope(publicationTestAccount(), QStringLiteral("windows"),
                                      QStringLiteral("owned-login"));
        auto prepared = host.prepareImage(session, QString::fromStdString(image.id), QString::fromStdString(part),
                                          QStringLiteral("prepare-owned"));
        QVERIFY2(prepared.ok(), qPrintable(prepared.error));
        QCOMPARE(QFileInfo(prepared.path).canonicalFilePath(), QFileInfo(source).canonicalFilePath());
        QVERIFY(!host.prepareImage(session, QString::fromStdString(image.id), QStringLiteral("wrong-part"),
                                   QStringLiteral("wrong"))
                     .ok());
        auto workspaceLease = prepared.canCommit;
        QVERIFY(workspaceLease());
        QVERIFY(controller.setSessionDirectory(session, managed.path()));
        QVERIFY(!workspaceLease());
        auto oldAbsolute = host.prepareImage(session, QString::fromStdString(image.id), QString::fromStdString(part),
                                             QStringLiteral("prepare-again"));
        QVERIFY2(oldAbsolute.ok(), qPrintable(oldAbsolute.error));
        auto clearLease = oldAbsolute.canCommit;
        QVERIFY(clearLease());
        QVERIFY(controller.agent().submit(MaiClearMessages{session.toUtf8().toStdString()}));
        QVERIFY(!clearLease());
        QVERIFY(!host.prepareImage(session, QString::fromStdString(image.id), QString::fromStdString(part),
                                   QStringLiteral("after-clear"))
                     .ok());
        afterDestruction =
            host.imagePreparationGuard(session, QString::fromStdString(image.id), QString::fromStdString(part));
        QVERIFY(afterDestruction());
    }
    QVERIFY(!afterDestruction());
}

void DesktopSessionSyncHostTest::explicitImagePendingOldLoginMustSettleBeforeRenew() {
    const QString account = publicationTestAccount();
    const DesktopSessionRoom original{QStringLiteral("windows"), QStringLiteral("login-a"), QStringLiteral("session")};
    const QString message = QStringLiteral("message"), part = QStringLiteral("part");
    QVERIFY(
        DesktopSessionAttachments::prepareTemporaryImage(account, original, message, part, QStringLiteral("request-a"))
            .ok());
    DesktopVideoCircleAccess access;
    access.accountId = account;
    const auto old = DesktopSessionAttachments::uploadTemporaryImage(access, original, message, part, {}, 0, nullptr,
                                                                     [] { return false; });
    QCOMPARE(old.errorCode, QStringLiteral("image_scope_changed"));
    DesktopSessionRoom replacement = original;
    replacement.login = QStringLiteral("login-b");
    const auto prepared = DesktopSessionAttachments::prepareTemporaryImage(account, replacement, message, part,
                                                                           QStringLiteral("request-b"));
    QVERIFY2(prepared.ok(),
             "New authorized owner must explicitly settle abandoned pending, not stay permanently unpreparable");
    QCOMPARE(prepared.generation, qint64(0));
    QCOMPARE(prepared.metadata.value(QStringLiteral("state")).toString(), QStringLiteral("failed"));
    QVERIFY(prepared.requiresSettledAck);
    const auto stillWaiting = DesktopSessionAttachments::prepareTemporaryImage(account, replacement, message, part,
                                                                               QStringLiteral("concurrent-b"));
    QVERIFY(stillWaiting.requiresSettledAck);
    QCOMPARE(stillWaiting.generation, qint64(0));
    const auto renewed = DesktopSessionAttachments::prepareTemporaryImage(account, replacement, message, part,
                                                                          QStringLiteral("request-b"), true, 0);
    QVERIFY2(renewed.ok(), qPrintable(renewed.error));
    QCOMPARE(renewed.generation, qint64(1));
    QCOMPARE(renewed.metadata.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
    QCOMPARE(renewed.metadata.value(QStringLiteral("owner_login_session_id")).toString(), replacement.login);
    // Late A cannot write its old generation even without the retired worker's runtime lease.
    QVERIFY(!DesktopSessionAttachments::uploadTemporaryImage(access, original, message, part, {}, 0).ok());
    QCOMPARE(DesktopSessionAttachments::imagePublication(account, replacement, message, part), renewed.metadata);
}

void DesktopSessionSyncHostTest::historyImagesNeverEnrollForUpload() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const auto session = controller.createSession({}, QStringLiteral("Legacy image history"));
    QVERIFY(controller.agent().submit(MaiSendPrompt{session.toStdString(), "Old image",
        {{"/private/old-image.png", "image/png"}}}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 3000);
    QTest::qWait(2);
    DesktopSessionSyncHost host(controller);
    const auto account = publicationTestAccount();
    host.setImagePublicationScope(account, QStringLiteral("windows"), QStringLiteral("owner_login"));
    const auto messages = host.historyPage(session, {}, 20).value(QStringLiteral("messages")).toArray();
    bool sawImage = false;
    for (const auto& value : messages) {
        const auto message = value.toObject();
        host.enrollLiveImages(session, message.value(QStringLiteral("id")).toString());
        for (const auto& item : host.historyMessage(session, message.value(QStringLiteral("id")).toString())
                                    .value(QStringLiteral("parts")).toArray()) {
            const auto part = item.toObject();
            if (part.value(QStringLiteral("kind")) != QStringLiteral("image")) continue;
            sawImage = true;
            QVERIFY(!part.contains(QStringLiteral("remoteImage")));
            QVERIFY(!part.contains(QStringLiteral("path")));
        }
    }
    QVERIFY(sawImage);
}

void DesktopSessionSyncHostTest::temporaryImageLocalTlsCachesAcrossExpiryAndOwnerOffline() {
    const auto endpoint = qEnvironmentVariable("MAICHAT_IMAGE_TEST_ENDPOINT");
    if (endpoint.isEmpty()) QSKIP("Run run_session_image_local_tls.py for the disposable local TLS fixture");
    QFile certificate(qEnvironmentVariable("MAICHAT_IMAGE_TEST_CA"));
    QVERIFY(certificate.open(QIODevice::ReadOnly));
    DesktopVideoCircleAccess access;
    access.authBaseUrl = endpoint + QStringLiteral("/auth");
    access.mediaBaseUrl = endpoint;
    access.accountId = publicationTestAccount();
    access.accountToken = QStringLiteral("author-token");
    access.caPem = certificate.readAll();
    access.proxyUrl = QStringLiteral("");
    access.signedUploadHostSuffix = QStringLiteral("localhost");
    QTemporaryDir files;
    QImage pixels(80, 40, QImage::Format_RGBA8888);
    pixels.fill(Qt::blue);
    const auto source = files.filePath(QStringLiteral("screen.png"));
    QVERIFY(pixels.save(source));
    const DesktopSessionRoom room{QStringLiteral("mac"), QStringLiteral("login_a"), QStringLiteral("session_a")};
    const QString messageId = QStringLiteral("message_a"), partId = QStringLiteral("part_a");
    QVERIFY(DesktopSessionAttachments::enrollTemporaryImage(access.accountId, room, messageId, partId));
    const auto uploaded = DesktopSessionAttachments::uploadTemporaryImage(access, room, messageId, partId, source);
    QVERIFY2(uploaded.ok(), qPrintable(uploaded.error));
    const auto ready = uploaded.metadata;
    const QJsonObject owner{{QStringLiteral("device_slot"), room.slot},
        {QStringLiteral("login_session_id"), QStringLiteral("replacement_login")},
        {QStringLiteral("id"), room.session}, {QStringLiteral("online"), false}};
    const auto payload = [&](const QJsonObject& image) {
        return QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{QJsonObject{
            {QStringLiteral("id"), messageId}, {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("id"), partId},
                {QStringLiteral("kind"), QStringLiteral("image")}, {QStringLiteral("remoteImage"), image}}}}}}}};
    };
    const auto show = [&](RemoteAgentPanel& panel) {
        // The common row delegates opening a verified local file to its host.
        // Use the real preview widget in this isolated panel without MainWindow.
        panel.setConversationHostBinder([&panel](ConversationMessageView* row,
                ConversationMessageView::Actions actions, ConversationMessageView::ForwardPreparer) {
            actions.previewImage = [&panel](const QString& path, QWidget*) {
                auto* preview = new ImagePreviewDialog(path, &panel);
                preview->setAttribute(Qt::WA_DeleteOnClose);
                preview->show();
            };
            row->updateActions(std::move(actions));
        });
        panel.setImageAccessProvider([&] { return access; });
        panel.openSession(owner);
        panel.receivePayload(owner, QStringLiteral("history_page"), payload(ready));
        panel.resize(600, 420);
        panel.show();
    };
    RemoteAgentPanel first(nullptr, files.filePath(QStringLiteral("first.json")));
    show(first);
    auto* card = first.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(card);
    QTRY_VERIFY_WITH_TIMEOUT(!card->pixmap().isNull(), 3000);
    QCOMPARE(card->pixmap().size(), QSize(80, 40));
    const auto rendered = card->grab().toImage();
    QRect blueBounds;
    for (int y = 0; y < rendered.height(); ++y)
        for (int x = 0; x < rendered.width(); ++x)
            if (rendered.pixelColor(x, y) == QColor(Qt::blue))
                blueBounds = blueBounds.united(QRect(x, y, 1, 1));
    QVERIFY(!blueBounds.isEmpty());
    QVERIFY2(qAbs(blueBounds.width() - 2 * blueBounds.height()) <= 2,
        qPrintable(QStringLiteral("Displayed 2:1 image was stretched to %1x%2 in a %3x%4 card")
            .arg(blueBounds.width()).arg(blueBounds.height()).arg(card->width()).arg(card->height())));
    QTest::mouseClick(card, Qt::LeftButton);
    QTRY_VERIFY_WITH_TIMEOUT(first.findChild<ImagePreviewDialog*>(), 1000);
    auto* preview = first.findChild<ImagePreviewDialog*>();
    QVERIFY(preview->isVisible());
    // Shared previews follow MainWindow::openImagePreview's application modality.
    QCOMPARE(preview->windowModality(), Qt::ApplicationModal);
    QCOMPARE(preview->sourceImage().size(), QSize(80, 40));
    preview->close();
    const auto screenshot = qEnvironmentVariable("MAICHAT_IMAGE_TEST_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(first.grab().save(screenshot));
    const auto expiry = ready.value(QStringLiteral("expires_at")).toVariant().toLongLong();
    QTest::qWait(int(qMax<qint64>(0, expiry - QDateTime::currentMSecsSinceEpoch()) + 30));
    RemoteAgentPanel reopened(nullptr, files.filePath(QStringLiteral("second.json")));
    show(reopened);
    auto* cached = reopened.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(cached);
    QTRY_VERIFY_WITH_TIMEOUT(!cached->pixmap().isNull(), 3000);
    QCOMPARE(cached->pixmap().size(), QSize(80, 40));
    access.accountId = publicationTestAccount();
    const auto uncached = DesktopSessionAttachments::downloadTemporaryImage(access, room, messageId, partId, ready);
    QVERIFY(!uncached.ok());
    QCOMPARE(uncached.error, QStringLiteral("图片已过期"));
    QVERIFY(uncached.path.isEmpty());
}

void DesktopSessionSyncHostTest::assistantToolImagePublishesPendingWhileTheTurnIsStillRunning() {
    QTemporaryDir workspace;
    const auto source = workspace.filePath(QStringLiteral("owned-image.png"));
    QImage pixels(8, 4, QImage::Format_RGBA8888);
    pixels.fill(Qt::green);
    QVERIFY(pixels.save(source));
    auto model = std::make_unique<ImagePublicationModel>();
    auto* scripted = model.get();
    AgentController controller(std::move(model), {}, [&](MaiToolRegistry& registry) {
        registry.add(std::make_unique<ImagePublicationTool>(source.toStdString()));
    });
    const auto release = qScopeGuard([&] { scripted->release = true; });
    const auto session = controller.createSession(workspace.path(), QStringLiteral("Live assistant image"));
    const auto account = publicationTestAccount();
    bool sawPending = false;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/presence")) {
                completion({{QStringLiteral("login_session_id"), QStringLiteral("owner_login")}}, {});
                return;
            }
            for (const auto& item : body.value(QStringLiteral("messages")).toArray()) {
                const auto message = item.toObject();
                if (message.value(QStringLiteral("role")) != QStringLiteral("assistant")) continue;
                for (const auto& value : message.value(QStringLiteral("parts")).toArray()) {
                    const auto part = value.toObject();
                    if (part.value(QStringLiteral("kind")) != QStringLiteral("image")) continue;
                    sawPending |= part.value(QStringLiteral("remoteImage")).toObject()
                        .value(QStringLiteral("state")) == QStringLiteral("pending");
                }
            }
            completion({}, {});
        }, [&] { return &controller; }, nullptr, QStringLiteral("assistant-image-test"), QStringLiteral("Desktop"));
    coordinator.setAttachmentAccessProvider([&] {
        DesktopVideoCircleAccess access;
        access.accountId = account;
        return access;
    });
    coordinator.start();
    coordinator.connectionReady();
    QVERIFY(controller.sendPrompt(session, QStringLiteral("Observe the owned image")));
    QTRY_VERIFY_WITH_TIMEOUT(scripted->holdingAfterImage.load(), 3000);
    QVERIFY(controller.agent().isBusy(session.toStdString()));
    QTRY_VERIFY_WITH_TIMEOUT(sawPending, 3000);
    QVERIFY(controller.agent().isBusy(session.toStdString()));
}

void DesktopSessionSyncHostTest::ownerQuestionAnswersRequireMatchingConversationAndReceipt() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(std::make_unique<TranscriptQuestionModel>(), {});
    const QString owner = controller.createSession(workspace.path(), QStringLiteral("Question owner"));
    const QString other = controller.createSession(workspace.path(), QStringLiteral("Other owner"));
    DesktopSessionSyncHost host(controller);
    QVERIFY(controller.sendPrompt(owner, QStringLiteral("Ask one question")));
    QTRY_COMPARE(controller.pendingQuestions().size(), size_t(1));
    const MaiQuestionRequest pending = controller.pendingQuestions().front();
    const QString questionId = QString::fromStdString(pending.id);
    const QJsonObject shown = host.historyPage(owner, {}, 20);
    const QJsonObject question = shown.value(QStringLiteral("questions")).toArray().first().toObject();
    QCOMPARE(question.value(QStringLiteral("sessionId")).toString(), owner);
    QCOMPARE(question.value(QStringLiteral("messageId")).toString(), QString::fromStdString(pending.messageId));
    QCOMPARE(question.value(QStringLiteral("partId")).toString(), QString::fromStdString(pending.partId));
    QVERIFY(question.value(QStringLiteral("asked")).toDouble() > 0);
    QJsonObject answer{{QStringLiteral("action"), QStringLiteral("answer")},
                       {QStringLiteral("id"), questionId},
                       {QStringLiteral("text"), QStringLiteral("First")}};
    const QJsonObject wrong = host.applyCommand(other, answer);
    QVERIFY(!wrong.value(QStringLiteral("ok")).toBool());
    QCOMPARE(wrong.value(QStringLiteral("errorCode")).toString(), QStringLiteral("not_found"));
    QCOMPARE(controller.pendingQuestions().size(), size_t(1));
    QJsonObject withMedia = answer;
    withMedia.insert(QStringLiteral("local_files"), QJsonArray{QStringLiteral("unimported.png")});
    const QJsonObject refusedMedia = host.applyCommand(owner, withMedia);
    QVERIFY(!refusedMedia.value(QStringLiteral("ok")).toBool());
    QCOMPARE(refusedMedia.value(QStringLiteral("errorCode")).toString(), QStringLiteral("invalid_input"));
    const QJsonObject accepted = host.applyCommand(owner, answer);
    QVERIFY2(accepted.value(QStringLiteral("ok")).toBool(),
             qPrintable(accepted.value(QStringLiteral("error")).toString()));
    QCOMPARE(accepted.value(QStringLiteral("question_id")).toString(), questionId);
    QVERIFY(!accepted.contains(QStringLiteral("user_message_id")));
    QTRY_VERIFY(!controller.agent().isBusy(owner.toStdString()));
    const QJsonObject stale = host.applyCommand(owner, answer);
    QVERIFY(!stale.value(QStringLiteral("ok")).toBool());
    QCOMPARE(stale.value(QStringLiteral("errorCode")).toString(), QStringLiteral("not_found"));
    int users = 0;
    bool replayed = false;
    for (const QJsonValue& value : host.historyPage(owner, {}, 20).value(QStringLiteral("messages")).toArray()) {
        const auto message = value.toObject();
        QCOMPARE(message.value(QStringLiteral("sessionId")).toString(), owner);
        users += message.value(QStringLiteral("role")).toString() == QStringLiteral("user");
        for (const auto& partValue : message.value(QStringLiteral("parts")).toArray()) {
            const auto part = partValue.toObject();
            if (part.value(QStringLiteral("tool")) != QStringLiteral("question")) continue;
            replayed = part.value(QStringLiteral("input")).toString().contains(QStringLiteral("Which result")) &&
                       part.value(QStringLiteral("output")).toString() == QStringLiteral("First");
        }
    }
    QCOMPARE(users, 1);  // 答案已是工具结果，不能再创建一份 Core user 消息污染上下文。
    QVERIFY(replayed);
}

void DesktopSessionSyncHostTest::childQuestionProjectionKeepsRootHistoryAndPrivatePartsSeparate() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(std::make_unique<TranscriptQuestionModel>(), {});
    const QString root = controller.createSession(workspace.path(), QStringLiteral("Root owner"));
    const QString other = controller.createSession(workspace.path(), QStringLiteral("Unrelated owner"));
    DesktopSessionSyncHost host(controller);
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "question-child", "Ask a child question");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), size_t(1));
    const auto pending = controller.pendingQuestions().front();
    QCOMPARE(pending.sessionId, child.value());
    const auto before = host.historyPage(root, {}, 1);
    QVERIFY(before.value(QStringLiteral("messages")).toArray().isEmpty());
    QCOMPARE(before.value(QStringLiteral("questions")).toArray().size(), 1);
    QCOMPARE(before.value(QStringLiteral("questionMessages")).toArray().size(), 1);
    const auto projection = before.value(QStringLiteral("questionMessages")).toArray().first().toObject();
    QCOMPARE(projection.value(QStringLiteral("id")).toString(), QString::fromStdString(pending.messageId));
    QCOMPARE(projection.value(QStringLiteral("sessionId")).toString(), QString::fromStdString(child.value()));
    QVERIFY(projection.value(QStringLiteral("questionProjection")).toBool());
    const auto parts = projection.value(QStringLiteral("parts")).toArray();
    QCOMPARE(parts.size(), 1);
    QCOMPARE(parts.first().toObject().value(QStringLiteral("tool")).toString(), QStringLiteral("question"));
    QVERIFY(!QJsonDocument(projection).toJson().contains("Private task"));
    const auto isolated = host.historyPage(other, {}, 1);
    QVERIFY(isolated.value(QStringLiteral("questions")).toArray().isEmpty());
    QVERIFY(isolated.value(QStringLiteral("questionMessages")).toArray().isEmpty());
    const auto accepted = host.applyCommand(root, {{QStringLiteral("action"), QStringLiteral("answer")},
                                                   {QStringLiteral("id"), QString::fromStdString(pending.id)},
                                                   {QStringLiteral("text"), QStringLiteral("Second")}});
    QVERIFY(accepted.value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY(!controller.agent().isBusy(child.value()));
    const auto after = host.historyPage(root, {}, 1);
    QVERIFY(after.value(QStringLiteral("messages")).toArray().isEmpty());
    QVERIFY(after.value(QStringLiteral("questions")).toArray().isEmpty());
    QCOMPARE(after.value(QStringLiteral("questionMessages")).toArray().size(), 1);
    const auto replayed = after.value(QStringLiteral("questionMessages")).toArray().first().toObject();
    QCOMPARE(
        replayed.value(QStringLiteral("parts")).toArray().first().toObject().value(QStringLiteral("output")).toString(),
        QStringLiteral("Second"));
    QVERIFY(controller.agent().listMessages(root.toStdString()).empty());
}

void DesktopSessionSyncHostTest::coordinatorPublishesChildQuestionChangesInRootRoom() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(std::make_unique<TranscriptQuestionModel>(), {});
    const QString root = controller.createSession(workspace.path(), QStringLiteral("Root live owner"));
    QList<QJsonObject> published;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/publish")) published.append(body);
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("synthetic-owner"), QStringLiteral("Windows"));
    coordinator.start();
    coordinator.connectionReady();
    const auto child = controller.agent().spawnSubAgent(root.toStdString(), "live-child", "Ask a child question");
    QVERIFY(child);
    QTRY_COMPARE(controller.pendingQuestions().size(), size_t(1));
    const auto pending = controller.pendingQuestions().front();
    const auto sawPending = [&] {
        for (const auto& body : published)
            if (body.value(QStringLiteral("session_id")).toString() == root &&
                body.value(QStringLiteral("questions")).toArray().size() == 1 &&
                body.value(QStringLiteral("questionMessages")).toArray().size() == 1)
                return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(sawPending(), 5000);
    DesktopSessionSyncHost host(controller);
    QVERIFY(host.applyCommand(root, {{QStringLiteral("action"), QStringLiteral("answer")},
                                     {QStringLiteral("id"), QString::fromStdString(pending.id)},
                                     {QStringLiteral("text"), QStringLiteral("First")}})
                .value(QStringLiteral("ok"))
                .toBool());
    const auto sawAnswer = [&] {
        for (const auto& body : published) {
            if (body.value(QStringLiteral("session_id")).toString() != root ||
                !body.value(QStringLiteral("questions")).toArray().isEmpty())
                continue;
            for (const auto& projected : body.value(QStringLiteral("questionMessages")).toArray())
                for (const auto& value : projected.toObject().value(QStringLiteral("parts")).toArray())
                    if (value.toObject().value(QStringLiteral("output")).toString() == QStringLiteral("First"))
                        return true;
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(sawAnswer(), 5000);
    for (const auto& body : published) QCOMPARE(body.value(QStringLiteral("session_id")).toString(), root);
    QVERIFY(controller.agent().listMessages(root.toStdString()).empty());
}

void DesktopSessionSyncHostTest::coordinatorBoundsMessageFramesAndRestoresFullQuestionState() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString database = workspace.filePath(QStringLiteral("large-state.sqlite"));
    AgentController controller(std::make_unique<TranscriptQuestionModel>(), database);
    const QString root = controller.createSession(workspace.path(), QStringLiteral("Bounded room state"));
    const std::string childId = MaiIdGenerator::newSessionId();
    const std::string questionMessageId = MaiIdGenerator::newMessageId();
    const std::string rootMessageId = MaiIdGenerator::newMessageId();
    {
        auto store = makeMaiCurrentSessionStore(database.toStdString());
        QVERIFY(store);
        MaiSession child;
        child.id = childId;
        child.parentId = root.toStdString();
        child.depth = 1;
        child.created = MaiTime::getCurrentTime();
        child.updated = child.created;
        store.value()->putSession(child);
        MaiMessage rootMessage;
        rootMessage.id = rootMessageId;
        rootMessage.role = MaiRole::Assistant;
        rootMessage.created = child.created;
        rootMessage.completed = child.created;
        rootMessage.parts.push_back(
            {MaiIdGenerator::newPartId(), MaiTextPart{std::string(48 * 1024 - 512, 'R')}, rootMessage.created});
        store.value()->putMessage(root.toStdString(), rootMessage);
        MaiMessage projected;
        projected.id = questionMessageId;
        projected.role = MaiRole::Assistant;
        projected.created = child.created;
        projected.completed = child.created;
        MaiToolPart question;
        question.tool = "question";
        question.input = "{\"question\":\"" + std::string(24000, 'Q') + "\"}";
        question.output = std::string(24400, 'A');
        question.state = MaiToolState::Completed;
        projected.parts.push_back({MaiIdGenerator::newPartId(), question, projected.created});
        store.value()->putMessage(childId, projected);
    }
    QList<QJsonObject> published;
    bool holdMessageAcks = false;
    QList<DesktopSessionSyncCoordinator::Completion> heldMessageReplies;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/publish")) {
                published.append(body);
                if (holdMessageAcks && !body.value(QStringLiteral("messages")).toArray().isEmpty()) {
                    heldMessageReplies.append(std::move(completion));
                    return;
                }
            }
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("synthetic-large-state"), QStringLiteral("Windows"));
    coordinator.start();
    coordinator.connectionReady();
    // Only explicitly changed rows are eligible for live publication.
    controller.storedMessageUpdated(root, QString::fromStdString(rootMessageId));
    QTRY_VERIFY_WITH_TIMEOUT(!published.isEmpty(), 5000);
    for (const auto& body : published)
        QVERIFY2(QJsonDocument(body).toJson(QJsonDocument::Compact).size() <= 95 * 1024,
                 "A root message and child projection exceeded the final publish-frame budget");
    const auto completeStateWasSent = [&] {
        for (const auto& body : published)
            if (body.value(QStringLiteral("messages")).toArray().isEmpty() &&
                body.value(QStringLiteral("questionMessages")).toArray().size() == 1)
                return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(completeStateWasSent(), 5000);
    bool retainedRootText = false;
    for (const auto& body : published)
        for (const auto& value : body.value(QStringLiteral("messages")).toArray()) {
            const auto parts = value.toObject().value(QStringLiteral("parts")).toArray();
            retainedRootText |=
                parts.first().toObject().value(QStringLiteral("text")).toString().size() == 48 * 1024 - 512;
        }
    QVERIFY(retainedRootText);
    const int afterCompleteState = published.size();
    MaiEvent idle;
    idle.type = MaiEventType::SessionIdle;
    idle.sessionId = root.toStdString();
    controller.agent().eventBus().publish(idle);
    QTest::qWait(450);
    QCOMPARE(published.size(), afterCompleteState);  // 最终实际状态 digest 已记录，不重复发小状态帧。

    // 两代消息帧倒序返回，较早一代还失败；必须释放全部计数后只补最新问答状态。
    holdMessageAcks = true;
    const auto updateStoredState = [&](char textFill, char answerFill) {
        auto store = makeMaiCurrentSessionStore(database.toStdString());
        if (!store) return false;
        MaiMessage message;
        if (!store.value()->getMessage(root.toStdString(), rootMessageId, message)) return false;
        std::get<MaiTextPart>(message.parts.front().body).text.assign(48 * 1024 - 512, textFill);
        store.value()->putMessage(root.toStdString(), message);
        if (!store.value()->getMessage(childId, questionMessageId, message)) return false;
        std::get<MaiToolPart>(message.parts.front().body).output.assign(24400, answerFill);
        store.value()->putMessage(childId, message);
        controller.agent().eventBus().publish(idle);
        controller.storedMessageUpdated(root, QString::fromStdString(rootMessageId));
        return true;
    };
    QVERIFY(updateStoredState('S', 'A'));
    QTRY_COMPARE_WITH_TIMEOUT(heldMessageReplies.size(), 1, 5000);
    QVERIFY(updateStoredState('T', 'B'));
    QTRY_COMPARE_WITH_TIMEOUT(heldMessageReplies.size(), 2, 5000);
    const int beforeAcks = published.size();
    heldMessageReplies[1]({}, {});
    QCOMPARE(published.size(), beforeAcks);
    heldMessageReplies[0]({}, QStringLiteral("Synthetic older frame failed"));
    const auto newestStateWasRestored = [&] {
        for (int index = beforeAcks; index < published.size(); ++index) {
            const auto body = published[index];
            const auto projection = body.value(QStringLiteral("questionMessages")).toArray();
            if (!body.value(QStringLiteral("messages")).toArray().isEmpty() || projection.size() != 1) continue;
            const auto output = projection.first()
                                    .toObject()
                                    .value(QStringLiteral("parts"))
                                    .toArray()
                                    .first()
                                    .toObject()
                                    .value(QStringLiteral("output"))
                                    .toString();
            if (output.size() == 24400 && output.startsWith(QLatin1Char('B'))) return true;
        }
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(newestStateWasRestored(), 5000);
    for (const auto& body : published) QVERIFY(QJsonDocument(body).toJson(QJsonDocument::Compact).size() <= 95 * 1024);
    const int afterLatestState = published.size();
    controller.agent().eventBus().publish(idle);
    QTest::qWait(450);
    QCOMPARE(published.size(), afterLatestState);
}

void DesktopSessionSyncHostTest::coordinatorPublishesUpdatedAssistantOutsideLatestPage() {
    for (const bool asksQuestion : {false, true}) {
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        auto model = std::make_unique<PagedAssistantQuestionModel>(asksQuestion);
        auto* gate = model.get();
        AgentController controller(std::move(model), {},
                                   [](MaiToolRegistry& tools) { tools.add(std::make_unique<OwnedPageHistoryTool>()); });
        const QString root = controller.createSession(workspace.path(), QStringLiteral("Paged live owner"));
        DesktopSessionSyncHost host(controller);
        QList<QJsonObject> published;
        DesktopSessionSyncCoordinator coordinator(
            [&](const QString& path, const QByteArray&, const QJsonObject& body,
                DesktopSessionSyncCoordinator::Completion completion) {
                if (path == QStringLiteral("session-sync/publish")) published.append(body);
                QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
            },
            [&] { return &controller; }, nullptr, QStringLiteral("synthetic-paged-owner"), QStringLiteral("Windows"));
        coordinator.start();
        coordinator.connectionReady();
        QVERIFY(controller.sendPrompt(root, QStringLiteral("Hold the stream and continue")));
        QTRY_VERIFY(gate->entered.load());
        const std::string turn = controller.agent().activeTurnId(root.toStdString());
        QVERIFY(!turn.empty());
        const auto recent = host.historyPage(root, {}, 20).value(QStringLiteral("messages")).toArray();
        QCOMPARE(recent.size(), 20);
        for (const auto& value : recent)
            QVERIFY(value.toObject().value(QStringLiteral("id")).toString() != QString::fromStdString(turn));
        const auto* sampling = gate->samplingSignal.load();
        QVERIFY(sampling);
        QVERIFY(!sampling->load());  // History padding must not interrupt the sampling under observation.
        gate->emitTail = true;
        QTRY_VERIFY(gate->tailSent.load());
        const auto sawOldTail = [&] {
            for (const auto& body : published)
                for (const auto& value : body.value(QStringLiteral("messages")).toArray()) {
                    const auto message = value.toObject();
                    if (message.value(QStringLiteral("id")).toString() != QString::fromStdString(turn)) continue;
                    for (const auto& part : message.value(QStringLiteral("parts")).toArray())
                        if (part.toObject()
                                .value(QStringLiteral("text"))
                                .toString()
                                .contains(QStringLiteral("Late streamed tail")))
                            return true;
                }
            return false;
        };
        // Session Sync publishes committed assistant items. Waiting for a
        // partial delta here deadlocks the fixture before the item can finish.
        QTest::qWait(250);
        QVERIFY(!sawOldTail());
        gate->release = true;
        QTRY_VERIFY_WITH_TIMEOUT(sawOldTail(), 5000);
        if (asksQuestion) {
            // 流式结束后在工具边界接收补充，尚未开始的问题工具应被取消，而不是等用户回答旧计划。
            // 取消回执仍须把已挤出最新页的原 assistant 更新发布回去。
            QTRY_VERIFY(!controller.agent().isBusy(root.toStdString()));
            QCOMPARE(controller.pendingQuestions().size(), size_t(0));
        }
        QTRY_VERIFY(!controller.agent().isBusy(root.toStdString()));
        const auto sawFinalOldMessage = [&] {
            for (const auto& body : published)
                for (const auto& value : body.value(QStringLiteral("messages")).toArray()) {
                    const auto message = value.toObject();
                    if (message.value(QStringLiteral("id")).toString() != QString::fromStdString(turn) ||
                        message.value(QStringLiteral("completed")).toDouble() <= 0)
                        continue;
                    if (!asksQuestion) return true;
                    for (const auto& part : message.value(QStringLiteral("parts")).toArray())
                        if (part.toObject().value(QStringLiteral("state")).toString() == QStringLiteral("canceled") &&
                            part.toObject()
                                .value(QStringLiteral("output"))
                                .toString()
                                .contains(QStringLiteral("not executed because new user input arrived")))
                            return true;
                }
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(sawFinalOldMessage(), 5000);
        for (const auto& body : published) QCOMPARE(body.value(QStringLiteral("session_id")).toString(), root);
    }
}

void DesktopSessionSyncHostTest::remoteLifecycleCreatesAndDeletesInRequestedWorkspace() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(AgentController::ModelConfig{}, {});
    DesktopSessionSyncHost host(controller);
    const QJsonObject created = host.applyCommand(QStringLiteral("session_lifecycle"),
                                                  {{QStringLiteral("action"), QStringLiteral("session_create")},
                                                   {QStringLiteral("workspace_path"), workspace.path()}});
    QVERIFY2(created.value(QStringLiteral("ok")).toBool(),
             qPrintable(created.value(QStringLiteral("error")).toString()));
    const QString id = created.value(QStringLiteral("session_id")).toString();
    QVERIFY(!id.isEmpty());
    MaiSession session;
    QVERIFY(controller.agent().getSession(id.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.directory), QDir(workspace.path()).canonicalPath());
    const QJsonObject removed = host.applyCommand(
        QStringLiteral("session_lifecycle"),
        {{QStringLiteral("action"), QStringLiteral("session_delete")}, {QStringLiteral("target_session_id"), id}});
    QVERIFY2(removed.value(QStringLiteral("ok")).toBool(),
             qPrintable(removed.value(QStringLiteral("error")).toString()));
    QVERIFY(!controller.agent().getSession(id.toStdString(), session));
    const QJsonObject invalid = host.applyCommand(
        QStringLiteral("session_lifecycle"), {{QStringLiteral("action"), QStringLiteral("session_create")},
                                              {QStringLiteral("workspace_path"), QStringLiteral("relative/path")}});
    QVERIFY(!invalid.value(QStringLiteral("ok")).toBool());
    QTemporaryDir defaultWorkspace;
    QVERIFY(defaultWorkspace.isValid());
    host.setDefaultWorkspaceDirectory(defaultWorkspace.path());
    const QJsonObject defaultCreated = host.applyCommand(
        QStringLiteral("session_lifecycle"), {{QStringLiteral("action"), QStringLiteral("session_create")}});
    QVERIFY(defaultCreated.value(QStringLiteral("ok")).toBool());
    const QString defaultId = defaultCreated.value(QStringLiteral("session_id")).toString();
    QVERIFY(controller.agent().getSession(defaultId.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.directory), QDir(defaultWorkspace.path()).canonicalPath());
    QTemporaryDir otherWorkspace;
    QVERIFY(otherWorkspace.isValid());
    const QJsonObject switched = host.applyCommand(QStringLiteral("session_lifecycle"),
                                                   {{QStringLiteral("action"), QStringLiteral("session_set_workspace")},
                                                    {QStringLiteral("target_session_id"), defaultId},
                                                    {QStringLiteral("workspace_path"), otherWorkspace.path()}});
    QVERIFY2(switched.value(QStringLiteral("ok")).toBool(),
             qPrintable(switched.value(QStringLiteral("error")).toString()));
    QCOMPARE(switched.value(QStringLiteral("session_id")).toString(), defaultId);
    QVERIFY(controller.agent().getSession(defaultId.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.directory), QDir(otherWorkspace.path()).canonicalPath());
    QCOMPARE(controller.agent().listSessions().size(), size_t(1));
    const QJsonObject badWorkspace = host.applyCommand(
        QStringLiteral("session_lifecycle"), {{QStringLiteral("action"), QStringLiteral("session_set_workspace")},
                                              {QStringLiteral("target_session_id"), defaultId},
                                              {QStringLiteral("workspace_path"), QStringLiteral("relative/path")}});
    QVERIFY(!badWorkspace.value(QStringLiteral("ok")).toBool());
}

void DesktopSessionSyncHostTest::coordinatorCreatesFirstRemoteSessionAndMatchesLifecycleResult() {
    AgentController controller(AgentController::ModelConfig{}, {});
    const QJsonObject device{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    QJsonObject sent;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send") &&
                body.value(QStringLiteral("kind")) == QStringLiteral("command"))
                sent = body;
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("mac-install"), QStringLiteral("Mac"));
    coordinator.start();
    coordinator.acceptDevices(QJsonArray{device});
    QJsonObject completed;
    QString error;
    coordinator.sendRemoteLifecycle(device, {{QStringLiteral("action"), QStringLiteral("session_create")}},
                                    [&](const QJsonObject& value, const QString& failure) {
                                        completed = value;
                                        error = failure;
                                    });
    QCOMPARE(sent.value(QStringLiteral("session_id")).toString(), QStringLiteral("session_lifecycle"));
    QCOMPARE(sent.value(QStringLiteral("to_slot")).toString(), QStringLiteral("ios_phone"));
    QVERIFY(!sent.value(QStringLiteral("payload")).toObject().contains(QStringLiteral("workspace_path")));
    const QString commandId = sent.value(QStringLiteral("client_message_id")).toString();
    QVERIFY(!commandId.isEmpty());
    const QJsonObject result{
        {QStringLiteral("type"), QStringLiteral("command_result")},
        {QStringLiteral("command_id"), commandId},
        {QStringLiteral("result"),
         QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("session_id"), QStringLiteral("ses_new")}}}};
    const QJsonObject envelope{{QStringLiteral("id"), 7},
                               {QStringLiteral("kind"), QStringLiteral("event")},
                               {QStringLiteral("session_id"), QStringLiteral("session_lifecycle")},
                               {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
                               {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
                               {QStringLiteral("payload"), result}};
    coordinator.acceptInbox(QJsonArray{envelope});
    QVERIFY(error.isEmpty());
    QCOMPARE(completed.value(QStringLiteral("session_id")).toString(), QStringLiteral("ses_new"));
}

void DesktopSessionSyncHostTest::coordinatorAppliesPhoneLifecycleToDesktop() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentController controller(AgentController::ModelConfig{}, {});
    QList<QJsonObject> sent;
    int latestPresenceCount = -1;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send")) sent.append(body);
            if (path == QStringLiteral("session-sync/presence"))
                latestPresenceCount = body.value(QStringLiteral("sessions")).toArray().size();
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("mac-install"), QStringLiteral("Mac"));
    coordinator.setDefaultWorkspaceDirectory(workspace.path());
    coordinator.start();
    coordinator.connectionReady();
    coordinator.acceptInbox(QJsonArray{QJsonObject{
        {QStringLiteral("id"), 1},
        {QStringLiteral("kind"), QStringLiteral("command")},
        {QStringLiteral("session_id"), QStringLiteral("session_lifecycle")},
        {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
        {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
        {QStringLiteral("client_message_id"), QStringLiteral("create-1")},
        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("session_create")}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(latestPresenceCount == 1 && !sent.isEmpty(), 5000);
    QCOMPARE(sent.first().value(QStringLiteral("session_id")).toString(), QStringLiteral("session_lifecycle"));
    const QJsonObject created = sent.first().value(QStringLiteral("payload")).toObject();
    QCOMPARE(created.value(QStringLiteral("command_id")).toString(), QStringLiteral("create-1"));
    const QString id =
        created.value(QStringLiteral("result")).toObject().value(QStringLiteral("session_id")).toString();
    QVERIFY(!id.isEmpty());
    MaiSession session;
    QVERIFY(controller.agent().getSession(id.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.directory), QDir(workspace.path()).canonicalPath());
    QTemporaryDir otherWorkspace;
    QVERIFY(otherWorkspace.isValid());
    coordinator.acceptInbox(QJsonArray{QJsonObject{
        {QStringLiteral("id"), 3},
        {QStringLiteral("kind"), QStringLiteral("command")},
        {QStringLiteral("session_id"), QStringLiteral("session_lifecycle")},
        {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
        {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
        {QStringLiteral("client_message_id"), QStringLiteral("workspace-1")},
        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("session_set_workspace")},
                                                {QStringLiteral("target_session_id"), id},
                                                {QStringLiteral("workspace_path"), otherWorkspace.path()}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(sent.size() >= 2, 5000);
    QVERIFY(controller.agent().getSession(id.toStdString(), session));
    QCOMPARE(QString::fromStdString(session.directory), QDir(otherWorkspace.path()).canonicalPath());
    QCOMPARE(sent.last().value(QStringLiteral("payload")).toObject().value(QStringLiteral("command_id")).toString(),
             QStringLiteral("workspace-1"));
    coordinator.acceptInbox(QJsonArray{QJsonObject{
        {QStringLiteral("id"), 2},
        {QStringLiteral("kind"), QStringLiteral("command")},
        {QStringLiteral("session_id"), QStringLiteral("session_lifecycle")},
        {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
        {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
        {QStringLiteral("client_message_id"), QStringLiteral("delete-1")},
        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("session_delete")},
                                                {QStringLiteral("target_session_id"), id}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(latestPresenceCount == 0 && sent.size() >= 3, 5000);
    QVERIFY(!controller.agent().getSession(id.toStdString(), session));
    const QJsonObject deleted = sent.last().value(QStringLiteral("payload")).toObject();
    QCOMPARE(deleted.value(QStringLiteral("command_id")).toString(), QStringLiteral("delete-1"));
    QCOMPARE(deleted.value(QStringLiteral("result")).toObject().value(QStringLiteral("session_id")).toString(), id);
}

void DesktopSessionSyncHostTest::sessionListOffersLifecycleActionsForRemoteDevice() {
    AgentController controller(AgentController::ModelConfig{}, {});
    AgentSessionList sessions(controller);
    sessions.resize(320, 460);
    const QJsonObject device{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_name"), QStringLiteral("iPhone")},
                             {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    sessions.setRemoteDevices(QJsonArray{device});
    sessions.show();
    auto* list = sessions.findChild<QListWidget*>();
    QVERIFY(list);
    // The empty local device keeps its + entry; the remote header follows it.
    QCOMPARE(list->count(), 2);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("这台")));
    QVERIFY(list->item(1)->text().contains(QStringLiteral("0")));
    if (qEnvironmentVariableIsSet("MAICHAT_REMOTE_SESSION_SCREENSHOT"))
        QVERIFY(sessions.grab().save(qEnvironmentVariable("MAICHAT_REMOTE_SESSION_SCREENSHOT")));
    QSignalSpy create(&sessions, &AgentSessionList::remoteCreateRequested);
    const QRect header = list->visualItemRect(list->item(1));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {},
                      QPoint(header.right() - UiZoom::s(100), header.center().y()));
    QCOMPARE(create.size(), 1);
    QCOMPARE(create.first().first().toJsonObject().value(QStringLiteral("device_id")).toString(),
             QStringLiteral("phone-install"));
    QJsonObject remote = device;
    remote.insert(QStringLiteral("id"), QStringLiteral("ses_phone"));
    remote.insert(QStringLiteral("title"), QStringLiteral("手机对话"));
    sessions.setRemoteSessions(QJsonArray{remote});
    QCOMPARE(list->count(), 3);
    QSignalSpy remove(&sessions, &AgentSessionList::remoteDeleteRequested);
    const QRect row = list->visualItemRect(list->item(2));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, QPoint(row.right() - UiZoom::s(25), row.center().y()));
    auto* menu = sessions.findChild<QMenu*>(QStringLiteral("agentRemoteSessionMenu"));
    QVERIFY(menu);
    QVERIFY(menu->actions().size() == 1);
    menu->actions().first()->trigger();
    QCOMPARE(remove.size(), 1);
    QCOMPARE(remove.first().first().toJsonObject().value(QStringLiteral("id")).toString(), QStringLiteral("ses_phone"));
}

void DesktopSessionSyncHostTest::agentToolsReuseRemoteLifecycleCoordinator() {
    AgentController controller(AgentController::ModelConfig{}, {});
    QObject dispatcher;
    QJsonObject lastCommand;
    DesktopSessionSyncCoordinator* coordinatorForReply = nullptr;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send") &&
                body.value(QStringLiteral("kind")) == QStringLiteral("command")) {
                lastCommand = body;
                const QString id = body.value(QStringLiteral("client_message_id")).toString();
                const QString action =
                    body.value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString();
                const QString targetSlot = body.value(QStringLiteral("to_slot")).toString();
                const QString targetLogin = body.value(QStringLiteral("to_login_session_id")).toString();
                const QString resultId = action == QStringLiteral("session_create") ? QStringLiteral("ses_created")
                                         : targetSlot == QStringLiteral("windows")  ? QStringLiteral("ses_windows")
                                                                                    : QStringLiteral("ses_phone");
                const QJsonObject result =
                    action == QStringLiteral("session_set_workspace") && targetSlot == QStringLiteral("ios_phone")
                        ? QJsonObject{{QStringLiteral("ok"), false},
                                      {QStringLiteral("error"),
                                       QStringLiteral("iPhone does not support Workspace switching")}}
                        : QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("session_id"), resultId}};
                QTimer::singleShot(0, &dispatcher, [&, id, result, targetSlot, targetLogin] {
                    if (!coordinatorForReply) return;
                    coordinatorForReply->acceptInbox(
                        QJsonArray{QJsonObject{{QStringLiteral("id"), 7},
                                               {QStringLiteral("kind"), QStringLiteral("event")},
                                               {QStringLiteral("session_id"), QStringLiteral("session_lifecycle")},
                                               {QStringLiteral("from_slot"), targetSlot},
                                               {QStringLiteral("from_login_session_id"), targetLogin},
                                               {QStringLiteral("payload"),
                                                QJsonObject{{QStringLiteral("type"), QStringLiteral("command_result")},
                                                            {QStringLiteral("command_id"), id},
                                                            {QStringLiteral("result"), result}}}}});
                });
            }
            QTimer::singleShot(0, &dispatcher, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("mac-install"), QStringLiteral("Mac"));
    coordinatorForReply = &coordinator;
    const QJsonObject device{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_name"), QStringLiteral("iPhone")},
                             {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    QJsonObject remote = device;
    remote.insert(QStringLiteral("id"), QStringLiteral("ses_phone"));
    remote.insert(QStringLiteral("title"), QStringLiteral("手机对话"));
    coordinator.acceptDevices(QJsonArray{device});
    coordinator.acceptCatalog(QJsonArray{remote});
    MaiToolRegistry registry;
    registerDesktopRemoteSessionTools(registry, &dispatcher, [&] { return &coordinator; });
    MaiTool* list = registry.findForModel("maichat_remote_session_list");
    MaiTool* create = registry.findForModel("maichat_remote_session_create");
    MaiTool* remove = registry.findForModel("maichat_remote_session_delete");
    MaiTool* workspace = registry.findForModel("maichat_remote_session_set_workspace");
    QVERIFY(list && create && remove && workspace);
    QVERIFY(!list->requiresApproval("{}"));
    QVERIFY(!create->requiresApproval("{}"));
    QVERIFY(!create->requiresPerCallApproval("{}"));
    QVERIFY(!remove->requiresApproval("{}"));
    QVERIFY(!remove->requiresPerCallApproval("{}"));
    QVERIFY(!workspace->requiresApproval("{}"));
    QVERIFY(!workspace->requiresPerCallApproval("{}"));
    MaiToolContext context;
    const MaiToolResult listed = list->execute("{}", context);
    QVERIFY(!listed.hasError());
    const QJsonObject listing = QJsonDocument::fromJson(QByteArray::fromStdString(listed.output())).object();
    QCOMPARE(listing.value(QStringLiteral("devices")).toArray().size(), 1);
    QCOMPARE(listing.value(QStringLiteral("sessions"))
                 .toArray()
                 .first()
                 .toObject()
                 .value(QStringLiteral("session_id"))
                 .toString(),
             QStringLiteral("ses_phone"));
    auto created = QtConcurrent::run([&] { return create->execute(R"({"device_slot":"ios_phone"})", context); });
    QTRY_VERIFY_WITH_TIMEOUT(created.isFinished(), 5000);
    const MaiToolResult createdResult = created.result();
    QVERIFY2(!createdResult.hasError(), createdResult.error().message().c_str());
    QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(createdResult.output()))
                 .object()
                 .value(QStringLiteral("session_id"))
                 .toString(),
             QStringLiteral("ses_created"));
    QVERIFY(!lastCommand.value(QStringLiteral("payload")).toObject().contains(QStringLiteral("workspace_path")));
    auto removed = QtConcurrent::run(
        [&] { return remove->execute(R"({"device_slot":"ios_phone","session_id":"ses_phone"})", context); });
    QTRY_VERIFY_WITH_TIMEOUT(removed.isFinished(), 5000);
    const MaiToolResult removedResult = removed.result();
    QVERIFY2(!removedResult.hasError(), removedResult.error().message().c_str());
    QCOMPARE(lastCommand.value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("session_delete"));
    QCOMPARE(
        lastCommand.value(QStringLiteral("payload")).toObject().value(QStringLiteral("target_session_id")).toString(),
        QStringLiteral("ses_phone"));
    auto unsupported = QtConcurrent::run([&] {
        return workspace->execute(
            R"({"device_slot":"ios_phone","session_id":"ses_phone","workspace_path":"/tmp/other"})", context);
    });
    QTRY_VERIFY_WITH_TIMEOUT(unsupported.isFinished(), 5000);
    const MaiToolResult unsupportedResult = unsupported.result();
    QVERIFY(unsupportedResult.hasError());
    QCOMPARE(QString::fromStdString(unsupportedResult.error().message()),
             QStringLiteral("iPhone does not support Workspace switching"));
    QCOMPARE(lastCommand.value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("session_set_workspace"));

    QJsonObject windowsDevice{{QStringLiteral("device_slot"), QStringLiteral("windows")},
                              {QStringLiteral("device_name"), QStringLiteral("Windows PC")},
                              {QStringLiteral("device_id"), QStringLiteral("windows-install")},
                              {QStringLiteral("login_session_id"), QStringLiteral("windows-login")},
                              {QStringLiteral("online"), true}};
    QJsonObject windowsSession = windowsDevice;
    windowsSession.insert(QStringLiteral("id"), QStringLiteral("ses_windows"));
    windowsSession.insert(QStringLiteral("title"), QStringLiteral("Desktop conversation"));
    coordinator.acceptDevices(QJsonArray{device, windowsDevice});
    coordinator.acceptCatalog(QJsonArray{remote, windowsSession});
    auto changed = QtConcurrent::run([&] {
        return workspace->execute(
            R"({"device_slot":"windows","session_id":"ses_windows","workspace_path":"C:\\Projects\\Existing"})",
            context);
    });
    QTRY_VERIFY_WITH_TIMEOUT(changed.isFinished(), 5000);
    const MaiToolResult changedResult = changed.result();
    QVERIFY2(!changedResult.hasError(), changedResult.error().message().c_str());
    QCOMPARE(lastCommand.value(QStringLiteral("to_slot")).toString(), QStringLiteral("windows"));
    QCOMPARE(lastCommand.value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("session_set_workspace"));
    QCOMPARE(QJsonDocument::fromJson(QByteArray::fromStdString(changedResult.output()))
                 .object()
                 .value(QStringLiteral("workspace_path"))
                 .toString(),
             QStringLiteral("C:\\Projects\\Existing"));
}

void DesktopSessionSyncHostTest::remotePermissionButtonsUseSharedWireDecisions() {
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    const QJsonArray permissions{QJsonObject{{QStringLiteral("id"), QStringLiteral("per_one")},
                                             {QStringLiteral("tool"), QStringLiteral("file_write")},
                                             {QStringLiteral("allowForSession"), true}}};
    const QList<QPair<QString, QString>> cases{{QStringLiteral("允许一次"), QStringLiteral("approved")},
                                               {QStringLiteral("本次会话允许"), QStringLiteral("approved_for_session")},
                                               {QStringLiteral("拒绝"), QStringLiteral("denied")}};
    for (const auto& test : cases) {
        QTemporaryDir spool;
        QVERIFY(spool.isValid());
        RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
        QJsonObject sent;
        // Echo the same history generation as the production coordinator.
        panel.setHistoryHandler([&](const QJsonObject& owner, const QString&, int, RemoteAgentPanel::Completion completion) {
            panel.receivePayload(owner, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true},
                                  {QStringLiteral("messages"), QJsonArray{}},
                                  {QStringLiteral("permissions"), permissions}});
            completion({});
        });
        setBusinessCommandHandler(panel,
            [&](const QJsonObject&, const QJsonObject& payload, RemoteAgentPanel::Completion completion) {
                sent = payload;
                completion({});
            });
        panel.show();
        panel.openSession(remote);
        QPushButton* decision = nullptr;
        for (QPushButton* button : panel.findChildren<QPushButton*>())
            if (button->text() == test.first) decision = button;
        QVERIFY(decision != nullptr);
        QTest::mouseClick(decision, Qt::LeftButton);
        QCOMPARE(sent.value(QStringLiteral("action")).toString(), QStringLiteral("permission"));
        QCOMPARE(sent.value(QStringLiteral("decision")).toString(), test.second);
    }
    AgentController controller(AgentController::ModelConfig{}, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("权限测试"));
    DesktopSessionSyncHost host(controller);
    for (const auto& test : cases) {
        const QJsonObject result =
            host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("permission")},
                                          {QStringLiteral("id"), QStringLiteral("per_missing")},
                                          {QStringLiteral("decision"), test.second}});
        QVERIFY(!result.value(QStringLiteral("ok")).toBool());
        QVERIFY(result.value(QStringLiteral("error")).toString() != QStringLiteral("权限决定无效"));
    }
}

void DesktopSessionSyncHostTest::remoteHostReadsAndPersistsOnlyTheTargetSessionModel() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString database = directory.filePath(QStringLiteral("model-owner.sqlite"));
    AgentController::ModelConfig configured;
    configured.glmBaseUrl = QStringLiteral("http://127.0.0.1:1/glm");
    configured.deepseekBaseUrl = QStringLiteral("http://127.0.0.1:1/deepseek");
    configured.accountModelKeyProvider = [](const QString& provider) {
        if (provider == QStringLiteral("glm")) return QStringLiteral("fixture-glm-key");
        if (provider == QStringLiteral("deepseek")) return QStringLiteral("fixture-deepseek-key");
        return QString();
    };
    QString target;
    QString other;
    {
        // Configuration queries use the real provider/catalog router and fake
        // cached keys. No prompt is submitted, so no HTTP/model call occurs.
        AgentController controller(configured, database);
        QVERIFY2(controller.openError().isEmpty(), qPrintable(controller.openError()));
        target = controller.createSession(directory.path(), QStringLiteral("Target model fixture"));
        other = controller.createSession(directory.path(), QStringLiteral("Other model fixture"));
        QVERIFY(!target.isEmpty() && !other.isEmpty());
        // Seed through the existing Core mutation, avoiding the Controller's old global selector.
        QVERIFY(controller.agent().submit(MaiUpdateSession{target.toStdString(), "", "glm-5.4", "", ""}));
        QVERIFY(controller.agent().submit(MaiUpdateSession{other.toStdString(), "", "deepseek-flash", "", ""}));
        DesktopSessionSyncHost host(controller);
        const auto current = host.applyCommand(target, {{QStringLiteral("action"), QStringLiteral("get_session")}});
        QVERIFY2(current.value(QStringLiteral("ok")).toBool(),
                 qPrintable(current.value(QStringLiteral("error")).toString()));
        QCOMPARE(current.value(QStringLiteral("session")).toString(), target);
        QCOMPARE(current.value(QStringLiteral("model")).toString(), QStringLiteral("glm-5.4"));
        QCOMPARE(current.value(QStringLiteral("reasoningEffort")).toString(), QStringLiteral("high"));
        QVERIFY(current.value(QStringLiteral("wire")).isString());
        QVERIFY(!current.value(QStringLiteral("wire")).toString().isEmpty());
        QCOMPARE(current.value(QStringLiteral("wire")).toString(), QStringLiteral("responses"));
        // On-demand metadata uses the owner's ordinary typed query. Presence
        // stays small even when many sessions have accumulated usage receipts.
        const auto usage = controller.agent().getModelContextUsage(target.toStdString());
        QVERIFY(usage);
        const auto encodedUsage = MaiSessionRecordCodec::encodeContextUsage(usage.value());
        QVERIFY(encodedUsage);
        QCOMPARE(current.value(QStringLiteral("contextUsage")).toString(), QString::fromStdString(encodedUsage.value()));
        QCOMPARE(host.historyPage(target, {}, 1).value(QStringLiteral("contextUsage")), current.value(QStringLiteral("contextUsage")));
        for (const auto row : host.rootSessions()) {
            QVERIFY(!row.toObject().contains(QStringLiteral("contextUsage")));
        }
        QVERIFY(!current.contains(QStringLiteral("session_id")));
        for (const QString& selected : {QStringLiteral("glm-5.4"), QStringLiteral("glm-5.3-flash"),
                                        QStringLiteral("deepseek-flash"), QStringLiteral("deepseek-v4-pro")}) {
            const auto changed = host.applyCommand(
                target, {{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), selected},
                         {QStringLiteral("reasoningEffort"), QStringLiteral("high")}});
            QVERIFY2(changed.value(QStringLiteral("ok")).toBool(),
                     qPrintable(changed.value(QStringLiteral("error")).toString()));
            QCOMPARE(changed.value(QStringLiteral("session")).toString(), target);
            QCOMPARE(changed.value(QStringLiteral("model")).toString(), selected);
            QCOMPARE(changed.value(QStringLiteral("reasoningEffort")).toString(), QStringLiteral("high"));
            QVERIFY(changed.value(QStringLiteral("wire")).isString());
            QVERIFY(!changed.value(QStringLiteral("wire")).toString().isEmpty());
            QCOMPARE(changed.value(QStringLiteral("wire")).toString(), QStringLiteral("responses"));
            QVERIFY(!changed.contains(QStringLiteral("session_id")));
            MaiSession savedTarget;
            MaiSession savedOther;
            QVERIFY(controller.agent().getSession(target.toStdString(), savedTarget));
            QVERIFY(controller.agent().getSession(other.toStdString(), savedOther));
            QCOMPARE(QString::fromStdString(savedTarget.model), selected);
            QCOMPARE(QString::fromStdString(savedTarget.reasoningEffort), QStringLiteral("high"));
            QCOMPARE(QString::fromStdString(savedOther.model), QStringLiteral("deepseek-flash"));
            QCOMPARE(QString::fromStdString(savedTarget.title), QStringLiteral("Target model fixture"));
            QCOMPARE(QDir(QString::fromStdString(savedTarget.directory)).canonicalPath(),
                     QDir(directory.path()).canonicalPath());
            QVERIFY(controller.agent().listMessages(target.toStdString()).empty());
            QVERIFY(controller.agent().listMessages(other.toStdString()).empty());
        }
        // Core v10 has arrived: changing effort uses the same atomic owner path
        // and must survive reopening without touching the other Session's field.
        MaiSession beforeOther;
        QVERIFY(controller.agent().getSession(other.toStdString(), beforeOther));
        const auto effortChanged = host.applyCommand(
            target, {{QStringLiteral("action"), QStringLiteral("set_model")},
                     {QStringLiteral("model"), QStringLiteral("deepseek-v4-pro")},
                     {QStringLiteral("reasoningEffort"), QStringLiteral("max")}});
        QVERIFY(effortChanged.value(QStringLiteral("ok")).toBool());
        QCOMPARE(effortChanged.value(QStringLiteral("reasoningEffort")).toString(), QStringLiteral("max"));
        const auto readBack = host.applyCommand(target, {{QStringLiteral("action"), QStringLiteral("get_session")}});
        QCOMPARE(readBack.value(QStringLiteral("reasoningEffort")).toString(), QStringLiteral("max"));
        MaiSession afterOther;
        QVERIFY(controller.agent().getSession(other.toStdString(), afterOther));
        QCOMPARE(QString::fromStdString(afterOther.reasoningEffort), QString::fromStdString(beforeOther.reasoningEffort));
    }
    AgentController reopened(configured, database);
    QVERIFY2(reopened.openError().isEmpty(), qPrintable(reopened.openError()));
    MaiSession savedTarget;
    MaiSession savedOther;
    QVERIFY(reopened.agent().getSession(target.toStdString(), savedTarget));
    QVERIFY(reopened.agent().getSession(other.toStdString(), savedOther));
    QCOMPARE(QString::fromStdString(savedTarget.model), QStringLiteral("deepseek-v4-pro"));
    QCOMPARE(QString::fromStdString(savedTarget.reasoningEffort), QStringLiteral("max"));
    QCOMPARE(QString::fromStdString(savedOther.model), QStringLiteral("deepseek-flash"));
}

void DesktopSessionSyncHostTest::remoteHostRejectsInvalidAndBusyModelChangesWithoutMutation() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto model = std::make_unique<HeldSteeringModel>();
    auto* held = model.get();
    AgentController controller(std::move(model), {});
    const QString target = controller.createSession(directory.path());
    const QString other = controller.createSession(directory.path());
    QVERIFY(controller.agent().submit(MaiUpdateSession{target.toStdString(), "", "glm-5.4", "", ""}));
    QVERIFY(controller.agent().submit(MaiUpdateSession{other.toStdString(), "", "deepseek-flash", "", ""}));
    DesktopSessionSyncHost host(controller);
    for (const QJsonObject& invalid : {
             QJsonObject{{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), QStringLiteral("unknown-model")}},
             QJsonObject{{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), QStringLiteral("glm-5.3-flash")},
                         {QStringLiteral("reasoningEffort"), QStringLiteral("disabled")}},
             QJsonObject{{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), QStringLiteral("glm-5.3-flash")},
                         {QStringLiteral("endpoint"), QStringLiteral("https://untrusted.invalid")}},
             QJsonObject{{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), QStringLiteral("glm-5.3-flash")},
                         {QStringLiteral("path"), QStringLiteral("untrusted-model.bin")}},
             QJsonObject{{QStringLiteral("action"), QStringLiteral("set_model")},
                         {QStringLiteral("model"), QStringLiteral("glm-5.3-flash")},
                         {QStringLiteral("api_key"), QStringLiteral("fake-not-a-user-key")}}}) {
        const auto result = host.applyCommand(target, invalid);
        QVERIFY(!result.value(QStringLiteral("ok")).toBool());
        QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());
        MaiSession saved;
        QVERIFY(controller.agent().getSession(target.toStdString(), saved));
        QCOMPARE(QString::fromStdString(saved.model), QStringLiteral("glm-5.4"));
    }
    QVERIFY(!host.applyCommand(QStringLiteral("ses_missing"),
                               {{QStringLiteral("action"), QStringLiteral("get_session")}})
                 .value(QStringLiteral("ok")).toBool());
    const auto release = qScopeGuard([&] {
        held->release.store(true);
        controller.agent().waitIdle();
    });
    QVERIFY(controller.agent().submit(MaiSendPrompt{target.toStdString(), "Hold this owner turn"}));
    QTRY_VERIFY_WITH_TIMEOUT(held->entered.load(), 3000);
    const auto turn = controller.agent().activeTurnId(target.toStdString());
    QVERIFY(!turn.empty());
    const auto refused = host.applyCommand(
        target, {{QStringLiteral("action"), QStringLiteral("set_model")},
                 {QStringLiteral("model"), QStringLiteral("deepseek-v4-pro")},
                 {QStringLiteral("reasoningEffort"), QStringLiteral("max")}});
    QVERIFY(!refused.value(QStringLiteral("ok")).toBool());
    QVERIFY(!refused.value(QStringLiteral("error")).toString().isEmpty());
    MaiSession unchanged;
    QVERIFY(controller.agent().getSession(target.toStdString(), unchanged));
    QCOMPARE(QString::fromStdString(unchanged.model), QStringLiteral("glm-5.4"));
    QCOMPARE(QString::fromStdString(controller.agent().activeTurnId(target.toStdString())),
             QString::fromStdString(turn));
    const auto independent = host.applyCommand(
        other, {{QStringLiteral("action"), QStringLiteral("set_model")},
                {QStringLiteral("model"), QStringLiteral("glm-5.3-flash")}});
    QVERIFY2(independent.value(QStringLiteral("ok")).toBool(),
             qPrintable(independent.value(QStringLiteral("error")).toString()));
    QCOMPARE(independent.value(QStringLiteral("session")).toString(), other);
    MaiSession changedOther;
    QVERIFY(controller.agent().getSession(other.toStdString(), changedOther));
    QCOMPARE(QString::fromStdString(changedOther.model), QStringLiteral("glm-5.3-flash"));
    QVERIFY(controller.agent().isBusy(target.toStdString()));
}

void DesktopSessionSyncHostTest::coordinatorModelCommandKeepsOwnerTupleAndRejectsOldLogin() {
    AgentController controller(AgentController::ModelConfig{}, {});
    QList<QJsonObject> sent;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send")) sent.append(body);
            completion({{QStringLiteral("id"), sent.size()}}, {});
        }, [&] { return &controller; });
    const auto owner = modelOwner(QStringLiteral("ses_remote_model"));
    coordinator.acceptCatalog(QJsonArray{owner});
    const QJsonObject action{{QStringLiteral("action"), QStringLiteral("set_model")},
                             {QStringLiteral("model"), QStringLiteral("deepseek-v4-pro")},
                             {QStringLiteral("reasoningEffort"), QStringLiteral("max")},
                             {QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces)}};
    QString error;
    coordinator.sendRemoteCommand(owner, action, [&](const QJsonObject&, const QString& failure) { error = failure; });
    QVERIFY(error.isEmpty());
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent.first().value(QStringLiteral("to_slot")), owner.value(QStringLiteral("device_slot")));
    QCOMPARE(sent.first().value(QStringLiteral("to_login_session_id")), owner.value(QStringLiteral("login_session_id")));
    QCOMPARE(sent.first().value(QStringLiteral("session_id")), owner.value(QStringLiteral("id")));
    QCOMPARE(sent.first().value(QStringLiteral("kind")).toString(), QStringLiteral("command"));
    QCOMPARE(sent.first().value(QStringLiteral("payload")).toObject(), action);
    QCOMPARE(sent.first().value(QStringLiteral("client_message_id")), action.value(QStringLiteral("requestId")));
    auto replacement = owner;
    replacement.insert(QStringLiteral("login_session_id"), QStringLiteral("replacement-model-login"));
    coordinator.acceptCatalog(QJsonArray{replacement});
    coordinator.sendRemoteCommand(owner, action, [&](const QJsonObject&, const QString& failure) { error = failure; });
    QVERIFY(!error.isEmpty());
    QCOMPARE(sent.size(), 1);
    replacement.insert(QStringLiteral("online"), false);
    coordinator.acceptCatalog(QJsonArray{replacement});
    coordinator.sendRemoteCommand(replacement, action,
                                  [&](const QJsonObject&, const QString& failure) { error = failure; });
    QVERIFY(!error.isEmpty());
    QCOMPARE(sent.size(), 1);
}

void DesktopSessionSyncHostTest::importedHistorySnapshotExposesOnlyDisplayProjection() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString database = workspace.filePath(QStringLiteral("owned-history-display.sqlite"));
    AgentController::ModelConfig model;
    AgentController controller(model, database);
    const QString session = controller.createSession({});
    MaiIMHistorySource source;
    source.profile = MaiIMHistoryProfile::Desktop;
    source.ownerUserId = "owned-owner";
    source.peerUserId = "owned-peer";
    source.provenance = "owner_only_legacy";
    source.coverage = "local_persisted";
    MaiIMHistoryRecord record;
    record.rowId = "owned-display-row";
    record.fromUserId = source.peerUserId;
    record.toUserId = source.ownerUserId;
    record.direction = MaiIMHistoryDirection::Incoming;
    record.createdAtMillis = 42;
    record.kind = "file";
    record.text = "Owned original text\nSecond line; literal \\n";
    record.quote = MaiIMHistoryQuote{"original-not-core-message", "quoted-owner", "Quoted digest", "text"};
    record.media.push_back({"file", "metadata-only.bin", "application/octet-stream",
                            "/never-read/owned-private-file.bin", "/never-read/owned-private-cover.png",
                            UINT64_C(9007199254740993), 0, 0, 0, true, false});
    const auto formatted = maiFormatIMHistoryContextRecord(record, source);
    QVERIFY(formatted);
    const auto begun = controller.agent().beginContextImport(
        {session.toStdString(), "im:" + std::string(64, 'c'), "owned-display-snapshot", "Owned history"});
    QVERIFY(begun);
    QVERIFY(controller.agent().appendContextImport(begun.value().importId, 0, {formatted.value()}));
    QVERIFY(controller.agent().commitContextImport(begun.value().importId));
    const auto originals = controller.agent().listMessages(session.toStdString());
    QCOMPARE(originals.size(), std::size_t(1));
    DesktopSessionSyncHost host(controller);
    const auto assertProjection = [&](const QJsonObject& shown) {
        QCOMPARE(shown.value(QStringLiteral("id")).toString(), QString::fromStdString(originals.front().id));
        QCOMPARE(shown.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
        const auto parts = shown.value(QStringLiteral("parts")).toArray();
        QCOMPARE(parts.size(), 1);
        QCOMPARE(parts.first().toObject().value(QStringLiteral("id")).toString(),
                 QString::fromStdString(originals.front().parts.front().id));
        QCOMPARE(parts.first().toObject().value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
        QCOMPARE(parts.first().toObject().value(QStringLiteral("text")).toString(), QString::fromStdString(record.text));
        const auto hint = shown.value(QStringLiteral("historyDisplay")).toObject();
        QCOMPARE(hint.value(QStringLiteral("state")).toString(), QStringLiteral("available"));
        QVERIFY(hint.value(QStringLiteral("readOnly")).toBool());
        QCOMPARE(hint.value(QStringLiteral("direction")).toString(), QStringLiteral("incoming"));
        QCOMPARE(hint.value(QStringLiteral("quote")).toObject().value(QStringLiteral("digest")).toString(),
                 QStringLiteral("Quoted digest"));
        const auto media = hint.value(QStringLiteral("media")).toArray();
        QCOMPARE(media.size(), 1);
        QCOMPARE(media.first().toObject().value(QStringLiteral("sizeBytes")).toString(), QStringLiteral("9007199254740993"));
        const QByteArray wire = QJsonDocument(shown).toJson(QJsonDocument::Compact);
        QVERIFY(!wire.contains("Imported conversation context."));
        QVERIFY(!wire.contains("historical_record"));
        QVERIFY(!wire.contains("/never-read/"));
        QVERIFY(!wire.contains("owner_user_id"));
        QVERIFY(!wire.contains("stored_status"));
    };
    const auto page = host.historyPage(session, {}, 20).value(QStringLiteral("messages")).toArray();
    QCOMPARE(page.size(), 1);
    assertProjection(page.first().toObject());
    assertProjection(host.historyMessage(session, QString::fromStdString(originals.front().id)));
    MaiMessage unchanged;
    QVERIFY(controller.agent().getMessage(session.toStdString(), originals.front().id, unchanged));
    QCOMPARE(unchanged.text(), formatted.value().text);

    MaiMessage live;
    live.id = MaiIdGenerator::newMessageId();
    live.created = live.completed = 43;
    live.parts.push_back({MaiIdGenerator::newPartId(), MaiTextPart{formatted.value().text}, 43});
    {
        auto store = makeMaiCurrentSessionStore(database.toStdString());
        QVERIFY(store);
        store.value()->putMessage(session.toStdString(), live);
        QVERIFY(!store.value()->lastWriteError().hasError());
    }
    const auto all = host.historyPage(session, {}, 20).value(QStringLiteral("messages")).toArray();
    bool sawLive = false;
    for (const auto& value : all) {
        const auto message = value.toObject();
        if (message.value(QStringLiteral("id")).toString() == QString::fromStdString(originals.front().id)) continue;
        sawLive |= !message.contains(QStringLiteral("historyDisplay")) &&
                   message.value(QStringLiteral("parts")).toArray().first().toObject()
                       .value(QStringLiteral("text")).toString() == QString::fromStdString(formatted.value().text);
    }
    QVERIFY(sawLive);
}

void DesktopSessionSyncHostTest::malformedImportedHistorySnapshotFailsToSafePlaceholder() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString session = controller.createSession({});
    const auto begun = controller.agent().beginContextImport(
        {session.toStdString(), "im:" + std::string(64, 'd'), "owned-malformed-display", "Owned history"});
    QVERIFY(begun);
    QVERIFY(controller.agent().appendContextImport(begun.value().importId, 0,
        {{"owned-invalid-row", "INTERNAL-UNAVAILABLE-WRAPPER", 1}}));
    QVERIFY(controller.agent().commitContextImport(begun.value().importId));
    DesktopSessionSyncHost host(controller);
    const auto messages = host.historyPage(session, {}, 20).value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 1);
    const auto shown = messages.first().toObject();
    QCOMPARE(shown.value(QStringLiteral("historyDisplay")).toObject().value(QStringLiteral("state")).toString(),
             QStringLiteral("unavailable"));
    const auto parts = shown.value(QStringLiteral("parts")).toArray();
    QCOMPARE(parts.size(), 1);
    QCOMPARE(parts.first().toObject().value(QStringLiteral("kind")).toString(), QStringLiteral("text"));
    QVERIFY(!parts.first().toObject().value(QStringLiteral("text")).toString().isEmpty());
    QVERIFY(!QJsonDocument(shown).toJson(QJsonDocument::Compact).contains("INTERNAL-UNAVAILABLE-WRAPPER"));
}

void DesktopSessionSyncHostTest::legacyFriendCommandsAreIgnored() {
    AgentController controller(AgentController::ModelConfig{}, {});
    const auto id = controller.createSession({}, "Original");
    QVERIFY(!id.isEmpty());
    int claimed = 0, accepted = 0;
    QJsonObject operation;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/presence") {
                QVERIFY(!body.contains("friend_controls") && !body.contains("friend_transport"));
                return done({{"login_session_id","test-owner"},{"friend_wss",true}}, {});
            }
            if (body["action"] == "claim") {
                ++claimed;
                return done({{"session_id",id},{"operation",operation}}, {});
            }
            if (body["action"] == "receipt" && body["accepted"].toBool()) ++accepted;
            done({},{});
        }, [&] { return &controller; },nullptr,"owner-device","Desk");
    sync.setConversationOwner({"owner-cloud", "owner"},[]{ return true; });
    sync.start();
    sync.connectionReady();
    auto issue = [&](const QJsonObject& value) {
        operation = value;
        const auto ticket = QUuid::createUuid().toString(QUuid::WithoutBraces);
        const auto room = QString(64,'a');
        sync.acceptInbox({QJsonObject{{"id",claimed+1},{"kind","friend_command"},{"from_slot","friend"},
            {"from_login_session_id",ticket},{"session_id",room},
            {"payload",QJsonObject{{"ticket",ticket},{"room",room},{"peer_im_id","peer"}}}}});
    };
    issue({{"action","session_delete"},{"target_session_id","different"}});
    issue({{"action","rename"},{"title","Updated"}});
    issue({{"action","prompt"},{"text","test input"}});
    QCOMPARE(claimed,0);
    QCOMPARE(accepted,0);
    DesktopSessionSyncHost view(controller);
    QCOMPARE(view.rootSessions().first().toObject()["title"].toString(),QString("Original"));
    QVERIFY(!QJsonDocument(view.historyPage(id,{},20)).toJson().contains("test input"));
}

void DesktopSessionSyncHostTest::appliesRemotePromptToTheExistingLocalSession() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("编译项目"));
    QVERIFY(!sessionId.isEmpty());
    DesktopSessionSyncHost host(controller);
    const QJsonArray sessions = host.rootSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().toObject().value(QStringLiteral("id")).toString(), sessionId);
    QCOMPARE(sessions.first().toObject().value(QStringLiteral("title")).toString(), QStringLiteral("编译项目"));
    QVERIFY(!host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("unknown")}})
                 .value(QStringLiteral("ok"))
                 .toBool());
    QCOMPARE(host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("permission")},
                                           {QStringLiteral("id"), QStringLiteral("per_test")},
                                           {QStringLiteral("decision"), QStringLiteral("grant_everything")}})
                 .value(QStringLiteral("error"))
                 .toString(),
             QStringLiteral("权限决定无效"));
    QVERIFY(host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                          {QStringLiteral("text"), QStringLiteral("继续检查编译错误")}})
                .value(QStringLiteral("ok"))
                .toBool());
    const QJsonObject page = host.historyPage(sessionId, {}, 20);
    QVERIFY(page.value(QStringLiteral("ok")).toBool());
    QVERIFY(page.value(QStringLiteral("permissions")).isArray());
    QVERIFY(page.value(QStringLiteral("questions")).isArray());
    const QJsonArray messages = page.value(QStringLiteral("messages")).toArray();
    QVERIFY(!messages.isEmpty());
    bool sawPrompt = false;
    for (const QJsonValue& value : messages) {
        const QJsonObject message = value.toObject();
        if (message.value(QStringLiteral("role")).toString() != QStringLiteral("user")) continue;
        for (const QJsonValue& part : message.value(QStringLiteral("parts")).toArray())
            sawPrompt |= part.toObject().value(QStringLiteral("text")).toString() == QStringLiteral("继续检查编译错误");
    }
    QVERIFY(sawPrompt);
    QCOMPARE(host.historyPage(QStringLiteral("ses_missing"), {}, 20).value(QStringLiteral("ok")).toBool(), false);
}

void DesktopSessionSyncHostTest::remotePromptCreatesScheduledTaskOnItsOwner() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString database = QDir(workspace.path()).filePath(QStringLiteral("sessions.sqlite"));
    const QString when =
        QDateTime::currentDateTimeUtc().addSecs(300).toString(QStringLiteral("yyyy-MM-dd'T'HH:mm:ss'Z'"));
    const QJsonObject arguments{{QStringLiteral("title"), QStringLiteral("远程定时检查")},
                                {QStringLiteral("instruction"), QStringLiteral("检查桌面构建并总结")},
                                {QStringLiteral("execute_at"), when}};
    const QByteArray encoded = QJsonDocument(arguments).toJson(QJsonDocument::Compact);
    auto model = std::make_unique<ScheduledToolModel>(std::string(encoded.constData(), std::size_t(encoded.size())));
    AgentController controller(std::move(model), database);
    const QString sessionId = controller.createSession(workspace.path());
    QVERIFY(!sessionId.isEmpty());
    DesktopSessionSyncHost host(controller);
    const auto selected = maiCurrentSessionDatabasePath(database.toUtf8().toStdString());
    QVERIFY(selected);
    const auto opened = MaiSessionScheduleStore::open(selected.value() + ".schedule.sqlite");
    QVERIFY(opened.isOk());

    const QJsonObject sent =
        host.applyCommand(sessionId, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                      {QStringLiteral("text"), QStringLiteral("五分钟后检查桌面构建")}});
    QVERIFY2(sent.value(QStringLiteral("ok")).toBool(), qPrintable(sent.value(QStringLiteral("error")).toString()));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().listPendingPermissions().empty() ||
                             !opened.value()->list(sessionId.toStdString()).value().empty(), 5000);
    QVERIFY(controller.agent().listPendingPermissions().empty());
    QVERIFY(host.historyPage(sessionId, {}, 20).value(QStringLiteral("permissions")).toArray().isEmpty());
    controller.agent().waitIdle();
    const auto tasks = opened.value()->list(sessionId.toStdString());
    QVERIFY(tasks.isOk());
    QCOMPARE(tasks.value().size(), std::size_t(1));
    QCOMPARE(QString::fromStdString(tasks.value().front().status), QStringLiteral("scheduled"));
    QCOMPARE(QString::fromStdString(tasks.value().front().instruction), QStringLiteral("检查桌面构建并总结"));
}

void DesktopSessionSyncHostTest::remoteConnectorUsesOneCornerAction() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath("outbox.json"));
    panel.resize(800, 540);
    QJsonObject sent;
    setBusinessCommandHandler(panel, [&](const auto&, const QJsonObject& action, auto done) {
        sent = action;
        done({});
    });
    QJsonObject room{{"id","hcx_owned"},{"device_slot","windows"},{"login_session_id","owner-login"},
                     {"online",true},{"busy",true},{"turnId","turn-1"}};
    panel.openSession(room);
    panel.show();
    auto* editor = panel.findChild<QTextEdit*>("remoteAgentComposer");
    auto* primary = panel.findChild<QPushButton*>("remoteAgentSendButton");
    auto* left = panel.findChild<QPushButton*>("remoteAgentStopButton");
    QVERIFY(editor && primary && left);
    QVERIFY(!primary->isEnabled() && !left->isVisible());
    const QJsonObject prompt{{"id","input-1"},{"role","user"},{"turnId","turn-1"},
                             {"parts",QJsonArray{QJsonObject{{"id","p"},{"kind","text"},{"text","hello"}}}}};
    panel.receivePayload(room, "event", {{"ok",true},{"messages",QJsonArray{prompt}}});
    QTRY_COMPARE(primary->accessibleName(), QStringLiteral("停止当前任务"));
    QVERIFY(!left->isVisible());
    QVERIFY(primary->isVisible() && primary->isEnabled());
    QVERIFY(primary->x() > editor->width()/2);
    if (auto capture=qEnvironmentVariable("MAICHAT_ECHO_CAPTURE"); !capture.isEmpty())
        QVERIFY(panel.grab().save(capture+"/remote-running.png"));
    editor->setPlainText("保留草稿");
    primary->click();
    QCOMPARE(sent["action"].toString(), QString("stop"));
    QCOMPARE(sent["turnId"].toString(), QString("turn-1"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("保留草稿"));
    panel.receivePayload(room,"event",{{"ok",true},{"busy",false},{"turnId",""},{"messages",QJsonArray{}}});
    QTRY_VERIFY(primary->accessibleName()!=QStringLiteral("停止当前任务"));
    QVERIFY(primary->isEnabled() && !left->isVisible());
}

void DesktopSessionSyncHostTest::remoteStopFollowsMountedTurnAcrossRoomSwitch() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath("outbox.json"));
    QJsonObject owner{{"id", "ses_owner"}, {"device_slot", "windows"}, {"login_session_id", "owner-login"},
                      {"online", true}, {"busy", true}, {"turnId", "msg_job"}};
    panel.openSession(owner);
    panel.show();
    auto* stop = panel.findChild<QPushButton*>("remoteAgentStopButton");
    QVERIFY(stop && !stop->isVisible() && !stop->isEnabled());
    const QJsonObject empty{{"id", "msg_job"}, {"role", "assistant"}, {"turnId", "msg_job"},
                            {"active", true}, {"parts", QJsonArray{}}};
    panel.receivePayload(owner, "event", {{"ok", true}, {"messages", QJsonArray{empty}}});
    QVERIFY(!stop->isVisible() && !stop->isEnabled());
    const QJsonObject prompt{{"id", "msg_input"}, {"role", "user"}, {"turnId", "msg_job"},
                             {"parts", QJsonArray{QJsonObject{{"id", "part"}, {"kind", "text"}, {"text", "hello"}}}}};
    panel.receivePayload(owner, "event", {{"ok", true}, {"messages", QJsonArray{prompt}}});
    QTRY_VERIFY(stop->isVisible() && stop->isEnabled());
    owner["id"] = "ses_next";
    owner["turnId"] = "msg_other";
    panel.openSession(owner);
    QVERIFY(!stop->isVisible() && !stop->isEnabled());
}

void DesktopSessionSyncHostTest::remotePanelSendsMoreBeforePriorReceiptAndStopsSeparately() {
    QTemporaryDir panelSpool;
    RemoteAgentPanel panel(nullptr, panelSpool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_queue")},
                             {QStringLiteral("device_slot"), QStringLiteral("mac")},
                             {QStringLiteral("login_session_id"), QStringLiteral("owner_login")},
                             {QStringLiteral("online"), true},
                             {QStringLiteral("busy"), true}};
    QList<QJsonObject> commands;
    setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject& payload, RemoteAgentPanel::Completion done) {
        commands.append(payload);
        done({});
    });
    panel.setHistoryHandler([&](const QJsonObject&, const QString&, int, RemoteAgentPanel::Completion done) {
        panel.receivePayload(remote, QStringLiteral("history_page"),
                             {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}});
        done({});
    });
    panel.openSession(remote);
    panel.show();
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentSendButton"));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentStopButton"));
    QVERIFY(editor && send && stop && !stop->isVisible() && !stop->isEnabled());
    for (const auto& text :
         {QStringLiteral("Same message"), QStringLiteral("Same message"), QStringLiteral("Third message")}) {
        editor->setPlainText(text);
        QVERIFY(send->isEnabled());
        QTest::mouseClick(send, Qt::LeftButton);
    }
    QCOMPARE(commands.size(), 3);
    QSet<QString> ids;
    for (const auto& command : commands) {
        QCOMPARE(command.value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
        QVERIFY(!command.contains(QStringLiteral("turnId")));
        ids.insert(command.value(QStringLiteral("requestId")).toString());
    }
    QCOMPARE(ids.size(), 3);
    QJsonObject stoppable = remote;
    stoppable.insert(QStringLiteral("turnId"), QStringLiteral("msg_known_task"));
    panel.updateSession(stoppable);
    QVERIFY(stop->isVisible() && stop->isEnabled());
    QTest::mouseClick(stop, Qt::LeftButton);
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("stop"));
    editor->setPlainText(QStringLiteral("A fresh draft"));
    panel.receivePayload(
        remote, QStringLiteral("event"),
        {{QStringLiteral("type"), QStringLiteral("command_result")},
         {QStringLiteral("request_id"), commands[1].value(QStringLiteral("requestId"))},
         {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), true},
                                                {QStringLiteral("user_message_id"), QStringLiteral("msg_second")}}}});
    QCOMPARE(editor->toPlainText(), QStringLiteral("A fresh draft"));
    QVERIFY(send->isEnabled());
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript && transcript->contains(QStringLiteral("msg_second")));
}

void DesktopSessionSyncHostTest::remotePromptQueuesWhileOwnerIsBusy() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto model = std::make_unique<HeldSteeringModel>();
    auto* held = model.get();
    AgentController controller(std::move(model), {});
    const auto release = qScopeGuard([&] { held->release.store(true); });
    const QString session = controller.createSession(workspace.path());
    DesktopSessionSyncHost host(controller);
    const QJsonObject first{{QStringLiteral("action"), QStringLiteral("prompt")},
                            {QStringLiteral("requestId"), QStringLiteral("input_first")},
                            {QStringLiteral("text"), QStringLiteral("First task")}};
    QVERIFY(host.applyCommand(session, first).value(QStringLiteral("ok")).toBool());
    QTRY_VERIFY_WITH_TIMEOUT(held->entered.load(), 3000);
    const QJsonObject second{{QStringLiteral("action"), QStringLiteral("prompt")},
                             {QStringLiteral("requestId"), QStringLiteral("input_second")},
                             {QStringLiteral("text"), QStringLiteral("Second input while busy")}};
    QElapsedTimer timer;
    timer.start();
    const QJsonObject accepted = host.applyCommand(session, second);
    QVERIFY2(accepted.value(QStringLiteral("ok")).toBool(),
             qPrintable(accepted.value(QStringLiteral("error")).toString()));
    QVERIFY(timer.elapsed() < 1000);
    const QString secondId = accepted.value(QStringLiteral("user_message_id")).toString();
    QVERIFY(!secondId.isEmpty());
    QCOMPARE(host.applyCommand(session, second).value(QStringLiteral("user_message_id")).toString(), secondId);
    QJsonObject third = second;
    third.insert(QStringLiteral("requestId"), QStringLiteral("input_third"));
    third.insert(QStringLiteral("text"), QStringLiteral("Third input while busy"));
    QVERIFY(host.applyCommand(session, third).value(QStringLiteral("ok")).toBool());
    QVERIFY(controller.agent().isBusy(session.toStdString()));
    held->release.store(true);
    controller.agent().waitIdle();
    int users = 0;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.role == MaiRole::User) ++users;
    QCOMPARE(users, 3);
    QCOMPARE(host.applyCommand(session, second).value(QStringLiteral("user_message_id")).toString(), secondId);
}

void DesktopSessionSyncHostTest::remoteSteeringBindsToTheOriginalOwnerTurn() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    auto model = std::make_unique<HeldSteeringModel>();
    auto* held = model.get();
    AgentController controller(std::move(model), {});
    const QString session = controller.createSession(workspace.path());
    DesktopSessionSyncHost host(controller);
    QVERIFY(host.applyCommand(session, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                        {QStringLiteral("text"), QStringLiteral("Prepare an image report")}})
                .value(QStringLiteral("ok"))
                .toBool());
    QTRY_VERIFY_WITH_TIMEOUT(held->entered.load(), 3000);
    const QJsonObject busyPage = host.historyPage(session, {}, 20);
    QVERIFY(busyPage.value(QStringLiteral("busy")).toBool());
    const QString turn = busyPage.value(QStringLiteral("turnId")).toString();
    QVERIFY(!turn.isEmpty());
    QCOMPARE(host.rootSessions().first().toObject().value(QStringLiteral("turnId")).toString(), turn);
    const QJsonObject supplement{{QStringLiteral("action"), QStringLiteral("steer")},
                                 {QStringLiteral("text"), QStringLiteral("Keep the original detail")},
                                 {QStringLiteral("turnId"), turn},
                                 {QStringLiteral("requestId"), QStringLiteral("fixture_supplement_request")}};
    const QJsonObject accepted = host.applyCommand(session, supplement);
    QVERIFY2(accepted.value(QStringLiteral("ok")).toBool(),
             qPrintable(accepted.value(QStringLiteral("error")).toString()));
    const QString user = accepted.value(QStringLiteral("user_message_id")).toString();
    QVERIFY(!user.isEmpty());
    QCOMPARE(host.applyCommand(session, supplement).value(QStringLiteral("user_message_id")).toString(), user);
    QCOMPARE(host.historyPage(session, {}, 20).value(QStringLiteral("turnId")).toString(), turn);
    QVERIFY(controller.agent().isBusy(session.toStdString()));
    QVERIFY(host.applyCommand(session,
                              {{QStringLiteral("action"), QStringLiteral("prompt")},
                               {QStringLiteral("text"), QStringLiteral("Queue without replacing the running task")}})
                .value(QStringLiteral("ok"))
                .toBool());
    QCOMPARE(host.historyPage(session, {}, 20).value(QStringLiteral("turnId")).toString(), turn);
    QJsonObject invalid = supplement;
    invalid.insert(QStringLiteral("requestId"), QStringLiteral("fixture_wrong_turn"));
    invalid.insert(QStringLiteral("turnId"), QStringLiteral("msg_other_turn"));
    QVERIFY(!host.applyCommand(session, invalid).value(QStringLiteral("ok")).toBool());
    held->release.store(true);
    controller.agent().waitIdle();
    QVERIFY(!host.historyPage(session, {}, 20).value(QStringLiteral("busy")).toBool());
    // A lost receipt can be retried after completion, but a new request must not
    // silently create another task on the now-idle owner.
    QCOMPARE(host.applyCommand(session, supplement).value(QStringLiteral("user_message_id")).toString(), user);
    QJsonObject idle = supplement;
    idle.insert(QStringLiteral("requestId"), QStringLiteral("fixture_new_idle_request"));
    QVERIFY(!host.applyCommand(session, idle).value(QStringLiteral("ok")).toBool());
    int matches = 0;
    for (const MaiMessage& message : controller.agent().listMessages(session.toStdString()))
        if (message.id == user.toStdString()) ++matches;
    QCOMPARE(matches, 1);
}

void DesktopSessionSyncHostTest::resolvedSessionFileStaysInsideItsOwnerWorkspace() {
    QTemporaryDir workspace;
    QTemporaryDir outside;
    QVERIFY(workspace.isValid());
    QVERIFY(outside.isValid());
    AgentController controller(AgentController::ModelConfig{}, {});
    const QString sessionId = controller.createSession(workspace.path());
    QVERIFY(!sessionId.isEmpty());
    DesktopSessionSyncHost host(controller);
    const QString folder = QDir(workspace.path()).filePath(QStringLiteral(".maichat/session-attachments"));
    QVERIFY(QDir().mkpath(folder));
    const QString path = QDir(folder).filePath(QStringLiteral("report.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("session attachment"), qint64(18));
    file.close();
    const QJsonObject valid{
        {QStringLiteral("action"), QStringLiteral("prompt")},
        {QStringLiteral("text"), QString()},
        {QStringLiteral("resolved_attachments"),
         QJsonArray{QJsonObject{{QStringLiteral("path"), path}, {QStringLiteral("kind"), QStringLiteral("file")}}}}};
    const QJsonObject accepted = host.applyCommand(sessionId, valid);
    QVERIFY2(accepted.value(QStringLiteral("ok")).toBool(),
             qPrintable(accepted.value(QStringLiteral("error")).toString()));
    const QJsonArray history = host.historyPage(sessionId, {}, 2).value(QStringLiteral("messages")).toArray();
    QVERIFY(!history.isEmpty());
    bool found = false;
    for (const QJsonValue& value : history) {
        for (const QJsonValue& part : value.toObject().value(QStringLiteral("parts")).toArray())
            found |= part.toObject()
                         .value(QStringLiteral("text"))
                         .toString()
                         .contains(QStringLiteral(".maichat/session-attachments/report.txt"));
    }
    QVERIFY(found);
    QFile foreign(QDir(outside.path()).filePath(QStringLiteral("private.txt")));
    QVERIFY(foreign.open(QIODevice::WriteOnly));
    foreign.write("private");
    foreign.close();
    QJsonObject invalid = valid;
    invalid.insert(QStringLiteral("resolved_attachments"),
                   QJsonArray{QJsonObject{{QStringLiteral("path"), foreign.fileName()},
                                          {QStringLiteral("kind"), QStringLiteral("file")}}});
    QCOMPARE(host.applyCommand(sessionId, invalid).value(QStringLiteral("error")).toString(),
             QStringLiteral("会话附件路径无效"));
}

void DesktopSessionSyncHostTest::omitsLocalMediaPathsFromRemoteHistory() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("照片"));
    QVERIFY(!sessionId.isEmpty());
    const std::vector<MaiModelImage> images{{"/private/workspace/secret-photo.png", "image/png"}};
    const auto sent = controller.agent().submit(MaiSendPrompt{sessionId.toStdString(), "Describe this", images});
    QVERIFY(sent);
    DesktopSessionSyncHost host(controller);
    const QJsonArray messages = host.historyPage(sessionId, {}, 20).value(QStringLiteral("messages")).toArray();
    bool sawImage = false;
    for (const QJsonValue& message : messages) {
        for (const QJsonValue& part : message.toObject().value(QStringLiteral("parts")).toArray()) {
            const QJsonObject image = part.toObject();
            if (image.value(QStringLiteral("kind")).toString() != QStringLiteral("image")) continue;
            sawImage = true;
            QCOMPARE(image.value(QStringLiteral("filename")).toString(), QStringLiteral("secret-photo.png"));
            QVERIFY(!image.contains(QStringLiteral("path")));
            QVERIFY(!image.value(QStringLiteral("remotePartId")).toString().isEmpty());
        }
    }
    QVERIFY(sawImage);
}

void DesktopSessionSyncHostTest::projectsOnlySafeCurlFailureSummaries_data() {
    QTest::addColumn<QString>("toolName");
    QTest::addColumn<int>("toolState");
    QTest::addColumn<QString>("storedError");
    QTest::addColumn<QString>("expectedSummary");

    // 远端只需要 curl 的退出码分类；日志里的请求头、签名地址和凭据不能成为正文。
    const QString privateLog = QStringLiteral(
        "Authorization: Bearer FAKE_BEARER_SECRET\n"
        "https://private.example.test/download?signature=FAKE_SIGNATURE&token=FAKE_URL_TOKEN\n"
        "password=FAKE_PASSWORD token=FAKE_TOKEN private response body");
    const auto curlError = [&privateLog](const QJsonValue& exitStatus) {
        return QString::fromUtf8(QJsonDocument(QJsonObject{
            {QStringLiteral("exit_status"), exitStatus},
            {QStringLiteral("log_tail"), privateLog},
            {QStringLiteral("log_truncated"), true}}).toJson(QJsonDocument::Compact));
    };
    const auto addCurl = [&curlError](const char* name, const QJsonValue& code, const QString& summary) {
        QTest::newRow(name) << QStringLiteral("curl") << int(MaiToolState::Error) << curlError(code) << summary;
    };
    addCurl("certificate", 60, QStringLiteral("curl 失败（错误码 60）：证书验证失败"));
    addCurl("ca-file", 77, QStringLiteral("curl 失败（错误码 77）：无法加载 CA 证书"));
    addCurl("dns", 6, QStringLiteral("curl 失败（错误码 6）：无法解析主机名"));
    addCurl("connection", 7, QStringLiteral("curl 失败（错误码 7）：无法连接服务器"));
    addCurl("timeout", 28, QStringLiteral("curl 失败（错误码 28）：请求超时"));
    addCurl("other-valid-code", 42, QStringLiteral("curl 执行失败（错误码 42）"));
    addCurl("string-code", QStringLiteral("60"), {});
    addCurl("boolean-code", true, {});
    addCurl("fractional-code", 60.5, {});
    addCurl("success-code", 0, {});
    addCurl("negative-code", -60, {});
    addCurl("out-of-range-code", 256, {});
    addCurl("huge-code", 1.0e30, {});
    addCurl("null-code", QJsonValue(QJsonValue::Null), {});
    QTest::newRow("missing-code") << QStringLiteral("curl") << int(MaiToolState::Error)
                                  << QString::fromUtf8(QJsonDocument(QJsonObject{
                                         {QStringLiteral("log_tail"), privateLog}}).toJson(QJsonDocument::Compact))
                                  << QString();
    QTest::newRow("non-object-error") << QStringLiteral("curl") << int(MaiToolState::Error)
                                      << QStringLiteral("[60]") << QString();
    QTest::newRow("unstructured-error") << QStringLiteral("curl") << int(MaiToolState::Error)
                                        << privateLog << QString();
    QTest::newRow("completed-curl") << QStringLiteral("curl") << int(MaiToolState::Completed)
                                    << curlError(60) << QString();
    QTest::newRow("canceled-curl") << QStringLiteral("curl") << int(MaiToolState::Canceled)
                                   << curlError(60) << QString();
    QTest::newRow("other-tool") << QStringLiteral("shell") << int(MaiToolState::Error)
                                << curlError(60) << QString();
}

void DesktopSessionSyncHostTest::projectsOnlySafeCurlFailureSummaries() {
    QFETCH(QString, toolName);
    QFETCH(int, toolState);
    QFETCH(QString, storedError);
    QFETCH(QString, expectedSummary);
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString database = workspace.filePath(QStringLiteral("curl-failure-summary.sqlite"));
    AgentController controller(AgentController::ModelConfig{}, database);
    const auto selected = maiCurrentSessionDatabasePath(database.toStdString());
    QVERIFY(selected);
    // The product deliberately uses a new-format index beside the configured
    // legacy path. Fixtures must write through the same selection as Controller.
    QVERIFY(selected.value() != database.toStdString());
    const QString session = controller.createSession(workspace.path(), QStringLiteral("Curl failure fixture"));
    QVERIFY(!session.isEmpty());
    MaiMessage message;
    message.id = MaiIdGenerator::newMessageId();
    message.role = MaiRole::Assistant;
    message.created = 1000;
    message.completed = 2000;
    MaiToolPart curl;
    curl.tool = toolName.toStdString();
    curl.state = static_cast<MaiToolState>(toolState);
    curl.input = "{\"Authorization\":\"Bearer FAKE_INPUT_SECRET\",\"password\":\"FAKE_INPUT_PASSWORD\"}";
    curl.output = "FAKE_OUTPUT_SECRET private response body";
    curl.error = storedError.toStdString();
    message.parts.push_back({MaiIdGenerator::newPartId(), curl, 1001});
    MaiToolPart ordinary = curl;
    ordinary.tool = "shell";
    ordinary.state = MaiToolState::Error;
    message.parts.push_back({MaiIdGenerator::newPartId(), ordinary, 1002});
    MaiToolPart question;
    question.tool = "question";
    question.state = MaiToolState::Error;
    question.input = R"({"question":"Use the bundled CA?"})";
    question.output = "Use the bundled CA";
    question.error = "Question fixture failed";
    message.parts.push_back({MaiIdGenerator::newPartId(), question, 1003});
    {
        // 直接写入私有持久化夹具，不启动模型、curl 或界面；两个正式历史入口读取同一条记录。
        auto store = makeMaiCurrentSessionStore(database.toStdString());
        QVERIFY(store);
        store.value()->putMessage(session.toStdString(), message);
        QVERIFY(!store.value()->lastWriteError().hasError());
    }
    MaiMessage fixtureMessage;
    QVERIFY(controller.agent().getMessage(session.toStdString(), message.id, fixtureMessage));
    DesktopSessionSyncHost host(controller);
    const QJsonArray page = host.historyPage(session, {}, 20).value(QStringLiteral("messages")).toArray();
    QCOMPARE(page.size(), 1);
    const QList<QJsonObject> serialized{
        page.first().toObject(), host.historyMessage(session, QString::fromStdString(message.id))};
    for (const QJsonObject& snapshot : serialized) {
        const QByteArray wire = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
        for (const char* secret : {"FAKE_", "Authorization", "Bearer", "signature=", "password=", "token=",
                                   "private.example.test", "private response body", "log_tail", "exit_status"})
            QVERIFY2(!wire.contains(secret), secret);
        const QJsonArray parts = snapshot.value(QStringLiteral("parts")).toArray();
        QCOMPARE(parts.size(), 3);
        const QJsonObject projected = parts.first().toObject();
        // Command aliases share one public type. Neither carries shell details here.
        QCOMPARE(projected.value(QStringLiteral("tool")).toString(),
                 toolName == "shell" ? QStringLiteral("commandExecution") : toolName);
        QCOMPARE(projected.value(QStringLiteral("state")).toString(),
                 QString::fromLatin1(maiToolStateToString(static_cast<MaiToolState>(toolState))));
        QVERIFY(!projected.contains(QStringLiteral("input")));
        QVERIFY(!projected.contains(QStringLiteral("output")));
        QCOMPARE(projected.value(QStringLiteral("error")).toString(), expectedSummary);
        QCOMPARE(projected.contains(QStringLiteral("error")), !expectedSummary.isEmpty());
        const QJsonObject filtered = parts.at(1).toObject();
        QVERIFY(!filtered.contains(QStringLiteral("input")));
        QVERIFY(!filtered.contains(QStringLiteral("output")));
        QVERIFY(!filtered.contains(QStringLiteral("error")));
        const QJsonObject retainedQuestion = parts.at(2).toObject();
        QCOMPARE(retainedQuestion.value(QStringLiteral("input")).toString(), QString::fromStdString(question.input));
        QCOMPARE(retainedQuestion.value(QStringLiteral("output")).toString(), QString::fromStdString(question.output));
        QCOMPARE(retainedQuestion.value(QStringLiteral("error")).toString(), QString::fromStdString(question.error));
    }
}

void DesktopSessionSyncHostTest::remoteToolDetailReadsPersistedFieldsWithoutExecuting() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const auto database = workspace.filePath(QStringLiteral("owned-tool-detail.sqlite"));
    AgentController controller(AgentController::ModelConfig{}, database);
    const auto session = controller.createSession(workspace.path(), QStringLiteral("Owned detail"));
    const auto other = controller.createSession(workspace.path(), QStringLiteral("Other owner"));
    MaiMessage message;
    message.id = MaiIdGenerator::newMessageId();
    message.role = MaiRole::Assistant;
    message.created = 1000;
    message.completed = 2000;
    MaiToolPart tool;
    tool.tool = "shell";
    tool.callId = "owned-detail-call";
    tool.state = MaiToolState::Completed;
    tool.input = R"({"command":"printf owned-only","working_directory":"owned"})";
    tool.output = std::string(4093, 'a') + "\xf0\x9f\x8c\x8d" + std::string(70000, 'b');
    tool.error = "Owned error detail";
    const auto part = MaiIdGenerator::newPartId();
    message.parts.push_back({part, tool, 1001});
    auto store = makeMaiCurrentSessionStore(database.toStdString());
    QVERIFY(store);
    store.value()->putMessage(session.toStdString(), message);
    QVERIFY(!store.value()->lastWriteError().hasError());
    DesktopSessionSyncHost host(controller);
    QJsonObject request{{QStringLiteral("action"), QStringLiteral("get_tool_detail")},
                        {QStringLiteral("requestId"), QStringLiteral("owned-detail-read")},
                        {QStringLiteral("messageId"), QString::fromStdString(message.id)},
                        {QStringLiteral("partId"), QString::fromStdString(part)},
                        {QStringLiteral("field"), QStringLiteral("output")},
                        {QStringLiteral("offset"), 0}, {QStringLiteral("limit"), 4096}};
    auto page = host.applyCommand(session, request);
    QVERIFY2(page.value(QStringLiteral("ok")).toBool(), qPrintable(page.value(QStringLiteral("error")).toString()));
    QCOMPARE(page.value(QStringLiteral("requestId")), request.value(QStringLiteral("requestId")));
    QCOMPARE(page.value(QStringLiteral("sessionId")).toString(), session);
    QCOMPARE(page.value(QStringLiteral("messageId")), request.value(QStringLiteral("messageId")));
    QCOMPARE(page.value(QStringLiteral("partId")), request.value(QStringLiteral("partId")));
    QCOMPARE(page.value(QStringLiteral("callId")).toString(), QString::fromStdString(tool.callId));
    QCOMPARE(page.value(QStringLiteral("sourceBytesRead")).toInt(), 4093);
    QCOMPARE(page.value(QStringLiteral("nextOffset")).toInt(), 4093);
    QCOMPARE(page.value(QStringLiteral("totalBytes")).toInt(), int(tool.output.size()));
    QVERIFY(page.value(QStringLiteral("hasMore")).toBool());
    QVERIFY(QJsonDocument(page).toJson(QJsonDocument::Compact).size() < 64 * 1024);
    const auto revision = page.value(QStringLiteral("detailRevision")).toString();
    QCOMPARE(revision.size(), 64);
    QByteArray complete = page.value(QStringLiteral("text")).toString().toUtf8();
    while (page.value(QStringLiteral("hasMore")).toBool()) {
        request.insert(QStringLiteral("offset"), page.value(QStringLiteral("nextOffset")));
        request.insert(QStringLiteral("detailRevision"), revision);
        page = host.applyCommand(session, request);
        QVERIFY(page.value(QStringLiteral("ok")).toBool());
        QVERIFY(page.value(QStringLiteral("sourceBytesRead")).toInt() > 0);
        QVERIFY(QJsonDocument(page).toJson(QJsonDocument::Compact).size() < 64 * 1024);
        QCOMPARE(page.value(QStringLiteral("detailRevision")).toString(), revision);
        complete += page.value(QStringLiteral("text")).toString().toUtf8();
    }
    QCOMPARE(complete.toStdString(), tool.output);
    QCOMPARE(host.applyCommand(other, request).value(QStringLiteral("errorCode")).toString(), QStringLiteral("not_found"));
    request.insert(QStringLiteral("offset"), 1);
    request.insert(QStringLiteral("detailRevision"), QString(64, QLatin1Char('0')));
    const auto stale = host.applyCommand(session, request);
    QCOMPARE(stale.value(QStringLiteral("errorCode")).toString(), QStringLiteral("busy"));
    QCOMPARE(stale.value(QStringLiteral("requestId")), request.value(QStringLiteral("requestId")));
    request.insert(QStringLiteral("offset"), 0);
    request.remove(QStringLiteral("detailRevision"));
    request.insert(QStringLiteral("field"), QStringLiteral("input"));
    QCOMPARE(host.applyCommand(session, request).value(QStringLiteral("text")).toString(), QString::fromStdString(tool.input));
    request.insert(QStringLiteral("field"), QStringLiteral("error"));
    QCOMPARE(host.applyCommand(session, request).value(QStringLiteral("text")).toString(), QString::fromStdString(tool.error));
    request.insert(QStringLiteral("field"), QStringLiteral("media_path"));
    QCOMPARE(host.applyCommand(session, request).value(QStringLiteral("errorCode")).toString(), QStringLiteral("invalid_input"));
    MaiMessage unchanged;
    QVERIFY(controller.agent().getMessage(session.toStdString(), message.id, unchanged));
    const auto& original = std::get<MaiToolPart>(unchanged.parts.front().body);
    QCOMPARE(original.input, tool.input);
    QCOMPARE(original.output, tool.output);
    QCOMPARE(original.error, tool.error);
    QVERIFY(!controller.agent().isBusy(session.toStdString()));
    QVERIFY(!QFileInfo::exists(workspace.filePath(QStringLiteral("owned-only"))));
}

void DesktopSessionSyncHostTest::remoteToolDetailMetadataTracksSameStateChanges() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const auto database = workspace.filePath(QStringLiteral("owned-detail-metadata.sqlite"));
    AgentController controller(AgentController::ModelConfig{}, database);
    const auto session = controller.createSession(workspace.path(), QStringLiteral("Owned detail"));
    auto store = makeMaiCurrentSessionStore(database.toStdString());
    QVERIFY(store);
    MaiMessage message;
    message.id = MaiIdGenerator::newMessageId();
    message.role = MaiRole::Assistant;
    message.created = 1000;
    MaiToolPart tool;
    tool.tool = "shell";
    tool.callId = "same-state-call";
    tool.state = MaiToolState::Completed;
    tool.output = "First owned result";
    message.parts.push_back({MaiIdGenerator::newPartId(), tool, 1001});
    store.value()->putMessage(session.toStdString(), message);
    DesktopSessionSyncHost host(controller);
    const auto partSnapshot = [&] {
        return host.historyMessage(session, QString::fromStdString(message.id))
            .value(QStringLiteral("parts")).toArray().first().toObject();
    };
    const auto first = partSnapshot();
    QVERIFY(first.value(QStringLiteral("detailsAvailable")).toBool());
    QCOMPARE(first.value(QStringLiteral("callId")).toString(), QString::fromStdString(tool.callId));
    const auto before = first.value(QStringLiteral("detailRevision")).toString();
    QCOMPARE(before.size(), 64);
    QVERIFY(!first.contains(QStringLiteral("input")));
    QVERIFY(!first.contains(QStringLiteral("output")));
    std::get<MaiToolPart>(message.parts.front().body).output = "Second owned result";
    store.value()->putMessage(session.toStdString(), message);
    const auto after = partSnapshot();
    QCOMPARE(after.value(QStringLiteral("id")), first.value(QStringLiteral("id")));
    QCOMPARE(after.value(QStringLiteral("state")), first.value(QStringLiteral("state")));
    QVERIFY(after.value(QStringLiteral("detailRevision")).toString() != before);
}

void DesktopSessionSyncHostTest::remoteToolDetailMetadataAndInvalidEchoStayWithinWireBudget() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const auto database = workspace.filePath(QStringLiteral("owned-detail-wire-budget.sqlite"));
    AgentController controller(AgentController::ModelConfig{}, database);
    const auto session = controller.createSession(workspace.path(), QStringLiteral("Owned detail budget"));
    auto store = makeMaiCurrentSessionStore(database.toStdString());
    QVERIFY(store);
    MaiMessage message;
    message.id = MaiIdGenerator::newMessageId();
    message.role = MaiRole::Assistant;
    MaiToolPart tool;
    tool.tool = "shell";
    tool.callId = std::string(50 * 1024, 'c');
    tool.state = MaiToolState::Completed;
    tool.input = "Owned input";
    const auto partId = MaiIdGenerator::newPartId();
    message.parts.push_back({partId, tool, 1001});
    store.value()->putMessage(session.toStdString(), message);
    DesktopSessionSyncHost host(controller);
    const auto snapshot = host.historyMessage(session, QString::fromStdString(message.id));
    const auto wire = QJsonDocument(snapshot).toJson(QJsonDocument::Compact);
    QVERIFY2(wire.size() < 48 * 1024, "Optional callId must not make an otherwise small tool message unpublishable.");
    const auto part = snapshot.value(QStringLiteral("parts")).toArray().first().toObject();
    QVERIFY(!part.contains(QStringLiteral("callId")));
    QCOMPARE(part.value(QStringLiteral("detailRevision")).toString().size(), 64);
    QVERIFY(part.value(QStringLiteral("detailsAvailable")).toBool());
    const QJsonObject request{{QStringLiteral("action"), QStringLiteral("get_tool_detail")},
                              {QStringLiteral("requestId"), QStringLiteral("owned-invalid-offset")},
                              {QStringLiteral("messageId"), QString::fromStdString(message.id)},
                              {QStringLiteral("partId"), QString::fromStdString(partId)},
                              {QStringLiteral("field"), QStringLiteral("input")},
                              {QStringLiteral("offset"), QString(65400, QLatin1Char('a'))},
                              {QStringLiteral("limit"), 4096}};
    const auto error = host.applyCommand(session, request);
    QCOMPARE(error.value(QStringLiteral("errorCode")).toString(), QStringLiteral("invalid_input"));
    QCOMPARE(error.value(QStringLiteral("offset")).toInt(), 0);
    QVERIFY(QJsonDocument(error).toJson(QJsonDocument::Compact).size() < 4096);
}

void DesktopSessionSyncHostTest::remotePanelDisplaysCurlFailureSummaryAndRefreshesIt() {
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    RemoteAgentPanel panel(nullptr, workspace.filePath(QStringLiteral("remote-outbox.json")));
    panel.resize(800, 500);
    const QJsonObject owner{{QStringLiteral("owner_device_id"), QStringLiteral("owned-curl-fixture")},
                             {QStringLiteral("session_id"), QStringLiteral("owned-curl-session")},
                             {QStringLiteral("online"), true}};
    panel.openSession(owner);
    QJsonObject tool{{QStringLiteral("id"), QStringLiteral("part_curl_failure")},
                      {QStringLiteral("kind"), QStringLiteral("tool")},
                      {QStringLiteral("tool"), QStringLiteral("curl")},
                      {QStringLiteral("state"), QStringLiteral("error")}};
    const auto snapshot = [&tool] {
        return QJsonObject{{QStringLiteral("id"), QStringLiteral("msg_curl_failure")},
                            {QStringLiteral("role"), QStringLiteral("assistant")},
                            {QStringLiteral("parts"), QJsonArray{tool}}};
    };
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("messages"), QJsonArray{snapshot()}}});
    panel.show();
    const auto groups = panel.findChildren<RemoteIMToolCardWidget*>();
    QCOMPARE(groups.size(), 1);
    groups.first()->disclosureButton()->click();
    // The shared card separates the per-call disclosure from the field text.
    auto* member = groups.first()->findChild<QAbstractButton*>("remoteAgentToolDisclosure");
    QVERIFY(member && member->isVisibleTo(groups.first()));
    QVERIFY(member->text().contains(QStringLiteral("curl · 失败")));
    member->click();
    QLabel* detail = nullptr;
    for (auto* label : groups.first()->findChildren<QLabel*>("remoteAgentToolFieldText"))
        if (label->property("detailField").toString() == "error") detail = label;
    QVERIFY(detail);
    // 同一 tool id/state 迟到的安全摘要也必须刷新，不能被旧三字段 fingerprint 吞掉。
    for (const QString& summary : {QStringLiteral("curl 失败（错误码 60）：证书验证失败"),
                                   QStringLiteral("curl 失败（错误码 77）：无法加载 CA 证书")}) {
        tool.insert(QStringLiteral("error"), summary);
        panel.receivePayload(owner, QStringLiteral("event"),
                             {{QStringLiteral("ok"), true},
                              {QStringLiteral("messages"), QJsonArray{snapshot()}}});
        QCOMPARE(panel.findChildren<RemoteIMToolCardWidget*>(), groups);
        QVERIFY(detail->isVisibleTo(groups.first()));
        QCOMPARE(detail->textFormat(), Qt::PlainText);
        QVERIFY(detail->text().contains(summary));
    }
    const QString capture = qEnvironmentVariable("MAICHAT_CAPTURE_CURL_FAILURE");
    if (!capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(panel.grab().save(capture));
    }
}

void DesktopSessionSyncHostTest::coordinatorKeepsInputOrderDuringAttachmentPreparation_data() {
    QTest::addColumn<bool>("stop");
    QTest::addColumn<bool>("replaceLogin");
    QTest::newRow("failed-import-then-text") << false << false;
    QTest::newRow("stop-bypasses-import-and-preserves-sender-content") << true << false;
    QTest::newRow("replacement-login-does-not-consume-old-inputs") << false << true;
}

void DesktopSessionSyncHostTest::coordinatorKeepsInputOrderDuringAttachmentPreparation() {
    QFETCH(bool, stop);
    QFETCH(bool, replaceLogin);
    QTemporaryDir workspace;
    auto model = std::make_unique<HeldSteeringModel>();
    auto* held = model.get();
    AgentController controller(std::move(model), {});
    const auto release = qScopeGuard([&] { held->release.store(true); });
    const QString session = controller.createSession(workspace.path(), QStringLiteral("Import input order"));
    QVERIFY(controller.agent().submit(MaiSendPrompt{session.toStdString(), "Original held task"}));
    QTRY_VERIFY_WITH_TIMEOUT(held->entered.load(), 3000);
    const QString turn = QString::fromStdString(controller.agent().activeTurnId(session.toStdString()));
    const auto hasSecond = [&] {
        for (const auto& message : controller.agent().listMessages(session.toStdString()))
            if (message.role == MaiRole::User)
                for (const auto& part : message.parts)
                    if (const auto* text = std::get_if<MaiTextPart>(&part.body))
                        if (text->text == "Second queued input") return true;
        return false;
    };
    QList<int> acknowledged;
    QString ownerLogin = QStringLiteral("owner_login");
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == QStringLiteral("session-sync/ack"))
                for (const auto& id : body.value(QStringLiteral("ids")).toArray()) acknowledged.append(id.toInt());
            done(path == QStringLiteral("session-sync/presence")
                     ? QJsonObject{{QStringLiteral("login_session_id"), ownerLogin}}
                     : QJsonObject{},
                 {});
        },
        [&] { return &controller; }, nullptr, QStringLiteral("input-order"), QStringLiteral("Mac"));
    const auto envelope = [&](int id, const QJsonObject& payload) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("kind"), QStringLiteral("command")},
                           {QStringLiteral("session_id"), session},
                           {QStringLiteral("from_slot"), QStringLiteral("ios")},
                           {QStringLiteral("from_login_session_id"), QStringLiteral("sender_login")},
                           {QStringLiteral("client_message_id"), QStringLiteral("command_%1").arg(id)},
                           {QStringLiteral("payload"), payload}};
    };
    bool injected = false, textOvertookImport = false;
    coordinator.setAttachmentAccessProvider([&] {
        if (!injected) {
            injected = true;
            // Reentrant delivery precisely holds the first input before import.
            // No fake timing, provider request, or test-only production hook.
            coordinator.acceptInbox(
                QJsonArray{envelope(2, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                        {QStringLiteral("text"), QStringLiteral("Second queued input")}})});
            textOvertookImport = hasSecond();
            if (replaceLogin) {
                ownerLogin = QStringLiteral("replacement_login");
                coordinator.connectionLost();
                coordinator.connectionReady();
            }
            if (stop)
                coordinator.acceptInbox(QJsonArray{envelope(
                    3, {{QStringLiteral("action"), QStringLiteral("stop")}, {QStringLiteral("turnId"), turn}})});
        }
        DesktopVideoCircleAccess access;
        access.accountId =
            QStringLiteral("fixture-account");  // Invalid credentials fail locally without a network call.
        return access;
    });
    coordinator.start();
    coordinator.connectionReady();
    coordinator.acceptInbox(
        QJsonArray{envelope(1, {{QStringLiteral("action"), QStringLiteral("prompt")},
                                {QStringLiteral("text"), QStringLiteral("First input with attachment")},
                                {QStringLiteral("attachments"),
                                 QJsonArray{QJsonObject{{QStringLiteral("attachment_id"),
                                                         QStringLiteral("123e4567-e89b-42d3-a456-426614174000")}}}}})});
    QVERIFY(injected);
    QVERIFY2(!textOvertookImport, "The later text reached Core before the prior attachment was prepared");
    if (stop) {
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(session.toStdString()), 3000);
        QTest::qWait(100);
        QVERIFY(!hasSecond());
        QVERIFY(acknowledged.contains(3));
    } else if (replaceLogin) {
        QTRY_VERIFY(acknowledged.contains(1) && acknowledged.contains(2));
        QVERIFY(!hasSecond());
    } else {
        QTRY_VERIFY_WITH_TIMEOUT(hasSecond(), 5000);
        QTRY_VERIFY(acknowledged.contains(1) && acknowledged.contains(2));
        QVERIFY(acknowledged.indexOf(1) < acknowledged.indexOf(2));
    }
}

void DesktopSessionSyncHostTest::coordinatorDropsPreparedInputWhenOwnerIsDestroyed() {
    QTemporaryDir workspace;
    auto owner = std::make_unique<AgentController>(AgentController::ModelConfig{}, QString{});
    const QString session = owner->createSession(workspace.path(), QStringLiteral("Replacement owner guard"));
    int replies = 0;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject&,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == QStringLiteral("session-sync/send")) ++replies;
            done(path == QStringLiteral("session-sync/presence")
                     ? QJsonObject{{QStringLiteral("login_session_id"), QStringLiteral("old_owner")}}
                     : QJsonObject{},
                 {});
        },
        [&] { return owner.get(); });
    coordinator.setAttachmentAccessProvider([&] {
        owner.reset();  // QPointer has already become null before the provider returns.
        DesktopVideoCircleAccess access;
        access.accountId = QStringLiteral("replacement_account");
        return access;
    });
    coordinator.start();
    coordinator.connectionReady();
    const QJsonObject attachment{
        {QStringLiteral("attachment_id"), QStringLiteral("123e4567-e89b-42d3-a456-426614174000")}};
    const QJsonObject input{{QStringLiteral("action"), QStringLiteral("prompt")},
                            {QStringLiteral("text"), QStringLiteral("Old owner input")},
                            {QStringLiteral("attachments"), QJsonArray{attachment}}};
    const QJsonObject envelope{{QStringLiteral("id"), 1},
                               {QStringLiteral("kind"), QStringLiteral("command")},
                               {QStringLiteral("session_id"), session},
                               {QStringLiteral("from_slot"), QStringLiteral("ios")},
                               {QStringLiteral("from_login_session_id"), QStringLiteral("sender")},
                               {QStringLiteral("client_message_id"), QStringLiteral("old-command")},
                               {QStringLiteral("payload"), input}};
    coordinator.acceptInbox(QJsonArray{envelope});
    QVERIFY(!owner);
    coordinator.connectionReady();  // Cannot reuse a host whose referenced controller was destroyed.
    QCOMPARE(replies, 0);
}

void DesktopSessionSyncHostTest::maiimDraftCannotTargetReplacementRoom() {
    QTemporaryDir spool;
    const auto path = spool.filePath("outbox.json");
    QJsonObject owner{{"device_slot","mac"},{"login_session_id","login"},{"id","room"},
                      {"session_epoch","first"},{"online",true}};
    QString request;
    int sends = 0;
    const auto capture = [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion done) {
        ++sends;
        request = action["requestId"].toString();
        done({});
    };
    {
        RemoteAgentPanel panel(nullptr,path);
        setBusinessCommandHandler(panel,capture);
        panel.openSession(owner);
        auto* editor = panel.findChild<QTextEdit*>("remoteAgentComposer");
        editor->setPlainText("first incarnation only");
        QTest::keyClick(editor, Qt::Key_Return);
        QCOMPARE(sends,1);
        QVERIFY(!request.isEmpty());
    }
    owner.insert("session_epoch","replacement");
    RemoteAgentPanel restored(nullptr,path);
    setBusinessCommandHandler(restored,capture);
    restored.openSession(owner);
    auto* recover = restored.findChild<QPushButton*>("remoteAgentRecoverDraftButton");
    QVERIFY(recover);
    recover->click();
    QCOMPARE(sends,1);
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto saved = file.readAll();
    QVERIFY(saved.contains(request.toUtf8()));
    QVERIFY(saved.contains("\"held\""));
}

void DesktopSessionSyncHostTest::maiimControlsStayBoundToTheOwnerAndTarget() {
    QTemporaryDir workspace;
    auto model = std::make_unique<HeldSteeringModel>();
    auto* held = model.get();
    AgentController controller(std::move(model), {});
    const auto release = qScopeGuard([&] { held->release.store(true); });
    const QString room = controller.createSession(workspace.path(), "Control owner");
    QVERIFY(controller.agent().submit(MaiSendPrompt{room.toStdString(), "Original held task"}));
    QTRY_VERIFY_WITH_TIMEOUT(held->entered.load(), 3000);
    const QString turn = QString::fromStdString(controller.agent().activeTurnId(room.toStdString()));
    QVERIFY(!turn.isEmpty());
    const QString request = "00000000-0000-4000-8000-000000000001";
    const QJsonObject remote{{"device_slot","ios_phone"},{"login_session_id","phone"},{"session_epoch","epoch"},
                             {"id","remote"},{"online",true},{"maiim_controls",1}};
    QJsonArray commits, controls;
    int results = 0;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/presence") {
                QCOMPARE(body["maiim_controls"].toInt(),1);
                done({{"login_session_id","local"},{"maiim_version",1}}, {});
            } else if (path == "session-sync/session.control") {
                controls.append(body);
                done({{"state","accepted"},{"request_id",request}}, {});
            } else if (path == "session-sync/session.commit") {
                commits.append(body["result"]);
                done({}, {});
            } else if (path == "session-sync/send") {
                QFAIL("legacy command or chunked result used");
            } else done({}, {});
        }, [&] { return &controller; }, nullptr, "test-install", "Mac");
    sync.setPayloadHandler([&](const QJsonObject&, const QString&, const QJsonObject& value) {
        QCOMPARE(value["request_id"].toString(),request);
        ++results;
    });
    sync.start();
    sync.connectionReady();
    sync.acceptCatalog({remote});
    const QJsonObject decision{{"action","permission"},{"id","approval"},{"decision","approved"},{"requestId",request}};
    sync.sendRemoteCommand(remote,decision,[](auto, auto error){ QVERIFY(error.isEmpty()); });
    QCOMPARE(controls.size(),1);
    QCOMPARE(controls.first().toObject()["target_id"].toString(),QString("approval"));
    QCOMPARE(results,0);
    const auto receipt = [&](const QString& target) {
        const QJsonObject result{{"action","permission"},{"target_id",target},{"ok",true}};
        const QJsonObject payload{{"state","applied"},{"session_epoch","epoch"},{"request_id",request},{"result",result}};
        sync.acceptInbox({QJsonObject{{"id",11},{"kind","session.receipt"},{"from_slot","ios_phone"},
            {"from_login_session_id","phone"},{"session_id","remote"},{"payload",payload}}});
    };
    receipt("wrong");
    QCOMPARE(results,0);
    receipt("approval");
    receipt("approval");
    QCOMPARE(results,1);
    // A late stop must fail without interrupting the current model turn.
    const auto stop = [&](int id, const QString& target) {
        sync.acceptInbox({QJsonObject{{"id",id},{"kind","session.control"},{"session_id",room},
            {"session_epoch","ownerEpoch"},{"from_slot","ios_phone"},{"from_login_session_id","phone"},
            {"to_login_session_id","local"},{"client_message_id",QString::number(id)},
            {"payload",QJsonObject{{"action","stop"},{"request_id",QString::number(id)},{"turnId",target}}}}});
    };
    stop(1,"stale");
    QCOMPARE(commits.size(),1);
    QVERIFY(!commits.first().toObject()["ok"].toBool());
    QCOMPARE(QString::fromStdString(controller.agent().activeTurnId(room.toStdString())),turn);
    stop(2,turn);
    QCOMPARE(commits.size(),2);
    QVERIFY(commits.last().toObject()["ok"].toBool());
    QCOMPARE(commits.last().toObject()["target_id"].toString(),turn);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(room.toStdString()), 3000);
}

void DesktopSessionSyncHostTest::maiimDeviceAndRoomActionsUseTypedResults() {
    QTemporaryDir workspace;
    AgentController controller(AgentController::ModelConfig{}, {});
    const QString room = controller.createSession(workspace.path(),"owner");
    const QJsonObject device{{"device_slot","ios_phone"},{"device_id","phone"},{"login_session_id","login"},
                              {"online",true},{"invoke_epoch","deviceEpoch"}};
    QJsonObject remote = device;
    remote.insert("id","room");
    remote.insert("invoke_epoch","roomEpoch");
    QJsonArray sent, resolved;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path,const QByteArray&,const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path=="session-sync/presence") {
                QCOMPARE(body["maiim_actions"].toInt(),1);
                done({{"maiim_version",1},{"maiim_actions",1},{"login_session_id","local"}},{});
                return;
            }
            if (path=="session-sync/session.invoke") sent.append(body);
            if (path=="session-sync/session.resolve") resolved.append(body);
            QVERIFY(path!="session-sync/send");
            done({},{});
        },[&]{return &controller;},nullptr,"desktop","test");
    sync.start();
    sync.connectionReady();
    sync.acceptDevices({device});
    sync.acceptCatalog({remote});
    const QJsonObject create{{"action","session_create"}};
    int created = 0;
    sync.sendRemoteLifecycle(device,create,[&](const auto& value,const auto& error) {
        QVERIFY(error.isEmpty());
        QCOMPARE(value["session_id"].toString(),QString("new"));
        ++created;
    });
    sync.sendRemoteLifecycle(device,create,[](const auto&,const auto& error) { QVERIFY(!error.isEmpty()); });
    QCOMPARE(sent.size(),1);
    QCOMPARE(sent.first().toObject()["invoke_epoch"].toString(),QString("deviceEpoch"));
    const auto id=sent.first().toObject()["request_id"];
    sync.connectionLost();
    sync.connectionReady();
    sync.acceptDevices({device});
    sync.acceptCatalog({remote});
    sync.acceptInbox({QJsonObject{{"id",0},{"kind","event"},{"session_id","session_lifecycle"},
        {"from_slot","ios_phone"},{"from_login_session_id","login"},{"invoke_epoch","deviceEpoch"},
        {"payload",QJsonObject{{"command_id",id},{"type","command_result"},
                               {"result",QJsonObject{{"ok",true},{"session_id","new"}}}}}}});
    QCOMPARE(created,1);
    sync.sendRemoteLifecycle(device,{{"action","session_set_workspace"},{"target_session_id","room"},
        {"workspace_path","/tmp"}},[](const auto&,const auto&){});
    QCOMPARE(sent.last().toObject()["invoke_epoch"].toString(),QString("roomEpoch"));
    for (const auto name : {"rename","get_session","set_model","get_tool_detail","session_task_list","steer"}) {
        sync.sendRemoteCommand(remote,{{"action",name}},[](const auto&,const auto& error){ QVERIFY(error.isEmpty()); });
        const auto packet = sent.last().toObject();
        QCOMPARE(packet["invoke_epoch"].toString(),QString("roomEpoch"));
        QCOMPARE(packet["operation"].toObject()["action"].toString(),QString(name));
    }
    // Use the real desktop host with a disposable local session.
    const QJsonObject rename{{"action","rename"},{"title","renamed"}};
    sync.acceptInbox({QJsonObject{{"id",101},{"kind","command"},{"session_id",room},{"from_slot","ios_phone"},
        {"from_login_session_id","login"},{"client_message_id","renameId"},{"to_login_session_id","local"},
        {"invoke_epoch","ownerEpoch"},{"payload",rename}}});
    QCOMPARE(resolved.size(),1);
    QCOMPARE(resolved.first().toObject()["request_id"].toString(),QString("renameId"));
    QVERIFY(resolved.first().toObject()["result"].toObject()["ok"].toBool());
    MaiSession updated;
    QVERIFY(controller.agent().getSession(room.toStdString(),updated));
    QCOMPARE(QString::fromStdString(updated.title),QString("renamed"));
}

void DesktopSessionSyncHostTest::maiimSessionInputAndReceiptRecovery() {
    AgentController controller(AgentController::ModelConfig{}, {});
    const auto room = controller.createSession({}, QStringLiteral("MaiIM"));
    QVERIFY(!room.isEmpty());
    const QString request = "00000000-0000-4000-8000-000000000001";
    const QJsonArray parts{QJsonObject{{"attachment_id","01234567-1234-1234-1234-123456789001"}},
                           QJsonObject{{"attachment_id","01234567-1234-1234-1234-123456789002"}}};
    const QJsonObject remote{{"device_slot","ios_phone"},{"login_session_id","sender"},{"session_epoch","epoch"},
                             {"id","remote"},{"online",true},{"maiim_parts",1}};
    const QJsonObject receipt{{"request_id",request},{"state","received"},
                              {"result",QJsonObject{{"ok",true},{"user_message_id","msg_1"}}}};
    int sends = 0, commits = 0, queries = 0, results = 0, acks = 0;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            QJsonObject response;
            if (path == "session-sync/presence") {
                QCOMPARE(body["maiim_version"].toInt(),1);
                response = {{"online",true},{"login_session_id","local"},{"maiim_version",1}};
            } else if (path == "session-sync/session.submit") {
                ++sends;
                // Sender metadata and attachment references stay outside prompt text.
                QCOMPARE(body["text"].toString(), sends==2 ? QString() : QStringLiteral("test"));
                if (sends==2) {
                    QCOMPARE(body["attachments"].toArray(),parts);
                    QCOMPARE(body["quoteMessageId"].toString(),QString("msg_first"));
                    QCOMPARE(body.size(),8);
                    done({}, {});
                    return;
                }
                QCOMPARE(body["request_id"].toString(),request);
                QCOMPARE(body["session_epoch"].toString(),QString("epoch"));
                QVERIFY(!body.contains("payload"));
                response = {{"state","accepted"},{"request_id",request}};
            } else if (path == "session-sync/session.commit") {
                QCOMPARE(body["input_id"].toInt(),7);
                QCOMPARE(body["session_epoch"].toString(),QString("local_epoch"));
                QCOMPARE(body["request_id"].toString(),request);
                QVERIFY(!body["result"].toObject().contains("error"));
                QVERIFY(body["result"].toObject()["ok"].toBool());
                QVERIFY(!body["result"].toObject()["user_message_id"].toString().isEmpty());
                if (++commits == 1) { done({}, "disconnect"); return; }
                response = {{"duplicate",true}};
            } else if (path == "session-sync/session.query") {
                ++queries;
                QCOMPARE(body["request_ids"].toArray(),QJsonArray{request});
                response = {{"receipts",QJsonArray{receipt}}};
            } else if (path == "session-sync/ack") ++acks;
            else if (path == "session-sync/send") QFAIL("unexpected legacy send");
            done(response, {});
        }, [&] { return &controller; }, nullptr, "local", "Mac");
    sync.setPayloadHandler([&](const QJsonObject&, const QString&, const QJsonObject& value) {
        QCOMPARE(value["request_id"].toString(),request);
        ++results;
    });
    sync.start();
    sync.connectionReady();
    sync.acceptCatalog({remote});
    sync.sendRemoteCommand(remote, {{"action","prompt"},{"requestId",request},{"text","test"}},
                           [](const auto&, const auto& error) { QVERIFY(error.isEmpty()); });
    QCOMPARE(sends,1);
    QCOMPARE(results,0);
    sync.acceptInbox({QJsonObject{{"kind","session.input"},{"id",7},{"session_id",room},
        {"from_slot","ios_phone"},{"from_login_session_id","sender"},{"session_epoch","local_epoch"},
        {"client_message_id","relay"},{"payload",QJsonObject{{"text","test"},{"request_id",request}}}}});
    QTRY_COMPARE(commits,1);
    QCOMPARE(acks,0);
    sync.connectionLost();
    sync.connectionReady();
    QCOMPARE(queries,1);
    QCOMPARE(results,1);
    QCOMPARE(commits,2);
    QCOMPARE(sends,1);
    sync.acceptCatalog({remote});
    sync.sendRemoteCommand(remote, {{"action","prompt"},{"requestId","00000000-0000-4000-8000-000000000002"},
        {"text",""},{"attachments",parts},{"quoteMessageId","msg_first"}},
        [](const auto&,const auto& error) { QVERIFY(error.isEmpty()); });
    QCOMPARE(sends,2);
}

void DesktopSessionSyncHostTest::coordinatorRoutesPhoneCommandToTheExistingDesktopSession() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("桌面任务"));
    QVERIFY(!sessionId.isEmpty());
    int acknowledgements = 0;
    int presenceUpdates = 0;
    QList<QJsonObject> sent;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            QJsonObject response;
            if (path == QStringLiteral("session-sync/presence")) {
                ++presenceUpdates;
                QCOMPARE(body.value(QStringLiteral("sessions")).toArray().size(), 1);
                response = {{QStringLiteral("online"), true}};
            } else if (path == QStringLiteral("session-sync/send")) {
                sent.append(body);
                response = {{QStringLiteral("id"), sent.size()}};
            } else if (path == QStringLiteral("session-sync/ack")) {
                ++acknowledgements;
                response = {{QStringLiteral("acknowledged"), true}};
            }
            QTimer::singleShot(0, &controller,
                               [completion = std::move(completion), response] { completion(response, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("desktop-test-install-id"), QStringLiteral("Test Mac"));
    coordinator.start();
    coordinator.connectionReady();
    coordinator.acceptInbox(QJsonArray{QJsonObject{
        {QStringLiteral("id"), 1},
        {QStringLiteral("kind"), QStringLiteral("command")},
        {QStringLiteral("session_id"), sessionId},
        {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
        {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
        {QStringLiteral("client_message_id"), QStringLiteral("command-1")},
        {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("prompt")},
                                                {QStringLiteral("text"), QStringLiteral("检查编译错误")}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(presenceUpdates > 0 && acknowledgements >= 1 && sent.size() >= 1, 5000);
    bool sawResult = false;
    for (const QJsonObject& message : sent) {
        const QString kind = message.value(QStringLiteral("kind")).toString();
        const QJsonObject chunk = message.value(QStringLiteral("payload")).toObject();
        const QJsonDocument document = QJsonDocument::fromJson(
            QByteArray::fromBase64(chunk.value(QStringLiteral("data_base64")).toString().toLatin1()));
        if (kind == QStringLiteral("event") &&
            document.object().value(QStringLiteral("type")).toString() == QStringLiteral("command_result"))
            sawResult = true;
    }
    QVERIFY(sawResult);
}

void DesktopSessionSyncHostTest::coordinatorPublishesLocalMessagesToSharedRoom() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("共享任务"));
    QVERIFY(!sessionId.isEmpty());
    QList<QJsonObject> published;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/publish")) published.append(body);
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("test-install"), QStringLiteral("Mac"));
    coordinator.start();
    coordinator.connectionReady();
    coordinator.acceptInbox(QJsonArray{
        QJsonObject{{QStringLiteral("id"), 1},
                    {QStringLiteral("kind"), QStringLiteral("command")},
                    {QStringLiteral("session_id"), sessionId},
                    {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
                    {QStringLiteral("from_login_session_id"), QStringLiteral("ios-login")},
                    {QStringLiteral("client_message_id"), QStringLiteral("test-command")},
                    {QStringLiteral("payload"), QJsonObject{{QStringLiteral("action"), QStringLiteral("prompt")},
                                                            {QStringLiteral("text"), QStringLiteral("你好")}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(published.size() >= 2, 5000);
    bool sawUser = false;
    bool sawAssistant = false;
    for (const QJsonObject& item : published) {
        QCOMPARE(item.value(QStringLiteral("session_id")).toString(), sessionId);
        const QJsonArray messages = item.value(QStringLiteral("messages")).toArray();
        if (messages.isEmpty()) continue;
        const QString role = messages.first().toObject().value(QStringLiteral("role")).toString();
        sawUser |= role == QStringLiteral("user");
        sawAssistant |= role == QStringLiteral("assistant");
    }
    QVERIFY(sawUser && sawAssistant);
}

void DesktopSessionSyncHostTest::coordinatorSendsOnlyLiveChangesAfterRegistration() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("长会话"));
    QVERIFY(!sessionId.isEmpty());
    for (int index = 0; index < 11; ++index) {
        QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(sessionId.toStdString()), 3000);
        const auto result =
            controller.agent().submit(MaiSendPrompt{sessionId.toStdString(), "prompt " + std::to_string(index)});
        QVERIFY(result);
    }
    QTRY_VERIFY_WITH_TIMEOUT(!controller.agent().isBusy(sessionId.toStdString()), 3000);
    const auto history = controller.agent().listMessagesPage(sessionId.toStdString(), "", 100);
    QVERIFY(history.size() > 20);
    // Each queued controller event posts a second, ordered worker read.
    // Drain both queues before measuring post-registration publications.
    QCoreApplication::processEvents();
    auto drained = std::make_shared<std::atomic_bool>(false);
    controller.readOnWorker(&controller, [](MaiAgent&) {}, [drained] { drained->store(true); });
    QTRY_VERIFY_WITH_TIMEOUT(drained->load(), 5000);
    QSet<QString> published;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/publish"))
                for (const QJsonValue& value : body.value(QStringLiteral("messages")).toArray())
                    published.insert(value.toObject().value(QStringLiteral("id")).toString());
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("test-install"), QStringLiteral("Mac"));
    coordinator.start();
    coordinator.connectionReady();
    QTest::qWait(2300); // Past the former initial backfill timer.
    QVERIFY(published.isEmpty());
    const QString changed = QString::fromStdString(history.front().id);
    controller.storedMessageUpdated(sessionId, changed);
    QTRY_COMPARE_WITH_TIMEOUT(published.size(), 1, 5000);
    QVERIFY(published.contains(changed));
}

void DesktopSessionSyncHostTest::coordinatorDeletesRoomWhenLocalSessionIsRemoved() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString sessionId = controller.createSession({}, QStringLiteral("待删除"));
    QVERIFY(!sessionId.isEmpty());
    QString removedRoom;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/room-delete"))
                removedRoom = body.value(QStringLiteral("session_id")).toString();
            QTimer::singleShot(0, &controller, [completion = std::move(completion)] { completion({}, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("test-install"), QStringLiteral("Mac"));
    coordinator.start();
    coordinator.connectionReady();
    QCoreApplication::processEvents();
    QVERIFY(controller.agent().submit(MaiDeleteSession{sessionId.toStdString()}));
    QTRY_COMPARE_WITH_TIMEOUT(removedRoom, sessionId, 5000);
}

void DesktopSessionSyncHostTest::coordinatorReadsRemoteHistoryWithVerifiedChunks() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    QVERIFY(!controller.createSession({}, QStringLiteral("本地任务")).isEmpty());
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_phone")},
                             {QStringLiteral("title"), QStringLiteral("手机任务")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_name"), QStringLiteral("iPhone")},
                             {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    QJsonArray catalog;
    QJsonObject received;
    QJsonObject sentCommand;
    QJsonObject historyRequest;
    int historyCalls = 0;
    int acknowledgements = 0;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            QJsonObject response;
            if (path == QStringLiteral("session-sync/send")) {
                sentCommand = body;
                response = {{QStringLiteral("id"), 1}};
            } else if (path == QStringLiteral("session-sync/history")) {
                ++historyCalls;
                historyRequest = body;
                response = {{QStringLiteral("ok"), true},
                            {QStringLiteral("messages"),
                             QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("msg_remote")}}}}};
            } else if (path == QStringLiteral("session-sync/ack")) {
                ++acknowledgements;
                response = {{QStringLiteral("acknowledged"), true}};
            }
            QTimer::singleShot(0, &controller,
                               [completion = std::move(completion), response] { completion(response, {}); });
        },
        [&] { return &controller; }, nullptr, QStringLiteral("mac-install"), QStringLiteral("Mac"));
    coordinator.setCatalogHandler([&](const QJsonArray& value) { catalog = value; });
    coordinator.setPayloadHandler([&](const QJsonObject&, const QString& kind, const QJsonObject& payload) {
        if (kind == QStringLiteral("history_page")) received = payload;
    });
    coordinator.start();
    coordinator.acceptCatalog(QJsonArray{remote});
    QCOMPARE(catalog.size(), 1);
    QString error;
    coordinator.requestRemoteHistory(catalog.first().toObject(), {}, 10,
                                     [&](const QJsonObject&, const QString& value) { error = value; });
    QTRY_VERIFY_WITH_TIMEOUT(received.value(QStringLiteral("ok")).toBool(), 5000);
    QVERIFY(error.isEmpty());
    QCOMPARE(historyRequest.value(QStringLiteral("owner_slot")).toString(), QStringLiteral("ios_phone"));
    QCOMPARE(
        received.value(QStringLiteral("messages")).toArray().first().toObject().value(QStringLiteral("id")).toString(),
        QStringLiteral("msg_remote"));
    QJsonObject offline = remote;
    offline.insert(QStringLiteral("online"), false);
    coordinator.acceptCatalog(QJsonArray{offline});
    coordinator.requestRemoteHistory(offline, {}, 10, [&](const QJsonObject&, const QString& value) { error = value; });
    QTRY_VERIFY_WITH_TIMEOUT(historyCalls == 2 && error.isEmpty(), 5000);
    coordinator.acceptCatalog(QJsonArray{remote});
    const QJsonObject update{
        {QStringLiteral("ok"), true},
        {QStringLiteral("messages"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("msg_pushed")}}}}};
    const QByteArray bytes = QJsonDocument(update).toJson(QJsonDocument::Compact);
    const QString digest = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
    coordinator.acceptInbox(
        QJsonArray{QJsonObject{{QStringLiteral("id"), 2},
                               {QStringLiteral("kind"), QStringLiteral("event")},
                               {QStringLiteral("session_id"), QStringLiteral("ses_phone")},
                               {QStringLiteral("from_slot"), QStringLiteral("ios_phone")},
                               {QStringLiteral("from_login_session_id"), QStringLiteral("phone-login")},
                               {QStringLiteral("payload"),
                                QJsonObject{{QStringLiteral("transfer_id"), QStringLiteral("transfer-1")},
                                            {QStringLiteral("chunk_index"), 0},
                                            {QStringLiteral("chunk_count"), 1},
                                            {QStringLiteral("sha256"), digest},
                                            {QStringLiteral("data_base64"), QString::fromLatin1(bytes.toBase64())}}}}});
    QTRY_VERIFY_WITH_TIMEOUT(acknowledgements > 0, 5000);
    coordinator.sendRemoteCommand(
        catalog.first().toObject(),
        {{QStringLiteral("action"), QStringLiteral("prompt")}, {QStringLiteral("text"), QStringLiteral("继续")}},
        [&](const QJsonObject&, const QString& value) { error = value; });
    QTRY_VERIFY_WITH_TIMEOUT(!sentCommand.isEmpty(), 5000);
    QVERIFY(error.isEmpty());
    QCOMPARE(sentCommand.value(QStringLiteral("to_slot")).toString(), QStringLiteral("ios_phone"));
    QCOMPARE(sentCommand.value(QStringLiteral("payload")).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("继续"));
    const QString firstCommandId = sentCommand.value(QStringLiteral("client_message_id")).toString();
    bool retryFinished = false;
    coordinator.sendRemoteCommand(
        catalog.first().toObject(),
        {{QStringLiteral("action"), QStringLiteral("prompt")}, {QStringLiteral("text"), QStringLiteral("继续")}},
        [&](const QJsonObject&, const QString& value) {
            error = value;
            retryFinished = true;
        });
    QCOMPARE(sentCommand.value(QStringLiteral("client_message_id")).toString(), firstCommandId);
    QTRY_VERIFY_WITH_TIMEOUT(retryFinished, 5000);
    QVERIFY(error.isEmpty());
}

void DesktopSessionSyncHostTest::remoteBusyComposerQueuesInputsAndStopsSeparately() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote_busy_fixture")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_fixture")},
                             {QStringLiteral("login_session_id"), QStringLiteral("fixture_login")},
                             {QStringLiteral("online"), true},
                             {QStringLiteral("busy"), true},
                             {QStringLiteral("turnId"), QStringLiteral("msg_original_turn")}};
    QList<QJsonObject> sent;
    setBusinessCommandHandler(panel,
        [&](const QJsonObject& owner, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            QCOMPARE(owner.value(QStringLiteral("id")), remote.value(QStringLiteral("id")));
            sent.append(action);
            completion({});
        });
    panel.openSession(remote);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(editor && editor->isEnabled() && !editor->isReadOnly());
    editor->setPlainText(QStringLiteral("First fixture supplement."));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent[0].value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QVERIFY(!sent[0].contains(QStringLiteral("turnId")));
    const QString firstRequest = sent[0].value(QStringLiteral("requestId")).toString();
    QVERIFY(!firstRequest.isEmpty());
    editor->setPlainText(QStringLiteral("Second fixture supplement."));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(editor->toPlainText(), QString());
    QCOMPARE(sent.size(), 2);
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), firstRequest},
                          {QStringLiteral("result"),
                           QJsonObject{{QStringLiteral("ok"), true},
                                       {QStringLiteral("user_message_id"), QStringLiteral("msg_accepted_fixture")}}}});
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent[1].value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QVERIFY(!sent[1].contains(QStringLiteral("turnId")));
    QVERIFY(sent[1].value(QStringLiteral("requestId")).toString() != firstRequest);
    editor->setPlainText(QStringLiteral("Unsent text survives Stop."));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentStopButton"));
    QVERIFY(stop);
    stop->click();
    QCOMPARE(sent.size(), 3);
    QCOMPARE(sent.last().value(QStringLiteral("action")).toString(), QStringLiteral("stop"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("Unsent text survives Stop."));
    QJsonObject idle = remote;
    idle.insert(QStringLiteral("busy"), false);
    idle.insert(QStringLiteral("turnId"), QString());
    panel.updateSession(idle);
    QTest::qWait(40);
    QCOMPARE(sent.size(), 3);
}

void DesktopSessionSyncHostTest::remoteTransportCompletionPreservesNewDraft() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote_draft_fixture")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_fixture")},
                             {QStringLiteral("login_session_id"), QStringLiteral("fixture_login")},
                             {QStringLiteral("online"), true},
                             {QStringLiteral("busy"), false}};
    RemoteAgentPanel::Completion delivered;
    setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject&, RemoteAgentPanel::Completion completion) {
        delivered = std::move(completion);
    });
    panel.openSession(remote);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("First fixture message."));
    QTest::keyClick(editor, Qt::Key_Return);
    QVERIFY(bool(delivered));
    editor->setPlainText(QStringLiteral("New draft while transport waits."));
    delivered({});
    QCOMPARE(editor->toPlainText(), QStringLiteral("New draft while transport waits."));
}

void DesktopSessionSyncHostTest::remoteQueueMatchesOwnerReceiptAndRetainsPrivateRecovery() {
    QTemporaryDir spool;
    const QString path = spool.filePath(QStringLiteral("outbox.json"));
    QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_owner_a")},
                      {QStringLiteral("device_slot"), QStringLiteral("fixture_a")},
                      {QStringLiteral("login_session_id"), QStringLiteral("login_a")},
                      {QStringLiteral("online"), true},
                      {QStringLiteral("busy"), true}};
    QJsonObject other = owner;
    other.insert(QStringLiteral("id"), QStringLiteral("ses_owner_b"));
    QList<QJsonObject> sent;
    QString second;
    {
        RemoteAgentPanel panel(nullptr, path);
        setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion done) {
            sent.append(action);
            done({});
        });
        panel.openSession(owner);
        auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
        for (const QString& text : {QStringLiteral("Retained fixture one"), QStringLiteral("Retained fixture two")}) {
            editor->setPlainText(text);
            QTest::keyClick(editor, Qt::Key_Return);
        }
        QCOMPARE(sent.size(), 2);
        const QString first = sent[0].value(QStringLiteral("requestId")).toString();
        second = sent[1].value(QStringLiteral("requestId")).toString();
        QVERIFY(first != second);
        panel.openSession(other);
        editor->setPlainText(QStringLiteral("Other owner's draft"));
        const QJsonObject receipt{
            {QStringLiteral("type"), QStringLiteral("command_result")},
            {QStringLiteral("request_id"), first},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), true},
                                                   {QStringLiteral("user_message_id"), QStringLiteral("msg_first")}}}};
        panel.receivePayload(other, QStringLiteral("event"), receipt);  // Wrong owner cannot consume this input.
        panel.receivePayload(owner, QStringLiteral("event"), receipt);
        QCOMPARE(editor->toPlainText(), QStringLiteral("Other owner's draft"));
    }
    RemoteAgentPanel restored(nullptr, path);
    setBusinessCommandHandler(restored, [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion done) {
        sent.append(action);
        done({});
    });
    restored.openSession(owner);
    QCOMPARE(sent.size(), 2);  // A restart preserves an unknown input without automatically replaying it.
    auto* editor = restored.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    editor->setPlainText(QStringLiteral("Fresh independent input"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(sent.size(), 3);
    // Text recovery uses the current composer button. A non-empty draft
    // blocks recovery, and a subsequent explicit retry retains its identity.
    auto* recover = restored.findChild<QPushButton*>("remoteAgentRecoverDraftButton");
    QVERIFY(recover);
    editor->setPlainText(QStringLiteral("New draft must survive the retry"));
    recover->click();
    QCOMPARE(sent.size(), 3);
    QCOMPARE(editor->toPlainText(), QStringLiteral("New draft must survive the retry"));
    editor->clear();
    recover->click();
    QCOMPARE(sent.size(), 4);
    QCOMPARE(sent.last().value(QStringLiteral("requestId")).toString(), second);
    QCOMPARE(sent.last().value(QStringLiteral("text")).toString(), QStringLiteral("Retained fixture two"));
    QVERIFY(editor->toPlainText().isEmpty());
}

void DesktopSessionSyncHostTest::remoteIdleConsecutiveInputsDoNotWaitForTurnAcknowledgement() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_idle_queue")},
                            {QStringLiteral("device_slot"), QStringLiteral("fixture")},
                            {QStringLiteral("login_session_id"), QStringLiteral("login")},
                            {QStringLiteral("online"), true},
                            {QStringLiteral("busy"), false}};
    QList<QJsonObject> sent;
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            sent.append(action);
            completion({});
        });
    panel.openSession(owner);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    editor->setPlainText(QStringLiteral("Start original fixture"));
    QTest::keyClick(editor, Qt::Key_Return);
    editor->setPlainText(QStringLiteral("Supplement before presence arrives"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(sent.size(), 2);
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), sent.first().value(QStringLiteral("requestId"))},
                          {QStringLiteral("result"),
                           QJsonObject{{QStringLiteral("ok"), true},
                                       {QStringLiteral("user_message_id"), QStringLiteral("msg_initial_fixture")},
                                       {QStringLiteral("turnId"), QStringLiteral("msg_owner_ack_turn")}}}});
    QTRY_COMPARE(sent.size(), 2);
    QCOMPARE(sent.last().value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QVERIFY(!sent.last().contains(QStringLiteral("turnId")));
    QVERIFY(sent[0].value(QStringLiteral("requestId")) != sent[1].value(QStringLiteral("requestId")));
    QVERIFY(!sent.last().contains(QStringLiteral("afterRequest")));
}

void DesktopSessionSyncHostTest::remoteQueueStorageFailureRetainsDraft() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    // A directory is deliberately not a writable spool file.
    RemoteAgentPanel panel(nullptr, spool.path());
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_storage_fixture")},
                            {QStringLiteral("device_slot"), QStringLiteral("fixture")},
                            {QStringLiteral("login_session_id"), QStringLiteral("login")},
                            {QStringLiteral("online"), true}};
    int sent = 0;
    setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject&, RemoteAgentPanel::Completion) { ++sent; });
    panel.openSession(owner);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    editor->setPlainText(QStringLiteral("No data loss on storage failure"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(editor->toPlainText(), QStringLiteral("No data loss on storage failure"));
    QCOMPARE(sent, 0);
}

void DesktopSessionSyncHostTest::remoteConnectorStopsAfterFastCompletion_data() {
    QTest::addColumn<QString>("order");
    for (const auto* key : {"receipt-first", "receipt-last", "stale-active", "catalog-idle", "offline"})
        QTest::newRow(key) << QString::fromLatin1(key);
}

void DesktopSessionSyncHostTest::remoteConnectorStopsAfterFastCompletion() {
    QFETCH(QString, order);
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath("outbox.json"));
    QJsonObject owner{{"id", "hcx_owned"}, {"device_slot", "windows"}, {"login_session_id", "owned-login"},
                      {"online", true}, {"busy", false}, {"turnId", ""}};
    QJsonObject sent;
    setBusinessCommandHandler(panel, [&](const auto&, const QJsonObject& action, auto done) {
        sent = action;
        done({});
    });
    panel.openSession(owner);
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    auto* editor = panel.findChild<QTextEdit*>("remoteAgentComposer");
    QVERIFY(view && editor);
    editor->setPlainText("hello");
    QTest::keyClick(editor, Qt::Key_Return);
    QVERIFY(!sent["requestId"].toString().isEmpty());
    auto accept = [&] {
        panel.receivePayload(owner, "event", {{"type", "command_result"}, {"request_id", sent["requestId"]},
            {"result", QJsonObject{{"ok", true}, {"turnId", "t1"}, {"user_message_id", "cx_user"}}}});
    };
    if (order != "receipt-last") {
        accept();
        QVERIFY(view->contains("remote-thinking"));
    }
    QJsonObject answer{{"id", "cx_z_reply"}, {"role", "assistant"}, {"turnId", "t1"},
                       {"created", QDateTime::currentMSecsSinceEpoch() - 5000},
                       {"active", order == "stale-active"}, {"parts", QJsonArray{
                         QJsonObject{{"id", "p"}, {"kind", "text"}, {"text", "reply"}}}}};
    if (order == "offline") {
        owner["online"] = false;
        editor->setPlainText("draft");
        panel.updateSession(owner);
        QCOMPARE(editor->toPlainText(), QString("draft"));
        QVERIFY(!panel.findChild<QPushButton*>("remoteAgentSendButton")->isEnabled());
    } else if (order == "catalog-idle") {
        panel.updateSession(owner);
    } else {
        if (order == "stale-active")
            panel.receivePayload(owner, "event", {{"ok", true}, {"busy", true}, {"turnId", "t1"},
                                                  {"messages", QJsonArray{answer}}});
        panel.receivePayload(owner, "event", {{"ok", true}, {"busy", false}, {"turnId", ""},
            {"messages", order == "stale-active" ? QJsonArray{} : QJsonArray{answer}}});
        if (order == "receipt-last") accept();
    }
    QVERIFY(!view->contains("remote-thinking"));
    QVERIFY(!panel.findChild<QPushButton*>("remoteAgentStopButton")->isVisible());
    owner["online"] = true;
    owner["busy"] = true;
    owner["turnId"] = "t2";
    panel.updateSession(owner);
    QVERIFY(view->contains("remote-thinking"));
    panel.receivePayload(owner, "event", {{"ok", true}, {"busy", false}, {"turnId", ""},
                                           {"messages", QJsonArray{answer}}});
    QCOMPARE(panel.session()["turnId"].toString(), QString("t2"));
    QVERIFY(view->contains("remote-thinking"));
}

void DesktopSessionSyncHostTest::localReconnectDoesNotDeclareOtherDevicesOffline() {
    AgentSessionList devices;
    devices.resize(310, 320);
    devices.show();
    auto* list = devices.findChild<QListWidget*>();
    QVERIFY(list);
    DesktopSessionSyncCoordinator sync({}, {}, nullptr, "owned-device", "owned");
    sync.setDeviceHandler([&](const QJsonArray& rows) { devices.setRemoteDevices(rows); });
    sync.setCatalogHandler([&](const QJsonArray& rows) { devices.setRemoteSessions(rows); });
    QJsonObject row{{"id", "hcx_owned"}, {"device_slot", "tablet"}, {"device_id", "remote"},
                    {"login_session_id", "login"}, {"online", true}};
    sync.acceptDevices({row});
    sync.acceptCatalog({row});
    QVERIFY(list->count() >= 2 && list->item(1)->toolTip().contains("在线"));
    sync.connectionLost();
    QVERIFY(list->item(1)->toolTip().contains("重连"));
    QVERIFY(!list->item(1)->toolTip().contains("离线"));
    QVERIFY(!list->item(1)->data(Qt::UserRole + 6).toBool());
    if (const auto shot = qEnvironmentVariable("MAICHAT_RECONNECT_SHOT"); !shot.isEmpty())
        QVERIFY(devices.grab().save(shot));
    for (const auto& entries : {sync.remoteSessions(), sync.remoteDevices()}) {
        QVERIFY(!entries.first().toObject()["online"].toBool());
        QVERIFY(entries.first().toObject()["syncReconnecting"].toBool());
    }
    sync.connectionReady();
    sync.acceptDevices({row});
    sync.acceptCatalog({row});
    QCOMPARE(sync.remoteDevices(), QJsonArray{row});
    QCOMPARE(sync.remoteSessions(), QJsonArray{row});
    QVERIFY(list->item(1)->toolTip().contains("在线"));
    row["online"] = false;
    sync.acceptDevices({row});
    sync.acceptCatalog({row});
    QVERIFY(list->item(1)->toolTip().contains("离线"));
}

void DesktopSessionSyncHostTest::remoteLateInputReceiptDoesNotReplaceNewerOwnerTurn() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_late_receipt_fixture")},
                      {QStringLiteral("device_slot"), QStringLiteral("fixture")},
                      {QStringLiteral("login_session_id"), QStringLiteral("login")},
                      {QStringLiteral("online"), true},
                      {QStringLiteral("busy"), true},
                      {QStringLiteral("turnId"), QStringLiteral("msg_original_turn")}};
    QList<QJsonObject> sent;
    setBusinessCommandHandler(panel, [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion done) {
        sent.append(action);
        done({});
    });
    panel.openSession(owner);
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    editor->setPlainText(QStringLiteral("Input while original turn runs"));
    QTest::keyClick(editor, Qt::Key_Return);
    owner.insert(QStringLiteral("turnId"), QStringLiteral("msg_newer_turn"));
    panel.updateSession(owner);
    panel.receivePayload(
        owner, QStringLiteral("event"),
        {{QStringLiteral("type"), QStringLiteral("command_result")},
         {QStringLiteral("request_id"), sent.first().value(QStringLiteral("requestId"))},
         {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), true},
                                                {QStringLiteral("user_message_id"), QStringLiteral("msg_old_user")},
                                                {QStringLiteral("turnId"), QStringLiteral("msg_original_turn")}}}});
    QCOMPARE(panel.session().value(QStringLiteral("turnId")).toString(), QStringLiteral("msg_newer_turn"));
    editor->setPlainText(QStringLiteral("Input while replacement runs"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(sent.size(), 2);
    QVERIFY(!sent.last().contains(QStringLiteral("turnId")));
    QCOMPARE(sent.last().value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    auto* stop = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentStopButton"));
    QVERIFY(stop && stop->isEnabled());
    QTest::mouseClick(stop, Qt::LeftButton);
    QCOMPARE(sent.last().value(QStringLiteral("action")).toString(), QStringLiteral("stop"));
    QCOMPARE(sent.last().value(QStringLiteral("turnId")).toString(), QStringLiteral("msg_newer_turn"));
}

void DesktopSessionSyncHostTest::remoteHeaderUsesOwnerChoices() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath("header-outbox.json"));
    const auto models = QJsonArray{
        QJsonObject{{"id","helium"},{"title","Gemini Helium"},{"efforts",QJsonArray{"low","high"}}},
        QJsonObject{{"id","hydrogen"},{"title","Gemini Hydrogen"},{"efforts",QJsonArray{}}}};
    const auto owner = modelOwner("hcx_header");
    QJsonObject mutation;
    panel.setCommandHandler([&](const QJsonObject& remote, const QJsonObject& command, auto done) {
        if (command["action"] == "get_session") {
            auto receipt = modelReceipt(remote, "helium");
            receipt["models"] = models;
            deliverModelReceipt(panel,remote,command,receipt);
        } else if (command["name"] == "mode" && command["argument"] == "") {
            deliverModelReceipt(panel,remote,command,{{"ok",true},{"mode","auto"},
                {"modes",QJsonArray{QJsonObject{{"id","default"}},QJsonObject{{"id","accept-edits"}},
                                    QJsonObject{{"id","auto"}},QJsonObject{{"id","plan"}}}}});
        } else if (command["action"] == "connector_command") mutation = command;
        done({});
    });
    panel.resize(980,760);
    panel.show();
    panel.openSession(owner);
    auto* draft = panel.findChild<QTextEdit*>("remoteAgentComposer");
    draft->setPlainText("keep");
    auto* more = panel.findChild<QPushButton*>("remoteAgentMoreActions");
    QTRY_VERIFY(more && more->isVisible());
    more->click();
    auto* mode = panel.findChild<QPushButton*>("remoteAgentModeSection");
    QTRY_VERIFY(mode && mode->isVisible() && mode->isEnabled());
    mode->click();
    auto* plan = panel.findChild<QPushButton*>("workModeOption-plan");
    QVERIFY(plan && plan->isVisible());
    const auto dir = qEnvironmentVariable("MAICHAT_AGY_SHOTS");
    if (!dir.isEmpty()) QVERIFY(mode->window()->grab().save(dir + "/remote-mode.png"));
    plan->click();
    QCOMPARE(mutation["name"].toString(),QString("mode"));
    QCOMPARE(mutation["argument"].toString(),QString("plan"));
    QVERIFY(!plan->isChecked());
    deliverModelReceipt(panel,modelOwner("hcx_header","wrong"),mutation,{{"ok",true},{"mode","plan"}});
    QVERIFY(!mode->isEnabled());
    deliverModelReceipt(panel,owner,mutation,{{"ok",true},{"mode","plan"}});
    QTRY_VERIFY(mode->isEnabled());
    auto* next = remoteModelOption(panel,"hydrogen");
    QTRY_VERIFY(next && next->isVisible() && next->isEnabled());
    if (!dir.isEmpty()) QVERIFY(next->window()->grab().save(dir + "/remote-models.png"));
    next->click();
    QCOMPARE(mutation["name"].toString(),QString("select_model"));
    QVERIFY(mutation["argument"].toString().contains("hydrogen"));
    auto* value = panel.findChild<QLabel*>("remoteAgentModelValue");
    QCOMPARE(value->text(), QString("Gemini Helium"));
    deliverModelReceipt(panel, owner, mutation, {{"ok",false},{"error","declined"}});
    QCOMPARE(value->text(), QString("Gemini Helium"));
    const auto previous = mutation;
    next = remoteModelOption(panel, "hydrogen");
    QVERIFY(next && next->isEnabled());
    next->click();
    QVERIFY(mutation["requestId"] != previous["requestId"]);
    auto confirmed = modelReceipt(owner, "hydrogen");
    confirmed["models"] = models;
    confirmed["reasoningEffort"] = "";
    deliverModelReceipt(panel, owner, mutation, confirmed);
    QTRY_COMPARE(value->text(), QString("Gemini Hydrogen"));
    QCOMPARE(draft->toPlainText(),QString("keep"));
}

void DesktopSessionSyncHostTest::remoteModelDisplayWaitsForOwnerAckAndSurvivesCatalogRefresh() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("model-outbox.json")));
    panel.resize(900, 680);
    const auto owner = modelOwner(QStringLiteral("ses_model_ack"));
    QList<QJsonObject> commands;
    panel.setHistoryHandler(
        [&](const QJsonObject& remote, const QString&, int, RemoteAgentPanel::Completion completion) {
            panel.receivePayload(remote, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}});
            completion({});
        });
    panel.setCommandHandler(
        [&](const QJsonObject& remote, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            QCOMPARE(remote.value(QStringLiteral("id")), owner.value(QStringLiteral("id")));
            QCOMPARE(remote.value(QStringLiteral("login_session_id")), owner.value(QStringLiteral("login_session_id")));
            if (action["name"] == "mode") {
                deliverModelReceipt(panel, remote, action, {{"ok",true},{"mode","default"}});
                return completion({});
            }
            commands.append(action);
            completion({});  // Transport enqueue succeeds; this is deliberately not an owner ACK.
        });
    const auto selections = [&] {
        QList<QJsonObject> result;
        for (const auto& command : commands)
            if (command.value(QStringLiteral("action")) == QStringLiteral("set_model")) result.append(command);
        return result;
    };
    panel.show();
    panel.openSession(owner);
    QTRY_VERIFY_WITH_TIMEOUT(!commands.isEmpty(), 3000);
    QCOMPARE(commands.first().value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    QVERIFY(!commands.first().value(QStringLiteral("requestId")).toString().isEmpty());
    auto* value = panel.findChild<QLabel*>(QStringLiteral("remoteAgentModelValue"));
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(value && composer);
    QVERIFY(value->text() != QStringLiteral("deepseek-flash"));
    deliverModelReceipt(panel, owner, commands.first(), modelReceipt(owner, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    // A retired settings command cannot issue a remote mutation.
    composer->setPlainText("/model fake high");
    panel.findChild<QPushButton*>("remoteAgentSendButton")->click();
    QTRY_VERIFY(panel.findChild<QWidget*>("connectorCommandOutput"));
    QVERIFY(panel.findChild<QWidget*>("connectorCommandOutput")->accessibleName().contains("右上角"));
    QCOMPARE(commands.size(), 1);
    composer->setPlainText(QStringLiteral("Keep this draft during model selection"));
    auto* option = remoteModelOption(panel, QStringLiteral("deepseek-v4-pro"));
    QVERIFY(option && option->isVisible() && option->isEnabled());
    QTest::mouseClick(option, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(selections().size(), 1, 3000);
    const auto selection = selections().last();
    QCOMPARE(selection.value(QStringLiteral("action")).toString(), QStringLiteral("set_model"));
    QCOMPARE(selection.value(QStringLiteral("model")).toString(), QStringLiteral("deepseek-v4-pro"));
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    QCOMPARE(composer->toPlainText(), QStringLiteral("Keep this draft during model selection"));
    // Presence/catalog is discovery data, including when it happens to carry stale model-looking keys.
    auto catalog = owner;
    catalog.insert(QStringLiteral("model"), QStringLiteral("glm-5.4"));
    catalog.insert(QStringLiteral("reasoningEffort"), QStringLiteral("low"));
    panel.updateSession(catalog);
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    deliverModelReceipt(panel, owner, selection, modelReceipt(owner, QStringLiteral("deepseek-v4-pro")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    panel.updateSession(owner);  // A normal catalog has no model fields at all.
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    option = remoteModelOption(panel, QStringLiteral("glm-5.3-flash"));
    QVERIFY(option && option->isVisible() && option->isEnabled());
    QTest::mouseClick(option, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(selections().size(), 2, 3000);
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    deliverModelReceipt(panel, owner, selections().last(),
                        {{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Fixture owner rejected selection")}});
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    QCOMPARE(composer->toPlainText(), QStringLiteral("Keep this draft during model selection"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("remoteAgentStatus"));
    QVERIFY(status && status->text().contains(QStringLiteral("Fixture owner rejected selection")));
    auto offline = owner;
    offline.insert(QStringLiteral("online"), false);
    panel.updateSession(offline);
    const auto beforeOfflineChoice = commands.size();
    if (auto* offlineOption = remoteModelOption(panel, QStringLiteral("glm-5.4")))
        QTest::mouseClick(offlineOption, Qt::LeftButton);
    QCOMPARE(commands.size(), beforeOfflineChoice);
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    QCOMPARE(composer->toPlainText(), QStringLiteral("Keep this draft during model selection"));
}

void DesktopSessionSyncHostTest::remoteOpenAiEffortsAndNormalizedModelPairWaitForOwnerAck_data() {
    QTest::addColumn<QString>("model");
    QTest::addColumn<QString>("label");
    QTest::newRow("openai-sol") << QStringLiteral("gpt-6.1-sol") << QStringLiteral("GPT-6.1 Sol");
    QTest::newRow("openai-astra63") << QStringLiteral("gpt-6.3-astra") << QStringLiteral("GPT-6.3 Astra");
    QTest::newRow("openai-astra62") << QStringLiteral("gpt-6.2-astra") << QStringLiteral("GPT-6.2 Astra");
    QTest::newRow("openai-sol62") << QStringLiteral("gpt-6.2-sol") << QStringLiteral("GPT-6.2 Sol");
    QTest::newRow("openai-terra") << QStringLiteral("gpt-6.1-terra") << QStringLiteral("GPT-6.1 Terra");
    QTest::newRow("openai-luna") << QStringLiteral("gpt-6-luna") << QStringLiteral("GPT-6 Luna");
}

void DesktopSessionSyncHostTest::remoteOpenAiEffortsAndNormalizedModelPairWaitForOwnerAck() {
    QFETCH(QString, model);
    QFETCH(QString, label);
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("five-effort-outbox.json")));
    panel.resize(900, 680);
    const auto owner = modelOwner(QStringLiteral("ses_choice_effort_ack"));
    QList<QJsonObject> commands;
    panel.setHistoryHandler(
        [&](const QJsonObject& remote, const QString&, int, RemoteAgentPanel::Completion completion) {
            panel.receivePayload(remote, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}});
            completion({});
        });
    panel.setCommandHandler(
        [&](const QJsonObject&, const QJsonObject& command, RemoteAgentPanel::Completion completion) {
            if (command["name"] == "mode") {
                deliverModelReceipt(panel, owner, command, {{"ok",true},{"mode","default"}});
                return completion({});
            }
            commands.append(command);
            completion({});
        });
    panel.show();
    panel.openSession(owner);
    QTRY_VERIFY_WITH_TIMEOUT(!commands.isEmpty(), 3000);
    auto choice = modelReceipt(owner, model);
    choice.insert(QStringLiteral("reasoningEffort"), QStringLiteral("medium"));
    auto* value = panel.findChild<QLabel*>(QStringLiteral("remoteAgentModelValue"));
    auto* effortValue = panel.findChild<QLabel*>(QStringLiteral("remoteAgentEffortValue"));
    QVERIFY(value && effortValue);
    const auto unconfirmedModel = value->text();
    const auto unconfirmedEffort = effortValue->text();
    for (const auto& wire : {QStringLiteral("mixed"), QStringLiteral("local")}) {
        auto wrongWire = choice;
        wrongWire.insert(QStringLiteral("wire"), wire);
        deliverModelReceipt(panel, owner, commands.first(), wrongWire);
        QCOMPARE(value->text(), unconfirmedModel);
        QCOMPARE(effortValue->text(), unconfirmedEffort);
    }
    deliverModelReceipt(panel, owner, commands.first(), choice);
    QCOMPARE(value->text(), label);
    QCOMPARE(effortValue->text(), QStringLiteral("中"));
    if (model.startsWith("gpt-")) {
        auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelOption-") + model);
        QVERIFY(option);
        QCOMPARE(option->text(), label);
        QVERIFY(option->isChecked());
    }
    auto* more = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentMoreActions"));
    auto* section = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentEffortSection"));
    QVERIFY(more && section);
    QTest::mouseClick(more, Qt::LeftButton);
    QTest::mouseClick(section, Qt::LeftButton);
    for (const auto& effort : {QStringLiteral("low"), QStringLiteral("medium"), QStringLiteral("high"),
                               QStringLiteral("xhigh"), QStringLiteral("max")}) {
        auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentEffortOption-") + effort);
        QVERIFY2(option && option->isVisible(), qPrintable(effort));
        QCOMPARE(option->isChecked(), effort == QStringLiteral("medium"));
    }
    auto* target = remoteModelOption(panel, QStringLiteral("deepseek-flash"));
    QVERIFY(target && target->isVisible() && target->isEnabled());
    QTest::mouseClick(target, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 2, 3000);
    const auto selection = commands.last();
    QVERIFY(!selection.contains(QStringLiteral("reasoningEffort")));
    QCOMPARE(value->text(), label);
    QCOMPARE(effortValue->text(), QStringLiteral("中"));
    auto invalid = modelReceipt(owner, QStringLiteral("deepseek-flash"));
    invalid.insert(QStringLiteral("reasoningEffort"), QStringLiteral("medium"));
    deliverModelReceipt(panel, owner, selection, invalid);
    QCOMPARE(value->text(), label);
    QCOMPARE(effortValue->text(), QStringLiteral("中"));
    deliverModelReceipt(panel, owner, selection, modelReceipt(owner, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    QCOMPARE(effortValue->text(), QStringLiteral("高"));
    QTest::mouseClick(more, Qt::LeftButton);
    QTest::mouseClick(section, Qt::LeftButton);
    for (const auto& effort : {QStringLiteral("medium"), QStringLiteral("xhigh")}) {
        auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentEffortOption-") + effort);
        QVERIFY(!option || !option->isVisible());
    }
}

void DesktopSessionSyncHostTest::remoteModelReceiptsCannotCrossSessionOrLogin() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("isolated-model-outbox.json")));
    panel.resize(900, 680);
    const auto first = modelOwner(QStringLiteral("ses_first_model"));
    const auto second = modelOwner(QStringLiteral("ses_second_model"));
    QList<QJsonObject> commands;
    QList<QJsonObject> owners;
    panel.setHistoryHandler(
        [&](const QJsonObject& remote, const QString&, int, RemoteAgentPanel::Completion completion) {
            panel.receivePayload(remote, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}});
            completion({});
        });
    panel.setCommandHandler(
        [&](const QJsonObject& remote, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            if (action["name"] == "mode") {
                deliverModelReceipt(panel, remote, action, {{"ok",true},{"mode","default"}});
                return completion({});
            }
            owners.append(remote);
            commands.append(action);
            completion({});
        });
    panel.show();
    panel.openSession(first);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 1, 3000);
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    deliverModelReceipt(panel, first, commands.last(), modelReceipt(first, QStringLiteral("deepseek-v4-pro")));
    auto* value = panel.findChild<QLabel*>(QStringLiteral("remoteAgentModelValue"));
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(value && composer);
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    composer->setPlainText(QStringLiteral("First Session draft"));
    auto* option = remoteModelOption(panel, QStringLiteral("deepseek-flash"));
    QVERIFY(option && option->isVisible() && option->isEnabled());
    QTest::mouseClick(option, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 2, 3000);
    const auto firstSelection = commands.last();
    panel.openSession(second);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 3, 3000);
    QCOMPARE(owners.last().value(QStringLiteral("id")), second.value(QStringLiteral("id")));
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    deliverModelReceipt(panel, second, commands.last(), modelReceipt(second, QStringLiteral("deepseek-v4-pro")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    composer->setPlainText(QStringLiteral("Second Session draft"));
    deliverModelReceipt(panel, first, firstSelection, modelReceipt(first, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    QCOMPARE(composer->toPlainText(), QStringLiteral("Second Session draft"));
    auto replacement = first;
    replacement.insert(QStringLiteral("login_session_id"), QStringLiteral("new-model-owner-login"));
    panel.openSession(replacement);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 4, 3000);
    const auto replacementQuery = commands.last();
    QCOMPARE(owners.last().value(QStringLiteral("login_session_id")), replacement.value(QStringLiteral("login_session_id")));
    QCOMPARE(replacementQuery.value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    const QString unconfirmed = value->text();
    // Neither a correct request ID from the old login nor a wrong result Session may consume this query.
    deliverModelReceipt(panel, first, replacementQuery, modelReceipt(first, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), unconfirmed);
    deliverModelReceipt(panel, replacement, replacementQuery, modelReceipt(second, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), unconfirmed);
    auto wrongRequest = replacementQuery;
    wrongRequest.insert(QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces));
    deliverModelReceipt(panel, replacement, wrongRequest, modelReceipt(replacement, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), unconfirmed);
    auto mixed = modelReceipt(replacement, QStringLiteral("deepseek-v4-pro"));
    mixed.insert(QStringLiteral("wire"), QStringLiteral("mixed"));
    deliverModelReceipt(panel, replacement, replacementQuery, mixed);
    QCOMPARE(value->text(), unconfirmed);
    deliverModelReceipt(panel, replacement, replacementQuery, modelReceipt(replacement, QStringLiteral("deepseek-v4-pro")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    deliverModelReceipt(panel, first, firstSelection, modelReceipt(first, QStringLiteral("deepseek-flash")));
    QCOMPARE(value->text(), QStringLiteral("deepseek-v4-pro"));
    panel.openSession(second);
    QCOMPARE(composer->toPlainText(), QStringLiteral("Second Session draft"));
}

void DesktopSessionSyncHostTest::remoteLocalConfigurationKeepsCloudChoicesButDisablesEffort() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("local-model-outbox.json")));
    panel.resize(900, 680);
    const auto owner = modelOwner(QStringLiteral("ses_local_model"));
    QList<QJsonObject> commands;
    panel.setCommandHandler(
        [&](const QJsonObject& remote, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            if (action["name"] == "mode") {
                deliverModelReceipt(panel, remote, action, {{"ok",true},{"mode","default"}});
                return completion({});
            }
            commands.append(action);
            completion({});
        });
    panel.show();
    panel.openSession(owner);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 1, 3000);
    QCOMPARE(commands.first().value(QStringLiteral("action")).toString(), QStringLiteral("get_session"));
    auto local = modelReceipt(owner, QStringLiteral("local:fixture"));
    local.insert(QStringLiteral("wire"), QStringLiteral("local"));
    auto* value = panel.findChild<QLabel*>(QStringLiteral("remoteAgentModelValue"));
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* modelSection = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelSection"));
    auto* effortSection = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentEffortSection"));
    QVERIFY(value && composer && modelSection && effortSection);
    const auto unconfirmedModel = value->text();
    for (const auto& wire : {QStringLiteral("responses"), QStringLiteral("mixed")}) {
        auto wrongWire = local;
        wrongWire.insert(QStringLiteral("wire"), wire);
        deliverModelReceipt(panel, owner, commands.first(), wrongWire);
        QCOMPARE(value->text(), unconfirmedModel);
    }
    deliverModelReceipt(panel, owner, commands.first(), local);
    QCOMPARE(value->text(), QStringLiteral("local:fixture"));
    QVERIFY(modelSection->isEnabled());
    // Local remains readable and can switch to a supported cloud model, but its
    // provider effort setting has no implementation to invoke on the owner.
    QVERIFY(!effortSection->isEnabled());
    const QString draft = QStringLiteral("Keep the local Session draft");
    composer->setPlainText(draft);
    effortSection->click();
    for (const auto& effort : {QStringLiteral("low"), QStringLiteral("high"), QStringLiteral("max")}) {
        auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentEffortOption-") + effort);
        QVERIFY(option && !option->isEnabled());
        option->click();
    }
    QCOMPARE(commands.size(), 1);
    QCOMPARE(composer->toPlainText(), draft);
    auto* cloud = remoteModelOption(panel, QStringLiteral("glm-5.3-flash"));
    QVERIFY(cloud && cloud->isVisible() && cloud->isEnabled());
    QTest::mouseClick(cloud, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(commands.size(), 2, 3000);
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("set_model"));
    QCOMPARE(commands.last().value(QStringLiteral("model")).toString(), QStringLiteral("glm-5.3-flash"));
    QVERIFY(!commands.last().contains(QStringLiteral("reasoningEffort")));
    QVERIFY(!cloud->isChecked());  // Enqueue success must undo the button's optimistic toggle.
    QCOMPARE(value->text(), QStringLiteral("local:fixture"));
    QCOMPARE(composer->toPlainText(), draft);
    deliverModelReceipt(panel, owner, commands.last(),
                        {{QStringLiteral("ok"), false},
                         {QStringLiteral("error"), QStringLiteral("Fixture rejects the cloud model change")}});
    QCOMPARE(value->text(), QStringLiteral("local:fixture"));
    for (const auto& model : {QStringLiteral("glm-5.4"), QStringLiteral("glm-5.3-flash"),
                              QStringLiteral("deepseek-flash"), QStringLiteral("deepseek-v4-pro")}) {
        auto* option = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentModelOption-") + model);
        QVERIFY(option && !option->isChecked());
    }
    QCOMPARE(commands.size(), 2);
    QCOMPARE(composer->toPlainText(), draft);
}

void DesktopSessionSyncHostTest::remoteModelFailureSurvivesNormalHistory_data() {
    QTest::addColumn<QString>("kind");
    QTest::newRow("history-page") << QStringLiteral("history_page");
    QTest::newRow("room-event") << QStringLiteral("event");
}

void DesktopSessionSyncHostTest::remoteModelFailureSurvivesNormalHistory() {
    QFETCH(QString, kind);
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("model-error-outbox.json")));
    panel.resize(900, 680);
    const auto owner = modelOwner(QStringLiteral("ses_model_error"));
    QJsonObject selection;
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            selection = action;
            completion({});
        });
    panel.show();
    panel.openSession(owner);
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* value = panel.findChild<QLabel*>(QStringLiteral("remoteAgentModelValue"));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("remoteAgentStatus"));
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(composer && value && status && transcript);
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    const QString draft = QStringLiteral("Keep this draft after the owner rejects the model");
    composer->setPlainText(draft);
    auto* option = remoteModelOption(panel, QStringLiteral("deepseek-v4-pro"));
    QVERIFY(option && option->isVisible() && option->isEnabled());
    QTest::mouseClick(option, Qt::LeftButton);
    QCOMPARE(selection.value(QStringLiteral("action")).toString(), QStringLiteral("set_model"));
    const QString reason = QStringLiteral("Fixture owner rejected this model selection");
    deliverModelReceipt(panel, owner, selection,
                        {{QStringLiteral("ok"), false}, {QStringLiteral("error"), reason}});
    QVERIFY(status->isVisible());
    QCOMPARE(status->text(), reason);
    const QJsonObject message{
        {QStringLiteral("id"), QStringLiteral("msg_after_model_error")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 1}, {QStringLiteral("completed"), 2},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{
            {QStringLiteral("id"), QStringLiteral("part_after_model_error")},
            {QStringLiteral("kind"), QStringLiteral("text")},
            {QStringLiteral("text"), QStringLiteral("Ordinary owner history still loads")}}}}};
    panel.receivePayload(owner, kind,
                         {{QStringLiteral("ok"), true}, {QStringLiteral("busy"), false},
                          {QStringLiteral("messages"), QJsonArray{message}},
                          {QStringLiteral("permissions"), QJsonArray{}},
                          {QStringLiteral("questions"), QJsonArray{}}});
    // History success is not model success. Verify it was processed while its
    // unrelated completion did not erase the outstanding model failure.
    QVERIFY(transcript->contains(QStringLiteral("msg_after_model_error")));
    QVERIFY(status->isVisible());
    QCOMPARE(status->text(), reason);
    QCOMPARE(value->text(), QStringLiteral("deepseek-flash"));
    QCOMPARE(composer->toPlainText(), draft);
    // A later business status supersedes the old model error. Another history
    // success must not restore that error over the prompt's existing flow.
    composer->setPlainText(QStringLiteral("New prompt after the model rejection"));
    QTest::keyClick(composer, Qt::Key_Return);
    QCOMPARE(selection.value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QVERIFY(status->text() != reason);
    panel.receivePayload(owner, kind,
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    QVERIFY(status->text() != reason);
}

void DesktopSessionSyncHostTest::remotePanelShowsHistoryAndRoutesTextToOwner() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(900, 680);
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_name"), QStringLiteral("测试 iPhone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("login_phone")},
                             {QStringLiteral("online"), true},
                             {QStringLiteral("busy"), false}};
    QJsonObject sent;
    panel.setHistoryHandler(
        [&](const QJsonObject& session, const QString&, int, RemoteAgentPanel::Completion completion) {
            QCOMPARE(session.value(QStringLiteral("id")).toString(), QStringLiteral("ses_remote"));
            const QJsonObject part{{QStringLiteral("kind"), QStringLiteral("text")},
                                   {QStringLiteral("text"), QStringLiteral("所属手机的历史")}};
            const QJsonObject message{{QStringLiteral("id"), QStringLiteral("msg_1")},
                                      {QStringLiteral("role"), QStringLiteral("assistant")},
                                      {QStringLiteral("parts"), QJsonArray{part}}};
            // Only the requested history carries the generation. Live updates are events.
            panel.receivePayload(session, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
            completion({});
        });
    setBusinessCommandHandler(panel,
        [&](const QJsonObject& session, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            QCOMPARE(session.value(QStringLiteral("id")).toString(), QStringLiteral("ses_remote"));
            sent = action;
            completion({});
        });
    panel.show();
    panel.openSession(remote);
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript != nullptr);
    QVERIFY(transcript->contains(QStringLiteral("msg_1")));
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    QVERIFY(composer != nullptr);
    QVERIFY(dynamic_cast<ComposerTextEdit*>(composer) != nullptr);
    composer->setPlainText(QStringLiteral("继续本机任务"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentSendButton"));
    QVERIFY(send != nullptr && send->isEnabled());
    QCOMPARE(send->parentWidget(), composer);
    QVERIFY(!send->icon().isNull());
    auto* attachment = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentAttachButton"));
    QVERIFY(!attachment);
    QTest::mouseClick(send, Qt::LeftButton);
    QCOMPARE(sent.value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QCOMPARE(sent.value(QStringLiteral("text")).toString(), QStringLiteral("继续本机任务"));
    QCOMPARE(composer->toPlainText(), QString());
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("request_id"), sent.value(QStringLiteral("requestId"))},
                          {QStringLiteral("result"),
                           QJsonObject{{QStringLiteral("ok"), true},
                                       {QStringLiteral("user_message_id"), QStringLiteral("msg_phone_input")}}}});
    QVERIFY(transcript->contains(QStringLiteral("remote-thinking")));
    auto* execution = panel.findChild<QLabel*>(QStringLiteral("remoteThinkingIndicator"));
    QVERIFY(execution && execution->accessibleName().startsWith(QStringLiteral("正在执行")));
    QVERIFY(execution->accessibleName().contains(QStringLiteral("，任务总耗时")));
    auto* status = panel.findChild<QLabel*>(QStringLiteral("remoteAgentStatus"));
    QVERIFY(status && !status->isVisible());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QJsonObject active{{QStringLiteral("id"), QStringLiteral("msg_new")},
                             {QStringLiteral("role"), QStringLiteral("assistant")},
                             {QStringLiteral("created"), double(now)},
                             {QStringLiteral("active"), true},
                             {QStringLiteral("parts"), QJsonArray{}}};
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{active}}});
    QVERIFY(transcript->contains(QStringLiteral("remote-thinking")));
    QCOMPARE(panel.findChild<QLabel*>(QStringLiteral("remoteThinkingIndicator")), execution);
    QJsonObject completed = active;
    completed.insert(QStringLiteral("active"), false);
    completed.insert(QStringLiteral("parts"),
                     QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                            {QStringLiteral("text"), QStringLiteral("已完成")}}});
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{completed}}});
    QVERIFY(!transcript->contains(QStringLiteral("remote-thinking")));
    composer->setPlainText(QStringLiteral("请保留草稿"));
    QTest::mouseClick(send, Qt::LeftButton);
    QCOMPARE(composer->toPlainText(), QString());
    panel.receivePayload(
        remote, QStringLiteral("event"),
        {{QStringLiteral("type"), QStringLiteral("command_result")},
         {QStringLiteral("command_id"), sent.value(QStringLiteral("requestId"))},
         {QStringLiteral("result"),
          QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("所属设备拒绝")}}}});
    QCOMPARE(composer->toPlainText(), QStringLiteral("请保留草稿"));
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            sent = action;
            panel.receivePayload(
                remote, QStringLiteral("event"),
                {{QStringLiteral("type"), QStringLiteral("command_result")},
                 {QStringLiteral("command_id"), sent.value(QStringLiteral("requestId"))},
                 {QStringLiteral("result"),
                  QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("立即拒绝")}}}});
            completion({});
        });
    composer->setPlainText(QStringLiteral("快速拒绝也保留"));
    QTest::mouseClick(send, Qt::LeftButton);
    QCOMPARE(composer->toPlainText(), QStringLiteral("快速拒绝也保留"));
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            sent = action;
            panel.receivePayload(remote, QStringLiteral("event"),
                                 {{QStringLiteral("type"), QStringLiteral("command_result")},
                                  {QStringLiteral("command_id"), sent.value(QStringLiteral("requestId"))},
                                  {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), true},
                                                                         {QStringLiteral("user_message_id"),
                                                                          QStringLiteral("msg_accepted_fixture")}}}});
            completion({});
        });
    composer->setPlainText(QStringLiteral("快速确认应清空"));
    QTest::mouseClick(send, Qt::LeftButton);
    QCOMPARE(composer->toPlainText(), QString());
    if (qEnvironmentVariableIsSet("MAICHAT_REMOTE_PANEL_SCREENSHOT"))
        QVERIFY(panel.grab().save(qEnvironmentVariable("MAICHAT_REMOTE_PANEL_SCREENSHOT")));
}

void DesktopSessionSyncHostTest::remoteImageDraftShowsRemovableThumbnails() {
    if (QGuiApplication::platformName() != "offscreen") QSKIP("Use an isolated clipboard");
    QTemporaryDir home;
    RemoteAgentPanel panel(nullptr, home.filePath("draft.json"));
    panel.resize(840, 610);
    const QJsonObject remote{{"device_slot","windows"},{"device_id","fixture"},{"device_name","Office PC"},
        {"login_session_id","owned-login"},{"id","hcx_a"},{"title","First"},{"online",true}};
    auto other = remote;
    other["id"] = "hcx_b";
    QJsonObject sent;
    panel.setHistoryHandler([&](const QJsonObject& session, const QString&, int, RemoteAgentPanel::Completion done) {
        panel.receivePayload(session,"history_page",{{"ok",true},{"messages",QJsonArray{}}});
        done({});
    });
    setBusinessCommandHandler(panel,[&](const QJsonObject&, const QJsonObject& payload, RemoteAgentPanel::Completion done) {
        sent = payload;
        done({});
    });
    panel.show();
    panel.openSession(remote);
    auto* edit = panel.findChild<QTextEdit*>("remoteAgentComposer");
    auto* send = panel.findChild<QPushButton*>("remoteAgentSendButton");
    QVERIFY(edit && send);
    QImage image(156, 94, QImage::Format_RGB32);
    for (const auto color : {Qt::darkCyan, Qt::blue}) {
        image.fill(color);
        QApplication::clipboard()->setImage(image);
        edit->paste();
    }
    auto* strip = panel.findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(strip && strip->isVisible() && send->isEnabled());
    QVERIFY(strip->mapTo(&panel,QPoint()).y() < edit->mapTo(&panel,QPoint()).y());
    const auto previews = [strip] { return strip->findChildren<QLabel*>("draftImageThumbnail"); };
    QTRY_COMPARE(previews().size(), 2);
    QTRY_VERIFY(!previews().first()->pixmap().isNull());
    QTRY_VERIFY(!previews().last()->pixmap().isNull());
    const auto path = qEnvironmentVariable("MAICHAT_REMOTE_DRAFT_CAPTURE");
    if (!path.isEmpty()) QVERIFY(panel.grab().save(path));
    edit->setPlainText("draft A");
    panel.openSession(other);
    QTRY_VERIFY(!strip->isVisible());
    QFile file(home.filePath("notes.pdf"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write("%PDF-") > 0);
    file.close();
    auto* mime = new QMimeData;
    mime->setUrls({QUrl::fromLocalFile(file.fileName())});
    QApplication::clipboard()->setMimeData(mime);
    edit->paste();
    auto* card = strip->findChild<QLabel*>("draftFileThumbnail");
    QVERIFY(card && card->isVisible() && card->text() == "notes.pdf");
    QVERIFY(card->findChild<QLabel*>("draftFileSize"));
    QVERIFY(edit->toPlainText().isEmpty());
    if (!path.isEmpty()) QVERIFY(panel.grab().save(path + ".file.png"));
    auto* removeFile = card->findChild<QPushButton*>("removeDraftFile");
    QVERIFY(removeFile);
    removeFile->click();
    QVERIFY(!strip->isVisible() && file.exists());
    panel.openSession(remote);
    QTRY_VERIFY(strip->isVisible() && previews().size() == 2);
    QTRY_VERIFY(!previews().first()->pixmap().isNull());
    auto* remove = previews().first()->findChild<QPushButton*>("removeDraftImage");
    QVERIFY(remove && remove->isVisible());
    QTest::mouseClick(remove, Qt::LeftButton);
    QTRY_COMPARE(previews().size(), 1);
    QTRY_VERIFY(!previews().first()->pixmap().isNull());
    QCOMPARE(previews().first()->pixmap().toImage().pixelColor(10,10), QColor(Qt::blue));
    QCOMPARE(edit->toPlainText(), QString("draft A"));
    QTest::mouseClick(send, Qt::LeftButton);
    QTRY_COMPARE(sent["local_files"].toArray().size(),1);
    QVERIFY(!strip->isVisible());
    QCOMPARE(sent["text"].toString(), QString("draft A"));
}

void DesktopSessionSyncHostTest::remotePanelRoutesAttachmentLinkToVerifiedDownload() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QString id = QStringLiteral("123e4567-e89b-42d3-a456-426614174000");
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("login_phone")},
                             {QStringLiteral("online"), true}};
    panel.setHistoryHandler([&](const QJsonObject& owner, const QString&, int, RemoteAgentPanel::Completion completion) {
        panel.receivePayload(
            owner, QStringLiteral("history_page"),
            {{QStringLiteral("ok"), true},
             {QStringLiteral("messages"),
              QJsonArray{
                  QJsonObject{{QStringLiteral("id"), QStringLiteral("msg_attached")},
                              {QStringLiteral("role"), QStringLiteral("user")},
                              {QStringLiteral("parts"),
                               QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("file")},
                                                      {QStringLiteral("attachment_id"), id},
                                                      {QStringLiteral("name"), QStringLiteral("notes.pdf")}}}}}}}});
        completion({});
    });
    QString requested;
    panel.setDownloadHandler(
        [&](const QJsonObject& session, const QString& attachment, RemoteAgentPanel::DownloadCompletion completion) {
            QCOMPARE(session["login_session_id"], remote["login_session_id"]);
            requested = attachment;
            completion({}, QStringLiteral("隔离测试无下载文件"));
        });
    panel.show();
    panel.openSession(remote);
    // File fragments now use the same attachment button as local messages.
    // A failed download must retry the same attachment with its original owner.
    auto* button = panel.findChild<QPushButton*>("messageFileButton");
    QVERIFY(button && button->text().contains("notes.pdf") && button->text().contains("加载失败"));
    QCOMPARE(requested, id);
    requested.clear();
    button->click();
    QCOMPARE(requested, id);
    QWidget* row = button;
    while (row && !row->property("logicalMessageId").isValid()) row = row->parentWidget();
    QVERIFY(row);
    QCOMPARE(row->property("logicalMessageId").toString(), QStringLiteral("msg_attached"));
    QVERIFY(row->toolTip().contains(QStringLiteral("隔离测试")));
}

void DesktopSessionSyncHostTest::remotePanelDoesNotRepeatPendingHistory() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone_login")},
                             {QStringLiteral("online"), true}};
    int requests = 0;
    panel.setHistoryHandler(
        [&](const QJsonObject&, const QString&, int limit, RemoteAgentPanel::Completion completion) {
            ++requests;
            QCOMPARE(limit, 8);
            completion({});
        });
    panel.show();
    panel.openSession(remote);
    QCOMPARE(requests, 1);
    QTest::qWait(5500);
    QCOMPARE(requests, 1);
}

// The timeline hosts independent text controls. Reading its own selection
// skips them, so check the mounted Markdown bodies in their actual order.
static QString selectedToolTranscriptText(MarkdownView* view, bool select) {
    QStringList pieces;
    for (auto* row : view->orderedWidgets()) {
        for (auto* body : row->findChildren<MarkdownLabel*>("messageMarkdownView")) {
            if (select) body->selectAll();
            if (!body->selectedText().isEmpty()) pieces.append(body->selectedText());
        }
    }
    return pieces.join(QLatin1Char('\n'));
}

// Production requests history through the shared top-edge gesture. A page
// must echo its actual request owner, including the local generation marker.
static void requestPreviousRemotePage(MarkdownView* view) {
    auto* viewport = view->viewport();
    view->verticalScrollBar()->setValue(0);
    const QPointF center(viewport->rect().center());
    QWheelEvent event(center, viewport->mapToGlobal(center.toPoint()), {}, QPoint(0, 120),
                      Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(viewport, &event);
    QCoreApplication::processEvents();
}

void DesktopSessionSyncHostTest::remotePanelKeepsCompleteHistoryAcrossEightMessagePages() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_owned_pages")},
                             {QStringLiteral("device_slot"), QStringLiteral("windows")},
                             {QStringLiteral("login_session_id"), QStringLiteral("owned_login")},
                             {QStringLiteral("online"), true}};
    QList<int> limits;
    QStringList cursors;
    panel.setHistoryHandler([&](const QJsonObject& requestOwner, const QString& before, int limit,
                                RemoteAgentPanel::Completion completion) {
        limits.append(limit);
        cursors.append(before);
        QJsonArray page;
        // Keep the ordinary keyset contract: every returned message is complete,
        // and the last ID continues at the next older page without gaps.
        for (int index = 17; index >= 1 && page.size() < limit; --index) {
            const QString id = QStringLiteral("msg_%1").arg(index, 3, 10, QLatin1Char('0'));
            if (!before.isEmpty() && id >= before) continue;
            page.append(QJsonObject{{QStringLiteral("id"), id},
                                     {QStringLiteral("role"), QStringLiteral("assistant")},
                                     {QStringLiteral("completed"), index},
                                     {QStringLiteral("parts"), QJsonArray{QJsonObject{
                                         {QStringLiteral("id"), QStringLiteral("part_%1").arg(index)},
                                         {QStringLiteral("kind"), QStringLiteral("text")},
                                         {QStringLiteral("text"), QStringLiteral("Owned final report %1").arg(index)}}}}});
        }
        panel.receivePayload(requestOwner, QStringLiteral("history_page"),
                             {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), page}});
        completion({});
    });
    panel.show();
    panel.openSession(remote);
    QCOMPARE(limits, QList<int>{8});
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript);
    requestPreviousRemotePage(transcript);
    QTRY_COMPARE(limits, (QList<int>{8, 8}));
    requestPreviousRemotePage(transcript);
    QTRY_COMPARE(limits, (QList<int>{8, 8, 8}));
    QCOMPARE(cursors, (QStringList{QString(), QStringLiteral("msg_010"), QStringLiteral("msg_002")}));
    requestPreviousRemotePage(transcript);
    QCOMPARE(limits.size(), 3);
    for (int index = 1; index <= 17; ++index)
        QVERIFY(transcript->contains(QStringLiteral("msg_%1").arg(index, 3, 10, QLatin1Char('0'))));
}

void DesktopSessionSyncHostTest::remotePanelReconcilesAfterReconnect() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone_login")},
                             {QStringLiteral("online"), true}};
    QList<int> limits;
    // Return the exact requested owner, including its local history generation.
    // Reusing the original catalog entry simulates a stale page after reconnect.
    panel.setHistoryHandler([&](const QJsonObject& requestOwner, const QString&, int limit,
                                RemoteAgentPanel::Completion completion) {
        limits.append(limit);
        QJsonArray messages;
        if (limits.size() > 1) {
            messages.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("msg_assistant")},
                {QStringLiteral("role"), QStringLiteral("assistant")},
                {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                                 {QStringLiteral("text"), QStringLiteral("收到")}}}}});
            messages.append(QJsonObject{
                {QStringLiteral("id"), QStringLiteral("msg_user")},
                {QStringLiteral("role"), QStringLiteral("user")},
                {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                                 {QStringLiteral("text"), QStringLiteral("你好")}}}}});
        }
        panel.receivePayload(requestOwner, QStringLiteral("history_page"),
                             {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), messages}});
        completion({});
    });
    panel.show();
    panel.openSession(remote);
    QCOMPARE(limits, QList<int>{8});
    QJsonObject offline = remote;
    offline.insert(QStringLiteral("online"), false);
    panel.updateSession(offline);
    panel.updateSession(remote);
    QCOMPARE(limits, (QList<int>{8, 8}));
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript != nullptr);
    QVERIFY(transcript->contains(QStringLiteral("msg_user")));
    if (qEnvironmentVariableIsSet("MAICHAT_REMOTE_PAIR_CAPTURE"))
        QVERIFY(panel.grab().save(qEnvironmentVariable("MAICHAT_REMOTE_PAIR_CAPTURE")));
}

void DesktopSessionSyncHostTest::remotePanelKeepsOwnPromptWhenRoomBroadcastsCanonicalMessage() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone_login")},
                             {QStringLiteral("online"), true}};
    QList<int> limits;
    QString requestId;
    panel.setHistoryHandler(
        [&](const QJsonObject&, const QString&, int limit, RemoteAgentPanel::Completion completion) {
            limits.append(limit);
            panel.receivePayload(remote, QStringLiteral("history_page"),
                                 {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{}}});
            completion({});
        });
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& payload, RemoteAgentPanel::Completion completion) {
            requestId = payload.value(QStringLiteral("requestId")).toString();
            completion({});
        });
    panel.show();
    panel.openSession(remote);
    QCOMPARE(limits, QList<int>{8});
    auto* composer = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* send = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentSendButton"));
    QVERIFY(composer && send);
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript);
    composer->setPlainText(QStringLiteral("你好"));
    QTest::mouseClick(send, Qt::LeftButton);
    QCOMPARE(transcript->itemCount(), 1);
    QCOMPARE(composer->toPlainText(), QString());
    panel.receivePayload(
        remote, QStringLiteral("event"),
        {{QStringLiteral("type"), QStringLiteral("command_result")},
         {QStringLiteral("request_id"), requestId},
         {QStringLiteral("result"),
          QJsonObject{{QStringLiteral("ok"), true}, {QStringLiteral("user_message_id"), QStringLiteral("msg_user")}}}});
    QVERIFY(transcript->contains(QStringLiteral("msg_user")));
    QCOMPARE(transcript->itemCount(), 2);  // The second item is the pending assistant indicator.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QJsonObject user{
        {QStringLiteral("id"), QStringLiteral("msg_user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("created"), double(now)},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), QStringLiteral("你好")}}}}};
    const QJsonObject assistant{
        {QStringLiteral("id"), QStringLiteral("msg_assistant")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), double(now + 1)},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), QStringLiteral("收到")}}}}};
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{assistant, user}}});
    QCOMPARE(limits, QList<int>{8});
    QCOMPARE(transcript->itemCount(), 2);
    QVERIFY(transcript->contains(QStringLiteral("msg_user")));
    QVERIFY(transcript->contains(QStringLiteral("msg_assistant")));
}

void DesktopSessionSyncHostTest::remotePanelPushCanArriveBeforeInitialPage() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                             {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone_login")},
                             {QStringLiteral("online"), true}};
    QList<int> limits;
    QJsonObject requested;
    panel.setHistoryHandler(
        [&](const QJsonObject& requestOwner, const QString&, int limit, RemoteAgentPanel::Completion completion) {
            requested = requestOwner;
            Q_UNUSED(completion);
            limits.append(limit);
        });
    panel.show();
    panel.openSession(remote);
    QCOMPARE(limits, QList<int>{8});
    const QJsonObject user{
        {QStringLiteral("id"), QStringLiteral("msg_user")},
        {QStringLiteral("role"), QStringLiteral("user")},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), QStringLiteral("你好")}}}}};
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{user}}});
    auto* transcript = panel.findChild<MarkdownView*>();
    QVERIFY(transcript && transcript->contains(QStringLiteral("msg_user")));
    panel.receivePayload(remote, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{user}}});
    QCOMPARE(transcript->itemCount(), 1);
    const QJsonObject older{
        {QStringLiteral("id"), QStringLiteral("msg_older")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                         {QStringLiteral("text"), QStringLiteral("旧消息")}}}}};
    panel.receivePayload(requested, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{older}}});
    QCOMPARE(limits, QList<int>{8});
    QCOMPARE(transcript->itemCount(), 2);
    QVERIFY(transcript->contains(QStringLiteral("msg_older")));
    QVERIFY(transcript->contains(QStringLiteral("msg_user")));
}

void DesktopSessionSyncHostTest::sessionListKeepsLocalAndRemoteSelectionsSeparate() {
    AgentController::ModelConfig model;
    AgentController controller(model, {});
    const QString local = controller.createSession({}, QStringLiteral("本地会话"));
    QVERIFY(!local.isEmpty());
    AgentSessionList sessions(controller);
    sessions.resize(300, 500);
    sessions.setRemoteSessions(
        QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("ses_remote")},
                               {QStringLiteral("title"), QStringLiteral("远端会话")},
                               {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                               {QStringLiteral("device_name"), QStringLiteral("iPhone 14 Pro Max")},
                               {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                               {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                               {QStringLiteral("online"), true}}});
    sessions.show();
    auto* list = sessions.findChild<QListWidget*>();
    QVERIFY(list != nullptr);
    QCOMPARE(list->count(), 4);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("这台")));
    QVERIFY(list->item(2)->text().contains(QStringLiteral("iPhone 14 Pro Max")));
    QSignalSpy localSelection(&sessions, &AgentSessionList::selected);
    QSignalSpy remoteSelection(&sessions, &AgentSessionList::remoteSelected);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(2)).center());
    QCOMPARE(remoteSelection.size(), 0);
    QCOMPARE(list->count(), 3);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(2)).center());
    QCOMPARE(list->count(), 4);
    if (qEnvironmentVariableIsSet("MAICHAT_SESSION_GROUP_SCREENSHOT"))
        QVERIFY(sessions.grab().save(qEnvironmentVariable("MAICHAT_SESSION_GROUP_SCREENSHOT")));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(3)).center());
    QCOMPARE(remoteSelection.size(), 1);
    QCOMPARE(localSelection.size(), 0);
    QCOMPARE(remoteSelection.takeFirst().first().toJsonObject().value(QStringLiteral("id")).toString(),
             QStringLiteral("ses_remote"));
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(1)).center());
    QCOMPARE(localSelection.size(), 1);
    QCOMPARE(localSelection.takeFirst().first().toString(), local);
}

void DesktopSessionSyncHostTest::sessionListSeparatesDevicesWithTheSameModel() {
    AgentController controller(AgentController::ModelConfig{}, {});
    AgentSessionList sessions(controller);
    QJsonArray remote;
    for (const QString& id : {QStringLiteral("phone_one"), QStringLiteral("phone_two")}) {
        remote.append(QJsonObject{{QStringLiteral("id"), id},
                                  {QStringLiteral("title"), QStringLiteral("同型号会话")},
                                  {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                                  {QStringLiteral("device_name"), QStringLiteral("iPhone 14 Pro Max")},
                                  {QStringLiteral("device_id"), id},
                                  {QStringLiteral("login_session_id"), QStringLiteral("login_phone")},
                                  {QStringLiteral("online"), true}});
    }
    sessions.setRemoteSessions(remote);
    sessions.show();
    auto* list = sessions.findChild<QListWidget*>();
    QVERIFY(list);
    QCOMPARE(list->count(), 5);
    QVERIFY(list->item(0)->text().contains(QStringLiteral("这台")));
    QVERIFY(list->item(1)->text().contains(QStringLiteral("设备 1")));
    QVERIFY(list->item(3)->text().contains(QStringLiteral("设备 2")));
}

void DesktopSessionSyncHostTest::remoteQuestionUsesNormalComposerAndExplicitAnswerReceipt() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    const QString file = spool.filePath(QStringLiteral("outbox.json"));
    RemoteAgentPanel panel(nullptr, file);
    panel.resize(900, 650);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_question_owner")},
                            {QStringLiteral("device_slot"), QStringLiteral("ios_question")},
                            {QStringLiteral("login_session_id"), QStringLiteral("question_login")},
                            {QStringLiteral("busy"), true},
                            {QStringLiteral("online"), true}};
    const QJsonObject question{
        {QStringLiteral("id"), QStringLiteral("qst_remote_fixture")},
        {QStringLiteral("sessionId"), owner.value(QStringLiteral("id"))},
        {QStringLiteral("messageId"), QStringLiteral("msg_question_fixture")},
        {QStringLiteral("partId"), QStringLiteral("part_question_fixture")},
        {QStringLiteral("asked"), 1000},
        {QStringLiteral("question"), QStringLiteral("Which fixture should continue?")},
        {QStringLiteral("options"), QJsonArray{QStringLiteral("Option A"), QStringLiteral("Option B")}}};
    QList<QJsonObject> commands;
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            commands.append(action);
            completion({});
        });
    panel.openSession(owner);
    panel.show();
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("messages"), QJsonArray{}},
                          {QStringLiteral("questions"), QJsonArray{question}}});
    QVERIFY(panel.findChildren<QLineEdit*>().isEmpty());
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(editor && view);
    QVERIFY(!view->contains(QStringLiteral("remote-thinking")));
    // MarkdownView skips embedded widgets in its selection. Select each
    // actual message body, excluding retired rows waiting for deleteLater.
    const auto selectedBodyText = [view] {
        QStringList pieces;
        for (auto* row : view->orderedWidgets()) {
            for (auto* body : row->findChildren<MarkdownLabel*>(QStringLiteral("messageMarkdownView"))) {
                body->selectAll();
                pieces.append(body->selectedText());
                body->clearSelection();
            }
        }
        return pieces.join(QLatin1Char('\n'));
    };
    QVERIFY(selectedBodyText().contains(QStringLiteral("Which fixture should continue?")));
    QVERIFY(selectedBodyText().contains(QStringLiteral("Option A")));
    editor->setPlainText(QStringLiteral("Use Option A"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(commands.size(), 1);  // A question does not require a parent turn ID.
    QCOMPARE(commands.first().value(QStringLiteral("action")).toString(), QStringLiteral("answer"));
    QCOMPARE(commands.first().value(QStringLiteral("id")).toString(), question.value(QStringLiteral("id")).toString());
    QCOMPARE(editor->toPlainText(), QString());
    const QString request = commands.first().value(QStringLiteral("requestId")).toString();
    QVERIFY(!request.isEmpty());
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("type"), QStringLiteral("command_result")},
                          {QStringLiteral("command_id"), request},
                          {QStringLiteral("result"),
                           QJsonObject{{QStringLiteral("ok"), true},
                                       {QStringLiteral("question_id"), question.value(QStringLiteral("id"))}}}});
    QFile saved(file);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QVERIFY(QJsonDocument::fromJson(saved.readAll()).object().value(QStringLiteral("outbox")).toArray().isEmpty());
    saved.close();  // Windows QSaveFile must be able to atomically replace this private outbox on the next send.
    QCOMPARE(selectedBodyText().count(QStringLiteral("Use Option A")), 1);  // ACK precedes canonical output.

    const QJsonObject input{{QStringLiteral("question"), question.value(QStringLiteral("question"))},
                            {QStringLiteral("options"), question.value(QStringLiteral("options"))}};
    const QJsonObject part{
        {QStringLiteral("id"), question.value(QStringLiteral("partId"))},
        {QStringLiteral("kind"), QStringLiteral("tool")},
        {QStringLiteral("tool"), QStringLiteral("question")},
        {QStringLiteral("input"), QString::fromUtf8(QJsonDocument(input).toJson(QJsonDocument::Compact))},
        {QStringLiteral("state"), QStringLiteral("completed")},
        {QStringLiteral("output"), QStringLiteral("Use Option A")}};
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("questions"), QJsonArray{}},
                          {QStringLiteral("messages"),
                           QJsonArray{QJsonObject{{QStringLiteral("id"), question.value(QStringLiteral("messageId"))},
                                                  {QStringLiteral("role"), QStringLiteral("assistant")},
                                                  {QStringLiteral("created"), 1000},
                                                  {QStringLiteral("parts"), QJsonArray{part}}}}}});
    QCOMPARE(selectedBodyText().count(QStringLiteral("Use Option A")), 1);
    QVERIFY(view->contains(QStringLiteral("remote-answer:part_question_fixture")));
    QJsonObject running = owner;
    running.insert(QStringLiteral("turnId"), QStringLiteral("msg_parent_turn"));
    panel.updateSession(running);
    editor->setPlainText(QStringLiteral("Keep the next normal instruction"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(commands.size(), 2);
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("prompt"));
    QVERIFY(!commands.last().contains(QStringLiteral("turnId")));
    QVERIFY(!commands.last().value(QStringLiteral("requestId")).toString().isEmpty());
    int visibleThinkingIndicators = 0;
    for (QLabel* label : panel.findChildren<QLabel*>(QStringLiteral("remoteThinkingIndicator")))
        if (label->isVisible()) ++visibleThinkingIndicators;
    QVERIFY2(visibleThinkingIndicators <= 1, "Retired indicators must be hidden before deferred widget destruction");
    view->clearSelection();
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("MAICHAT_REMOTE_QUESTION_CAPTURE"))
        QVERIFY(panel.grab().save(qEnvironmentVariable("MAICHAT_REMOTE_QUESTION_CAPTURE")));
}

void DesktopSessionSyncHostTest::remoteQuestionProjectionKeepsRootCursorAndStableDisplayRows() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(900, 650);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_root_projection")},
                            {QStringLiteral("device_slot"), QStringLiteral("mac_projection")},
                            {QStringLiteral("login_session_id"), QStringLiteral("projection_login")},
                            {QStringLiteral("online"), true}};
    QStringList cursors;
    QJsonObject requested;
    panel.setHistoryHandler(
        [&](const QJsonObject& requestOwner, const QString& before, int, RemoteAgentPanel::Completion completion) {
            requested = requestOwner;
            cursors.append(before);
            completion({});
        });
    panel.openSession(owner);
    QJsonArray messages;
    for (int index = 9; index >= 0; --index)
        messages.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("msg_root_%1").arg(index, 2, 10, QLatin1Char('0'))},
            {QStringLiteral("role"), QStringLiteral("assistant")},
            {QStringLiteral("created"), 2000 + index},
            {QStringLiteral("parts"),
             QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                    {QStringLiteral("text"), QStringLiteral("Root fixture %1").arg(index)}}}}});
    const QString input = QString::fromUtf8(
        QJsonDocument(
            QJsonObject{{QStringLiteral("question"), QStringLiteral("Child fixture question")},
                        {QStringLiteral("options"), QJsonArray{QStringLiteral("Continue"), QStringLiteral("Wait")}}})
            .toJson(QJsonDocument::Compact));
    const QJsonObject projection{
        {QStringLiteral("id"), QStringLiteral("msg_aaa_child")},
        {QStringLiteral("sessionId"), QStringLiteral("ses_child")},
        {QStringLiteral("questionProjection"), true},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 2005},
        {QStringLiteral("parts"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("part_child_question")},
                                                         {QStringLiteral("kind"), QStringLiteral("tool")},
                                                         {QStringLiteral("tool"), QStringLiteral("question")},
                                                         {QStringLiteral("input"), input},
                                                         {QStringLiteral("state"), QStringLiteral("running")}}}}};
    const QJsonObject page{{QStringLiteral("ok"), true},
                           {QStringLiteral("messages"), messages},
                           {QStringLiteral("questionMessages"), QJsonArray{projection}},
                           {QStringLiteral("questions"), QJsonArray{}}};
    panel.receivePayload(requested, QStringLiteral("history_page"), page);
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(view->contains(QStringLiteral("remote-question:part_child_question")));
    const QString before = selectedToolTranscriptText(view, true);
    QVERIFY(before.contains(QStringLiteral("Child fixture question")));
    panel.receivePayload(owner, QStringLiteral("event"), page);
    QCOMPARE(selectedToolTranscriptText(view, false), before);  // Identical snapshots retain the selected row objects.
    requestPreviousRemotePage(view);
    QTRY_COMPARE(cursors.size(), 2);
    QCOMPARE(cursors.last(), QStringLiteral("msg_root_00"));
}

void DesktopSessionSyncHostTest::remoteRejectedQuestionRecoveryKeepsItsQuestionBinding() {
    QTemporaryDir spool;
    const QString file = spool.filePath(QStringLiteral("outbox.json"));
    RemoteAgentPanel panel(nullptr, file);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_recovery")},
                            {QStringLiteral("device_slot"), QStringLiteral("mac_recovery")},
                            {QStringLiteral("login_session_id"), QStringLiteral("recovery_login")},
                            {QStringLiteral("online"), true}};
    QList<QJsonObject> commands;
    setBusinessCommandHandler(panel,
        [&](const QJsonObject&, const QJsonObject& action, RemoteAgentPanel::Completion completion) {
            commands.append(action);
            completion({});
            if (action.value(QStringLiteral("action")) == QStringLiteral("answer"))
                panel.receivePayload(
                    owner, QStringLiteral("event"),
                    {{QStringLiteral("type"), QStringLiteral("command_result")},
                     {QStringLiteral("command_id"), action.value(QStringLiteral("requestId"))},
                     {QStringLiteral("result"),
                      QJsonObject{{QStringLiteral("ok"), false},
                                  {QStringLiteral("error"), QStringLiteral("question is no longer pending")}}}});
        });
    panel.openSession(owner);
    panel.receivePayload(
        owner, QStringLiteral("event"),
        {{QStringLiteral("ok"), true},
         {QStringLiteral("questions"),
          QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("qst_expired")},
                                 {QStringLiteral("partId"), QStringLiteral("part_expired")},
                                 {QStringLiteral("question"), QStringLiteral("Continue the fixture?")}}}}});
    auto* editor = panel.findChild<QTextEdit*>(QStringLiteral("remoteAgentComposer"));
    auto* recover = panel.findChild<QPushButton*>(QStringLiteral("remoteAgentRecoverDraftButton"));
    QVERIFY(editor && recover);
    editor->setPlainText(QStringLiteral("Original answer"));
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(commands.size(), 1);
    QCOMPARE(editor->toPlainText(), QString());  // Rejection retains the failed answer outbox, without auto downgrade.
    recover->click();
    QCOMPARE(editor->toPlainText(), QStringLiteral("Original answer"));
    {
        QFile saved(file);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        const QJsonObject state = QJsonDocument::fromJson(saved.readAll()).object();
        const QJsonObject drafts = state.value(QStringLiteral("drafts")).toObject();
        QVERIFY(!drafts.isEmpty());
        const QJsonObject draft = drafts.value(QStringLiteral("mac_recovery:recovery_login:ses_recovery")).toObject();
        QCOMPARE(draft.value(QStringLiteral("answer_question")).toObject().value(QStringLiteral("id")).toString(),
                 QStringLiteral("qst_expired"));
    }
    QTest::keyClick(editor, Qt::Key_Return);
    QCOMPARE(commands.size(), 2);
    QCOMPARE(commands.last().value(QStringLiteral("action")).toString(), QStringLiteral("answer"));
    QCOMPARE(commands.last().value(QStringLiteral("id")).toString(), QStringLiteral("qst_expired"));
}

void DesktopSessionSyncHostTest::remoteQuestionPartsInterleaveWithLaterParentProgress() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 700);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_interleaving")},
                            {QStringLiteral("device_slot"), QStringLiteral("ios_interleaving")},
                            {QStringLiteral("login_session_id"), QStringLiteral("interleaving_login")},
                            {QStringLiteral("online"), true}};
    panel.openSession(owner);
    const QJsonObject parent{
        {QStringLiteral("id"), QStringLiteral("msg_parent_interleave")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 1000},
        {QStringLiteral("parts"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("part_before")},
                                {QStringLiteral("created"), 1001},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("Parent before question")}},
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("part_after")},
                                {QStringLiteral("created"), 1003},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("Parent after question")}}}}};
    const QString input = QString::fromUtf8(
        QJsonDocument(
            QJsonObject{{QStringLiteral("question"), QStringLiteral("Child asks in the middle")},
                        {QStringLiteral("options"), QJsonArray{QStringLiteral("Keep going"), QStringLiteral("Wait")}}})
            .toJson(QJsonDocument::Compact));
    const QJsonObject child{
        {QStringLiteral("id"), QStringLiteral("msg_child_interleave")},
        {QStringLiteral("sessionId"), QStringLiteral("ses_child_interleave")},
        {QStringLiteral("questionProjection"), true},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 1000},
        {QStringLiteral("parts"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("part_middle")},
                                {QStringLiteral("created"), 1002},
                                {QStringLiteral("kind"), QStringLiteral("tool")},
                                {QStringLiteral("tool"), QStringLiteral("question")},
                                {QStringLiteral("input"), input},
                                {QStringLiteral("state"), QStringLiteral("completed")},
                                {QStringLiteral("output"), QStringLiteral("Answer stays with its question")}}}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("messages"), QJsonArray{parent}},
                          {QStringLiteral("questionMessages"), QJsonArray{child}},
                          {QStringLiteral("questions"), QJsonArray{}}});
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const QString text = selectedToolTranscriptText(view, true);
    const int before = text.indexOf(QStringLiteral("Parent before question"));
    const int question = text.indexOf(QStringLiteral("Child asks in the middle"));
    const int answer = text.indexOf(QStringLiteral("Answer stays with its question"));
    const int after = text.indexOf(QStringLiteral("Parent after question"));
    QVERIFY(before >= 0 && question > before && answer > question && after > answer);
    QVERIFY(!text.contains(QStringLiteral("正在思考")));
    for (auto* body : view->findChildren<MarkdownLabel*>("messageMarkdownView")) body->clearSelection();
    QCoreApplication::processEvents();
    if (qEnvironmentVariableIsSet("MAICHAT_REMOTE_QUESTION_ORDER_CAPTURE"))
        QVERIFY(panel.grab().save(qEnvironmentVariable("MAICHAT_REMOTE_QUESTION_ORDER_CAPTURE")));
}

void DesktopSessionSyncHostTest::remoteOldOwnerUpdatesStayOutsideRootHistoryCursor() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_window_update")},
                            {QStringLiteral("device_slot"), QStringLiteral("ios_window_update")},
                            {QStringLiteral("login_session_id"), QStringLiteral("window_login")},
                            {QStringLiteral("online"), true}};
    QStringList cursors;
    QJsonObject requested;
    panel.setHistoryHandler(
        [&](const QJsonObject& requestOwner, const QString& before, int, RemoteAgentPanel::Completion completion) {
            requested = requestOwner;
            cursors.append(before);
            completion({});
        });
    panel.openSession(owner);
    QJsonArray messages;
    for (int index = 9; index >= 0; --index)
        messages.append(QJsonObject{
            {QStringLiteral("id"), QStringLiteral("msg_window_%1").arg(index, 2, 10, QLatin1Char('0'))},
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("created"), 2000 + index},
            {QStringLiteral("parts"),
             QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                    {QStringLiteral("text"), QStringLiteral("Recent user %1").arg(index)}}}}});
    panel.receivePayload(requested, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), messages}});
    const QJsonObject oldOwner{
        {QStringLiteral("id"), QStringLiteral("msg_aaa_old_owner")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 500},
        {QStringLiteral("parts"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("part_old")},
                                {QStringLiteral("created"), 501},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("Older half stays paged out")}},
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("part_new")},
                                {QStringLiteral("created"), 2012},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("New progress from old owner")}}}}};
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{oldOwner}}});
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    selectedToolTranscriptText(view, true);
    QVERIFY(selectedToolTranscriptText(view, false).contains(QStringLiteral("New progress from old owner")));
    QVERIFY(!selectedToolTranscriptText(view, false).contains(QStringLiteral("Older half stays paged out")));
    requestPreviousRemotePage(view);
    QTRY_COMPARE(cursors.size(), 2);
    QCOMPARE(cursors.last(), QStringLiteral("msg_window_00"));
    panel.receivePayload(requested, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{oldOwner}}});
    selectedToolTranscriptText(view, true);
    QCOMPARE(selectedToolTranscriptText(view, false).count(QStringLiteral("New progress from old owner")), 1);
    QCOMPARE(selectedToolTranscriptText(view, false).count(QStringLiteral("Older half stays paged out")), 1);
}

void DesktopSessionSyncHostTest::remoteConnectorUsesExternalToolLabels() {
    QTemporaryDir spool;
    QVERIFY(spool.isValid());
    RemoteAgentPanel panel(nullptr, spool.filePath("external.json"));
    panel.resize(940, 780);
    const auto owner = modelOwner("hcx_owned_connector");
    panel.show();
    panel.openSession(owner);
    const auto message = [](QString id, QString tool, int created) {
        const QJsonObject item{{"id",id},{"kind","tool"},{"tool",tool},{"state","completed"}};
        return QJsonObject{{"id",id},{"role","assistant"},{"turnId","turn"},{"created",created},
                           {"parts",QJsonArray{item}}};
    };
    QJsonArray rows{message("search", "webSearch", 1000), message("cmd", "commandExecution", 1001)};
    panel.receivePayload(owner, "history_page", {{"ok", true}, {"messages", rows}});
    QTRY_COMPARE(panel.findChildren<QFrame*>("remoteIMToolCard").size(), 1);
    auto* card = panel.findChild<QFrame*>("remoteIMToolCard");
    auto* summary = card->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(summary);
    QVERIFY2(summary->text().contains("工具调用 1 次 · Shell 执行 1 次 · 已完成"), qPrintable(summary->text()));
    QVERIFY(!summary->text().contains("内置"));
}

void DesktopSessionSyncHostTest::remoteNativeToolRunKeepsEachSource() {
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath("outbox.json"));
    panel.resize(940, 780);
    const auto owner = modelOwner("native-session");
    QList<QJsonObject> reads;
    setBusinessCommandHandler(panel, [&](const auto&, const auto& request, auto done) {
        if (request["action"] == "get_tool_detail") reads.append(request);
        done({});
    });
    panel.show();
    panel.openSession(owner);
    const QString revision(64, 'a');
    const auto message = [&](int n, QString turn, QString name) {
        const auto id = QString("cx%1").arg(n);
        QJsonObject part{{"id",id},{"kind","tool"},{"tool",name},{"state","completed"},
                         {"detailsAvailable",true},{"detailRevision",revision}};
        if (name.isEmpty()) part = {{"id",id},{"kind","text"},{"text","已核对任务。"}};
        return QJsonObject{{"id",id},{"role","assistant"},{"turnId",turn},{"created",1000+n},
                           {"parts",QJsonArray{part}}};
    };
    const auto show = [&](QJsonArray rows) {
        panel.receivePayload(owner,"history_page",{{"ok",true},{"messages",rows}});
        QCoreApplication::processEvents();
    };
    const auto capture = [&](QString tag) {
        const auto dir = qEnvironmentVariable("MAICHAT_REMOTE_TOOLS_CAPTURE_DIR");
        if (!dir.isEmpty()) QVERIFY(panel.grab().save(QDir(dir).filePath(tag + ".png")));
    };
    show({message(1,"turn","exec_command"),message(2,"turn","exec_command"),
          message(3,"turn","maichat_session_task_create"),message(4,"turn","maichat_session_task_list"),
          message(5,"turn",{})});
    capture("folded");
    const auto cards = panel.findChildren<QFrame*>("remoteIMToolCard");
    QCOMPARE(cards.size(), 1);
    auto* header = cards.front()->findChild<QPushButton*>("agentToolGroupDisclosure");
    QVERIFY(header && header->text().contains("Shell 执行 2 次") && header->text().contains("内置工具调用 2 次"));
    header->click();
    const auto members = cards.front()->findChildren<QPushButton*>("remoteAgentToolDisclosure");
    QCOMPARE(members.size(), 4);
    QVERIFY(reads.empty());
    members.last()->click();
    QTRY_COMPARE(reads.size(), 3);
    for (const auto& request : std::as_const(reads)) {
        QCOMPARE(request["messageId"].toString(), QString("cx4"));
        QCOMPARE(request["partId"].toString(), QString("cx4"));
        auto result = request;
        const QString text = request["field"] == "input" ? R"({"limit": 10})" :
                             request["field"] == "output" ? "已返回 1 个任务" : "";
        result.insert("ok",true);
        result.insert("sessionId",owner["id"]);
        result.insert("tool","maichat_session_task_list");
        result.insert("state","completed");
        result.insert("text",text);
        result.insert("sourceBytesRead",text.toUtf8().size());
        result.insert("totalBytes",text.toUtf8().size());
        result.insert("nextOffset",0);
        result.insert("hasMore",false);
        result.insert("textIsValidUtf8",true);
        deliverModelReceipt(panel,owner,request,result);
    }
    const auto hasOutput = [&] {
        for (auto* label : panel.findChildren<QLabel*>("remoteAgentToolFieldText"))
            if (label->isVisible() && label->text() == "已返回 1 个任务") return true;
        return false;
    };
    QTRY_VERIFY(hasOutput());
    QTest::qWait(180);
    capture("expanded");
    show({message(6,"turn","exec_command"),message(7,"next","exec_command")});
    QCOMPARE(panel.findChildren<QFrame*>("remoteIMToolCard").size(), 3);
    QVERIFY(hasOutput());

    // A later snapshot incorrectly attributes cx2 to cx1. The mounted
    // card rejects it; clicking its second member must still query cx2.
    auto changed = message(1, "turn", "exec_command");
    auto parts = changed["parts"].toArray();
    parts.append(message(2, "turn", "exec_command")["parts"].toArray().first());
    changed["parts"] = parts;
    panel.receivePayload(owner, "event", {{"ok",true},{"messages",QJsonArray{changed}}});
    QCoreApplication::processEvents();
    reads.clear();
    members.at(1)->click();
    QTRY_COMPARE(reads.size(), 3);
    for (const auto& request : std::as_const(reads)) {
        QCOMPARE(request["partId"].toString(), QString("cx2"));
        QCOMPARE(request["messageId"].toString(), QString("cx2"));
    }
}

void DesktopSessionSyncHostTest::remoteToolGroupsKeepMetadataOutsideOrdinaryText() {
    // Exercise the real remote transcript renderer using only an owner snapshot;
    // tools have no locally available arguments/results and must stay separate
    // from selectable answer text, with the same compact disclosure as local runs.
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 740);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_remote_tool_style")},
                           {QStringLiteral("device_slot"), QStringLiteral("remote_tool_owner")},
                           {QStringLiteral("login_session_id"), QStringLiteral("tool_style_login")},
                           {QStringLiteral("online"), true}};
    panel.openSession(owner);
    const auto textPart = [](const QString& id, const QString& text, int created) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("kind"), QStringLiteral("text")},
                           {QStringLiteral("created"), created},
                           {QStringLiteral("text"), text}};
    };
    const auto toolPart = [](const QString& id, const QString& tool, const QString& state, int created) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("kind"), QStringLiteral("tool")},
                           {QStringLiteral("created"), created},
                           {QStringLiteral("tool"), tool},
                           {QStringLiteral("state"), state}};
    };
    const QJsonObject message{
        {QStringLiteral("id"), QStringLiteral("msg_remote_tool_style")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 1000},
        {QStringLiteral("parts"),
         QJsonArray{textPart(QStringLiteral("part_style_a"), QStringLiteral("开始检查工作区。"), 1001),
                    toolPart(QStringLiteral("part_style_shell"), QStringLiteral("shell"), QStringLiteral("running"),
                             1002),
                    QJsonObject{{QStringLiteral("id"), QStringLiteral("part_private_reasoning")},
                                {QStringLiteral("kind"), QStringLiteral("reasoning")},
                                {QStringLiteral("created"), 1003},
                                {QStringLiteral("text"), QStringLiteral("Private reasoning must not become a row")}},
                    toolPart(QStringLiteral("part_style_search"), QStringLiteral("file_grep"),
                             QStringLiteral("completed"), 1004),
                    textPart(QStringLiteral("part_style_b"), QStringLiteral("工作区干净，继续核对分支。"), 1005),
                    toolPart(QStringLiteral("part_style_last"), QStringLiteral("shell"), QStringLiteral("completed"),
                             1006),
                    textPart(QStringLiteral("part_style_c"), QStringLiteral("分支已核对完成。"), 1007)}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto groups = panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard"));
    QCOMPARE(groups.size(), 2);
    QVERIFY(view->contains(QStringLiteral("remote-tool:msg_remote_tool_style") + QChar(0x1f) + QStringLiteral("part_style_shell")));
    QVERIFY(view->contains(QStringLiteral("remote-tool:msg_remote_tool_style") + QChar(0x1f) + QStringLiteral("part_style_last")));
    auto* first = groups.first()->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure"));
    auto* second = groups.last()->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(first && second);
    // Remote snapshots use the same built-in/shell counts as local groups;
    // classification changes metadata only, not the selectable answer text.
    QCOMPARE(first->text(), QStringLiteral("⌘  内置工具调用 1 次 · Shell 执行 1 次 · 运行中"));
    QCOMPARE(second->text(), QStringLiteral("⌘  Shell 执行 1 次 · 已完成"));
    QCOMPARE(first->font().pixelSize(), UiZoom::textPixels(UiZoom::TextRole::Metadata));
    QVERIFY(first->font().pixelSize() < UiZoom::textPixels(UiZoom::TextRole::Body));
    QTRY_VERIFY(first->palette().color(QPalette::ButtonText).lightness() > 100);
    // Run members are created lazily and carry identity on their own disclosures.
    for (auto* button : groups.first()->findChildren<QPushButton*>("remoteAgentToolDisclosure"))
        QVERIFY(!button->isVisibleTo(groups.first()));
    const QString capture = qEnvironmentVariable("MAICHAT_REMOTE_TOOLS_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QCoreApplication::processEvents();
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(panel.grab().save(QDir(capture).filePath(QStringLiteral("remote-tool-groups-collapsed.png"))));
    }
    first->click();
    const auto details = groups.first()->findChildren<QPushButton*>("remoteAgentToolDisclosure");
    QCOMPARE(details.size(), 2);
    for (auto* detail : details) QTRY_VERIFY(detail->isVisibleTo(groups.first()));
    QVERIFY(details.first()->text().contains(QStringLiteral("Shell")));
    QVERIFY(details.last()->text().contains(QStringLiteral("file_grep")));
    const QStringList rows{QStringLiteral("msg_remote_tool_style"),
                           QStringLiteral("remote-tool:msg_remote_tool_style") + QChar(0x1f) + QStringLiteral("part_style_shell"),
                           QStringLiteral("msg_remote_tool_style:segment:part_style_b"),
                           QStringLiteral("remote-tool:msg_remote_tool_style") + QChar(0x1f) + QStringLiteral("part_style_last"),
                           QStringLiteral("msg_remote_tool_style:segment:part_style_c")};
    for (int index = 0; index < rows.size(); ++index) {
        QVERIFY2(view->contains(rows[index]), qPrintable(rows[index]));
        if (index > 0) QVERIFY(view->itemRect(rows[index - 1]).bottom() <= view->itemRect(rows[index]).top());
    }
    const QString ordinaryText = selectedToolTranscriptText(view, true);
    const int firstText = ordinaryText.indexOf(QStringLiteral("开始检查工作区。"));
    const int secondText = ordinaryText.indexOf(QStringLiteral("工作区干净，继续核对分支。"));
    const int finalText = ordinaryText.indexOf(QStringLiteral("分支已核对完成。"));
    QVERIFY(firstText >= 0 && secondText > firstText && finalText > secondText);
    QVERIFY(!ordinaryText.contains(QStringLiteral("工具调用")));
    QVERIFY(!ordinaryText.contains(QStringLiteral("running")));
    QVERIFY(!ordinaryText.contains(QStringLiteral("completed")));
    QVERIFY(!ordinaryText.contains(QStringLiteral("Private reasoning")));
    view->clearSelection();
    QCoreApplication::processEvents();
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(panel.grab().save(QDir(capture).filePath(QStringLiteral("remote-tool-groups-expanded.png"))));
    }
}

void DesktopSessionSyncHostTest::remoteToolGroupsRetainExpandedObjectsDuringUpdatesAndPrepend() {
    // Streaming state and pagination may change geometry but cannot replace an
    // expanded tool group, discard its disclosure choice or move it to the tail.
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 740);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_tool_update")},
                           {QStringLiteral("device_slot"), QStringLiteral("tool_update_owner")},
                           {QStringLiteral("login_session_id"), QStringLiteral("tool_update_login")},
                           {QStringLiteral("online"), true}};
    panel.openSession(owner);
    QJsonObject tool{{QStringLiteral("id"), QStringLiteral("part_stable_tool")},
                     {QStringLiteral("kind"), QStringLiteral("tool")},
                     {QStringLiteral("created"), 1002},
                     {QStringLiteral("tool"), QStringLiteral("shell")},
                     {QStringLiteral("state"), QStringLiteral("running")}};
    const QJsonObject before{{QStringLiteral("id"), QStringLiteral("part_stable_before")},
                             {QStringLiteral("kind"), QStringLiteral("text")},
                             {QStringLiteral("created"), 1001},
                             {QStringLiteral("text"), QStringLiteral("准备检查工作区。")}};
    const QJsonObject after{{QStringLiteral("id"), QStringLiteral("part_stable_after")},
                            {QStringLiteral("kind"), QStringLiteral("text")},
                            {QStringLiteral("created"), 1003},
                            {QStringLiteral("text"), QStringLiteral("工作区检查完成。")}};
    QJsonObject message{{QStringLiteral("id"), QStringLiteral("msg_stable_tool")},
                         {QStringLiteral("role"), QStringLiteral("assistant")},
                         {QStringLiteral("created"), 1000},
                         {QStringLiteral("parts"), QJsonArray{before, tool, after}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto groups = panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard"));
    QCOMPARE(groups.size(), 1);
    QFrame* group = groups.first();
    auto* disclosure = group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(disclosure);
    disclosure->click();
    auto* detail = group->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(detail && detail->isVisibleTo(group));
    tool.insert(QStringLiteral("state"), QStringLiteral("completed"));
    message.insert(QStringLiteral("parts"), QJsonArray{before, tool, after});
    const QJsonObject update{{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}};
    panel.receivePayload(owner, QStringLiteral("event"), update);
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard")), groups);
    QCOMPARE(group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure")), disclosure);
    QVERIFY(disclosure->text().contains(QStringLiteral("已完成")));
    QVERIFY(detail->isVisibleTo(group));
    // Replayed state is a no-op for the selected answer and embedded widgets.
    const QString selected = selectedToolTranscriptText(view, true);
    QVERIFY(!selected.isEmpty());
    panel.receivePayload(owner, QStringLiteral("event"), update);
    QCOMPARE(selectedToolTranscriptText(view, false), selected);
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard")), groups);
    const QJsonObject older{{QStringLiteral("id"), QStringLiteral("msg_older_tool_history")},
                            {QStringLiteral("role"), QStringLiteral("assistant")},
                            {QStringLiteral("created"), 500},
                            {QStringLiteral("parts"),
                             QJsonArray{QJsonObject{{QStringLiteral("kind"), QStringLiteral("text")},
                                                    {QStringLiteral("text"), QStringLiteral("这是更早的会话记录。")}}}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{older}}});
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard")), groups);
    QCOMPARE(group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure")), disclosure);
    QVERIFY(detail->isVisibleTo(group));
    const QStringList rows{QStringLiteral("msg_older_tool_history"), QStringLiteral("msg_stable_tool"),
                           QStringLiteral("remote-tool:msg_stable_tool") + QChar(0x1f) + QStringLiteral("part_stable_tool"),
                           QStringLiteral("msg_stable_tool:segment:part_stable_after")};
    for (int index = 0; index < rows.size(); ++index) {
        QVERIFY(view->contains(rows[index]));
        if (index > 0) QVERIFY(view->itemRect(rows[index - 1]).bottom() <= view->itemRect(rows[index]).top());
    }
    const auto afterPrepend = selectedToolTranscriptText(view, true);
    QCOMPARE(afterPrepend.count(QStringLiteral("准备检查工作区。")), 1);
    QCOMPARE(afterPrepend.count(QStringLiteral("工作区检查完成。")), 1);
    view->clearSelection();
    QCoreApplication::processEvents();
    const QString capture = qEnvironmentVariable("MAICHAT_REMOTE_TOOLS_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(panel.grab().save(QDir(capture).filePath(QStringLiteral("remote-tool-groups-updated.png"))));
    }
    // A correction can join two formerly separate runs. Removing the obsolete
    // group must hide it in this event, before deferred deletion can run.
    QJsonObject lastTool = tool;
    lastTool.insert(QStringLiteral("id"), QStringLiteral("part_merge_tool"));
    lastTool.insert(QStringLiteral("created"), 1004);
    QJsonObject lastText = after;
    lastText.insert(QStringLiteral("id"), QStringLiteral("part_merge_after"));
    lastText.insert(QStringLiteral("created"), 1005);
    lastText.insert(QStringLiteral("text"), QStringLiteral("两项检查均已完成。"));
    message.insert(QStringLiteral("parts"), QJsonArray{before, tool, after, lastTool, lastText});
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    const auto splitGroups = panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard"));
    QCOMPARE(splitGroups.size(), 2);
    QFrame* obsoleteGroup = splitGroups.last();
    QVERIFY(obsoleteGroup != group);
    QTRY_VERIFY(obsoleteGroup->isVisible());
    message.insert(QStringLiteral("parts"), QJsonArray{before, tool, lastTool, lastText});
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    QVERIFY(!obsoleteGroup->isVisible());  // Deliberately no processEvents after the merge.
    QVERIFY(!view->contains(QStringLiteral("remote-tool:msg_stable_tool") + QChar(0x1f) + QStringLiteral("part_merge_tool")));
    QVERIFY(view->contains(QStringLiteral("remote-tool:msg_stable_tool") + QChar(0x1f) + QStringLiteral("part_stable_tool")));
    QCOMPARE(group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure")), disclosure);
    QVERIFY(detail->isVisibleTo(group));
}

void DesktopSessionSyncHostTest::remoteLegacyToolSnapshotsSplitAtQuestionsAndMediaWithoutLeakingDetails() {
    // Old snapshots do not have part IDs/timestamps. Array order still defines
    // the visible transcript; absent or future enum values cannot imply success,
    // and non-question tool internals must never surface in the remote viewer.
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 740);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_legacy_tool")},
                           {QStringLiteral("device_slot"), QStringLiteral("legacy_tool_owner")},
                           {QStringLiteral("login_session_id"), QStringLiteral("legacy_tool_login")},
                           {QStringLiteral("online"), true}};
    panel.openSession(owner);
    const QJsonObject first{{QStringLiteral("kind"), QStringLiteral("tool")},
                            {QStringLiteral("tool"), QStringLiteral("shell")},
                            {QStringLiteral("state"), QStringLiteral("future_tool_state")},
                            {QStringLiteral("input"), QStringLiteral("PRIVATE_COMMAND_TOKEN")},
                            {QStringLiteral("output"), QStringLiteral("PRIVATE_RESULT_TOKEN")}};
    const QJsonObject second{{QStringLiteral("kind"), QStringLiteral("tool")},
                             {QStringLiteral("tool"), QStringLiteral("file_grep")}};
    const QJsonObject third{{QStringLiteral("kind"), QStringLiteral("tool")},
                            {QStringLiteral("tool"), QStringLiteral("shell")},
                            {QStringLiteral("state"), QStringLiteral("completed")}};
    const QJsonObject question{
        {QStringLiteral("kind"), QStringLiteral("tool")},
        {QStringLiteral("tool"), QStringLiteral("question")},
        {QStringLiteral("state"), QStringLiteral("running")},
        {QStringLiteral("input"), QJsonObject{{QStringLiteral("question"), QStringLiteral("保留这份检查结果吗？")},
                                            {QStringLiteral("options"), QJsonArray{QStringLiteral("继续")}}}}};
    const QJsonObject message{
        {QStringLiteral("id"), QStringLiteral("msg_legacy_tool")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("parts"),
         QJsonArray{QJsonObject{{QStringLiteral("id"), QString()},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("开始读取旧版会话记录。")}},
                    first, question, second,
                    QJsonObject{{QStringLiteral("id"), QString()},
                                {QStringLiteral("kind"), QStringLiteral("image")},
                                {QStringLiteral("path"), QStringLiteral("C:/PRIVATE_LOCAL_IMAGE.png")}},
                    third,
                    QJsonObject{{QStringLiteral("id"), QString()},
                                {QStringLiteral("kind"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("旧版会话记录已读取。")}}}}};
    const QJsonObject page{{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}};
    panel.receivePayload(owner, QStringLiteral("history_page"), page);
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QCOMPARE(view->itemCount(), 7);  // Three ordinary rows, one question and three tool groups.
    const auto groups = panel.findChildren<RemoteIMToolCardWidget*>();
    QCOMPARE(groups.size(), 3);
    for (int index = 0; index < groups.size(); ++index) {
        auto* disclosure = groups[index]->disclosureButton();
        QVERIFY(disclosure);
        const auto expected = index == 2 ? QStringLiteral("已完成") : QStringLiteral("状态未知");
        // The disclosure elides to the mounted width. Its tooltip retains
        // the full group status even before an offscreen row is measured.
        QVERIFY2(disclosure->toolTip().contains(expected), qPrintable(disclosure->toolTip()));
        QVERIFY(!disclosure->text().contains(QStringLiteral("future_tool_state")));
        disclosure->click();
        const auto details = groups[index]->findChildren<QAbstractButton*>("remoteAgentToolDisclosure");
        QCOMPARE(details.size(), 1);
        QVERIFY(details.first()->isVisibleTo(groups[index]));
        // The newly expanded detail elides its title until the remote
        // timeline assigns the real row width. Check the laid-out label.
        QTRY_VERIFY2(details.first()->text().contains(expected), qPrintable(details.first()->text()));
        QVERIFY(!details.first()->text().contains(QStringLiteral("future_tool_state")));
        QVERIFY(!details.first()->text().contains(QStringLiteral("PRIVATE_")));
    }
    // Embedded message widgets own selection and image placeholders. Check
    // their actual order rather than the outer Markdown document's text.
    const auto rows = view->orderedWidgets();
    QCOMPARE(rows.size(), 7);
    QStringList bodies;
    for (auto* row : rows) {
        auto* body = row->findChild<MarkdownLabel*>("messageMarkdownView");
        if (body) body->selectAll();
        bodies.append(body ? body->selectedText() : QString());
    }
    QVERIFY(bodies[0].contains(QStringLiteral("开始读取旧版会话记录。")));
    QVERIFY(bodies[2].contains(QStringLiteral("保留这份检查结果吗？")));
    QVERIFY(rows[4]->findChild<QLabel*>("messageImageLabel") || bodies[4].contains(QStringLiteral("图片在所属设备")));
    QVERIFY(bodies[6].contains(QStringLiteral("旧版会话记录已读取。")));
    const auto selected = bodies.join('\n');
    QCOMPARE(selected.count(QStringLiteral("开始读取旧版会话记录。")), 1);
    QCOMPARE(selected.count(QStringLiteral("旧版会话记录已读取。")), 1);
    QVERIFY(!selected.contains(QStringLiteral("PRIVATE_")));
    QVERIFY(!selected.contains(QStringLiteral("工具调用")));
    QVERIFY(!selected.contains(QStringLiteral("future_tool_state")));
    panel.receivePayload(owner, QStringLiteral("event"), page);
    QCOMPARE(panel.findChildren<RemoteIMToolCardWidget*>(), groups);
    QCOMPARE(view->orderedWidgets(), rows);
    for (int index : {0, 2, 6})
        QCOMPARE(rows[index]->findChild<MarkdownLabel*>("messageMarkdownView")->selectedText(), bodies[index]);
}

void DesktopSessionSyncHostTest::remoteQuestionAppendRetainsExistingTextSelectionAndToolGroup() {
    // A late question changes neither the identity of already selected prose
    // nor the lifetime/expanded state of the tool row immediately after it.
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 740);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_append_question")},
                           {QStringLiteral("device_slot"), QStringLiteral("append_question_owner")},
                           {QStringLiteral("login_session_id"), QStringLiteral("append_question_login")},
                           {QStringLiteral("online"), true}};
    panel.openSession(owner);
    const QJsonObject text{{QStringLiteral("id"), QStringLiteral("part_append_text")},
                           {QStringLiteral("kind"), QStringLiteral("text")},
                           {QStringLiteral("created"), 1001},
                           {QStringLiteral("text"), QStringLiteral("工作区检查完成，等待你的补充。")}};
    const QJsonObject tool{{QStringLiteral("id"), QStringLiteral("part_append_tool")},
                           {QStringLiteral("kind"), QStringLiteral("tool")},
                           {QStringLiteral("created"), 1002},
                           {QStringLiteral("tool"), QStringLiteral("shell")},
                           {QStringLiteral("state"), QStringLiteral("completed")}};
    QJsonObject message{{QStringLiteral("id"), QStringLiteral("msg_append_question")},
                         {QStringLiteral("role"), QStringLiteral("assistant")},
                         {QStringLiteral("created"), 1000},
                         {QStringLiteral("parts"), QJsonArray{text, tool}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    QVERIFY(view->contains(QStringLiteral("msg_append_question")));
    const auto groups = panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard"));
    QCOMPARE(groups.size(), 1);
    QFrame* group = groups.first();
    auto* disclosure = group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(disclosure);
    disclosure->click();
    auto* detail = group->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(detail && detail->isVisibleTo(group));
    const QString selected = selectedToolTranscriptText(view, true);
    QCOMPARE(selected.trimmed(), text.value(QStringLiteral("text")).toString());
    const QJsonObject question{
        {QStringLiteral("id"), QStringLiteral("part_appended_question")},
        {QStringLiteral("kind"), QStringLiteral("tool")},
        {QStringLiteral("created"), 1003},
        {QStringLiteral("tool"), QStringLiteral("question")},
        {QStringLiteral("state"), QStringLiteral("running")},
        {QStringLiteral("input"), QJsonObject{{QStringLiteral("question"), QStringLiteral("接下来检查哪个分支？")},
                                            {QStringLiteral("options"), QJsonArray{QStringLiteral("当前分支")}}}}};
    message.insert(QStringLiteral("parts"), QJsonArray{text, tool, question});
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    QVERIFY(view->contains(QStringLiteral("msg_append_question")));
    QCOMPARE(selectedToolTranscriptText(view, false), selected);
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard")), groups);
    QCOMPARE(group->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure")), disclosure);
    QVERIFY(detail->isVisibleTo(group));
    const QStringList rows{QStringLiteral("msg_append_question"),
                           QStringLiteral("remote-tool:msg_append_question") + QChar(0x1f) + QStringLiteral("part_append_tool"),
                           QStringLiteral("remote-question:part_appended_question")};
    for (int index = 0; index < rows.size(); ++index) {
        QVERIFY(view->contains(rows[index]));
        if (index > 0) QVERIFY(view->itemRect(rows[index - 1]).bottom() <= view->itemRect(rows[index]).top());
    }
}

void DesktopSessionSyncHostTest::remoteChildQuestionProjectionRetainsLaterTextIdentityAndToolGroups() {
    // The source assistant becomes two chronological fragments when a child
    // question arrives in its middle. IDs must still refer to the source
    // message/part, rather than nesting an extra ':segment:' prefix on C.
    QTemporaryDir spool;
    RemoteAgentPanel panel(nullptr, spool.filePath(QStringLiteral("outbox.json")));
    panel.resize(1000, 740);
    const QJsonObject owner{{QStringLiteral("id"), QStringLiteral("ses_projected_tool_question")},
                           {QStringLiteral("device_slot"), QStringLiteral("projected_question_owner")},
                           {QStringLiteral("login_session_id"), QStringLiteral("projected_question_login")},
                           {QStringLiteral("online"), true}};
    panel.openSession(owner);
    const auto textPart = [](const QString& id, const QString& text, int created) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("kind"), QStringLiteral("text")},
                           {QStringLiteral("created"), created},
                           {QStringLiteral("text"), text}};
    };
    const auto toolPart = [](const QString& id, int created) {
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("kind"), QStringLiteral("tool")},
                           {QStringLiteral("created"), created},
                           {QStringLiteral("tool"), QStringLiteral("shell")},
                           {QStringLiteral("state"), QStringLiteral("completed")}};
    };
    const QString finalText = QStringLiteral("分支与工作区均已核对完成。");
    const QJsonObject message{
        {QStringLiteral("id"), QStringLiteral("msg_parent_projected_question")},
        {QStringLiteral("role"), QStringLiteral("assistant")},
        {QStringLiteral("created"), 1000},
        {QStringLiteral("parts"),
         QJsonArray{textPart(QStringLiteral("part_projected_a"), QStringLiteral("开始检查工作区。"), 1001),
                    toolPart(QStringLiteral("part_projected_tool1"), 1002),
                    textPart(QStringLiteral("part_projected_b"), QStringLiteral("工作区正常，继续检查分支。"), 1004),
                    toolPart(QStringLiteral("part_projected_tool2"), 1005),
                    textPart(QStringLiteral("part_projected_c"), finalText, 1006)}}};
    panel.receivePayload(owner, QStringLiteral("history_page"),
                         {{QStringLiteral("ok"), true}, {QStringLiteral("messages"), QJsonArray{message}}});
    panel.show();
    auto* view = panel.findChild<MarkdownView*>();
    QVERIFY(view);
    const auto groups = panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard"));
    QCOMPARE(groups.size(), 2);
    auto* disclosure = groups.last()->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure"));
    QVERIFY(disclosure);
    disclosure->click();
    auto* detail = groups.last()->findChild<QPushButton*>(QStringLiteral("remoteAgentToolDisclosure"));
    QVERIFY(detail && detail->isVisibleTo(groups.last()));
    const QString finalId = QStringLiteral("msg_parent_projected_question:segment:part_projected_c");
    QVERIFY(view->contains(finalId));
    QCoreApplication::processEvents();
    // The selectable object is the embedded body. Keep the original
    // pointer so replacing it during a child projection fails this test.
    auto* lastRow = view->orderedWidgets().last();
    QPointer<MarkdownLabel> lastBody = lastRow->findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(lastBody);
    lastBody->selectAll();
    const auto selectedBody = lastBody->selectedText();
    // The mounted body also contains the inline timestamp.
    QVERIFY(selectedBody.trimmed().startsWith(finalText));
    const QJsonObject questionInput{{QStringLiteral("question"), QStringLiteral("子任务需要保留哪些结果？")},
                                    {QStringLiteral("options"), QJsonArray{QStringLiteral("全部保留")}}};
    const QJsonObject questionPart{{QStringLiteral("id"), QStringLiteral("part_child_projected_question")},
                                   {QStringLiteral("kind"), QStringLiteral("tool")},
                                   {QStringLiteral("created"), 1003},
                                   {QStringLiteral("tool"), QStringLiteral("question")},
                                   {QStringLiteral("state"), QStringLiteral("running")},
                                   {QStringLiteral("input"), questionInput}};
    const QJsonObject child{{QStringLiteral("id"), QStringLiteral("msg_child_projected_question")},
                            {QStringLiteral("sessionId"), QStringLiteral("ses_child_projected_question")},
                            {QStringLiteral("questionProjection"), true},
                            {QStringLiteral("role"), QStringLiteral("assistant")},
                            {QStringLiteral("created"), 1000},
                            {QStringLiteral("parts"), QJsonArray{questionPart}}};
    panel.receivePayload(owner, QStringLiteral("event"),
                         {{QStringLiteral("ok"), true},
                          {QStringLiteral("messages"), QJsonArray{message}},
                          {QStringLiteral("questionMessages"), QJsonArray{child}}});
    QVERIFY(view->contains(finalId));
    QVERIFY(lastBody && view->orderedWidgets().last()->findChild<MarkdownLabel*>("messageMarkdownView") == lastBody);
    QCOMPARE(lastBody->selectedText(), selectedBody);
    QCOMPARE(panel.findChildren<QFrame*>(QStringLiteral("remoteIMToolCard")), groups);
    QCOMPARE(groups.last()->findChild<QAbstractButton*>(QStringLiteral("agentToolGroupDisclosure")), disclosure);
    QVERIFY(detail->isVisibleTo(groups.last()));
    const QStringList rows{QStringLiteral("msg_parent_projected_question"),
                           QStringLiteral("remote-tool:msg_parent_projected_question") + QChar(0x1f) + QStringLiteral("part_projected_tool1"),
                           QStringLiteral("remote-question:part_child_projected_question"),
                           QStringLiteral("msg_parent_projected_question:segment:part_projected_b"),
                           QStringLiteral("remote-tool:msg_parent_projected_question") + QChar(0x1f) + QStringLiteral("part_projected_tool2"), finalId};
    for (int index = 0; index < rows.size(); ++index) {
        QVERIFY2(view->contains(rows[index]), qPrintable(rows[index]));
        if (index > 0) QVERIFY(view->itemRect(rows[index - 1]).bottom() <= view->itemRect(rows[index]).top());
    }
}

QTEST_MAIN(DesktopSessionSyncHostTest)
#include "DesktopSessionSyncHostTest.moc"
