#include "connector/AntigravityInstall.h"
#include "connector/AntigravitySession.h"
#include <QScopeGuard>
#include <iostream>
#include <QPainter>
#include "../../Conversation/MaiConversationWire.h"
#include "ui/DesktopStorageDialog.h"
#include <QProcess>
#include "agent/DesktopCodexBackend.h"
#include "agent/DesktopAgentStoragePreparation.h"
#include "agent/DesktopAccountModelClient.h"
#include "connector/HostCodexTransport.h"
#include "connector/HostCodexPage.h"
#include <QEnterEvent>
#include <QToolButton>
// 文件作用：验证桌面端主窗口消息、视频封面和状态提示的布局行为。
// 运行边界：由测试进程驱动实际组件或替身，不作为正式 App 的用户入口。
#include <httplib.h>
#include "connector/ConnectorTools.h"
#include "MaiSqliteStore.h"
#include "MaiMemoryStore.h"
#include "markdown/TypographyTokens.h"
#include "ui/UiPalette.h"
#include "ui/ConversationSourceView.h"
#include "ui/ComposerTextEdit.h"
#include "ui/RemoteDesktopViewPanel.h"
#include "ui/RemoteDesktopSessionCard.h"

#include <QAbstractButton>
#include <QBuffer>
#include <QAction>
#include <QApplication>
#include <QContextMenuEvent>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateTime>
#include <QCryptographicHash>
#include <QDialog>
#include <QDialogButtonBox>
#include <QRadioButton>
#include <QLabel>
#include <QSlider>
#include "ui/DesktopAudioPlayback.h"
#include <QListWidget>
#include <QScrollBar>
#include <QScopeGuard>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QStyleOptionViewItem>
#include <QLayout>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QMessageBox>
#include <QMenu>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProcessEnvironment>
#include <QScrollArea>
#include <QScreen>
#include <QSettings>
#include <QSystemTrayIcon>
#include <QStandardPaths>
#include <QSignalSpy>
#include <QSplitter>
#include <QSplitterHandle>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPointingDevice>
#include <QPropertyAnimation>
#include <QStringList>
#include <QStackedWidget>
#include <QDir>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFontDatabase>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QPaintEvent>
#include <QSaveFile>
#include <QInputMethodEvent>
#include <QMimeData>
#include <QTemporaryDir>
#include <QSemaphore>
#include <QThreadPool>
#include <QFutureWatcher>
#include <QTest>
#include <QToolTip>
#include <QHelpEvent>
#include "agent/AgentController.h"
#include "agent/AgentSessionList.h"
#include "agent/DesktopSessionSyncCoordinator.h"
#include "agent/DesktopScreenCaptureControl.h"
#include "agent/RemoteAgentPanel.h"
#include "agent/RemoteIMToolCardWidget.h"
#include "agent/AgentToolDetailRow.h"
#include "RemoteToolTestData.h"
#include "MaiSqliteStore.h"
#include "markdown/MarkdownView.h"
#include <QTextBlock>
#include <QTextList>
#include <QTextFragment>
#include <QAbstractTextDocumentLayout>
#include <QTextEdit>
#include <QTimer>
#include <QFileDialog>
#include <QUrl>
#include <QUuid>
#include <QVBoxLayout>
#include <QVector>
#include <QWidget>
#include <memory>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <dwmapi.h>
#endif

#include "app/RemoteIMApplication.h"
#include "im/FakeRemoteIMClient.h"
#include "markdown/MarkdownDocument.h"
#include "markdown/MarkdownLabel.h"
#include "CreatorMessageRowTestHelpers.h"
#include "ui/ImagePreviewDialog.h"
#include "ui/AppMessageDialog.h"
#include "model/MessageQuote.h"
#include "storage/LocalMessageDatabase.h"
#include "ui/MainWindow.h"
#include "ui/UiZoom.h"
#include "ui/SlashCommandDefinitions.h"

namespace {

// Isolate both preference identity and backing files; no normal account settings
// or database is opened by the notification fixtures.
class ScopedNotificationSettings {
public:
    ScopedNotificationSettings()
        : organization_(QCoreApplication::organizationName()),
          application_(QCoreApplication::applicationName()), format_(QSettings::defaultFormat()) {
        QCoreApplication::setOrganizationName(QStringLiteral("MaiChatDndTests"));
        QCoreApplication::setApplicationName(QUuid::createUuid().toString(QUuid::WithoutBraces));
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, directory_.path());
    }
    ~ScopedNotificationSettings() {
        QSettings::setDefaultFormat(format_);
        QCoreApplication::setOrganizationName(organization_);
        QCoreApplication::setApplicationName(application_);
    }
    QString directory() const { return directory_.path(); }
private:
    QString organization_, application_;
    QSettings::Format format_;
    QTemporaryDir directory_;
};

// Observe the real host's existing notification-submit point; transport and
// reception still use Fake IM and the ordinary application/store pipeline.
class ScopedNotificationSubmissions {
public:
    ScopedNotificationSubmissions() {
        current_ = this;
        previous_ = qInstallMessageHandler(&capture);
    }
    ~ScopedNotificationSubmissions() {
        qInstallMessageHandler(previous_);
        current_ = nullptr;
    }
    int count = 0;
private:
    static void capture(QtMsgType type, const QMessageLogContext& context, const QString& text) {
        if (current_ && text.startsWith(QStringLiteral("[notify] requested peer="))) ++current_->count;
        if (current_ && current_->previous_) current_->previous_(type, context, text);
    }
    static ScopedNotificationSubmissions* current_;
    QtMessageHandler previous_ = nullptr;
};
ScopedNotificationSubmissions* ScopedNotificationSubmissions::current_ = nullptr;

// 头像仍经真实 loopback HTTP 下载；服务持有 PNG 和计数器，关闭后等待全部 handler 结束。
class AvatarHttpServer {
public:
    ~AvatarHttpServer() {
        close();
    }

    bool listen() {
        server_.Get(".*", [this](const httplib::Request&, httplib::Response& response) {
            ++requests;
            std::string bytes;
            {
                std::unique_lock<std::mutex> lock(pngMutex_);
                responseReady_.wait(lock, [this] { return !holdResponses_; });
                bytes = png_;
            }
            response.set_content(bytes, "image/png");
            response.set_header("Connection", "close");
        });
        server_.set_read_timeout(2);
        server_.set_write_timeout(2);
        port_ = server_.bind_to_any_port("127.0.0.1");
        if (port_ <= 0) return false;
        worker_ = std::thread([this] {
            server_.listen_after_bind();
            listenerExited_ = true;
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        while (!server_.is_running() && !listenerExited_.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        if (!server_.is_running() && !listenerExited_.load()) qFatal("Cannot start avatar HTTP fixture");
        return server_.is_running();
    }

    void servePng(const QByteArray& png) {
        std::lock_guard<std::mutex> lock(pngMutex_);
        png_ = png.toStdString();
    }

    void holdResponses() {
        std::lock_guard<std::mutex> lock(pngMutex_);
        holdResponses_ = true;
    }

    void releaseResponses() {
        {
            std::lock_guard<std::mutex> lock(pngMutex_);
            holdResponses_ = false;
        }
        responseReady_.notify_all();
    }

    int serverPort() const {
        return port_;
    }

    void close() {
        releaseResponses();
        server_.stop();
        if (worker_.joinable()) worker_.join();
    }

    std::atomic<int> requests{0};

private:
    httplib::Server server_;
    std::thread worker_;
    std::atomic<bool> listenerExited_{false};
    std::mutex pngMutex_;
    std::condition_variable responseReady_;
    bool holdResponses_ = false;
    std::string png_;
    int port_ = 0;
};

// Observe ordinary viewport painting after the owned download has been decoded
// and persisted. No grab/repaint is allowed to manufacture this paint event.
class AvatarViewportPaintObserver final : public QObject {
public:
    AvatarViewportPaintObserver(QString cachePath, QPoint avatarPoint)
        : cachePath_(std::move(cachePath)), avatarPoint_(avatarPoint) {}
    int readyPaints = 0;

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Paint &&
            static_cast<QPaintEvent*>(event)->region().contains(avatarPoint_) &&
            QFileInfo::exists(cachePath_)) ++readyPaints;
        return false;
    }

private:
    QString cachePath_;
    QPoint avatarPoint_;
};

// 消息及窗口标题栏可视回归使用正常 App 随包字体；结束后恢复，避免影响其他套件。
class ScopedMessageHeaderFont {
public:
    ScopedMessageHeaderFont() : previous_(QApplication::font()) {
        const QDir fonts(QFINDTESTDATA("../resources/fonts"));
        for (const QString& file :
             fonts.entryList({QStringLiteral("Inter-*.ttf"), QStringLiteral("NotoSansSC-*.otf")}, QDir::Files)) {
            const int id = QFontDatabase::addApplicationFont(fonts.filePath(file));
            if (id >= 0) fontIds_.append(id);
        }
        QFont font;
        font.setFamilies({QStringLiteral("Inter"), QStringLiteral("Noto Sans SC"), QStringLiteral("Microsoft YaHei UI"),
                          QStringLiteral("Microsoft YaHei"), QStringLiteral("PingFang SC")});
        font.setHintingPreference(QFont::PreferNoHinting);
        font.setPixelSize(13);
        QApplication::setFont(font);
    }
    ~ScopedMessageHeaderFont() {
        QApplication::setFont(previous_);
        for (int id : fontIds_) QFontDatabase::removeApplicationFont(id);
    }

private:
    QFont previous_;
    QList<int> fontIds_;
};

// 确认弹窗是模态的，exec() 会挡住测试线程；用定时器在其嵌套事件循环里点掉。
// 删除类确认的主按钮是 appMessageDanger（红色），普通确认是 appMessageConfirm。
void confirmNextContactDeletion() {
    QTimer::singleShot(100, [] {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            auto* dialog = qobject_cast<AppMessageDialog*>(widget);
            if (dialog == nullptr || !dialog->isVisible()) continue;
            auto* confirm = dialog->findChild<QPushButton*>(QStringLiteral("appMessageDanger"));
            if (confirm == nullptr) {
                confirm = dialog->findChild<QPushButton*>(QStringLiteral("appMessageConfirm"));
            }
            if (confirm != nullptr) confirm->click();
            return;
        }
    });
}

}  // namespace

class MainWindowLayoutTest : public QObject {
    Q_OBJECT

private slots:
    void storageSummaryProtectsWorkspace();
    void studioAttachmentOnlyInput();
    void studioSessionsUseOrdinaryComposer();
    void studioComposerDragAndActivity();
    void studioTypingDuringRosterUpdate();
    void studioDirectoryFromServer();
    void studioDirectoryHeaderShowsDeviceAndSyncState();
    void studioPublicHistory();
    void studioLargeHistory();
    void studioDraftKeepsHistory();
    void studioChatHistory();
    void studioInterleavesTurnsByMessageTime();
    void studioMarkdownInConversationList();
    void studioMaiIMUsesInstalledRouteAndAck();
    void studioApprovalDecision();
    void studioApprovalLifetime();
    void ordinaryImDividersUseTheCommonRowPolicy();
    void imAttachmentDividerSpacing_data();
    void imAttachmentDividerSpacing();
    void sparseConversationOpensAtTheLatestEdge();
    void scrollingNearHistoryPrefetchesWithoutMovingTheReadingAnchorAndCancelsOnSwitch();
    void continuousScrollPreservesWheelStepsAcrossPrepend();
    void longHistoryReusesOffscreenTextWithoutChangingTheAnchor();
    void foldedToolHistoryPrefetchesEarlierContext();
    void streamingToolRunKeepsMountedCardsBounded();
    void foldedTailEntryReadsWithoutWheel_data();
    void foldedTailEntryReadsWithoutWheel();
    void peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill_data();
    void peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill();
    void attachmentTimestampsStayInsideAndLocalVideoRepairsAnOldPlaceholder();
    void remoteImToolCardUpdatesInPlaceAndRetainsDisclosure();
    void remoteImExternalToolsPreserveShellCount();
    void remoteImToolCommandsGroupAndCollapseByDefault();
    void remoteImShellDisclosureKeepsViewport_data();
    void remoteImShellDisclosureKeepsViewport();
    void remoteImSingleToolSummaryAndThreeDetailFields();
    void studioFileCards();
    void studioFileLayout();
    void studioFileSnapshotOnReopen_data();
    void studioFileSnapshotOnReopen();
    void studioFileArchive_data();
    void studioFileArchive();
    void studioAttachmentsStaySeparateFromChanges();
    void editedFilesUseOneReadOnlyProjection();
    void remoteImToolGroupRetainsDisclosureAcrossIncrementalUpdates();
    void remoteImToolGroupsRespectTextTurnAndPeerBoundaries();
    void remoteImToolGroupExpansionMaterializesTheKnownRun();
    void clickingQuoteExpandsAndFindsAHiddenToolGroupMember();
    void antigravitySetup();
    void antigravityProtocol();
    void connectorHasIndependentDesktopEntry();
    void connectorToolbarRespondsOnlyOnIcons();
    void connectorImageUsesImPreview();
    void desktopOnlyOpensNativeThreads();
    void accountKeysStayInMemoryAndRespectRevocation();
    void codexCreationMenuUsesTheSharedCatalogAndCanCancel();
    void sourcePageSurvivesUnrelatedRegistrarRefresh();
    void registrarRefreshDiscardsADifferentAccountSourcePage();
    void ordinaryImSwitchMeasuresItsOwnRenderingPath();
    void sourceQuoteFollowsDraft();
    void agentCaptureStopEntryLivesAboveBothConversationPanes();
    void agentCommonCaptureStopSurvivesSessionAndOwnerPageChanges();
    void groupMenuCreatesAndOpensTextConversation();
    void transientActivityFollowsOnlyActivityEventsAcrossConversationSwitches();
    void transientActivityStaysAfterNewOutgoingMessage();
    void activityDurationUsesMinutesAfterSixtySeconds();
    void machineActivityStartsAtTheMessageBodyEdge_data();
    void machineActivityStartsAtTheMessageBodyEdge();
    void videoCoverRetainsPhysicalPixels();
    void renamedHeaderButtonsKeepTheirCompactAppearance();
    void messageTextUsesNativeResolutionAndRegularBodyFont();
    void outgoingTextBubbleDoesNotReserveUnusedLineWidth_data();
    void outgoingTextBubbleDoesNotReserveUnusedLineWidth();
    void exposesDesktopChatLayoutControls();
    void mainWindowUsesRoomierIconFreeTitleArea();
    void windowsCaptionStaysInTitleBarAbovePageActions();
    void windowsCaptionStaysVisibleWhileSettingsScrolls();
    void windowsCaptionPreservesNativeWindowActions();
    void windowsWindowBoundaryDoesNotConsumeLayoutOrInput();
    void windowsWindowShadowSeparatesTheOwnedBackdrop();
    void conversationSidebarUsesLighterBackground();
    void chatTitleCentersInPaneWithRemoteActions();
    void friendSessionEntryIsDisabled();
    void conversationPreviewUsesPlainMarkdown_data();
    void conversationPreviewUsesPlainMarkdown();
    void composerUsesEmbeddedIconSendAction();
    void commandButtonStaysAvailableWithoutLegacyBinding();
    void exposesResizableSplitters();
    void agentConversationListUsesResizableSplitter();
    void localSessionCreationLivesInTheDeviceHeader_data();
    void localSessionCreationLivesInTheDeviceHeader();
    void remoteDesktopAgentAndConnectorGroups();
    void remoteSessionLifecycleUsesProductDialogsAndOwnerRoute();
    void compactSplittersKeepDragTargets_data();
    void compactSplittersKeepDragTargets();
    void composerResizeHandleAlignsWithEditorBorder_data();
    void composerResizeHandleAlignsWithEditorBorder();
    void composerResizeHandleBlendsIntoCanvas();
    void composerResizeCursorClearsAfterPointerLeaves();
    void composerResizeKeepsLatestMessageVisible();
    void rendersEmptyConversationState();
    void sendsTextFromComposer();
    void returnKeySendsComposerText();
    void commandOrControlReturnInsertsNewlineInComposer();
    void sendsMultilineTextWithoutFlatteningReturns();
    void rendersSentMessageFromTopWithMetadata();
    void outgoingDeliveryIndicatorsFollowStatusTransitions_data();
    void outgoingDeliveryIndicatorsFollowStatusTransitions();
    void restoredOutgoingDeliveryIndicators_data();
    void restoredOutgoingDeliveryIndicators();
    void rendersRelativeMessageDates();
    void contactsNavigationShowsProfileBeforeChat();
    void relayIsOptInOnContactProfile();
    void composerDraftAndQuoteStayWithTheirContact();
    void attachmentDraftStaysWithItsContact();
    void inlineImageTypingReusesDecodedResource();
    void remoteHoverTooltipUsesLightOutline_data();
    void remoteHoverTooltipUsesLightOutline();
    void sentImageDoesNotReturnAsDraftDuringConversationChange();
    void contactsCurrentSelectionDoesNotLeaveContactsPage();
    void settingsNavigationShowsAccountWithoutDiagnostics();
    void profileAndPreferencesHaveSeparateNavigation();
    void settingsTextSizeOffersSmallAndPreservesExistingChoices_data();
    void settingsTextSizeOffersSmallAndPreservesExistingChoices();
    void remoteDesktopSettingsHaveNoDeviceList();
    void settingsAvatarUpdatesWhenSelfProfileArrives();
    void conversationAvatarLoadsWhenWindowIsCreatedAfterConnection();
    void conversationAvatarRepaintsViewportAfterColdDownload();
    void settingsAvatarReadsTinyWebpFromMemory();
    void settingsAvatarSurvivesNetworkLossAfterRestart();
    void settingsAvatarLoadsRealProfileUrl();
    void settingsLogoutRequiresConfirmationAndCallsHandler();
    void leftNavigationRailIsResizableAndWider();
    void navigationIconsSitNearTopEdge();
    void cloudDriveNavigationUsesMainPageInRequestedOrder();
    void navigationUsesSelectedBlueGradientAndInactiveGray_data();
    void navigationUsesSelectedBlueGradientAndInactiveGray();
    void cloudNavigationSelectedIconIsFilled();
    void removesRedundantChromeLabels();
    void conversationListsUseDelegateItemsForSmoothScrolling();
    void selectedConversationRowReachesTheListEdge();
    void selectedConversationRowReachesTheListEdgeWithScrollBar();
    void listScrollBarsAreNarrowAndStillScrollableAcrossZoomLevels();
    void conversationSidebarRetainsViewportDuringStateRefresh();
    void conversationSidebarRetainsHeldDragDuringStateRefresh();
    void conversationSidebarRefreshRetainsSelectionAndUpdatesUnreadOrdering();
    void contactDirectoryShowsUngroupedContacts();
    void contactDirectoryIgnoresSavedGroups();
    void contactDirectoryIgnoresEmptyGroups();
    void rendersMarkdownMessageContent();
    void notificationClickPreservesWindowState_data();
    void notificationClickPreservesWindowState();
    void doNotDisturbReadsLatestPreferenceAndRetainsIncomingMessages();
    void doNotDisturbSwitchPersistsAndClearsNotificationDeliveryState();
    void markdownBubbleHasCompactBottomSpacing_data();
    void markdownBubbleHasCompactBottomSpacing();
    void rendersApprovalButtonsAndSendsStructuredDecision();
    void restoresSubmittedApprovalStateFromDatabase();
    void authoritativeApprovalResolutionOverridesLateSentDecision();
    void tencentRecallOnlyAfterAcknowledgement();
    void messageMenuCopiesRenderedTextWithoutDuplicateTips();
    void addContactButtonRemainsVisibleWithoutSearch();
    void conversationHeaderNamesActions();
    void remoteComputerButtonsKeepAccountScope();
    void remoteViewerIsIndependentWindow();
    void conversationAddMenuKeepsActionsAndAnchorsToButton();
    void codexFriendOpensOnlyCurrentDeviceRoom();
    void selfAvatarOpensProfileSettings();
    void navigationTextIsLeftAlignedAndContactsDoNotShowMessagePreview();
    void sectionTitleFollowsSelectedNavigation();
    void visibleContactsNavigationSwitchesMiddlePane();
    void navigationSelectionFollowsContentStackCurrentPage();
    void contactsDirectoryUsesSingleLineRows();
    void wideChatUsesWiderMessageBubbles();
    void receivedMessagesKeepTheSameLeftEdge_data();
    void receivedMessagesKeepTheSameLeftEdge();
    void restoredLongMessagesExpandAfterWindowIsShown();
    void slashCommandMenuSendsWithoutChangingDraft();
    void typingSlashDoesNotOpenCommandMenu();
    void deleteKeyClearsMessagesButKeepsContactInConversationList();
    void deleteKeyRemovesContactAndMessagesFromContactsList();
    void navigationIconsDoNotUsePrivateFontGlyphProperties();
    void conversationListShowsUnreadBadgeAndClearsOnOpen();
    void everyNavButtonIsStyledConsistently();
    void accountAvatarFollowsIMProfile();
    void connectionStatusLivesInSelfProfile();
    void fileBubbleOffersContextMenu();
    void imageBubbleOffersContextMenu();
    void imageBubbleUsesNativePixmapPreview();
    void incomingImagePixelsAlignWithBodyAndPreview_data();
    void incomingImagePixelsAlignWithBodyAndPreview();
    void imagePreviewZoomsAndPans_data();
    void imagePreviewZoomsAndPans();
    void imagePreviewZoomKeepsHighDpiSourceAcrossResize();
    void imagePreviewPreciseZeroPixelDoesNotZoom();
    void imagePreviewZoomConvergesWhileClosing_data();
    void imagePreviewZoomConvergesWhileClosing();
    void imagePreviewCloseProgressContinuesWhenGeometryStops_data();
    void imagePreviewCloseProgressContinuesWhenGeometryStops();
    void imagePreviewUsesLightGrayCanvasOnlyForActualTransparency();
    void maximizedImageBubbleOpensOnlyOnePreview();
    void imagePreviewKeepsTheSameVisibleWindowDuringAnimation();
    void imagePreviewKeepsConversationBackgroundStable_data();
    void imagePreviewKeepsConversationBackgroundStable();
    void imagePreviewNativeHandoffRecording();
    void copyAttachmentToPathCopiesOverwritesAndReportsErrors();
    void ctrlShortcutsZoomWholeUi();
    void settingsPanelBorderIsNotCoveredByRows();
    void droppingFilesIntoComposerAttachesThemInsteadOfPastingPaths();
    void droppingVideoIntoComposerUsesCopyAndSendsTheOriginalVideo_data();
    void droppingVideoIntoComposerUsesCopyAndSendsTheOriginalVideo();
    void quotedReplyRendersQuoteBlockAboveBody();
    void clickingQuoteBlockJumpsToTheOriginalMessage();
    void clickingQuoteBlockSaysSoWhenTheOriginalIsNotLocal();
    void replyBarShowsTargetAndClearsAfterSending();
    void conversationListPutsNewestMessageFirst();
    void conversationListBreaksTimeTiesByName();
    void droppingAnImageFileSendsTheOriginalFileAsAnImage();
};

// No live login or transmission. The fixture uses the actual MainWindow and
// the same studioReceived signal as the native Tencent adapter.
static void dropOnComposer(QTextEdit* editor, QMimeData* mime);
class StudioFixture final : public FakeRemoteIMClient {
public:
    QJsonObject last;
    QString lastPeer, file;
    QList<QJsonObject> sentAttachments;
    void sendStudio(const QString& peer, const QByteArray& bytes, const QString& path,
                    const QString&, RemoteIMCompletion done) override {
        last = QJsonDocument::fromJson(bytes).object();
        if (!path.isEmpty()) sentAttachments.append(last);
        lastPeer = peer;
        file = path;
        done(true,{});
    }
    void downloadStudio(const QString& from, const QString& to, qint64 size, RemoteIMCompletion done) override {
        done(QFile::copy(from,to) && QFileInfo(to).size()==size,{});
    }
    void receive(QString kind, QString session, QString text, QString reply,
                 QString peer = "ms_mac", QString device = "mac1", const QString& path = {}, QString type = "file") {
        QJsonObject f{{"ns","maistudio.session"},{"v",1},{"id",QUuid::createUuid().toString(QUuid::WithoutBraces)},
            {"from",QJsonObject{{"device",device},{"session",session}}},
            {"to",QJsonObject{{"device","owner"},{"session","inbox"}}},{"kind",kind},{"text",text}};
        if (!reply.isEmpty()) f["replyTo"]=reply;
        const auto name = QFileInfo(path).fileName();
        const auto size = QFileInfo(path).size();
        if (!path.isEmpty()) f = {{"namespace","multi-ai-code"},{"version",2},{"origin","machine"},{"studio",f},
                                   {"attachment",QJsonObject{{"kind",type},{"name",name},{"size",size}}}};
        emit studioReceived("local-owner",peer,QJsonDocument(f).toJson(QJsonDocument::Compact),path,name,size);
    }
};

// Only replace the HTTP transport. The roster, SDK, listener, acknowledgements
// and the ordinary UI model are exactly those linked by the desktop client.
// Inject a sibling input and the real SDK poll/send envelopes. No actual
// workstation, command execution, or owner credentials are involved.
void MainWindowLayoutTest::studioApprovalDecision() {
    auto client = std::make_unique<StudioFixture>();
    RemoteIMApplication app("local-owner", std::move(client));
    app.connectToService(123456, "local-only");
    app.addContact("friend", "普通联系人");
    app.selectPeer("friend");
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonObject from{{"device","owner"},{"session","inbox"}}, to{{"device","pc"},{"session","room"}};
    const auto uuid=[] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
    const auto input=uuid(), first=uuid(), second=uuid();
    const QString command="echo \"<test> & %1\"\n  echo done";
    QJsonObject prompt{{"id",first},{"reason","查看测试输出"},{"command",command},{"cwd","C:/Fixture"},
                       {"expiresAt",QDateTime::currentMSecsSinceEpoch()+60000}};
    QJsonObject progress{{"state","approval"},{"turnId","runtime-turn"},{"approval",prompt}};
    QJsonObject copy{{"ns","maistudio.session"},{"v",1},{"id",input},{"kind","input"},
                     {"from",from},{"to",to},{"text","检查输出"}};
    QJsonArray incoming{QJsonObject{{"id",uuid()},{"sender","local-owner"},{"projection",true},
                                    {"target_grant","v1"},{"frame",copy}}};
    auto push=[&](QString kind="progress") {
        const auto text=kind=="progress" ? QString::fromUtf8(QJsonDocument(progress).toJson(QJsonDocument::Compact))
                                         : QStringLiteral("完成");
        QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"id",uuid()},{"kind",kind},{"text",text},
                          {"from",to},{"to",from},{"replyTo",input}};
        incoming.append(QJsonObject{{"id",uuid()},{"sender","ms_owned"},{"source_grant","v1"},{"frame",frame}});
    };
    push();
    QList<QJsonObject> sent;
    MainWindow window(app);
    window.resize(1100,740);
    window.setMaiChatAccountIdProvider([owner] { return owner; });
    window.setStudioRelay([&](QString op,QJsonObject body,auto done) {
        if (op=="poll") {
            auto page=incoming;
            incoming={};
            return done(200,{{"messages",page},{"more",true},{"delivery_version",2}});
        }
        if (op=="send") {
            sent.append(body);
            return done(200,{{"ok",true},{"id",uuid()}});
        }
        if (op=="ack") return done(200,{{"ok",true}});
        done(404,{});
    });
    window.setStudioDevicesProvider([&](auto reply) {
        QJsonObject peer{{"device_id","pc"},{"device_name","Fixture"},{"platform","mac"},{"online",true},
                         {"im_user_id","ms_owned"},{"transport","maiim"},{"grant_id","v1"},{"expires",4102444800000LL}};
        reply(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"delivery_version",2},{"devices",QJsonArray{peer}}},QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* studio = window.findChild<StudioSessions*>();
    auto* list = window.findChild<QListWidget*>("conversationList");
    QTRY_COMPARE(studio->recent().size(),1);
    const auto key=studio->recent().first().key;
    const auto recent=[&]() -> QListWidgetItem* {
        for(int i=0;i<list->count();++i)
            if (list->item(i)->data(Qt::UserRole).toString()==key) return list->item(i);
        return nullptr;
    };
    QTRY_VERIFY(recent());
    QTest::mouseClick(list->viewport(),Qt::LeftButton,Qt::NoModifier,list->visualItemRect(recent()).center());
    const auto button=[&](QString name) -> QPushButton* {
        for (auto* p:window.findChildren<QPushButton*>(name))
            if (p->isVisible()) return p;
        return nullptr;
    };
    QTRY_VERIFY(button("studioAllowOnce"));
    auto* body=window.findChild<QPlainTextEdit*>("studioApprovalBody");
    QVERIFY(body && body->isReadOnly());
    QVERIFY(body->toPlainText().contains(command));
    QVERIFY(body->toPlainText().contains("查看测试输出"));
    QVERIFY(body->toPlainText().contains("C:/Fixture"));
    const auto capture=qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/command-approval.png"));
    button("studioAllowOnce")->click();
    QTRY_COMPARE(sent.size(),1);
    QTRY_VERIFY(button("studioDeny") && !button("studioDeny")->isEnabled());
    button("studioDeny")->click();
    QCOMPARE(studio->messages().size(),1);
    prompt["id"]=second;
    progress["approval"]=prompt;
    progress["approvalClosed"]=first;
    push();
    QTRY_VERIFY(button("studioDeny") && button("studioDeny")->isEnabled());
    button("studioDeny")->click();
    QTRY_COMPARE(sent.size(),2);
    for (const auto& message:sent) {
        QCOMPARE(message["target_grant"].toString(),"v1");
        QVERIFY(!message.contains("attachment"));
        const auto f=message["frame"].toObject();
        QCOMPARE(f.size(),9);
        QCOMPARE(f["kind"].toString(),"approval_decision");
        QCOMPARE(f["from"].toObject(),from);
        QCOMPARE(f["to"].toObject(),to);
        QCOMPARE(f["replyTo"].toString(),input);
        QVERIFY(!QUuid(f["id"].toString()).isNull() && f["id"]!=input);
        QCOMPARE(f["approvalId"].toString(),message==sent.first()?first:second);
        QCOMPARE(f["text"].toString(),message==sent.first()?"allow_once":"deny");
    }
    progress={{"state","running"},{"approvalClosed",second}};
    push();
    progress={{"state","approval"},{"turnId","runtime-turn"},{"approval",prompt}};
    push(); // Late redelivery with a different transport id must not reopen it.
    QTRY_VERIFY(!button("studioDeny"));
    QCOMPARE(studio->activity().kind,RemoteIMActivityKind::MachineWorking);
    prompt["id"]=uuid();
    progress["approval"]=prompt;
    push();
    QTRY_VERIFY(button("studioDeny"));
    push("result");
    QTRY_VERIFY(!button("studioDeny"));
    QCOMPARE(sent.size(),2);
    QCOMPARE(studio->messages().size(),2);
}

void MainWindowLayoutTest::studioMaiIMUsesInstalledRouteAndAck() {
    StudioFixture legacy;
    StudioSessions studio(legacy);
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonArray incoming;
    int acked=0, sends=0, detailReads=0;
    std::function<void(int,QJsonObject)> titleReply;
    QSet<QString> deferred;
    QJsonArray delayed;
    studio.setRelay([&](QString path,QJsonObject body,auto done) {
        if (path=="directory") {
            titleReply=std::move(done);
            return;
        }
        if (path=="detail") {
            ++detailReads;
            QCOMPARE(body["grant"].toString(),QStringLiteral("v1"));
            QCOMPARE(body["session"].toString(),QStringLiteral("room"));
            QCOMPARE(body["device"].toString(),QStringLiteral("pc"));
            body["ok"]=true;
            body["command"]="echo owned";
            body["output"]="owned output";
            body["truncated"]=false;
            if (detailReads==2) body["turn"]="wrong";
            return done(200,body);
        }
        if (path=="poll") {
            done(200,{{"messages",incoming},{"more",false},{"delivery_version",2}});
        } else if (path=="defer") {
            for (auto id : body["ids"].toArray()) deferred.insert(id.toString());
            done(200,{{"ok",true}});
        } else if (path=="ack") {
            QVERIFY(!body["ids"].toArray().contains("needs-input"));
            acked+=body["ids"].toArray().size();
            done(200,{{"ok",true}});
        } else if (path=="send") {
            ++sends;
            const auto sent=body["frame"].toObject();
            QCOMPARE(sent["to"].toObject()["device"].toString(),"pc");
            incoming={};
            const auto push=[&](const char* kind,const char* session,const char* text) {
                const auto id=QUuid::createUuid().toString(QUuid::WithoutBraces);
                QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"id",id},{"kind",kind},{"text",text},
                    {"from",QJsonObject{{"device","pc"},{"session",session}}},{"to",sent["from"]},{"replyTo",sent["id"]}};
                incoming.append(QJsonObject{{"id",id},{"sender","ms_owned"},{"frame",frame}});
            };
            if(sent["kind"]=="list"){push("session","room","Design");push("end","catalog","done");}
            else {
                const auto event = sent["conversation"].toObject();
                QCOMPARE(event["ns"].toString(),QStringLiteral("mai.conversation"));
                QCOMPARE(event["kind"].toString(),QStringLiteral("input"));
                QCOMPARE(event["sessionId"].toString(),QStringLiteral("room"));
                QCOMPARE(event["turnId"],sent["id"]);
                push("receipt","room","ok");push("result","room","finished");
            }
            if (sent["text"] == "read-command") {
                const auto tool=QString::fromLatin1(R"({"messageVersion":1,"sessionId":"room","id":"%1","turnId":"%2","role":"assistant","seq":1,"active":false,"created":0,"completed":0,"parts":[{"kind":"tool","tool":"commandExecution","state":"completed","durationMs":53,"exitCode":0,"id":"%1","created":0}]})").arg(QString(64,'b'),sent["id"].toString());
                push("progress","room",tool.toUtf8().constData());
            }
            if (sent["text"] == "step-replay") {
                // The real SDK sees opaque progress frames. The application
                // binds the request and folds a duplicated step after result.
                MaiConversationMessage message;
                message.id = "step";
                message.turnId = sent["id"].toString().toStdString();
                MaiConversationPart part;
                part.id = message.id;
                part.text = "public step";
                message.parts.push_back(part);
                const auto bytes = MaiConversation::EncodeConversation("room", {message, false, 1});
                QVERIFY(!bytes.empty());
                push("progress", "room", bytes.c_str());
                push("progress", "room", bytes.c_str());
            }
            // The host has received this request. Lose the response and
            // hold both events until the sender observes the timeout.
            if (sent["text"] == "lost-response") {
                delayed = incoming;
                incoming = {};
                return done(503, {});
            }
            done(200,{{"ok",true},{"id","stored"}});
        }
    });
    studio.configure(owner,"local-owner",[&](StudioSessions::Reply reply){
        QJsonObject peer{{"device_id","pc"},{"device_name","Office"},{"platform","windows"},
                         {"im_user_id","ms_owned"},{"transport","maiim"},{"grant_id","v1"},{"expires",4102444800000LL}};
        reply({{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},{"delivery_version",2},{"devices",QJsonArray{peer}}},{});
    });
    studio.refresh();
    studio.list("pc");
    QTRY_COMPARE(studio.entries().size(),1);
    QVERIFY(studio.select(studio.entries().first().key));
    QVERIFY(studio.send("hello",{},false).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(acked,4,8000);
    QCOMPARE(studio.messages().size(),2);
    // A sibling phone's input and its result refer to this same room.
    const QJsonObject ownerAddress{{"device","owner"},{"session","inbox"}};
    const QJsonObject target{{"device","pc"},{"session","room"}};
    QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"id","from-phone"},{"kind","input"},
                      {"from",ownerAddress},{"to",target},{"text","phone input"}};
    incoming={QJsonObject{{"id","mirror"},{"sender","local-owner"},{"projection",true},
                           {"target_grant","v1"},{"frame",frame}}};
    frame["from"]=target; frame["to"]=ownerAddress; frame["id"]="phone-result";
    frame["kind"]="result"; frame["replyTo"]="from-phone"; frame["text"]="done";
    incoming.append(QJsonObject{{"id","response"},{"sender","ms_owned"},{"frame",frame}});
    // One unassociated result must not block a valid projection and reply
    // on the same page, nor inherit another message's settlement.
    frame["id"]="orphan";
    frame["replyTo"]="not-yet-stored";
    incoming.prepend(QJsonObject{{"id","needs-input"},{"sender","ms_owned"},{"frame",frame}});
    QTRY_COMPARE_WITH_TIMEOUT(acked,6,8000);
    QCOMPARE(deferred, QSet<QString>{"needs-input"});
    QCOMPARE(studio.messages().size(),4);
    const int sentBefore = sends;
    QVERIFY(studio.send("lost-response", {}, false).isEmpty());
    QCOMPARE(sends, sentBefore + 1);
    QCOMPARE(studio.messages().last().status, RemoteIMMessageStatus::Pending);
    QCOMPARE(studio.messages().last().text,QStringLiteral("lost-response"));
    QCOMPARE(delayed.size(), 2);
    incoming = delayed;
    QTRY_COMPARE_WITH_TIMEOUT(acked, 8, 8000);
    QCOMPARE(studio.messages().size(), 6);
    QCOMPARE(studio.messages().at(4).text, QStringLiteral("lost-response"));
    QCOMPARE(sends, sentBefore + 1);
    QVERIFY(studio.send("step-replay", {}, false).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(acked, 12, 8000);
    QCOMPARE(studio.messages().size(), 9);
    QCOMPARE(studio.messages().at(7).text, QStringLiteral("public step"));
    QCOMPARE(studio.messages().last().text, QStringLiteral("finished"));
    QVERIFY(studio.send("read-command",{},false).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(acked,15,8000);
    const auto step=studio.messages().at(10).toolCardPresentation;
    QVERIFY(step && step->fields.value("input").contains("echo owned"));
    QCOMPARE(detailReads,1);
    int callbacks=0;
    studio.readCommand(step->card,[&](auto result,auto error) {
        ++callbacks;
        QVERIFY(error.isEmpty());
        QCOMPARE(result["command"].toString(),QStringLiteral("echo owned"));
        QCOMPARE(result["output"].toString(),QStringLiteral("owned output"));
    });
    studio.readCommand(step->card,[&](auto result,auto error) {
        ++callbacks;
        QVERIFY(error.isEmpty());
        QCOMPARE(result["output"].toString(),QStringLiteral("owned output"));
    });
    auto changed=step->card;
    changed["turnId"]="wrong";
    studio.readCommand(changed,[&](auto result,auto error) {
        ++callbacks;
        QVERIFY(!error.isEmpty() && result.isEmpty());
    });
    QCOMPARE(callbacks,3);
    QCOMPARE(detailReads,1);
    QCOMPARE(studio.messages().at(10).toolCardPresentation->card["output"].toString(),QStringLiteral("owned output"));
    // Another owner device can send before the directory has arrived.
    // The opaque session UUID is an address, never a fallback display title.
    titleReply={};
    const auto roomID=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonObject newRoom{{"device","pc"},{"session",roomID}};
    const QJsonObject early{{"ns","maistudio.session"},{"v",1},{"id","early"},{"kind","input"},
                            {"from",ownerAddress},{"to",newRoom},{"text","first input"}};
    incoming={QJsonObject{{"id","early-copy"},{"sender","local-owner"},{"projection",true},
                           {"target_grant","v1"},{"frame",early}}};
    QTRY_COMPARE_WITH_TIMEOUT(acked,16,8000);
    const auto recent=[&]()->StudioSessions::Recent {
        for (const auto& item:studio.recent()) if (item.preview=="first input") return item;
        return {};
    };
    QVERIFY(!recent().key.isEmpty());
    QVERIFY(!recent().title.contains(roomID));
    QVERIFY(studio.select(recent().key,"pc"));
    QVERIFY(!studio.title().contains(roomID));
    const auto beforeKey=studio.selected();
    const QJsonObject snapshot{{"deviceId","pc"},{"imUserId","ms_owned"},{"deviceName","Office"},
        {"platform","windows"},{"revision",2},{"titles",QJsonObject{{"room","Design"},{roomID,"New project"}}}};
    QTRY_VERIFY_WITH_TIMEOUT(bool(titleReply),2000);
    titleReply(200,{{"ownerId",owner},{"studios",QJsonArray{snapshot}}});
    QCOMPARE(recent().title,QStringLiteral("New project · Office"));
    QCOMPARE(studio.selected(),beforeKey);
    QCOMPARE(studio.title(),QStringLiteral("New project"));
    QCOMPARE(studio.messages().size(),1);
    QVERIFY(!studio.activity().active);
    // Exercise the real MaiIM listener with a phone projection, including
    // the conversation header that MaiStudio attaches to each activity.
    const auto deliver = [&](QString eventId, QString kind, QString text, QString state) {
        QJsonObject header{{"ns","mai.conversation"},{"v",1},{"kind",kind=="progress"?"activity":kind},
                           {"id",eventId},{"turnId","early"},{"sessionId",roomID},{"state",state}};
        QJsonObject packet{{"ns","maistudio.session"},{"v",1},{"id",eventId},{"kind",kind},
                           {"from",newRoom},{"to",ownerAddress},{"replyTo","early"},
                           {"text",text},{"conversation",header}};
        return QJsonObject{{"id",eventId},{"sender","ms_owned"},{"source_grant","v1"},{"frame",packet}};
    };
    incoming={deliver("live","progress",R"({"state":"running"})","running")};
    QTRY_COMPARE_WITH_TIMEOUT(acked,17,8000);
    QCOMPARE(studio.activity().kind,RemoteIMActivityKind::MachineWorking);
    QCOMPARE(studio.activity().activityId,QStringLiteral("early"));
    QCOMPARE(studio.activity().taskStartedAtMs,studio.messages().first().createdAtMillis);
    const auto started=studio.activity().startedAtMs;
    incoming={deliver("repeat","progress",R"({"state":"running"})","running")};
    QTRY_COMPARE_WITH_TIMEOUT(acked,18,8000);
    QCOMPARE(studio.activity().startedAtMs,started);
    incoming={deliver("failed","error","failed","error"),
              deliver("late","progress",R"({"state":"running"})","running")};
    QTRY_COMPARE_WITH_TIMEOUT(acked,20,8000);
    QVERIFY(!studio.activity().active);
    QCOMPARE(studio.messages().size(),2);
    QVERIFY(legacy.last.isEmpty());
}

void MainWindowLayoutTest::storageSummaryProtectsWorkspace() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DesktopStorageDialog::Roots paths{dir.filePath("tmp"), dir.filePath("cache"), dir.filePath("workspace")};
    auto create = [&](const QString& root, const QString& name, int size, bool old) {
        QVERIFY(QDir().mkpath(root));
        QFile f(QDir(root).filePath(name));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(QByteArray(size, 'x')), size);
        QVERIFY(f.flush());
        if (old) QVERIFY(f.setFileTime(QDateTime::currentDateTime().addDays(-3), QFileDevice::FileModificationTime));
    };
    create(paths.temporary, "old.tmp", 5000, true);
    create(paths.cache, "old.cache", 8000, true);
    create(paths.cache, "new.cache", 7000, false);
    create(paths.workspace, "keep.txt", 120000, true);
    DesktopStorageDialog dialog(paths, []{ return true; }, nullptr);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    auto* preview = dialog.findChild<QPushButton*>("storagePreview");
    QVERIFY(preview);
    QTRY_VERIFY(preview->isEnabled());
    QVERIFY(!dialog.findChild<QPushButton*>("storageClean-workspace"));
    QVERIFY(dialog.findChild<QPushButton*>("storageClean-cache"));
    const auto capture = qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(dialog.grab().save(capture + "/storage.png"));
    int confirmations = 0;
    QTimer timer;
    connect(&timer, &QTimer::timeout, &dialog, [&] {
        auto* prompt = dialog.findChild<QDialog*>("appMessageDialog");
        if (!prompt || !prompt->isVisible()) return;
        const bool execute = confirmations++ == 1;
        if (execute) create(paths.cache, "old.cache", 8001, false);
        auto* button = prompt->findChild<QPushButton*>(execute ? "appMessageDanger" : "appMessageCancel");
        if (button) button->click(); else prompt->reject();
    });
    timer.start(30);
    preview->click();
    QTRY_COMPARE(confirmations, 1);
    QVERIFY(QFileInfo::exists(dir.filePath("tmp/old.tmp")));
    preview->click();
    QTRY_COMPARE(confirmations, 2);
    QTRY_VERIFY(!QFileInfo::exists(dir.filePath("tmp/old.tmp")));
    QVERIFY(QFileInfo::exists(dir.filePath("cache/old.cache")));
    QVERIFY(QFileInfo::exists(dir.filePath("cache/new.cache")));
    QVERIFY(QFileInfo::exists(dir.filePath("workspace/keep.txt")));
}

void MainWindowLayoutTest::studioChatHistory() {
    StudioFixture client;
    StudioSessions studio(client);
    QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","original"},
                       {"deviceName","Offline"},{"platform","mac"}};
    auto row=[&](int seq,QString kind,QString text){
        auto r=source;
        r["session"]="room1";
        r["turnId"]="voice-turn";
        r["position"]=1;
        r["seq"]=seq;
        r["itemId"]=QString::number(seq);
        r["kind"]=kind;
        r["text"]=text;
        r["expires"]=200;
        r["created"]=1;
        return r;
    };
    const auto input=row(0,"input","owned");
    QJsonObject page{{"ownerId","fixture"},{"human","phone"},{"now",100},{"next",3},
        {"sources",QJsonArray{source}},{"rows",QJsonArray{input,row(2,"result","done"),row(1,"message","12"),input}}};
    QFile file(qEnvironmentVariable("STUDIO_CHAT_SAMPLE"));
    if (!file.fileName().isEmpty()) {
        QVERIFY(file.open(QIODevice::ReadOnly));
        page=QJsonDocument::fromJson(file.readAll()).object();
    }
    const auto owner=page["ownerId"].toString(), human=page["human"].toString();
    int reads=0,downloads=0;
    studio.setRelay([&](QString path,QJsonObject body,auto done) {
        if (path=="download") { QVERIFY(body["history"].toBool()); ++downloads; }
        if (path!="history") { done(404,{}); return; }
        QCOMPARE(body["chat_version"].toInt(),1);
        QCOMPARE(body["history_batch"].toInt(),1);
        QVERIFY(body["recent_desktop"].toBool());
        ++reads;
        done(200,page);
    });
    for (int i=1;i<=2;++i) {
        studio.configure(owner,human,{});
        QTRY_COMPARE(reads,i);
        QCOMPARE(studio.recent().size(),1);
        const auto recent=studio.recent().first();
        QVERIFY(studio.select(recent.key,recent.device));
        const auto messages=studio.messages();
        QCOMPARE(messages.size(),3);
        QCOMPARE(messages.at(0).direction,RemoteIMMessageDirection::Outgoing);
        QCOMPARE(messages.at(1).text,QStringLiteral("12"));
        QCOMPARE(messages.at(2).text,QStringLiteral("done"));
        QVERIFY(!studio.send("blocked",{},false).isEmpty());
        QVERIFY(client.last.isEmpty());
    }
    if (!file.fileName().isEmpty()) QCOMPARE(downloads,2);
    // A fresh device receives the image without a phone request or task.
    auto picture=row(1000002,"attachment","image");
    picture["itemId"]="standalone";
    picture["turnId"]="standalone";
    picture["fileId"]="object";
    picture["attachment"]=QJsonObject{{"kind","image"},{"name","design.png"},{"size",23}};
    page["sources"]=QJsonArray{source};
    auto share=picture;
    share["turnId"]="report";
    share["itemId"]="report";
    share["fileId"]="report-file";
    share["seq"]=1000003;
    share["attachment"]=QJsonObject{{"kind","file"},{"name","remote-im-diff-old.html"},{"size",23}};
    page["rows"]=QJsonArray{picture,picture,share,share};
    page["now"]=100;
    studio.configure(owner,human,{});
    QTRY_COMPARE(reads,3);
    QCOMPARE(studio.recent().size(),1);
    const auto recent=studio.recent().first();
    QVERIFY(studio.select(recent.key,recent.device));
    QCOMPARE(studio.messages().size(),2);
    QCOMPARE(studio.messages().first().direction,RemoteIMMessageDirection::Incoming);
    QVERIFY(studio.messages().first().text.contains("design.png"));
    QVERIFY(studio.messages().last().text.contains("remote-im-diff-old.html"));
    QVERIFY(!studio.messages().last().hasToolCard);
    QVERIFY(client.last.isEmpty());
    page["sources"]=QJsonArray{};
    studio.configure(owner,human,{});
    QTRY_COMPARE(reads,4);
    QVERIFY(studio.recent().isEmpty());
}

// Exercise the actual conversation list. The same room may be opened from
// Contacts, where the directory uses the same cached last-message preview.
void MainWindowLayoutTest::studioMarkdownInConversationList() {
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    RemoteIMApplication app("local-owner", std::make_unique<StudioFixture>());
    app.connectToService(123456, "local-only");
    const QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","current"},
                             {"deviceName","Office"},{"platform","windows"}};
    const auto raw = QStringLiteral("**完成** `abc123` [记录](https://example.com/") +
                     QString(240, 'a') + QStringLiteral(") 已同步");
    const auto plain = QStringLiteral("完成 abc123 记录 已同步");
    QJsonObject row = source;
    row["session"]="room";
    row["turnId"]="turn";
    row["itemId"]="input";
    row["position"]=1;
    row["created"]=1;
    row["expires"]=200;
    row["seq"]=0;
    row["kind"]="input";
    row["text"]="检查状态";
    QJsonArray rows{row};
    row["itemId"]="reply";
    row["seq"]=1;
    row["kind"]="message";
    row["created"]=2;
    row["text"]=raw;
    rows.append(row);
    MainWindow window(app);
    auto* studio=window.findChild<StudioSessions*>();
    auto* list=window.findChild<QListWidget*>("conversationList");
    QVERIFY(studio && list);
    window.setMaiChatAccountIdProvider([owner] { return owner; });
    studio->setRelay([&](QString path,QJsonObject request,auto done) {
        if (path!="history") { done(404,QJsonObject{}); return; }
        done(200,QJsonObject{{"ownerId",owner},{"human","local-owner"},{"now",100},{"next",2},
            {"sources",QJsonArray{source}},{"rows",request["after"].toInt() == 0 ? rows : QJsonArray{}}});
    });
    window.setStudioDevicesProvider([owner](auto done) {
        done(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"devices",QJsonArray{}}},QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    studio->refresh();
    QTRY_COMPARE(studio->recent().size(),1);
    QTRY_COMPARE(list->count(),1);
    QCOMPARE(list->item(0)->data(Qt::UserRole + 2).toString(),plain);
    QVERIFY(list->item(0)->data(Qt::AccessibleTextRole).toString().endsWith(plain));
    const auto recent=studio->recent().first();
    QVERIFY(studio->select(recent.key,recent.device));
    QCOMPARE(studio->entries().first().detail,plain);
    QCOMPARE(studio->messages().last().text,raw);
    if (const auto path=qEnvironmentVariable("MAICHAT_RECENT_CAPTURE"); !path.isEmpty())
        QVERIFY(list->grab().save(path));
}

void MainWindowLayoutTest::studioInterleavesTurnsByMessageTime() {
    // The user sent follow-ups at 12:19, 12:20 and 12:22 while an older
    // turn was still running. Server history is grouped by turn and sequence.
    StudioFixture client;
    StudioSessions studio(client);
    const QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","current"},
                             {"deviceName","Office"},{"platform","mac"}};
    QJsonArray rows;
    const auto add = [&](QString turn, int position, int seq, int minute, QString text) {
        auto row=source;
        row["session"]="room";
        row["turnId"]=turn;
        row["position"]=position;
        row["seq"]=seq;
        row["itemId"]=turn+"-"+QString::number(seq);
        row["kind"]=seq ? "message" : "input";
        row["text"]=text;
        row["expires"]=2000000;
        row["created"]=minute*60000;
        rows.append(row);
    };
    add("first",1,0,18,"original");
    add("first",1,2,25,"latest reply");
    add("first",1,1,24,"earlier reply");
    add("second",2,0,19,"follow-up 1");
    add("third",3,0,20,"follow-up 2");
    add("fourth",4,0,22,"follow-up 3");
    // Joined follow-ups finish independently but must not bury the real reply.
    for (int n = 2; n <= 4; ++n) {
        add(QStringList{"second","third","fourth"}.at(n-2), n, 1, 26, "已合并到本轮处理");
        auto receipt = rows.last().toObject();
        receipt["kind"] = "result";
        rows.replace(rows.size() - 1, receipt);
    }
    studio.setRelay([&](QString path,QJsonObject,auto done) {
        if (path!="history") return;
        done(200,{{"ownerId","fixture"},{"human","phone"},{"sources",QJsonArray{source}},
                  {"rows",rows},{"now",1600000},{"next",9}});
    });
    studio.configure("fixture","phone",{});
    QTRY_COMPARE(studio.recent().size(),1);
    const auto recent=studio.recent().first();
    QVERIFY(studio.select(recent.key,recent.device));
    QStringList texts;
    for (const auto& message : studio.messages()) texts.append(message.text);
    QCOMPARE(texts,QStringList({"original","follow-up 1","follow-up 2","follow-up 3","earlier reply","latest reply"}));
    QCOMPARE(recent.time,25*60000);
    QCOMPARE(recent.preview,QStringLiteral("latest reply"));
    QCOMPARE(studio.entries().first().detail,recent.preview);
    QVERIFY(!studio.activity().active);
}

// The directory and historical messages describe the same room. Opening
// it from Recents must preserve every row without rebuilding a second store.
void MainWindowLayoutTest::studioLargeHistory() {
    StudioFixture client;
    StudioSessions studio(client);
    const auto owner=QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","original"},
                       {"deviceName","Offline"},{"platform","mac"}};
    QJsonArray rows;
    for (int i=0;i<3000;++i) {
        auto r=source;
        r["session"]="room";
        r["turnId"]="desktop-"+QString::number(i);
        r["position"]=i+1;
        r["seq"]=1;
        r["itemId"]=QString::number(i);
        r["text"]="line "+QString::number(i);
        r["expires"]=200;
        r["created"]=i+1;
        rows.append(r);
    }
    bool ready=false;
    studio.setRelay([&](QString path,QJsonObject,auto done) {
        if (path!="history") { done(404,{}); return; }
        done(200,{{"ownerId",owner},{"human","phone"},{"now",100},{"next",rows.size()},
                  {"sources",QJsonArray{source}},{"rows",rows}});
        ready=true;
    });
    studio.configure(owner,"phone",{});
    auto directory=source;
    directory["revision"]=1;
    directory["titles"]=QJsonObject{{"room","Project"}};
    studio.acceptDirectory(owner,directory);
    QElapsedTimer timer;
    timer.start();
    QTRY_VERIFY(ready);
    const auto load=timer.restart();
    const auto recent=studio.recent();
    QCOMPARE(recent.size(),1);
    QCOMPARE(recent.first().preview,QString("line 2999"));
    const auto list=timer.restart();
    QVERIFY(studio.select(recent.first().key,recent.first().device));
    const auto messages=studio.messages();
    QCOMPARE(messages.size(),rows.size());
    QCOMPARE(messages.first().text,QString("line 0"));
    const auto open=timer.restart();
    for (int n=0;n<3;++n) {
        QCOMPARE(studio.recent().first().preview,messages.last().text);
        const auto refresh=studio.messages();
        QCOMPARE(refresh.last().id,messages.last().id);
        QVERIFY(refresh.isSharedWith(messages));
    }
    qInfo()<<"Studio 3000 ms load/list/open/repeat"<<load<<list<<open<<timer.elapsed()/3.0;
    studio.configure({}, {}, {});
    QVERIFY(studio.recent().isEmpty());
    QVERIFY(studio.messages().isEmpty());
}

void MainWindowLayoutTest::studioPublicHistory() {
    StudioFixture client;
    StudioSessions studio(client);
    QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","original"},
                       {"deviceName","Offline"},{"platform","mac"}};
    auto row=[&](int seq,QString text){
        auto r=source;
        r["session"]="room";
        r["turnId"]="desktop-12345678-1234-4abc-8def-123456789abc";
        r["position"]=1;
        r["seq"]=seq;
        r["itemId"]=QString::number(seq);
        r["text"]=text;
        r["expires"]=200;
        r["created"]=1;
        return r;
    };
    QJsonObject page{{"ownerId","fixture"},{"human","phone"},{"now",100},{"next",3},
        {"sources",QJsonArray{source}},{"rows",QJsonArray{row(2,"second"),row(1,"first"),row(2,"second")}},
        {"expected",QJsonArray{"first","second"}}};
    QFile file(qEnvironmentVariable("STUDIO_PUBLIC_PAGE"));
    if (!file.fileName().isEmpty()) {
        QVERIFY(file.open(QIODevice::ReadOnly));
        page=QJsonDocument::fromJson(file.readAll()).object();
    }
    const auto owner=page["ownerId"].toString(), human=page["human"].toString();
    const auto expected=page.take("expected").toArray();
    QVERIFY(!expected.isEmpty());
    int reads=0;
    studio.setRelay([&](QString path,QJsonObject body,auto done) {
        if (path!="history") { done(404,{}); return; }
        QCOMPARE(body["after"].toInteger(),0);
        ++reads;
        done(200,page);
    });
    for (int i=1;i<=2;++i) {
        studio.configure(owner,human,{});
        QTRY_COMPARE(reads,i);
        QCOMPARE(studio.recent().size(),1);
        const auto recent=studio.recent().first();
        QVERIFY(studio.select(recent.key,recent.device));
        const auto messages=studio.messages();
        QCOMPARE(messages.size(),expected.size());
        for (int k=0;k<messages.size();++k) {
            QVERIFY(messages.at(k).text==expected.at(k).toString());
            QVERIFY(!messages.at(k).hasToolCard);
            QCOMPARE(messages.at(k).direction,RemoteIMMessageDirection::Incoming);
        }
        QCOMPARE(studio.unread(),0);
        QVERIFY(!studio.send("blocked",{},false).isEmpty());
        QVERIFY(client.last.isEmpty());
    }
    page["sources"]=QJsonArray{};
    studio.configure(owner,human,{});
    QTRY_COMPARE(reads,3);
    QVERIFY(studio.recent().isEmpty());
}

void MainWindowLayoutTest::studioDirectoryFromServer() {
    StudioFixture client;
    StudioSessions studio(client);
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QJsonObject entry{{"deviceId","mac1"},{"imUserId","ms_mac"},{"deviceName","Desk"},
                      {"platform","mac"},{"revision",1},{"titles",QJsonObject{{"room","Project"}}}};
    studio.setRelay([&](QString path,QJsonObject,auto done) {
        if (path=="directory") done(200, QJsonObject{{"ownerId",owner},{"studios",QJsonArray{entry}}});
        else done(404, QJsonObject{});
    });
    studio.configure(owner,"local-owner",[&](auto reply){
        reply(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"devices",QJsonArray{}}},QString());
    });
    studio.refresh();
    QTRY_COMPARE_WITH_TIMEOUT(studio.friends({}).size(),1,2000);
    studio.list("mac1");
    QCOMPARE(studio.entries().size(),1);
    QCOMPARE(studio.entries().first().title,QStringLiteral("Project"));
    QVERIFY(studio.select(studio.entries().first().key));
    QVERIFY(!studio.send("offline",{},false).isEmpty());
    QVERIFY(client.last.isEmpty());
    auto update=entry;
    update["revision"]=2;
    update["titles"]=QJsonObject{{"room","Updated"}};
    studio.acceptDirectory("another-account",update);
    QCOMPARE(studio.title(),QStringLiteral("Project"));
    studio.acceptDirectory(owner,update);
    studio.acceptDirectory(owner,entry);
    QCOMPARE(studio.title(),QStringLiteral("Updated"));
    update["revision"]=3;
    update["titles"]=QJsonObject{};
    studio.acceptDirectory(owner,update);
    QVERIFY(studio.entries().isEmpty());
    studio.configure({}, {}, {});
    QVERIFY(studio.friends({}).isEmpty());
}

void MainWindowLayoutTest::studioDirectoryHeaderShowsDeviceAndSyncState() {
    const auto owner=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QString nickname=QStringLiteral("设计工作室");
    const QString computer=QStringLiteral("U-0GTEST-105-Office-Workstation");
    auto client=std::make_unique<StudioFixture>();
    auto* fixture=client.get();
    RemoteIMApplication app("local-owner",std::move(client));
    app.connectToService(123456,"local-only");
    MainWindow window(app);
    window.resize(1120,760);
    window.setMaiChatAccountIdProvider([owner]{return owner;});
    window.setMaiChatNicknameProvider([nickname]{return nickname;});
    auto* studio=window.findChild<StudioSessions*>();
    QVERIFY(studio);
    int requests=0;
    studio->setRelay([&](QString path,QJsonObject,auto done) {
        if (path!="directory") { done(404,QJsonObject{}); return; }
        QJsonObject entry{{"deviceId","mac1"},{"imUserId","ms_mac"},{"deviceName",computer},
            {"platform","mac"},{"revision",++requests},{"titles",QJsonObject{
                {"one","项目计划"},{"two","设计评审"},{"three","版本发布"}}}};
        done(200,QJsonObject{{"ownerId",owner},{"studios",QJsonArray{entry}}});
    });
    window.setStudioDevicesProvider([owner](auto reply){
        reply(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"devices",QJsonArray{}}},QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.findChild<QPushButton*>("contactsNavButton")->click();
    auto* directory=window.findChild<QListWidget*>("contactsList");
    auto* sessions=window.findChild<QListWidget*>("studioList");
    QVERIFY(directory && sessions);
    QTRY_COMPARE(directory->count(),1);
    // An offline, single-device snapshot has three sessions and no local
    // messages. Neither the installation ordinal nor unread count is three.
    QTRY_COMPARE(directory->item(0)->data(Qt::UserRole + 18).toInt(),3);
    QVERIFY(directory->item(0)->data(Qt::AccessibleDescriptionRole).toString().contains("3"));
    QTest::mouseClick(directory->viewport(),Qt::LeftButton,Qt::NoModifier,
                      directory->visualItemRect(directory->item(0)).center());
    QTRY_VERIFY(sessions->isVisible());
    QTRY_COMPARE(sessions->count(),3);
    const auto capture=qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    QTest::qWait(180);
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/offline.png"));
    auto* header=window.findChild<QWidget*>("studioDirectoryHeader");
    auto* title=window.findChild<QLabel*>("studioDirectoryTitle");
    auto* status=window.findChild<QLabel*>("studioDirectoryStatus");
    QVERIFY(header && title && status);
    QVERIFY(header->isVisible() && header->isAncestorOf(status));
    QVERIFY(!window.findChild<QAbstractButton*>("studioRefresh"));
    QVERIFY(header->findChildren<QAbstractButton*>().isEmpty());
    QCOMPARE(title->toolTip(),nickname+" · "+computer);
    QCOMPARE(status->text(),QStringLiteral("离线"));
    QVERIFY(status->toolTip().contains("上次同步"));
    QVERIFY(status->fontMetrics().height()<title->fontMetrics().height());
    QVERIFY(status->mapTo(header,QPoint()).y()>=title->mapTo(header,QPoint()).y()+title->height());
    auto* pane=window.findChild<QWidget*>("conversationPane");
    QVERIFY(pane);
    // The title can use all remaining space, even in the narrowest sidebar.
    if (!capture.isEmpty())
        QVERIFY(pane->grab(QRect(0,0,pane->width(),header->height()+UiZoom::s(220))).save(capture+"/directory.png"));
    pane->setFixedWidth(UiZoom::s(220));
    QTest::qWait(100);
    QVERIFY(status->fontMetrics().horizontalAdvance(status->text()) <= status->width());
    QCOMPARE(title->geometry().right(),header->layout()->contentsRect().right());
    if (!capture.isEmpty()) QVERIFY(header->grab().save(capture+"/narrow.png"));
    // Login supplies one snapshot. Renames, additions and removals come
    // from the authenticated push without re-opening the directory.
    QCOMPARE(requests,1);
    const auto selected=studio->entries().first();
    QVERIFY(studio->select(selected.key));
    const QJsonObject renamed{{selected.sessionId,"新的项目名"},{"other","新会话"}};
    QJsonObject change{{"deviceId","mac1"},{"imUserId","ms_mac"},{"deviceName",computer},
                       {"platform","mac"},{"revision",2},{"titles",renamed}};
    window.acceptStudioDirectory(owner,change);
    QTRY_COMPARE(sessions->count(),2);
    QCOMPARE(studio->selected(),selected.key);
    QCOMPARE(studio->title(),QStringLiteral("新的项目名"));
    change["revision"]=1;
    change["titles"]=QJsonObject{};
    window.acceptStudioDirectory(owner,change);
    QCOMPARE(sessions->count(),2);
    QCOMPARE(requests,1);
    QVERIFY(fixture->last.isEmpty());
    window.findChild<QPushButton*>("messagesNavButton")->click();
    QTRY_VERIFY(!header->isVisible());
    QVERIFY(window.findChild<QListWidget*>("conversationList")->isVisible());
    QVERIFY(window.findChild<QPushButton*>("addConversationButton")->isVisible());
    auto* toolbar=window.findChild<QWidget*>("conversationToolbar");
    QVERIFY(toolbar && toolbar->isVisible());
    QCOMPARE(toolbar->height()+1,window.findChild<QWidget*>("chatHeader")->height());
    window.findChild<QPushButton*>("contactsNavButton")->click();
    QTRY_VERIFY(directory->isVisible());
    QTRY_COMPARE(directory->item(0)->data(Qt::UserRole + 18).toInt(),2);
    change["revision"]=3;
    window.acceptStudioDirectory(owner,change);
    QTRY_COMPARE(directory->item(0)->data(Qt::UserRole + 18).toInt(),0);
    QVERIFY(directory->item(0)->data(Qt::AccessibleDescriptionRole).toString().isEmpty());
    QCOMPARE(requests,1);
    app.connectToService(123456,"local-only");
    QTRY_COMPARE(requests,2);
    QTRY_COMPARE(studio->friends(nickname).size(),1);
    QVERIFY(fixture->last.isEmpty());
}

namespace {
// Exercise the receiving installation without a real mailbox or account.
    struct AttachmentTestChannel final : WorkstationChannel {
        Receiver receive;
        Changed roster;
        void subscribe(Changed r, Receiver cb) override { roster = r; receive = cb; }
        void setRelay(Relay) override {}
        void configure(QString, QString, Loader) override {}
        Roster devices{{"pc", {"PC", "im-pc", "windows", 4102444800000LL, "grant"}}};
        void refresh() override { roster(devices, {}); }
        QJsonObject sent;
        bool defer = false;
        int sentCount = 0;
        Submitted pending;
        void send(const QString&, const QByteArray& data, const QString&, const QString&, Submitted done) override {
            ++sentCount;
            sent = QJsonDocument::fromJson(data).object()["studio"].toObject();
            if (defer) pending = std::move(done);
            else done(Submission::Accepted);
        }
    };
}

void MainWindowLayoutTest::studioApprovalLifetime() {
    auto channel = std::make_unique<AttachmentTestChannel>();
    auto* wire = channel.get();
    StudioSessions studio(std::move(channel));
    studio.configure(QUuid::createUuid().toString(QUuid::WithoutBraces), "local-owner", {});
    studio.refresh();
    const QJsonObject from{{"device","owner"},{"session","inbox"}}, to{{"device","pc"},{"session","room"}};
    const auto uuid=[] { return QUuid::createUuid().toString(QUuid::WithoutBraces); };
    const auto input=uuid();
    const auto send=[&](QJsonObject f,bool copy) {
        f["ns"]="maistudio.session";
        f["v"]=1;
        f["from"]=copy?from:to;
        f["to"]=copy?to:from;
        WorkstationChannel::Delivery item;
        item.sender=copy?"local-owner":"im-pc";
        item.projection=copy;
        item.data=QJsonDocument(f).toJson(QJsonDocument::Compact);
        QCOMPARE(wire->receive(item),WorkstationChannel::Outcome::Stored);
    };
    send({{"id",input},{"kind","input"},{"text","test"}},true);
    QCOMPARE(studio.recent().size(),1);
    QVERIFY(studio.select(studio.recent().first().key,"pc"));
    const auto id=uuid();
    QJsonObject prompt{{"id",id},{"command","echo test"},{"expiresAt",QDateTime::currentMSecsSinceEpoch()+60000}};
    const auto ask=[&] {
        QJsonObject progress{{"state","approval"},{"turnId","runtime"},{"approval",prompt}};
        send({{"id",uuid()},{"kind","progress"},{"replyTo",input},
              {"text",QString::fromUtf8(QJsonDocument(progress).toJson(QJsonDocument::Compact))}},false);
    };
    ask();
    QVERIFY(studio.approval().id.isEmpty()); // A legacy grant cannot enable controls.
    wire->devices["pc"].native=true;
    studio.refresh();
    prompt["id"]="INVALID";
    ask();
    QVERIFY(studio.approval().id.isEmpty());
    prompt["id"]=id;
    prompt["expiresAt"]=1;
    ask();
    QVERIFY(studio.approval().id.isEmpty());
    prompt["expiresAt"]=QDateTime::currentMSecsSinceEpoch()+60000;
    ask();
    const auto shown=studio.approval();
    QCOMPARE(shown.id,id);
    studio.saveDraft("draft", {});
    wire->devices["pc"].online=false;
    studio.refresh();
    studio.decide(shown,true);
    QCOMPARE(wire->sentCount,0);
    wire->devices["pc"].online=true;
    studio.refresh();
    wire->defer=true;
    studio.decide(shown,false);
    studio.decide(shown,true);
    QCOMPARE(wire->sentCount,1);
    QVERIFY(studio.approval().submitted);
    wire->pending(WorkstationChannel::Submission::Failed);
    QVERIFY(!studio.approval().submitted);
    QCOMPARE(studio.draft()["text"].toString(),"draft");
    studio.decide(shown,true);
    QCOMPARE(wire->sentCount,2);
    wire->devices["pc"].grant="replacement";
    studio.refresh();
    wire->pending(WorkstationChannel::Submission::Failed);
    QVERIFY(studio.approval().id.isEmpty());
    studio.decide(shown,true);
    QCOMPARE(wire->sentCount,2);
}

void MainWindowLayoutTest::studioFileArchive_data() {
    QTest::addColumn<bool>("fromWire");
    QTest::newRow("presentation") << false;
    QTest::newRow("history") << true;
}

// A test-account capture is supplied externally. Keep the presentation
// contract separate from the real history and shared protocol acceptance.
void MainWindowLayoutTest::studioFileArchive() {
    QFETCH(bool,fromWire);
    QFile capture(qEnvironmentVariable("MAICHAT_FC1_HISTORY"));
    if (capture.fileName().isEmpty()) QSKIP("Optional FC1 archive");
    QVERIFY(capture.open(QIODevice::ReadOnly));
    const auto archive=QJsonDocument::fromJson(capture.readAll()).object();
    const auto rows=archive["rows"].toArray();
    QCOMPARE(rows.size(),5);
    const auto first=rows.first().toObject();
    auto channel=std::make_unique<AttachmentTestChannel>();
    channel->devices={{first["deviceId"].toString(),{"PC",first["imUserId"].toString(),"windows",
                       4102444800000LL,first["grantId"].toString()}}};
    StudioSessions studio(std::move(channel));
    QList<RemoteIMMessage> messages;
    if (fromWire) {
        studio.setRelay([&](QString operation,QJsonObject,auto done) {
            if (operation=="history") done(200,archive);
            else done(404,{});
        });
        studio.configure(archive["ownerId"].toString(),archive["human"].toString(),{});
        studio.refresh();
        QTRY_COMPARE(studio.recent().size(),1);
        auto recent=studio.recent().first();
        QVERIFY(studio.select(recent.key,recent.device));
        messages=studio.messages();
        QCOMPARE(messages.size(),rows.size());
    }
    QWidget page;
    auto* layout=new QVBoxLayout(&page);
    QList<RemoteIMToolCardWidget*> cards;
    QSet<QString> actions;
    for (int i=0;i<rows.size();++i) {
        const auto row=rows.at(i).toObject();
        if (row["kind"]=="input") {
            if (fromWire) QVERIFY(!messages.at(i).hasToolCard && messages.at(i).direction==RemoteIMMessageDirection::Outgoing);
            continue;
        }
        const auto parts=QJsonDocument::fromJson(row["text"].toString().toUtf8()).object()["parts"].toArray();
        QCOMPARE(parts.size(),1);
        const auto part=parts.first().toObject(), file=part["file"].toObject(), detail=row["detail"].toObject();
        QVERIFY(part["tool"]=="fileChange" && part["state"]=="completed");
        const auto id=row["itemId"].toString();
        QJsonObject item{{"file",file},{"content",detail["content"]},{"truncated",detail["truncated"]}};
        QJsonObject card{{"scopeKey","[\"studio\",\"pc\",\"room\"]"},{"toolType","fileChange"},
                         {"phase","completed"},{"itemId",id},{"item",item}};
        if (fromWire) {
            QVERIFY(messages.at(i).hasToolCard);
            card=messages.at(i).toolCardPresentation->card;
            const auto received=card["item"].toObject();
            QVERIFY(card["itemId"]==id && card["turnId"]==row["turnId"]);
            QVERIFY(received["file"]==file && received["content"]==detail["content"]
                    && received["truncated"]==detail["truncated"]);
        }
        QVERIFY(studioFileCompleted(card));
        actions.insert(file["action"].toString());
        auto* widget=new RemoteIMToolCardWidget(id,&page);
        widget->setPreparedCard(prepareRemoteIMToolCardPresentation(
            QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact))));
        layout->addWidget(widget);
        cards.append(widget);
    }
    QCOMPARE(actions,QSet<QString>({"add","update","rename","delete"}));
    layout->addStretch();
    page.resize(520,760);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    for (auto* widget:cards) {
        QVERIFY(!widget->isExpanded());
        QTest::mouseClick(widget->disclosureButton(),Qt::LeftButton);
    }
    for (auto* widget:cards) {
        QVERIFY(widget->isExpanded());
        auto* code=widget->findChild<QPlainTextEdit*>();
        QVERIFY(code && code->isReadOnly() && !code->toPlainText().isEmpty());
    }
    const auto dir=qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    QTest::qWait(80);
    if (!dir.isEmpty()) QVERIFY(page.grab().save(dir+(fromWire?"/fc1-wire.png":"/fc1-presentation.png")));
    if (!fromWire) return;

    // A fresh client can arrive before the archive body. Replay the same
    // summary, then a miss, then the real response and a cached second read.
    auto partial=archive;
    auto pending=rows;
    auto summary=first;
    const auto reply=summary.take("detail").toObject();
    pending[0]=summary;
    partial["rows"]=pending;
    int reads=0;
    studio.setRelay([&](QString operation,QJsonObject body,auto done) {
        if (operation=="history") return done(200,partial);
        if (operation!="detail") return done(404,{});
        QCOMPARE(body.size(),5);
        for (auto field:{"device","grant","session","turn","item"})
            QVERIFY(body[field]==reply[field]);
        if (++reads<=2) done(404,{});
        else done(200,reply);
    });
    studio.configure(archive["ownerId"].toString(),archive["human"].toString(),{});
    studio.refresh();
    QTRY_COMPARE(studio.recent().size(),1);
    const auto recent=studio.recent().first();
    QVERIFY(studio.select(recent.key,recent.device));
    QTRY_COMPARE(reads,1);
    for (int i=0;i<3;++i) {
        const auto current=studio.messages();
        QCOMPARE(current.size(),5);
        QVERIFY(current.first().toolCardPresentation);
        const auto card=current.first().toolCardPresentation->card;
        QCOMPARE(card["item"].toObject()["content"].isString(),i==2);
        bool returned=false;
        studio.readCommand(card,[&](QJsonObject result,QString error) {
            returned=true;
            QCOMPARE(error.isEmpty(),i>0);
            if (i>0) QVERIFY(result["content"]==reply["content"] && result["truncated"]==reply["truncated"]);
        });
        QVERIFY(returned);
        QCOMPARE(reads,i==0?2:3);
    }
}

void MainWindowLayoutTest::studioAttachmentsStaySeparateFromChanges() {
    const QString turn="desktop-12345678-1234-4abc-8def-123456789abc";
    const auto owner=QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto channel=std::make_unique<AttachmentTestChannel>();
    auto* fixture=channel.get();
    StudioSessions studio(std::move(channel));
    studio.configure(owner,"local-owner",{});
    const auto hash=[](const QString& text) {
        return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(),QCryptographicHash::Sha256).toHex());
    };
    const auto account=owner+"/local-owner";
    const auto key=hash(account+"/pc/im-pc/room/grant");
    // Restore a previously validated FC1 step, then deliver actual machine
    // attachments. Even a caption containing the entire card is just text.
    const QString id(64,'f');
    const QJsonObject file{{"path","App/Login.swift"},{"action","update"},{"additions",2},{"deletions",1}};
    QJsonObject card{{"scopeKey","[\"studio\",\"pc\",\"room\"]"},{"toolType","fileChange"},
                     {"phase","completed"},{"itemId",id},{"item",QJsonObject{{"file",file}}}};
    const auto text=QString::fromUtf8(QJsonDocument(card).toJson(QJsonDocument::Compact));
    const QJsonObject part{{"itemId",id},{"seq",1},{"text","Login.swift"},{"toolCard",text}};
    const QJsonObject step{{"published",true},{"id",turn},{"time",1},{"commentary",QJsonArray{part}}};
    const QJsonObject room{{"im","im-pc"},{"device","pc"},{"session","room"},{"rows",QJsonArray{step}}};
    QFile cache(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                +"/Studio/"+hash(account)+"/"+key+".json");
    QVERIFY(cache.open(QIODevice::WriteOnly));
    QVERIFY(cache.write(QJsonDocument(room).toJson())>0);
    cache.close();
    studio.refresh();
    QVERIFY(studio.select(key,"pc"));
    QCOMPARE(studio.messages().size(),1);
    QVERIFY(studio.messages().first().hasToolCard);
    int count=1;
    for (QString name : {"Login.swift","Existing.cpp","remote-im-diff-old.html"}) {
        QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"id",QString::number(count)},{"kind","attachment"},
            {"from",QJsonObject{{"device","pc"},{"session","room"}}},
            {"to",QJsonObject{{"device","owner"},{"session","inbox"}}},{"text",text}};
        if (count==1) frame["replyTo"]=turn;
        WorkstationChannel::Delivery item;
        item.sender="im-pc";
        item.name=name;
        item.size=3;
        item.data=QJsonDocument(QJsonObject{{"namespace","multi-ai-code"},{"version",2},{"origin","machine"},
            {"studio",frame},{"attachment",QJsonObject{{"name",name},{"kind","file"},{"size",3}}}}).toJson();
        item.download=[](QString path,WorkstationChannel::Finish done) {
            QFile payload(path);
            QVERIFY(payload.open(QIODevice::WriteOnly));
            QCOMPARE(payload.write("abc"),3);
            payload.close();
            done(true);
        };
        QCOMPARE(fixture->receive(item),WorkstationChannel::Outcome::Downloading);
        QCOMPARE(fixture->receive(item),WorkstationChannel::Outcome::Stored);
        ++count;
        const auto rows=studio.messages();
        QCOMPARE(rows.size(),count);
        QVERIFY(rows.first().hasToolCard && !rows.first().hasFile);
        QVERIFY(rows.last().hasFile && !rows.last().hasToolCard && rows.last().toolCardJson.isEmpty());
        QVERIFY(rows.last().id!=rows.first().id);
    }
}

void MainWindowLayoutTest::studioDraftKeepsHistory() {
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto hash = [](const QString& text) {
        return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
    };
    const auto account = owner + "/local-owner";
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation)
                      + "/Studio/" + hash(account) + "/";
    QVERIFY(!QDir(root).exists());
    const auto cleanup = qScopeGuard([root] { QDir(root).removeRecursively(); });
    const auto key = [&](const QString& room) { return hash(account + "/pc/im-pc/" + room + "/grant"); };
    const auto read = [&](const QString& room) {
        QFile file(root + key(room) + ".json");
        return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
    };
    const auto draftText = [&](const QString& room) { return read(room)["draft"].toObject()["text"].toString(); };
    {
        auto channel = std::make_unique<AttachmentTestChannel>();
        auto* fixture = channel.get();
        StudioSessions studio(std::move(channel));
        studio.configure(owner, "local-owner", {});
        for (const QString name : {QString("room"), QString("other")}) {
            QJsonArray rows;
            const int count = name == "room" ? 3000 : 1;
            for (int i = 0; i < count; ++i)
                rows.append(QJsonObject{{"id",QString::number(i)},{"out",true},{"time",i+1},{"text","line "+QString::number(i)}});
            const QJsonObject room{{"im","im-pc"},{"device","pc"},{"session",name},{"rows",rows},
                                   {"draft",QJsonObject{{"text","old"}}}};
            QFile file(root + key(name) + ".json");
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write(QJsonDocument(room).toJson(QJsonDocument::Compact)) > 0);
        }
        studio.refresh();
        QVERIFY(studio.select(key("room"), "pc"));
        QCOMPARE(studio.draft()["text"].toString(), QString("old"));
        const auto messages = studio.messages();
        QCOMPARE(messages.size(), 3000);
        const QList<ComposerAttachment> files{{ComposerAttachment::Kind::Image,"image.png",2}};
        QElapsedTimer timer;
        timer.start();
        int rebuilt = 0;
        for (int i = 0; i < 24; ++i) {
            studio.saveDraft(QString(i+1,'x'), files);
            if (!studio.messages().isSharedWith(messages)) ++rebuilt;
        }
        qInfo() << "Studio 3000 rows, 24 edits + reads (us), rebuilds" << timer.nsecsElapsed()/1000 << rebuilt;
        QCOMPARE(studio.draft()["text"].toString(), QString(24,'x'));
        const auto entries = studio.entries();
        QVERIFY(std::any_of(entries.cbegin(), entries.cend(), [&](const auto& entry) {
            return entry.key == key("room") && entry.detail == QStringLiteral("[草稿]");
        }));
        // No event loop turn yet. A keystroke must never commit the room inline.
        QCOMPARE(draftText("room"), QString("old"));
        QCOMPARE(rebuilt, 0);
        QVERIFY(studio.select(key("other"), "pc"));
        studio.saveDraft("second", {});
        QVERIFY(studio.select(key("room"), "pc"));
        QCOMPARE(studio.draft()["text"].toString(), QString(24,'x'));
        // Polling QFile while QSaveFile commits can deny the Windows rename.
        // Wait for both background writes, then inspect the actual files.
        QSignalSpy writes(&studio, &StudioSessions::draftWriteFinished);
        QTRY_COMPARE(writes.size(), 2);
        QCOMPARE(draftText("room"), QString(24,'x'));
        QCOMPARE(draftText("other"), QString("second"));
        QCOMPARE(read("room")["draft"].toObject()["attachments"].toArray().first().toObject()["position"].toInt(), 2);
        QVERIFY(studio.messages().isSharedWith(messages));
        // A live update must refresh its own preview, without rebuilding
        // the open conversation. The same event in this room must be visible.
        const auto project = [&](const QString& target) {
            WorkstationChannel::Delivery delivery;
            delivery.projection = true;
            delivery.sender = "local-owner";
            const QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"kind","input"},{"id","new-"+target},
                {"from",QJsonObject{{"device","owner"},{"session","inbox"}}},
                {"to",QJsonObject{{"device","pc"},{"session",target}}},{"text","added to "+target}};
            delivery.data = QJsonDocument(frame).toJson(QJsonDocument::Compact);
            return fixture->receive(delivery);
        };
        QCOMPARE(project("other"), WorkstationChannel::Outcome::Stored);
        const auto recent = studio.recent();
        QVERIFY(std::any_of(recent.cbegin(), recent.cend(), [&](const auto& row) {
            return row.key == key("other") && row.preview == "added to other";
        }));
        QVERIFY(studio.messages().isSharedWith(messages));
        QCOMPARE(project("room"), WorkstationChannel::Outcome::Stored);
        QCOMPARE(studio.messages().last().text, QString("added to room"));
        // Block atomic replacement in this test account. Failed background
        // and foreground writes must not discard the draft or submit a packet.
        const QString path = root + key("room") + ".json";
        QVERIFY(QFile::rename(path, path + ".bak"));
        QVERIFY(QDir().mkdir(path));
        QSignalSpy errors(&studio, &StudioSessions::problem);
        // A brief write failure must recover without another keystroke.
        writes.clear();
        studio.saveDraft("recover", files);
        QTRY_COMPARE(writes.size(), 1);
        QCOMPARE(writes.first().first().toString(), key("room"));
        QVERIFY(!writes.first().last().toBool());
        QVERIFY(QDir().rmdir(path));
        QVERIFY(QFile::rename(path + ".bak", path));
        QTRY_COMPARE(writes.size(), 2);
        QVERIFY(writes.last().last().toBool());
        QCOMPARE(draftText("room"), QString("recover"));
        QCOMPARE(errors.size(), 0);
        QVERIFY(QFile::rename(path, path + ".bak"));
        QVERIFY(QDir().mkdir(path));
        writes.clear();
        studio.saveDraft("retry", files);
        QTRY_COMPARE(errors.size(), 1);
        QCOMPARE(writes.size(), 2);
        QVERIFY(!studio.send("failed", QList<ComposerAttachment>{}).isEmpty());
        QCOMPARE(fixture->sentCount, 0);
        QCOMPARE(studio.draft()["text"].toString(), QString("retry"));
        QVERIFY(QDir().rmdir(path));
        QVERIFY(QFile::rename(path + ".bak", path));
        writes.clear();
        studio.saveDraft({}, {});
        QTRY_COMPARE(writes.size(), 1);
        QVERIFY(writes.first().last().toBool());
        const auto cleared = read("room");
        QCOMPARE(cleared["session"].toString(), QString("room"));
        QVERIFY(!cleared.contains("draft"));
        QVERIFY(studio.draft().isEmpty());
        studio.saveDraft("sent", {});
        QVERIFY(studio.send("sent", QList<ComposerAttachment>{}).isEmpty());
        QVERIFY(studio.draft().isEmpty());
        QVERIFY(studio.select(key("other"), "pc"));
        studio.saveDraft("switch account", {});
        studio.configure({}, {}, {});
        QCOMPARE(draftText("other"), QString("switch account"));
        studio.configure(owner, "local-owner", {});
        studio.refresh();
        QVERIFY(studio.select(key("room"), "pc"));
        QVERIFY(studio.draft().isEmpty());
        QCOMPARE(studio.messages().size(), 3002);
        studio.saveDraft("exit", {});
    }
    QCOMPARE(draftText("room"), QString("exit"));
    QCOMPARE(draftText("other"), QString("switch account"));
}

void MainWindowLayoutTest::studioAttachmentOnlyInput() {
    auto channel = std::make_unique<AttachmentTestChannel>();
    auto* fixture = channel.get();
    StudioSessions studio(std::move(channel));
    studio.configure(QUuid::createUuid().toString(QUuid::WithoutBraces), "local-owner", {});
    studio.refresh();
    using Outcome = WorkstationChannel::Outcome;
    WorkstationChannel::Delivery item;
    item.sender = "local-owner";
    item.projection = true;
    item.name = "studio-voice-3s.m4a";
    item.size = 3;
    int downloads = 0;
    bool stored = false;
    item.settle = [&](bool ok) { stored = ok; };
    item.download = [&](QString path, WorkstationChannel::Finish done) {
        ++downloads;
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write("abc"), 3);
        file.close();
        done(true);
    };
    QJsonObject frame{{"ns","maistudio.session"},{"v",1},{"kind","input"},{"id","audio"},
        {"from",QJsonObject{{"device","owner"},{"session","inbox"}}},
        {"to",QJsonObject{{"device","pc"},{"session","room"}}}};
    auto receive = [&] {
        const QJsonObject envelope{{"namespace","multi-ai-code"},{"version",2},{"origin","human"},{"studio",frame},
            {"attachment",QJsonObject{{"kind","file"},{"name",item.name},{"size",3}}}};
        item.data = QJsonDocument(envelope).toJson(QJsonDocument::Compact);
        return fixture->receive(item);
    };
    QCOMPARE(receive(), Outcome::Retry);
    frame["text"] = 42;
    QCOMPARE(receive(), Outcome::Retry);
    frame["text"] = " \n";
    QCOMPARE(receive(), Outcome::Retry);
    frame["text"] = "";
    item.data = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    QCOMPARE(fixture->receive(item), Outcome::Retry);
    QCOMPARE(downloads, 0);
    QCOMPARE(receive(), Outcome::Downloading);
    QVERIFY(stored);
    QCOMPARE(receive(), Outcome::Stored);
    item.size = 4;
    QCOMPARE(receive(), Outcome::Retry);
    QCOMPARE(downloads, 1);
    QCOMPARE(studio.recent().size(), 1);
    QVERIFY(studio.select(studio.recent().first().key, "pc"));
    QCOMPARE(studio.messages().size(), 1);
    QVERIFY(studio.messages().first().hasVoice && studio.messages().first().text.isEmpty());
    QVERIFY(!studio.send(" \n", {}, false).isEmpty());
    item.size = 3;
    frame["id"] = "literal";
    frame["text"] = "请听这条语音并回复";
    QCOMPARE(receive(), Outcome::Downloading);
    QCOMPARE(studio.messages().last().text, QStringLiteral("请听这条语音并回复"));
    QTemporaryDir tmp;
    QFile doc(tmp.filePath("original.txt"));
    QVERIFY(doc.open(QIODevice::WriteOnly));
    QCOMPARE(doc.write("abc"), 3);
    doc.close();
    const QString literal = QStringLiteral("  请查看文件\n  ");
    QVERIFY(studio.send(literal, doc.fileName(), false).isEmpty());
    QCOMPARE(fixture->sent["text"].toString(), literal);
    QCOMPARE(studio.messages().last().text, literal);

    // Staging a bad second file cannot send the first or consume the draft.
    using Kind = ComposerAttachment::Kind;
    QList<ComposerAttachment> files{{Kind::File, doc.fileName()}, {Kind::File, tmp.filePath("missing.txt")}};
    studio.saveDraft(literal, files);
    const auto draft = studio.draft();
    // Sending audio alone preserves pending text and even unsendable draft files.
    const auto recording = tmp.filePath("studio-voice-3s.m4a");
    QVERIFY(QFile::copy(doc.fileName(), recording));
    QVERIFY(studio.sendVoice(recording).isEmpty());
    QVERIFY(fixture->sent["text"].toString().isEmpty());
    QVERIFY(studio.messages().last().hasVoice);
    QCOMPARE(studio.messages().last().voice.durationSeconds, 3);
    QCOMPARE(studio.draft(), draft);
    QVERIFY(QFile::remove(recording));
    QVERIFY(QFileInfo::exists(studio.messages().last().voice.localPath));
    const auto before = fixture->sentCount;
    const auto rowCount = studio.messages().size();
    QVERIFY(!studio.send(literal, files).isEmpty());
    QCOMPARE(fixture->sentCount, before);
    QCOMPARE(studio.messages().size(), rowCount);
    QCOMPARE(studio.draft(), draft);

    // Leaving the room during an upload must not redirect the second original.
    files.last().path = doc.fileName();
    fixture->defer = true;
    QVERIFY(studio.send(literal, files).isEmpty());
    QCOMPARE(fixture->sentCount, before + 1);
    QCOMPARE(fixture->sent["text"].toString(), literal);
    QVERIFY(studio.draft().isEmpty());
    studio.leave();
    const auto firstDone = fixture->pending;
    firstDone(WorkstationChannel::Submission::Unknown);
    QTRY_COMPARE(fixture->sentCount, before + 2);
    QCOMPARE(fixture->sent["to"].toObject()["session"].toString(), "room");
    QVERIFY(fixture->sent["text"].toString().isEmpty());
    firstDone(WorkstationChannel::Submission::Accepted);
    fixture->pending(WorkstationChannel::Submission::Accepted);
    QCOMPARE(fixture->sentCount, before + 2);

}

// An IME composition can span background roster renewals. Neither the
// selected room nor its rendered tool messages should be remounted.
void MainWindowLayoutTest::studioTypingDuringRosterUpdate() {
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto client = std::make_unique<StudioFixture>();
    auto* fixture = client.get();
    RemoteIMApplication app("local-owner", std::move(client));
    app.connectToService(123456, "local-only");
    app.addContact("friend", "普通联系人");
    app.selectPeer("friend");
    QJsonObject device{{"device_id","pc"},{"device_name","PC"},{"im_user_id","ms_host"},
                       {"grant_id","grant"},{"online",true},{"platform","windows"},{"transport","tencent"}};
    const QJsonObject source{{"deviceId","pc"},{"imUserId","ms_host"},{"grantId","grant"},
                             {"deviceName","PC"},{"platform","windows"}};
    QJsonArray rows;
    for (int i = 1; i <= 100; ++i) {
        const QString item = QString::number(i, 16).rightJustified(64, '0');
        const QString turn = "desktop-12345678-1234-4abc-8def-" + QString::number(i).rightJustified(12, '0');
        QJsonObject file{{"path","App/Login.swift"},{"action","update"},{"additions",1},{"deletions",1}};
        QJsonObject part{{"kind","tool"},{"tool","fileChange"},{"state","completed"},{"created",0},{"id",item},{"file",file}};
        QJsonObject step{{"messageVersion",1},{"id",item},{"sessionId","history"},{"turnId",turn},{"seq",1},
                         {"role","assistant"},{"active",false},{"created",0},{"completed",0},{"parts",QJsonArray{part}}};
        auto row = source;
        row["text"] = QString::fromUtf8(QJsonDocument(step).toJson(QJsonDocument::Compact));
        row["session"] = "history";
        row["position"] = i;
        row["seq"] = 1;
        row["turnId"] = turn;
        row["itemId"] = item;
        row["kind"] = "tool";
        row["expires"] = 200;
        row["created"] = i;
        row["detail"] = QJsonObject{{"ok",true},{"device","pc"},{"grant","grant"},{"session","history"},
                                    {"turn",turn},{"item",item},{"content","old grant"},{"truncated",false}};
        rows.append(row);
    }
    MainWindow window(app);
    auto* studio = window.findChild<StudioSessions*>();
    auto* editor = window.findChild<QTextEdit*>("messageEditor");
    auto* recent = window.findChild<QListWidget*>("conversationList");
    QVERIFY(studio && editor && recent);
    window.setMaiChatAccountIdProvider([owner] { return owner; });
    studio->setRelay([&](QString op, QJsonObject request, auto done) {
        if (op != "history") { done(404, QJsonObject{}); return; }
        done(200, QJsonObject{{"ownerId",owner},{"human","local-owner"},{"now",100},{"next",100},
                              {"sources",QJsonArray{source}},{"rows",request["after"].toInt() == 0 ? rows : QJsonArray{}}});
    });
    auto expires = QDateTime::currentMSecsSinceEpoch() + 600000;
    window.setStudioDevicesProvider([&](auto done) {
        device["expires"] = ++expires;
        done(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},{"devices",QJsonArray{device}}}, QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    studio->refresh();
    // A history-only room is read-only. Bind the device catalog so typing
    // exercises the real draft path, just as it does in a writable room.
    studio->acceptDirectory(owner, {{"deviceId","pc"},{"imUserId","ms_host"},{"revision",1},
                                    {"titles",QJsonObject{{"history","输入测试"}}}});
    QTRY_COMPARE(studio->recent().size(), 1);
    const auto key = studio->recent().first().key;
    for (int i = 0; i < recent->count(); ++i) {
        if (recent->item(i)->data(Qt::UserRole).toString() != key) continue;
        QTest::mouseClick(recent->viewport(), Qt::LeftButton, Qt::NoModifier, recent->visualItemRect(recent->item(i)).center());
        break;
    }
    QTRY_COMPARE(studio->selected(), key);
    const auto history = studio->messages();
    QCOMPARE(history.size(), rows.size());
    QVERIFY(history.first().hasToolCard);
    QSignalSpy changes(studio, &StudioSessions::changed);
    editor->setFocus();
    QInputMethodEvent preedit("ni", {});
    QApplication::sendEvent(editor, &preedit);
    studio->refresh();
    fixture->emitIncomingText("friend", "后台收件");
    QInputMethodEvent commit;
    commit.setCommitString("你");
    QApplication::sendEvent(editor, &commit);
    QTest::keyClick(editor, Qt::Key_A);
    studio->refresh();
    QCOMPARE(changes.count(), 0);
    QCOMPARE(editor->toPlainText(), QStringLiteral("你a"));
    QCOMPARE(studio->draft()["text"].toString(), editor->toPlainText());
    QVERIFY(history.isSharedWith(studio->messages()));

    // Presence still changes; changing the grant must drop the old projection.
    device["online"] = false;
    studio->refresh();
    QVERIFY(!studio->online("pc"));
    QVERIFY(changes.count() > 0);
    device["grant_id"] = "replacement";
    studio->refresh();
    QVERIFY(studio->messages().isEmpty());
    QVERIFY(studio->recent().isEmpty());
}

// Drive the same recent-room splitter as ordinary IM. Delivery hints must not
// replace the running row, move the header, or reload the full timeline.
void MainWindowLayoutTest::studioComposerDragAndActivity() {
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto client = std::make_unique<StudioFixture>();
    auto* fixture = client.get();
    RemoteIMApplication app("local-owner", std::move(client));
    app.connectToService(123456, "local-only");
    app.addContact("friend", "普通联系人");
    app.selectPeer("friend");
    MainWindow window(app);
    window.resize(1120, 760);
    window.setMaiChatAccountIdProvider([owner] { return owner; });
    window.setStudioDevicesProvider([owner](auto reply) {
        QJsonObject device{{"device_id","win1"},{"device_name","Windows"},{"im_user_id","ms_win"},
                           {"online",true},{"platform","windows"},{"transport","tencent"},
                           {"expires",QDateTime::currentMSecsSinceEpoch()+600000}};
        reply(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"devices",QJsonArray{device}}}, QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* studio = window.findChild<StudioSessions*>();
    auto* editor = window.findChild<QTextEdit*>("messageEditor");
    auto* title = window.findChild<QLabel*>("chatTitle");
    auto* area = window.findChild<QScrollArea*>("messageScroll");
    auto* splitter = window.findChild<QSplitter*>("messageComposerSplitter");
    auto* recent = window.findChild<QListWidget*>("conversationList");
    QVERIFY(studio && editor && title && area && splitter && recent);
    studio->refresh();
    QTRY_VERIFY(studio->online("win1"));
    studio->list("win1");
    QTRY_COMPARE(fixture->last["kind"].toString(), QString("list"));
    const auto query = fixture->last["id"].toString();
    fixture->receive("session", "fixture", "Desktop project", query, "ms_win", "win1");
    fixture->receive("end", "catalog", "sessions", query, "ms_win", "win1");
    QTRY_COMPARE(studio->entries().size(), 1);
    const auto key = studio->entries().first().key;
    QVERIFY(studio->select(key));
    const auto message = QStringLiteral("**进度**\n\n|序号|说明|\n|---|---|\n| 1 | 记录 |\n| 2 | 验收 |");
    for (int i = 0; i < 8; ++i) {
        QVERIFY(studio->send(message + QString::number(i), QList<ComposerAttachment>{}).isEmpty());
    }
    const auto id = fixture->last["id"].toString();
    studio->leave();
    QTRY_VERIFY(recent->count() >= 2);
    for (int i = 0; i < recent->count(); ++i) {
        if (recent->item(i)->data(Qt::UserRole).toString() != key) continue;
        QTest::mouseClick(recent->viewport(), Qt::LeftButton, Qt::NoModifier, recent->visualItemRect(recent->item(i)).center());
        break;
    }
    QTRY_COMPARE(title->text(), QString("Desktop project"));
    auto* bar = area->verticalScrollBar();
    QTRY_VERIFY(bar->maximum() > 100);
    bar->setValue(bar->maximum());
    editor->setPlainText("下一条草稿");
    fixture->receive("receipt", "fixture", "ok", id, "ms_win", "win1");
    QPointer<QLabel> line = window.findChild<QLabel*>("remoteImActivityBubble");
    QTRY_VERIFY(line && line->isVisible());
    QTRY_COMPARE(bar->value(), bar->maximum());
    const auto header = title->geometry();
    const auto before = studio->messages();
    QSignalSpy refreshes(studio, &StudioSessions::changed);
    auto* handle = splitter->handle(1);
    const auto start = handle->mapToGlobal(handle->rect().center());
    const int height = area->height();
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, handle->rect().center());
    for (int i = 1; i <= 12; ++i) {
        const QPoint target = start - QPoint(0, qMin(i, 12 - i) * 24);
        QMouseEvent move(QEvent::MouseMove, QPointF(handle->mapFromGlobal(target)), QPointF(target),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &move);
        const auto progress = i % 2 ? R"({"state":"item","kind":"tool"})" : R"({"state":"running"})";
        fixture->receive("progress", "fixture", progress, id, "ms_win", "win1");
        QCoreApplication::processEvents();
        QVERIFY(line && line->isVisible());
        QVERIFY(line->text().startsWith(i % 2 ? "正在使用工具" : "正在执行"));
        if (i == 6) QVERIFY(area->height() < height);
        QCOMPARE(bar->value(), bar->maximum());
        QCOMPARE(title->geometry(), header);
    }
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, handle->mapFromGlobal(start));
    QCOMPARE(refreshes.count(), 0);
    QVERIFY(before.isSharedWith(studio->messages()));
    QCOMPARE(editor->toPlainText(), QStringLiteral("下一条草稿"));
    // A reader away from the bottom must not be pulled to the live activity.
    const int reading = bar->maximum() / 2;
    bar->setValue(reading);
    fixture->receive("progress", "fixture", R"({"state":"approval"})", id, "ms_win", "win1");
    QTRY_VERIFY(line && line->text().startsWith("等待确认"));
    QCOMPARE(bar->value(), reading);
    fixture->receive("result", "fixture", "完成", id, "ms_win", "win1");
    QTRY_VERIFY(!line || !line->isVisible());
    QCOMPARE(studio->messages().last().text, QStringLiteral("完成"));
}

void MainWindowLayoutTest::studioSessionsUseOrdinaryComposer() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const auto path = temp.filePath("周报.txt"), imagePath=temp.filePath("示意图.png");
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("Studio local file\n"); file.close();
    QImage image(550,275,QImage::Format_RGB32);
    image.fill(QColor("#3267C8"));
    QPainter paint(&image);
    paint.setPen(Qt::white);
    paint.setFont(QFont("Helvetica",22));
    paint.drawText(image.rect(),Qt::AlignCenter,"MaiStudio  /  2026");
    paint.end();
    QVERIFY(image.save(imagePath));
    const auto owner=QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto capture=qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    for (int pass=0;pass<2;++pass) {
        auto client=std::make_unique<StudioFixture>();
        auto* fixture=client.get();
        RemoteIMApplication app("local-owner",std::move(client));
        app.connectToService(123456,"local-only");
        app.addContact("friend","普通联系人");
        app.selectPeer("friend");
        MainWindow window(app);
        window.resize(1120,760);
        window.setMaiChatAccountIdProvider([owner]{return owner;});
        window.setMaiChatNicknameProvider([] { return QStringLiteral("小麦"); });
        bool winOnline = true;
        window.setStudioDevicesProvider([owner,&winOnline](auto reply){
            QJsonArray devices;
            const auto add = [&](QString id, QString name, QString im, QString platform) {
                devices.append(QJsonObject{{"device_id",id},{"device_name",name},{"im_user_id",im},
                    {"online",id!="win1" || winOnline},
                    {"platform",platform},{"transport","tencent"},{"expires",QDateTime::currentMSecsSinceEpoch()+60000}});
            };
            // Deliberately return the second computers first.
            add("win2","Windows 笔记本","ms_win2","windows");
            add("mac2","Mac mini","ms_mac2","mac");
            add("mac1","MacBook Pro","ms_mac","mac");
            add("win1","Windows 工作站","ms_win","windows");
            reply({{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},{"devices",devices}},{});
        });
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* editor=window.findChild<QTextEdit*>("messageEditor");
        auto* send=window.findChild<QPushButton*>("sendButton");
        auto* studio=window.findChild<StudioSessions*>();
        auto* list=window.findChild<QListWidget*>("studioList");
        auto click=[&](const char* name){ auto* b=window.findChild<QAbstractButton*>(name); QVERIFY(b); b->click(); };
        auto choose=[&](const QString& id){
            const auto entries=studio->entries();
            auto it=std::find_if(entries.cbegin(),entries.cend(),[&](const auto& entry){return entry.sessionId==id;});
            QVERIFY(it!=entries.cend());
            auto* item=list->item(int(it-entries.cbegin())); QVERIFY(item);
            QTest::mouseClick(list->viewport(),Qt::LeftButton,Qt::NoModifier,list->visualItemRect(item).center());
            QTest::qWait(60);
        };
        auto shot=[&](QString name){
            QTest::qWait(270);
            if (!capture.isEmpty() && !pass) QVERIFY(window.grab().save(capture+"/"+name+".png"));
        };
        QVERIFY(editor && send && studio && list);
        editor->setPlainText("普通草稿");
        click("contactsNavButton");
        auto* directory=window.findChild<QListWidget*>("contactsList");
        QVERIFY(directory);
        QTRY_VERIFY(directory->isVisible());
        QTRY_COMPARE(directory->count(),5);
        QVERIFY(!window.findChild<QPushButton*>("studioEntry"));
        QStringList order;
        for (const auto& f : studio->friends("小麦")) {
            order.append(f.device);
            QVERIFY(f.name.startsWith("小麦 · "));
            QCOMPARE(f.platform, f.device.startsWith("mac") ? "mac" : "windows");
        }
        QCOMPARE(order, (QStringList{"mac1","mac2","win1","win2"}));
        // Compare the avatar region painted by the real delegate at a fixed
        // origin. Adding a second device must not number either platform logo.
        auto avatar = [&](int row) {
            QStyleOptionViewItem option;
            option.initFrom(directory);
            option.state &= ~QStyle::State_Selected;
            option.rect = QRect(0, 0, UiZoom::s(320), UiZoom::s(54));
            QImage pixels(UiZoom::s(52), option.rect.height(), QImage::Format_ARGB32_Premultiplied);
            pixels.fill(Qt::transparent);
            QPainter painter(&pixels);
            directory->itemDelegate()->paint(&painter, option, directory->model()->index(row,0));
            painter.end();
            return pixels;
        };
        QVERIFY(avatar(0) != avatar(2));
        QCOMPARE(avatar(0), avatar(1));
        QCOMPARE(avatar(2), avatar(3));
        // A disconnected device can retain the same valid grant and IM address.
        const auto windowsLogo = avatar(2);
        winOnline = false;
        studio->refresh();
        QTRY_VERIFY(avatar(2) != windowsLogo);
        QCOMPARE(avatar(3), windowsLogo);
        winOnline = true;
        studio->refresh();
        QTRY_COMPARE(avatar(2), windowsLogo);
        auto openFriend=[&](const QString& im) {
            QTRY_VERIFY(directory->isVisible());
            for (int row=0;row<directory->count();++row) {
                auto* item=directory->item(row);
                if (item->data(Qt::UserRole)!=im) continue;
                QTest::mouseClick(directory->viewport(),Qt::LeftButton,Qt::NoModifier,
                                  directory->visualItemRect(item).center());
                QTRY_VERIFY(list->isVisible());
                return;
            }
            QFAIL("Studio friend not present");
        };
        QCOMPARE(studio->friendName("mac1", "   "),owner + " · MacBook Pro");
        window.setMaiChatNicknameProvider([] { return QStringLiteral("  新昵称  "); });
        QCOMPARE(directory->item(0)->data(Qt::AccessibleTextRole).toString(),"新昵称 · MacBook Pro");
        window.setMaiChatNicknameProvider([] { return QStringLiteral("小麦"); });
        QCOMPARE(directory->item(2)->data(Qt::AccessibleTextRole).toString(),"小麦 · Windows 工作站");
        shot("contacts");
        openFriend("ms_mac");
        QCOMPARE(fixture->last["kind"].toString(),"list");
        QCOMPARE(fixture->lastPeer,"ms_mac");
        const auto query=fixture->last["id"].toString();
        auto publishCatalog = [&](const QString& request, const QString& title) {
            fixture->receive("session","fixture",title,request);
            fixture->receive("session","other","周报汇总",request);
            fixture->receive("session","daily","每日代码巡检",request);
            fixture->receive("session","design","视频分镜",request);
            fixture->receive("session","launch","版本发布",request);
            fixture->receive("session","mobile","客户端开发",request);
            fixture->receive("end","catalog","sessions",request);
        };
        publishCatalog(query,"产品设计");
        QCOMPARE(list->count(),6);
        // Compare text and badge pixels at a common origin, independent of
        // viewport scrolling, selection, and the two different avatar types.
        auto paintRow = [](QListWidget* view, const QModelIndex& index, int width) {
            QStyleOptionViewItem option;
            option.initFrom(view);
            option.state = QStyle::State_Enabled;
            option.rect = QRect(0, 0, UiZoom::s(width), UiZoom::s(72));
            QImage pixels(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
            pixels.fill(Qt::transparent);
            QPainter painter(&pixels);
            view->itemDelegate()->paint(&painter, option, index);
            painter.end();
            return pixels;
        };
        auto avatars=[&] {
            QMap<QString,QImage> result;
            for (int n=0;n<list->count();++n) {
                auto* row=list->item(n);
                const auto pixels = paintRow(list, list->model()->index(n, 0), 320);
                const QRect avatar(UiZoom::s(12), 2 + UiZoom::s(10), UiZoom::s(40), UiZoom::s(40));
                result.insert(row->data(Qt::UserRole).toString(), pixels.copy(avatar));
            }
            return result;
        };
        const auto original=avatars();
        QCOMPARE(original.size(),6);
        QSet<QRgb> tints;
        for (const auto& icon:original)
            tints.insert(icon.pixel(icon.width()/2,icon.height()/12));
        QCOMPARE(tints.size(),6);
        QVERIFY(!window.findChild<QAbstractButton*>("studioBack"));
        QVERIFY(!window.findChild<QAbstractButton*>("studioRefresh"));
        QVERIFY(!window.findChild<QWidget*>("conversationToolbar")->isVisible());
        auto* statusLine=window.findChild<QLabel*>("studioDirectoryStatus");
        QVERIFY(statusLine && statusLine->isHidden() && statusLine->text().isEmpty());
        auto* deviceTitle=window.findChild<QLabel*>("studioDirectoryTitle");
        auto* deviceIcon=window.findChild<QLabel*>("studioDirectoryIcon");
        QVERIFY(deviceTitle && deviceIcon);
        QTRY_VERIFY(qAbs(deviceTitle->geometry().center().y()-deviceIcon->geometry().center().y())<=1);
        QCOMPARE(window.findChild<QWidget*>("studioDirectoryHeader")->height()+1,
                 window.findChild<QWidget*>("chatHeader")->height());
        shot("sessions");
        choose("fixture");
        QVERIFY(editor->isVisible());
        if (pass) {
            QCOMPARE(studio->messages().size(), 10);
            const auto restored = studio->messages();
            QVERIFY(restored.at(4).hasImage && restored.at(4).text.isEmpty());
            QVERIFY(restored.at(5).hasFile && restored.at(5).text.isEmpty());
            QVERIFY(restored.at(6).hasImage && restored.at(7).hasFile && restored.at(8).hasImage);
            QCOMPARE(restored.at(6).text, "一起看这两张图和文件");
            QVERIFY(restored.at(7).text.isEmpty() && restored.at(8).text.isEmpty());
            QCOMPARE(editor->toPlainText(),"A 草稿");
            choose("other");
            QCOMPARE(editor->toPlainText(),"B 草稿");
            QVERIFY(studio->messages().isEmpty());
            click("contactsNavButton");
            // Legacy list/end counts every named session, including empty
            // rooms. Other devices have no count until their own list arrives.
            QTRY_COMPARE(directory->item(0)->data(Qt::UserRole + 18).toInt(),6);
            QCOMPARE(directory->item(1)->data(Qt::UserRole + 18).toInt(),0);
            QVERIFY(avatar(0) != avatar(1));
            if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/device-count.png"));
            openFriend("ms_win");
            QCOMPARE(fixture->lastPeer, "ms_win");
            const auto other = fixture->last["id"].toString();
            fixture->receive("session","fixture","另一台的设计",other,"ms_win","win1");
            fixture->receive("end","catalog","sessions",other,"ms_win","win1");
            QCOMPARE(list->count(),1);
            choose("fixture");
            QVERIFY(studio->messages().isEmpty());
            QVERIFY(editor->toPlainText().isEmpty());
            editor->setPlainText("独立消息");
            send->click();
            QCOMPARE(fixture->lastPeer, "ms_win");
            QCOMPARE(fixture->last["to"].toObject()["device"].toString(),"win1");
            // The Studio protocol carries voice metadata in the file name.
            // Set a generated 7s AAC fixture for the full decoder check.
            // Metadata-only runs do not require an encoder on the host.
            const auto voicePath = temp.filePath("studio-voice-7s.m4a");
            const auto sample = qEnvironmentVariable("MAICHAT_TEST_STUDIO_AAC");
            QVERIFY(QFile::copy(sample.isEmpty() ? path : sample, voicePath));
            fixture->receive("attachment","fixture","请听这条语音并回复",{},"ms_win","win1",voicePath);
            QTRY_COMPARE(studio->messages().size(), 2);
            const auto audio = studio->messages().last();
            QVERIFY(audio.hasVoice && !audio.hasFile && audio.text.isEmpty());
            QCOMPARE(audio.voice.durationSeconds, 7);
            if (!sample.isEmpty()) {
                auto* button = window.findChild<QPushButton*>("messageVoiceButton");
                auto* player = window.findChild<DesktopAudioPlayback*>("messageAudioPlayback");
                auto* duration = window.findChild<QLabel*>("messageVoiceDuration");
                QVERIFY(button && player && duration);
                QTRY_VERIFY(button->isVisible() && button->isEnabled());
                QTest::mouseClick(button, Qt::LeftButton);
                QTRY_VERIFY(player->state() == DesktopAudioPlayback::State::Playing && player->positionUs() > 150000);
                QVERIFY(!window.findChild<QSlider*>("messageVoiceProgress"));
                QCOMPARE(duration->text(), QString("0:07"));
                if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/voice.png"));
                QTest::mouseClick(button, Qt::LeftButton);
                QTRY_VERIFY(player->state() == DesktopAudioPlayback::State::Paused);
            }
            const auto request=fixture->last["id"].toString();
            const auto progress=[&](QString text) {
                fixture->receive("progress","fixture",text,request,"ms_win","win1");
            };
            const auto publicText = [&](const char* id, int seq, const char* text, unsigned index=0) {
                MaiConversationMessage message;
                message.id=id;
                message.turnId=request.toStdString();
                message.parts.push_back({id,MaiConversationPartKind::Text,text});
                progress(QString::fromStdString(MaiConversation::EncodeConversation("fixture",
                    {message,false,unsigned(seq),index,index ? 2u : 0u})));
            };
            publicText("two",3,"存。",2);
            progress(R"({"state":"item","kind":"command","text":"hidden"})");
            QCOMPARE(studio->messages().size(),2);
            // Keep the independent recording strictly earlier than this reply.
            QTRY_VERIFY(QDateTime::currentMSecsSinceEpoch() > audio.createdAtMillis);
            fixture->receive("result","fixture","处理结果",request,"ms_win","win1");
            publicText("two",3,"检查缓",1);
            publicText("one",1,"只读检查。");
            publicText("one",1,"只读检查。");
            // A completed step delivered after the result has one stable
            // position between its neighboring public text messages.
            const auto tool = QString::fromLatin1(R"({"messageVersion":1,"sessionId":"fixture","id":"shell","turnId":"%1","role":"assistant","seq":2,"active":false,"created":0,"completed":0,"parts":[{"kind":"tool","tool":"commandExecution","state":"completed","durationMs":53,"id":"shell","created":0}]})").arg(request);
            progress(tool);
            progress(tool);
            const auto projected=studio->messages();
            QCOMPARE(projected.size(),6);
            QVERIFY(projected[1].hasVoice);
            QCOMPARE(projected[2].text,QStringLiteral("只读检查。"));
            QVERIFY(projected[3].hasToolCard);
            QCOMPARE(projected[3].toolCardPresentation->toolName,QStringLiteral("Shell"));
            QCOMPARE(projected[4].text,QStringLiteral("检查缓存。"));
            QCOMPARE(projected.last().text,QStringLiteral("处理结果"));
            QTest::qWait(150);
            if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/commentary.png"));
            // Duration is metadata, not a shell command. A single identified
            // step still uses the same collapsed run and detail row as IM.
            const auto prepared=projected[3].toolCardPresentation;
            QVERIFY(prepared->fields.value("input").isEmpty());
            QCOMPARE(prepared->detailSummary,QStringLiteral("0.05 秒"));
            auto* summary=window.findChild<QPushButton*>("remoteImToolGroupSummary");
            QVERIFY(summary && summary->isVisible());
            QVERIFY(summary->text().endsWith(QStringLiteral("Shell 执行 1 次 · 已完成")));
            summary->click();
            auto* detail=window.findChild<RemoteIMToolCardWidget*>();
            QTRY_VERIFY(detail && detail->isVisible());
            QVERIFY(!detail->parentWidget()->findChild<QLabel*>("messageTimeLabel"));
            if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/studio-tool-open.png"));
            summary->click();
            // Both installations use the same raw session id. Switch directly
            // between their recent rows without replacing the inbox or drafts.
            editor->setPlainText("Windows 草稿");
            click("messagesNavButton");
            auto* recentList = window.findChild<QListWidget*>("conversationList");
            QVERIFY(recentList && recentList->isVisible());
            const auto openRecent = [&](const QString& device) {
                QString key;
                for (const auto& entry : studio->recent())
                    if (entry.device == device) key = entry.key;
                QVERIFY(!key.isEmpty());
                for (int i = 0; i < recentList->count(); ++i) {
                    auto* row = recentList->item(i);
                    if (row->data(Qt::UserRole).toString() != key) continue;
                    QTest::mouseClick(recentList->viewport(), Qt::LeftButton, Qt::NoModifier,
                                      recentList->visualItemRect(row).center());
                    QCOMPARE(studio->currentDevice(), device);
                    QCOMPARE(recentList->currentItem(), row);
                    QVERIFY(recentList->isVisible() && !list->isVisible());
                    return;
                }
                QFAIL("missing Studio recent row");
            };
            auto* button=window.findChild<QPushButton*>("composerCommandButton");
            auto* menu=window.findChild<QMenu*>("composerCommandMenu");
            QVERIFY(button && menu);
            auto* status=menu->findChild<QAction*>("slashCommandButton_status");
            QVERIFY(status);
            openRecent("mac1");
            QCOMPARE(editor->toPlainText(), QStringLiteral("A 草稿"));
            QVERIFY(button->text().isEmpty() && !button->icon().isNull());
            button->click();
            QTRY_VERIFY(menu->isVisible());
            const auto definitions=slashCommandDefinitions();
            // Both menus contain only commands. Dropping an attachment
            // is exercised separately in this same workstation conversation.
            QCOMPARE(menu->actions().size(),definitions.size());
            for (int i=0; i<definitions.size(); ++i) {
                QCOMPARE(menu->actions().at(i)->objectName(), definitions.at(i).objectName);
                QVERIFY(!menu->actions().at(i)->isSeparator());
            }
            QCOMPARE(button->accessibleName(),QStringLiteral("命令"));
            if (!capture.isEmpty()) {
                QTest::qWait(100);
                QVERIFY(menu->grab().save(capture+"/studio-commands.png"));
            }
            menu->hide();
            const auto previous=fixture->last;
            openRecent("win1");
            status->trigger();
            QCOMPARE(fixture->last, previous);
            QVERIFY(app.chatState().messagesWith("friend").isEmpty());
            QCOMPARE(editor->toPlainText(), QStringLiteral("Windows 草稿"));
            QCOMPARE(studio->messages().last().text, QStringLiteral("处理结果"));
            auto* title = window.findChild<QLabel*>("chatTitle");
            QVERIFY(title && title->isVisible());
            const auto titleText = title->text();
            // Sample the tile just above the white mark, away from the
            // ClearType edges of the title. A missing tile must also fail.
            const auto tilesMatch = [&](bool online) {
                const auto sample = [online](QWidget* widget, const QRect& tile) {
                    const auto image = widget->grab(tile).toImage();
                    if (image.isNull()) return false;
                    const auto c = image.pixelColor(image.width()/2,image.height()/8);
                    return online ? c.blue()-c.red()>120 : c.red()==c.green() && c.green()==c.blue() &&
                           c.red()>120 && c.red()<210;
                };
                const auto area = title->contentsRect();
                const int side = qMin(UiZoom::s(20),area.height());
                const int width = title->fontMetrics().horizontalAdvance(titleText) + side + UiZoom::s(6);
                const QRect icon(area.x()+(area.width()-width)/2,area.y()+(area.height()-side)/2,side,side);
                const auto row = recentList->visualItemRect(recentList->currentItem());
                const QRect avatar(row.x()+UiZoom::s(12),row.y()+2+UiZoom::s(10),UiZoom::s(40),UiZoom::s(40));
                return sample(title,icon) && sample(recentList->viewport(),avatar);
            };
            QTRY_VERIFY(tilesMatch(true));
            QCOMPARE(recentList->currentItem()->data(Qt::UserRole + 18).toInt(),1);
            winOnline = false;
            studio->refresh();
            QTRY_VERIFY(!studio->online("win1"));
            QTRY_VERIFY(tilesMatch(false));
            QCOMPARE(recentList->currentItem()->data(Qt::UserRole + 18).toInt(),1);
            if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/studio-device-offline.png"));
            QCOMPARE(title->text(), titleText);
            QCOMPARE(editor->toPlainText(), QStringLiteral("Windows 草稿"));
            winOnline = true;
            studio->refresh();
            QTRY_VERIFY(tilesMatch(true));
            if (!capture.isEmpty()) {
                QTest::qWait(200);
                QVERIFY(window.grab().save(capture+"/recent-two-devices.png"));
            }
            button->setFocus();
            QTest::keyClick(button, Qt::Key_Space);
            QTRY_VERIFY(menu->isVisible());
            QVERIFY(status->isEnabled());
            QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(status).center());
            QTRY_VERIFY(!menu->isVisible());
            // v1 inputs are model text. A command must never become a prompt.
            QCOMPARE(fixture->last, previous);
            QVERIFY(!menu->findChild<QAction*>("slashCommandButton_interrupt")->isEnabled());
            QVERIFY(!menu->findChild<QAction*>("slashCommandButton_clear")->isEnabled());
            QCOMPARE(editor->toPlainText(), QStringLiteral("Windows 草稿"));
            QCOMPARE(studio->draft().value("text").toString(), QStringLiteral("Windows 草稿"));
            QVERIFY(app.chatState().messagesWith("friend").isEmpty());
            // Preserve deliberate line breaks, indentation, and literal status words.
            const auto original = QStringLiteral("  first line\n    请在电脑审批\n  ");
            editor->setPlainText(original);
            send->click();
            QCOMPARE(fixture->last["text"].toString(),original);
            QCOMPARE(studio->messages().last().text,original);
            // A live step for an older request must not jump over a follow-up.
            const auto first = fixture->last["id"].toString();
            editor->setPlainText("补充要求");
            send->click();
            const auto followUp = studio->messages().last();
            QTRY_VERIFY(QDateTime::currentMSecsSinceEpoch() > followUp.createdAtMillis);
            MaiConversationMessage late;
            late.id="interleaved";
            late.turnId=first.toStdString();
            late.parts.push_back({late.id,MaiConversationPartKind::Text,"补充要求后的进度"});
            const auto step=QString::fromStdString(MaiConversation::EncodeConversation("fixture",{late,false,1}));
            fixture->receive("progress","fixture",step,first,"ms_win","win1");
            const auto live = studio->messages();
            QCOMPARE(live.at(live.size()-2).id,followUp.id);
            QCOMPARE(live.last().text,QStringLiteral("补充要求后的进度"));
            if (!capture.isEmpty()) {
                QTest::qWait(250);
                QVERIFY(window.grab().save(capture+"/studio-interleaved.png"));
            }
            click("messagesNavButton");
            QCOMPARE(menu->actions().size(), definitions.size());
            status->trigger();
            QVERIFY(app.chatState().messagesWith("friend").isEmpty());
            break;
        }
        editor->setPlainText("整理本周进度，列出两个重点。");
        send->click();
        QCOMPARE(fixture->last["kind"].toString(),"input");
        QCOMPARE(fixture->last["from"].toObject().value("device").toString(),QStringLiteral("owner"));
        QCOMPARE(fixture->last["from"].toObject().value("session").toString(),QStringLiteral("inbox"));
        const auto id=fixture->last["id"].toString();
        QCOMPARE(fixture->last["text"].toString(),QStringLiteral("整理本周进度，列出两个重点。"));
        // Studio progress must update the ordinary trailing IM indicator even
        // when no message was appended. A submission alone is not a receipt.
        const auto activity = [&]() -> QLabel* {
            for (auto* label : window.findChildren<QLabel*>("remoteImActivityBubble"))
                if (label->isVisible()) return label;
            return nullptr;
        };
        QVERIFY(!activity());
        fixture->receive("receipt","fixture","已收到",id);
        shot("studio-receipt");
        QVERIFY(activity() && activity()->text().startsWith("正在执行"));
        QVERIFY(activity()->text().contains("任务总耗时"));
        // These are display hints, never part of the user's Markdown or copy text.
        fixture->receive("progress","fixture",R"({"state":"approval"})",id);
        shot("approval");
        QVERIFY(activity() && activity()->text().startsWith("等待确认"));
        QCOMPARE(studio->messages().first().text, QStringLiteral("整理本周进度，列出两个重点。"));
        auto* sentBody=window.findChild<MarkdownLabel*>("messageMarkdownView");
        QVERIFY(sentBody);
        QCOMPARE(sentBody->markdown(),fixture->last["text"].toString());
        fixture->receive("progress","fixture",R"({"state":"question"})",id);
        QCOMPARE(studio->messages().first().text,fixture->last["text"].toString());
        fixture->receive("progress","fixture",R"({"state":"running"})",id);
        QTRY_VERIFY(activity() && activity()->text().startsWith("正在执行"));
        QTest::qWait(1100);
        fixture->receive("progress","fixture",R"({"state":"item","kind":"tool"})",id);
        shot("studio-tool");
        QVERIFY(activity() && activity()->text().startsWith("正在使用工具"));
        QVERIFY(!activity()->text().endsWith("任务总耗时0秒"));
        fixture->receive("progress","fixture",R"({"state":"running"})",id);
        shot("studio-running");
        QVERIFY(activity() && activity()->text().startsWith("正在执行"));
        QVERIFY(!activity()->text().endsWith("任务总耗时0秒"));
        QCOMPARE(studio->messages().first().text, QStringLiteral("整理本周进度，列出两个重点。"));
        fixture->receive("result","fixture","手机回包","phone-only");
        fixture->receive("result","fixture","冒用身份",id,"untrusted");
        fixture->receive("result","other","串会话",id);
        fixture->receive("result","fixture","串设备",id,"ms_win","win1");
        QCOMPARE(studio->messages().size(),1);
        editor->setPlainText("A 草稿");
        choose("other");
        QTRY_VERIFY(!activity());
        choose("fixture");
        QTRY_VERIFY(activity() && activity()->text().startsWith("正在执行"));
        choose("other");
        QVERIFY(editor->toPlainText().isEmpty());
        editor->setPlainText("B 草稿");
        fixture->receive("result","fixture","本周进展\n\n- 完成原型评审\n- 更新交付计划",id);
        fixture->receive("progress","fixture",R"({"state":"running"})",id);
        QCOMPARE(studio->unread(),1);
        shot("studio-unread");
        auto* imList = window.findChild<QListWidget*>("conversationList");
        QVERIFY(imList);
        QCOMPARE(list->sizeHintForRow(0), imList->itemDelegate()->sizeHint(
            QStyleOptionViewItem{}, imList->model()->index(0,0)).height());
        QListWidget reference;
        auto* expected = new QListWidgetItem(&reference);
        expected->setData(Qt::UserRole + 12, true); // Group icon needs no avatar download.
        bool checkedUnread = false;
        const auto entries = studio->entries();
        for (int i=0; i<entries.size(); ++i) {
            const auto& entry = entries[i];
            if (!entry.unread) continue;
            QVERIFY(!list->itemWidget(list->item(i)));
            QCOMPARE(entry.unread, 1);
            QVERIFY(!entry.detail.isEmpty());
            expected->setData(Qt::UserRole + 1, entry.title);
            expected->setData(Qt::UserRole + 2, entry.detail);
            expected->setData(Qt::UserRole + 4, entry.unread);
            for (int width : {220, 420}) {
                const auto actual = paintRow(list, list->model()->index(i, 0), width);
                const auto wanted = paintRow(imList, reference.model()->index(0, 0), width);
                const auto textArea = actual.rect().adjusted(UiZoom::s(60), 0, 0, 0);
                QCOMPARE(actual.copy(textArea), wanted.copy(textArea));
            }
            checkedUnread = true;
        }
        QVERIFY(checkedUnread);
        QVERIFY(studio->messages().isEmpty());
        choose("fixture");
        QCOMPARE(studio->unread(),0);
        QCOMPARE(editor->toPlainText(),"A 草稿");
        QCOMPARE(studio->messages().first().text, QStringLiteral("整理本周进度，列出两个重点。"));
        shot("chat");
        // Use the actual received row and menu. A Studio key must never
        // cause a quote to leak to the last selected ordinary IM peer.
        auto* quoteLabel = editor->parentWidget()->findChild<QLabel*>("pendingReplyLabel");
        auto* cancelQuote = editor->parentWidget()->findChild<QPushButton*>("cancelReplyButton");
        QVERIFY(quoteLabel && cancelQuote);
        const auto quoteProgress = [&]() {
            for (auto* widget : window.findChildren<QWidget*>())
                if (auto* row = dynamic_cast<ConversationMessageView*>(widget);
                    row && row->isVisible() && row->quoteText().startsWith("本周进展"))
                    return CreatorMessageRowTestHelpers::reply(*row);
            return false;
        };
        QVERIFY(quoteProgress());
        QTRY_VERIFY(quoteLabel->isVisible() && quoteLabel->text().startsWith("引用：本周进展"));
        shot("studio-quote");
        choose("other");
        QVERIFY(!quoteLabel->isVisible());
        choose("fixture");
        QTRY_VERIFY(quoteLabel->isVisible());
        cancelQuote->click();
        QCOMPARE(editor->toPlainText(),"A 草稿");
        QVERIFY(!quoteLabel->isVisible());
        QVERIFY(!activity());
        fixture->receive("attachment","fixture","产品示意图",id,"ms_mac","mac1",imagePath,"image");
        fixture->receive("attachment","fixture","本周交付文件",{},"ms_mac","mac1",path);
        QCOMPARE(studio->messages().size(),4);
        QVERIFY(studio->messages().last().hasFile);
        QVERIFY(studio->messages().at(2).hasImage);
        shot("attachments");
        // Received images and unsent drafts should open the same viewer.
        auto* received = window.findChild<QLabel*>("messageImageLabel");
        QVERIFY(received);
        QTRY_VERIFY(received->isVisible() && !received->pixmap().isNull());
        QTest::mouseClick(received, Qt::LeftButton);
        QPointer<ImagePreviewDialog> opened = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
        QVERIFY(opened && opened->isVisible());
        QCOMPARE(opened->sourceImage().size(), image.size());
        QTest::keyClick(opened, Qt::Key_Escape);
        QTRY_VERIFY(!opened);
        for (const auto& source : {imagePath, path}) {
            editor->clear();
            QMimeData data;
            data.setUrls({QUrl::fromLocalFile(source)});
            dropOnComposer(editor,&data);
            auto* strip = editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip");
            QVERIFY(strip && strip->isVisible() && editor->toPlainText().isEmpty());
            QVERIFY(strip->mapTo(&window,QPoint()).y() < editor->mapTo(&window,QPoint()).y());
            const auto type = source == path ? "draftFileThumbnail" : "draftImageThumbnail";
            QTRY_VERIFY(strip->findChild<QLabel*>(type) && strip->findChild<QLabel*>(type)->isVisible());
            if (source == path) {
                shot("studio-file-draft");
                choose("other");
                QVERIFY(!strip->isVisible());
                choose("fixture");
                QTRY_VERIFY(strip->isVisible() && send->isEnabled());
            }
            send->click();
            QVERIFY(!strip->isVisible());
            const auto envelope=fixture->last;
            QCOMPARE(envelope["namespace"].toString(),"multi-ai-code");
            QCOMPARE(envelope["version"].toInt(),2);
            QCOMPARE(envelope["attachment"].toObject()["kind"].toString(),source==path?"file":"image");
            QCOMPARE(envelope["studio"].toObject()["to"].toObject()["session"].toString(),"fixture");
            // A dropped original must not manufacture a user instruction.
            const auto caption = envelope["studio"].toObject()["text"];
            QVERIFY(caption.isString() && caption.toString().isEmpty());
            QVERIFY(studio->messages().last().text.isEmpty());
            QFile sent(fixture->file), original(source);
            QVERIFY(sent.open(QIODevice::ReadOnly) && original.open(QIODevice::ReadOnly));
            QCOMPARE(sent.readAll(),original.readAll());
        }
        // Exercise repeated screenshot paste only with a private clipboard.
        // Native windows exercise multi-selection without replacing user data.
        if (QGuiApplication::platformName() == "offscreen") {
            auto* clipboard = QApplication::clipboard();
            const QImage first(imagePath);
            clipboard->setImage(first);
            editor->paste();
            QMimeData file;
            file.setUrls({QUrl::fromLocalFile(path)});
            dropOnComposer(editor, &file);
            clipboard->setImage(first.scaledToWidth(160));
            editor->paste();
            clipboard->clear();
        } else {
            QMimeData pair, extra;
            pair.setUrls({QUrl::fromLocalFile(imagePath), QUrl::fromLocalFile(path)});
            extra.setUrls({QUrl::fromLocalFile(imagePath)});
            dropOnComposer(editor, &pair);
            dropOnComposer(editor, &extra);
        }
        auto* strip = editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip");
        QVERIFY(strip);
        QTRY_COMPARE(strip->findChildren<QLabel*>("draftImageThumbnail").size(), 2);
        QTRY_COMPARE(strip->findChildren<QLabel*>("draftFileThumbnail").size(), 1);
        editor->setPlainText("一起看这两张图和文件");
        choose("other");
        QVERIFY(!strip->isVisible());
        choose("fixture");
        QTRY_COMPARE(strip->findChildren<QLabel*>("draftImageThumbnail").size(), 2);
        QTRY_COMPARE(strip->findChildren<QLabel*>("draftFileThumbnail").size(), 1);
        QCOMPARE(editor->toPlainText(), "一起看这两张图和文件");
        // Even at the minimum splitter height the caption needs one full line
        // between the strip and the bottom command/send buttons.
        QTRY_VERIFY(editor->viewport()->height() >= editor->fontMetrics().height());
        QVERIFY(editor->viewport()->rect().intersects(editor->cursorRect()));
        // Only these two temporary clipboard originals belong to this test.
        const auto chosen = studio->draft()["attachments"].toArray();
        QCOMPARE(chosen.size(), 3);
        shot("studio-mixed-draft");
        const auto sentBeforePreview = fixture->sentAttachments.size();
        const auto thumbnails = strip->findChildren<QLabel*>("draftImageThumbnail");
        auto* second = thumbnails.last();
        QTRY_VERIFY(!second->pixmap().isNull());
        QTest::mouseClick(second, Qt::LeftButton);
        QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
        QVERIFY(preview && preview->isVisible());
        QCOMPARE(preview->sourceImage().size(), QImage(chosen.at(2).toObject()["path"].toString()).size());
        if (!capture.isEmpty()) {
            QTest::qWait(300);
            QVERIFY(preview->grab().save(capture + "/studio-draft-preview.png"));
        }
        QTest::keyClick(preview, Qt::Key_Escape);
        QTRY_VERIFY(!preview);
        QCOMPARE(studio->draft()["attachments"].toArray(), chosen);
        QCOMPARE(editor->toPlainText(), "一起看这两张图和文件");
        QCOMPARE(fixture->sentAttachments.size(), sentBeforePreview);
        fixture->sentAttachments.clear();
        send->click();
        QTRY_COMPARE(fixture->sentAttachments.size(), 3);
        QSet<QString> ids;
        for (int i = 0; i < 3; ++i) {
            const auto packet = fixture->sentAttachments.at(i);
            const auto input = packet["studio"].toObject();
            ids.insert(input["id"].toString());
            QCOMPARE(input["to"].toObject()["session"].toString(), "fixture");
            QCOMPARE(input["text"].toString(), i == 0 ? "一起看这两张图和文件" : "");
            QCOMPARE(packet["attachment"].toObject()["kind"].toString(), i == 1 ? "file" : "image");
        }
        if (QGuiApplication::platformName() == "offscreen") {
            for (const int index : {0, 2}) {
                const auto original = chosen.at(index).toObject()["path"].toString();
                QVERIFY(QFileInfo(original).fileName().startsWith("paste-"));
                QVERIFY(QFile::remove(original));
            }
        }
        QCOMPARE(ids.size(), 3);
        QVERIFY(!strip->isVisible() && editor->toPlainText().isEmpty() && studio->draft().isEmpty());
        editor->setPlainText("A 草稿");
        // Older workstations send an invalidation instead of a full snapshot.
        fixture->receive("changed","catalog","sessions",{});
        QCOMPARE(fixture->last["kind"].toString(),QStringLiteral("list"));
        const auto refreshed=fixture->last["id"].toString();
        QVERIFY(refreshed!=query);
        fixture->receive("session","s3","过期目录",query);
        publishCatalog(refreshed,"重新命名的设计");
        QCOMPARE(list->count(),6);
        QCOMPARE(avatars(),original);
        QCOMPARE(editor->toPlainText(),"A 草稿");
        QVERIFY(app.chatState().messagesWith("friend").isEmpty());
        fixture->emitIncomingText("friend","只属于普通聊天");
        QTRY_COMPARE(app.chatState().unreadCount("friend"),1);
        QCOMPARE(studio->messages().size(), 9);
        QCOMPARE(editor->toPlainText(),"A 草稿");
        click("messagesNavButton");
        QCOMPARE(app.chatState().unreadCount("friend"),0);
        QCOMPARE(editor->toPlainText(),"普通草稿");
        const auto recent = studio->recent();
        QCOMPARE(recent.size(), 1);
        QCOMPARE(recent.first().device, QString("mac1"));
        QCOMPARE(recent.first().title, QStringLiteral("重新命名的设计 · MacBook Pro"));
        auto* conversations = window.findChild<QListWidget*>("conversationList");
        QVERIFY(conversations && conversations->isVisible());
        QListWidgetItem* shortcut = nullptr;
        for (int n=0; n<conversations->count(); ++n)
            if (conversations->item(n)->data(Qt::UserRole).toString() == recent.first().key)
                shortcut = conversations->item(n);
        QVERIFY(shortcut);
        // Retain the routing identity, with no old avatar ordinal on a recent row.
        QCOMPARE(shortcut->data(Qt::UserRole + 13).toString(), recent.first().device);
        QVERIFY(!shortcut->data(Qt::UserRole + 15).isValid());
        QCOMPARE(shortcut->data(Qt::UserRole + 18).toInt(),6);
        QCOMPARE(shortcut->data(Qt::UserRole + 4).toInt(),0);
        shot("recent");
        const auto beforeShortcut = fixture->last;
        QTest::mouseClick(conversations->viewport(), Qt::LeftButton, Qt::NoModifier,
                          conversations->visualItemRect(shortcut).center());
        QTRY_COMPARE(studio->selected(), recent.first().key);
        QCOMPARE(studio->messages().size(), 9);
        QVERIFY(studio->notice().isEmpty());
        QCOMPARE(editor->toPlainText(),"A 草稿");
        shot("recent-open");
        QVERIFY(conversations->isVisible());
        QVERIFY(!list->isVisible());
        QVERIFY(window.findChild<QWidget*>("conversationToolbar")->isVisible());
        QCOMPARE(conversations->currentItem(), shortcut);
        QCOMPARE(window.findChild<QLabel*>("chatTitle")->text(), QStringLiteral("重新命名的设计"));
        QCOMPARE(fixture->last, beforeShortcut); // Opening a cached room requires no directory round trip.
        editor->setPlainText("从最近消息续写");
        fixture->emitIncomingText("friend","工作站打开时的普通消息");
        QTRY_COMPARE(app.chatState().unreadCount("friend"), 1);
        QCOMPARE(conversations->currentItem(), shortcut);
        auto* ordinary = [&]() -> QListWidgetItem* {
            for (int row=0; row<conversations->count(); ++row)
                if (conversations->item(row)->data(Qt::UserRole).toString()=="friend")
                    return conversations->item(row);
            return nullptr;
        }();
        QVERIFY(ordinary);
        QTest::mouseClick(conversations->viewport(),Qt::LeftButton,Qt::NoModifier,
                          conversations->visualItemRect(ordinary).center());
        QTRY_COMPARE(editor->toPlainText(),QStringLiteral("普通草稿"));
        QCOMPARE(conversations->currentItem(), ordinary);
        QCOMPARE(app.chatState().unreadCount("friend"),0);
        QVERIFY(studio->selected().isEmpty());
        QTest::mouseClick(conversations->viewport(),Qt::LeftButton,Qt::NoModifier,
                          conversations->visualItemRect(shortcut).center());
        QTRY_COMPARE(editor->toPlainText(),QStringLiteral("从最近消息续写"));
        QCOMPARE(conversations->currentItem(), shortcut);
        QVERIFY(!window.findChild<QAbstractButton*>("studioBack"));
        window.beginReplyTo(studio->messages().first());
        QVERIFY(quoteLabel->isVisible());
        send->click();
        QCOMPARE(fixture->last["text"].toString(),
                 QStringLiteral("> 整理本周进度，列出两个重点。\n\n从最近消息续写"));
        QVERIFY(!quoteLabel->isVisible());
        QVERIFY(studio->draft().isEmpty());
        editor->setPlainText("A 草稿");
        click("messagesNavButton");
        QCOMPARE(editor->toPlainText(),"普通草稿");
    }
}
void MainWindowLayoutTest::groupMenuCreatesAndOpensTextConversation() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.connectToService(123456, QStringLiteral("sig"));
    app.addContact(QStringLiteral("friend-a"), QStringLiteral("Friend A"));
    MainWindow window(app);
    window.show();
    QTRY_VERIFY(window.isVisible());
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addConversationButton"));
    QVERIFY(add);
    add->click();
    QMenu* menu = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((menu = add->findChild<QMenu*>()) != nullptr && menu->isVisible(), 1000);
    QAction* createAction = nullptr;
    for (QAction* action : menu->actions())
        if (action->text() == QStringLiteral("发起群聊")) createAction = action;
    QVERIFY(createAction);
    QTimer::singleShot(80, [] {
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            auto* dialog = qobject_cast<QDialog*>(widget);
            if (!dialog || dialog->objectName() != QStringLiteral("createGroupDialog")) continue;
            auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("groupNameInput"));
            auto* members = dialog->findChild<QListWidget*>(QStringLiteral("groupMemberPicker"));
            auto* create = dialog->findChild<QPushButton*>(QStringLiteral("groupCreateButton"));
            if (!name || !members || members->count() != 1 || !create) return;
            name->setText(QStringLiteral("Project chat"));
            members->item(0)->setCheckState(Qt::Checked);
            create->click();
            return;
        }
    });
    menu->hide();
    createAction->trigger();
    QTRY_COMPARE(app.groups().size(), 1);
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("groupConversationPane"))->isVisible());
    QCOMPARE(window.findChild<QLabel*>(QStringLiteral("groupChatTitle"))->text(), QStringLiteral("Project chat"));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("groupMessageEditor"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("groupSendButton"));
    QVERIFY(editor && send);
    editor->setPlainText(QStringLiteral("hello group"));
    send->click();
    QTRY_COMPARE(fake->lastGroupText(), QStringLiteral("hello group"));
    QCOMPARE(fake->lastGroupId(), app.groups().first().groupId);
    const auto reply = QStringLiteral("**reply** from [friend](https://example.com)");
    fake->emitIncomingGroupText(app.groups().first().groupId, QStringLiteral("friend-a"),
                                reply, QStringLiteral("group-reply#0"));
    QTRY_VERIFY(window.findChildren<QLabel*>(QStringLiteral("groupMessageText")).size() >= 2);
    QTest::qWait(100);
    int visibleMessages = 0;
    for (auto* label : window.findChildren<QLabel*>(QStringLiteral("groupMessageText")))
        if (label->isVisible()) ++visibleMessages;
    QCOMPARE(visibleMessages, 2);
    const QString screenshot = qEnvironmentVariable("MAICHAT_GROUP_SCREENSHOT");
    if (!screenshot.isEmpty()) QVERIFY(window.grab().save(screenshot));
    auto* conversations = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(conversations && conversations->count() == 2);
    QCOMPARE(conversations->item(0)->data(Qt::UserRole + 2).toString(), QStringLiteral("reply from friend"));
    QCOMPARE(app.groupMessages(app.groups().first().groupId).last().text, reply);
    conversations->setCurrentRow(1);
    QTRY_VERIFY(!window.findChild<QWidget*>(QStringLiteral("groupConversationPane"))->isVisible());
    QVERIFY(app.chatState().messagesWith(QStringLiteral("friend-a")).isEmpty());
}

void MainWindowLayoutTest::transientActivityFollowsOnlyActivityEventsAcrossConversationSwitches() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Peer"));
    app.addContact(QStringLiteral("other"), QStringLiteral("Other"));
    app.selectPeer(QStringLiteral("peer"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    emit fake->activityReceived(
        QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("machine:test"), RemoteIMActivityKind::MachineTool, true, 12000, 1});
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow")) != nullptr);
    QVERIFY(app.chatState().messagesWith(QStringLiteral("peer")).isEmpty());
    app.selectPeer(QStringLiteral("other"));
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow")) == nullptr);
    app.selectPeer(QStringLiteral("peer"));
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow")) != nullptr);
    emit fake->incomingText(QStringLiteral("peer"), QStringLiteral("真正的回复"));
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow")) != nullptr);
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("peer")).size(), 1);
    emit fake->activityReceived(
        QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("machine:test"), RemoteIMActivityKind::MachineTool, false, 1000, 2});
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow")) == nullptr);
}

void MainWindowLayoutTest::activityDurationUsesMinutesAfterSixtySeconds() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Peer"));
    app.selectPeer(QStringLiteral("peer"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    emit fake->activityReceived(
        QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("machine:duration"), RemoteIMActivityKind::MachineWorking, true, 12000, 1,
                               now - 62 * 1000, now - 417 * 1000});
    auto* bubble = window.findChild<QWidget*>(QStringLiteral("remoteImActivityBubble"));
    QTRY_VERIFY(bubble != nullptr);
    QTRY_COMPARE(bubble->accessibleName(), QStringLiteral("正在执行1分2秒，任务总耗时6分57秒"));
}

void MainWindowLayoutTest::machineActivityStartsAtTheMessageBodyEdge_data() {
    QTest::addColumn<qreal>("zoom");
    QTest::addColumn<int>("kind");
    for (const qreal zoom : {1.0, 2.0}) {
        for (const auto kind : {RemoteIMActivityKind::MachineWorking, RemoteIMActivityKind::MachineThinking,
                                RemoteIMActivityKind::MachineTool, RemoteIMActivityKind::MachineWaiting}) {
            const QByteArray name = QStringLiteral("%1-%2").arg(static_cast<int>(kind)).arg(zoom).toLatin1();
            QTest::newRow(name.constData()) << zoom << static_cast<int>(kind);
        }
    }
}

void MainWindowLayoutTest::machineActivityStartsAtTheMessageBodyEdge() {
    QFETCH(qreal, zoom);
    QFETCH(int, kind);
    ScopedMessageHeaderFont fonts;
    struct RestoreZoom {
        qreal previous = UiZoom::factor();
        ~RestoreZoom() { UiZoom::setFactor(previous); }
    } restore;
    UiZoom::setFactor(zoom);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Peer"));
    app.selectPeer(QStringLiteral("peer"));
    emit fake->incomingText(QStringLiteral("peer"), QStringLiteral("正文对齐基准：上方文字与下方活动行共用左边界。"));
    MainWindow window(app);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    emit fake->activityReceived(QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("machine:alignment"), static_cast<RemoteIMActivityKind>(kind),
                               true, 60000, 1, now - 13000, now - 75000});
    auto* body = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    auto* activity = window.findChild<QWidget*>(QStringLiteral("remoteImActivityBubble"));
    QVERIFY(body && activity);
    QTRY_VERIFY(body->isVisible() && activity->isVisible() && body->width() > UiZoom::s(100));
    QCoreApplication::processEvents();
    // Measure actual ink, not QWidget frames: the old spinner was inset inside
    // an already aligned row. Include its full stroke at both zoom factors.
    const auto firstInk = [](QWidget* widget, int logicalWidth) {
        const QImage pixels = widget->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        const qreal ratio = pixels.devicePixelRatio();
        int first = pixels.width();
        for (int y = 0; y < pixels.height(); ++y) {
            for (int x = 0; x < qMin(pixels.width(), qCeil(logicalWidth * ratio)); ++x) {
                const QColor color = pixels.pixelColor(x, y);
                // Transparent spinner spokes still contribute visible ink on
                // the white chat canvas; do not measure only the opaque spoke.
                const auto visible = [alpha = color.alpha()](int channel) {
                    return 255 - (255 - channel) * alpha / 255;
                };
                if (visible(color.red()) < 230 && visible(color.green()) < 230 && visible(color.blue()) < 230)
                    first = qMin(first, x);
            }
        }
        return first / ratio;
    };
    const qreal bodyX = body->mapTo(&window, QPoint()).x() + firstInk(body, UiZoom::s(100));
    const qreal activityX = activity->mapTo(&window, QPoint()).x() + firstInk(activity, UiZoom::s(25));
    qInfo("activity_alignment zoom=%.1f kind=%d body_x=%.2f spinner_x=%.2f", zoom, kind, bodyX, activityX);
    const QString capture = qEnvironmentVariable("MAICHAT_ACTIVITY_ALIGNMENT_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(window.grab().save(QDir(capture).filePath(QStringLiteral("activity-%1-%2.png").arg(kind).arg(zoom))));
    }
    QVERIFY2(qAbs(activityX - bodyX) <= UiZoom::s(2), "Activity spinner must begin at the visible message body edge");
    const QSize original = window.size();
    window.resize(original + QSize(80, 40));
    QTRY_COMPARE(activity->mapTo(&window, QPoint()).x(), body->mapTo(&window, QPoint()).x());
}

void MainWindowLayoutTest::transientActivityStaysAfterNewOutgoingMessage() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Peer"));
    // 超过默认渲染窗口，复现完整历史下标大于当前布局数量的长会话。
    const qint64 historyStart = QDateTime::currentMSecsSinceEpoch() - 100000;
    for (int i = 0; i < 140; ++i) {
        RemoteIMMessage history;
        history.id = QStringLiteral("history-%1").arg(i);
        history.fromUserId = QStringLiteral("peer");
        history.toUserId = QStringLiteral("owner");
        history.text = QStringLiteral("history %1").arg(i);
        history.createdAtMillis = historyStart + i;
        app.chatState().appendMessageForRestore(history);
    }
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(!window.findChildren<QWidget*>(QStringLiteral("messageRowIncoming")).isEmpty());

    emit fake->activityReceived(
        QStringLiteral("peer"),
        RemoteIMActivitySignal{QStringLiteral("machine:test"), RemoteIMActivityKind::MachineWorking, true, 60000, 1});
    auto* activityRow = window.findChild<QWidget*>(QStringLiteral("remoteImActivityRow"));
    QTRY_VERIFY(activityRow != nullptr);
    auto* activityBubble = activityRow->findChild<QWidget*>(QStringLiteral("remoteImActivityBubble"));
    QVERIFY(activityBubble != nullptr);
    QVERIFY(activityBubble->testAttribute(Qt::WA_TranslucentBackground));
    QVERIFY(!activityBubble->autoFillBackground());

    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("peer"));
    app.sendText(QStringLiteral("new prompt"));
    const QList<RemoteIMMessage> updated = app.chatState().messagesWith(QStringLiteral("peer"));
    QCOMPARE(updated.size(), 141);
    bool hasOutgoing = false;
    for (const RemoteIMMessage& message : updated) {
        if (message.direction == RemoteIMMessageDirection::Outgoing) hasOutgoing = true;
    }
    QVERIFY(hasOutgoing);
    QTRY_VERIFY(window.findChild<QWidget*>(QStringLiteral("messageRowOutgoing")) != nullptr);
    auto* outgoingRow = window.findChild<QWidget*>(QStringLiteral("messageRowOutgoing"));
    QLayout* messageLayout = activityRow->parentWidget()->layout();
    QVERIFY(messageLayout != nullptr);
    QVERIFY(messageLayout->indexOf(outgoingRow) < messageLayout->indexOf(activityRow));
    QCOMPARE(messageLayout->indexOf(activityRow), messageLayout->count() - 2);
}

// 模拟一次真实拖放：Qt 的 drop 依赖前面的 dragEnter/dragMove 建立内部状态，
// 只发 QDropEvent 会被直接丢掉。位置取 viewport 中心。
static void dropOnComposer(QTextEdit* editor, QMimeData* mime) {
    QWidget* target = editor->viewport();
    const QPointF pos(target->width() / 2.0, target->height() / 2.0);

    QDragEnterEvent enter(pos.toPoint(), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &enter);
    QDragMoveEvent move(pos.toPoint(), Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(pos, Qt::CopyAction, mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &drop);
}

// 拖一个文件进输入框，必须变成附件。此前 QTextEdit 默认行为把 file:/// URL 当成
// 纯文本插进去，用户看到一行路径、发出去的也是一行路径，附件根本没产生。
namespace {

int highlightedRowCount(const QWidget& window) {
    int highlighted = 0;
    for (QWidget* row : window.findChildren<QWidget*>()) {
        if (row->property("searchHit").toBool()) ++highlighted;
    }
    return highlighted;
}

}  // namespace

// 引用回复必须在气泡里真的画出来。
//
// 这条测的是**渲染路径**，不是摘要那几个纯函数——纯函数全绿也可能一个像素都没画上去：
// 之前我改过两处只落地了一处，编译通过、单测通过，是靠把界面跑起来才发现的。
// 「引用」的交互状态：提示条要显示回复对象，发出去之后必须自动清掉。
//
// 不清掉的后果很隐蔽：用户回复完一条，接着发一句无关的话，那句话会莫名其妙
// 也带着上一条的引用——而且发送方自己的界面上看着是对的，只有对端能看出不对。
// 会话列表必须把「刚来消息的人」排到最前面。
//
// 此前它沿用联系人列表的顺序，而那是按 userId 的字母序排的：
// 刚回你消息的人可能排在第 11 位，顶上却是几周没说过话的。
// 用户报「会话列表滚动条留白」：选中一条会话时，高亮块右侧留出一条空白，
// 看起来像滚动条位置一直空着。这条用例把它变成可测量的量——
// 抓真实绘制结果，从视口右缘往左数有多少列不是高亮色。
void MainWindowLayoutTest::selectedConversationRowReachesTheListEdge() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alpha"), QStringLiteral("Alpha"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    app.selectPeer(QStringLiteral("alpha"));
    app.sendText(QStringLiteral("hello"));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    QVERIFY2(list->count() > 0, "会话列表应至少有一行");
    list->setCurrentRow(0);
    QCoreApplication::processEvents();

    // 少量会话时不该出现纵向滚动条；留白若仍在，就与滚动条无关，是行本身没画到边。
    QVERIFY2(!list->verticalScrollBar()->isVisible(), "前提不成立：只有一条会话却出现了纵向滚动条");

    const QRect rowRect = list->visualItemRect(list->item(0));
    const QImage painted = list->viewport()->grab().toImage();
    QVERIFY(!painted.isNull());

    const QColor selected(QStringLiteral("#f0f0f0"));
    // grab() 返回的是物理像素图：rowRect 是逻辑坐标，取样前必须乘 dpr，
    // 否则高分屏上会取到别的行。
    const qreal dpr = painted.devicePixelRatio();
    const int y = qRound(rowRect.center().y() * dpr);
    QVERIFY2(y >= 0 && y < painted.height(),
             qPrintable(QStringLiteral("取样行 y=%1 超出抓图高度 %2（dpr=%3）").arg(y).arg(painted.height()).arg(dpr)));

    // 从右缘往左找第一列高亮像素，中间隔了多少列就是留白宽度（物理像素）。
    int gap = 0;
    for (int x = painted.width() - 1; x >= 0; --x) {
        if (painted.pixelColor(x, y) == selected) {
            break;
        }
        ++gap;
    }

    const int tolerance = qMax(1, qRound(dpr));
    QVERIFY2(gap <= tolerance,
             qPrintable(QStringLiteral("选中行右侧留白 %1 物理像素，应贴到列表边缘（容 %2）").arg(gap).arg(tolerance)));
}

// 上一条特意断言「没有滚动条」，只能证明委托多缩了 6px。
// 但用户截图里滚动条是在的，所以这一条把会话灌到溢出、让滚动条真的出现，
// 再量一次右侧空白——用来区分「委托内缩」和「滚动条本身占位」两件事。
void MainWindowLayoutTest::selectedConversationRowReachesTheListEdgeWithScrollBar() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    for (int i = 0; i < 40; ++i) {
        const QString id = QStringLiteral("peer%1").arg(i, 2, 10, QLatin1Char('0'));
        app.addContact(id, QStringLiteral("联系人 %1").arg(i));
    }

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    app.selectPeer(QStringLiteral("peer00"));
    app.sendText(QStringLiteral("hello"));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    list->setCurrentRow(0);
    QCoreApplication::processEvents();

    // 这条用例的前提正好和上一条相反：必须真的有滚动条，否则它什么都没测到。
    QVERIFY2(list->verticalScrollBar()->isVisible(),
             qPrintable(QStringLiteral("前提不成立：%1 条会话仍未出现纵向滚动条").arg(list->count())));

    const QRect rowRect = list->visualItemRect(list->item(0));
    const QImage painted = list->viewport()->grab().toImage();
    QVERIFY(!painted.isNull());

    const QColor selected(QStringLiteral("#f0f0f0"));
    const qreal dpr = painted.devicePixelRatio();
    const int y = qRound(rowRect.center().y() * dpr);
    QVERIFY2(y >= 0 && y < painted.height(),
             qPrintable(QStringLiteral("取样行 y=%1 超出抓图高度 %2（dpr=%3）").arg(y).arg(painted.height()).arg(dpr)));
    int gap = 0;
    for (int x = painted.width() - 1; x >= 0; --x) {
        if (painted.pixelColor(x, y) == selected) {
            break;
        }
        ++gap;
    }

    // 视口宽度已经不含滚动条，所以这里量到的仍然只该是委托自己的内缩。
    // 用户看到的整条空白 = 这里的 gap + 滚动条自身宽度；后者是 Qt 的正常占位，
    // 本用例不改也不断言它，只钉住委托这部分为 0。
    const int tolerance = qMax(1, qRound(dpr));
    QVERIFY2(gap <= tolerance, qPrintable(QStringLiteral("有滚动条时选中行右侧仍留白 %1 物理像素（容 %2；"
                                                         "抓图宽 %3，滚动条宽 %4 逻辑像素，dpr=%5）")
                                              .arg(gap)
                                              .arg(tolerance)
                                              .arg(painted.width())
                                              .arg(list->verticalScrollBar()->width())
                                              .arg(dpr)));
}

namespace {

// 真正按住滑块拖一段，而不是 setValue —— 后者绕开了命中测试，
// 收窄之后滑块是否还抓得住，只有真实鼠标事件能证明。
bool dragScrollBarHandle(QScrollBar* bar, int dyLogical) {
    QStyleOptionSlider option;
    option.initFrom(bar);
    option.orientation = bar->orientation();
    option.minimum = bar->minimum();
    option.maximum = bar->maximum();
    option.sliderPosition = bar->sliderPosition();
    option.sliderValue = bar->value();
    option.pageStep = bar->pageStep();
    option.singleStep = bar->singleStep();
    const QRect handle = bar->style()->subControlRect(QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, bar);
    if (handle.isEmpty()) {
        return false;
    }
    const QPoint from = handle.center();
    const QPoint to = from + QPoint(0, dyLogical);
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, from);
    // QTest::mouseMove 发出的移动事件 buttons 为 NoButton，QScrollBar 会当成
    // 普通悬停忽略掉，拖不动。这里手工构造一个「左键仍按住」的移动事件。
    QMouseEvent move(QEvent::MouseMove, to, bar->mapToGlobal(to), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bar, &move);
    QCoreApplication::processEvents();
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, to);
    QCoreApplication::processEvents();
    return true;
}

}  // namespace

// 收窄滚动条之后要同时成立三件事，缺一件都不算修好：
//   1. 有滚动条时确实变窄了，且宽度跟着 UiZoom 缩放（不是写死物理像素）
//   2. 还能拖、还能滚 —— 收窄不能把交互弄没
//   3. 没有滚动条时不占位，别用一条恒定留白换掉原来的问题
void MainWindowLayoutTest::listScrollBarsAreNarrowAndStillScrollableAcrossZoomLevels() {
    struct RestoreZoom {
        qreal old;
        ~RestoreZoom() {
            UiZoom::setFactor(old);
        }
    } restore{UiZoom::factor()};

    for (const qreal zoom : {0.8, 1.0, 1.5, 2.0}) {
        UiZoom::setFactor(zoom);

        auto client = std::make_unique<FakeRemoteIMClient>();
        RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
        for (int i = 0; i < 40; ++i) {
            app.addContact(QStringLiteral("peer%1").arg(i, 2, 10, QLatin1Char('0')),
                           QStringLiteral("联系人 %1").arg(i));
        }

        MainWindow window(app);
        window.resize(1280, 800);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QCoreApplication::processEvents();

        auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
        QVERIFY(list != nullptr);
        QScrollBar* bar = list->verticalScrollBar();
        QVERIFY2(bar->isVisible(), qPrintable(QStringLiteral("缩放 %1：40 条会话却没有纵向滚动条").arg(zoom)));

        // 1. 宽度：基准 8px 随缩放走。Qt 默认约 17px，这里必须明显更窄。
        const int expected = UiZoom::s(8);
        QVERIFY2(qAbs(bar->width() - expected) <= 1,
                 qPrintable(
                     QStringLiteral("缩放 %1：滚动条宽 %2px，期望约 %3px").arg(zoom).arg(bar->width()).arg(expected)));

        // 2. 还能滚：直接改值 + 真实滚轮事件都要生效。
        // 注意别假设初始位置在顶部——列表会自动滚到当前项，起始值不一定是 minimum。
        QVERIFY2(bar->maximum() > bar->minimum(),
                 qPrintable(QStringLiteral("缩放 %1：滚动范围为空，无法验证滚动").arg(zoom)));
        bar->setValue(bar->maximum());
        QCOMPARE(bar->value(), bar->maximum());
        bar->setValue(bar->minimum());
        QCOMPARE(bar->value(), bar->minimum());
        QWheelEvent wheel(QPointF(list->viewport()->rect().center()),
                          list->viewport()->mapToGlobal(list->viewport()->rect().center()), QPoint(0, -40),
                          QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, /*inverted*/ false);
        QCoreApplication::sendEvent(list->viewport(), &wheel);
        QCoreApplication::processEvents();
        QVERIFY2(bar->value() > bar->minimum(), qPrintable(QStringLiteral("缩放 %1：滚轮没有滚动列表").arg(zoom)));

        // 真实拖动：8px 宽的滑块必须还抓得住。setValue 走不到命中测试，
        // 证明不了这一点。
        bar->setValue(bar->minimum());
        QCoreApplication::processEvents();
        QVERIFY2(dragScrollBarHandle(bar, 120),
                 qPrintable(QStringLiteral("缩放 %1：会话列表滑块矩形为空，无法拖动").arg(zoom)));
        QVERIFY2(
            bar->value() > bar->minimum(),
            qPrintable(
                QStringLiteral("缩放 %1：按住会话列表滑块拖动后 value 没变（仍为 %2）").arg(zoom).arg(bar->value())));

        // 联系人列表用的是同一套样式，一并验证它也拖得动。
        auto* contacts = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
        QVERIFY(contacts != nullptr);
        auto* contactsNav = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
        QVERIFY(contactsNav != nullptr);
        contactsNav->click();
        QCoreApplication::processEvents();
        QScrollBar* contactsBar = contacts->verticalScrollBar();
        QVERIFY(contacts->isVisible());
        QVERIFY(contactsBar->isVisible());
        QVERIFY2(contactsBar->maximum() > contactsBar->minimum(), "联系人滚动范围必须非空，不能跳过拖动验证");
        QVERIFY2(qAbs(contactsBar->width() - expected) <= 1,
                 qPrintable(QStringLiteral("缩放 %1：联系人列表滚动条宽 %2px，期望约 %3px")
                                .arg(zoom)
                                .arg(contactsBar->width())
                                .arg(expected)));
        auto* contactsPane = window.findChild<QWidget*>(QStringLiteral("contactsDirectoryPane"));
        QVERIFY(contactsPane != nullptr);
        const int barRight = contactsBar->mapTo(contactsPane, QPoint(contactsBar->width(), 0)).x();
        const int trailingGap = contactsPane->width() - barRight;
        QVERIFY2(trailingGap <= 1,
                 qPrintable(QStringLiteral("缩放 %1：联系人滚动条到分割线仍有 %2px 空隙").arg(zoom).arg(trailingGap)));
        contactsBar->setValue(contactsBar->minimum());
        QCoreApplication::processEvents();
        QVERIFY2(dragScrollBarHandle(contactsBar, 120),
                 qPrintable(QStringLiteral("缩放 %1：联系人列表滑块矩形为空").arg(zoom)));
        QVERIFY2(contactsBar->value() > contactsBar->minimum(),
                 qPrintable(QStringLiteral("缩放 %1：拖动联系人列表滑块后 value 没变").arg(zoom)));
    }

    // 3. 会话很少时不该有滚动条，也不该留下它的占位宽度。
    UiZoom::setFactor(1.0);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("solo"), QStringLiteral("Solo"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();

    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    QVERIFY2(!list->verticalScrollBar()->isVisible(), "只有一条会话时不该出现滚动条");
    QCOMPARE(list->viewport()->width(), list->width());
}

void MainWindowLayoutTest::conversationSidebarRetainsViewportDuringStateRefresh() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("sidebar-refresh-owner"), std::move(client));
    for (int i = 0; i < 60; ++i)
        app.addContact(QStringLiteral("peer%1").arg(i, 2, 10, QLatin1Char('0')),
                       QStringLiteral("Peer %1").arg(i, 2, 10, QLatin1Char('0')));
    app.selectPeer(QStringLiteral("peer00"));
    const auto selected = app.chatState().receiveText(QStringLiteral("peer00"), QStringLiteral("Selected conversation"));
    const auto unread = app.chatState().receiveText(QStringLiteral("peer59"), QStringLiteral("Unread conversation"));
    QVERIFY(app.chatState().updateMessageTime(selected.id, 2000));
    QVERIFY(app.chatState().updateMessageTime(unread.id, 1000));
    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list);
    QTRY_COMPARE(list->count(), 60);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("peer00"));
    auto* bar = list->verticalScrollBar();
    QVERIFY(bar->isVisible() && bar->maximum() > 0);
    QVERIFY(dragScrollBarHandle(bar, 160));
    QTRY_VERIFY(bar->value() > 0);
    QVERIFY(list->visualItemRect(list->currentItem()).bottom() < 0);
    const int position = bar->value();
    const QModelIndex first = list->indexAt(QPoint(5, 1));
    QVERIFY(first.isValid());
    const QString firstPeer = first.data(Qt::UserRole).toString();
    const int firstTop = list->visualRect(first).top();
    const QString currentPeer = app.chatState().selectedPeerId();
    QSignalSpy selectionChanges(&app, &RemoteIMApplication::selectionChanged);
    const QString captureDirectory = qEnvironmentVariable("MAICHAT_CONVERSATION_SCROLL_CAPTURE_DIR");
    const auto capture = [&](const QString& phase) {
        const QModelIndex visible = list->indexAt(QPoint(5, 1));
        qInfo("conversation_scroll phase=%s value=%d first=%s top=%d selected=%s", qPrintable(phase),
              bar->value(), qPrintable(visible.data(Qt::UserRole).toString()),
              visible.isValid() ? list->visualRect(visible).top() : 0,
              qPrintable(app.chatState().selectedPeerId()));
        return captureDirectory.isEmpty() || (QDir().mkpath(captureDirectory)
            && window.grab().save(QDir(captureDirectory).filePath(QStringLiteral("sidebar-%1.png").arg(phase))));
    };
    QVERIFY(capture(QStringLiteral("before")));
    for (int refresh = 0; refresh < 3; ++refresh) {
        emit app.stateChanged();
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        // Capture before asserting so the failing implementation retains both
        // the user's scrolled viewport and the refreshed, displaced viewport.
        QVERIFY(capture(QStringLiteral("after-%1").arg(refresh)));
        QCOMPARE(bar->value(), position);
        const QModelIndex visible = list->indexAt(QPoint(5, 1));
        QVERIFY(visible.isValid());
        QCOMPARE(visible.data(Qt::UserRole).toString(), firstPeer);
        QCOMPARE(list->visualRect(visible).top(), firstTop);
        QCOMPARE(app.chatState().selectedPeerId(), currentPeer);
        QVERIFY(list->currentItem());
        QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), currentPeer);
        QCOMPARE(selectionChanges.count(), 0);
        QCOMPARE(app.chatState().unreadCount(QStringLiteral("peer59")), 1);
        QListWidgetItem* unreadItem = nullptr;
        for (int row = 0; row < list->count(); ++row)
            if (list->item(row)->data(Qt::UserRole).toString() == QStringLiteral("peer59")) unreadItem = list->item(row);
        QVERIFY(unreadItem);
        QCOMPARE(unreadItem->data(Qt::UserRole + 4).toInt(), 1);
    }
}

void MainWindowLayoutTest::conversationSidebarRetainsHeldDragDuringStateRefresh() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("sidebar-held-drag-owner"), std::move(client));
    for (int i = 0; i < 60; ++i)
        app.addContact(QStringLiteral("peer%1").arg(i, 2, 10, QLatin1Char('0')),
                       QStringLiteral("Peer %1").arg(i, 2, 10, QLatin1Char('0')));
    app.selectPeer(QStringLiteral("peer00"));
    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list && list->currentItem());
    auto* bar = list->verticalScrollBar();
    QVERIFY(bar->isVisible() && bar->maximum() > 0);
    QStyleOptionSlider option;
    option.initFrom(bar);
    option.orientation = bar->orientation();
    option.minimum = bar->minimum();
    option.maximum = bar->maximum();
    option.sliderPosition = bar->sliderPosition();
    option.sliderValue = bar->value();
    option.pageStep = bar->pageStep();
    option.singleStep = bar->singleStep();
    const QRect handle = bar->style()->subControlRect(QStyle::CC_ScrollBar, &option,
                                                     QStyle::SC_ScrollBarSlider, bar);
    QVERIFY(!handle.isEmpty());
    QSignalSpy selectionChanges(&app, &RemoteIMApplication::selectionChanged);
    const QPoint from = handle.center();
    const QPoint held = from + QPoint(0, 160);
    QTest::mousePress(bar, Qt::LeftButton, Qt::NoModifier, from);
    const auto releaseHeldHandle = qScopeGuard([bar, held] {
        if (bar->isSliderDown()) QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, held);
    });
    // Keep LeftButton in buttons throughout the gesture; QTest::mouseMove
    // alone would exercise hovering instead of an active scrollbar drag.
    QMouseEvent firstMove(QEvent::MouseMove, held, bar->mapToGlobal(held),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bar, &firstMove);
    QCoreApplication::processEvents();
    QVERIFY(bar->isSliderDown());
    QVERIFY(bar->value() > 0);
    QVERIFY(list->visualItemRect(list->currentItem()).bottom() < 0);
    const int heldValue = bar->value();
    const QModelIndex first = list->indexAt(QPoint(5, 1));
    QVERIFY(first.isValid());
    const QString firstPeer = first.data(Qt::UserRole).toString();
    const int firstTop = list->visualRect(first).top();
    emit app.stateChanged();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY2(bar->isSliderDown(), "A passive refresh must not release the user's held scrollbar");
    QCOMPARE(bar->value(), heldValue);
    const QModelIndex retained = list->indexAt(QPoint(5, 1));
    QVERIFY(retained.isValid());
    QCOMPARE(retained.data(Qt::UserRole).toString(), firstPeer);
    QCOMPARE(list->visualRect(retained).top(), firstTop);
    const QPoint further = held + QPoint(0, 80);
    QMouseEvent continuedMove(QEvent::MouseMove, further, bar->mapToGlobal(further),
                              Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(bar, &continuedMove);
    QCoreApplication::processEvents();
    QVERIFY2(bar->value() > heldValue, "The same held gesture must continue scrolling after refresh");
    QTest::mouseRelease(bar, Qt::LeftButton, Qt::NoModifier, further);
    QVERIFY(!bar->isSliderDown());
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("peer00"));
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("peer00"));
    QCOMPARE(selectionChanges.count(), 0);
}

void MainWindowLayoutTest::conversationSidebarRefreshRetainsSelectionAndUpdatesUnreadOrdering() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("sidebar-order-owner"), std::move(client));
    for (int i = 0; i < 60; ++i)
        app.addContact(QStringLiteral("peer%1").arg(i, 2, 10, QLatin1Char('0')),
                       QStringLiteral("Peer %1").arg(i, 2, 10, QLatin1Char('0')));
    app.selectPeer(QStringLiteral("peer00"));
    const auto selected = app.chatState().receiveText(QStringLiteral("peer00"), QStringLiteral("Keep this conversation open"));
    QVERIFY(app.chatState().updateMessageTime(selected.id, 1000));
    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    auto* title = window.findChild<QLabel*>(QStringLiteral("chatTitle"));
    QVERIFY(list && title);
    QTRY_COMPARE(list->count(), 60);
    QVERIFY(dragScrollBarHandle(list->verticalScrollBar(), 160));
    QVERIFY(list->visualItemRect(list->currentItem()).bottom() < 0);
    const QModelIndex first = list->indexAt(QPoint(5, 1));
    QVERIFY(first.isValid());
    const QString firstPeer = first.data(Qt::UserRole).toString();
    const int firstTop = list->visualRect(first).top();
    QSignalSpy selectionChanges(&app, &RemoteIMApplication::selectionChanged);
    emit fake->incomingText(QStringLiteral("peer59"), QStringLiteral("Promote this unread conversation"));
    RemoteIMMessage latest;
    QVERIFY(app.chatState().latestMessageWith(QStringLiteral("peer59"), &latest));
    QVERIFY(app.chatState().updateMessageTime(latest.id, 9000));
    emit app.stateChanged();
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("peer59"));
    QCOMPARE(list->item(0)->data(Qt::UserRole + 4).toInt(), 1);
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("peer59")), 1);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("peer00"));
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("peer00"));
    QCOMPARE(title->text(), QStringLiteral("Peer 00"));
    QCOMPARE(selectionChanges.count(), 0);
    const QModelIndex retained = list->indexAt(QPoint(5, 1));
    QVERIFY(retained.isValid());
    QCOMPARE(retained.data(Qt::UserRole).toString(), firstPeer);
    QCOMPARE(list->visualRect(retained).top(), firstTop);
    // A deliberate user selection must still open the reordered conversation
    // and clear unread state after passive refresh has preserved browsing.
    list->scrollToItem(list->item(0));
    QCoreApplication::processEvents();
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      list->visualItemRect(list->item(0)).center());
    QTRY_COMPARE(app.chatState().selectedPeerId(), QStringLiteral("peer59"));
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("peer59")), 0);
    QCOMPARE(list->item(0)->data(Qt::UserRole + 4).toInt(), 0);
    QCOMPARE(title->text(), QStringLiteral("Peer 59"));
    QCOMPARE(selectionChanges.count(), 1);
}

// 同秒消息和状态刷新仍保持会话列表稳定倒序，避免仅因重绘而抖动。
void MainWindowLayoutTest::conversationListPutsNewestMessageFirst() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    // 故意让字母序和时间序相反：alpha 名字最小但消息最旧。
    app.addContact(QStringLiteral("alpha"), QStringLiteral("Alpha"));
    app.addContact(QStringLiteral("bravo"), QStringLiteral("Bravo"));
    app.addContact(QStringLiteral("charlie"), QStringLiteral("Charlie"));
    // 从没聊过的联系人，应当沉到最后。
    app.addContact(QStringLiteral("delta"), QStringLiteral("Delta"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    app.selectPeer(QStringLiteral("alpha"));
    app.sendText(QStringLiteral("最早"));
    app.selectPeer(QStringLiteral("bravo"));
    app.sendText(QStringLiteral("中间"));
    app.selectPeer(QStringLiteral("charlie"));
    app.sendText(QStringLiteral("最新"));
    QCoreApplication::processEvents();

    // 显式给三条消息设置**严格递增且互不相同**的时间。
    //
    // 原来这条用例连发三条就直接断言，时间戳由机器快慢决定：
    // 恰好不同就走时间分支（通过），恰好相同就走并列分支（失败）。
    // 结果是它在 Windows 恒绿、在 macOS 恒红，看着像平台差异，
    // 其实是**用例根本没控制住自己的前提**。
    //
    // 产品口径是「时间相同按首字母」，所以这里要测的是时间不同时按时间排——
    // 那就必须让时间确实不同，而不是指望它不同。
    struct Seed {
        const char* peer;
        qint64 at;
    };
    const QList<Seed> seeds{{"alpha", 1000}, {"bravo", 2000}, {"charlie", 3000}};
    for (const Seed& seed : seeds) {
        RemoteIMMessage m;
        QVERIFY(app.chatState().latestMessageWith(QString::fromLatin1(seed.peer), &m));
        QVERIFY(app.chatState().updateMessageTime(m.id, seed.at));
    }
    emit app.stateChanged();  // 走 MainWindow 平时重排列表的那条真实路径
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    QStringList order;
    for (int row = 0; row < list->count(); ++row) {
        // Qt::UserRole 就是 MainWindow.cpp 里的 UserIdRole（存 userId）。
        order.append(list->item(row)->data(Qt::UserRole).toString());
    }
    QVERIFY2(order.size() >= 4, qPrintable(QStringLiteral("会话数不对：%1").arg(order.size())));
    QCOMPARE(order.at(0), QStringLiteral("charlie"));
    QCOMPARE(order.at(1), QStringLiteral("bravo"));
    QCOMPARE(order.at(2), QStringLiteral("alpha"));
    // 没有消息的排最后，而不是因为名字靠前就冒到上面。
    QCOMPARE(order.at(3), QStringLiteral("delta"));

    // 给最旧的那个补一条新消息、并显式设成最大时间，它必须立刻升到第一。
    // 这里同样不依赖「新发的消息时间一定更大」——那又会变成碰运气。
    app.selectPeer(QStringLiteral("alpha"));
    app.sendText(QStringLiteral("又说话了"));
    RemoteIMMessage revived;
    QVERIFY(app.chatState().latestMessageWith(QStringLiteral("alpha"), &revived));
    QVERIFY(app.chatState().updateMessageTime(revived.id, 9000));
    emit app.stateChanged();
    QCoreApplication::processEvents();
    QCOMPARE(list->item(0)->data(Qt::UserRole).toString(), QStringLiteral("alpha"));
}

// 时间完全相同时按首字母稳定排序。
//
// 产品口径：时间戳是秒级精度，同秒并列按名字即可，不引入额外的活动顺序状态。
// 这条用例钉住的是「并列时的行为是确定的」——不是随机、也不会每次刷新变一个样。
void MainWindowLayoutTest::conversationListBreaksTimeTiesByName() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("charlie"), QStringLiteral("Charlie"));
    app.addContact(QStringLiteral("alpha"), QStringLiteral("Alpha"));
    app.addContact(QStringLiteral("bravo"), QStringLiteral("Bravo"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    for (const char* peer : {"charlie", "alpha", "bravo"}) {
        app.selectPeer(QString::fromLatin1(peer));
        app.sendText(QStringLiteral("同一时刻"));
    }
    // 三条设成**完全相同**的时间，强制走并列分支。
    for (const char* peer : {"charlie", "alpha", "bravo"}) {
        RemoteIMMessage m;
        QVERIFY(app.chatState().latestMessageWith(QString::fromLatin1(peer), &m));
        QVERIFY(app.chatState().updateMessageTime(m.id, 5000));
    }
    emit app.stateChanged();
    QCoreApplication::processEvents();

    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    QStringList order;
    for (int row = 0; row < list->count(); ++row) {
        order.append(list->item(row)->data(Qt::UserRole).toString());
    }
    QCOMPARE(order, QStringList({QStringLiteral("alpha"), QStringLiteral("bravo"), QStringLiteral("charlie")}));

    // 再刷一次必须还是同样的顺序：并列时如果顺序不稳定，列表会自己抖。
    emit app.stateChanged();
    QCoreApplication::processEvents();
    QStringList again;
    for (int row = 0; row < list->count(); ++row) {
        again.append(list->item(row)->data(Qt::UserRole).toString());
    }
    QCOMPARE(again, order);
}

// 引用栏必须显示目标消息，发送后清掉引用状态，避免下一条消息误带旧引用。
void MainWindowLayoutTest::replyBarShowsTargetAndClearsAfterSending() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    app.selectPeer(QStringLiteral("phone-user"));

    app.sendText(QStringLiteral("原始消息内容"));
    QCoreApplication::processEvents();

    auto* replyBar = window.findChild<QWidget*>(QStringLiteral("pendingReplyBar"));
    auto* replyLabel = window.findChild<QLabel*>(QStringLiteral("pendingReplyLabel"));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(replyBar != nullptr);
    QVERIFY(replyLabel != nullptr);
    QVERIFY(editor != nullptr);
    // 还没点「引用」时提示条不该出现。
    QVERIFY(replyBar->isHidden());

    // 直接调菜单动作背后的入口，而不是模拟右键弹窗：QMenu::exec 会阻塞事件循环，
    // 在测试里点它需要额外的定时器配合，测的还是 Qt 自己的菜单而不是我们的逻辑。
    window.beginReplyTo(app.chatState().messages().last());
    QCoreApplication::processEvents();
    QVERIFY2(!replyBar->isHidden(), "点了引用之后提示条必须出现");
    QVERIFY2(replyLabel->text().contains(QStringLiteral("原始消息内容")),
             qPrintable(QStringLiteral("提示条没显示回复对象：") + replyLabel->text()));

    editor->setPlainText(QStringLiteral("这是回复内容"));
    // 点真实的发送按钮，走用户实际走的那条路。
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(sendButton != nullptr);
    QTest::mouseClick(sendButton, Qt::LeftButton);
    QCoreApplication::processEvents();

    QVERIFY2(replyBar->isHidden(), "发送后提示条必须收起，否则下一条会带上旧引用");
    const RemoteIMMessage sent = app.chatState().messages().last();
    QCOMPARE(sent.text, QStringLiteral("这是回复内容"));
    QVERIFY2(sent.hasQuote, "回复必须带上引用");
    QVERIFY(sent.quote.digest.contains(QStringLiteral("原始消息内容")));

    // 再发一条普通消息，绝不能继续带引用。
    editor->setPlainText(QStringLiteral("一句无关的话"));
    QTest::mouseClick(sendButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    const RemoteIMMessage plain = app.chatState().messages().last();
    QCOMPARE(plain.text, QStringLiteral("一句无关的话"));
    QVERIFY2(!plain.hasQuote, "引用是单条回复的属性，不能粘在后续消息上");
}

namespace {

// 引用块所在的气泡会在「排队 → 已发送」时被整块重建，旧的走 deleteLater：
// 那一瞬间 findChild 能同时看见新旧两个同名部件，而旧的马上就要被销毁。
// 所以必须先让事件循环把重建和销毁都跑完，再去取——顺序反了就会拿到野指针
// （实测直接崩在 QWidget::mapTo）。取到后还要求「只有一个」，否则说明没settle。
QWidget* settledQuoteBlock(QWidget& window) {
    QWidget* block = nullptr;
    // QTRY_ 宏只能用在测试方法里，这里手动转事件循环。
    for (int i = 0; i < 50; ++i) {
        QTest::qWait(20);
        const QList<QWidget*> blocks = window.findChildren<QWidget*>(QStringLiteral("messageQuoteBlock"));
        if (blocks.size() != 1) continue;
        block = blocks.first();
        // 高度为 0 表示布局还没跑，这时候的坐标是假的，点下去会落到窗口外。
        if (block->height() > 0) return block;
    }
    return block;
}

}  // namespace

void MainWindowLayoutTest::clickingQuoteBlockJumpsToTheOriginalMessage() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    app.selectPeer(QStringLiteral("phone-user"));

    app.sendText(QStringLiteral("这是被引用的原始消息"));
    QCoreApplication::processEvents();
    const QList<RemoteIMMessage> seeded = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QVERIFY(!seeded.isEmpty());
    const RemoteIMMessage original = seeded.last();

    // 中间塞一批，保证原消息不是「刚好就在回复旁边」——否则不跳转也能碰巧通过。
    for (int i = 0; i < 12; ++i) {
        app.sendText(QStringLiteral("填充消息 %1").arg(i));
        QCoreApplication::processEvents();
    }

    const RemoteIMQuote quote = MessageQuote::quoteFor(original);
    QVERIFY2(!quote.msgId.isEmpty(), "引用必须带上原始 SDK 消息 ID，否则块根本不可点");
    app.sendText(QStringLiteral("这是回复"), quote, true);

    QWidget* block = settledQuoteBlock(window);
    QVERIFY2(block != nullptr, "带引用的消息必须渲染出引用块");
    QVERIFY2(block->height() > 0, "引用块必须已经完成布局，否则点击坐标是假的");
    QCOMPARE(block->property("quoteTargetId").toString(), quote.msgId);

    const auto highlightedRow = [&window]() -> QWidget* {
        QWidget* found = nullptr;
        for (QWidget* candidate : window.findChildren<QWidget*>()) {
            if (!candidate->property("searchHit").toBool()) continue;
            // 同一时刻只该有一条高亮；多于一条说明上一次的没清掉。
            if (found) return nullptr;
            found = candidate;
        }
        return found;
    };

    QVERIFY2(highlightedRow() == nullptr, "还没点，不该有任何消息被高亮");

    QTest::mouseClick(block, Qt::LeftButton);
    // 跳转被推迟到下一轮事件循环（它可能触发整屏刷新），所以要真正转起事件循环。
    QTest::qWait(100);

    QWidget* row = highlightedRow();
    QVERIFY2(row != nullptr, "点击引用块必须定位并高亮原消息");
    // 高亮到「某一条」不算数，必须高亮到「被引用的那一条」：
    // 只断言存在高亮的话，跳到任意一条都能过。
    auto* body = row->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY2(body != nullptr, "高亮的行里应当有正文");
    QVERIFY2(body->plainText().contains(QStringLiteral("这是被引用的原始消息")),
             qPrintable(QStringLiteral("跳错了行，正文是：") + body->plainText()));
}

void MainWindowLayoutTest::clickingQuoteBlockSaysSoWhenTheOriginalIsNotLocal() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    app.selectPeer(QStringLiteral("phone-user"));

    // 引用一条本地根本没有的消息：别的设备发的、或本地已清理过的历史。
    RemoteIMQuote quote;
    quote.msgId = QStringLiteral("not-in-this-database");
    quote.senderId = QStringLiteral("phone-user");
    quote.digest = QStringLiteral("只剩快照的原文");
    quote.kind = QStringLiteral("text");
    app.sendText(QStringLiteral("这是回复"), quote, true);

    QWidget* block = settledQuoteBlock(window);
    QVERIFY(block != nullptr);
    QVERIFY(block->height() > 0);

    QTest::mouseClick(block, Qt::LeftButton);
    QTest::qWait(100);

    // 手型光标等于承诺了会有反应，所以定位不到时必须说一句，不能静默。
    auto* toast = window.findChild<QLabel*>(QStringLiteral("toast"));
    QVERIFY2(toast != nullptr && toast->isVisible(), "定位不到原消息时必须给出提示");
    QVERIFY2(toast->text().contains(QStringLiteral("原消息")),
             qPrintable(QStringLiteral("提示文案不对：") + toast->text()));
}

void MainWindowLayoutTest::quotedReplyRendersQuoteBlockAboveBody() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    app.selectPeer(QStringLiteral("phone-user"));

    app.sendText(QStringLiteral("这是被引用的原始消息"));
    QCoreApplication::processEvents();
    // 没有引用时不该凭空冒出引用块。
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("messageQuoteBlock")) == nullptr);

    RemoteIMQuote quote;
    quote.senderId = QStringLiteral("phone-user");
    quote.digest = QStringLiteral("这是被引用的原始消息");
    quote.kind = QStringLiteral("text");
    app.sendText(QStringLiteral("这是回复"), quote, true);
    QCoreApplication::processEvents();

    QWidget* block = window.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    QVERIFY2(block != nullptr, "带引用的消息必须渲染出引用块");
    // findChild 找得到 ≠ 真的画出来了：部件只要 parent 还在就找得到，
    // 哪怕它压根没被加进布局（deleteLater 也不会立刻销毁它）。
    // 所以断言必须落在「进了父气泡的布局」上，否则这条测试是恒真的。
    QWidget* bubble = block->parentWidget();
    QVERIFY(bubble != nullptr);
    QVERIFY(bubble->layout() != nullptr);
    QVERIFY2(bubble->layout()->indexOf(block) >= 0, "引用块必须被加入气泡布局");
    // 并且排在正文之上。
    QCOMPARE(bubble->layout()->indexOf(block), 0);
    auto* text = block->findChild<QLabel*>(QStringLiteral("messageQuoteText"));
    QVERIFY(text != nullptr);
    // 状态更新可能经 deleteLater 替换待处理行；每次重试重新找当前标签，
    // 不持有已删除的控件指针。
    const auto currentQuoteText = [&window] {
        const auto* label = window.findChild<QLabel*>(QStringLiteral("messageQuoteText"));
        return label ? label->text() : QString();
    };
    QTRY_VERIFY2(currentQuoteText().contains(QStringLiteral("这是被引用的原始消息")),
                 qPrintable(QStringLiteral("引用块内容不对：") + currentQuoteText()));
    QVERIFY(currentQuoteText().contains(QStringLiteral("phone-user")));
}

void MainWindowLayoutTest::droppingFilesIntoComposerAttachesThemInsteadOfPastingPaths() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString docPath = QDir(dir.path()).filePath(QStringLiteral("report.txt"));
    QFile doc(docPath);
    QVERIFY(doc.open(QIODevice::WriteOnly));
    doc.write("hello");
    doc.close();

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(sendButton != nullptr);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(docPath)});
    dropOnComposer(editor, &mime);

    auto* strip = editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(strip && strip->isVisible() && editor->toPlainText().isEmpty());
    QVERIFY(strip->mapTo(&window,QPoint()).y() < editor->mapTo(&window,QPoint()).y());
    auto* tag = strip->findChild<QLabel*>("draftFileThumbnail");
    QVERIFY(tag && tag->text()=="report.txt" && tag->isVisible());
    auto* size = tag->findChild<QLabel*>("draftFileSize");
    QVERIFY(size && size->text().contains("5"));
    auto* remove = tag->findChild<QPushButton*>("removeDraftFile");
    QVERIFY(remove);
    remove->click();
    QVERIFY(!strip->isVisible() && !sendButton->isEnabled() && doc.exists());
    dropOnComposer(editor,&mime);
    QVERIFY(sendButton->isEnabled());
    if (const auto path = qEnvironmentVariable("MAICHAT_FILE_TAGS"); !path.isEmpty())
        QVERIFY(window.grab().save(path+"/im-file.png"));

    sendButton->click();
    QCOMPARE(fakeClient->lastFilePeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastFilePath(), docPath);
    QCOMPARE(fakeClient->lastFileName(), QStringLiteral("report.txt"));
}

void MainWindowLayoutTest::droppingVideoIntoComposerUsesCopyAndSendsTheOriginalVideo_data() {
    QTest::addColumn<QString>("suffix");
    QTest::addColumn<bool>("editorFrame");
    for (const QString& suffix : {QStringLiteral("mp4"), QStringLiteral("mov")})
        for (const bool frame : {false, true})
            QTest::newRow(qPrintable(suffix + (frame ? QStringLiteral("-frame") : QStringLiteral("-viewport"))))
                << suffix << frame;
}

void MainWindowLayoutTest::droppingVideoIntoComposerUsesCopyAndSendsTheOriginalVideo() {
    QFETCH(QString, suffix);
    QFETCH(bool, editorFrame);
    ScopedNotificationSettings preferences;
    const QString fixture = QFINDTESTDATA("../../../MaiAgent/Graphics/tests/fixtures/tiny-red.mp4");
    QVERIFY(!fixture.isEmpty());
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("owned clip 视频.%1").arg(suffix));
    QVERIFY(QFile::copy(fixture, sourcePath));
    QFile source(sourcePath);
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray sourceBytes = source.readAll();
    source.close();
    QVERIFY(!sourceBytes.isEmpty());
    const QByteArray sourceHash = QCryptographicHash::hash(sourceBytes, QCryptographicHash::Sha256);
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-video-drop-owner"), std::move(client));
    app.addContact(QStringLiteral("owned-video-drop-peer"), QStringLiteral("Owned video recipient"));
    app.selectPeer(QStringLiteral("owned-video-drop-peer"));
    // Retire only the cover recorded by this owned FakeClient send. Destroy
    // the window before retiring that cover, including on failure.
    const auto removeOwnedCover = qScopeGuard([fake] {
        if (!fake->lastVideo().coverPath.isEmpty()) QFile::remove(fake->lastVideo().coverPath);
    });
    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor && send);
    const QString caption = QStringLiteral("Existing video caption 保持原样");
    editor->setPlainText(caption);
    editor->moveCursor(QTextCursor::End);
    QSignalSpy errors(&app, &RemoteIMApplication::errorMessage);
    int ownedDialogs = 0;
    QElapsedTimer guardDeadline;
    guardDeadline.start();
    QTimer dialogGuard;
    dialogGuard.setInterval(10);
    connect(&dialogGuard, &QTimer::timeout, &window, [&] {
        for (auto* dialog : window.findChildren<AppMessageDialog*>()) {
            if (!dialog->isVisible()) continue;
            ++ownedDialogs;
            dialog->reject();
        }
        if (guardDeadline.elapsed() > 10'000) dialogGuard.stop();
    });
    dialogGuard.start(); // Close only this owned window's error dialog, even inside exec().
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(sourcePath)});
    QWidget* target = editorFrame ? static_cast<QWidget*>(editor) : editor->viewport();
    const QPoint point = editorFrame ? QPoint(1, 1) : target->rect().center();
    // Qt chooses the proposed move modifier through the platform plugin.
    // Offscreen on Mac uses the generic implementation, not Cocoa's.
    const auto modifiers = QGuiApplication::platformName() == "cocoa" ? Qt::ControlModifier : Qt::ShiftModifier;
    const Qt::DropActions actions = Qt::MoveAction | Qt::CopyAction;
    QDragEnterEvent enter(point, actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(enter.proposedAction(), Qt::MoveAction);
    QApplication::sendEvent(target, &enter);
    QDragMoveEvent move(point, actions, &mime, Qt::LeftButton, modifiers);
    QApplication::sendEvent(target, &move);
    QDropEvent drop(QPointF(point), actions, &mime, Qt::LeftButton, modifiers);
    QCOMPARE(drop.proposedAction(), Qt::MoveAction);
    QApplication::sendEvent(target, &drop);
    QVERIFY(enter.isAccepted() && move.isAccepted() && drop.isAccepted());
    QCOMPARE(enter.dropAction(), Qt::CopyAction);
    QCOMPARE(move.dropAction(), Qt::CopyAction);
    QCOMPARE(drop.dropAction(), Qt::CopyAction);
    const QString draft = editor->toPlainText();
    QCOMPARE(draft, caption);
    auto* tag = editor->parentWidget()->findChild<QLabel*>("draftFileThumbnail");
    QVERIFY(tag && tag->isVisible());
    QCOMPARE(tag->accessibleName(), QFileInfo(sourcePath).fileName());
    QVERIFY(send->isEnabled());
    const QString captureDirectory = qEnvironmentVariable("MAICHAT_VIDEO_DROP_CAPTURE_DIR");
    if (!captureDirectory.isEmpty()) {
        QVERIFY(QDir().mkpath(captureDirectory));
        QVERIFY(window.grab().save(QDir(captureDirectory).filePath(
            QStringLiteral("video-drop-%1-%2.png").arg(suffix, editorFrame ? QStringLiteral("frame") : QStringLiteral("viewport")))));
    }
    QTest::mouseClick(send, Qt::LeftButton);
    QCoreApplication::processEvents();
    QCOMPARE(errors.count(), 0);
    QCOMPARE(ownedDialogs, 0);
    QCOMPARE(fake->lastVideoPeerId(), QStringLiteral("owned-video-drop-peer"));
    QCOMPARE(fake->lastVideo().videoPath, sourcePath);
    QVERIFY(fake->lastVideo().isValid());
    QCOMPARE(fake->lastFilePath(), QString());
    QVERIFY(source.open(QIODevice::ReadOnly));
    const QByteArray retained = source.readAll();
    QCOMPARE(retained, sourceBytes);
    QCOMPARE(QCryptographicHash::hash(retained, QCryptographicHash::Sha256), sourceHash);
}

// 拖进来的图片按图片发，且发的是原文件本身——不重新编码成 PNG，
// 否则一张 3MB 的 JPG 会被放大成十几 MB。
void MainWindowLayoutTest::droppingAnImageFileSendsTheOriginalFileAsAnImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString imagePath = QDir(dir.path()).filePath(QStringLiteral("photo.png"));
    QImage image(40, 20, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(imagePath, "PNG"));

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);

    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imagePath)});
    dropOnComposer(editor, &mime);

    QVERIFY(editor->toPlainText().isEmpty());
    auto* thumb = editor->parentWidget()->findChild<QLabel*>("draftImageThumbnail");
    QVERIFY(thumb && thumb->isVisible());
    QTRY_VERIFY(!thumb->pixmap().isNull());
    QTest::mouseClick(thumb, Qt::LeftButton);
    QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
    QVERIFY(preview && preview->isVisible());
    QCOMPARE(preview->sourceImage().size(), image.size());
    QTest::keyClick(preview, Qt::Key_Escape);
    QTRY_VERIFY(!preview);
    QVERIFY(fakeClient->lastImagePath().isEmpty());

    // The thumbnail can outlive its original. Keep a recoverable draft
    // instead of passing off thumbnail pixels as the full-size image.
    const auto moved = dir.filePath("moved.png");
    QVERIFY(QFile::rename(imagePath, moved));
    QTest::mouseClick(thumb, Qt::LeftButton);
    preview = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
    QVERIFY(preview && preview->isVisible() && preview->sourceImage().isNull());
    QCOMPARE(preview->findChild<QLabel*>("imagePreviewCanvas")->text(), QStringLiteral("图片无法加载"));
    QTest::keyClick(preview, Qt::Key_Escape);
    QTRY_VERIFY(!preview);
    QVERIFY(QFile::rename(moved, imagePath));
    auto* remove = thumb->findChild<QPushButton*>("removeDraftImage");
    QVERIFY(remove && remove->isVisible());
    QTest::mouseClick(remove, Qt::LeftButton);
    QVERIFY(!window.findChild<ImagePreviewDialog*>("imagePreviewDialog"));
    QVERIFY(!editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip")->isVisible());
    dropOnComposer(editor, &mime);
    sendButton->click();

    QCOMPARE(fakeClient->lastImagePeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastImagePath(), imagePath);  // 原文件，不是临时 PNG 副本
    QCOMPARE(fakeClient->lastFilePath(), QString());   // 没有走文件卡分支
}

// 设置项增多时边框仍须可见，行背景不能覆盖面板层级。
void MainWindowLayoutTest::settingsPanelBorderIsNotCoveredByRows() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);

    auto* panel = window.findChild<QWidget*>(QStringLiteral("settingsPanel"));
    QVERIFY(panel != nullptr);
    panel->resize(600, 400);
    const QImage painted = panel->grab().toImage();
    QVERIFY(!painted.isNull());

    // 子控件不得覆盖面板外框。这里断言的是"画出来了什么"：
    // 沿高度多点采样，左右边框都得在。
    const auto nearBorder = [](QRgb c) {
        // 抗锯齿会让边框像素略有出入，允许小幅偏差但必须明显不是白色。
        return qAbs(qRed(c) - 0xda) < 24 && qAbs(qGreen(c) - 0xe4) < 24 && qAbs(qBlue(c) - 0xf0) < 24;
    };

    int leftHits = 0;
    int rightHits = 0;
    int sampled = 0;
    QStringList leftMisses;
    QStringList rightMisses;
    const auto describeMiss = [](int y, QRgb first, QRgb second) {
        return QStringLiteral("y=%1 [%2,%3]")
            .arg(y)
            .arg(QString::number(first & 0x00ffffff, 16).rightJustified(6, QLatin1Char('0')))
            .arg(QString::number(second & 0x00ffffff, 16).rightJustified(6, QLatin1Char('0')));
    };
    // 圆角边界会产生平台相关的抗锯齿像素，竖边检查应避开四个圆角。
    // painted 使用物理像素；圆角和采样步长按 DPR 换算，避免把 Retina 圆角当缺边。
    const qreal scale = painted.devicePixelRatio();
    const int cornerGuard = qRound(UiZoom::s(18) * scale);
    const int sampleStep = qMax(1, qRound(UiZoom::s(12) * scale));
    for (int y = cornerGuard; y < painted.height() - cornerGuard; y += sampleStep) {
        ++sampled;
        const QRgb leftOuter = painted.pixel(0, y);
        const QRgb leftInner = painted.pixel(1, y);
        if (nearBorder(leftOuter) || nearBorder(leftInner)) {
            ++leftHits;
        } else {
            leftMisses.append(describeMiss(y, leftOuter, leftInner));
        }
        const int w = painted.width();
        const QRgb rightOuter = painted.pixel(w - 1, y);
        const QRgb rightInner = painted.pixel(w - 2, y);
        if (nearBorder(rightOuter) || nearBorder(rightInner)) {
            ++rightHits;
        } else {
            rightMisses.append(describeMiss(y, rightOuter, rightInner));
        }
    }
    QVERIFY(sampled > 5);
    QVERIFY2(leftHits == sampled, qPrintable(QStringLiteral("左边框只在 %1/%2 个采样点上存在，面板 %3x%4，缺失：%5")
                                                 .arg(leftHits)
                                                 .arg(sampled)
                                                 .arg(painted.width())
                                                 .arg(painted.height())
                                                 .arg(leftMisses.join(QStringLiteral("; ")))));
    QVERIFY2(rightHits == sampled, qPrintable(QStringLiteral("右边框只在 %1/%2 个采样点上存在，面板 %3x%4，缺失：%5")
                                                  .arg(rightHits)
                                                  .arg(sampled)
                                                  .arg(painted.width())
                                                  .arg(painted.height())
                                                  .arg(rightMisses.join(QStringLiteral("; ")))));
}

void MainWindowLayoutTest::exposesDesktopChatLayoutControls() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    QVERIFY(window.findChild<QWidget*>(QStringLiteral("navRail")) != nullptr);
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("conversationPane")) != nullptr);
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("chatContentPane")) != nullptr);
    QVERIFY(window.findChild<QTextEdit*>(QStringLiteral("messageEditor")) != nullptr);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("sendButton")) != nullptr);
}

void MainWindowLayoutTest::mainWindowUsesRoomierIconFreeTitleArea() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
#ifdef Q_OS_MACOS
    app.addContact("design", QStringLiteral("产品设计"));
    app.addContact("weekly", QStringLiteral("周报汇总"));
    app.selectPeer("design");
#endif
    MainWindow window(app);

    auto* inset = window.findChild<QWidget*>(QStringLiteral("windowTopInset"));
#ifdef Q_OS_WIN
    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    QVERIFY(inset != nullptr);
    QVERIFY(navRail != nullptr);
    QVERIFY(inset->minimumHeight() >= UiZoom::s(32));
    QCOMPARE(inset->maximumHeight(), inset->minimumHeight());
    QCOMPARE(inset->palette().color(QPalette::Window), QColor(QStringLiteral("#f3f3f3")));
    QCOMPARE(navRail->palette().color(QPalette::Window), inset->palette().color(QPalette::Window));

    QEvent activateEvent(QEvent::WindowActivate);
    QApplication::sendEvent(&window, &activateEvent);
    QCOMPARE(inset->palette().color(QPalette::Window), QColor(QStringLiteral("#f5f5f5")));
    QCOMPARE(navRail->palette().color(QPalette::Window), inset->palette().color(QPalette::Window));

    QEvent deactivateEvent(QEvent::WindowDeactivate);
    QApplication::sendEvent(&window, &deactivateEvent);
    QCOMPARE(inset->palette().color(QPalette::Window), QColor(QStringLiteral("#f3f3f3")));
    QCOMPARE(navRail->palette().color(QPalette::Window), inset->palette().color(QPalette::Window));

    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const HWND handle = reinterpret_cast<HWND>(window.winId());
    QVERIFY(window.windowFlags().testFlag(Qt::FramelessWindowHint));
    QVERIFY(!(GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_DLGMODALFRAME));
    const LONG_PTR nativeStyle = GetWindowLongPtrW(handle, GWL_STYLE);
    QVERIFY(nativeStyle & WS_THICKFRAME);
    QVERIFY(nativeStyle & WS_SYSMENU);
    QVERIFY(nativeStyle & WS_MINIMIZEBOX);
    QVERIFY(nativeStyle & WS_MAXIMIZEBOX);
#elif defined(Q_OS_MACOS)
    // Cocoa supplies a native title bar in a regular window. Only replace its
    // space when the system hides it in full screen, above all page content.
    auto* content = window.findChild<QWidget*>("rootContent");
    auto* contacts = window.findChild<QPushButton*>("contactsNavButton");
    auto* messages = window.findChild<QPushButton*>("messagesNavButton");
    auto* header = window.findChild<QWidget*>("chatHeader");
    auto* rail = window.findChild<QWidget*>("navRail");
    QVERIFY(content && contacts && messages && header && rail);
    QVERIFY(!window.windowFlags().testFlag(Qt::FramelessWindowHint));
    const auto top = [&window](QWidget* widget) { return widget->mapTo(&window, QPoint()).y(); };
    const auto capture = qEnvironmentVariable("MAICHAT_CAPTURE_MAC_TOP");
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    contacts->click();
    QTRY_COMPARE(top(content), 0);
    window.showFullScreen();
    QTRY_VERIFY(window.isFullScreen());
    // The offscreen screen can be smaller than the window's minimum width.
    if (QGuiApplication::platformName() == "cocoa")
        QTRY_COMPARE(window.width(), window.screen()->geometry().width());
    const auto image = window.grab().toImage();
    if (!capture.isEmpty()) QVERIFY(image.save(capture + "/contacts-full.png"));
    const auto height = UiZoom::s(36);
    QCOMPARE(top(content), height);
    QVERIFY(inset && inset->isVisible());
    QCOMPARE(inset->geometry(), QRect(0, 0, window.width(), height));
    QCOMPARE(top(rail), height);
    const auto gray = rail->palette().color(QPalette::Window);
    QVERIFY(gray.red() == gray.green() && gray.green() == gray.blue() && gray.lightness() < 250);
    for (const int x : {1, image.width() / 2, image.width() - 2})
        QCOMPARE(image.pixelColor(x, qRound(height * image.devicePixelRatio() / 2)), gray);

    messages->click();
    QTRY_VERIFY(header->isVisible());
    QCOMPARE(top(header), height);
    QCOMPARE(header->height(), UiZoom::s(44));
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture + "/messages-full.png"));
    window.showNormal();
    QTRY_VERIFY(!window.isFullScreen());
    QTRY_COMPARE(top(content), 0);
    QVERIFY(!inset->isVisible());
    QCOMPARE(top(header), 0);
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture + "/messages-normal.png"));
#else
    QVERIFY(inset == nullptr);
#endif
}

void MainWindowLayoutTest::windowsCaptionStaysInTitleBarAbovePageActions() {
#ifdef Q_OS_WIN
    ScopedMessageHeaderFont font;
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-caption-layout"), std::move(client));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* controls = window.findChild<QWidget*>(QStringLiteral("windowCaptionControls"));
    auto* minimize = window.findChild<QPushButton*>(QStringLiteral("windowMinimizeButton"));
    auto* maximize = window.findChild<QPushButton*>(QStringLiteral("windowMaximizeButton"));
    auto* close = window.findChild<QPushButton*>(QStringLiteral("windowCloseButton"));
    QVERIFY(controls && minimize && maximize && close);
    QVERIFY(minimize->isVisible() && maximize->isVisible() && close->isVisible());
    QCOMPARE(minimize->accessibleName(), QStringLiteral("最小化"));
    QCOMPARE(maximize->accessibleName(), QStringLiteral("最大化"));
    QCOMPARE(close->accessibleName(), QStringLiteral("关闭"));
    const auto mapped = [&window](QWidget* widget) { return QRect(widget->mapTo(&window, QPoint()), widget->size()); };
    auto* titleBar = window.findChild<QWidget*>(QStringLiteral("windowTopInset"));
    QVERIFY(titleBar);
    QTRY_VERIFY(mapped(titleBar).contains(mapped(controls)));
    QVERIFY(titleBar->isAncestorOf(controls));
    QVERIFY(mapped(controls).top() > mapped(titleBar).top());
    const QRect originalCaption = mapped(controls);
    auto* chatHeader = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
    auto* chatRemote = window.findChild<QPushButton*>(QStringLiteral("remoteDesktopButton"));
    QVERIFY(chatHeader && chatRemote);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("moreButton")) == nullptr);
    QTRY_VERIFY(mapped(chatHeader).top() > mapped(controls).bottom());
    QVERIFY(mapped(chatRemote).top() > mapped(titleBar).bottom());

    window.findChild<QPushButton*>(QStringLiteral("agentNavButton"))->click();
    auto* title = window.findChild<QWidget*>(QStringLiteral("agentContextSummary"));
    auto* more = window.findChild<QPushButton*>(QStringLiteral("conversationSourceMore"));
    QVERIFY(title && more);
    QTRY_VERIFY(title->isVisible());
    QTRY_COMPARE(mapped(controls), originalCaption);
    QVERIFY(mapped(more).top() > mapped(titleBar).bottom());
    // Narrowing the content must keep two independent rows instead of moving
    // caption controls into whichever page header happens to be active.
    window.resize(window.minimumWidth(), window.height());
    QTRY_VERIFY(mapped(more).top() > mapped(titleBar).bottom());
    QVERIFY(mapped(controls).right() < window.width());
    QVERIFY(mapped(titleBar).contains(mapped(controls)));
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_MAIN_CAPTION");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(capture)));

    window.findChild<QPushButton*>(QStringLiteral("cloudNavButton"))->click();
    auto* hint = window.findChild<QLabel*>(QStringLiteral("cloudDriveUploadHint"));
    QVERIFY(hint);
    QTRY_VERIFY(hint->isVisible());
    QTRY_VERIFY(mapped(hint).top() > mapped(titleBar).bottom());
    window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"))->click();
    auto* directory = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
    QVERIFY(directory);
    QTRY_VERIFY(directory->isVisible());
    QTRY_VERIFY(mapped(controls).bottom() < mapped(directory).top());
    window.showFullScreen();
    QTRY_VERIFY(!titleBar->isVisible() && !controls->isVisible());
    window.showNormal();
    QTRY_VERIFY(titleBar->isVisible() && controls->isVisible());
    QVERIFY(mapped(titleBar).contains(mapped(controls)));
#else
    QSKIP("Windows custom caption; other platforms retain their native title bar.");
#endif
}

void MainWindowLayoutTest::windowsCaptionStaysVisibleWhileSettingsScrolls() {
#ifdef Q_OS_WIN
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-caption-settings-scroll"), std::move(client));
    MainWindow window(app);
    window.resize(window.minimumSize());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* settings = window.findChild<QPushButton*>(QStringLiteral("preferencesNavButton"));
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("settingsScroll"));
    auto* controls = window.findChild<QWidget*>(QStringLiteral("windowCaptionControls"));
    QVERIFY(settings && scroll && controls);
    settings->click();
    QTRY_VERIFY(scroll->isVisible());
    QTRY_VERIFY(scroll->verticalScrollBar()->maximum() > 0);
    QCoreApplication::processEvents();
    const auto captionRect = [&] { return QRect(controls->mapTo(&window, QPoint()), controls->size()); };
    const int captionCenter = captionRect().center().y();
    // The settings body really moves through its QScrollArea. A later native
    // resize must not reposition window actions using that scrolled title.
    scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
    QTRY_VERIFY(scroll->verticalScrollBar()->value() > 0);
    window.resize(window.width() + UiZoom::s(80), window.height() + UiZoom::s(40));
    QCoreApplication::processEvents();
    QTRY_COMPARE(captionRect().center().y(), captionCenter);
    QVERIFY(window.rect().contains(captionRect()));
    QVERIFY(captionRect().bottom() < scroll->mapTo(&window, QPoint()).y());
    for (const char* name : {"windowMinimizeButton", "windowMaximizeButton", "windowCloseButton"}) {
        auto* button = window.findChild<QPushButton*>(QString::fromLatin1(name));
        QVERIFY(button && button->isVisible() && button->isEnabled());
        QVERIFY(window.rect().contains(QRect(button->mapTo(&window, QPoint()), button->size())));
    }
#else
    QSKIP("Windows custom caption; other platforms retain their native title bar.");
#endif
}

void MainWindowLayoutTest::windowsCaptionPreservesNativeWindowActions() {
#ifdef Q_OS_WIN
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-caption-actions"), std::move(client));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* minimize = window.findChild<QPushButton*>(QStringLiteral("windowMinimizeButton"));
    auto* maximize = window.findChild<QPushButton*>(QStringLiteral("windowMaximizeButton"));
    auto* close = window.findChild<QPushButton*>(QStringLiteral("windowCloseButton"));
    auto* header = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
    auto* titleBar = window.findChild<QWidget*>(QStringLiteral("windowTopInset"));
    QVERIFY(minimize && maximize && close && header && titleBar);
    const HWND handle = reinterpret_cast<HWND>(window.winId());
    const auto nativePoint = [&window, handle](QPoint local) {
        const qreal ratio = window.devicePixelRatioF();
        POINT point{qRound(local.x() * ratio), qRound(local.y() * ratio)};
        ClientToScreen(handle, &point);
        return MAKELPARAM(point.x, point.y);
    };
    const auto maximizePoint = [&] { return nativePoint(maximize->mapTo(&window, maximize->rect().center())); };
    QCOMPARE(SendMessageW(handle, WM_NCHITTEST, 0, maximizePoint()), LRESULT(HTMAXBUTTON));
    QCOMPARE(SendMessageW(handle, WM_NCHITTEST, 0, nativePoint(QPoint(1, 1))), LRESULT(HTTOPLEFT));
    QCOMPARE(SendMessageW(handle, WM_NCHITTEST, 0,
                          nativePoint(titleBar->mapTo(&window, QPoint(12, titleBar->height() / 2)))),
             LRESULT(HTCAPTION));
    QCOMPARE(
        SendMessageW(handle, WM_NCHITTEST, 0, nativePoint(header->mapTo(&window, QPoint(12, header->height() / 2)))),
        LRESULT(HTCLIENT));

    // Snap hover uses HTMAXBUTTON, so actual mouse clicks arrive as non-client messages.
    SendMessageW(handle, WM_NCLBUTTONDOWN, HTMAXBUTTON, maximizePoint());
    SendMessageW(handle, WM_NCLBUTTONUP, HTMAXBUTTON, maximizePoint());
    QTRY_VERIFY(window.isMaximized());
    QTRY_COMPARE(maximize->accessibleName(), QStringLiteral("还原"));
    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    QVERIFY(GetMonitorInfoW(MonitorFromWindow(handle, MONITOR_DEFAULTTONEAREST), &monitorInfo));
    RECT bounds{};
    QVERIFY(GetWindowRect(handle, &bounds));
    QVERIFY(bounds.left >= monitorInfo.rcWork.left && bounds.top >= monitorInfo.rcWork.top);
    QVERIFY(bounds.right <= monitorInfo.rcWork.right && bounds.bottom <= monitorInfo.rcWork.bottom);
    SendMessageW(handle, WM_NCLBUTTONDOWN, HTMAXBUTTON, maximizePoint());
    SendMessageW(handle, WM_NCLBUTTONUP, HTMAXBUTTON, maximizePoint());
    QTRY_VERIFY(!window.isMaximized());
    SendMessageW(handle, WM_NCLBUTTONDOWN, HTMAXBUTTON, maximizePoint());
    SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(20, 100));
    QVERIFY(!window.isMaximized());
    QVERIFY(!maximize->property("captionPressed").toBool());
    SendMessageW(handle, WM_NCLBUTTONDBLCLK, HTCAPTION,
                 nativePoint(titleBar->mapTo(&window, QPoint(12, titleBar->height() / 2))));
    QTRY_VERIFY(window.isMaximized());
    window.showNormal();
    QTRY_VERIFY(!window.isMaximized());
    QTest::mouseClick(maximize, Qt::LeftButton);
    QTRY_VERIFY(window.isMaximized());
    QTest::mouseClick(maximize, Qt::LeftButton);
    QTRY_VERIFY(!window.isMaximized());
    QTest::mouseClick(minimize, Qt::LeftButton);
    QTRY_VERIFY(window.isMinimized());
    window.showNormal();
    QTRY_VERIFY(!window.isMinimized());
    QTest::mouseClick(close, Qt::LeftButton);
    QTRY_VERIFY(!window.isVisible());
#else
    QSKIP("Windows custom caption; other platforms retain their native title bar.");
#endif
}

void MainWindowLayoutTest::friendSessionEntryIsDisabled() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* im = client.get();
    RemoteIMApplication app("viewer", std::move(client));
    bool friends = false;
    RemoteIMApplication::AccountFriendOperations operations;
    operations.list = [&](auto done) {
        QList<RemoteIMApplication::AccountFriend> rows;
        if (friends) rows.push_back({"friend-account", QStringLiteral("测试好友"), "peer"});
        done(rows, {});
    };
    operations.remove = [&](const QString&, RemoteIMCompletion done) {
        friends = false;
        done(true, {});
    };
    app.setAccountFriendOperations(std::move(operations));
    app.connectToService(123, "owned-test");
    QTRY_VERIFY(app.connectionReady());
    app.refreshFriendList();
    QTRY_VERIFY(app.acceptedFriendsReady());
    int requests = 0;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject&, DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/friend-session") ++requests;
            done({{"login_session_id","viewer-login"},{"friend_wss",true}}, {});
        }, [] { return nullptr; }, nullptr, "test-device","Viewer");
    MainWindow window(app);
    window.setSessionSyncCoordinator(&sync);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    sync.start();
    sync.connectionReady();
    friends = true;
    app.refreshFriendList();
    QTRY_VERIFY(app.isAcceptedFriend("peer"));
    im->emitIncomingText("peer", QStringLiteral("普通私聊"));
    app.selectPeer("peer");
    auto* title = window.findChild<QLabel*>("chatTitle");
    QVERIFY(title && title->isVisible() && title->toolTip().isEmpty());
    QTest::mouseClick(title, Qt::LeftButton);
    QTest::keyClick(title, Qt::Key_Return);
    QVERIFY(!window.findChild<QDialog*>("friendSessions"));
    QCOMPARE(requests,0);
    QVERIFY(im->lastText().isEmpty());
    window.setSessionSyncCoordinator(nullptr);
}

void MainWindowLayoutTest::chatTitleCentersInPaneWithRemoteActions() {
    const auto previous = UiZoom::factor();
    const auto restore = qScopeGuard([previous] { UiZoom::setFactor(previous); });
    const auto capture = qEnvironmentVariable("MAICHAT_CHAT_TITLE_CAPTURE");
    for (const int zoom : {100, 150}) {
        UiZoom::setFactor(zoom / 100.0);
        RemoteIMApplication app("title-fixture", std::make_unique<FakeRemoteIMClient>());
        const QString name = QStringLiteral("测试-桌面助手");
        const QString longName = QStringLiteral("开发讨论组-").repeated(16);
        app.addContact("short-peer", name);
        app.addContact("long-peer", longName);
        app.chatState().receiveText("short-peer", QStringLiteral("消息已收到。"));
        app.chatState().receiveText("long-peer", QStringLiteral("测试长昵称。"));
        app.selectPeer("short-peer");
        MainWindow window(app);
        window.resize(UiZoom::s(1120), UiZoom::s(720));
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* header = window.findChild<QWidget*>("chatHeader");
        auto* title = window.findChild<QLabel*>("chatTitle");
        auto* remote = window.findChild<QPushButton*>("remoteDesktopButton");
        auto* back = window.findChild<QPushButton*>("remoteViewerReturnButton");
        QVERIFY(header && title && remote && back && remote->isVisible());
        QTRY_COMPARE(title->text(), name);
        const auto centered = [&] {
            const int x = title->mapTo(header, title->rect().center()).x();
            return qAbs(x - header->rect().center().x()) <= 1;
        };
        if (!capture.isEmpty()) QVERIFY(window.grab().save(capture + QString::number(zoom) + ".png"));
        QVERIFY(title->alignment().testFlag(Qt::AlignHCenter));
        QVERIFY(centered());
        QCOMPARE(title->font().pixelSize(), UiZoom::textPixels(UiZoom::TextRole::Body));
        window.resize(window.minimumSize());
        app.selectPeer("long-peer");
        QTRY_COMPARE(title->text(), longName);
        back->show();
        QCoreApplication::processEvents();
        QTRY_VERIFY(centered());
        QVERIFY(title->fontMetrics().horizontalAdvance(longName) > title->width());
        for (auto* button : {remote, back}) {
            QVERIFY(button->isVisible());
            QVERIFY(title->mapTo(header, title->rect().topRight()).x() < button->mapTo(header, QPoint()).x());
            QCOMPARE(header->childAt(button->mapTo(header, button->rect().center())), button);
        }
        if (!capture.isEmpty()) QVERIFY(header->grab().save(capture + QString::number(zoom) + "-long.png"));
        back->hide();
        app.selectPeer("short-peer");
        QTRY_COMPARE(title->text(), name);
        QTRY_VERIFY(centered());
    }
}

void MainWindowLayoutTest::conversationSidebarUsesLighterBackground() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("owned-toolbar-a"), QStringLiteral("Owned Alpha"));
    app.addContact(QStringLiteral("owned-toolbar-b"), QStringLiteral("Owned Beta"));
    app.chatState().receiveText(QStringLiteral("owned-toolbar-a"), QStringLiteral("Owned preview A"));
    app.chatState().receiveText(QStringLiteral("owned-toolbar-b"), QStringLiteral("Owned preview B"));
    app.selectPeer(QStringLiteral("owned-toolbar-a"));
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    auto* conversationPane = window.findChild<QWidget*>(QStringLiteral("conversationPane"));
    auto* contactsDirectoryPane = window.findChild<QWidget*>(QStringLiteral("contactsDirectoryPane"));
    auto* toolbar = window.findChild<QWidget*>(QStringLiteral("conversationToolbar"));
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(navRail != nullptr);
    QVERIFY(conversationPane != nullptr);
    QVERIFY(contactsDirectoryPane != nullptr);
    QVERIFY(toolbar && list);

    const QColor navBackground = navRail->palette().color(QPalette::Window);
    const QColor sidebarBackground = conversationPane->palette().color(QPalette::Window);
    QCOMPARE(sidebarBackground, QColor(QStringLiteral("#fafafa")));
    QCOMPARE(contactsDirectoryPane->palette().color(QPalette::Window), sidebarBackground);
    const QPixmap toolbarImage = toolbar->grab();
    const QPixmap listImage = list->viewport()->grab();
    const QColor toolbarColor = toolbarImage.toImage().pixelColor(3, 3);
    const QColor listColor = listImage.toImage().pixelColor(3, listImage.height() - 4);
    QCOMPARE(toolbarColor, QColor(QStringLiteral("#f5f5f5")));
    QCOMPARE(listColor, QColor(Qt::white));
    // 工具栏与下方白色、选中行保持接近的浅灰层次。
    QVERIFY(listColor.lightness() - toolbarColor.lightness() <= 10);
    QVERIFY(list->currentItem());
    const QRect selectedRow = list->visualItemRect(list->currentItem());
    const qreal listDpr = listImage.devicePixelRatioF();
    const QColor selectedColor = listImage.toImage().pixelColor(qRound(4 * listDpr),
        qRound(selectedRow.center().y() * listDpr));
    QVERIFY(qAbs(selectedColor.lightness() - toolbarColor.lightness()) <= 10);
    QVERIFY(listColor.lightness() > navBackground.lightness());
    auto* rightHeader = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
    QVERIFY(rightHeader);
    QCOMPARE(list->mapTo(&window, QPoint()).y(),
             rightHeader->mapTo(&window, QPoint(0, rightHeader->height())).y());
    const QString capture = qEnvironmentVariable("MAICHAT_CAPTURE_TOOLBAR");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture));
}

void MainWindowLayoutTest::windowsWindowBoundaryDoesNotConsumeLayoutOrInput() {
#ifdef Q_OS_WIN
    RemoteIMApplication app("owned-window-boundary", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* outline = window.findChild<QWidget*>(QStringLiteral("windowBoundaryOutline"));
    QVERIFY2(outline, "The frameless main window has no visible perimeter boundary");
    QVERIFY(outline->isVisible());
    QVERIFY(outline->testAttribute(Qt::WA_TransparentForMouseEvents));
    QCOMPARE(outline->focusPolicy(), Qt::NoFocus);
    QCOMPARE(outline->geometry(), window.rect());
    QCOMPARE(window.centralWidget()->geometry(), window.rect());
    QCOMPARE(window.centralWidget()->layout()->contentsMargins(), QMargins());
    QVERIFY(!window.graphicsEffect());

    QEvent activate(QEvent::WindowActivate);
    QApplication::sendEvent(&window, &activate);
    const QImage active = window.grab().toImage().convertToFormat(QImage::Format_RGB32);
    const auto edge = [](const QImage& image) { return image.pixelColor(image.width() / 2, 0); };
    QVERIFY2(edge(active).lightness() < 200, "The title edge still blends into the light desktop");
    QVERIFY(active.pixelColor(0, active.height() / 2).lightness() < 200);
    QVERIFY(active.pixelColor(active.width() - 1, active.height() / 2).lightness() < 200);
    QVERIFY(active.pixelColor(active.width() / 2, active.height() - 1).lightness() < 200);
    QEvent deactivate(QEvent::WindowDeactivate);
    QApplication::sendEvent(&window, &deactivate);
    const QColor inactive = edge(window.grab().toImage());
    QVERIFY(inactive.lightness() > edge(active).lightness());
    QVERIFY(inactive.lightness() < 220);

    window.resize(window.width() - 40, window.height() - 20);
    QTRY_COMPARE(outline->geometry(), window.rect());
    QCOMPARE(window.centralWidget()->geometry(), window.rect());
    window.showMaximized();
    QTRY_VERIFY(window.isMaximized());
    QTRY_VERIFY(!outline->isVisible());
    QCOMPARE(window.centralWidget()->geometry(), window.rect());
    window.showFullScreen();
    QTRY_VERIFY(window.isFullScreen());
    QTRY_VERIFY(!outline->isVisible());
    window.showNormal();
    QTRY_VERIFY(!window.isFullScreen() && !window.isMaximized());
    QTRY_VERIFY(outline->isVisible());
    QTRY_COMPARE(outline->geometry(), window.rect());
#else
    QSKIP("Other platforms retain their native window frame and shadow.");
#endif
}

void MainWindowLayoutTest::windowsWindowShadowSeparatesTheOwnedBackdrop() {
#ifdef Q_OS_WIN
    if (QGuiApplication::platformName() != QStringLiteral("windows"))
        QSKIP("The native compositor capture requires the Windows platform plugin.");
    const auto module = LoadLibraryW(L"dwmapi.dll");
    QVERIFY(module);
    const auto releaseModule = qScopeGuard([module] { FreeLibrary(module); });
    const auto attribute = reinterpret_cast<decltype(&DwmGetWindowAttribute)>(
        GetProcAddress(module, "DwmGetWindowAttribute"));
    const auto flush = reinterpret_cast<decltype(&DwmFlush)>(GetProcAddress(module, "DwmFlush"));
    QVERIFY(attribute && flush);

    // Capture only an owned blank fixture and its own plain backdrop. Window
    // corners are checked before each grab so unrelated desktop data is never
    // substituted for the expected backdrop when another window is in front.
    QWidget backdrop(nullptr, Qt::Window | Qt::FramelessWindowHint);
    backdrop.setWindowTitle(QStringLiteral("MaiChat owned boundary backdrop"));
    backdrop.setStyleSheet(QStringLiteral("background: #eef2f6;"));
    QScreen* screen = QGuiApplication::primaryScreen();
    QVERIFY(screen);
    const QRect available = screen->availableGeometry();
    RemoteIMApplication app("owned-window-shadow", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.resize(window.minimumSize());
    const int padding = 32;
    const QSize outerSize = window.size() + QSize(padding * 2, padding * 2);
    QVERIFY(available.width() >= outerSize.width() && available.height() >= outerSize.height());
    const QRect captureRegion(available.center() - QPoint(outerSize.width() / 2, outerSize.height() / 2), outerSize);
    backdrop.setGeometry(captureRegion);
    backdrop.show();
    backdrop.raise();
    backdrop.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&backdrop));
    backdrop.repaint();
    QCoreApplication::processEvents();
    QTest::qWait(200);
    const HWND backdropHandle = reinterpret_cast<HWND>(backdrop.winId());
    const auto cornerIsOwned = [&](QPoint point) {
        const qreal ratio = screen->devicePixelRatio();
        const POINT nativePoint{qRound(point.x() * ratio), qRound(point.y() * ratio)};
        return WindowFromPoint(nativePoint) == backdropHandle;
    };
    QTRY_VERIFY(cornerIsOwned(captureRegion.topLeft() + QPoint(2, 2)));
    flush();
    const QImage before = screen->grabWindow(0, captureRegion.x(), captureRegion.y(),
                                             captureRegion.width(), captureRegion.height()).toImage();
    QVERIFY(!before.isNull());
    int unexpectedBackdropPixels = 0;
    for (int y = 0; y < before.height(); ++y)
        for (int x = 0; x < before.width(); ++x)
            if (before.pixelColor(x, y) != QColor(238, 242, 246)) ++unexpectedBackdropPixels;
    QVERIFY2(unexpectedBackdropPixels == 0,
             "The compositor has not presented the exclusively owned plain backdrop; no capture is saved");
    window.move(captureRegion.topLeft() + QPoint(padding, padding));
    window.show();
    window.raise();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_VERIFY(window.isActiveWindow());
    QTRY_VERIFY(cornerIsOwned(captureRegion.topLeft() + QPoint(2, 2)));
    QTRY_VERIFY(cornerIsOwned(captureRegion.bottomRight() - QPoint(2, 2)));
    // DWM completes its asynchronous activation/shadow transition before the
    // bounded capture; this does not alter the system's visual settings.
    QTest::qWait(200);
    flush();
    const QImage after = screen->grabWindow(0, captureRegion.x(), captureRegion.y(),
                                            captureRegion.width(), captureRegion.height()).toImage();
    QCOMPARE(after.size(), before.size());
    const QByteArray prefix = qgetenv("MAICHAT_CAPTURE_WINDOW_BOUNDARY");
    if (!prefix.isEmpty()) {
        QVERIFY(before.save(QString::fromUtf8(prefix) + QStringLiteral("-backdrop.png")));
        QVERIFY(after.save(QString::fromUtf8(prefix) + QStringLiteral("-window.png")));
    }
    BOOL rendered = FALSE;
    QCOMPARE(attribute(reinterpret_cast<HWND>(window.winId()), DWMWA_NCRENDERING_ENABLED,
                       &rendered, sizeof(rendered)), HRESULT(S_OK));
    QVERIFY2(rendered, "DWM non-client rendering is disabled for this frameless window");
    const qreal ratio = qreal(after.width()) / captureRegion.width();
    int darker = 0;
    // Only pixels outside the application's HWND count as shadow. A painted
    // client border or a shrunken content rectangle cannot satisfy this check.
    for (int y = qRound((padding + window.height() + 2) * ratio);
         y < qRound((padding + window.height() + 16) * ratio); ++y)
        for (int x = qRound((padding + 40) * ratio);
             x < qRound((padding + window.width() - 40) * ratio); ++x) {
            if (qGray(after.pixel(x, y)) + 2 < qGray(before.pixel(x, y))) ++darker;
        }
    qInfo() << "owned-window-shadow" << "outside darker pixels" << darker << "dpr" << ratio;
    QVERIFY2(darker > qRound(window.width() * ratio), "No soft shadow separates the owned window from its backdrop");
#else
    QSKIP("Other platforms retain their native window frame and shadow.");
#endif
}

void MainWindowLayoutTest::composerUsesEmbeddedIconSendAction() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.show();

    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(sendButton != nullptr);
    QTRY_VERIFY(editor->width() > sendButton->width());

    QCOMPARE(sendButton->parentWidget(), editor);
    QCOMPARE(sendButton->text(), QString());
    QVERIFY(!sendButton->icon().isNull());
    QCOMPARE(sendButton->toolTip(), QStringLiteral("发送消息"));
    QVERIFY(editor->rect().contains(sendButton->geometry().topLeft()));
    QVERIFY(editor->rect().contains(sendButton->geometry().bottomRight()));

    const int rightInset = editor->width() - sendButton->geometry().right() - 1;
    const int bottomInset = editor->height() - sendButton->geometry().bottom() - 1;
    QVERIFY(rightInset > 0);
    QVERIFY(bottomInset > 0);
    QVERIFY(rightInset <= sendButton->width() / 2);
    QVERIFY(bottomInset <= sendButton->height() / 2);

    const QList<QPushButton*> buttons = window.findChildren<QPushButton*>();
    for (const QPushButton* button : buttons) {
        QVERIFY(button->toolTip() != QStringLiteral("语音消息"));
    }
}

// Session binding is the sole assistant entry; selecting it never invokes the
// retired independent suggestion model or submits the current IM draft.
void MainWindowLayoutTest::commandButtonStaysAvailableWithoutLegacyBinding() {
    ScopedNotificationSettings settings;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.addContact(QStringLiteral("other-user"), QStringLiteral("Other"));
    app.selectPeer(QStringLiteral("phone-user"));
    app.connectToService(123, QStringLiteral("owned-unused-signature"));
    QTRY_VERIFY(app.connectionReady());

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* binding = window.findChild<QPushButton*>(QStringLiteral("composerSessionBindingButton"));
    auto* command = window.findChild<QPushButton*>(QStringLiteral("composerCommandButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(!binding && command);
    for (const auto& retired : {"aiReplyButton", "aiReplyHint", "replySuggestionBar", "replySuggestionController",
                                "naturalReplySuggestion", "casualReplySuggestion", "professionalReplySuggestion"})
        QVERIFY(window.findChild<QObject*>(QString::fromLatin1(retired)) == nullptr);
    QCOMPARE(command->parentWidget(), editor);
    QVERIFY(command->isVisible());
    QVERIFY(editor->rect().contains(command->geometry()));
    // Verify the production editor at its real size without starting capture.
    auto* mic = editor->findChild<QPushButton*>("voiceInputButton");
    QVERIFY(mic && mic->isVisible());
    QVERIFY(editor->rect().contains(mic->geometry()));
    QVERIFY(mic->x() > command->geometry().right());
    if (const auto dir = qEnvironmentVariable("MAICHAT_VOICE_SHOT"); !dir.isEmpty())
        QVERIFY(editor->grab().save(dir + "/idle.png"));
    const QString draft = QStringLiteral("Owned draft stays in this conversation.");
    editor->setPlainText(draft);
    QCOMPARE(editor->toPlainText(), draft);
    QVERIFY(fake->lastText().isEmpty());
    app.selectPeer(QStringLiteral("other-user"));
    QCOMPARE(editor->toPlainText(), QString());
    app.selectPeer(QStringLiteral("phone-user"));
    QCOMPARE(editor->toPlainText(), draft);
}

void MainWindowLayoutTest::conversationPreviewUsesPlainMarkdown_data() {
    QTest::addColumn<QString>("source");
    QTest::addColumn<QString>("expected");
    QTest::addColumn<bool>("attachment");
    QTest::newRow("heading-inline") << QStringLiteral("## 标题\n\n**重点** 与 `code`")
                                    << QStringLiteral("标题 重点 与 code") << false;
    QTest::newRow("link-strike") << QStringLiteral("[文档](https://example.com) 与 ~~旧版~~")
                                 << QStringLiteral("文档 与 旧版") << false;
    QTest::newRow("code-literals") << QStringLiteral("```cpp\na*b*c\npath_with_under_score\n```")
                                   << QStringLiteral("a*b*c path_with_under_score") << false;
    QTest::newRow("callout") << QStringLiteral("> [!TIP]\n> 使用 **独立目录**") << QStringLiteral("建议：使用 独立目录")
                             << false;
    QTest::newRow("same-line-preview-callout")
        << QStringLiteral("> [!TIP] 正文") << QStringLiteral("建议：正文") << false;
    QTest::newRow("emphasized-preview-callout")
        << QStringLiteral("> **[!TIP]** 正文") << QStringLiteral("建议：正文") << false;
    QTest::newRow("linked-literal-callout")
        << QStringLiteral("> [[!TIP]](https://example.com)") << QStringLiteral("[!TIP]") << false;
    QTest::newRow("tasks") << QStringLiteral("- [x] 完成\n- [ ] 待办") << QStringLiteral("☑ 完成 ☐ 待办") << false;
    QTest::newRow("table") << QStringLiteral("| A | B |\n|---|---|\n|1|2|") << QStringLiteral("A B 1 2") << false;
    QTest::newRow("reference-link") << QStringLiteral("[文档][ref]\n\n[ref]: https://example.com")
                                    << QStringLiteral("文档") << false;
    QTest::newRow("image-alt") << QStringLiteral("![替代文字](https://example.com/a.png)") << QStringLiteral("替代文字")
                               << false;
    QTest::newRow("inline-code-literals")
        << QStringLiteral("`**literal**` 与 `a_b`") << QStringLiteral("**literal** 与 a_b") << false;
    QTest::newRow("callout-in-code") << QStringLiteral("```text\n> [!TIP]\n```") << QStringLiteral("> [!TIP]") << false;
    QTest::newRow("inline-callout-code") << QStringLiteral("> `[!TIP]`") << QStringLiteral("[!TIP]") << false;
    QTest::newRow("crlf") << QStringLiteral("## 标题\r\n\r\n下一段") << QStringLiteral("标题 下一段") << false;
    QTest::newRow("attachment") << QStringLiteral("[文件消息] **report**.md")
                                << QStringLiteral("[文件消息] **report**.md") << true;
    QTest::newRow("attachment-caption") << QStringLiteral("**附件** `abc123` [记录](https://example.com)")
                                         << QStringLiteral("附件 abc123 记录") << true;
    QTest::newRow("only-markup") << QStringLiteral("---") << QStringLiteral("新消息") << false;
    const QString emoji = QString::fromUtf8("👨‍👩‍👧‍👦");
    QTest::newRow("long-emoji") << emoji.repeated(170) << (emoji.repeated(160) + QStringLiteral("…")) << false;
    for (const QString& sequence : {emoji, QString::fromUtf8("👩🏽‍💻"), QString::fromUtf8("❤️"),
                                    QString::fromUtf8("1️⃣"), QString::fromUtf8("🇨🇳")}) {
        const QByteArray name = QByteArray("emoji-after-159-") + sequence.toUtf8().toHex();
        QTest::newRow(name.constData()) << (QString(159, QLatin1Char('a')) + sequence + sequence)
                                        << (QString(159, QLatin1Char('a')) + sequence + QStringLiteral("…")) << false;
    }
}

void MainWindowLayoutTest::conversationPreviewUsesPlainMarkdown() {
    QFETCH(QString, source);
    QFETCH(QString, expected);
    QFETCH(bool, attachment);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    RemoteIMMessage message;
    message.fromUserId = QStringLiteral("phone-user");
    message.toUserId = QStringLiteral("desktop-user");
    message.text = source;
    message.hasFile = attachment;
    app.chatState().appendMessageForRestore(message);
    MainWindow window(app);
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(list != nullptr);
    QCOMPARE(list->count(), 1);
    const QString actual = list->item(0)->data(Qt::UserRole + 2).toString();
    if (actual != expected) {
        QStringList tail;
        const auto codepoints = actual.toUcs4();
        for (int i = qMax(0, codepoints.size() - 12); i < codepoints.size(); ++i) {
            tail.append(QString::number(codepoints.at(i), 16));
        }
        qInfo().noquote() << "preview mismatch: actual UTF16=" << actual.size() << "expected UTF16=" << expected.size()
                          << "actual ZWJ=" << actual.count(QChar(0x200D))
                          << "expected ZWJ=" << expected.count(QChar(0x200D))
                          << "actual tail scalars=" << tail.join(QLatin1Char(','));
    }
    QCOMPARE(actual, expected);
    RemoteIMMessage stored;
    QVERIFY(app.chatState().latestMessageWith(QStringLiteral("phone-user"), &stored));
    QCOMPARE(stored.text, source);
    // 通过真实列表刷新走缓存路径，不只调用辅助函数。
    emit app.stateChanged();
    QCOMPARE(list->item(0)->data(Qt::UserRole + 2).toString(), expected);
}

void MainWindowLayoutTest::compactSplittersKeepDragTargets_data() {
    QTest::addColumn<QString>("name");
    QTest::addColumn<qreal>("zoom");
    for (const char* name : {"contentSplitter", "messageComposerSplitter", "agentContentSplitter"}) {
        for (const qreal zoom : {0.8, 1.0, 1.5, 2.0}) {
            const QByteArray row = QByteArray(name) + '-' + QByteArray::number(zoom);
            QTest::newRow(row.constData()) << QString::fromLatin1(name) << zoom;
        }
    }
}

void MainWindowLayoutTest::compactSplittersKeepDragTargets() {
    QFETCH(QString, name);
    QFETCH(qreal, zoom);
    struct RestoreZoom {
        qreal old;
        ~RestoreZoom() {
            UiZoom::setFactor(old);
        }
    } restore{UiZoom::factor()};
    UiZoom::setFactor(zoom);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    window.resize(1800, 1200);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    if (name == QStringLiteral("agentContentSplitter")) {
        auto* creation = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
        QVERIFY(creation);
        creation->click();
    }
    auto* splitter = window.findChild<QSplitter*>(name);
    QVERIFY(splitter != nullptr);
    QCOMPARE(splitter->count(), 2);
    const bool horizontal = splitter->orientation() == Qt::Horizontal;
    const QRect first = splitter->widget(0)->geometry();
    const QRect second = splitter->widget(1)->geometry();
    const int gap = horizontal ? second.left() - first.right() - 1 : second.top() - first.bottom() - 1;
    QVERIFY2(gap <= UiZoom::s(1), qPrintable(QStringLiteral("visible splitter gap=%1").arg(gap)));
    QVERIFY(gap > 0);
    auto* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);
    if (name == QStringLiteral("agentContentSplitter")) {
        auto* leftDivider = window.findChild<QWidget*>(QStringLiteral("agentSessionHeaderDivider"));
        auto* localHeader = window.findChild<QWidget*>(QStringLiteral("conversationSourceHeader"));
        auto* entries = window.findChild<QListWidget*>(QStringLiteral("agentSessionEntries"));
        auto* remoteHeader = window.findChild<QWidget*>(QStringLiteral("remoteAgentHeader"));
        auto* remoteDivider = window.findChild<QWidget*>(QStringLiteral("remoteAgentHeaderDivider"));
        QVERIFY(leftDivider && localHeader && entries && remoteHeader && remoteDivider);
        const int boundary = localHeader->mapTo(&window, QPoint(0, localHeader->height())).y();
        QCOMPARE(entries->mapTo(&window, QPoint()).y(), boundary);
        QCOMPARE(leftDivider->mapTo(&window, QPoint(0, leftDivider->height())).y(), boundary);
        QCOMPARE(leftDivider->height(), remoteDivider->height());
        QCOMPARE(remoteHeader->height() + remoteDivider->height(), localHeader->height());
    }
    if (name == QStringLiteral("contentSplitter")) {
        const QPixmap capture = window.grab();
        const QPoint sample = handle->mapTo(&window, handle->contentsRect().center());
        const qreal dpr = capture.devicePixelRatioF();
        QCOMPARE(capture.toImage().pixelColor(qRound(sample.x() * dpr), qRound(sample.y() * dpr)),
                 UiPalette::resolveColor(QColor(QStringLiteral("#dedede"))));
        auto* headerDivider = window.findChild<QFrame*>(QStringLiteral("conversationHeaderDivider"));
        QVERIFY(headerDivider);
        QCOMPARE(headerDivider->height(), 1);
        auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
        auto* chatHeader = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
        QVERIFY(list && chatHeader);
        QCOMPARE(list->mapTo(&window, QPoint()).y(),
                 chatHeader->mapTo(&window, QPoint(0, chatHeader->height())).y());
        const QPoint headerSample = headerDivider->mapTo(&window, headerDivider->rect().center());
        QCOMPARE(capture.toImage().pixelColor(qRound(headerSample.x() * dpr), qRound(headerSample.y() * dpr)),
                 UiPalette::resolveColor(QColor(QStringLiteral("#dedede"))));
        const QString evidence = qEnvironmentVariable("MAICHAT_CAPTURE_SIDEBAR");
        if (!evidence.isEmpty() && qFuzzyCompare(zoom, 1.0)) QVERIFY(capture.save(evidence));
    }
    // Qt 会把 1px 分隔条的鼠标区域扩展到相邻控件；
    // 可见细线不能因此变成只有一像素宽的拖动目标。
    const int grabSize = horizontal ? handle->width() : handle->height();
    QVERIFY(grabSize > gap);
    const int before = splitter->sizes().at(0);
    const QPoint start = handle->rect().center();
    const QPoint finish = start + (horizontal ? QPoint(40, 0) : QPoint(0, -40));
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent move(QEvent::MouseMove, QPointF(finish), QPointF(handle->mapToGlobal(finish)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &move);
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, finish);
    QVERIFY2(splitter->sizes().at(0) != before, "The thin splitter must remain draggable");
}

void MainWindowLayoutTest::exposesResizableSplitters() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    auto* contentSplitter = window.findChild<QSplitter*>(QStringLiteral("contentSplitter"));
    auto* messageComposerSplitter = window.findChild<QSplitter*>(QStringLiteral("messageComposerSplitter"));
    QVERIFY(contentSplitter != nullptr);
    QVERIFY(messageComposerSplitter != nullptr);
    QCOMPARE(contentSplitter->orientation(), Qt::Horizontal);
    QCOMPARE(messageComposerSplitter->orientation(), Qt::Vertical);
    QVERIFY(contentSplitter->childrenCollapsible() == false);
    QVERIFY(messageComposerSplitter->childrenCollapsible() == false);
}

void MainWindowLayoutTest::agentConversationListUsesResizableSplitter() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* agentButton = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
    QVERIFY(agentButton != nullptr);
    agentButton->click();

    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("agentContentSplitter"));
    QVERIFY(splitter != nullptr);
    QCOMPARE(splitter->orientation(), Qt::Horizontal);
    QCOMPARE(splitter->count(), 2);
    QVERIFY(!splitter->childrenCollapsible());
    QCOMPARE(splitter->handleWidth(), 1);

    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);
    const int before = splitter->sizes().at(0);
    const QPoint start = handle->rect().center();
    const QPoint finish = start + QPoint(60, 0);
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
    QMouseEvent move(QEvent::MouseMove, QPointF(finish), QPointF(handle->mapToGlobal(finish)), Qt::NoButton,
                     Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(handle, &move);
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, finish);
    QVERIFY(splitter->sizes().at(0) != before);
}

namespace {
class OwnedProtocolPageSource final : public MaiConversationSource {
public:
    EventHandler handler;
    MaiConversationScope scope;
    std::uint64_t sequence = 0;
    int closes = 0;
    MaiConversationCapabilities capabilities() const override {
        MaiConversationCapabilities value;
        value.send = true;
        return value;
    }
    void open(const MaiConversationScope& value, EventHandler receive) override {
        scope = value;
        handler = std::move(receive);
        sequence = 0;
        handler({scope, ++sequence, capabilities()});
    }
    MaiConversationSend sent;
    std::string request;
    void dispatch(MaiConversationCommand command) override {
        if (const auto* input = std::get_if<MaiConversationSend>(&command.body)) {
            sent = *input;
            request = command.requestId;
        }
    }
    void close() override {
        ++closes;
        handler = {};
    }
    void body(const std::string& value) {
        MaiConversationMessage message;
        message.id = "owned-original-message";
        message.parts.push_back({"owned-original-part", MaiConversationPartKind::Text, value});
        if (handler) handler({scope, ++sequence, std::move(message)});
    }
};
}  // namespace
void MainWindowLayoutTest::sourceQuoteFollowsDraft() {
    ConversationSourceView view;
    view.resize(850, 600);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    auto* editor = view.findChild<QTextEdit*>("conversationSourceComposer");
    auto* send = view.findChild<QPushButton*>("conversationSourceSend");
    auto* cancel = view.findChild<QPushButton*>("sourceCancelReplyButton");
    auto* label = view.findChild<QLabel*>("sourcePendingReplyLabel");
    QVERIFY(editor && send && cancel && label);
    for (const std::string backend : {"codex", "maiagent", "host-codex", "host-antigravity"}) {
        auto source = std::make_shared<OwnedProtocolPageSource>();
        view.setSource(source, {backend, "owner", "one"});
        source->body("first");
        source->body("new\n/status");
        editor->setPlainText("draft");
        const auto row = [&]() -> ConversationMessageView* {
            for (auto* widget : view.findChildren<QWidget*>())
                if (auto* item = dynamic_cast<ConversationMessageView*>(widget);
                    item && item->isVisible() && item->quoteText().startsWith("new")) return item;
            return nullptr;
        };
        QTRY_VERIFY(row());
        QVERIFY(CreatorMessageRowTestHelpers::reply(*row()));
        QTRY_VERIFY(label->isVisible() && label->text().contains("new /status"));
        cancel->click();
        QVERIFY(!label->isVisible());
        QCOMPARE(editor->toPlainText(), "draft");
        QVERIFY(CreatorMessageRowTestHelpers::reply(*row()));
        view.setSource(std::make_shared<OwnedProtocolPageSource>(), {backend, "owner", "two"});
        QVERIFY(editor->toPlainText().isEmpty() && !label->isVisible());
        view.setSource(source, {backend, "owner", "one"});
        QTRY_VERIFY(label->isVisible() && send->isEnabled());
        QCOMPARE(editor->toPlainText(), "draft");
        send->click();
        QTRY_VERIFY(!source->request.empty());
        QVERIFY(!label->isVisible());
        QVERIFY(source->sent.text == (backend == "maiagent" ? "draft" : "> new\n> /status\n\ndraft"));
        QVERIFY(source->sent.quotedMessageId == (backend == "maiagent" ? "owned-original-message" : ""));
        source->handler({source->scope, ++source->sequence, MaiConversationFailure{source->request, "failed", "failed"}});
        QTRY_COMPARE(editor->toPlainText(), "draft");
        QTRY_VERIFY(label->isVisible());
    }
}

void MainWindowLayoutTest::agentCaptureStopEntryLivesAboveBothConversationPanes() {
    RemoteIMApplication app("creation-public-capture", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    auto* panel = window.findChild<ConversationSourceView*>();
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("agentContentSplitter"));
    auto* bar = window.findChild<QWidget*>(QStringLiteral("agentScreenCaptureStatus"));
    QVERIFY(panel && splitter);
    auto* page = splitter->parentWidget();
    QVERIFY(page);
    QVERIFY2(bar, "Creation Center has no common screen capture stop entry");
    QVERIFY2(!panel->isAncestorOf(bar), "Process-wide screen capture controls must not live inside a conversation");
    QCOMPARE(bar->parentWidget(), page);
    QCOMPARE(splitter->parentWidget(), page);
    QCOMPARE(page->layout()->indexOf(bar), 0);
    QCOMPARE(page->layout()->indexOf(splitter), 1);
    QCOMPARE(window.findChildren<QWidget*>(QStringLiteral("agentScreenCaptureStatus")).size(), 1);
    auto* control = bar->findChild<DesktopScreenCaptureControl*>();
    QVERIFY(control);
    QCOMPARE(control->parent(), bar);
}

void MainWindowLayoutTest::agentCommonCaptureStopSurvivesSessionAndOwnerPageChanges() {
    struct CaptureProbe {
        std::mutex mutex;
        MaiScreenshotCaptureState state{true, true, 1, 1, 1, 1};
        std::atomic<int> stops{0};
    };
    auto probe = std::make_shared<CaptureProbe>();
    DesktopScreenCaptureControl control({
        [probe] {
            std::lock_guard<std::mutex> lock(probe->mutex);
            return probe->state;
        },
        [probe] {
            ++probe->stops;
            std::lock_guard<std::mutex> lock(probe->mutex);
            probe->state.workerRunning = false;
            probe->state.capturing = false;
            return MaiError{};
        }});
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    const QString owner = QStringLiteral("capture-common-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app, control);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* navigation = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("agentContentSplitter"));
    QPointer<QWidget> bar = window.findChild<QWidget*>(QStringLiteral("agentScreenCaptureStatus"));
    QVERIFY(navigation && splitter && bar);
    navigation->click();
    auto* stop = bar->findChild<QPushButton*>(QStringLiteral("agentStopScreenCapture"));
    auto* label = bar->findChild<QLabel*>(QStringLiteral("agentScreenCaptureLabel"));
    QVERIFY(stop && label);
    QTRY_VERIFY(bar->isVisible() && stop->isVisible() && stop->isEnabled());
    QCOMPARE(bar->parentWidget(), splitter->parentWidget());
    QCOMPARE(bar->width(), splitter->width());
    QVERIFY(bar->geometry().bottom() < splitter->geometry().top());
    QVERIFY(label->text().contains(QStringLiteral("本机")));
    QCOMPARE(control.parent(), nullptr);

    auto* list = window.findChild<AgentSessionList*>();
    auto* panel = window.findChild<ConversationSourceView*>();
    QVERIFY(list && panel);
    auto* stack = qobject_cast<QStackedWidget*>(panel->parentWidget());
    QVERIFY(stack);
    auto* editor = panel->findChild<QTextEdit*>(QStringLiteral("conversationSourceComposer"));
    QVERIFY(editor);
    const auto select = [&](const char* id) {
        panel->setSource(std::make_shared<OwnedProtocolPageSource>(), {"codex", owner.toStdString(), id});
        stack->setCurrentWidget(panel);
    };
    select("first");
    editor->setPlainText(QStringLiteral("first local draft remains private"));
    select("second");
    editor->setPlainText(QStringLiteral("second local draft remains private"));
    select("first");
    QCOMPARE(editor->toPlainText(), QStringLiteral("first local draft remains private"));
    QCOMPARE(window.findChild<QWidget*>(QStringLiteral("agentScreenCaptureStatus")), bar.data());
    QVERIFY(bar->isVisible());
    const QString capturePrefix = qEnvironmentVariable("MAICHAT_CAPTURE_CREATION_PUBLIC");
    if (!capturePrefix.isEmpty())
        QVERIFY(window.grab().save(capturePrefix + QStringLiteral("-local.png")));

    DesktopSessionSyncCoordinator coordinator(
        [](const QString&, const QByteArray&, const QJsonObject&,
           DesktopSessionSyncCoordinator::Completion completion) {
            QTimer::singleShot(0, [completion = std::move(completion)] { completion({}, {}); });
        }, []() -> AgentController* { return nullptr; });
    window.setSessionSyncCoordinator(&coordinator);
    const QJsonObject remote{{QStringLiteral("id"), QStringLiteral("owned-remote-fixture")},
                            {QStringLiteral("title"), QStringLiteral("Owned remote fixture")},
                            {QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                            {QStringLiteral("device_id"), QStringLiteral("owned-phone")},
                            {QStringLiteral("login_session_id"), QStringLiteral("owned-login")},
                            {QStringLiteral("online"), true}};
    coordinator.acceptCatalog(QJsonArray{remote});
    QVERIFY(QMetaObject::invokeMethod(list, "remoteSelected", Qt::DirectConnection, Q_ARG(QJsonObject, remote)));
    auto* panelStack = qobject_cast<QStackedWidget*>(panel->parentWidget());
    QVERIFY(panelStack);
    auto* remotePanel = dynamic_cast<RemoteAgentPanel*>(panelStack->currentWidget());
    QVERIFY(remotePanel && remotePanel->isVisible());
    QCOMPARE(remotePanel->session().value(QStringLiteral("id")).toString(), QStringLiteral("owned-remote-fixture"));
    QVERIFY(!remotePanel->isAncestorOf(bar));
    QVERIFY(bar->isVisible() && label->text().contains(QStringLiteral("本机")));
    QCOMPARE(window.findChild<QWidget*>(QStringLiteral("agentScreenCaptureStatus")), bar.data());
    if (!capturePrefix.isEmpty())
        QVERIFY(window.grab().save(capturePrefix + QStringLiteral("-remote.png")));
    QTest::mouseClick(stop, Qt::LeftButton);
    QTRY_COMPARE(probe->stops.load(), 1);
    QTRY_VERIFY(!control.isStopping() && !control.captureState().capturing && !control.captureState().workerRunning);
    select("first");
    QCOMPARE(editor->toPlainText(), QStringLiteral("first local draft remains private"));
    select("second");
    QCOMPARE(editor->toPlainText(), QStringLiteral("second local draft remains private"));
    {
        std::lock_guard<std::mutex> lock(probe->mutex);
        probe->state.workerRunning = probe->state.capturing = true;
        ++probe->state.sessionStarts;
    }
    control.refresh();
    QTRY_VERIFY(bar->isVisible() && stop->isEnabled());

    // Registrar refresh keeps the same native source and process-level stop control.
    QPointer<ConversationSourceView> oldPanel = panel;
    window.setMediaServiceAccessProvider({});
    QCOMPARE(window.findChild<ConversationSourceView*>(), oldPanel.data());
    QVERIFY(bar);
    QCOMPARE(window.findChild<QWidget*>(QStringLiteral("agentScreenCaptureStatus")), bar.data());
    QCOMPARE(window.findChildren<QWidget*>(QStringLiteral("agentScreenCaptureStatus")).size(), 1);
    QCOMPARE(control.parent(), nullptr);
    QCOMPARE(probe->stops.load(), 1);
    QVERIFY(control.captureState().capturing);
    QTRY_VERIFY(bar->isVisible());
    QTest::mouseClick(stop, Qt::LeftButton);
    QTRY_COMPARE(probe->stops.load(), 2);
    QTRY_VERIFY(!control.isStopping() && !control.captureState().capturing);
    window.setSessionSyncCoordinator(nullptr);
}

// Ordinary friend IM is deliberately measured independently from Agent page reuse.
// Only owned in-memory messages are used; no account database or external media.
void MainWindowLayoutTest::ordinaryImSwitchMeasuresItsOwnRenderingPath() {
    ScopedMessageHeaderFont productFonts;
    RemoteIMApplication app(QStringLiteral("owned-im-switch"), std::make_unique<FakeRemoteIMClient>());
    QStringList peers;
    for (int peer = 0; peer < 5; ++peer) {
        const QString id = QStringLiteral("owned-peer-%1").arg(peer);
        peers.append(id);
        app.addContact(id, id);
        for (int index = 0; index < 80; ++index) {
            RemoteIMMessage message;
            message.id = QStringLiteral("%1-%2").arg(id).arg(index);
            message.fromUserId = id;
            message.toUserId = app.chatState().ownerUserId();
            message.createdAtMillis = 1000 + index;
            message.text = QStringLiteral("## Owned message %1\n\n").arg(index)
                + QStringLiteral("Formatted **text** and `code` for an independent IM fixture.\n\n").repeated(8)
                + QStringLiteral("| Item | Result |\n| --- | --- |\n| Local data | Preserved |\n");
            app.chatState().appendMessageForRestore(message);
        }
    }
    MainWindow window(app);
    window.resize(1300, 850);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* list = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(list && scroll && editor);
    for (int round = 0; round < 2; ++round) {
        for (const QString& peer : peers) {
            QListWidgetItem* target = nullptr;
            for (int row = 0; row < list->count(); ++row)
                if (list->item(row)->data(Qt::UserRole).toString() == peer) target = list->item(row);
            QVERIFY(target);
            list->scrollToItem(target);
            QElapsedTimer timer;
            timer.start();
            QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                             list->visualItemRect(target).center(), 0);
            const qint64 clickUs = timer.nsecsElapsed() / 1000;
            QCOMPARE(app.chatState().selectedPeerId(), peer);
            QCoreApplication::processEvents();
            const QPixmap firstFrame = scroll->viewport()->grab();
            QVERIFY(!firstFrame.isNull());
            const qint64 paintUs = timer.nsecsElapsed() / 1000;
            QTRY_COMPARE_WITH_TIMEOUT(scroll->widget()->findChildren<QWidget*>(QStringLiteral("messageRowIncoming")).size(), 30, 5000);
            qInfo("ordinary_im_switch round=%d click_us=%lld paint_us=%lld complete_us=%lld",
                  round, clickUs, paintUs, timer.nsecsElapsed() / 1000);
            if (round == 1) QCOMPARE(editor->toPlainText(), QStringLiteral("draft-%1").arg(peer));
            editor->setPlainText(QStringLiteral("draft-%1").arg(peer));
        }
    }
    const QString output = qEnvironmentVariable("MAICHAT_SESSION_SWITCH_CAPTURE_DIR");
    if (!output.isEmpty()) {
        QVERIFY(QDir().mkpath(output));
        QVERIFY(window.grab().save(QDir(output).filePath(QStringLiteral("ordinary-im-switch.png"))));
    }
}

void MainWindowLayoutTest::accountKeysStayInMemoryAndRespectRevocation() {
    RemoteIMApplication app("credential-fixture", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    const auto provider = window.accountModelKeyProvider();
    const QString value = QUuid::createUuid().toString();
    window.setAccountModelKeys({{"deepseek", value}});
    QCOMPARE(provider("deepseek"), value);
    DesktopAuthClient::AccountModelKeysResult update;
    update.status = DesktopAuthClient::AccountModelKeysStatus::Transient;
    window.setAccountModelKeysResult(update);
    QCOMPARE(provider("deepseek"), value);
    update.status = DesktopAuthClient::AccountModelKeysStatus::Denied;
    window.setAccountModelKeysResult(update);
    QVERIFY(provider("deepseek").isEmpty());
    QSettings settings;
    for (const auto& key : settings.allKeys()) QVERIFY(settings.value(key).toString() != value);
}

void MainWindowLayoutTest::connectorToolbarRespondsOnlyOnIcons() {
    RemoteIMApplication app("toolbar-user", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("toolbar-fixture"); });
    window.resize(1160, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* tab = window.findChild<QPushButton*>("connectorNavButton");
    QVERIFY(tab);
    tab->click();
    auto* panel = dynamic_cast<HostCodexPage*>(window.findChild<QWidget*>("hostCodexPage"));
    QVERIFY(panel);
    // A remote catalog exposes the toolbar without logging in to either provider.
    panel->setRemoteDevices({QJsonObject{{"device_slot", "mac"}, {"device_id", "test-mac"}}});
    auto* toolbar = panel->findChild<QWidget*>("agentSessionToolbar");
    auto* home = panel->findChild<QPushButton*>("connectorHome");
    auto* rail = window.findChild<QWidget*>("navRail");
    QVERIFY(toolbar && home && rail);
    QTRY_VERIFY(toolbar->isVisible());
    const auto capture = qEnvironmentVariable("MAICHAT_MENU_CAPTURE");
    QTest::mouseMove(toolbar, toolbar->rect().center());
    const auto saveHeader = [&](const QString& suffix) {
        if (capture.isEmpty()) return;
        const auto pos = toolbar->mapTo(&window, QPoint());
        const QRect area(pos.x(), 0, toolbar->width(), pos.y() + toolbar->height());
        QVERIFY(window.grab(area).save(capture + suffix));
    };
    saveHeader("-bar.png");
    QVERIFY(!toolbar->childAt(toolbar->rect().center()));
    QVERIFY(toolbar->toolTip().isEmpty());
    QVERIFY(home->width() <= UiZoom::s(36));
    const auto barColor = [toolbar] {
        const auto image = toolbar->grab().toImage();
        return image.pixelColor(image.width() / 2, image.height() / 2);
    };
    QCOMPARE(barColor(), rail->palette().color(QPalette::Window));
#ifdef Q_OS_WIN
    for (auto type : {QEvent::WindowDeactivate, QEvent::WindowActivate}) {
        QEvent event(type);
        QApplication::sendEvent(&window, &event);
        QCOMPARE(barColor(), rail->palette().color(QPalette::Window));
    }
#endif
    QCOMPARE(toolbar->findChildren<QPushButton*>().size(), 4);
    int openings = 0;
    connect(home, &QPushButton::clicked, &window, [&] { ++openings; });
    QTest::mouseClick(toolbar, Qt::LeftButton);
    QCOMPARE(openings, 0);
    for (auto* button : toolbar->findChildren<QPushButton*>()) {
        const auto pos = button->rect().center();
        QEnterEvent enter(pos, button->mapTo(&window, pos), button->mapToGlobal(pos));
        QApplication::sendEvent(button, &enter);
        // QPushButton checks the hit region on mouse movement after entry.
        QMouseEvent move(QEvent::MouseMove, pos, button->mapToGlobal(pos),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(button, &move);
        if (button == home) saveHeader("-hover.png");
        QCOMPARE(barColor(), rail->palette().color(QPalette::Window));
        QTest::mousePress(button, Qt::LeftButton);
        if (button == home) saveHeader("-press.png");
        QCOMPARE(barColor(), rail->palette().color(QPalette::Window));
        QTest::mouseRelease(button, Qt::LeftButton);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(button, &leave);
    }
    QCOMPARE(openings, 4);
}

void MainWindowLayoutTest::connectorImageUsesImPreview() {
    const auto fixture = qEnvironmentVariable("MAICHAT_CONNECTOR_TEST_FIXTURE");
    if (fixture.isEmpty()) QSKIP("Requires an isolated connector fixture");
    QCOMPARE(QFileInfo(HostCodexTransport::locate()), QFileInfo(fixture));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    RemoteIMApplication app("connector-preview", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("preview-fixture"); });
    window.resize(1160, 880);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* tab = window.findChild<QPushButton*>("connectorNavButton");
    QVERIFY(tab);
    tab->click();
    auto* panel = window.findChild<QWidget*>("hostCodexPage");
    QVERIFY(panel);
    auto* start = panel->findChild<QPushButton*>("hostCodexConnect");
    auto* list = panel->findChild<QListWidget*>("agentSessionEntries");
    QVERIFY(start && list);
    start->click();
    QTRY_COMPARE(list->count(), 5);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(2)).center());
    QTRY_VERIFY(panel->findChild<ConversationSourceView*>());
    auto* view = panel->findChild<ConversationSourceView*>();
    auto* editor = view->findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view->findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    QTRY_VERIFY(editor->findChild<QPushButton*>("voiceInputButton") &&
                editor->findChild<QPushButton*>("voiceInputButton")->isVisible());
    if (const auto dir = qEnvironmentVariable("MAICHAT_AGY_SHOTS"); !dir.isEmpty())
        QVERIFY(editor->grab().save(dir + "/codex-voice.png"));
    QImage sample(960, 480, QImage::Format_RGB32);
    sample.fill(QColor("#1d768d"));
    QPainter painter(&sample);
    painter.fillRect(480, 0, 480, 480, QColor("#fbbd63"));
    painter.end();
    const auto imagePath = directory.filePath("test.png");
    QVERIFY(sample.save(imagePath));
    view->appendFiles({imagePath});
    QTRY_VERIFY(send->isEnabled());
    editor->setPlainText("image-echo-fixture");
    auto* draft = view->findChild<QLabel*>("draftImageThumbnail");
    QVERIFY(draft && draft->isVisible());
    QTest::mouseClick(draft, Qt::LeftButton);
    QPointer<ImagePreviewDialog> unsent = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
    QVERIFY(unsent && unsent->isVisible());
    QCOMPARE(unsent->sourceImage().size(), sample.size());
    QTest::keyClick(unsent, Qt::Key_Escape);
    QTRY_VERIFY(!unsent);
    QCOMPARE(editor->toPlainText(), "image-echo-fixture");
    send->click();
    // Before processing the connector reply only the composer pixels exist.
    // The preview must outlive the provisional row it animates from.
    auto* pending = view->findChild<QLabel*>("messageImageLabel");
    QVERIFY(pending && !pending->pixmap().isNull());
    QTest::mouseClick(pending, Qt::LeftButton);
    QPointer<ImagePreviewDialog> first = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
    QVERIFY(first && first->isVisible());
    QCOMPARE(first->sourceImage().size(), sample.size());
    QTRY_VERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText("Next draft");
    // Wait for the real connector echo to replace the temporary composer row.
    const auto ready = [view]() -> QLabel* {
        for (auto* label : view->findChildren<QLabel*>("messageImageLabel"))
            if (label->isVisible() && label->property("attachmentState") == "ready" && !label->pixmap().isNull())
                return label;
        return nullptr;
    };
    QTRY_VERIFY(ready());
    QVERIFY(first && first->isVisible());
    QTest::keyClick(first, Qt::Key_Escape);
    QTRY_VERIFY(!first);
    QPointer<QLabel> image = ready();
    QVERIFY(image);
    const auto shot = qEnvironmentVariable("MAICHAT_PHOTO_SHOT");
    if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + "-source.png"));
    const auto position = image->mapTo(&window, QPoint());
    QTest::mouseClick(image, Qt::LeftButton);
    QPointer<ImagePreviewDialog> dialog = window.findChild<ImagePreviewDialog*>("imagePreviewDialog");
    QVERIFY(dialog && dialog->isVisible());
    QCOMPARE(dialog->sourceImage().size(), sample.size());
    QTest::qWait(300);
    if (!shot.isEmpty()) QVERIFY(dialog->grab().save(shot + "-preview.png"));
    // A wheel step around an off-centre anchor moves the two-colour boundary.
    const auto frame = dialog->grab().toImage();
    const QPointF anchor(dialog->width() / 4., dialog->height() / 2.);
    QWheelEvent zoom(anchor, dialog->mapToGlobal(anchor.toPoint()), {}, QPoint(0, 120),
                     Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(dialog, &zoom);
    const QPoint probe(qRound(frame.width() * .52), frame.height() / 2);
    QCOMPARE(frame.pixelColor(probe), QColor("#fbbd63"));
    QCOMPARE(dialog->grab().toImage().pixelColor(probe), QColor("#1d768d"));
    if (!shot.isEmpty()) QVERIFY(dialog->grab().save(shot + "-zoom.png"));
    QTest::keyClick(dialog, Qt::Key_Escape);
    QTRY_VERIFY(!dialog);
    QVERIFY(image);
    QCOMPARE(image->mapTo(&window, QPoint()), position);
    QCOMPARE(editor->toPlainText(), QString("Next draft"));
}

// No network or credentials. Use a real child process to cover split frames,
// approval routing, cancellation and a separate replay on session/load.
static int acpFixture(const std::string& flag) {
    if (!flag.empty() && flag != "--dangerously-skip-permissions" && flag != "--sandbox") return 3;
    std::string line;
    QJsonValue prompt;
    QString model = "flash", effort = "low", mode = "default";
    QJsonObject server;
    // Use the actual session-scoped loopback endpoint, never a user's MCP config.
    const auto probe = [&](const QString& promptText) -> QString {
        const QUrl url(server["url"].toString());
        if (server["type"] != "http" || url.host() != "127.0.0.1" || url.port() < 1) return "Missing tool endpoint";
        httplib::Client client("127.0.0.1",url.port());
        client.set_read_timeout(6);
        httplib::Headers headers{{"Accept","application/json, text/event-stream"}};
        int serial = 0;
        const auto post = [&](QString method, QJsonObject params) {
            QJsonObject frame{{"jsonrpc","2.0"},{"method",method},{"id",++serial},{"params",params}};
            auto result = client.Post(url.path().toStdString(),headers,
                QJsonDocument(frame).toJson(QJsonDocument::Compact).toStdString(),"application/json");
            if (!result) return QJsonObject{};
            if (result->status == 401 || result->status == 403) return QJsonObject{{"denied",true}};
            return QJsonDocument::fromJson(QByteArray::fromStdString(result->body)).object()["result"].toObject();
        };
        if (!post("tools/list",{})["denied"].toBool()) return "Missing access check";
        for (const auto& h : server["headers"].toArray())
            headers.emplace(h.toObject()["name"].toString().toStdString(),h.toObject()["value"].toString().toStdString());
        if (!post("initialize",{{"protocolVersion","2025-06-18"}}).contains("capabilities")) return "No handshake";
        QSet<QString> names;
        for (const auto& tool : post("tools/list",{})["tools"].toArray()) names.insert(tool.toObject()["name"].toString());
        for (auto name : {"session_list","session_history","maichat_remote_session_send_input","maichat_send_text",
                          "maichat_session_task_create","maichat_list_contacts"})
            if (!names.contains(name)) return "Missing " + QString(name);
        if (names.contains("maichat_change_password")) return "Unexpected tool";
        if (!post("tools/call",{{"name","session_list"},{"arguments",QJsonObject{{"account","other"}}}})["isError"].toBool())
            return "Invalid arguments accepted";
        const auto result = post("tools/call",{{"name","session_list"},{"arguments",QJsonObject{}}});
        const auto body = result["content"].toArray().first().toObject()["text"].toString();
        if (!body.contains("agy:fixture-one")) return "No current session";
        if (promptText == "Hello") return "Hello from Google";
        const auto call = [&](QString name,QJsonObject args) {
            const auto r = post("tools/call",{{"name",name},{"arguments",args}});
            const auto content = r["content"].toArray().first().toObject()["text"].toString();
            return QJsonDocument::fromJson(content.toUtf8()).object();
        };
        QString target;
        for (auto entry : QJsonDocument::fromJson(body.toUtf8()).object()["sessions"].toArray())
            if (entry.toObject()["backend"] == "host-codex") target = entry.toObject()["session_id"].toString();
        if (target.isEmpty()) return "No Codex session";
        const auto receipt = call("session_send_input",{{"session_id",target},{"text","image-echo-fixture"},
                                                       {"request_id","google-to-codex"}});
        if (promptText == "delegated") return receipt.isEmpty() ? "Blocked onward" : "Forwarded";
        if (!receipt["accepted"].toBool() || receipt["summary"].isString()) return "No target receipt";
        for (int retry = 0; retry < 40; ++retry) {
            const auto status = call("session_status",{{"task_ref",receipt["task_ref"]}});
            if (status["status"] == "completed") return status["summary"].toString();
            QThread::msleep(25);
        }
        return "Missing target outcome";
    };
    const auto config = [&] {
        const auto option = [](QString id, QString value, QStringList choices) {
            QJsonArray options;
            for (const auto& item : choices) {
                const QString name = item == "flash" ? "Gemini Flash" : item == "pro" ? "Gemini Pro" :
                                     item == "restricted" ? "Gemini Preview" : item;
                options.append(QJsonObject{{"value",item},{"name",name}});
            }
            return QJsonObject{{"type","select"},{"id",id},{"currentValue",value},{"options",options}};
        };
        return QJsonArray{option("model",model,{"flash","pro","restricted"}),
                          option("thought_level",effort,{"low","high"}),
                          option("mode",mode,{"default","plan"})};
    };
    const auto send = [](QJsonObject f) {
        f["jsonrpc"] = "2.0";
        const auto data = QJsonDocument(f).toJson(QJsonDocument::Compact);
        std::cout << data.left(6).toStdString() << std::flush << data.mid(6).toStdString() << std::endl;
    };
    const auto chunk = [&](QString session, QString type, QString text) {
        QJsonObject content{{"type","text"},{"text",text}};
        QJsonObject update{{"sessionUpdate",type},{"content",content}};
        send({{"method","session/update"},{"params",QJsonObject{{"sessionId",session},{"update",update}}}});
    };
    while (std::getline(std::cin,line)) {
        auto f = QJsonDocument::fromJson(QByteArray::fromStdString(line)).object();
        const auto method = f["method"].toString();
        const auto params = f["params"].toObject();
        auto id = f["id"].toVariant().toInt();
        QJsonObject result;
        if (method == "initialize") {
            result = {{"protocolVersion",1},{"agentCapabilities",QJsonObject{{"loadSession",true},
                      {"mcpCapabilities",QJsonObject{{"http",true}}}}}};
        } else if (method == "session/new") {
            server = params["mcpServers"].toArray().first().toObject();
            result = {{"sessionId","fixture-one"},{"configOptions",config()}};
        } else if (method == "session/set_config_option" && params["sessionId"] == "fixture-one") {
            const auto key = params["configId"].toString(), value = params["value"].toString();
            if (key == "model" && value == "pro") model = value;
            else if (key == "thought_level" && value == "high") effort = value;
            else if (key == "mode" && value == "plan") mode = value;
            else {
                send({{"id",id},{"error",QJsonObject{{"code",-32602},{"message","declined"}}}});
                continue;
            }
            result = {{"configOptions",config()}};
        } else if (method == "session/load") {
            server = params["mcpServers"].toArray().first().toObject();
            if (params["sessionId"] != "fixture-one") return 3;
            if (qEnvironmentVariableIsSet("MAICHAT_AGY_REJECT_LOAD")) {
                send({{"id",id},{"error",QJsonObject{{"code",-32002},{"message","missing"}}}});
                continue;
            }
            if (!qEnvironmentVariableIsEmpty("MAICHAT_AGY_RELOAD_FIXTURE")) {
                // A fresh worker starts with the default model, effort and mode.
                result["configOptions"] = config();
                send({{"id",id},{"result",result}});
                continue;
            }
            // Older agents expose session modes/models instead of configOptions.
            result["models"] = QJsonObject{{"currentModelId","legacy"},
                {"availableModels",QJsonArray{QJsonObject{{"modelId","legacy"},{"name","Legacy"}}}}};
            result["modes"] = QJsonObject{{"currentModeId","default"},
                {"availableModes",QJsonArray{QJsonObject{{"id","default"}},QJsonObject{{"id","plan"}}}}};
            chunk("fixture-one","user_message_chunk","Earlier");
            chunk("fixture-one","agent_message_chunk","Restored");
        } else if (method == "session/set_mode") {
            if (params["modeId"] != "plan" || params["sessionId"] != "fixture-one") return 1;
            send({{"method","session/update"},{"params",QJsonObject{{"sessionId","fixture-one"},
                  {"update",QJsonObject{{"sessionUpdate","current_mode_update"},{"currentModeId","plan"}}}}}});
        } else if (method == "session/prompt") {
            prompt = id;
            const auto text = params["prompt"].toArray().first().toObject()["text"].toString();
            if (text == "wait") continue;
            if (text == "flags") {
                chunk("fixture-one","agent_message_chunk",flag.empty() ? "inherit" : QString::fromStdString(flag));
                send({{"id",id},{"result",QJsonObject{{"stopReason","end_turn"}}}});
                continue;
            }
            if (text == "ask") {
                QJsonArray options{QJsonObject{{"kind","allow_once"},{"optionId","ok"}},
                                   QJsonObject{{"kind","reject_once"},{"optionId","no"}}};
                send({{"id",88},{"method","session/request_permission"},
                      {"params",QJsonObject{{"sessionId","fixture-one"},{"options",options}}}});
                continue;
            }
            chunk("foreign","agent_message_chunk","wrong");
            if ((text == "Hello" || text == "cross" || text == "delegated") && !qEnvironmentVariableIsEmpty("MAICHAT_AGY_AUTH_FIXTURE")) {
                chunk("fixture-one","agent_message_chunk",probe(text));
                send({{"id",id},{"result",QJsonObject{{"stopReason","end_turn"}}}});
                continue;
            }
            chunk("fixture-one","agent_message_chunk","Hello ");
            chunk("fixture-one","agent_message_chunk","from Google");
            result = {{"stopReason","end_turn"}};
        } else if (method == "session/cancel") {
            id = prompt.toInt();
            result = {{"stopReason","cancelled"}};
        } else if (id == 88 && f["result"].toObject()["outcome"].toObject()["optionId"] == "no") {
            id = prompt.toInt();
            result = {{"stopReason","end_turn"}};
        } else return 2;
        send({{"id",id},{"result",result}});
    }
    return 0;
}

void MainWindowLayoutTest::antigravityProtocol() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    AntigravitySession source;
    bool ready = false;
    source.opened = [&]{ ready = true; };
    source.start(QCoreApplication::applicationFilePath(),folder.path());
    QTRY_VERIFY(ready);
    MaiConversationScope scope{{"host-antigravity","test","fixture-one"},1};
    QString text;
    std::string ask;
    int completed = 0;
    int canceled = 0;
    source.open(scope,[&](MaiConversationEvent ev) {
        if (auto* row = std::get_if<MaiConversationMessage>(&ev.body); row && row->role == MaiConversationRole::Assistant)
            text = QString::fromStdString(row->parts.front().text);
        if (auto* delta = std::get_if<MaiConversationTextDelta>(&ev.body)) text += QString::fromStdString(delta->text);
        if (auto* a = std::get_if<MaiConversationApproval>(&ev.body)) ask = a->permissionId;
        if (auto* r = std::get_if<MaiConversationTurnOutcome>(&ev.body)) {
            if (r->state == MaiConversationTurnState::Completed) ++completed;
            if (r->state == MaiConversationTurnState::Canceled) ++canceled;
        }
    });
    source.dispatch({scope,"send",MaiConversationSend{"hi"}});
    QVERIFY(source.status() == ConnectorStatus::Running);
    QTRY_COMPARE(completed,1);
    QVERIFY(source.status() == ConnectorStatus::Completed);
    QCOMPARE(text,QStringLiteral("Hello from Google"));
    source.dispatch({scope,"approval",MaiConversationSend{"ask"}});
    QTRY_VERIFY(!ask.empty());
    QVERIFY(source.status() == ConnectorStatus::Approval);
    QVERIFY(!source.selectPermission("turbo"));
    source.dispatch({scope,"decline",MaiConversationPermissionDecision{ask,"deny"}});
    QTRY_COMPARE(completed,2);
    source.dispatch({scope,"stop",MaiConversationSend{"wait"}});
    source.dispatch({scope,"cancel",MaiConversationInterrupt{}});
    QTRY_COMPARE(canceled,1);
    QVERIFY(source.status() == ConnectorStatus::Stopped);
    AntigravitySession load;
    load.start(QCoreApplication::applicationFilePath(),folder.path(),source.id());
    QTRY_VERIFY(load.connected());
    int rows = 0;
    QString mode, model;
    load.modesChanged = [&](const QString& selected, const auto&) { mode = selected; };
    load.open(scope,[&](MaiConversationEvent ev) {
        if (auto* state = std::get_if<MaiConversationModelState>(&ev.body))
            model = QString::fromStdString(state->modelId);
        if (auto* page = std::get_if<MaiConversationHistoryResult>(&ev.body)) rows = int(page->messages.size());
    });
    QCOMPARE(model, QString("legacy"));
    QCOMPARE(mode, QString("default"));
    load.selectMode("unknown");
    QVERIFY(!load.busy());
    QJsonObject remoteMode;
    load.sharedMode("plan", [&](QJsonObject result) { remoteMode = result; });
    QTRY_COMPARE(mode, QString("plan"));
    QTRY_COMPARE(remoteMode["mode"].toString(), QString("plan"));
    QVERIFY(!remoteMode["modes"].toArray().isEmpty());
    load.sharedMode("turbo", [&](QJsonObject result) { remoteMode = result; });
    QVERIFY(!remoteMode["ok"].toBool());
    load.dispatch({scope,"history",MaiConversationHistoryRead{}});
    QCOMPARE(rows,2);
    QVERIFY(!load.selectPermission("--untrusted-flag"));
    QVERIFY(load.selectPermission("sandbox"));
    QVERIFY(!load.selectPermission("turbo"));
    QVERIFY(!load.capabilities().send);
    QTRY_VERIFY(!load.busy());
    QCOMPARE(load.permission(), QString("sandbox"));
    QCOMPARE(mode, QString("plan"));
    load.dispatch({scope,"after",MaiConversationHistoryRead{}});
    QCOMPARE(rows,2); // load replay must not duplicate old rows.
    const auto checkFlag = [&](QString policy, QString expected) {
        if (source.permission() != policy) QVERIFY(source.selectPermission(policy));
        QTRY_VERIFY(!source.busy());
        QVERIFY(source.connected());
        QCOMPARE(source.permission(), policy);
        QCOMPARE(source.id(), QString("fixture-one"));
        source.dispatch({scope,"flag",MaiConversationSend{"flags"}});
        QTRY_VERIFY(!source.busy());
        QCOMPARE(text, expected);
    };
    checkFlag("turbo","--dangerously-skip-permissions");
    checkFlag("sandbox","--sandbox");
    checkFlag("inherit","inherit");
    // Rejecting session/load must never create a new thread or report Turbo.
    qputenv("MAICHAT_AGY_REJECT_LOAD","1");
    const auto cleanup = qScopeGuard([] { qunsetenv("MAICHAT_AGY_REJECT_LOAD"); });
    QString failure;
    source.failed = [&](QString error) { failure = error; };
    QVERIFY(source.selectPermission("turbo"));
    QTRY_VERIFY(!failure.isEmpty());
    QVERIFY(!source.connected() && !source.capabilities().send);
    QCOMPARE(source.permission(), QString("inherit"));
    QVERIFY(load.connected());
    QCOMPARE(load.permission(), QString("sandbox"));
}

// A connected card manages the provider. Only the sidebar plus may open
// a workspace picker, including immediately after the first connection.
static void disconnectCard(QWidget* panel, const char* actionName) {
    auto* action = panel->findChild<QPushButton*>(actionName);
    QVERIFY(action && action->isVisible() && action->isEnabled());
    QCOMPARE(action->text(), QString("断开连接"));
    QTest::mouseClick(action, Qt::LeftButton);
}

void MainWindowLayoutTest::antigravitySetup() {
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto previous = qgetenv("PATH");
    const auto restore = qScopeGuard([&] { qputenv("PATH",previous); });
    const auto dir = folder.path();
    if (!qEnvironmentVariableIsSet("MAICHAT_TEST_AGY_DOWNLOAD")) qputenv("PATH",dir.toUtf8());
    RemoteIMApplication app("agy-test", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    const auto account = QUuid::createUuid().toString();
    window.setMaiChatAccountIdProvider([account] { return account; });
    window.resize(1120, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.findChild<QPushButton*>("connectorNavButton")->click();
    QJsonArray published;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& endpoint, const QByteArray&, const QJsonObject& body, DesktopSessionSyncCoordinator::Completion done) {
            if (endpoint == "session-sync/presence") published = body["sessions"].toArray();
            done({{"login_session_id", "owned-login"}}, {});
        }, [] { return nullptr; }, nullptr, "fixture-desktop", "Fixture");
    window.setSessionSyncCoordinator(&sync);
    const auto detach = qScopeGuard([&] { window.setSessionSyncCoordinator(nullptr); });
    sync.start();
    sync.connectionReady();
    auto* google = window.findChild<QPushButton*>("antigravityConnect");
    QVERIFY(google && google->isVisible());
    QVERIFY(!window.findChild<QLineEdit*>("antigravityWorkspace"));
    QVERIFY(!window.findChild<QLineEdit*>("antigravityName"));
    QVERIFY(!window.findChild<QPushButton*>("antigravityStart"));
    const auto capture = qEnvironmentVariable("MAICHAT_AGY_SHOTS");
    if (qEnvironmentVariableIsSet("MAICHAT_TEST_AGY_DOWNLOAD")) QVERIFY(AntigravityInstall::locate().isEmpty());
    if (AntigravityInstall::locate().isEmpty() && !AntigravityInstall::managed().isEmpty()) {
        QCOMPARE(google->text(),QString("下载安装"));
        if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/download.png"));
        if (qEnvironmentVariableIsSet("MAICHAT_TEST_AGY_DOWNLOAD")) {
            const auto root = qEnvironmentVariable("MAICHAT_TEST_AGY_DOWNLOAD");
            QVERIFY(!root.isEmpty() && AntigravityInstall::managed().startsWith(root+"/"));
            google->click();
            QCOMPARE(google->text(),QString("取消下载"));
            QTRY_COMPARE_WITH_TIMEOUT(google->text(),QString("连接"),600000);
            QVERIFY(QFileInfo(AntigravityInstall::managed()).isExecutable());
            if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/installed.png"));
            return;
        }
    }
#ifdef Q_OS_WIN
    const auto binary = dir + "/agy.exe";
#else
    const auto binary = dir + "/agy";
#endif
    const auto real = qEnvironmentVariable("MAICHAT_TEST_AGY_OFFICIAL");
    if (!real.isEmpty()) {
#ifdef Q_OS_WIN
        // Exercise the same verifier and staged publication as a real download.
        QVERIFY(QFile::copy(real,dir + "/payload"));
        QVERIFY(AntigravityInstall::unpack(dir).isEmpty());
        QVERIFY(QFile::rename(dir + "/verified",binary));
#else
        QVERIFY(QFile::copy(real,binary));
#endif
    }
    if (real.isEmpty()) {
        QFile invalid(dir + "/payload");
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        invalid.write("invalid");
        invalid.close();
        QVERIFY(!AntigravityInstall::unpack(dir).isEmpty());
        QVERIFY(!QFileInfo::exists(dir + "/verified"));
        QVERIFY(QFile::copy(QCoreApplication::applicationFilePath(),binary));
    }
    if (real.isEmpty()) QVERIFY(!AntigravityInstall::verified(binary));
    if (AntigravityInstall::locate() != binary) QSKIP("User has a preferred installation");
    qputenv("PATH",dir.toUtf8()+QDir::listSeparator().toLatin1()+previous);
    if (!real.isEmpty()) {
        // Stop before any external browser or account interaction.
        QProcess status;
        status.setStandardOutputFile(QProcess::nullDevice());
        status.setStandardErrorFile(QProcess::nullDevice());
        status.start(binary, {"login", "--status"});
        QVERIFY(status.waitForFinished(30000));
        QCOMPARE(status.exitStatus(), QProcess::NormalExit);
        QVERIFY(status.exitCode() == 0 || status.exitCode() == 1);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(binary) || QFile::remove(binary),5000);
        return;
    }
    auto* panel = window.findChild<QWidget*>("hostCodexPage");
    auto* googleMark = panel->findChild<QLabel*>("antigravityMark");
    auto* list = panel->findChild<QListWidget*>("agentSessionEntries");
    auto* googlePlus = panel->findChild<QPushButton*>("connectorAddGoogle");
    QVERIFY(googleMark && list && googlePlus);
    const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto cleanup = qScopeGuard([&] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
        qunsetenv("MAICHAT_AGY_AUTH_FIXTURE");
        qunsetenv("MAICHAT_AGY_LOGIN_RESULT");
        qunsetenv("MAICHAT_AGY_RELOAD_FIXTURE");
    });
    qputenv("MAICHAT_AGY_AUTH_FIXTURE",dir.toUtf8());
    qputenv("MAICHAT_AGY_LOGIN_RESULT","wait");
    google->click();
    QTRY_COMPARE(google->text(),QString("取消登录"));
    QVERIFY(google->isVisible());
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/login.png"));
    google->click();
    QCOMPARE(google->text(),QString("连接"));
    QVERIFY(!googleMark->property("online").toBool());
    qputenv("MAICHAT_AGY_LOGIN_RESULT","fail");
    google->click();
    QTRY_COMPARE(google->text(),QString("连接"));
    QVERIFY(panel->findChild<QLabel*>("hostCodexNotice")->isVisible());
    QVERIFY(!googleMark->property("online").toBool());
    qputenv("MAICHAT_AGY_LOGIN_RESULT","ok");
    google->click();
    QTRY_VERIFY(googleMark->property("online").toBool());
    QTRY_COMPARE(list->count(),3);
    QCOMPARE(google->text(), QString("断开连接"));
    QVERIFY(googlePlus->isVisible() && googlePlus->isEnabled());
    QVERIFY(!panel->findChild<ConversationSourceView*>());
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/found.png"));
    disconnectCard(panel, "antigravityConnect");
    QVERIFY(!googlePlus->isEnabled());
    qputenv("MAICHAT_AGY_LOGIN_RESULT","fail");
    google->click(); // Already signed in, launching login again would fail.
    QTRY_VERIFY(googleMark->property("online").toBool());
    QVERIFY(QDir(dir).mkdir("Google test"));
    const auto pick = [&](bool accept) {
        QTimer::singleShot(0, &window, [&, accept] {
            auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            if (!accept) return dialog->reject();
            dialog->setDirectory(dir + "/Google test");
            static_cast<QDialog*>(dialog)->accept();
        });
        QTest::mouseClick(googlePlus, Qt::LeftButton);
    };
    pick(false);
    QCOMPARE(list->count(),3);
    pick(true);
    QTRY_VERIFY(panel->findChild<ConversationSourceView*>());
    auto* view = panel->findChild<ConversationSourceView*>();
    auto* editor = view->findChild<ComposerTextEdit*>("conversationSourceComposer");
    auto* send = view->findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(editor && send);
    auto* more = view->findChild<QPushButton*>("conversationSourceMore");
    QVERIFY(more && more->isVisible() && more->isEnabled());
    editor->setPlainText("/model pro");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QTRY_VERIFY(view->findChild<QWidget*>("connectorCommandOutput"));
    QVERIFY(editor->toPlainText().isEmpty());
    more->click();
    auto* settings = view->findChild<QFrame*>("conversationSourceActions");
    auto* model = view->findChild<QPushButton*>("conversationModelPicker");
    auto* effort = view->findChild<QPushButton*>("conversationEffortPicker");
    auto* mode = view->findChild<QPushButton*>("conversationModePicker");
    auto* capsule = view->findChild<QPushButton*>("agentTimeCapsule");
    QVERIFY(settings && model && effort && mode && capsule);
    QTRY_VERIFY(model->isVisible() && effort->isVisible() && mode->isVisible() && capsule->isVisible());
    QVERIFY(!view->findChild<QPushButton*>("conversationPolicyPicker")->isVisible());
    auto* mic = editor->findChild<QPushButton*>("voiceInputButton");
    QVERIFY(mic && mic->isVisible() && mic->isEnabled());
    if (!capture.isEmpty()) QVERIFY(editor->grab().save(capture + "/google-voice.png"));
    auto* permissions = view->findChild<QPushButton*>("conversationConnectorPermissionPicker");
    QVERIFY(permissions && permissions->isVisible() && permissions->isEnabled());
    QCOMPARE(permissions->property("selectedValue").toString(), QString("inherit"));
    if (!capture.isEmpty()) QVERIFY(settings->grab().save(capture + "/google-settings.png"));
    const auto choose = [&](QPushButton* field, const char* name) {
        if (!settings->isVisible()) more->click();
        // Native mode notifications can precede the queued capabilities receipt.
        QTRY_VERIFY2(field->isVisible() && field->isEnabled(), name);
        field->click();
        auto* option = settings->findChild<QPushButton*>(name);
        QVERIFY2(option && option->isVisible(), name);
        if (field == permissions && !capture.isEmpty())
            QVERIFY(settings->grab().save(capture + "/google-permissions.png"));
        if (field == model && !capture.isEmpty() && model->property("selectedValue") == "flash")
            QVERIFY(settings->grab().save(capture + "/google-models.png"));
        option->click();
    };
    choose(model, "conversationModelOption-pro");
    QTRY_COMPARE(model->property("selectedValue").toString(), QString("pro"));
    choose(effort, "conversationEffortOption-high");
    QTRY_COMPARE(effort->property("selectedValue").toString(), QString("high"));
    choose(mode, "conversationModeOption-plan");
    QTRY_COMPARE(mode->property("selectedValue").toString(), QString("plan"));
    qputenv("MAICHAT_AGY_RELOAD_FIXTURE","1");
    editor->setPlainText("Permission draft");
    QTimer::singleShot(80, view, [] {
        if (auto* dialog = QApplication::activeModalWidget()) dialog->close();
    });
    choose(permissions, "conversationConnectorPermissionOption-turbo");
    QCOMPARE(permissions->property("selectedValue").toString(), QString("inherit"));
    QTimer::singleShot(80, view, [] {
        auto* dialog = QApplication::activeModalWidget();
        if (!dialog) return;
        auto* button = dialog->findChild<QPushButton*>("appMessageDanger");
        if (button && button->text() == "开启 Turbo") button->click();
        else dialog->close();
    });
    choose(permissions, "conversationConnectorPermissionOption-turbo");
    QTRY_COMPARE(permissions->property("selectedValue").toString(), QString("turbo"));
    QTRY_COMPARE(model->property("selectedValue").toString(), QString("pro"));
    QTRY_COMPARE(effort->property("selectedValue").toString(), QString("high"));
    QTRY_COMPARE(mode->property("selectedValue").toString(), QString("plan"));
    QCOMPARE(editor->toPlainText(),QString("Permission draft"));
    choose(permissions, "conversationConnectorPermissionOption-inherit");
    QTRY_COMPARE(permissions->property("selectedValue").toString(), QString("inherit"));
    qunsetenv("MAICHAT_AGY_RELOAD_FIXTURE");
    choose(model, "conversationModelOption-restricted");
    QTRY_VERIFY(model->isEnabled());
    QCOMPARE(model->property("selectedValue").toString(), QString("pro"));
    editor->setPlainText("Hello");
    QTRY_VERIFY(send->isEnabled());
    send->click();
    QTRY_VERIFY(editor->toPlainText().isEmpty());
    QTRY_VERIFY(send->isVisible());
    QTest::qWait(250);
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/chat.png"));
    if (!settings->isVisible()) more->click();
    QTRY_VERIFY(capsule->isVisible() && capsule->isEnabled());
    capsule->click();
    QTRY_VERIFY(view->findChild<QListWidget*>("capsuleMessages"));
    auto* saved = view->findChild<QListWidget*>("capsuleMessages");
    QCOMPARE(saved->count(), 2);
    QVERIFY2(saved->item(0)->text().contains("Hello from Google"),qPrintable(saved->item(0)->text()));
    saved->item(0)->setCheckState(Qt::Checked);
    auto* insert = view->findChild<QPushButton*>("capsuleInsert");
    QVERIFY(insert && insert->isEnabled());
    insert->click();
    QTRY_VERIFY(editor->toPlainText().contains("Hello from Google"));
    editor->clear();
    QVERIFY(published.isEmpty());
    QTRY_COMPARE(list->count(),4);
    QCOMPARE(list->item(3)->text(),QString("Google test"));
    QTimer::singleShot(60, panel, [] {
        auto* popup = QApplication::activePopupWidget();
        if (!popup) return;
        for (auto* button : popup->findChildren<QToolButton*>())
            if (button->text().contains("允许我的其他设备")) return button->click();
        popup->close();
    });
    list->viewport()->customContextMenuRequested(list->visualItemRect(list->item(3)).center());
    QTRY_COMPARE(published.size(),1);
    QVERIFY(published.first().toObject()["title"].toString().contains("Google"));
    const auto room = published.first().toObject()["id"].toString();
    QVERIFY(room.startsWith("hcx_") && sync.isShared(room));
    auto* home = panel->findChild<QPushButton*>("connectorHome");
    auto* codexPlus = panel->findChild<QPushButton*>("connectorAddCodex");
    auto* mark = panel->findChild<QLabel*>("hostCodexMark");
    QVERIFY(home && codexPlus && mark);
    const auto click = [list](int index) {
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(index)).center());
    };
    QTRY_COMPARE(list->count(),4);
    QTRY_COMPARE(list->item(3)->data(Qt::AccessibleDescriptionRole).toString(),QString("已完成"));
    QVERIFY(googleMark->property("online").toBool() && !mark->property("online").toBool());
    editor->setPlainText("Google draft");
    home->click();
    QVERIFY(google->isVisible());
    QVERIFY(panel->findChild<QPushButton*>("hostCodexConnect")->isVisible());
    const bool dual = !qEnvironmentVariableIsEmpty("MAICHAT_CONNECTOR_TEST_FIXTURE");
    if (dual) {
        auto* codex = panel->findChild<QPushButton*>("hostCodexConnect");
        QVERIFY(codex && !codexPlus->isEnabled());
        codex->click();
        QTRY_COMPARE(list->count(),6);
        QCOMPARE(codex->text(), QString("断开连接"));
        QCOMPARE(google->text(), QString("断开连接"));
        QVERIFY(codexPlus->isEnabled() && googlePlus->isEnabled());
        bool picked = false;
        QObject lifetime;
        QTimer::singleShot(0, &lifetime, [&picked] {
            if (auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
                picked = true;
                dialog->reject();
            }
        });
        QTest::mouseClick(codexPlus, Qt::LeftButton);
        QVERIFY(picked);
        QCOMPARE(list->count(), 6);
        QVERIFY(mark->property("online").toBool() && googleMark->property("online").toBool());
        QVERIFY(sync.isShared(room));
        click(1);
        QCOMPARE(list->count(),4);
        QCOMPARE(list->item(3)->text(),QString("Google test"));
        click(2);
        QCOMPARE(list->count(),3);
        click(1);
        QCOMPARE(list->count(),5);
        click(4);
        QCOMPARE(list->count(),6);
        QTest::qWait(120);
        if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/dual.png"));
        // Exercise the ACP transport against the other live connector, then
        // route a synthetic Codex caller back to the original Google session.
        click(5);
        QTRY_VERIFY(editor->isVisible());
        editor->setPlainText("cross");
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QTRY_VERIFY(editor->toPlainText().isEmpty());
        QTRY_VERIFY(send->isVisible());
        editor->setPlainText("Google draft");
        ConnectorTools* tools = nullptr;
        for (auto* child : panel->children())
            if (auto* candidate = dynamic_cast<ConnectorTools*>(child)) tools = candidate;
        QVERIFY(tools);
        ConnectorTools::Origin caller;
        caller.owner = panel;
        caller.backend = "host-antigravity";
        caller.thread = "agy:fixture-one";
        caller.turn = "test-turn";
        caller.live = [] { return true; };
        QJsonObject result;
        bool success = false;
        caller.reply = [&](bool ok,QString output) {
            success = ok;
            result = QJsonDocument::fromJson(output.toUtf8()).object();
        };
        const auto hasReply = [&](QString expected) {
            tools->invoke(caller,3,"history","session_history",QJsonObject{});
            const auto messages = result.value("messages").toArray();
            return !messages.isEmpty() && messages.first().toObject()["text"].toString().contains(expected);
        };
        QTRY_VERIFY2(hasReply("Image received"),qPrintable(QString::fromUtf8(QJsonDocument(result).toJson()).left(180)));
        caller.backend = "host-codex";
        caller.thread = "second-thread";
        success = false;
        tools->invoke(caller,1,"cross","session_send_input",QJsonObject{
            {"session_id","agy:fixture-one"},{"text","delegated"},{"request_id","codex-to-google"}});
        QTRY_VERIFY(success && result["accepted"].toBool());
        const auto ref = result.value("task_ref");
        QVERIFY(ref.isString());
        const auto finished = [&] {
            tools->invoke(caller,2,"status","session_status",QJsonObject{{"task_ref",ref}});
            return result["status"] == "completed";
        };
        QTRY_VERIFY(finished());
        QCOMPARE(result["summary"].toString(),QString("Blocked onward"));
        QCOMPARE(editor->toPlainText(),QString("Google draft"));
        caller.thread = "other";
        QVERIFY(!finished() && !success);
        click(2);
        const auto visibleEditor = [panel]() -> ComposerTextEdit* {
            for (auto* field : panel->findChildren<ComposerTextEdit*>("conversationSourceComposer"))
                if (field->isVisible()) return field;
            return nullptr;
        };
        QTRY_VERIFY(visibleEditor() && visibleEditor() != editor);
        visibleEditor()->setPlainText("Codex draft");
        home->click();
        click(5);
        QTRY_VERIFY(editor->isVisible());
        QCOMPARE(editor->toPlainText(),QString("Google draft"));
        click(2);
        QTRY_VERIFY(visibleEditor() && visibleEditor() != editor);
        QCOMPARE(visibleEditor()->toPlainText(),QString("Codex draft"));
        home->click();
        disconnectCard(panel, "hostCodexConnect");
        QVERIFY(mark->property("online").toBool());
        click(2);
        QTRY_VERIFY(visibleEditor() && visibleEditor() != editor);
        QCOMPARE(visibleEditor()->toPlainText(),QString("Codex draft"));
        visibleEditor()->clear();
    }
    home->click();
    disconnectCard(panel, "antigravityConnect");
    QVERIFY(googleMark->property("online").toBool() && sync.isShared(room));
    QCOMPARE(editor->toPlainText(), QString("Google draft"));
    editor->clear();
    disconnectCard(panel, "antigravityConnect");
    QTRY_VERIFY(!sync.isShared(room));
    QVERIFY(!googleMark->property("online").toBool());
    QCOMPARE(mark->property("online").toBool(),dual);
    QVERIFY(!googlePlus->isEnabled());
    QCOMPARE(codexPlus->isEnabled(), dual);
    click(list->count()-1);
    QTRY_VERIFY(googleMark->property("online").toBool() && !google->isVisible());
    QVERIFY(!sync.isShared(room));
    QTest::qWait(250);
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture+"/restored.png"));
    // The resumed CLI has a different model and no thought-level capability.
    // A hidden Codex view can precede the newly restored Google view.
    ConversationSourceView* restored = nullptr;
    for (auto* page : panel->findChildren<ConversationSourceView*>())
        if (page->isVisible()) restored = page;
    QVERIFY(restored);
    restored->findChild<QPushButton*>("conversationSourceMore")->click();
    auto* restoredModel = restored->findChild<QPushButton*>("conversationModelPicker");
    QCOMPARE(restored->findChild<QPushButton*>("conversationConnectorPermissionPicker")->property("selectedValue").toString(), QString("inherit"));
    QTRY_VERIFY(restoredModel->isVisible() && restoredModel->property("selectedValue") == "legacy");
    QVERIFY(!restored->findChild<QPushButton*>("conversationEffortPicker")->isVisible());
    restored->findChild<QFrame*>("conversationSourceActions")->hide();
    if (dual) {
        home->click();
        disconnectCard(panel, "hostCodexConnect");
        QTRY_VERIFY(!mark->property("online").toBool());
        QVERIFY(googleMark->property("online").toBool());
        QTRY_COMPARE(list->count(),4);
        click(3);
        QTRY_VERIFY(!google->isVisible());
        auto* resumedEditor = restored->findChild<ComposerTextEdit*>("conversationSourceComposer");
        auto* resumedSend = restored->findChild<QPushButton*>("conversationSourceSend");
        resumedEditor->setPlainText("Hello");
        QTRY_VERIFY(resumedSend->isEnabled());
        resumedSend->click();
        QTRY_VERIFY(resumedEditor->toPlainText().isEmpty() && resumedSend->isVisible());
        ConnectorTools* activeTools = nullptr;
        for (auto* child : panel->children())
            if (auto* candidate = dynamic_cast<ConnectorTools*>(child)) activeTools = candidate;
        QVERIFY(activeTools);
        ConnectorTools::Origin resumed;
        resumed.backend = "host-antigravity";
        resumed.owner = panel;
        resumed.thread = "agy:fixture-one";
        resumed.turn = "after-resume";
        resumed.live = [] { return true; };
        QString last;
        resumed.reply = [&](bool,QString output) {
            const auto rows = QJsonDocument::fromJson(output.toUtf8()).object()["messages"].toArray();
            if (!rows.isEmpty()) last = rows.first().toObject()["text"].toString();
        };
        const auto resumedReply = [&] {
            activeTools->invoke(resumed,4,"history","session_history",QJsonObject{});
            return last == "Hello from Google";
        };
        QTRY_VERIFY2(resumedReply(),qPrintable(last.left(100)));
        home->click();
        disconnectCard(panel, "antigravityConnect");
        QTRY_VERIFY(!googleMark->property("online").toBool());
        QCOMPARE(list->count(),4); // Saved Google history is still available.
    }
}

void MainWindowLayoutTest::connectorHasIndependentDesktopEntry() {
    const auto previous = UiZoom::factor();
    const auto restore = qScopeGuard([previous] { UiZoom::setFactor(previous); });
    UiZoom::setFactor(qEnvironmentVariableIntValue("MAICHAT_CONNECTOR_ZOOM") == 150 ? 1.5 : 1.0);
    RemoteIMApplication app("connector-fixture", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("cloud-fixture"); });
    window.resize(1160, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* connector = window.findChild<QPushButton*>("connectorNavButton");
    auto* creator = window.findChild<QPushButton*>("agentNavButton");
    auto* contacts = window.findChild<QPushButton*>("contactsNavButton");
    QVERIFY(connector && creator && contacts);
    QVERIFY(creator->y() < connector->y() && connector->y() < contacts->y());
    QVERIFY(!window.findChild<QWidget*>("hostCodexPage"));
    // The plug body, like the contacts glyph, fills on selection. Testing
    // just the selected property misses a fallback to a recolored outline.
    const auto plugCenter = [connector] {
        const auto icon = connector->icon().pixmap(48,48).toImage();
        return icon.pixelColor(icon.width()/2,icon.height()/2);
    };
    QCOMPARE(plugCenter().alpha(), 0);
    connector->click();
    QVERIFY(plugCenter().alpha() > 240 && plugCenter().blue() > plugCenter().red());
    contacts->click();
    QTRY_VERIFY(contacts->property("selected").toBool());
    QCOMPARE(plugCenter().alpha(), 0);
    connector->click();
    QVERIFY(plugCenter().alpha() > 240);
    QTRY_VERIFY(connector->property("selected").toBool());
    auto* panel = window.findChild<QWidget*>("hostCodexPage");
    QVERIFY(panel && panel->isVisible() && !window.findChild<DesktopCodexBackend*>());
    auto* start = panel->findChild<QPushButton*>("hostCodexConnect");
    QVERIFY(start && start->isVisible());
    auto* googleMark = panel->findChild<QLabel*>("antigravityMark");
    QVERIFY(googleMark && googleMark->isVisible() && !googleMark->pixmap().isNull());
    auto* advanced = panel->findChild<QPushButton*>("hostCodexAdvanced");
    auto* program = panel->findChild<QLineEdit*>("hostCodexProgram");
    auto* attach = panel->findChild<QCheckBox*>("hostCodexMode");
    auto* socket = panel->findChild<QLineEdit*>("hostCodexSocket");
    auto* status = panel->findChild<QLabel*>("hostCodexStatus");
    QVERIFY(!advanced && !program && !attach && !socket && status);
    // The bundled connector has one entry point, with no setup switches.
    QVERIFY(!panel->findChild<QCheckBox*>("hostCodexEnableTools"));
    QVERIFY(start->accessibleDescription().contains("MaiChat"));
    auto* mark = panel->findChild<QLabel*>("hostCodexMark");
    QVERIFY(mark && mark->isVisible() && !mark->pixmap().isNull());
    QVERIFY(!mark->accessibleName().isEmpty());
    // The logical mark size follows UI zoom, independent of the screen's pixel density.
    QCOMPARE(mark->size(), QSize(UiZoom::s(84), UiZoom::s(84)));
    QCOMPARE(mark->pixmap().deviceIndependentSize(), QSizeF(mark->size()));
    // The chosen mark has a transparent center and a single ink color.
    // An app tile or a failed SVG load must not satisfy this check.
    const QImage logo = mark->pixmap().toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(logo.pixelColor(logo.width() / 2, logo.height() / 2).alpha() == 0);
    int ink = 0;
    for (int y = 0; y < logo.height(); ++y) {
        for (int x = 0; x < logo.width(); ++x) {
            const auto pixel = logo.pixelColor(x, y);
            if (pixel.alpha() < 240) continue;
            QVERIFY(pixel.red() == pixel.green() && pixel.green() == pixel.blue());
            ++ink;
        }
    }
    QVERIFY(ink > logo.width() * logo.height() / 5);
    const auto centerOf = [panel](QWidget* widget) {
        return widget->mapTo(panel, widget->rect().center());
    };
    QVERIFY(qAbs(centerOf(mark).x() - centerOf(start).x()) <= 1);
    QVERIFY(centerOf(mark).y() < centerOf(start).y());
    QCOMPARE(start->text(), QStringLiteral("连接"));
    for (auto* label : panel->findChildren<QLabel*>()) {
        if (!label->isVisible()) continue;
        QVERIFY(label->text() != QStringLiteral("本机 Codex"));
        QVERIFY(!label->text().contains(QStringLiteral("你的其他设备和好友")));
    }
    QVERIFY(!status->isVisible());
    QVERIFY(start->width() <= UiZoom::s(332));
    const auto shot = qEnvironmentVariable("MAICHAT_CONNECTOR_SHOT");
    if (!shot.isEmpty()) QVERIFY(window.grab().save(shot));
    // Run the offline fixture against the actual view when built beside this test.
    const auto fixture = qEnvironmentVariable("MAICHAT_CONNECTOR_TEST_FIXTURE");
    if (!fixture.isEmpty()) {
        // A connector can share without launching the embedded engine.
        QJsonObject createResult, outgoingCreate, outgoingRename;
        QHash<QString, QJsonObject> connectorResults;
        QStringList clearedRooms;
        QTemporaryDir workspace;
        QVERIFY(workspace.isValid());
        QJsonArray sharedCatalog;
        DesktopSessionSyncCoordinator sync(
            [&](const QString& path, const QByteArray&, const QJsonObject& body, DesktopSessionSyncCoordinator::Completion done) {
                if (path == "session-sync/history") {
                    const QJsonObject part{{"kind", "text"}, {"id", "text"}, {"text", "当前分支是 main。"}};
                    const QJsonObject message{{"id", "remote-answer"}, {"role", "assistant"},
                                              {"parts", QJsonArray{part}}};
                    return done({{"ok", true}, {"messages", QJsonArray{message}}}, {});
                }
                if (path == "session-sync/room-delete") clearedRooms.append(body["session_id"].toString());
                if (path == "session-sync/send" && body["kind"] == "event" && body["session_id"].toString().startsWith("hcx_")) {
                    const auto chunk = body["payload"].toObject()["data_base64"].toString();
                    const auto packet = QJsonDocument::fromJson(QByteArray::fromBase64(chunk.toLatin1())).object();
                    if (packet["type"] == "command_result")
                        connectorResults.insert(packet["command_id"].toString(), packet["result"].toObject());
                }
                if (path == "session-sync/session.invoke" && body["session_id"] == "hcx_pc")
                    outgoingRename = body;
                if (path == "session-sync/send" && body["session_id"] == "session_lifecycle") {
                    if (body["kind"] == "command") outgoingCreate = body;
                    else createResult = body["payload"].toObject()["result"].toObject();
                }
                if (path == "session-sync/presence") sharedCatalog = body["sessions"].toArray();
                done({{"login_session_id", "owned-login"}}, {});
            }, [] { return nullptr; }, nullptr, "fixture-desktop", "Fixture");
        window.setSessionSyncCoordinator(&sync);
        sync.start();
        sync.connectionReady();
        sync.setDefaultWorkspaceDirectory(workspace.path());
        const QJsonObject remote{{"device_slot", "windows"}, {"device_name", "Office PC"},
            {"device_id", "owned-pc"}, {"login_session_id", "pc-login"}, {"id", "hcx_pc"},
            {"title", "Codex · Project"}, {"online", true}};
        auto* list = panel->findChild<QListWidget*>("agentSessionEntries");
        auto* add = panel->findChild<QPushButton*>("connectorHome");
        QVERIFY(list && add);
        QVERIFY(!panel->findChild<QPushButton*>("hostCodexLocal"));
        QVERIFY(!panel->findChild<QPushButton*>("hostCodexRefresh"));
        const auto clickRow = [list](int row) {
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(row)).center());
        };
        // Remote rows only allow rename. Local rows also offer confirmed deletion.
        const auto editName = [&](int index, const QString& before, const QString& after) {
            const bool local = !list->item(index)->data(Qt::UserRole + 10).toString().isEmpty();
            bool edited = false;
            QObject lifetime;
            QTimer::singleShot(60, &lifetime, [&] {
                auto* popup = QApplication::activePopupWidget();
                if (!popup) return;
                const auto buttons = popup->findChildren<QToolButton*>();
                if (buttons.size() != (local ? 2 : 1) || !buttons.front()->text().contains("重命名")) return popup->hide();
                buttons.front()->click();
                QTimer::singleShot(60, &lifetime, [&] {
                    auto* dialog = QApplication::activeModalWidget();
                    if (!dialog) return;
                    auto* input = dialog->findChild<QLineEdit*>("appTextInput");
                    if (!input || input->text() != before) return void(dialog->close());
                    input->setText(after);
                    edited = shot.isEmpty() || dialog->grab().save(shot + ".rename.png");
                    QTest::keyClick(input, after.isEmpty() ? Qt::Key_Escape : Qt::Key_Return);
                });
            });
            QTimer::singleShot(3000, &lifetime, [] {
                if (auto* popup = QApplication::activePopupWidget()) popup->close();
                if (auto* dialog = QApplication::activeModalWidget()) dialog->close();
            });
            const auto rect = list->visualItemRect(list->item(index));
            if (local) {
                QTest::mouseClick(list->viewport(), Qt::LeftButton, {},
                                  QPoint(rect.right() - UiZoom::s(26), rect.center().y()));
            } else {
                list->viewport()->customContextMenuRequested(rect.center());
            }
            return edited;
        };
        // Creating the first connector room must target the selected desktop,
        // even if it has no rooms yet. Mobile viewers are not CLI hosts.
        sync.acceptDevices({remote, QJsonObject{{"device_slot","ios_phone"},{"device_id","viewer"}}});
        QTRY_COMPARE(list->count(), 4);
        const auto header = list->visualItemRect(list->item(3));
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {},
                          QPoint(header.right() - UiZoom::s(105), header.center().y()));
        auto* dialog = panel->findChild<QDialog*>("remoteCodexDialog");
        QVERIFY(dialog && dialog->isVisible() && outgoingCreate.isEmpty());
        auto* provider = dialog->findChild<QComboBox*>("remoteConnectorProvider");
        QVERIFY(provider && provider->currentData().toString() == "host-codex");
        provider->setCurrentIndex(provider->findData("host-antigravity"));
        auto* submitCreate = dialog->findChild<QPushButton*>("appTextInputConfirm");
        QVERIFY(submitCreate && submitCreate->isEnabled());
        submitCreate->click();
        QTRY_COMPARE(outgoingCreate["to_login_session_id"].toString(), QString("pc-login"));
        QVERIFY(!outgoingCreate["payload"].toObject().contains("workspace_path"));
        sync.acceptInbox({QJsonObject{{"id", 6}, {"kind", "event"}, {"session_id", "session_lifecycle"},
            {"from_slot","windows"}, {"from_login_session_id","pc-login"},
            {"payload", QJsonObject{{"type","command_result"}, {"command_id", outgoingCreate["client_message_id"]},
                                    {"result",QJsonObject{{"ok",true},{"session_id","hcx_pc"}}}}}}});
        QTRY_VERIFY(!panel->findChild<QDialog*>("remoteCodexDialog"));
        QCOMPARE(outgoingCreate["payload"].toObject()["backend"].toString(), QString("host-antigravity"));
        QCOMPARE(outgoingCreate["payload"].toObject()["action"].toString(), QString("session_create"));
        auto connectorRoom = remote;
        connectorRoom["invoke_epoch"] = "pc-invocation";
        sync.acceptCatalog({connectorRoom, QJsonObject{{"id","ordinary"}}});
        QTRY_VERIFY(list->isVisible() && list->count() == 5);
        QCOMPARE(list->item(3)->data(Qt::UserRole + 5).toInt(), 1);
        QCOMPARE(list->item(4)->text(), QString("Project"));
        QVERIFY(editName(4, "Project", {}));
        QVERIFY(outgoingRename.isEmpty());
        QVERIFY(editName(4, "Project", "Phone project"));
        const auto operation = outgoingRename["operation"].toObject();
        QCOMPARE(operation["action"].toString(), QString("connector_command"));
        QCOMPARE(operation["requestId"], outgoingRename["callback_id"]);
        QCOMPARE(operation["requestId"], outgoingRename["request_id"]);
        QCOMPARE(operation["name"].toString(), QString("rename"));
        QCOMPARE(operation["argument"].toString(), QString("Phone project"));
        QCOMPARE(outgoingRename["to_login_session_id"].toString(), QString("pc-login"));
        QCOMPARE(list->item(4)->text(), QString("Project"));
        sync.acceptInbox({QJsonObject{{"invoke_epoch","pc-invocation"}, {"kind", "event"}, {"session_id", "hcx_pc"},
            {"from_slot","windows"}, {"from_login_session_id","pc-login"},
            {"payload", QJsonObject{{"type","command_result"}, {"command_id", operation["requestId"]},
                                    {"result",QJsonObject{{"ok",false},{"error","Rename declined"}}}}}}});
        QTRY_COMPARE(panel->findChild<QLabel*>("hostCodexNotice")->text(), QString("Rename declined"));
        clickRow(4);
        QTRY_VERIFY(!start->isVisible());
        auto* leftLine = panel->findChild<QWidget*>("agentSessionHeaderDivider");
        auto* rightLine = panel->findChild<QWidget*>("remoteAgentHeaderDivider");
        QVERIFY(leftLine && rightLine && leftLine->isVisible() && rightLine->isVisible());
        QCOMPARE(leftLine->mapTo(panel, QPoint()).y(), rightLine->mapTo(panel, QPoint()).y());
        QCOMPARE(list->mapTo(panel, QPoint()).y(), rightLine->mapTo(panel, QPoint(0, rightLine->height())).y());
        add->click();
        QTRY_VERIFY(start->isVisible());
        sync.acceptCatalog({});
        sync.acceptDevices({});
        QTRY_VERIFY(!list->isVisible());
        qputenv("MAICHAT_PHONE_CREATE", "1");

#ifdef Q_OS_MACOS
        if (qEnvironmentVariableIsSet("MAICHAT_CONNECTOR_TEST_MISSING")) {
            QVERIFY(HostCodexTransport::locate().isEmpty());
            start->click();
            QVERIFY(status->isVisible() && start->isEnabled());
            if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".missing.png"));
        }
        // The macOS fixture is staged under the isolated test process's
        // connector directory, exactly like the packaged Windows fixture.
#endif
        QCOMPARE(QFileInfo(HostCodexTransport::locate()), QFileInfo(fixture));
        // The first page contains only external threads. The connector
        // must still reach the second page before displaying or syncing it.
        const auto previousPage = qgetenv("MAICHAT_TEST_EXTERNAL_PAGE");
        const auto restorePage = qScopeGuard([previousPage] {
            if (previousPage.isNull()) qunsetenv("MAICHAT_TEST_EXTERNAL_PAGE");
            else qputenv("MAICHAT_TEST_EXTERNAL_PAGE", previousPage);
        });
        qputenv("MAICHAT_TEST_EXTERNAL_PAGE", "1");
        start->click();
        qunsetenv("MAICHAT_PHONE_CREATE");
        QTRY_COMPARE(list->count(), 5);
        QCOMPARE(list->item(2)->data(Qt::UserRole + 10).toString(),QString("host-thread"));
        QCOMPARE(list->item(3)->data(Qt::UserRole + 10).toString(),QString("second-thread"));
        QTRY_COMPARE(sharedCatalog.size(),2);
        QCOMPARE(list->item(0)->data(Qt::UserRole + 5).toInt(), 2);
        QVERIFY(add->isVisible());
        clickRow(0);
        QCOMPARE(list->count(), 1);
        QCOMPARE(list->item(0)->data(Qt::UserRole + 5).toInt(), 2);
        QVERIFY(sync.isShared(sharedCatalog.first().toObject()["id"].toString()));
        clickRow(0);
        QCOMPARE(list->count(), 5);
        {
            QCOMPARE(start->text(), QString("断开连接"));
            QVERIFY(start->accessibleName().contains("断开"));
            QVERIFY(panel->findChild<QPushButton*>("connectorAddCodex")->isEnabled());
            QVERIFY(!panel->findChild<QPushButton*>("connectorAddGoogle")->isEnabled());
            QVERIFY(!panel->findChild<QPushButton*>("agentLocalCreateSessionButton")->isVisible());
            QCOMPARE(list->item(1)->text(),QString("Codex"));
            QCOMPARE(list->item(4)->text(),QString("Google Antigravity"));
        }
        if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".catalog.png"));
        QVERIFY(editName(2, "Fixture", "Fixture notes"));
        QTRY_VERIFY(list->item(2)->text().contains("Fixture notes"));
        QVERIFY(!panel->findChild<ConversationSourceView*>());
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(2)).center());
        QTRY_VERIFY(panel->findChild<ConversationSourceView*>());
        auto* view = panel->findChild<ConversationSourceView*>();
        QTRY_COMPARE(view->identity().conversationId, std::string("host-thread"));
        auto* localHeader = view->findChild<QWidget*>("conversationSourceHeader");
        QVERIFY(localHeader);
        QCOMPARE(list->mapTo(panel, QPoint()).y(), localHeader->mapTo(panel, QPoint(0, localHeader->height())).y());
        auto* editor = view->findChild<ComposerTextEdit*>("conversationSourceComposer");
        auto* send = view->findChild<QPushButton*>("conversationSourceSend");
        QVERIFY(editor && send);
        if (qEnvironmentVariableIsSet("MAICHAT_HOST_SHELL_SAMPLE")) {
            QTRY_VERIFY(view->findChild<RemoteIMToolCardWidget*>());
            auto* card = view->findChild<RemoteIMToolCardWidget*>();
            card->disclosureButton()->click();
            QTest::qWait(120);
            if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".shell.png"));
            const auto fields = [&] { return card->presentation().fields; };
            QTRY_COMPARE(fields().value(ConversationToolField::Output).text, QString("/work/project\nmain\n"));
            QCOMPARE(fields().value(ConversationToolField::WorkingDirectory).text, QString("/work/project"));
            QVERIFY(!fields().value(ConversationToolField::Error).visible);
            auto* copy = card->findChild<QPushButton*>("hostShellCopy");
            QVERIFY(copy && copy->isVisible() && copy->isEnabled());
            if (QGuiApplication::platformName() == "offscreen") {
                copy->click();
                QCOMPARE(QApplication::clipboard()->text(),QString("git rev-parse --show-toplevel\ngit branch --show-current"));
            }
            auto* usage = view->findChild<QLabel*>("agentContextStatus");
            QTRY_VERIFY(usage && usage->text().contains("37.8K"));
            auto* more = view->findChild<QPushButton*>("conversationSourceMore");
            auto* picker = view->findChild<QPushButton*>("conversationPolicyPicker");
            auto* commands = view->findChild<QPushButton*>("connectorCommandButton");
            QVERIFY(more && more->isVisible() && more->isEnabled() && !usage->isVisible() && picker);
            QVERIFY(more->mapTo(view,more->rect().center()).x() > view->width() - UiZoom::s(76));
            QVERIFY(commands && commands->isVisible() && !commands->icon().isNull());
            bool captured = false;
            QTimer::singleShot(60, view, [&] {
                auto* popup = QApplication::activePopupWidget();
                if (!popup) return;
                const auto actions = popup->findChildren<QToolButton*>();
                // Permissions live under More and file changes are presented
                // by the tool card. Assert the actual remaining menu entries.
                QStringList offered;
                for (const auto* button : actions) offered << button->text().section(' ', 0, 0);
                const QStringList expected{"/status", "/goal",
                                           "/btw", "/interrupt", "/compact", "/clear", "/help"};
                captured = popup->objectName() == "connectorCommandPopup" && offered == expected;
                if (!shot.isEmpty()) captured &= popup->grab().save(shot + ".commands.png");
                popup->close();
            });
            commands->click();
            QVERIFY(captured);
            editor->setPlainText("/status");
            send->click();
            QTRY_VERIFY(view->findChild<QWidget*>("connectorCommandOutput"));
            auto* result = view->findChild<QWidget*>("connectorCommandOutput");
            QVERIFY(result && result->accessibleName().contains("37.8K") && editor->toPlainText().isEmpty());
            QVERIFY(result->window() == view->window() && !view->findChild<QDialog*>("connectorCommandResult"));
            const auto output = result->accessibleName();
            QVERIFY(output.startsWith("## OpenAI Codex"));
            QVERIFY(output.contains("**Model:** fixture"));
            QVERIFY(output.contains("**Permissions:** Ask"));
            QVERIFY(output.contains("**Thread name:** Fixture"));
            QVERIFY(output.contains("**Session:** host-thread"));
            QVERIFY(output.contains("**Context window:**"));
            QVERIFY(output.contains("**Agents.md:** AGENTS.md"));
            QVERIFY(output.contains("(v0.177.4)"));
            if (qEnvironmentVariableIsSet("MAICHAT_TEST_STATUS_ACCOUNT")) {
                QVERIFY(output.contains("**Account:** fixture@example.invalid (Pro)"));
                QVERIFY(output.contains("Weekly limit: 36% left"));
            } else {
                QVERIFY(!output.contains("**Account:**"));
            }
            QTest::qWait(120);
            if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".inline.png"));
            bool canceled = false;
            QTimer::singleShot(60, view, [&] {
                auto* confirmation = QApplication::activeModalWidget();
                if (!confirmation) return;
                canceled = confirmation->objectName() == "appMessageDialog";
                confirmation->close();
            });
            editor->setPlainText("/clear");
            send->click();
            QVERIFY(canceled && clearedRooms.isEmpty());
            QCOMPARE(view->identity().conversationId, std::string("host-thread"));
            // Open the same permission picker from the top-right header without consuming a draft.
            editor->setPlainText("Retained draft");
            more->click();
            QTRY_VERIFY(picker->isVisible() && picker->isEnabled());
            auto* mode = view->findChild<QPushButton*>("conversationModePicker");
            QTRY_VERIFY(mode && mode->isVisible() && mode->isEnabled());
            mode->click();
            QTRY_VERIFY(view->findChild<QPushButton*>("workModeOption-plan")->isVisible());
            if (!shot.isEmpty()) QVERIFY(mode->window()->grab().save(shot + ".mode.png"));
            picker->click();
            if (!shot.isEmpty()) QVERIFY(picker->window()->grab().save(shot + ".policy.png"));
            auto* full = view->findChild<QPushButton*>("conversationPolicyOption-full");
            QVERIFY(full && full->isVisible());
            full->click();
            QTRY_VERIFY(full->isChecked() && picker->isEnabled());
            QCOMPARE(editor->toPlainText(), QString("Retained draft"));
            editor->clear();
            card->disclosureButton()->click();
        }
        QVERIFY(!panel->findChild<QPushButton*>("hostCodexShare"));
        QVERIFY(!panel->findChild<QPushButton*>("hostCodexShareConfirm"));
        QTRY_COMPARE(sharedCatalog.size(),2);
        QString room;
        for (const auto& item : sharedCatalog)
            if (item.toObject()["title"].toString().contains("Fixture")) room = item.toObject()["id"].toString();
        QVERIFY(room.startsWith("hcx_") && !room.contains("host-thread"));
        QVERIFY(!window.findChild<DesktopCodexBackend*>());
        auto* attachImage = view->findChild<QPushButton*>("conversationSourceAttach");
        QVERIFY(!attachImage);
        auto* strip = view->findChild<QScrollArea*>("creatorImageStrip");
        QVERIFY(strip);
        if (QGuiApplication::platformName() == "offscreen") {
            QImage sample(96, 72, QImage::Format_RGB32);
            sample.fill(Qt::blue);
            QApplication::clipboard()->setImage(sample);
            editor->paste();
            QTRY_VERIFY(strip->isVisible() && send->isEnabled());
            if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".image.png"));
        }
        editor->setPlainText("test input");
        QTRY_VERIFY(send->isEnabled());
        send->click();
        QTRY_VERIFY(editor->toPlainText().isEmpty() && !strip->isVisible());
        // A pending approval belongs to its thread. It must not lock the
        // navigation rail or prevent starting another independent conversation.
        QVERIFY(list->isEnabled());
        QVERIFY(add->isEnabled());
        QTest::qWait(150);
        auto* retry = view->findChild<QPushButton*>("conversationLoadEarlier");
        QVERIFY(retry && !retry->isVisible());
        if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".live.png"));
        auto* reject = view->findChild<QPushButton*>("approvalRejectButton");
        QVERIFY(reject && reject->isVisible());
        auto* area = reject->parentWidget();
        while (area && !qobject_cast<QScrollArea*>(area)) area = area->parentWidget();
        auto* scroll = qobject_cast<QScrollArea*>(area);
        QVERIFY(scroll);
        auto* viewport = scroll->viewport();
        qInfo() << "approval geometry" << viewport->size() << scroll->widget()->size()
                << reject->mapTo(viewport, QPoint(0,0)) << reject->size()
                << scroll->horizontalScrollBar()->maximum() << scroll->verticalScrollBar()->maximum();
        QCOMPARE(scroll->horizontalScrollBar()->maximum(), 0);
        for (auto* button : scroll->findChildren<QPushButton*>()) {
            if (!button->isVisible()) continue;
            const QRect bounds(button->mapTo(viewport, QPoint()), button->size());
            QVERIFY(viewport->rect().contains(bounds));
            QCOMPARE(viewport->childAt(bounds.center()), button);
        }
        // Hold A on a permission, send B, refresh the catalog and switch
        // back. A's draft and approval must still belong to the original view.
        const auto hasIndicator = [list](int row, const QString& status) {
            auto* item = list->item(row);
            return item && item->data(Qt::AccessibleDescriptionRole) == status && !item->icon().isNull() &&
                   item->toolTip().contains(status) && !item->text().startsWith(status + " · ");
        };
        QTRY_VERIFY(hasIndicator(2, "等待审批"));
        editor->setPlainText("A draft");
        const auto clickThread = [list](int row) {
            QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(list->item(row + 2)).center());
        };
        clickThread(1);
        QTRY_VERIFY(!view->isVisible());
        ConversationSourceView* second = nullptr;
        for (auto* v : panel->findChildren<ConversationSourceView*>())
            if (v->isVisible()) second = v;
        QVERIFY(second && second != view);
        QCOMPARE(second->identity().conversationId, std::string("second-thread"));
        auto* next = second->findChild<ComposerTextEdit*>("conversationSourceComposer");
        QVERIFY(next && next->toPlainText().isEmpty());
        next->setPlainText("B input");
        auto* submit = second->findChild<QPushButton*>("conversationSourceSend");
        QTRY_VERIFY(submit->isEnabled());
        submit->click();
        QTRY_VERIFY(hasIndicator(3, "等待审批"));
        QTRY_VERIFY(next->toPlainText().isEmpty());
        QVERIFY(!reject->isVisible());
        if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".parallel.png"));
        contacts->click();
        connector->click();
        auto* retryCatalog = panel->findChild<QPushButton*>("hostCodexRetry");
        QTRY_VERIFY(retryCatalog && retryCatalog->isVisible());
        QCOMPARE(list->count(), 5);
        QVERIFY(sync.isShared(room));
        retryCatalog->click();
        QTRY_VERIFY(!retryCatalog->isVisible());
        clickThread(0);
        QTRY_VERIFY(view->isVisible() && reject->isVisible());
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        clickThread(1);
        QTRY_VERIFY(second->isVisible());
        // The connector reuses the visible Send button for Stop. The
        // hidden action with the same accessible name is not a click target.
        QTRY_VERIFY(submit->isVisible() && submit->isEnabled() && submit->property("cornerStop").toBool());
        QCOMPARE(submit->accessibleName(), QString("停止当前任务"));
        submit->click();
        QTRY_VERIFY(hasIndicator(3, "已停止"));
        QVERIFY(hasIndicator(2, "等待审批"));
        clickThread(0);
        QTRY_VERIFY(reject->isVisible());
        auto* approve = view->findChild<QPushButton*>("approvalApproveOnceButton");
        QVERIFY(approve && approve->isEnabled());
        approve->click();
        QTRY_VERIFY(hasIndicator(2, "已完成"));
        QVERIFY(hasIndicator(3, "已停止"));
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".finished.png"));
        QCOMPARE(sharedCatalog.size(),2);
        QVERIFY(sync.isShared(room));
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        // A phone requests a connector thread, not an embedded one. It
        // receives the newly published room without changing the active editor.
        sync.acceptDevices({QJsonObject{{"device_slot","ios_phone"},{"device_id","owned-phone"},
                                       {"login_session_id","owned-mobile"},{"online",true}}});
        const QJsonObject create{{"kind","command"},{"session_id","session_lifecycle"},{"id",11},
            {"from_slot","ios_phone"},{"from_login_session_id","owned-mobile"},{"client_message_id","create-phone"},
            {"payload",QJsonObject{{"action","session_create"},{"backend","host-codex"}}}};
        // A request from another device requires local consent once.
        bool consented = false;
        QTimer consent;
        connect(&consent,&QTimer::timeout,panel,[&] {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != "appMessageDialog") return;
            consented = true;
            dialog->accept();
        });
        consent.start(25);
        sync.acceptInbox({create});
        QTRY_VERIFY_WITH_TIMEOUT(!createResult.isEmpty(),5000);
        QVERIFY(consented);
        consent.stop();
        QVERIFY2(createResult["ok"].toBool(),qPrintable(createResult["error"].toString()));
        const auto phoneRoom = createResult["session_id"].toString();
        QVERIFY(phoneRoom.startsWith("hcx_") && sync.isShared(phoneRoom));
        QCOMPARE(sharedCatalog.size(),3);
        QCOMPARE(list->count(), 6);
        auto repeat = create;
        repeat["id"] = 12;
        createResult = {};
        sync.acceptInbox({repeat});
        QTRY_COMPARE(createResult["session_id"].toString(), phoneRoom);
        QCOMPARE(list->count(), 6);
        QCOMPARE(editor->toPlainText(),QString("A draft"));
        QVERIFY(view->isVisible());
        contacts->click();
        connector->click();
        QTest::qWait(150);
        QCOMPARE(list->count(), 6);
        QVERIFY(sync.isShared(phoneRoom));
        sync.acceptCatalog({remote});
        QTRY_COMPARE(list->count(), 8);
        QCOMPARE(list->item(6)->data(Qt::UserRole + 5).toInt(), 1);
        QVERIFY(list->item(6)->data(Qt::UserRole + 6).toBool());
        QCOMPARE(list->item(7)->text(), QString("Project"));
        if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".devices.png"));
        const auto draftImage = window.grab().toImage();
        clickRow(6);
        QCOMPARE(list->count(), 7);
        clickRow(6);
        clickRow(7);
        QTRY_VERIFY(!view->isVisible());
        if (QGuiApplication::platformName() == "offscreen") {
            auto* remoteEdit = panel->findChild<QTextEdit*>("remoteAgentComposer");
            QVERIFY(remoteEdit && remoteEdit->isVisible());
            QApplication::clipboard()->setImage(draftImage);
            remoteEdit->paste();
            const auto ready = [panel] {
                for (auto* preview : panel->findChildren<QLabel*>("draftImageThumbnail"))
                    if (preview->isVisible() && !preview->pixmap().isNull()) return true;
                return false;
            };
            QTRY_VERIFY(ready());
            if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".remote-draft.png"));
            for (auto* remove : panel->findChildren<QPushButton*>("removeDraftImage"))
                if (remove->isVisible()) remove->click();
            QTRY_VERIFY(!ready());
        }
        clickThread(0);
        QTRY_VERIFY(view->isVisible());
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        contacts->click();
        connector->click();
        QCOMPARE(view->identity().conversationId, std::string("host-thread"));
        // A same-account Windows viewer addresses the opaque grant. The
        // owner must reset the bound CLI history without recreating the room.
        sync.acceptDevices({remote});
        const auto command = [&](const QString& name, int serial, const QString& login, QString argument = {}) {
            const auto request = QUuid::createUuid().toString(QUuid::WithoutBraces);
            sync.acceptInbox({QJsonObject{{"kind","command"}, {"session_id",room}, {"id",serial},
                {"from_slot","windows"}, {"from_login_session_id",login}, {"client_message_id",request},
                {"payload", QJsonObject{{"action","connector_command"}, {"name",name},
                                        {"argument",argument}, {"requestId",request}}}}});
            return request;
        };
        // Replace the requesting login while the first quota request is in
        // flight. Wait for a second round trip instead of a fixed sleep.
        const auto stale = command("status", 20, "pc-login");
        auto replaced = remote;
        replaced["login_session_id"] = "new-pc-login";
        sync.acceptDevices({replaced});
        const auto check = command("status", 21, "new-pc-login");
        QTRY_VERIFY(connectorResults.contains(check));
        const auto report = connectorResults[check]["text"].toString();
        QVERIFY(report.contains("**Model:** fixture"));
        // Explicit same-account status uses the same host data on the phone.
        // Changing the provider must not borrow the local OpenAI subscription.
        if (qEnvironmentVariableIsSet("MAICHAT_TEST_STATUS_ACCOUNT")) {
            QVERIFY(!connectorResults.contains(stale));
            QVERIFY(report.contains("**Usage:** https://chatgpt.com/settings/usage"));
            QVERIFY(report.contains("**Account:** fixture@example.invalid (Pro)"));
            QVERIFY(report.contains("### Limits") && report.contains("Weekly limit: 36% left"));
        } else {
            QVERIFY(!report.contains("**Account:**") && !report.contains("### Limits"));
        }
        if (!shot.isEmpty()) {
            // Replay only this synthetic peer's report in the mobile fixture.
            QSaveFile sample(shot + ".owner-status.json");
            QVERIFY(sample.open(QIODevice::WriteOnly));
            const auto bytes = QJsonDocument(connectorResults[check]).toJson(QJsonDocument::Compact);
            QCOMPARE(sample.write(bytes), bytes.size());
            QVERIFY(sample.commit());
        }
        const auto rename = command("rename", 22, "new-pc-login", "Remote notes");
        QTRY_VERIFY(connectorResults.contains(rename));
        QVERIFY(connectorResults[rename]["ok"].toBool());
        QTRY_VERIFY(QString::fromUtf8(QJsonDocument(sharedCatalog).toJson()).contains("Codex · Remote notes"));
        QVERIFY(sync.isShared(room));
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        const auto clear = command("clear", 23, "new-pc-login");
        QTRY_VERIFY(connectorResults.contains(clear));
        QVERIFY(connectorResults[clear]["cleared"].toBool());
        QCOMPARE(clearedRooms.count(room), 1);
        QVERIFY(sync.isShared(room));
        QCOMPARE(view->identity().conversationId, std::string("host-thread"));
        QCOMPARE(editor->toPlainText(),QString("A draft"));
        QTRY_COMPARE(view->findChild<MarkdownView*>()->itemCount(), 0);
        // Cancel first, then remove only the selected managed thread. The
        // fixture deliberately keeps a stale catalog entry on the next refresh.
        const auto deleteLocal = [&](bool confirm) {
            bool handled = false;
            QObject lifetime;
            QTimer::singleShot(60, &lifetime, [&] {
                QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget(), 1000);
                auto* popup = QApplication::activePopupWidget();
                const auto buttons = popup->findChildren<QToolButton*>();
                if (buttons.size() != 2 || !buttons.last()->text().contains("删除")) return popup->hide();
                buttons.last()->click();
                QTimer::singleShot(60, &lifetime, [&] {
                    QTRY_VERIFY_WITH_TIMEOUT(QApplication::activeModalWidget(), 1000);
                    auto* dialog = QApplication::activeModalWidget();
                    auto* button = dialog->findChild<QPushButton*>(confirm ? "appMessageDanger" : "appMessageCancel");
                    if (!button) return void(dialog->close());
                    if (!shot.isEmpty()) dialog->grab().save(shot + ".delete.png");
                    handled = true;
                    button->click();
                });
            });
            QTimer::singleShot(3000, &lifetime, [] {
                if (auto* popup = QApplication::activePopupWidget()) popup->close();
                if (auto* dialog = QApplication::activeModalWidget()) dialog->close();
            });
            auto* row = list->currentItem();
            if (!row || row->data(Qt::UserRole + 10) != "host-thread") return false;
            list->viewport()->customContextMenuRequested(list->visualItemRect(row).center());
            return handled;
        };
        QTRY_VERIFY(list->currentItem() && list->currentItem()->data(Qt::UserRole + 10) == "host-thread");
        QVERIFY(deleteLocal(false));
        QVERIFY(sync.isShared(room));
        QCOMPARE(editor->toPlainText(), QString("A draft"));
        QVERIFY(deleteLocal(true));
        QTRY_VERIFY(!sync.isShared(room));
        contacts->click();
        connector->click();
        QTest::qWait(250);
        for (int i = 0; i < list->count(); ++i)
            QVERIFY(list->item(i)->data(Qt::UserRole + 10) != "host-thread");
        add->click();
        disconnectCard(panel, "hostCodexConnect");
        QTRY_VERIFY(start->isVisible() && !mark->property("online").toBool());
        repeat["id"] = 13;
        repeat["client_message_id"] = "disconnected-create";
        createResult = {};
        sync.acceptInbox({repeat});
        QTRY_VERIFY(!createResult.isEmpty());
        QVERIFY(!createResult["ok"].toBool());
        window.prepareForAccountDisconnect([] {});
        QTRY_VERIFY(!window.findChild<QWidget*>("hostCodexPage"));
        QVERIFY(!sync.isShared(room));
        QTRY_VERIFY_WITH_TIMEOUT(QCoreApplication::instance()->findChildren<QProcess*>().empty(),5000);
        return;
    }
    QCOMPARE(start->text(), QString("连接"));
    contacts->click();
    QVERIFY(!connector->property("selected").toBool());
    QVERIFY(!panel->isVisible());
    connector->click();
    QCOMPARE(window.findChildren<QWidget*>("hostCodexPage").size(), 1);
    QVERIFY(!window.findChild<DesktopCodexBackend*>());
}

void MainWindowLayoutTest::desktopOnlyOpensNativeThreads() {
    // Exercise the production loader with the actual packaged library and helper.
    // The owned account never submits a turn or obtains a supplier credential.
    if (!qEnvironmentVariableIsSet("MAICHAT_TEST_PACKAGED_CREATOR")) QSKIP("Requires packaged layout");
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto root = accountAgentDirectory(owner);
    QVERIFY(!root.isEmpty() && !QFileInfo::exists(root));
    const auto cleanup = qScopeGuard([root] {
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(root) || QDir(root).removeRecursively(), 5000);
    });
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("cloud-fixture"); });
    window.setAccountModelCredentialAcquirer([](const QString&, const std::atomic<bool>&) { return false; });
    window.resize(1160, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // The production connection prepares the owner while the IM tab is
    // still selected. Directory publication cannot depend on opening Creator.
    int published = -1;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/presence") published = body.value("sessions").toArray().size();
            done({{"login_session_id", "owned-login"}}, {});
        }, [] { return nullptr; }, nullptr, "owned-device", "Owned Mac");
    window.setSessionSyncCoordinator(&sync);
    sync.start();
    window.prepareDesktopSessionSync();
    sync.connectionReady();
    QTRY_COMPARE_WITH_TIMEOUT(published, 0, 15000);
    window.findChild<QPushButton*>("agentNavButton")->click();
    auto* backend = window.findChild<DesktopCodexBackend*>();
    auto* source = window.findChild<ConversationSourceView*>();
    QVERIFY(backend && source);
    QTRY_VERIFY_WITH_TIMEOUT(backend->isReady(), 15000);
    QVERIFY(source->identity().conversationId.empty());
    const auto startCapture = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR");
    const auto canvas = window.grab().toImage();
    QVERIFY(canvas.save(startCapture + ".empty.png"));
    // Grab the parent too. A standalone grab can miss the sidebar showing
    // through the transparent strip outside the editor's rounded border.
    auto* split = source->findChild<QSplitter*>("conversationSourceSplitter");
    QVERIFY(split && split->count() == 2);
    auto* composer = split->widget(1);
    const auto sample = [&](QWidget* widget, QPoint point) {
        return canvas.pixelColor(widget->mapTo(&window, point) * canvas.devicePixelRatio());
    };
    const auto paper = UiPalette::resolveColor(QColor("#ffffff"));
    QCOMPARE(sample(composer, QPoint(3, composer->height() / 2)), paper);
    QCOMPARE(sample(composer, QPoint(composer->width() - 3, composer->height() / 2)), paper);
    QCOMPARE(sample(composer, QPoint(composer->width() / 2, composer->height() - 3)), paper);
    QCOMPARE(sample(split->handle(1), split->handle(1)->rect().center()), paper);
    QVERIFY(source->isVisible());
    QTRY_VERIFY(source->findChild<QWidget*>("agentWelcomeView") &&
                source->findChild<QWidget*>("agentWelcomeView")->isVisible());
    auto* create = window.findChild<QPushButton*>("agentLocalCreateSessionButton");
    QVERIFY(create && create->isVisible());
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    const auto newSession = [&](const QString& vendor, const QString& id) {
        if (!source->identity().conversationId.empty()) {
            // Drive the Qt directory picker in this isolated test. The Cocoa
            // system panel runs a separate modal loop that blocks the timer.
            const bool previous = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
            QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
            const auto restore = qScopeGuard([previous] {
                QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, previous);
            });
            QTimer::singleShot(0, &window, [&] {
                auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                // Directory 模式下打开目标目录即可。再次 selectFile(绝对路径)
                // 会把当前目录切到父目录，文件模型尚未就绪时选中项仍为空。
                dialog->setDirectory(folder.path());
                const auto chosen = dialog->selectedFiles().value(0);
                static_cast<QDialog*>(dialog)->accept();
                QCOMPARE(QFileInfo(chosen).canonicalFilePath(), QFileInfo(folder.path()).canonicalFilePath());
            });
            create->click();
        }
        QVERIFY(source->identity().conversationId.empty());
        auto* more = source->findChild<QPushButton*>("conversationSourceMore");
        auto* picker = source->findChild<QPushButton*>("conversationModelPicker");
        QVERIFY(more && more->isVisible() && more->isEnabled() && picker);
        more->click();
        auto* provider = source->findChild<QPushButton*>("conversationProviderPicker");
        QVERIFY(provider && provider->isVisible());
        provider->click();
        auto* group = source->findChild<QPushButton*>("conversationProviderOption-" + vendor);
        QVERIFY(group && group->isVisible());
        group->click();
        auto* model = source->findChild<QPushButton*>("conversationModelOption-" + id);
        QVERIFY(model && model->isVisible());
        model->click();
    };
    newSession("OpenAI", "gpt-6.1-sol");
    QTRY_VERIFY_WITH_TIMEOUT(!source->identity().conversationId.empty(), 15000);
    const auto first = source->identity();
    QCOMPARE(first.backendId, std::string("codex"));
    QCOMPARE(first.accountId, owner.toStdString());
    auto* editor = source->findChild<QTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    auto* policy = source->findChild<QPushButton*>("conversationPolicyPicker");
    auto* more = source->findChild<QPushButton*>("conversationSourceMore");
    auto* full = source->findChild<QPushButton*>("conversationPolicyOption-full");
    auto* assisted = source->findChild<QPushButton*>("conversationPolicyOption-assisted");
    auto* ask = source->findChild<QPushButton*>("conversationPolicyOption-ask");
    QVERIFY(policy && more && full && assisted && ask);
    QTRY_VERIFY_WITH_TIMEOUT(policy->isEnabled() && ask->isChecked(), 10000);
    auto* provider = source->findChild<QPushButton*>("conversationProviderPicker");
    auto* primary = source->findChild<QPushButton*>("conversationModelPicker");
    auto* effort = source->findChild<QPushButton*>("conversationEffortPicker");
    auto* clear = source->findChild<QPushButton*>("agentClearConversation");
    QVERIFY(provider && primary && effort && clear);
    QTRY_VERIFY(provider->isEnabled());
    editor->setPlainText("draft while browsing");
    more->click();
    for (auto* row : {provider, primary, effort, policy, clear}) QVERIFY(row->isVisible());
    QVERIFY(!clear->isEnabled());
    provider->click();
    auto* other = source->findChild<QPushButton*>("conversationProviderOption-DeepSeek");
    QVERIFY(other && other->isVisible());
    QVERIFY(other->window()->grab().save(startCapture + ".providers.png"));
    other->click();
    auto* alternate = source->findChild<QPushButton*>("conversationModelOption-deepseek-flash");
    QVERIFY(alternate && alternate->isVisible() && alternate->text().contains(QStringLiteral("新对话")));
    QVERIFY(!effort->isEnabled());
    alternate->window()->close();
    more->click();
    QCOMPARE(source->identity().conversationId, first.conversationId);
    QCOMPARE(editor->toPlainText(), QStringLiteral("draft while browsing"));
    QCOMPARE(primary->property("selectedValue").toString(), QString("gpt-6.1-sol"));
    QVERIFY(effort->isEnabled());
    primary->click();
    QVERIFY(!alternate->isVisible());
    QVERIFY(source->findChild<QPushButton*>("conversationModelOption-gpt-6.1-sol")->isVisible());
    policy->click();
    QVERIFY(full->isVisible());
    QVERIFY(!source->findChild<QWidget*>("conversationPolicyConfirm"));
    const auto path = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR");
    QVERIFY(full->window()->grab().save(path + ".permission.png"));
    full->click();
    QTRY_VERIFY_WITH_TIMEOUT(full->isChecked() && policy->isEnabled(), 10000);
    // Exercise the real embedded session_control receipt without submitting a turn.
    editor->setPlainText("/status");
    auto* sendStatus = source->findChild<QPushButton*>("conversationSourceSend");
    QVERIFY(sendStatus);
    sendStatus->click();
    QTRY_VERIFY_WITH_TIMEOUT(source->findChild<QWidget*>("connectorCommandOutput"), 10000);
    const auto output = source->findChild<QWidget*>("connectorCommandOutput")->accessibleName();
    QTest::qWait(120);
    QVERIFY(window.grab().save(path + ".status.png"));
    QVERIFY(output.startsWith("## OpenAI Codex"));
    QVERIFY(output.contains("**Model:** GPT-6.1-Sol"));
    QVERIFY(output.contains("**Model provider:** openai"));
    QVERIFY(output.contains("**Permissions:** Full Access"));
    QVERIFY(output.contains("**Session:** " + QString::fromStdString(first.conversationId)));
    QVERIFY(output.contains("**Context window:**"));
    QVERIFY(!output.contains("full_access") && !output.contains("cloud-fixture"));
    QVERIFY(!output.contains("**Account:**") && !output.contains("**Limits**"));

    more->click();
    policy->click();
    assisted->click();
    QTRY_VERIFY_WITH_TIMEOUT(assisted->isChecked() && policy->isEnabled(), 10000);
    editor->setPlainText("owned draft");
    newSession("DeepSeek", "deepseek-flash");
    QTRY_VERIFY_WITH_TIMEOUT(!source->identity().conversationId.empty() &&
                             source->identity().conversationId != first.conversationId, 15000);
    const auto second = QString::fromStdString(source->identity().conversationId);
    QCOMPARE(QFileInfo(backend->workspaceFor(second)).canonicalFilePath(), QFileInfo(folder.path()).canonicalFilePath());
    QVERIFY(editor->toPlainText().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(policy->isEnabled() && ask->isChecked(), 10000);
    // Changing providers must update the model choices in the header.
    auto* title = source->findChild<QLabel*>("agentModelProvider");
    QVERIFY(title);
    QTRY_COMPARE(title->text(), QString("DeepSeek"));
    source->findChild<QPushButton*>("conversationSourceMore")->click();
    auto* modelPicker = source->findChild<QPushButton*>("conversationModelPicker");
    QTRY_VERIFY(modelPicker && modelPicker->isVisible() && modelPicker->isEnabled());
    modelPicker->click();
    QTest::qWait(120);
    QVERIFY(modelPicker->window()->grab().save(path + ".models.png"));
    modelPicker->window()->hide();
    auto* rows = window.findChild<QListWidget*>("agentSessionEntries");
    QVERIFY(rows);
    QTRY_COMPARE_WITH_TIMEOUT(rows->count(), 3, 10000);
    for (int index = 1; index < rows->count(); ++index) {
        if (rows->item(index)->data(Qt::UserRole + 10).toString().toStdString() == first.conversationId)
            QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier, rows->visualItemRect(rows->item(index)).center());
    }
    QTRY_COMPARE_WITH_TIMEOUT(source->identity().conversationId, first.conversationId, 15000);
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned draft"));
    QTRY_COMPARE_WITH_TIMEOUT(published, 2, 5000);
    window.setSessionSyncCoordinator(nullptr);
    QTRY_VERIFY_WITH_TIMEOUT(policy->isEnabled() && assisted->isChecked(), 10000);
    QVERIFY(!window.findChild<AgentController*>());
    QVERIFY(!QFileInfo::exists(agentDatabasePath(owner)));
    const auto capture = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR");
    QVERIFY(window.grab().save(capture));
    // Operate only on the inactive owned thread. Neither action can replace the active draft.
    QVERIFY(backend->manageSession(second, "rename", "owned updated title"));
    const auto renamed = [&] {
        for (const auto& session : backend->sessions())
            if (session.id == second.toStdString() && session.title == "owned updated title") return true;
        return false;
    };
    QTRY_VERIFY_WITH_TIMEOUT(renamed(), 4000);
    QVERIFY(backend->manageSession(second, "delete"));
    QTRY_COMPARE_WITH_TIMEOUT(rows->count(), 2, 4000);
    QCOMPARE(source->identity().conversationId, first.conversationId);
    QCOMPARE(editor->toPlainText(), QString("owned draft"));
    QVERIFY(QFileInfo(folder.path()).isDir());
}

void MainWindowLayoutTest::codexCreationMenuUsesTheSharedCatalogAndCanCancel() {
    const QString owner = QStringLiteral("codex-menu-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto dataRoot = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(owner.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto ownedRoot = QDir(dataRoot).filePath(QStringLiteral("Agent/Accounts/%1").arg(hash));
    QVERIFY(!QFileInfo::exists(ownedRoot));
    const auto cleanup = qScopeGuard([dataRoot, ownedRoot, hash] {
        if (!QFileInfo::exists(ownedRoot)) return;
        const auto canonical = QFileInfo(ownedRoot).canonicalFilePath();
        QVERIFY(canonical == QDir(dataRoot).canonicalPath() + QStringLiteral("/Agent/Accounts/") + hash);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(canonical) || QDir(canonical).removeRecursively(),3000);
    });
    RemoteIMApplication app(owner,std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    QVERIFY(!window.findChild<QPushButton*>(QStringLiteral("agentCodexCreateSessionButton")));
    auto* create = window.findChild<QPushButton*>(QStringLiteral("agentLocalCreateSessionButton"));
    QVERIFY(create);
    window.resize(1160, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.findChild<QPushButton*>("agentNavButton")->click();
    auto* source = window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel"));
    QVERIFY(source && source->isVisible());
    auto* editor = source->findChild<ComposerTextEdit*>("conversationSourceComposer");
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("owned blank draft"));
    auto* more = source->findChild<QPushButton*>("conversationSourceMore");
    auto* picker = source->findChild<QPushButton*>("conversationModelPicker");
    QVERIFY(more && more->isEnabled() && picker);
    more->click();
    auto* provider = source->findChild<QPushButton*>("conversationProviderPicker");
    QVERIFY(provider && provider->isVisible());
    provider->click();
    auto* openai = source->findChild<QPushButton*>("conversationProviderOption-OpenAI");
    QVERIFY(openai && openai->isVisible());
    openai->click();
    QVERIFY(source->isDraft());
    QCOMPARE(picker->property("selectedValue").toString(), QString("deepseek-flash"));
    auto* popup = QApplication::activePopupWidget();
    QVERIFY(popup);
    QCOMPARE(popup->objectName(), QStringLiteral("conversationSourceActions"));
    QVERIFY(popup->geometry().left() > create->mapToGlobal(QPoint()).x());
    QStringList offered;
    for (auto* button : popup->findChildren<QPushButton*>()) {
        const auto prefix = QStringLiteral("conversationModelOption-");
        if (!button->objectName().startsWith(prefix)) continue;
        const auto id = button->objectName().mid(prefix.size());
        offered.append(id);
        QCOMPARE(button->isVisible(), DesktopAccountModelClient::providerTitle(id) == "OpenAI");
    }
    QCOMPARE(offered, DesktopAccountModelClient::supportedModels());
    for (const auto* id : {"gpt-6.3-astra", "gpt-6.2-astra", "gpt-6.2-sol",
                           "gpt-6.1-sol", "gpt-6.1-terra", "gpt-6-luna"})
        QCOMPARE(offered.count(QString::fromLatin1(id)), 1);
    for (const auto& id : offered) QVERIFY(!id.startsWith("local:") && !id.endsWith(":free"));
    if (const auto capture = qEnvironmentVariable("MAICHAT_TEST_PACKAGED_CREATOR"); !capture.isEmpty())
        QVERIFY(popup->grab().save(capture + ".models.png"));
    popup->close();
    // 此用例向 Qt 文件对话框发送取消。系统文件面板由独立的事件循环接管，
    // 只在本次点击期间使用可由测试驱动的 Qt 对话框。
    const bool nativeDisabled = QApplication::testAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    const auto restoreDialogs = qScopeGuard([nativeDisabled] {
        QApplication::setAttribute(Qt::AA_DontUseNativeDialogs, nativeDisabled);
    });
    QTimer::singleShot(0, &window, [] {
        auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
        if (dialog) dialog->reject();
        else if (auto* old = QApplication::activePopupWidget()) old->close();
        QVERIFY(dialog);
    });
    create->click();
    QCOMPARE(editor->toPlainText(), QStringLiteral("owned blank draft"));
    QVERIFY(source->identity().conversationId.empty());
    QVERIFY(!window.findChild<AgentController*>());
    // Cancel must preserve the one existing Creator view and its draft.
    QCOMPARE(window.findChildren<ConversationSourceView*>(QStringLiteral("codexConversationPanel")),
             QList<ConversationSourceView*>{source});
    auto* list = window.findChild<AgentSessionList*>();
    QVERIFY(list);
    list->setCodexSessions({{"thread-one", "first", "model"}, {"thread-two", "second", "model"}});
    auto* rows = list->findChild<QListWidget*>();
    QVERIFY(rows);
    QCOMPARE(rows->count(), 3);
    QCOMPARE(rows->item(0)->data(Qt::UserRole + 3).toString(), QStringLiteral("local"));
    QCOMPARE(rows->item(0)->data(Qt::UserRole + 5).toInt(), 2);
    QCOMPARE(rows->item(1)->data(Qt::UserRole + 10).toString(), QStringLiteral("thread-one"));

}

void MainWindowLayoutTest::sourcePageSurvivesUnrelatedRegistrarRefresh() {
    const QString owner = QStringLiteral("source-registrar-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto dataRoot = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(owner.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto ownedRoot = QDir(dataRoot).filePath(QStringLiteral("Agent/Accounts/%1").arg(hash));
    QVERIFY(!QFileInfo::exists(ownedRoot));
    const auto cleanup = qScopeGuard([dataRoot, ownedRoot, hash] {
        if (!QFileInfo::exists(ownedRoot)) return;
        const auto canonical = QFileInfo(ownedRoot).canonicalFilePath();
        QVERIFY(canonical == QDir(dataRoot).canonicalPath() + QStringLiteral("/Agent/Accounts/") + hash);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(canonical) || QDir(canonical).removeRecursively(), 3000);
    });
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    auto* view = window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel"));
    QVERIFY(view);
    auto source = std::make_shared<OwnedProtocolPageSource>();
    view->setSource(source, {"codex", owner.toStdString(), "owned-original-thread"});
    auto* stack = qobject_cast<QStackedWidget*>(view->parentWidget());
    QVERIFY(stack);
    stack->setCurrentWidget(view);
    auto* editor = view->findChild<ComposerTextEdit*>(QStringLiteral("conversationSourceComposer"));
    QVERIFY(editor);
    editor->setPlainText(QStringLiteral("Owned retained draft"));
    source->body("Owned before refresh");
    QTRY_VERIFY(view->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView")));
    QPointer<MarkdownLabel> body = view->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    window.setMediaServiceAccessProvider([] { return QPair<QString, QString>{}; });
    QCOMPARE(window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel")), view);
    QCOMPARE(source->closes, 0);
    QCOMPARE(editor->toPlainText(), QStringLiteral("Owned retained draft"));
    QVERIFY(body);
    source->body("Owned after refresh");
    QTRY_COMPARE(body->markdown(), QStringLiteral("Owned after refresh"));
    QCOMPARE(qobject_cast<QStackedWidget*>(view->parentWidget())->currentWidget(), view);
}
void MainWindowLayoutTest::registrarRefreshDiscardsADifferentAccountSourcePage() {
    const QString owner = QStringLiteral("source-account-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const auto dataRoot = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = QString::fromLatin1(QCryptographicHash::hash(owner.toUtf8(), QCryptographicHash::Sha256).toHex());
    const auto ownedRoot = QDir(dataRoot).filePath(QStringLiteral("Agent/Accounts/%1").arg(hash));
    QVERIFY(!QFileInfo::exists(ownedRoot));
    const auto cleanup = qScopeGuard([dataRoot, ownedRoot, hash] {
        if (!QFileInfo::exists(ownedRoot)) return;
        const auto canonical = QFileInfo(ownedRoot).canonicalFilePath();
        QVERIFY(canonical == QDir(dataRoot).canonicalPath() + QStringLiteral("/Agent/Accounts/") + hash);
        QTRY_VERIFY_WITH_TIMEOUT(!QFileInfo::exists(canonical) || QDir(canonical).removeRecursively(), 3000);
    });
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    QPointer<ConversationSourceView> old =
        window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel"));
    QVERIFY(old);
    auto source = std::make_shared<OwnedProtocolPageSource>();
    old->setSource(source, {"codex", "different-owned-account", "owned-original-thread"});
    window.setMediaServiceAccessProvider([] { return QPair<QString, QString>{}; });
    QVERIFY(!old);
    QCOMPARE(source->closes, 1);
    auto* current = window.findChild<ConversationSourceView*>(QStringLiteral("codexConversationPanel"));
    QVERIFY(current);
    QVERIFY(current->identity().accountId.empty());
    QVERIFY(!current->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView")));
}

void MainWindowLayoutTest::localSessionCreationLivesInTheDeviceHeader_data() {
    QTest::addColumn<qreal>("zoom");
    for (const qreal zoom : {0.8, 1.0, 1.5, 2.0})
        QTest::newRow(qPrintable(QString::number(zoom))) << zoom;
}

void MainWindowLayoutTest::localSessionCreationLivesInTheDeviceHeader() {
    QFETCH(qreal, zoom);
    struct RestoreZoom {
        qreal previous = UiZoom::factor();
        ~RestoreZoom() { UiZoom::setFactor(previous); }
    } restore;
    UiZoom::setFactor(zoom);
    AgentController controller(AgentController::ModelConfig{}, QString());
    QTemporaryDir workspace;
    QVERIFY(workspace.isValid());
    AgentSessionList sidebar(controller);
    sidebar.resize(UiZoom::s(320), UiZoom::s(350));
    sidebar.refresh();
    sidebar.show();
    QVERIFY(QTest::qWaitForWindowExposed(&sidebar));
    auto* rows = sidebar.findChild<QListWidget*>();
    auto* create = sidebar.findChild<QPushButton*>(QStringLiteral("agentLocalCreateSessionButton"));
    QVERIFY(rows && create);
    // There is one list, with no detached full-width new-conversation row above it.
    QVERIFY(!sidebar.findChild<QPushButton*>(QStringLiteral("agentCodexCreateSessionButton")));
    QCOMPARE(create->parentWidget(), rows->viewport());
    auto* divider = sidebar.findChild<QWidget*>(QStringLiteral("agentSessionHeaderDivider"));
    auto* toolbar = sidebar.findChild<QWidget*>(QStringLiteral("agentSessionToolbar"));
    QVERIFY(toolbar && divider);
    QVERIFY(toolbar->findChildren<QLabel*>().isEmpty());
    QCOMPARE(rows->geometry().top(), UiZoom::s(54));
    QCOMPARE(divider->geometry().bottom() + 1, rows->geometry().top());
    QCOMPARE(divider->height(), UiZoom::s(1));
    QCOMPARE(rows->item(0)->data(Qt::UserRole + 3).toString(), QStringLiteral("local"));
    QCOMPARE(rows->item(0)->data(Qt::UserRole + 5).toInt(), 0);
    QCOMPARE(create->text(), QStringLiteral("+"));
    QVERIFY(!create->accessibleName().isEmpty());
    QVERIFY(!create->toolTip().isEmpty());
    const auto verifyPosition = [&] {
        const QRect header = rows->visualItemRect(rows->item(0));
        const QRect card = header.adjusted(UiZoom::s(7), UiZoom::s(3), -UiZoom::s(7), -UiZoom::s(3));
        const QRect expected(card.right() - UiZoom::s(110), card.center().y() - UiZoom::s(13),
                             UiZoom::s(24), UiZoom::s(27));
        QCOMPARE(create->geometry(), expected);
        QVERIFY(header.contains(create->geometry()));
        QVERIFY(create->isVisible());
    };
    verifyPosition();
    QSignalSpy localRequests(&sidebar, &AgentSessionList::newSessionRequested);
    QSignalSpy remoteRequests(&sidebar, &AgentSessionList::remoteCreateRequested);
    QTest::mouseClick(create, Qt::LeftButton);
    QCOMPARE(localRequests.count(), 1);
    QCOMPARE(remoteRequests.count(), 0);
    QVERIFY(!rows->item(0)->data(Qt::UserRole + 8).toBool());
    create->setFocus();
    QTest::keyClick(create, Qt::Key_Space);
    QCOMPARE(localRequests.count(), 2);

    // New local sessions, collapse/expand and catalog refresh reuse the header action.
    const QString id = controller.createSession(workspace.path());
    QVERIFY(!id.isEmpty());
    QPointer<QPushButton> original(create);
    sidebar.refresh();
    QCOMPARE(sidebar.findChild<QPushButton*>(QStringLiteral("agentLocalCreateSessionButton")), original.data());
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier,
                      rows->visualItemRect(rows->item(0)).topLeft() + QPoint(UiZoom::s(35), UiZoom::s(21)));
    QVERIFY(rows->item(0)->data(Qt::UserRole + 8).toBool());
    QTest::mouseClick(create, Qt::LeftButton);
    QCOMPARE(localRequests.count(), 3);
    QVERIFY(rows->item(0)->data(Qt::UserRole + 8).toBool());
    verifyPosition();
    sidebar.resize(UiZoom::s(400), UiZoom::s(350));
    QCoreApplication::processEvents();
    verifyPosition();

    const QJsonObject remote{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_id"), QStringLiteral("header-test-phone")},
                             {QStringLiteral("device_name"), QStringLiteral("iPhone")},
                             {QStringLiteral("online"), true}};
    sidebar.setRemoteDevices(QJsonArray{remote});
    QListWidgetItem* remoteHeader = nullptr;
    for (int row = 0; row < rows->count(); ++row)
        if (rows->item(row)->data(Qt::UserRole + 7).toBool()) remoteHeader = rows->item(row);
    QVERIFY(remoteHeader);
    const QRect remoteCard = rows->visualItemRect(remoteHeader).adjusted(
        UiZoom::s(7), UiZoom::s(3), -UiZoom::s(7), -UiZoom::s(3));
    const QPoint remotePlus(remoteCard.right() - UiZoom::s(110) + UiZoom::s(12), remoteCard.center().y());
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier, remotePlus);
    QCOMPARE(remoteRequests.count(), 1);
    QCOMPARE(localRequests.count(), 3);
    QVERIFY(!remoteHeader->data(Qt::UserRole + 8).toBool());
    // A scrolled-out local header must not leave its floating action over remote rows.
    for (int index = 0; index < 12; ++index) QVERIFY(!controller.createSession(workspace.path()).isEmpty());
    QTest::mouseClick(rows->viewport(), Qt::LeftButton, Qt::NoModifier,
                      rows->visualItemRect(rows->item(0)).topLeft() + QPoint(UiZoom::s(35), UiZoom::s(21)));
    QVERIFY(!rows->item(0)->data(Qt::UserRole + 8).toBool());
    sidebar.refresh();
    rows->verticalScrollBar()->setValue(rows->verticalScrollBar()->maximum());
    QTRY_VERIFY(!create->isVisible());
    rows->verticalScrollBar()->setValue(0);
    QTRY_VERIFY(create->isVisible());
    verifyPosition();
    QCOMPARE(localRequests.count(), 3);
    QCOMPARE(remoteRequests.count(), 1);
    const QString output = qEnvironmentVariable("MAICHAT_SESSION_HEADER_CAPTURE_DIR");
    if (!output.isEmpty()) {
        QVERIFY(QDir().mkpath(output));
        QVERIFY(sidebar.grab().save(QDir(output).filePath(QStringLiteral("session-header-%1.png").arg(zoom))));
    }
}

void MainWindowLayoutTest::remoteDesktopAgentAndConnectorGroups() {
    const auto previous = UiZoom::factor();
    const auto restore = qScopeGuard([previous] { UiZoom::setFactor(previous); });
    UiZoom::setFactor(qEnvironmentVariableIntValue("MAICHAT_CONNECTOR_ZOOM") == 150 ? 1.5 : 1.0);
    const auto shot = qEnvironmentVariable("MAICHAT_CONNECTOR_SHOT");
    RemoteIMApplication app("group-fixture", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("cloud-fixture"); });
    window.resize(UiZoom::s(1250), UiZoom::s(820));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* navigation = window.findChild<QPushButton*>("agentNavButton");
    QVERIFY(navigation);
    navigation->click();
    auto* tree = window.findChild<AgentSessionList*>();
    QVERIFY(tree);
    auto* list = tree->findChild<QListWidget*>("agentSessionEntries");
    QVERIFY(list);
    QList<QJsonObject> sent;
    QJsonObject slash;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body, DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/send" && body["session_id"] == "session_lifecycle") sent.append(body);
            if (path == "session-sync/send" && body["payload"].toObject()["action"] == "connector_command") slash = body;
            if (path == "session-sync/history") {
                const QJsonObject part{{"id","text"}, {"kind","text"}, {"text","当前分支是 main。"}};
                const QJsonObject message{{"id","remote-answer"}, {"role","assistant"}, {"parts",QJsonArray{part}}};
                return done({{"ok",true}, {"messages",QJsonArray{message}}}, {});
            }
            done({{"login_session_id","viewer-login"}}, {});
        }, [] { return nullptr; }, nullptr, "viewer", "Viewer");
    window.setSessionSyncCoordinator(&sync);
    sync.start();
    sync.connectionReady();
    QJsonObject windows{{"device_slot","windows"}, {"device_name","Office PC"}, {"device_id","pc"},
                        {"login_session_id","pc-login"}, {"online",true}};
    QJsonObject mac{{"device_slot","mac"}, {"device_name","MacBook Pro"}, {"device_id","mac"},
                    {"login_session_id","mac-login"}, {"online",true}};
    auto apple = mac;
    apple["id"] = "hcx_apple";
    apple["title"] = "Codex · 代码审查";
    auto agent = windows;
    agent["id"] = "native";
    agent["title"] = "整理项目文档";
    auto project = windows;
    project["id"] = "hcx_project";
    project["title"] = "Codex · 查看当前分支";
    sync.acceptDevices({windows, mac});
    sync.acceptCatalog({project, agent, apple});
    const auto rowFor = [&list](QString key) -> QListWidgetItem* {
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->data(Qt::UserRole + 3).toString() == key) return list->item(i);
        return nullptr;
    };
    const QString pc = "device:windows:pc";
    const auto click = [&](const QString& key, bool plus = false) {
        auto* row = rowFor(key);
        QVERIFY(row);
        const auto rect = list->visualItemRect(row);
        const auto pos = plus ? QPoint(rect.right() - UiZoom::s(105),rect.center().y()) : rect.center();
        QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, pos);
    };
    QTRY_VERIFY(rowFor(pc) && rowFor("device:mac:mac"));
    QVERIFY(!rowFor(pc + ":agent") && !rowFor(pc + ":connector"));
    QCOMPARE(rowFor(pc)->data(Qt::UserRole + 5).toInt(), 1);
    QCOMPARE(rowFor("device:mac:mac")->data(Qt::UserRole + 5).toInt(), 0);
    auto* native = list->item(list->row(rowFor(pc)) + 1);
    QCOMPARE(native->text(), QString("整理项目文档"));
    QVERIFY(!native->data(Qt::UserRole + 12).toBool());
    QCOMPARE(list->count(), 4);
    if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".agents.png"));
    click(pc);
    QVERIFY(rowFor(pc)->data(Qt::UserRole + 8).toBool());
    tree->setCurrentRemote(agent);
    QVERIFY(!rowFor(pc)->data(Qt::UserRole + 8).toBool());
    click(pc, true);
    QCOMPARE(sent.size(), 1);
    QVERIFY(!sent.last()["payload"].toObject().contains("backend"));

    // Opening the connector later must still project the original catalog.
    window.findChild<QPushButton*>("connectorNavButton")->click();
    auto* panel = window.findChild<QWidget*>("hostCodexPage");
    QVERIFY(panel && panel->isVisible());
    tree = panel->findChild<AgentSessionList*>();
    QVERIFY(tree);
    list = tree->findChild<QListWidget*>("agentSessionEntries");
    QVERIFY(list && rowFor(pc) && rowFor("device:mac:mac"));
    // Local device and two provider headers, plus two remote device/session pairs.
    QVERIFY(rowFor("local") && rowFor("host-codex") && rowFor("host-antigravity"));
    QCOMPARE(list->count(), 7);
    QCOMPARE(rowFor(pc)->data(Qt::UserRole + 5).toInt(), 1);
    QCOMPARE(rowFor("device:mac:mac")->data(Qt::UserRole + 5).toInt(), 1);
    auto* child = list->item(list->row(rowFor(pc)) + 1);
    QCOMPARE(child->text(), QString("查看当前分支"));
    // 在线连接器会话允许操作，离线条目才禁用菜单。
    QVERIFY(!child->data(Qt::UserRole + 12).toBool());
    QTest::mouseClick(list->viewport(), Qt::LeftButton, {}, list->visualItemRect(child).center());
    auto* editor = panel->findChild<QTextEdit*>("remoteAgentComposer");
    QTRY_VERIFY(editor && editor->isVisible());
    auto* commands = panel->findChild<QPushButton*>("connectorCommandButton");
    QVERIFY(commands && commands->isVisible());
    auto* mic = editor->findChild<QPushButton*>("voiceInputButton");
    QVERIFY(mic && mic->isVisible() && mic->x() > commands->geometry().right());
    if (const auto dir = qEnvironmentVariable("MAICHAT_AGY_SHOTS"); !dir.isEmpty())
        QVERIFY(editor->grab().save(dir + "/remote-voice.png"));
    QVERIFY(panel->findChild<QPushButton*>("remoteAgentMoreActions")->isVisible());
    editor->setPlainText("/status");
    panel->findChild<QPushButton*>("remoteAgentSendButton")->click();
    QTRY_COMPARE(slash["session_id"].toString(), QString("hcx_project"));
    QCOMPARE(slash["to_login_session_id"].toString(), QString("pc-login"));
    QCOMPARE(slash["payload"].toObject()["name"].toString(), QString("status"));
    QVERIFY(editor->toPlainText().isEmpty());
    editor->setPlainText("检查最近的提交");
    if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".groups.png"));
    // Drag at the actual upper edge in a Windows connector room, not by setting
    // splitter sizes. An editor with a fixed height cannot pass either direction.
    auto* split = panel->findChild<QSplitter*>("remoteAgentMessageComposerSplitter");
    QVERIFY(split && split->orientation() == Qt::Vertical && split->count() == 2);
    auto* handle = split->handle(1);
    auto* transcript = panel->findChild<MarkdownView*>();
    QVERIFY(handle && handle->isVisible() && transcript);
    auto* history = new QWidget;
    history->setFixedHeight(window.height() * 2);
    transcript->addWidget("resize-history", history);
    transcript->scrollToBottom();
    QCoreApplication::processEvents();
    auto* scroll = transcript->verticalScrollBar();
    QTRY_VERIFY(scroll->maximum() > 0 && transcript->isAtBottom());
    const auto drag = [&](int distance) {
        const auto start = editor->mapToGlobal(QPoint(editor->width() / 2, 0));
        QCOMPARE(split->childAt(split->mapFromGlobal(start)), handle);
        QTest::mousePress(handle, Qt::LeftButton, {}, handle->mapFromGlobal(start));
        const QPoint target = start + QPoint(0, distance);
        QMouseEvent move(QEvent::MouseMove, QPointF(handle->mapFromGlobal(target)), QPointF(target),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(handle, &move);
        QTest::mouseRelease(handle, Qt::LeftButton, {}, handle->mapFromGlobal(target));
        QCoreApplication::processEvents();
    };
    const auto initial = editor->height();
    drag(-UiZoom::s(110));
    QVERIFY(editor->height() >= initial + UiZoom::s(90));
    QVERIFY(transcript->isAtBottom());
    QCOMPARE(editor->toPlainText(), QString("检查最近的提交"));
    QVERIFY(commands->isVisible() && editor->rect().contains(commands->geometry()));
    if (!shot.isEmpty()) QVERIFY(window.grab().save(shot + ".expanded.png"));
    scroll->setValue(scroll->maximum() / 2);
    const auto offset = scroll->value();
    drag(UiZoom::s(110));
    // A thin Qt handle overlaps each neighbour by 2 px. Two grabs may
    // accumulate that much offset on each drag, regardless of UI zoom.
    const int grabAllowance = handle->height() - split->handleWidth();
    QVERIFY(qAbs(editor->height() - initial) <= grabAllowance);
    QCOMPARE(scroll->value(), offset);
    QCOMPARE(editor->toPlainText(), QString("检查最近的提交"));
    transcript->removeItem("resize-history");
    drag(UiZoom::s(400));
    QVERIFY(editor->height() >= UiZoom::s(96) && editor->height() < initial);
    QVERIFY(transcript->isVisible() && editor->isVisible());
    QCOMPARE(editor->toPlainText(), QString("检查最近的提交"));
    click(pc, true);
    auto* dialog = tree->findChild<QDialog*>("remoteCodexDialog");
    QVERIFY(dialog && dialog->isVisible());
    auto* custom = dialog->findChild<QRadioButton*>("remoteCodexCustom");
    auto* input = dialog->findChild<QLineEdit*>("appTextInput");
    auto* submit = dialog->findChild<QPushButton*>("appTextInputConfirm");
    QVERIFY(custom && input && submit && !input->isVisible());
    custom->click();
    input->setText("/work/project");
    QVERIFY(!submit->isEnabled());
    input->setText("D:\\Projects\\MaiChat");
    QVERIFY(input->isVisible() && submit->isEnabled());
    if (!shot.isEmpty()) QVERIFY(dialog->grab().save(shot + ".workspace.png"));
    submit->click();
    QCOMPARE(sent.size(), 2);
    QCOMPARE(sent.last()["to_slot"].toString(), QString("windows"));
    QCOMPARE(sent.last()["payload"].toObject()["workspace_path"].toString(), input->text());
    QCOMPARE(sent.last()["payload"].toObject()["backend"].toString(), QString("host-codex"));
    const auto reply = [&](int id, const QJsonObject& result) {
        sync.acceptInbox({QJsonObject{{"id",id},{"kind","event"},{"session_id","session_lifecycle"},
            {"from_slot","windows"},{"from_login_session_id","pc-login"},
            {"payload",QJsonObject{{"type","command_result"},{"command_id",sent.last()["client_message_id"]},
                                   {"result",result}}}}});
    };
    reply(11, {{"ok",false},{"error","目录不存在"}});
    QVERIFY(dialog->isVisible() && submit->isEnabled());
    QCOMPARE(input->text(), QString("D:\\Projects\\MaiChat"));
    input->setText("D:\\Projects\\app");
    submit->click();
    QCOMPARE(sent.size(), 3);
    reply(12, {{"ok",true},{"session_id","hcx_next"}});
    QTRY_VERIFY(!tree->findChild<QDialog*>("remoteCodexDialog"));
    QCOMPARE(editor->toPlainText(), QString("检查最近的提交"));
    click("device:mac:mac", true);
    auto* macDialog = tree->findChild<QDialog*>("remoteCodexDialog");
    QVERIFY(macDialog);
    macDialog->findChild<QRadioButton*>("remoteCodexCustom")->click();
    macDialog->findChild<QLineEdit*>("appTextInput")->setText("/work/project");
    QVERIFY(macDialog->findChild<QPushButton*>("appTextInputConfirm")->isEnabled());
    QTest::keyClick(macDialog, Qt::Key_Escape);
    QCOMPARE(sent.size(), 3);
    mac["online"] = false;
    apple["online"] = false;
    sync.acceptDevices({windows, mac});
    sync.acceptCatalog({project, agent, apple});
    const auto offline = [&]() -> bool {
        const auto* header = rowFor("device:mac:mac");
        if (!header) return false;
        const auto* item = list->item(list->row(header) + 1);
        return item && item->data(Qt::UserRole + 2).toJsonObject()["id"] == "hcx_apple"
            && item->data(Qt::UserRole + 12).toBool();
    };
    QTRY_VERIFY(offline());
    window.setSessionSyncCoordinator(nullptr);
}

void MainWindowLayoutTest::remoteSessionLifecycleUsesProductDialogsAndOwnerRoute() {
    const QString owner = QStringLiteral("remote-lifecycle-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* list = window.findChild<AgentSessionList*>();
    QVERIFY(list);
    auto* navigation = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
    QVERIFY(navigation);
    navigation->click();
    QList<QJsonObject> sent;
    DesktopSessionSyncCoordinator coordinator(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion completion) {
            if (path == QStringLiteral("session-sync/send")) sent.append(body);
            QTimer::singleShot(0, [completion = std::move(completion)] { completion({}, {}); });
        },
        []() -> AgentController* { return nullptr; }, nullptr, QStringLiteral("mac-install"), QStringLiteral("Mac"));
    window.setSessionSyncCoordinator(&coordinator);
    const QJsonObject device{{QStringLiteral("device_slot"), QStringLiteral("ios_phone")},
                             {QStringLiteral("device_name"), QStringLiteral("iPhone")},
                             {QStringLiteral("device_id"), QStringLiteral("phone-install")},
                             {QStringLiteral("login_session_id"), QStringLiteral("phone-login")},
                             {QStringLiteral("online"), true}};
    coordinator.acceptDevices(QJsonArray{device});
    const QString createScreenshot = qEnvironmentVariable("MAICHAT_REMOTE_CREATE_SCREENSHOT");
    if (!createScreenshot.isEmpty()) QVERIFY(list->grab().save(createScreenshot));
    QVERIFY(QMetaObject::invokeMethod(list, "remoteCreateRequested", Qt::DirectConnection, Q_ARG(QJsonObject, device)));
    QVERIFY(QApplication::activeModalWidget() == nullptr);
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent.first().value(QStringLiteral("session_id")).toString(), QStringLiteral("session_lifecycle"));
    QCOMPARE(sent.first().value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("session_create"));
    QVERIFY(!sent.first().value(QStringLiteral("payload")).toObject().contains(QStringLiteral("workspace_path")));
    QJsonObject remote = device;
    remote.insert(QStringLiteral("id"), QStringLiteral("ses_phone"));
    remote.insert(QStringLiteral("title"), QStringLiteral("手机对话"));
    coordinator.acceptCatalog(QJsonArray{remote});
    QTimer::singleShot(80, &window, [] {
        auto* dialog = qobject_cast<AppMessageDialog*>(QApplication::activeModalWidget());
        if (!dialog) return;
        const QString screenshot = qEnvironmentVariable("MAICHAT_REMOTE_DELETE_DIALOG_SCREENSHOT");
        if (!screenshot.isEmpty()) dialog->grab().save(screenshot);
        auto* remove = dialog->findChild<QPushButton*>(QStringLiteral("appMessageDanger"));
        if (remove) remove->click();
    });
    QVERIFY(QMetaObject::invokeMethod(list, "remoteDeleteRequested", Qt::DirectConnection, Q_ARG(QJsonObject, remote)));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(sent.last().value(QStringLiteral("payload")).toObject().value(QStringLiteral("action")).toString(),
             QStringLiteral("session_delete"));
    QCOMPARE(
        sent.last().value(QStringLiteral("payload")).toObject().value(QStringLiteral("target_session_id")).toString(),
        QStringLiteral("ses_phone"));
    window.setSessionSyncCoordinator(nullptr);
}

void MainWindowLayoutTest::rendersEmptyConversationState() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    QVERIFY(window.findChild<QWidget*>(QStringLiteral("emptyMessagesView")) != nullptr);
}

void MainWindowLayoutTest::sendsTextFromComposer() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));

    QVERIFY(editor != nullptr);
    QVERIFY(sendButton != nullptr);
    QVERIFY(!sendButton->isEnabled());

    editor->setPlainText(QStringLiteral("hello from desktop"));
    QVERIFY(sendButton->isEnabled());
    sendButton->click();

    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("phone-user"));
    QCOMPARE(fakeClient->lastText(), QStringLiteral("hello from desktop"));
    QCOMPARE(editor->toPlainText(), QString());
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().status, RemoteIMMessageStatus::Sent);
}

void MainWindowLayoutTest::returnKeySendsComposerText() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(editor != nullptr);

    editor->setFocus();
    QTest::keyClicks(editor, "line 1");
    QTest::keyClick(editor, Qt::Key_Return);

    QCOMPARE(fakeClient->lastText(), QStringLiteral("line 1"));
    QCOMPARE(editor->toPlainText(), QString());
}

void MainWindowLayoutTest::commandOrControlReturnInsertsNewlineInComposer() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(editor != nullptr);

    editor->setFocus();
    QTest::keyClicks(editor, "line 1");
    QTest::keyClick(editor, Qt::Key_Return, Qt::ControlModifier);
    QTest::keyClicks(editor, "line 2");

    QCOMPARE(editor->toPlainText(), QStringLiteral("line 1\nline 2"));
}

void MainWindowLayoutTest::sendsMultilineTextWithoutFlatteningReturns() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));

    QVERIFY(editor != nullptr);
    QVERIFY(sendButton != nullptr);

    editor->setPlainText(QStringLiteral("line 1\nline 2"));
    sendButton->click();

    QCOMPARE(fakeClient->lastText(), QStringLiteral("line 1\nline 2"));
    const QList<RemoteIMMessage> messages = app.chatState().messagesWith(QStringLiteral("phone-user"));
    QCOMPARE(messages.size(), 1);
    QCOMPARE(messages.first().text, QStringLiteral("line 1\nline 2"));

    auto* markdownView = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(markdownView != nullptr);
    QVERIFY(markdownView->plainText().contains(QStringLiteral("line 1")));
    QVERIFY(markdownView->plainText().contains(QStringLiteral("line 2")));
}

// 发送消息的时间仍在正文末尾；成功态不再生成回执图标或在气泡右侧保留空位。
// A short local conversation must end at the composer edge too. A tail
// spacer cannot consume the viewport merely because the scroll range is zero.
void MainWindowLayoutTest::ordinaryImDividersUseTheCommonRowPolicy() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont fonts;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client));
    app.addContact("peer", "Owned IM divider");
    fake->emitIncomingText("peer", "OWNED FIRST MESSAGE");
    fake->emitIncomingText("peer", "OWNED SECOND MESSAGE");
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    QTest::qWait(100);
    QList<ConversationMessageView*> rows;
    for (auto* widget : scroll->widget()->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly))
        if (auto* row = dynamic_cast<ConversationMessageView*>(widget)) rows.append(row);
    std::sort(rows.begin(), rows.end(), [](auto* a, auto* b) { return a->y() < b->y(); });
    QCOMPARE(rows.size(), 2);
    QVERIFY(!rows[0]->property("showMessageDivider").toBool());
    QVERIFY(rows[1]->property("showMessageDivider").toBool());
    const int lineGap = rows[1]->y() - rows[0]->geometry().bottom() - 1;
    QCOMPARE(rows[1]->layout()->contentsMargins().top() - UiZoom::s(1), lineGap);
    const QImage pixels = rows[1]->grab().toImage();
    int line = 0;
    for (int x = 8; x < pixels.width() - 8; ++x) {
        const QColor color = pixels.pixelColor(x, 0);
        if (qAbs(color.red() - 237) <= 1 && qAbs(color.green() - 237) <= 1 && qAbs(color.blue() - 237) <= 1) ++line;
    }
    QVERIFY(line > pixels.width() * 0.8);
    const QString capture = qEnvironmentVariable("MAICHAT_DIVIDER_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(window.grab().save(capture + "/ordinary-im.png"));
    }
}

void MainWindowLayoutTest::imAttachmentDividerSpacing_data() {
    QTest::addColumn<int>("percent");
    for (int percent : {100, 125, 150})
        QTest::newRow(qPrintable(QString::number(percent))) << percent;
}

void MainWindowLayoutTest::imAttachmentDividerSpacing() {
    QFETCH(int, percent);
    const auto previous = UiZoom::factor();
    const auto reset = qScopeGuard([previous] { UiZoom::setFactor(previous); });
    UiZoom::setFactor(percent / 100.0);
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont fonts;
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>());
    app.addContact("peer", "消息间距");
    RemoteIMMessage message;
    message.fromUserId = "peer";
    message.toUserId = "owner";
    message.text = "我把会议记录整理好了。";
    app.chatState().appendMessageForRestore(message);
    auto file = message;
    file.id = "captioned-file";
    file.createdAtMillis++;
    file.fromUserId = "owner";
    file.toUserId = "peer";
    file.direction = RemoteIMMessageDirection::Outgoing;
    file.status = RemoteIMMessageStatus::Sent;
    file.hasFile = true;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    file.file.fileName = "meeting-notes.md";
    file.file.localPath = directory.filePath(file.file.fileName);
    QFile attachment(file.file.localPath);
    QVERIFY(attachment.open(QIODevice::WriteOnly));
    QVERIFY(attachment.write("# Notes") > 0);
    attachment.close();
    file.file.mimeType = "text/markdown";
    file.file.sizeBytes = attachment.size();
    file.text = "这是本周的会议记录。请根据附件整理一下进度，列出已经完成的工作和后续安排。";
    app.chatState().appendMessageForRestore(file);
    message.id = "reply";
    message.createdAtMillis += 2;
    message.text = "好的，我会按这份记录核对并整理。";
    app.chatState().appendMessageForRestore(message);
    message.id = "tail";
    message.createdAtMillis++;
    message.text = "还有两项待确认。";
    app.chatState().appendMessageForRestore(message);
    MainWindow window(app);
    window.resize(UiZoom::s(1150), UiZoom::s(740));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* bubble = window.findChild<QWidget*>("messageBubbleOutgoing");
    QVERIFY(bubble);
    auto* row = bubble->parentWidget();
    auto* list = row->parentWidget()->layout();
    const auto index = list->indexOf(row);
    QVERIFY(index > 0 && index + 1 < list->count());
    auto* next = list->itemAt(index + 1)->widget();
    QVERIFY(next);
    QCoreApplication::processEvents();
    const auto capture = qEnvironmentVariable("MAICHAT_DIVIDER_CAPTURE_DIR");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture + "/file-" + QString::number(percent) + ".png"));
    const int above = bubble->y() - UiZoom::s(1);
    const int below = next->y() - row->y() - bubble->geometry().bottom() - 1;
    qInfo() << "im-spacing" << percent << above << below << row->geometry() << bubble->geometry();
    QCOMPARE(above, below);
    QCOMPARE(row->x(), next->x());
    QCOMPARE(row->width(), next->width());
}

void MainWindowLayoutTest::sparseConversationOpensAtTheLatestEdge() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont fonts;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owned-layout-user", std::move(client));
    app.addContact("a", "Owned A");
    app.addContact("b", "Owned B");
    app.addContact("empty", "Owned empty");
    app.selectPeer("a");
    fake->emitIncomingText("a", "Owned short local message");
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    QTest::qWait(100);
    for (const QString& peer : {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("a")}) {
        app.selectPeer(peer);
        if (peer == "b") fake->emitIncomingText("b", "Owned other short message");
        QTest::qWait(100);
        const auto rows = scroll->widget()->findChildren<QWidget*>("messageRowIncoming");
        QWidget* last = nullptr;
        for (auto* row : rows) if (row->isVisible()) last = row;
        QVERIFY(last);
        const int bottom = last->mapTo(scroll->viewport(), QPoint(0, last->height())).y();
        const int gap = scroll->viewport()->height() - bottom;
        qInfo() << "sparse_latest_gap" << peer << gap << scroll->verticalScrollBar()->maximum();
        QVERIFY2(gap <= UiZoom::s(24), qPrintable(QStringLiteral("Blank below latest: %1 px").arg(gap)));
        const QString captures = qEnvironmentVariable("MAICHAT_LAYOUT_CAPTURE_DIR");
        if (!captures.isEmpty()) {
            QVERIFY(QDir().mkpath(captures));
            QVERIFY(window.grab().save(captures + "/sparse-" + peer + ".png"));
        }
    }
    app.selectPeer("empty");
    QTest::qWait(100);
    auto* emptyTitle = window.findChild<QLabel*>("emptyMessageTitle");
    QVERIFY(emptyTitle);
    QVERIFY(emptyTitle->mapTo(scroll->viewport(), QPoint()).y() < UiZoom::s(180));
}

void MainWindowLayoutTest::rendersSentMessageFromTopWithMetadata() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* sendButton = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    auto* messageLayout = window.findChild<QVBoxLayout*>(QStringLiteral("messageLayout"));

    QVERIFY(editor != nullptr);
    QVERIFY(sendButton != nullptr);
    QVERIFY(messageLayout != nullptr);

    editor->setPlainText(QStringLiteral("hello from desktop"));
    sendButton->click();

    QTRY_VERIFY(messageLayout->count() > 0);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("loadEarlierButton")) == nullptr);
    QVERIFY(messageLayout->itemAt(0)->widget() != nullptr);
    QCOMPARE(messageLayout->itemAt(0)->widget()->objectName(), QStringLiteral("messageRowOutgoing"));
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing")) != nullptr);

    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAuthorLabel")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageTimeLabel")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAvatarOutgoing")) == nullptr);
    auto* markdown = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(markdown != nullptr);
    const auto timestamp = markdown->property("messageTimestamp").toString();
    QVERIFY(!timestamp.isEmpty());
    QVERIFY(markdown->plainText().startsWith(QStringLiteral("hello from desktop")));
    QVERIFY(markdown->plainText().endsWith(timestamp));
    // 时间戳必须接在正文最后一行的**末尾**，不能另起一行。
    // 自绘那条路里，块与块之间会补一个换行；时间戳如果被当成单独一块，
    // 这里就会出现换行。所以「整条没有换行」正好卡住那个退化。
    QVERIFY2(!markdown->plainText().contains(QLatin1Char('\n')),
             qPrintable(QStringLiteral("时间戳另起了一行：") + markdown->plainText()));
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // pending→sent 会替换消息行，始终从当前布局取对象，避免检查 deleteLater 的旧行。
    auto* sentRow = messageLayout->itemAt(0)->widget();
    QVERIFY(sentRow != nullptr);
    QVERIFY(sentRow->findChild<QLabel*>(QStringLiteral("messageStatusLabel")) == nullptr);
    auto* sentBubble = sentRow->findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing"),
                                                  Qt::FindDirectChildrenOnly);
    QVERIFY(sentBubble != nullptr);
    QTRY_COMPARE(sentBubble->mapTo(sentRow, QPoint(sentBubble->width() - 1, 0)).x(),
                 sentRow->contentsRect().right());
    auto* sentBody = sentBubble->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(sentBody != nullptr);
    QVERIFY(sentBubble->layout() != nullptr);
    const QMargins padding = sentBubble->layout()->contentsMargins();
    const int bodyHeight = qMax(UiZoom::s(20), sentBody->heightForWidth(sentBody->width()));
    const int expectedBubbleHeight = bodyHeight + padding.top() + padding.bottom();
    // 初始窄宽度下的 HFW 不能留成消息行的尺寸提示；最终单行气泡只需正文与内边距。
    qInfo() << "DELIVERY_HEIGHT_PROBE_INITIAL"
            << "row" << sentRow->geometry() << "hint" << sentRow->sizeHint()
            << "min" << sentRow->minimumSize() << "max" << sentRow->maximumSize()
            << "hfw" << sentRow->heightForWidth(sentRow->width())
            << "bubble" << sentBubble->geometry() << "hint" << sentBubble->sizeHint()
            << "min" << sentBubble->minimumSize() << "max" << sentBubble->maximumSize()
            << "hfw" << sentBubble->heightForWidth(sentBubble->width())
            << "body" << sentBody->geometry() << "hint" << sentBody->sizeHint()
            << "min" << sentBody->minimumSize() << "max" << sentBody->maximumSize()
            << "hfw" << bodyHeight << "padding" << padding << "expectedBubbleHeight" << expectedBubbleHeight;
    const auto expectedCurrentHeight = [&] {
        const QMargins currentPadding = sentBubble->layout()->contentsMargins();
        return qMax(UiZoom::s(20), sentBody->heightForWidth(sentBody->width())) +
               currentPadding.top() + currentPadding.bottom();
    };
    // Window exposure precedes the posted content-layout pass. Wait for this
    // known single line to receive real width and remeasure HFW after each pass;
    // an initial 8px body must not freeze the expected multiline height.
    QTRY_VERIFY2(sentBody->width() >= UiZoom::s(100) &&
                     qAbs(sentBubble->height() - expectedCurrentHeight()) <= UiZoom::s(2),
                 qPrintable(QStringLiteral("Unsettled sent bubble: body width %1, bubble height %2, current HFW plus padding %3")
                                .arg(sentBody->width()).arg(sentBubble->height()).arg(expectedCurrentHeight())));
    qInfo() << "DELIVERY_HEIGHT_PROBE_SETTLED" << "row" << sentRow->geometry()
            << "bubble" << sentBubble->geometry() << "body" << sentBody->geometry()
            << "bodyHfw" << sentBody->heightForWidth(sentBody->width())
            << "expectedBubbleHeight" << expectedCurrentHeight();
    const QString evidence = qEnvironmentVariable("MAICHAT_DELIVERY_STATUS_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(QDir().mkpath(evidence));
        QVERIFY(window.grab().save(QDir(evidence).filePath(QStringLiteral("metadata-sent-settled.png"))));
    }
}

namespace {

// 检查当前布局中的真实消息行；附件自己的时间保留，成功回执和其尾部空位必须一起消失。
QString outgoingDeliveryRowProblem(MainWindow& window, bool failed) {
    // The only fixture row precedes the trailing spacer. No leading history button remains.
    auto* layout = window.findChild<QVBoxLayout*>(QStringLiteral("messageLayout"));
    if (!layout || layout->count() <= 1 || !layout->itemAt(0)->widget())
        return QStringLiteral("No current outgoing message row");
    auto* row = layout->itemAt(0)->widget();
    if (row->objectName() != QStringLiteral("messageRowOutgoing") || !row->isVisible())
        return QStringLiteral("Current outgoing message row is not visible");
    auto* bubble = row->findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing"),
                                           Qt::FindDirectChildrenOnly);
    if (!bubble || !bubble->isVisible()) return QStringLiteral("Outgoing bubble is not visible");
    if (auto* body = bubble->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"))) {
        // Owned text fixtures are a known single line. Their first layout pass
        // can still have an 8px body; wait for real width before capturing any
        // status, rather than mistaking that transient HFW for stable padding.
        const QMargins padding = bubble->layout()->contentsMargins();
        const int expected = qMax(UiZoom::s(20), body->heightForWidth(body->width())) +
                             padding.top() + padding.bottom();
        if (body->width() < UiZoom::s(100) || qAbs(bubble->height() - expected) > UiZoom::s(2))
            return QStringLiteral("Text layout not settled: body width %1, bubble height %2, expected %3")
                .arg(body->width()).arg(bubble->height()).arg(expected);
    }
    const auto indicators = row->findChildren<QLabel*>(QStringLiteral("messageStatusLabel"));
    if (indicators.size() != (failed ? 1 : 0))
        return QStringLiteral("Unexpected status object count: %1 (failed=%2)").arg(indicators.size()).arg(failed);
    QWidget* last = bubble;
    if (auto* date = row->findChild<QLabel*>(QStringLiteral("messageTimeLabel"), Qt::FindDirectChildrenOnly)) {
        if (!date->isVisible() || date->property("messageTimestamp").toString().isEmpty())
            return QStringLiteral("Attachment timestamp is missing");
        last = date;
    }
    if (failed) {
        auto* indicator = indicators.first();
        if (indicator->text() != QStringLiteral("!") || indicator->parentWidget() != row || !indicator->isVisible())
            return QStringLiteral("Failure indicator must remain visible beside its bubble");
        last = indicator;
    }
    const int right = last->mapTo(row, QPoint(last->width() - 1, 0)).x();
    if (right != row->contentsRect().right())
        return QStringLiteral("Trailing gap after message content: %1 px").arg(row->contentsRect().right() - right);
    return {};
}

void captureDeliveryStatusFixture(MainWindow& window, const QString& suffix) {
    const QString directory = qEnvironmentVariable("MAICHAT_DELIVERY_STATUS_EVIDENCE_DIR");
    if (directory.isEmpty()) return;
    QVERIFY(QDir().mkpath(directory));
    QVERIFY(window.grab().save(QDir(directory).filePath(
        QString::fromLatin1(QTest::currentDataTag()) + QLatin1Char('-') + suffix + QStringLiteral(".png"))));
}

}  // namespace

void MainWindowLayoutTest::outgoingDeliveryIndicatorsFollowStatusTransitions_data() {
    QTest::addColumn<bool>("image");
    QTest::addColumn<bool>("failDelivery");
    QTest::newRow("text-sent") << false << false;
    QTest::newRow("image-sent") << true << false;
    QTest::newRow("text-failed-then-sent") << false << true;
    QTest::newRow("image-failed-then-sent") << true << true;
}

// 使用正式 App/ChatState 的发送和刷新路径，延迟的 Fake 回执不接触账号或网络。
void MainWindowLayoutTest::outgoingDeliveryIndicatorsFollowStatusTransitions() {
    QFETCH(bool, image);
    QFETCH(bool, failDelivery);
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir fixture;
    QVERIFY(fixture.isValid());
    const QString imagePath = fixture.filePath(QStringLiteral("delivery-fixture.png"));
    QImage pixels(120, 80, QImage::Format_RGB32);
    pixels.fill(QColor(QStringLiteral("#d9edff")));
    QVERIFY(pixels.save(imagePath));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("delivery-fixture-user"), std::move(client));
    app.addContact(QStringLiteral("delivery-fixture-peer"), QStringLiteral("Delivery fixture"));
    app.selectPeer(QStringLiteral("delivery-fixture-peer"));
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    fakeClient->deferNextSend();
    if (image) app.sendImage(imagePath);
    else app.sendText(QStringLiteral("Owned outgoing delivery fixture"));
    const auto messages = [&] { return app.chatState().messagesWith(QStringLiteral("delivery-fixture-peer")); };
    QTRY_COMPARE(messages().size(), 1);
    QCOMPARE(messages().first().status, RemoteIMMessageStatus::Pending);
    QTRY_VERIFY2(outgoingDeliveryRowProblem(window, false).isEmpty(),
                 qPrintable(outgoingDeliveryRowProblem(window, false)));
    captureDeliveryStatusFixture(window, QStringLiteral("pending"));

    if (failDelivery) {
        fakeClient->failNext(QStringLiteral("Owned fixture delivery failure"));
        confirmNextContactDeletion();  // 只关闭本用例的发送失败模态提示。
    }
    fakeClient->finishDeferredSend();
    QTRY_COMPARE(messages().first().status,
                 failDelivery ? RemoteIMMessageStatus::Failed : RemoteIMMessageStatus::Sent);
    QTRY_VERIFY2(outgoingDeliveryRowProblem(window, failDelivery).isEmpty(),
                 qPrintable(outgoingDeliveryRowProblem(window, failDelivery)));
    captureDeliveryStatusFixture(window, failDelivery ? QStringLiteral("failed") : QStringLiteral("sent"));
    if (!failDelivery) return;

    auto* layout = window.findChild<QVBoxLayout*>(QStringLiteral("messageLayout"));
    QVERIFY(layout && layout->count() > 1);
    auto* indicator = layout->itemAt(0)->widget()->findChild<QLabel*>(QStringLiteral("messageStatusLabel"));
    QVERIFY(indicator != nullptr);
    QSignalSpy removed(indicator, &QObject::destroyed);
    // 模拟既有状态恢复入口确认成功；必须替换旧失败行，不能只把 ! 隐藏留下对象与空位。
    QVERIFY(app.chatState().updateMessageStatus(messages().first().id, RemoteIMMessageStatus::Sent));
    emit app.stateChanged();
    QTRY_VERIFY2(outgoingDeliveryRowProblem(window, false).isEmpty(),
                 qPrintable(outgoingDeliveryRowProblem(window, false)));
    QTRY_COMPARE(removed.count(), 1);
    captureDeliveryStatusFixture(window, QStringLiteral("reconciled-sent"));
}

void MainWindowLayoutTest::restoredOutgoingDeliveryIndicators_data() {
    QTest::addColumn<bool>("image");
    QTest::addColumn<int>("status");
    for (const bool image : {false, true}) {
        for (const auto value : {RemoteIMMessageStatus::Pending, RemoteIMMessageStatus::Sent,
                                RemoteIMMessageStatus::Failed}) {
            const QString tag = QStringLiteral("restored-%1-%2").arg(image ? QStringLiteral("image") : QStringLiteral("text"))
                                    .arg(value == RemoteIMMessageStatus::Pending ? QStringLiteral("pending") :
                                         value == RemoteIMMessageStatus::Sent ? QStringLiteral("sent") : QStringLiteral("failed"));
            QTest::newRow(qPrintable(tag)) << image << static_cast<int>(value);
        }
    }
}

// 历史消息首帧也遵守同一显示规则，不依赖本轮恰好收到一次发送回调。
void MainWindowLayoutTest::restoredOutgoingDeliveryIndicators() {
    QFETCH(bool, image);
    QFETCH(int, status);
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir fixture;
    QVERIFY(fixture.isValid());
    const QString imagePath = fixture.filePath(QStringLiteral("restored-delivery.png"));
    QImage pixels(120, 80, QImage::Format_RGB32);
    pixels.fill(QColor(QStringLiteral("#d9edff")));
    QVERIFY(pixels.save(imagePath));
    RemoteIMApplication app(QStringLiteral("delivery-fixture-user"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("delivery-fixture-peer"), QStringLiteral("Delivery fixture"));
    app.selectPeer(QStringLiteral("delivery-fixture-peer"));
    RemoteIMMessage message;
    message.fromUserId = QStringLiteral("delivery-fixture-user");
    message.toUserId = QStringLiteral("delivery-fixture-peer");
    message.direction = RemoteIMMessageDirection::Outgoing;
    message.status = static_cast<RemoteIMMessageStatus>(status);
    message.text = image ? QString() : QStringLiteral("Owned restored delivery fixture");
    message.hasImage = image;
    if (image) message.image = {imagePath, pixels.width(), pixels.height(), QFileInfo(imagePath).size()};
    app.chatState().appendMessageForRestore(message);
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const bool failed = message.status == RemoteIMMessageStatus::Failed;
    QTRY_VERIFY2(outgoingDeliveryRowProblem(window, failed).isEmpty(),
                 qPrintable(outgoingDeliveryRowProblem(window, failed)));
    captureDeliveryStatusFixture(window, QStringLiteral("restored"));
}

void MainWindowLayoutTest::rendersRelativeMessageDates() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    const QDate today = QDate::currentDate();
    const QTime messageTime(16, 13);
    const QDateTime todayTime(today, messageTime, Qt::LocalTime);
    const QDateTime yesterdayTime(today.addDays(-1), messageTime, Qt::LocalTime);
    const QDateTime olderTime(today.addDays(-2), messageTime, Qt::LocalTime);

    RemoteIMMessage todayMessage;
    todayMessage.fromUserId = QStringLiteral("phone-user");
    todayMessage.toUserId = QStringLiteral("desktop-user");
    todayMessage.text = QStringLiteral("today");
    todayMessage.createdAtMillis = todayTime.toMSecsSinceEpoch();

    RemoteIMMessage yesterdayMessage = todayMessage;
    yesterdayMessage.id = QStringLiteral("yesterday-message");
    yesterdayMessage.text = QStringLiteral("yesterday");
    yesterdayMessage.createdAtMillis = yesterdayTime.toMSecsSinceEpoch();

    RemoteIMMessage olderMessage = todayMessage;
    olderMessage.id = QStringLiteral("older-message");
    olderMessage.text = QStringLiteral("older");
    olderMessage.createdAtMillis = olderTime.toMSecsSinceEpoch();

    app.chatState().appendMessageForRestore(todayMessage);
    app.chatState().appendMessageForRestore(yesterdayMessage);
    app.chatState().appendMessageForRestore(olderMessage);

    MainWindow window(app);

    QStringList actualTimes;
    for (const auto* view : window.findChildren<MarkdownLabel*>(QStringLiteral("messageMarkdownView"))) {
        const auto timestamp = view->property("messageTimestamp").toString();
        QVERIFY(view->plainText().endsWith(timestamp));
        actualTimes.append(timestamp);
    }

    QVERIFY(actualTimes.contains(QStringLiteral("16:13")));
    QVERIFY(actualTimes.contains(QStringLiteral("昨天 16:13")));
    QVERIFY(actualTimes.contains(olderTime.toString(QStringLiteral("M 月 d 日 HH:mm"))));
}

void MainWindowLayoutTest::relayIsOptInOnContactProfile() {
    auto client=std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app("owner",std::move(client));
    app.connectToService(123456,"test-sig");
    app.addContact("peer",QStringLiteral("测试好友"));
    int lists=0;
    app.installSessionRelay([&](QString op,QJsonObject body,auto done) {
        if (op=="list") {
            ++lists;
            QCOMPARE(body["peer"].toString(),"peer");
            done(200,QJsonObject{{"grants",QJsonArray{QJsonObject{{"share","grant"},{"label","测试会话"}}}}});
        } else done(200,QJsonObject{});
    });
    MainWindow window(app);
    window.resize(1040,780);
    window.show();
    auto* nav=window.findChild<QPushButton*>("contactsNavButton");
    QVERIFY(nav);
    nav->click();
    auto* contacts=window.findChild<QListWidget*>("contactsList");
    QVERIFY(contacts);
    QTRY_COMPARE(contacts->count(),1);
    QTest::mouseClick(contacts->viewport(),Qt::LeftButton,Qt::NoModifier,contacts->visualItemRect(contacts->item(0)).center());
    auto* relay=window.findChild<QPushButton*>("contactSessionRelay");
    QVERIFY(relay);
    QTRY_VERIFY(relay->isVisible());
    const auto capture=qEnvironmentVariable("MAICHAT_TEST_RELAY_PROFILE");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture));
    bool opened=false;
    QTimer::singleShot(100,&window,[&] {
        if (auto* popup=QApplication::activePopupWidget()) {
            opened=popup->objectName()=="messageActionPopup";
            popup->close();
        }
    });
    relay->click();
    QCOMPARE(lists,1);
    QVERIFY(opened);
}

void MainWindowLayoutTest::contactsNavigationShowsProfileBeforeChat() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    RemoteIMApplication::AccountFriendOperations operations;
    operations.list = [](auto completion) {
        completion({RemoteIMApplication::AccountFriend{QStringLiteral("m_friend"), QStringLiteral("好友昵称"),
                                                       QStringLiteral("phone-user")}},
                   {});
    };
    app.setAccountFriendOperations(std::move(operations));

    MainWindow window(app);
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    QVERIFY(contactsNavButton != nullptr);

    contactsNavButton->click();

    auto* contactsPage = window.findChild<QWidget*>(QStringLiteral("contactsPage"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
    QVERIFY(contactsPage != nullptr);
    QVERIFY(contentStack != nullptr);
    QCOMPARE(contentStack->currentWidget(), contactsPage);
    QVERIFY(contactsList != nullptr);
    QCOMPARE(contactsList->count(), 1);
    QCOMPARE(contactsList->item(0)->data(Qt::UserRole).toString(), QStringLiteral("phone-user"));

    const QRect itemRect = contactsList->visualItemRect(contactsList->item(0));
    QTest::mouseClick(contactsList->viewport(), Qt::LeftButton, Qt::NoModifier, itemRect.center());
    auto* profileStack = window.findChild<QStackedWidget*>(QStringLiteral("contactProfileStack"));
    auto* profileName = window.findChild<QLabel*>(QStringLiteral("contactProfileName"));
    auto* profileId = window.findChild<QLabel*>(QStringLiteral("contactProfileAccountId"));
    auto* message = window.findChild<QPushButton*>(QStringLiteral("contactProfileMessageButton"));
    QVERIFY(profileStack && profileName && profileId && message);
    QCOMPARE(contentStack->currentWidget(), contactsPage);
    QCOMPARE(profileStack->currentIndex(), 1);
    QCOMPARE(profileName->text(), QStringLiteral("好友昵称"));
    QCOMPARE(profileId->text(), QStringLiteral("m_friend"));
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_CONTACT_PROFILE");
    if (!capture.isEmpty()) QVERIFY(profileStack->grab().save(QString::fromUtf8(capture)));
    message->click();
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    auto* messagesPage = window.findChild<QWidget*>(QStringLiteral("messagesPage"));
    QVERIFY(messagesPage != nullptr);
    QCOMPARE(contentStack->currentWidget(), messagesPage);
}

void MainWindowLayoutTest::composerResizeHandleAlignsWithEditorBorder_data() {
    QTest::addColumn<qreal>("zoom");
    for (const qreal zoom : {0.8, 1.0, 1.5, 2.0}) {
        QTest::newRow(QByteArray::number(zoom).constData()) << zoom;
    }
}

void MainWindowLayoutTest::composerResizeHandleAlignsWithEditorBorder() {
    QFETCH(qreal, zoom);
    struct RestoreZoom {
        qreal old;
        ~RestoreZoom() {
            UiZoom::setFactor(old);
        }
    } restore{UiZoom::factor()};
    UiZoom::setFactor(zoom);
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("messageComposerSplitter"));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(splitter != nullptr);
    QVERIFY(editor != nullptr);
    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);

    const QRect handleOnScreen(handle->mapToGlobal(QPoint(0, 0)), handle->size());
    const QRect editorOnScreen(editor->mapToGlobal(QPoint(0, 0)), editor->size());
    QCOMPARE(editorOnScreen.top(), handleOnScreen.bottom() + 1);
    QCOMPARE(editorOnScreen.center().x(), handleOnScreen.center().x());
}

void MainWindowLayoutTest::composerResizeHandleBlendsIntoCanvas() {
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.resize(1400, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("messageComposerSplitter"));
    QVERIFY(splitter != nullptr);
    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);
    const QImage image = window.grab().toImage();
    const qreal scale = image.devicePixelRatio();
    const QPoint center = handle->mapTo(&window, handle->rect().center());
    const QColor color = image.pixelColor(qRound(center.x() * scale), qRound(center.y() * scale));
    QVERIFY2(color.red() >= 250 && color.green() >= 250 && color.blue() >= 250,
             qPrintable(QStringLiteral("Composer divider is visible: %1").arg(color.name())));
}

void MainWindowLayoutTest::composerResizeCursorClearsAfterPointerLeaves() {
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("messageComposerSplitter"));
    QVERIFY(splitter != nullptr);
    QSplitterHandle* handle = splitter->handle(1);
    QVERIFY(handle != nullptr);

    QEvent enter(QEvent::Enter);
    QApplication::sendEvent(handle, &enter);
    QCOMPARE(handle->cursor().shape(), Qt::SplitVCursor);
    QEvent leave(QEvent::Leave);
    QApplication::sendEvent(handle, &leave);
    QCOMPARE(handle->cursor().shape(), Qt::ArrowCursor);
    QApplication::sendEvent(handle, &enter);
    QEvent ungrab(QEvent::UngrabMouse);
    QApplication::sendEvent(handle, &ungrab);
    QCOMPARE(handle->cursor().shape(), Qt::ArrowCursor);

    auto* agentButton = window.findChild<QPushButton*>(QStringLiteral("agentNavButton"));
    QVERIFY(agentButton != nullptr);
    agentButton->click();
    auto* agentSplitter = window.findChild<QSplitter*>(QStringLiteral("conversationSourceSplitter"));
    QVERIFY(agentSplitter != nullptr);
    QSplitterHandle* agentHandle = agentSplitter->handle(1);
    QVERIFY(agentHandle != nullptr);
    QApplication::sendEvent(agentHandle, &enter);
    QCOMPARE(agentHandle->cursor().shape(), Qt::SplitVCursor);
    QApplication::sendEvent(agentHandle, &leave);
    QCOMPARE(agentHandle->cursor().shape(), Qt::ArrowCursor);
}

// 拖动输入区分隔条时保留最新消息可见；布局变化不能让滚动锚点落进空白。
void MainWindowLayoutTest::composerResizeKeepsLatestMessageVisible() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));
    for (int index = 0; index < 30; ++index) app.sendText(QStringLiteral("message %1").arg(index));

    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    auto* splitter = window.findChild<QSplitter*>(QStringLiteral("messageComposerSplitter"));
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    QVERIFY(splitter && scroll);
    QScrollBar* bar = scroll->verticalScrollBar();
    // Showing the window posts its first content-layout pass. A debugger used
    // to hide this timing gap; exercise dragging only after that pass finished.
    QTRY_VERIFY_WITH_TIMEOUT(bar->maximum() > 0, 2000);
    bar->setValue(bar->maximum());
    const int oldHeight = scroll->height();
    QSplitterHandle* handle = splitter->handle(1);
    const QPoint start = handle->rect().center();
    const QPoint startGlobal = handle->mapToGlobal(start);
    QTest::mousePress(handle, Qt::LeftButton, Qt::NoModifier, start);
    bool latestVisibleDuringDrag = true;
    QString clippedDuringDrag;
    for (int step = 1; step <= 5; ++step) {
        const QPoint global = startGlobal - QPoint(0, step * 24);
        const QPoint local = handle->mapFromGlobal(global);
        QMouseEvent move(QEvent::MouseMove, QPointF(local), QPointF(global), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        QApplication::sendEvent(handle, &move);
        QCoreApplication::processEvents();
        if (bar->value() != bar->maximum()) {
            latestVisibleDuringDrag = false;
            clippedDuringDrag = QStringLiteral("step=%1 scroll=%2/%3").arg(step).arg(bar->value()).arg(bar->maximum());
            break;
        }
    }
    const QPoint finishGlobal = startGlobal - QPoint(0, 120);
    QTest::mouseRelease(handle, Qt::LeftButton, Qt::NoModifier, handle->mapFromGlobal(finishGlobal));
    QCoreApplication::processEvents();
    QVERIFY2(latestVisibleDuringDrag, qPrintable(clippedDuringDrag));
    QVERIFY(scroll->height() < oldHeight);
    QCOMPARE(bar->value(), bar->maximum());
    const QList<QWidget*> rows = window.findChildren<QWidget*>(QStringLiteral("messageRowOutgoing"));
    QVERIFY(!rows.isEmpty());
    QWidget* latest = rows.first();
    for (QWidget* row : rows) {
        if (row->mapTo(scroll->viewport(), QPoint(0, 0)).y() > latest->mapTo(scroll->viewport(), QPoint(0, 0)).y())
            latest = row;
    }
    const QRect latestRect(latest->mapTo(scroll->viewport(), QPoint(0, 0)), latest->size());
    QVERIFY2(latestRect.top() < scroll->viewport()->height() && latestRect.bottom() >= 0,
             qPrintable(QStringLiteral("latest row=%1..%2 viewport=%3 scroll=%4/%5")
                            .arg(latestRect.top())
                            .arg(latestRect.bottom())
                            .arg(scroll->viewport()->height())
                            .arg(bar->value())
                            .arg(bar->maximum())));
}

// 编辑器控件被会话共用，切换联系人时必须同时切换富文本草稿和引用。
void MainWindowLayoutTest::composerDraftAndQuoteStayWithTheirContact() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("peer-a"), QStringLiteral("A"));
    app.addContact(QStringLiteral("peer-b"), QStringLiteral("B"));
    app.selectPeer(QStringLiteral("peer-a"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* replyBar = window.findChild<QWidget*>(QStringLiteral("pendingReplyBar"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(replyBar != nullptr);
    QVERIFY(send != nullptr);

    editor->setPlainText(QStringLiteral("unsent draft for A"));
    RemoteIMMessage quoted;
    quoted.fromUserId = QStringLiteral("peer-a");
    quoted.toUserId = QStringLiteral("desktop-user");
    quoted.text = QStringLiteral("A's message");
    window.beginReplyTo(quoted);
    QVERIFY(replyBar->isVisible());

    app.selectPeer(QStringLiteral("peer-b"));
    QCOMPARE(editor->toPlainText(), QString());
    QVERIFY(!replyBar->isVisible());
    window.beginReplyTo(quoted);
    QVERIFY(!replyBar->isVisible());
    editor->setPlainText(QStringLiteral("unsent draft for B"));

    app.selectPeer(QStringLiteral("peer-a"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("unsent draft for A"));
    QVERIFY(replyBar->isVisible());
    app.selectPeer(QStringLiteral("peer-b"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("unsent draft for B"));
    QVERIFY(!replyBar->isVisible());

    send->click();
    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("peer-b"));
    QCOMPARE(fakeClient->lastText(), QStringLiteral("unsent draft for B"));
    const QList<RemoteIMMessage> sent = app.chatState().messagesWith(QStringLiteral("peer-b"));
    QVERIFY(!sent.isEmpty());
    QVERIFY(!sent.last().hasQuote);
    app.selectPeer(QStringLiteral("peer-a"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("unsent draft for A"));
    QVERIFY(replyBar->isVisible());
}

void MainWindowLayoutTest::remoteHoverTooltipUsesLightOutline_data() {
    QTest::addColumn<qreal>("zoom");
    QTest::addColumn<QString>("preset");
    QTest::newRow("small") << 0.8 << QStringLiteral("small");
    QTest::newRow("standard") << 1.0 << QStringLiteral("standard");
    QTest::newRow("large") << 1.5 << QStringLiteral("large");
    QTest::newRow("extraLarge") << 2.0 << QStringLiteral("extraLarge");
}

void MainWindowLayoutTest::remoteHoverTooltipUsesLightOutline() {
    QFETCH(qreal, zoom);
    QFETCH(QString, preset);
    const qreal oldZoom = UiZoom::factor();
    const QString oldPreset = UiZoom::textPreset();
    const QFont oldFont = QApplication::font();
    const auto restore = qScopeGuard([=] {
        UiZoom::setFactor(oldZoom);
        UiZoom::setTextPreset(oldPreset);
        UiZoom::refreshText();
        QApplication::setFont(oldFont);
    });
    UiZoom::setFactor(zoom);
    UiZoom::setTextPreset(preset);
    UiZoom::refreshText();
    RemoteIMApplication app(QStringLiteral("owned-tooltip"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned peer"));
    app.selectPeer(QStringLiteral("owned-peer"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* button = window.findChild<QPushButton*>(QStringLiteral("remoteDesktopButton"));
    QVERIFY(button && !button->toolTip().isEmpty());
    const QPoint center = button->rect().center();
    const bool fade = QApplication::isEffectEnabled(Qt::UI_FadeTooltip);
    const bool animate = QApplication::isEffectEnabled(Qt::UI_AnimateTooltip);
    const auto effects = qScopeGuard([=] {
        QApplication::setEffectEnabled(Qt::UI_FadeTooltip, fade);
        QApplication::setEffectEnabled(Qt::UI_AnimateTooltip, animate);
    });
    // Render the terminal tooltip surface without an OS animation's transient window.
    QApplication::setEffectEnabled(Qt::UI_FadeTooltip, false);
    QApplication::setEffectEnabled(Qt::UI_AnimateTooltip, false);
    QHelpEvent hover(QEvent::ToolTip, center, button->mapToGlobal(center));
    QApplication::sendEvent(button, &hover); // Hover only: never request a real remote desktop.
    // Offline fixtures disable this action, so QWidget may suppress the help event.
    // Use its ordinary tooltip renderer with the same text, anchor and owner.
    QToolTip::showText(button->mapToGlobal(center), button->toolTip(), button);
    QWidget* tooltip = nullptr;
    const auto locate = [&] {
        for (auto* widget : QApplication::topLevelWidgets()) {
            if (widget->objectName() == QStringLiteral("qtooltip_label") && widget->isVisible()) {
                tooltip = widget;
                return true;
            }
        }
        return false;
    };
    const auto hide = qScopeGuard([] { QToolTip::hideText(); });
    QTRY_VERIFY(locate());
    qInfo() << "HOVER_GEOMETRY" << tooltip->size() << "font" << tooltip->font().pixelSize()
            << "metadata" << UiZoom::textPixels(UiZoom::TextRole::Metadata)
            << "fontHeight" << tooltip->fontMetrics().height()
            << "margin" << qobject_cast<QLabel*>(tooltip)->margin()
            << "contents" << tooltip->contentsMargins();
    QCOMPARE(tooltip->font().pixelSize(), UiZoom::textPixels(UiZoom::TextRole::Metadata));
    QVERIFY(tooltip->height() <= tooltip->fontMetrics().height() + qMax(16, UiZoom::s(16)));
    const QImage pixels = tooltip->grab().toImage();
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_TOOLTIP");
    if (!capture.isEmpty()) {
        const QFileInfo file(QString::fromUtf8(capture));
        const QString name = file.completeBaseName() + '-' + QString::fromLatin1(QTest::currentDataTag()) + ".png";
        QVERIFY(pixels.save(QDir(file.absolutePath()).filePath(name)));
    }
    const int middle = pixels.width() / 2;
    QCOMPARE(pixels.pixelColor(middle, 0), QColor(QStringLiteral("#dedede")));
    QCOMPARE(pixels.pixelColor(middle, pixels.height() - 3), QColor(Qt::white));
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("owned-peer"));
}

void MainWindowLayoutTest::inlineImageTypingReusesDecodedResource() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-composer.png"));
    QImage image(3840, 2160, QImage::Format_RGB32);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x)
            line[x] = qRgb(x % 256, y % 256, (x + y) % 256);
    }
    QVERIFY(image.save(path, "PNG"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned peer"));
    app.selectPeer(QStringLiteral("owned-peer"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    QVERIFY(editor);
    editor->setFocus();
    const auto typeSample = [&] {
        QElapsedTimer clock;
        qint64 keys = 0, paint = 0;
        for (int index = 0; index < 30; ++index) {
            clock.start();
            QTest::keyClick(editor, Qt::Key_A);
            keys += clock.nsecsElapsed();
            clock.restart();
            editor->viewport()->repaint();
            QApplication::processEvents();
            paint += clock.nsecsElapsed();
        }
        return QPair<qint64, qint64>(keys, paint);
    };
    const auto plain = typeSample();
    editor->clear();
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(path)});
    dropOnComposer(editor, &mime);
    QVERIFY(editor->toPlainText().isEmpty());
    auto* thumb = editor->parentWidget()->findChild<QLabel*>("draftImageThumbnail");
    QVERIFY(thumb && thumb->isVisible());
    QTRY_VERIFY(!thumb->pixmap().isNull());
    const QPixmap first = thumb->pixmap();
    const auto attached = typeSample();
    const QPixmap reused = thumb->pixmap();
    qInfo() << "owned-composer-30-keys ns: plain key/paint" << plain
            << "3840x2160 key/paint" << attached
            << "resource-reused" << (first.cacheKey() == reused.cacheKey());
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_INLINE_TYPING");
    if (!capture.isEmpty()) QVERIFY(editor->grab().save(QString::fromUtf8(capture)));
    // Typing must not trigger another decode or replace the attachment preview.
    // This identity check is deterministic; elapsed times are evidence, not a flaky gate.
    QCOMPARE(reused.cacheKey(), first.cacheKey());
    QCOMPARE(editor->toPlainText().count(QLatin1Char('a')), 30);
    QVERIFY(QFileInfo::exists(path));
}

void MainWindowLayoutTest::attachmentDraftStaysWithItsContact() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = QDir(directory.path()).filePath(QStringLiteral("draft.png"));
    QImage image(32, 24, QImage::Format_RGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(imagePath, "PNG"));

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("peer-a"), QStringLiteral("A"));
    app.addContact(QStringLiteral("peer-b"), QStringLiteral("B"));
    app.selectPeer(QStringLiteral("peer-a"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imagePath)});
    dropOnComposer(editor, &mime);
    auto* strip = editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip");
    QVERIFY(strip && strip->isVisible() && editor->toPlainText().isEmpty());

    app.selectPeer(QStringLiteral("peer-b"));
    QVERIFY(!strip->isVisible());
    QCOMPARE(editor->toPlainText(), QString());
    editor->setPlainText(QStringLiteral("B text"));
    app.selectPeer(QStringLiteral("peer-a"));
    QVERIFY(strip->isVisible() && editor->toPlainText().isEmpty());
    send->click();
    QCOMPARE(fakeClient->lastImagePeerId(), QStringLiteral("peer-a"));
    QCOMPARE(fakeClient->lastImagePath(), imagePath);
    app.selectPeer(QStringLiteral("peer-b"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("B text"));
}

void MainWindowLayoutTest::sentImageDoesNotReturnAsDraftDuringConversationChange() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString imagePath = directory.filePath(QStringLiteral("sent.png"));
    QImage image(120, 90, QImage::Format_RGB32);
    image.fill(Qt::green);
    QVERIFY(image.save(imagePath, "PNG"));

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("peer-a"), QStringLiteral("A"));
    app.addContact(QStringLiteral("peer-b"), QStringLiteral("B"));
    app.selectPeer(QStringLiteral("peer-a"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor != nullptr);
    QVERIFY(send != nullptr);
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(imagePath)});
    dropOnComposer(editor, &mime);
    editor->insertPlainText(QStringLiteral("First with image"));

    bool switched = false;
    connect(&app, &RemoteIMApplication::stateChanged, &window, [&] {
        if (switched || app.chatState().selectedPeerId() != QStringLiteral("peer-a")) return;
        const auto messages = app.chatState().messagesWith(QStringLiteral("peer-a"));
        if (messages.isEmpty() || !messages.last().hasImage) return;
        switched = true;
        app.selectPeer(QStringLiteral("peer-b"));
    });
    send->click();
    QVERIFY(switched);
    app.selectPeer(QStringLiteral("peer-a"));
    QVERIFY(!editor->parentWidget()->findChild<QScrollArea*>("creatorImageStrip")->isVisible());
    editor->insertPlainText(QStringLiteral("Second text only"));
    send->click();
    QCOMPARE(fakeClient->lastText(), QStringLiteral("Second text only"));
    const auto messages = app.chatState().messagesWith(QStringLiteral("peer-a"));
    QCOMPARE(messages.size(), 2);
    QVERIFY(messages.first().hasImage);
    QVERIFY(!messages.last().hasImage);
    const QString capturePath = qEnvironmentVariable("MAICHAT_REPEAT_IMAGE_CAPTURE");
    if (!capturePath.isEmpty()) {
        QTest::qWait(150);
        QVERIFY(window.grab().save(capturePath));
    }
}

void MainWindowLayoutTest::contactsCurrentSelectionDoesNotLeaveContactsPage() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user-1"), QStringLiteral("iPhone 1"));
    app.addContact(QStringLiteral("phone-user-2"), QStringLiteral("iPhone 2"));

    MainWindow window(app);
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contactsPage = window.findChild<QWidget*>(QStringLiteral("contactsPage"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));

    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contactsPage != nullptr);
    QVERIFY(contentStack != nullptr);
    QVERIFY(contactsList != nullptr);

    contactsNavButton->click();
    QCOMPARE(contentStack->currentWidget(), contactsPage);

    contactsList->setCurrentRow(0);

    QCOMPARE(contentStack->currentWidget(), contactsPage);
}

void MainWindowLayoutTest::remoteDesktopSettingsHaveNoDeviceList() {
    ScopedNotificationSettings isolatedSettings;
    RemoteIMApplication app(QStringLiteral("remote-settings-test"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    auto* settingsButton = window.findChild<QPushButton*>(QStringLiteral("preferencesNavButton"));
    QVERIFY(settingsButton);
    settingsButton->click();

    QWidget* remotePanel = nullptr;
    for (QLabel* label : window.findChildren<QLabel*>()) {
        if (label->text() == QStringLiteral("远程桌面")) remotePanel = label->parentWidget();
    }
    QVERIFY(remotePanel);
    QStringList titles;
    for (QLabel* label : remotePanel->findChildren<QLabel*>()) {
        QVERIFY(!label->text().contains(QStringLiteral("允许连入的设备")));
        QVERIFY(!label->text().contains(QStringLiteral("允许列表")));
        titles.append(label->text());
    }
    QVERIFY(titles.contains(QStringLiteral("被控模式")));
    QVERIFY(titles.contains(QStringLiteral("访问密码")));
    QVERIFY(titles.contains(QStringLiteral("允许远程控制")));

    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_REMOTE_DESKTOP_SETTINGS");
    if (!capture.isEmpty()) {
        window.show();
        QCoreApplication::processEvents();
        QVERIFY(remotePanel->grab().save(QString::fromUtf8(capture)));
    }
}

void MainWindowLayoutTest::settingsTextSizeOffersSmallAndPreservesExistingChoices_data() {
    QTest::addColumn<QString>("preset");
    for (const char* preset : {"small", "standard", "large", "extraLarge"})
        QTest::newRow(preset) << QString::fromLatin1(preset);
}

void MainWindowLayoutTest::settingsTextSizeOffersSmallAndPreservesExistingChoices() {
    QFETCH(QString, preset);
    ScopedNotificationSettings isolatedSettings;
    const QString previousPreset = UiZoom::textPreset();
    const qreal previousZoom = UiZoom::factor();
    const QFont previousFont = QApplication::font();
    const auto restore = qScopeGuard([&] {
        UiZoom::setTextPreset(previousPreset);
        UiZoom::setFactor(previousZoom);
        UiZoom::refreshText();
        QApplication::setFont(previousFont);
    });
    UiZoom::setFactor(1.0);
    UiZoom::setTextPreset(preset);
    RemoteIMApplication app(QStringLiteral("text-size-preferences-fixture"), std::make_unique<FakeRemoteIMClient>());
    {
        MainWindow window(app);
        auto* choice = window.findChild<QComboBox*>(QStringLiteral("settingsTextSize"));
        QVERIFY(choice);
        QCOMPARE(choice->count(), 4);
        const QStringList labels{QStringLiteral("小"), QStringLiteral("标准"), QStringLiteral("大"), QStringLiteral("特大")};
        const QStringList presets{QStringLiteral("small"), QStringLiteral("standard"), QStringLiteral("large"), QStringLiteral("extraLarge")};
        for (int index = 0; index < labels.size(); ++index) {
            QCOMPARE(choice->itemText(index), labels.at(index));
            QCOMPARE(choice->itemData(index).toString(), presets.at(index));
        }
        QCOMPARE(choice->currentData().toString(), preset);
        choice->setCurrentIndex(choice->findData(QStringLiteral("small")));
        QCOMPARE(UiZoom::textPreset(), QStringLiteral("small"));
        QCOMPARE(UiZoom::textPixels(UiZoom::TextRole::Body), 14);
        QCOMPARE(QSettings().value(QStringLiteral("ui/textSize")).toString(), QStringLiteral("small"));
    }
    MainWindow reopened(app);
    auto* choice = reopened.findChild<QComboBox*>(QStringLiteral("settingsTextSize"));
    QVERIFY(choice);
    QCOMPARE(choice->currentData().toString(), QStringLiteral("small"));
    const QString capture = qEnvironmentVariable("MAICHAT_SMALL_TEXT_CAPTURE");
    if (!capture.isEmpty() && preset == QStringLiteral("small")) {
        QVERIFY(QDir().mkpath(capture));
        reopened.resize(1100, 760);
        reopened.show();
        QVERIFY(QTest::qWaitForWindowExposed(&reopened));
        auto* preferences = reopened.findChild<QPushButton*>(QStringLiteral("preferencesNavButton"));
        QVERIFY(preferences);
        QTest::mouseClick(preferences, Qt::LeftButton);
        QTRY_VERIFY(choice->isVisible());
        QVERIFY(reopened.grab().save(QDir(capture).filePath(QStringLiteral("small-font-settings.png"))));
        choice->showPopup();
        QTRY_VERIFY(choice->view()->window()->isVisible());
        QVERIFY(choice->view()->window()->grab().save(
            QDir(capture).filePath(QStringLiteral("small-font-options.png"))));
        choice->hidePopup();
    }
}

// 同一个真实主窗口中往返个人与应用设置，不重建窗口或触碰账号状态。
void MainWindowLayoutTest::profileAndPreferencesHaveSeparateNavigation() {
    ScopedNotificationSettings isolatedSettings;
    RemoteIMApplication app(QStringLiteral("profile-preferences-fixture"),
                            std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("m_profile_fixture"); });
    window.setMaiChatNicknameProvider([] { return QStringLiteral("个人资料样本"); });
    window.setMaiChatNicknameUpdater([](const QString&, RemoteIMCompletion) {});
    window.setMaiChatPasswordSetter(
        [](const QString&, std::function<void(const QString&)>) {},
        [] { return QStringLiteral("profile-fixture-session"); });
    window.setLogoutHandler([] {});
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* myNav = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    QVERIFY(myNav && stack);
    QTest::mouseClick(myNav, Qt::LeftButton);
    const QString captures = QString::fromUtf8(qgetenv("MAICHAT_PROFILE_SETTINGS_CAPTURE_DIR"));
    if (!captures.isEmpty()) QVERIFY(window.grab().save(captures + "/my-page.png"));
    auto* profile = window.findChild<QWidget*>(QStringLiteral("profilePage"));
    auto* preferences = window.findChild<QWidget*>(QStringLiteral("settingsPage"));
    QVERIFY(profile && preferences);
    QCOMPARE(stack->currentWidget(), profile);
    QVERIFY(profile->findChild<QWidget*>(QStringLiteral("selfProfileCard")));
    QVERIFY(profile->findChild<QLabel*>(QStringLiteral("selfProfileId")));
    QVERIFY(!profile->findChild<QComboBox*>(QStringLiteral("settingsFontFamily")));
    QVERIFY(!profile->findChild<QCheckBox*>(QStringLiteral("settingsDoNotDisturb")));
    auto* settingsNav = window.findChild<QPushButton*>(QStringLiteral("preferencesNavButton"));
    QVERIFY(settingsNav);
    QVERIFY(settingsNav->isVisible());
    QCOMPARE(settingsNav->accessibleName(), QStringLiteral("设置"));
    QVERIFY(!settingsNav->icon().isNull());
    QCOMPARE(settingsNav->size(), myNav->size());
    QCOMPARE(settingsNav->x(), myNav->x());
    QVERIFY(settingsNav->y() >= myNav->geometry().bottom());
    QVERIFY(!profile->findChild<QPushButton*>(QStringLiteral("profileSettingsButton")));
    QTest::mouseClick(settingsNav, Qt::LeftButton);
    QCOMPARE(stack->currentWidget(), preferences);
    QVERIFY(!preferences->findChild<QWidget*>(QStringLiteral("selfProfileCard")));
    QVERIFY(!preferences->findChild<QPushButton*>(QStringLiteral("settingsLogoutButton")));
    QVERIFY(preferences->findChild<QComboBox*>(QStringLiteral("settingsFontFamily")));
    QVERIFY(preferences->findChild<QComboBox*>(QStringLiteral("settingsTextSize")));
    QVERIFY(preferences->findChild<QCheckBox*>(QStringLiteral("settingsDoNotDisturb")));
    QVERIFY(settingsNav->property("selected").toBool());
    QVERIFY(!myNav->property("selected").toBool());
    if (!captures.isEmpty()) QVERIFY(window.grab().save(captures + "/preferences-page.png"));
    QTest::mouseClick(myNav, Qt::LeftButton);
    QVERIFY(myNav->property("selected").toBool());
    QVERIFY(!settingsNav->property("selected").toBool());
    QCOMPARE(stack->currentWidget(), profile);
    QCOMPARE(profile->findChild<QLabel*>(QStringLiteral("selfProfileId"))->text(),
             QStringLiteral("MaiChat 账号  m_profile_fixture"));
    auto* messages = window.findChild<QPushButton*>(QStringLiteral("messagesNavButton"));
    QVERIFY(messages);
    QTest::mouseClick(messages, Qt::LeftButton);
    QTest::mouseClick(myNav, Qt::LeftButton);
    QCOMPARE(stack->currentWidget(), profile);
    window.resize(window.minimumSize());
    QCoreApplication::processEvents();
    auto* body = profile->findChild<QWidget*>(QStringLiteral("profileBody"));
    auto* scroll = profile->findChild<QScrollArea*>(QStringLiteral("profileScroll"));
    QVERIFY(body && scroll);
    QVERIFY(body->width() <= scroll->viewport()->width());
    for (const char* name : {"selfProfileId", "settingsNicknameButton", "settingsLogoutButton"}) {
        auto* control = body->findChild<QWidget*>(QString::fromLatin1(name));
        QVERIFY(control);
        QVERIFY(body->rect().contains(QRect(control->mapTo(body, QPoint()), control->size())));
    }
}

void MainWindowLayoutTest::settingsNavigationShowsAccountWithoutDiagnostics() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.setMaiChatNicknameProvider([] { return QStringLiteral("昵称测试"); });
    window.setMaiChatNicknameUpdater([](const QString&, RemoteIMCompletion) {});
    auto* settingsNavButton = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    QVERIFY(settingsNavButton != nullptr);

    settingsNavButton->click();

    auto* settingsPage = window.findChild<QWidget*>(QStringLiteral("profilePage"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* accountValue = window.findChild<QLabel*>(QStringLiteral("selfProfileId"));
    auto* nicknameValue = window.findChild<QLabel*>(QStringLiteral("selfProfileName"));
    auto* nicknameButton = window.findChild<QPushButton*>(QStringLiteral("settingsNicknameButton"));
    QVERIFY(settingsPage != nullptr);
    QVERIFY(contentStack != nullptr);
    QCOMPARE(contentStack->currentWidget(), settingsPage);
    QVERIFY(accountValue != nullptr);
    QVERIFY(nicknameValue != nullptr);
    QVERIFY(nicknameButton != nullptr);
    QCOMPARE(accountValue->text(), QStringLiteral("MaiChat 账号  desktop-user"));
    QCOMPARE(nicknameValue->text(), QStringLiteral("昵称测试"));
    QVERIFY(nicknameButton->isEnabled());
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_SETTINGS");
    if (!capture.isEmpty()) {
        window.show();
        QCoreApplication::processEvents();
        QVERIFY(settingsPage->grab().save(QString::fromUtf8(capture)));
    }
    for (const char* name :
         {"settingsConnectionValue", "settingsSdkAppIdValue", "settingsSignatureValue", "settingsAgentModelValue"}) {
        QVERIFY(settingsPage->findChild<QLabel*>(QString::fromLatin1(name)) == nullptr);
    }
    // 设置页的值应是只读标签而非输入框；导航栏的搜索框是唯一合法的 QLineEdit。
    QVERIFY(settingsPage->findChildren<QLineEdit*>().isEmpty());
}

void MainWindowLayoutTest::conversationAvatarLoadsWhenWindowIsCreatedAfterConnection() {
    ScopedNotificationSettings settings;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AvatarHttpServer server;
    QVERIFY(server.listen());
    QImage red(32, 32, QImage::Format_RGB32);
    red.fill(QColor(230, 20, 20));
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(red.save(&buffer, "PNG"));
    server.servePng(png);
    const QString url = QStringLiteral("http://127.0.0.1:%1/owned-late-window-%2.png")
                            .arg(server.serverPort())
                            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString cache = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(
        QStringLiteral("avatars/") +
        QString::fromLatin1(QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha256).toHex()) +
        QStringLiteral(".png"));
    QVERIFY(!QFileInfo::exists(cache));
    const auto cleanup = qScopeGuard([&] { QFile::remove(cache); });
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-late-avatar-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(directory.filePath(QStringLiteral("owned-im.db"))));
    app.connectToService(123, QStringLiteral("owned-unused-signature"));
    QTRY_VERIFY(app.connectionReady());
    fake->contactsReceived({RemoteIMContact{QStringLiteral("owned-avatar-peer"), QStringLiteral("Owned photo"), url}});
    MainWindow window(app);
    window.show();
    const auto drain = qScopeGuard([&] {
        if (server.requests.load() > 0)
            (void)QTest::qWaitFor([&] { return QFileInfo::exists(cache); }, 3000);
    });
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* conversations = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(conversations && conversations->count() == 1);
    // The ordinary window must initialize request admission from the current
    // connection; no future connectionChanged signal is promised.
    QTRY_VERIFY_WITH_TIMEOUT(server.requests.load() > 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(cache), 3000);
}

void MainWindowLayoutTest::conversationAvatarRepaintsViewportAfterColdDownload() {
    ScopedNotificationSettings settings;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    AvatarHttpServer server;
    QVERIFY(server.listen());
    server.holdResponses();
    QImage red(32, 32, QImage::Format_RGB32);
    red.fill(QColor(230, 20, 20));
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(red.save(&buffer, "PNG"));
    server.servePng(png);
    const QString url = QStringLiteral("http://127.0.0.1:%1/owned-viewport-%2.png")
                            .arg(server.serverPort())
                            .arg(QUuid::createUuid().toString(QUuid::WithoutBraces));
    const QString cache = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation)).filePath(
        QStringLiteral("avatars/") +
        QString::fromLatin1(QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha256).toHex()) +
        QStringLiteral(".png"));
    QVERIFY(!QFileInfo::exists(cache));
    const auto cleanup = qScopeGuard([&] { QFile::remove(cache); });
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owned-viewport-avatar-user"), std::move(client),
                            std::make_unique<LocalMessageDatabase>(directory.filePath(QStringLiteral("owned-im.db"))));
    MainWindow window(app);
    window.show();
    const auto drain = qScopeGuard([&] {
        server.releaseResponses();
        if (server.requests.load() > 0)
            (void)QTest::qWaitFor([&] { return QFileInfo::exists(cache); }, 3000);
    });
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    app.connectToService(123, QStringLiteral("owned-unused-signature"));
    QTRY_VERIFY(app.connectionReady());
    fake->contactsReceived({RemoteIMContact{QStringLiteral("owned-avatar-peer"), QStringLiteral("Owned photo"), url}});
    auto* conversations = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(conversations && conversations->count() == 1);
    QTRY_VERIFY_WITH_TIMEOUT(server.requests.load() > 0, 3000);
    QTest::qWait(150); // Let the initial fallback/connection layout settle while HTTP is held.
    QVERIFY(!QFileInfo::exists(cache));
    const QRect row = conversations->visualItemRect(conversations->item(0));
    const QPoint avatarPoint(row.left() + UiZoom::s(32), row.top() + 2 + UiZoom::s(30));
    AvatarViewportPaintObserver observer(cache, avatarPoint);
    conversations->viewport()->installEventFilter(&observer);
    server.releaseResponses();
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(cache), 3000);
    QTRY_VERIFY_WITH_TIMEOUT(observer.readyPaints > 0, 3000);
    // Only after observing a real paint, inspect one static frame. Polling grab()
    // above would itself repaint the viewport and hide a missed-update defect.
    const QPixmap frame = conversations->viewport()->grab();
    const QColor actual = frame.toImage().pixelColor(
        qRound(avatarPoint.x() * frame.devicePixelRatioF()), qRound(avatarPoint.y() * frame.devicePixelRatioF()));
    QVERIFY(actual.red() > 200 && actual.green() < 80 && actual.blue() < 80);
}

void MainWindowLayoutTest::settingsAvatarUpdatesWhenSelfProfileArrives() {
    AvatarHttpServer server;
    QVERIFY(server.listen());
    QImage red(32, 32, QImage::Format_RGB32);
    red.fill(QColor(230, 20, 20));
    QByteArray png;
    QBuffer imageBuffer(&png);
    QVERIFY(imageBuffer.open(QIODevice::WriteOnly));
    QVERIFY(red.save(&imageBuffer, "PNG"));
    std::atomic<int>& requests = server.requests;
    server.servePng(png);
    auto client = std::make_unique<FakeRemoteIMClient>();
    FakeRemoteIMClient* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    window.show();
    auto* settings = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    auto* avatar = window.findChild<QLabel*>(QStringLiteral("selfProfileAvatar"));
    QVERIFY(settings && avatar);
    settings->click();
    const QString url = QStringLiteral("http://127.0.0.1:%1/avatar.png").arg(server.serverPort());
    fake->selfProfileReceived(QStringLiteral("desktop-user"), QStringLiteral("真实头像"), url);
    QVERIFY(avatar->property("avatarRequestsEnabled").toBool());
    QCOMPARE(avatar->accessibleName(), QStringLiteral("真实头像"));
    QTRY_VERIFY_WITH_TIMEOUT(requests > 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(
        [&] {
            const QColor center = avatar->grab().toImage().pixelColor(avatar->width() / 2, avatar->height() / 2);
            return center.red() > 200 && center.green() < 80 && center.blue() < 80;
        }(),
        3000);
    const QByteArray capture = qgetenv("MAICHAT_AVATAR_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(capture)));
}

void MainWindowLayoutTest::settingsAvatarReadsTinyWebpFromMemory() {
    AvatarHttpServer server;
    QVERIFY(server.listen());
    server.servePng(QByteArray::fromHex(
        "524946461e000000574542505650384c110000002f0fc0020007d0b1b6b4b1ff8188e87f0000"));
    auto client = std::make_unique<FakeRemoteIMClient>();
    FakeRemoteIMClient* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-owned-webp-avatar"), std::move(client));
    MainWindow window(app);
    window.show();
    auto* settings = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    auto* avatar = window.findChild<QLabel*>(QStringLiteral("selfProfileAvatar"));
    QVERIFY(settings && avatar);
    settings->click();
    const QString url = QStringLiteral("http://127.0.0.1:%1/owned-tiny.webp").arg(server.serverPort());
    fake->selfProfileReceived(QStringLiteral("desktop-owned-webp-avatar"), QStringLiteral("Owned fixture"), url);
    QTRY_VERIFY_WITH_TIMEOUT(server.requests > 0, 3000);
    QTRY_VERIFY_WITH_TIMEOUT([&] {
        const QColor center = avatar->grab().toImage().pixelColor(avatar->width() / 2, avatar->height() / 2);
        return qAbs(center.red() - 45) <= 3 && qAbs(center.green() - 99) <= 3 &&
               qAbs(center.blue() - 141) <= 3;
    }(), 3000);
}

void MainWindowLayoutTest::settingsAvatarSurvivesNetworkLossAfterRestart() {
    const QByteArray childUrl = qgetenv("MAICHAT_AVATAR_CACHE_CHILD_URL");
    auto client = std::make_unique<FakeRemoteIMClient>();
    FakeRemoteIMClient* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-cache-user"), std::move(client));
    MainWindow window(app);
    window.show();
    auto* avatar = window.findChild<QLabel*>(QStringLiteral("selfProfileAvatar"));
    auto* settings = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    QVERIFY(avatar && settings);
    settings->click();

    const auto isRed = [avatar] {
        const QColor center = avatar->grab().toImage().pixelColor(avatar->width() / 2, avatar->height() / 2);
        return center.red() > 200 && center.green() < 80 && center.blue() < 80;
    };
    if (!childUrl.isEmpty()) {
        fake->selfProfileReceived(QStringLiteral("desktop-cache-user"), QStringLiteral("Cached"),
                                  QString::fromUtf8(childUrl));
        QTRY_VERIFY_WITH_TIMEOUT(isRed(), 3000);
        return;
    }

    AvatarHttpServer server;
    QVERIFY(server.listen());
    QImage red(32, 32, QImage::Format_RGB32);
    red.fill(QColor(230, 20, 20));
    QByteArray png;
    QBuffer imageBuffer(&png);
    QVERIFY(imageBuffer.open(QIODevice::WriteOnly));
    QVERIFY(red.save(&imageBuffer, "PNG"));
    server.servePng(png);
    const QString url = QStringLiteral("http://127.0.0.1:%1/cache-avatar.png").arg(server.serverPort());
    const QString cachePath =
        QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
            .filePath(QStringLiteral("avatars/") +
                      QString::fromLatin1(QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Sha256).toHex()) +
                      QStringLiteral(".png"));
    QFile::remove(cachePath);
    fake->selfProfileReceived(QStringLiteral("desktop-cache-user"), QStringLiteral("Cached"), url);
    QTRY_VERIFY_WITH_TIMEOUT(isRed(), 3000);
    QVERIFY(QFileInfo::exists(cachePath));
    server.close();

    QProcess child;
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("MAICHAT_AVATAR_CACHE_CHILD_URL"), url);
    child.setProcessEnvironment(environment);
    child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("settingsAvatarSurvivesNetworkLossAfterRestart")});
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
    QFile::remove(cachePath);
}

void MainWindowLayoutTest::settingsAvatarLoadsRealProfileUrl() {
    const QByteArray url = qgetenv("MAICHAT_AVATAR_LIVE_URL");
    if (url.isEmpty()) QSKIP("No live avatar URL supplied");
    auto client = std::make_unique<FakeRemoteIMClient>();
    FakeRemoteIMClient* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-live-avatar-user"), std::move(client));
    MainWindow window(app);
    window.show();
    auto* settings = window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"));
    auto* avatar = window.findChild<QLabel*>(QStringLiteral("selfProfileAvatar"));
    auto* navAvatar = window.findChild<QLabel*>(QStringLiteral("navLogo"));
    QVERIFY(settings && avatar && navAvatar);
    settings->click();
    const QImage fallback = avatar->grab().toImage();
    const QImage navFallback = navAvatar->grab().toImage();
    fake->selfProfileReceived(QStringLiteral("desktop-live-avatar-user"), QStringLiteral("Real profile"),
                              QString::fromUtf8(url));
    QTRY_VERIFY_WITH_TIMEOUT(avatar->grab().toImage() != fallback, 20000);
    QTRY_VERIFY_WITH_TIMEOUT(navAvatar->grab().toImage() != navFallback, 20000);
    const QByteArray capture = qgetenv("MAICHAT_AVATAR_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(capture)));
}

void MainWindowLayoutTest::settingsLogoutRequiresConfirmationAndCallsHandler() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    auto* button = window.findChild<QPushButton*>(QStringLiteral("settingsLogoutButton"));
    QVERIFY(button != nullptr);
    QCOMPARE(button->text(), QStringLiteral("退出登录"));
    QVERIFY(!button->isEnabled());

    bool loggedOut = false;
    window.setLogoutHandler([&loggedOut] { loggedOut = true; });
    QVERIFY(button->isEnabled());
    bool sawCancel = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = window.findChild<QDialog*>(QStringLiteral("appMessageDialog"));
        auto* cancel = dialog ? dialog->findChild<QPushButton*>(QStringLiteral("appMessageCancel")) : nullptr;
        sawCancel = cancel != nullptr;
        if (cancel) cancel->click();
    });
    button->click();
    QVERIFY(sawCancel);
    QVERIFY(!loggedOut);

    bool sawConfirm = false;
    QTimer::singleShot(0, &window, [&] {
        auto* dialog = window.findChild<QDialog*>(QStringLiteral("appMessageDialog"));
        auto* confirm = dialog ? dialog->findChild<QPushButton*>(QStringLiteral("appMessageDanger")) : nullptr;
        sawConfirm = confirm != nullptr;
        if (confirm) confirm->click();
    });
    button->click();
    QVERIFY(sawConfirm);
    QVERIFY(loggedOut);
    QVERIFY(!button->isEnabled());
}

void MainWindowLayoutTest::leftNavigationRailIsResizableAndWider() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    auto* rootNavigationSplitter = window.findChild<QSplitter*>(QStringLiteral("rootNavigationSplitter"));
    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    QVERIFY(rootNavigationSplitter != nullptr);
    QVERIFY(navRail != nullptr);
    QVERIFY(contactsNavButton != nullptr);
    QCOMPARE(rootNavigationSplitter->orientation(), Qt::Horizontal);
    QVERIFY(rootNavigationSplitter->childrenCollapsible() == false);
    // 导航按钮按需求只留图标：文字移到 accessibleName / tooltip。这里同时钉住三点——
    // 确实没有文字、仍能认出是哪个入口、图标没漏设（只去文字不给图标就成了空按钮）。
    QVERIFY(contactsNavButton->text().isEmpty());
    QCOMPARE(contactsNavButton->accessibleName(), QStringLiteral("好友列表"));
    QVERIFY(!contactsNavButton->icon().isNull());
    // 纯图标之后导航栏按需求收窄，并且不再可拉伸：min==max 才能保证它不会被
    // splitter 拖回原来那么宽。
    QVERIFY2(navRail->maximumWidth() <= 96, "导航栏应当是窄条，不该再占一整列");
    QCOMPARE(navRail->minimumWidth(), navRail->maximumWidth());
    QCOMPARE(rootNavigationSplitter->handleWidth(), 1);

    // 一列图标的尺寸必须一致：混用尺寸时肉眼看到的就是「有的大有的小」，
    // 而每个按钮单独看都正常，所以要横向比。
    const QList<QPushButton*> navButtons{window.findChild<QPushButton*>(QStringLiteral("messagesNavButton")),
                                         window.findChild<QPushButton*>(QStringLiteral("cloudNavButton")),
                                         window.findChild<QPushButton*>(QStringLiteral("agentNavButton")),
                                         contactsNavButton,
                                         window.findChild<QPushButton*>(QStringLiteral("settingsNavButton"))};
    for (QPushButton* button : navButtons) {
        QVERIFY(button != nullptr);
        QCOMPARE(button->iconSize(), navButtons.first()->iconSize());
    }

    // 纯图标导航栏里，图标是四个入口唯一的辨识依据，太小就只能靠位置记。
    // 但放大图标最容易越过的界线是「图标撑出按钮被裁掉」，所以两条一起钉：
    // 够大，且仍装得进按钮。
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (QPushButton* button : navButtons) {
        QVERIFY2(button->iconSize().width() >= 24, "导航栏图标应当比会话栏的「+」大一档");
        QVERIFY2(button->iconSize().width() + 8 <= button->width(), "图标放大后必须仍装得进按钮，否则会被裁掉");
        QVERIFY2(button->width() <= navRail->width(), "按钮不能宽过导航栏本身");
    }
}

void MainWindowLayoutTest::navigationIconsSitNearTopEdge() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);

    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    QVERIFY(navRail != nullptr);
    QVERIFY(navRail->layout() != nullptr);
    QCOMPARE(navRail->layout()->contentsMargins().top(), 0);
}

void MainWindowLayoutTest::cloudDriveNavigationUsesMainPageInRequestedOrder() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const QStringList names{QStringLiteral("messagesNavButton"), QStringLiteral("cloudNavButton"),
                            QStringLiteral("agentNavButton"), QStringLiteral("connectorNavButton"),
                            QStringLiteral("contactsNavButton"),
                            QStringLiteral("settingsNavButton")};
    const QStringList labels{QStringLiteral("消息"), QStringLiteral("云盘"), QStringLiteral("创作中心"),
                             QStringLiteral("连接器"), QStringLiteral("好友列表"), QStringLiteral("我的")};
    int previousTop = -1;
    for (int index = 0; index < names.size(); ++index) {
        auto* button = window.findChild<QPushButton*>(names.at(index));
        QVERIFY(button != nullptr);
        QCOMPARE(button->accessibleName(), labels.at(index));
        QVERIFY(button->isVisible());
        const int top = button->mapTo(&window, QPoint(0, 0)).y();
        QVERIFY(top > previousTop);
        previousTop = top;
    }
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("remoteNavButton")) == nullptr);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("remoteDesktopButton")) != nullptr);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("remoteViewerReturnButton")) != nullptr);
    const QByteArray messagesCapture = qgetenv("MAICHAT_CAPTURE_MESSAGES_NAV");
    if (!messagesCapture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(messagesCapture)));

    auto* cloudButton = window.findChild<QPushButton*>(QStringLiteral("cloudNavButton"));
    cloudButton->click();
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* page = window.findChild<QWidget*>(QStringLiteral("cloudDrivePage"));
    auto* drive = window.findChild<QWidget*>(QStringLiteral("cloudDriveDialog"));
    QVERIFY(stack != nullptr);
    QVERIFY(page != nullptr);
    QVERIFY(drive != nullptr);
    QCOMPARE(stack->currentWidget(), page);
    QVERIFY(drive->isVisible());
    QVERIFY(!drive->isWindow());
    QVERIFY(cloudButton->property("selected").toBool());
    QVERIFY(window.findChild<QWidget*>(QStringLiteral("settingsCloudDriveOpen")) == nullptr);
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_CLOUD_NAV");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(capture)));
}

void MainWindowLayoutTest::navigationUsesSelectedBlueGradientAndInactiveGray_data() {
    QTest::addColumn<QString>("buttonName");
    QTest::addColumn<QString>("pageName");
    QTest::newRow("messages") << QStringLiteral("messagesNavButton") << QStringLiteral("messagesPage");
    QTest::newRow("cloud") << QStringLiteral("cloudNavButton") << QStringLiteral("cloudDrivePage");
    QTest::newRow("creation") << QStringLiteral("agentNavButton") << QStringLiteral("agentPage");
    QTest::newRow("connector") << QStringLiteral("connectorNavButton") << QStringLiteral("hostCodexPage");
    QTest::newRow("contacts") << QStringLiteral("contactsNavButton") << QStringLiteral("contactsPage");
    QTest::newRow("my") << QStringLiteral("settingsNavButton") << QStringLiteral("profilePage");
    QTest::newRow("preferences") << QStringLiteral("preferencesNavButton") << QStringLiteral("settingsPage");
}

void MainWindowLayoutTest::navigationUsesSelectedBlueGradientAndInactiveGray() {
    QFETCH(QString, buttonName);
    QFETCH(QString, pageName);
    ScopedNotificationSettings settings;
    RemoteIMApplication app(QStringLiteral("nav-state-owner"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* button = window.findChild<QPushButton*>(buttonName);
    // The connector page is lazy. Opening it does not start the CLI.
    if (button && buttonName == "connectorNavButton") button->click();
    auto* page = window.findChild<QWidget*>(pageName);
    QVERIFY(stack && button && page);
    // 通过真实页面切换驱动同一导航同步，避免为图标检查创建模型会话。
    stack->setCurrentWidget(window.findChild<QWidget*>(pageName == "messagesPage"
        ? QStringLiteral("settingsPage") : QStringLiteral("messagesPage")));
    const QImage hollow = button->icon().pixmap(QSize(48, 48)).toImage().convertToFormat(QImage::Format_ARGB32);
    stack->setCurrentWidget(page);
    QVERIFY(button->property("selected").toBool());
    const QImage filled = button->icon().pixmap(QSize(48, 48)).toImage().convertToFormat(QImage::Format_ARGB32);
    QVERIFY(hollow != filled);
    for (int state = 0; state < 2; ++state) {
        const QImage& image = state ? filled : hollow;
        int opaque = 0;
        QSet<QRgb> selectedColors;
        for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x) {
            const QColor color = image.pixelColor(x, y);
            // 只比较完全不透明笔画；SVG抗锯齿边缘的预乘/反预乘会产生1级RGB舍入。
            if (color.alpha() != 255) continue;
            ++opaque;
            if (!state) QCOMPARE(color.rgb(), UiPalette::secondary().rgb());
            else {
                QVERIFY(color.blue() > color.red() + 80 && color.blue() > color.green() + 40);
                selectedColors.insert(color.rgb());
            }
        }
        QVERIFY(opaque > 20);
        if (state) QVERIFY2(selectedColors.size() > 8, "Selected glyph must contain an actual vertical blue ramp");
    }
    const QString output = qEnvironmentVariable("MAICHAT_NAV_STATES_CAPTURE");
    if (!output.isEmpty()) QVERIFY(window.grab().save(QDir(output).filePath(QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png"))));
}

void MainWindowLayoutTest::cloudNavigationSelectedIconIsFilled() {
    ScopedNotificationSettings settings;
    RemoteIMApplication app(QStringLiteral("nav-cloud-owner"), std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* button = window.findChild<QPushButton*>(QStringLiteral("cloudNavButton"));
    QVERIFY(button);
    QTest::mouseClick(button, Qt::LeftButton);
    QVERIFY(button->property("selected").toBool());
    const QImage icon = button->icon().pixmap(QSize(48, 48)).toImage();
    QVERIFY2(icon.pixelColor(icon.width() / 2, icon.height() * 26 / 48).alpha() > 220,
        "selected cloud must contain solid ink at the interior, not an unchanged outline");
}

void MainWindowLayoutTest::removesRedundantChromeLabels() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    QVERIFY(window.windowTitle().trimmed().isEmpty());
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("accountMark")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("accountLabel")) == nullptr);
}

void MainWindowLayoutTest::conversationListsUseDelegateItemsForSmoothScrolling() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    for (int index = 0; index < 80; ++index) {
        app.addContact(QStringLiteral("phone-user-%1").arg(index), QStringLiteral("iPhone %1").arg(index));
    }
    app.chatState().upsertContact(RemoteIMContact{QStringLiteral("phone-user-0"), QStringLiteral("iPhone 0"),
                                                  QStringLiteral("https://example.com/iphone.png")});

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* conversationList = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    QVERIFY(conversationList != nullptr);
    QVERIFY(conversationList->uniformItemSizes());
    QCOMPARE(conversationList->item(0)->data(Qt::UserRole + 5).toString(),
             QStringLiteral("https://example.com/iphone.png"));
    for (int index = 0; index < conversationList->count(); ++index) {
        QVERIFY(conversationList->itemWidget(conversationList->item(index)) == nullptr);
    }

    QVERIFY(contactsNavButton != nullptr);
    contactsNavButton->click();
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
    QVERIFY(contactsList != nullptr);
    auto* pane = window.findChild<QWidget*>(QStringLiteral("contactsDirectoryPane"));
    QVERIFY(pane && pane->layout());
    QCOMPARE(pane->layout()->contentsMargins().left(), 0);
    QCOMPARE(pane->layout()->contentsMargins().top(), UiZoom::s(4));
    // All friends occupy a single uniform row, including legacy grouped contacts.
    QVERIFY(contactsList->uniformItemSizes());
    QCOMPARE(contactsList->item(0)->data(Qt::UserRole + 5).toString(),
             QStringLiteral("https://example.com/iphone.png"));
    for (int index = 0; index < contactsList->count(); ++index) {
        QVERIFY(contactsList->itemWidget(contactsList->item(index)) == nullptr);
    }
    // Keep both lists scrollable and their selection valid after removing outer gutters.
    contactsList->setCurrentRow(30);
    contactsList->scrollToItem(contactsList->currentItem());
    QVERIFY(contactsList->verticalScrollBar()->value() > 0);
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_CONTACTS_GUTTER");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(capture)));
}

// Markdown 气泡使用实际排版高度，文本与气泡边界不能被裁切。
void MainWindowLayoutTest::rendersMarkdownMessageContent() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    const QString hiddenPrefix = QStringLiteral("\u2063\u200B\u200C\u200D\u2063");
    RemoteIMMessage restoredMessage;
    restoredMessage.fromUserId = QStringLiteral("phone-user");
    restoredMessage.toUserId = QStringLiteral("desktop-user");
    restoredMessage.text =
        hiddenPrefix +
        QStringLiteral("# Win/Mac 每周 Crash 详细报表 `code`\n\n**重点**\n\n- 第一条\n- [链接](https://example.com)");
    restoredMessage.direction = RemoteIMMessageDirection::Incoming;
    app.chatState().appendMessageForRestore(restoredMessage);

    MainWindow window(app);
    auto* markdownView = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(markdownView != nullptr);
    // 语法被吃掉了，不是原样显示出来。
    QVERIFY(!markdownView->plainText().contains(QStringLiteral("# Win/Mac")));
    QVERIFY(markdownView->plainText().contains(QStringLiteral("重点")));

    // 结构：一级标题、标题里的行内代码、两项列表、列表里的链接。
    // 原来这些是去 QTextDocument 里翻 fragment 查的；换成自绘之后没有文档可翻，
    // 改成对着视图手上的原文解析出块树来断言——视图画的就是这棵树。
    const auto blocks = MarkdownDocument::parse(markdownView->markdown()).blocks();
    QCOMPARE(blocks.size(), 3);
    QCOMPARE(blocks.at(0).kind, MarkdownBlockKind::Heading);
    QCOMPARE(blocks.at(0).headingLevel, 1);
    bool sawInlineCode = false;
    for (const MarkdownSpan& span : blocks.at(0).spans) {
        if (span.styles.testFlag(MarkdownStyle::Code)) sawInlineCode = true;
    }
    QVERIFY(sawInlineCode);
    QCOMPARE(blocks.at(2).kind, MarkdownBlockKind::List);
    QCOMPARE(blocks.at(2).items.size(), 2);
    bool sawLink = false;
    for (const MarkdownListItem& item : blocks.at(2).items) {
        for (const MarkdownSpan& span : item.spans) {
            if (span.href == QStringLiteral("https://example.com")) sawLink = true;
        }
    }
    QVERIFY(sawLink);

    // 「认出来是标题」证明不了「画出来不一样」——原来那条 bug 恰恰是标题被按
    // 正文字号画了。拿视图自己那份主题去量：一级标题必须真的比同样的字高。
    MarkdownLabel headingProbe;
    headingProbe.setTheme(markdownView->theme());
    headingProbe.setMarkdown(QStringLiteral("# 每周报表"));
    MarkdownLabel bodyProbe;
    bodyProbe.setTheme(markdownView->theme());
    bodyProbe.setMarkdown(QStringLiteral("每周报表"));
    QVERIFY2(headingProbe.heightForWidth(400) > bodyProbe.heightForWidth(400),
             qPrintable(QStringLiteral("标题和正文一样高：%1 vs %2")
                            .arg(headingProbe.heightForWidth(400))
                            .arg(bodyProbe.heightForWidth(400))));
}

void MainWindowLayoutTest::notificationClickPreservesWindowState_data() {
    QTest::addColumn<int>("state");
    QTest::newRow("normal") << int(Qt::WindowNoState);
    QTest::newRow("maximized") << int(Qt::WindowMaximized);
    QTest::newRow("minimized") << int(Qt::WindowMinimized);
    QTest::newRow("maximized-minimized") << int(Qt::WindowMaximized | Qt::WindowMinimized);
    QTest::newRow("fullscreen") << int(Qt::WindowFullScreen);
}

void MainWindowLayoutTest::notificationClickPreservesWindowState() {
    QFETCH(int, state);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.addContact(QStringLiteral("other-user"), QStringLiteral("Other"));
    app.selectPeer(QStringLiteral("other-user"));
    MainWindow window(app);
    window.setWindowState(Qt::WindowStates(state));
    window.show();
    QCoreApplication::processEvents();
    window.openConversationFromNotification(QStringLiteral("phone-user"));
    QVERIFY(window.isVisible());
    QVERIFY(!window.isMinimized());
    QCOMPARE(window.isMaximized(), bool(state & Qt::WindowMaximized));
    QCOMPARE(window.isFullScreen(), bool(state & Qt::WindowFullScreen));
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
}

void MainWindowLayoutTest::doNotDisturbReadsLatestPreferenceAndRetainsIncomingMessages() {
    ScopedNotificationSettings preferences;
    auto database = std::make_unique<LocalMessageDatabase>(preferences.directory() + QStringLiteral("/owned.sqlite"));
    QVERIFY(database->isOpen());
    auto* stored = database.get();
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* incoming = client.get();
    RemoteIMApplication app(QStringLiteral("dnd-owned-user"), std::move(client), std::move(database));
    app.addContact(QStringLiteral("dnd-owned-peer"), QStringLiteral("DND test message"));
    app.addContact(QStringLiteral("dnd-other-peer"), QStringLiteral("Owned other conversation"));
    app.selectPeer(QStringLiteral("dnd-other-peer"));
    MainWindow window(app);
    window.showMinimized();
    QCoreApplication::processEvents();
    auto* tray = window.findChild<QSystemTrayIcon*>();
    QVERIFY2(tray && tray->isVisible(), "This host test needs the actual Windows tray submission path");
    ScopedNotificationSubmissions submissions;
    // Admission precedes the change: dispatch must use the latest preference,
    // not a value captured when the window or queued callback was created.
    QTimer::singleShot(0, incoming, [incoming] {
        incoming->emitIncomingText(QStringLiteral("dnd-owned-peer"), QStringLiteral("owned silent message"));
    });
    QSettings().setValue(QStringLiteral("maichat.preferences.do-not-disturb"), true);
    QTRY_COMPARE(app.chatState().messagesWith(QStringLiteral("dnd-owned-peer")).size(), 1);
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("dnd-owned-peer")), 1);
    QTRY_COMPARE(stored->loadRecentMessages(QStringLiteral("dnd-owned-peer"), 10).size(), 1);
    QCOMPARE(submissions.count, 0);
    QVERIFY(tray->isVisible());

    QSettings().setValue(QStringLiteral("maichat.preferences.do-not-disturb"), false);
    QCoreApplication::processEvents();
    QCOMPARE(submissions.count, 0); // Disabling does not replay silent history.
    incoming->emitIncomingText(QStringLiteral("dnd-owned-peer"), QStringLiteral("owned new realtime message"));
    QTRY_COMPARE(submissions.count, 1); // Silent traffic did not consume the delivery gate.
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("dnd-owned-peer")), 2);
    QTRY_COMPARE(stored->loadRecentMessages(QStringLiteral("dnd-owned-peer"), 10).size(), 2);
}

void MainWindowLayoutTest::doNotDisturbSwitchPersistsAndClearsNotificationDeliveryState() {
    ScopedNotificationSettings preferences;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* incoming = client.get();
    RemoteIMApplication app(QStringLiteral("dnd-owned-settings"), std::move(client));
    app.addContact(QStringLiteral("dnd-owned-peer"), QStringLiteral("DND test message"));
    app.addContact(QStringLiteral("dnd-other-peer"), QStringLiteral("Owned other conversation"));
    app.selectPeer(QStringLiteral("dnd-other-peer"));
    {
        MainWindow window(app);
        window.showMinimized();
        QCoreApplication::processEvents();
        auto* tray = window.findChild<QSystemTrayIcon*>();
        QVERIFY(tray && tray->isVisible());
        auto* toggle = window.findChild<QCheckBox*>(QStringLiteral("settingsDoNotDisturb"));
        QVERIFY2(toggle, "Settings must expose the per-device do-not-disturb switch");
        QVERIFY(!toggle->isChecked());
        ScopedNotificationSubmissions submissions;
        incoming->emitIncomingText(QStringLiteral("dnd-owned-peer"), QStringLiteral("owned earlier notification"));
        QCOMPARE(submissions.count, 1);
        toggle->setChecked(true);
        QCOMPARE(QSettings().value(QStringLiteral("maichat.preferences.do-not-disturb")).toBool(), true);
        QVERIFY(tray->isVisible());
        QVERIFY(QMetaObject::invokeMethod(tray, "messageClicked", Qt::DirectConnection));
        QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("dnd-other-peer"));
        incoming->emitIncomingText(QStringLiteral("dnd-owned-peer"), QStringLiteral("owned silent second message"));
        QCOMPARE(submissions.count, 1);
        toggle->setChecked(false);
        QCoreApplication::processEvents();
        QCOMPARE(submissions.count, 1);
        incoming->emitIncomingText(QStringLiteral("dnd-owned-peer"), QStringLiteral("owned new notification"));
        QCOMPARE(submissions.count, 2);
        QCOMPARE(app.chatState().unreadCount(QStringLiteral("dnd-owned-peer")), 3);
        toggle->setChecked(true);
        if (!qgetenv("MAICHAT_DND_CAPTURE").isEmpty()) {
            window.resize(1280, 820);
            window.showNormal();
            window.findChild<QPushButton*>(QStringLiteral("preferencesNavButton"))->click();
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(QString::fromUtf8(qgetenv("MAICHAT_DND_CAPTURE"))));
        }
    }
    QSettings().sync();
    MainWindow recreated(app);
    auto* restored = recreated.findChild<QCheckBox*>(QStringLiteral("settingsDoNotDisturb"));
    QVERIFY(restored && restored->isChecked());
    QCOMPARE(QSettings().value(QStringLiteral("maichat.preferences.do-not-disturb")).toBool(), true);
}

void MainWindowLayoutTest::markdownBubbleHasCompactBottomSpacing_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("one-line") << QStringLiteral("同样先调节 iOS 的");
    QTest::newRow("paragraphs") << QStringLiteral("已调整样式。\n\n现在可以直接看效果。");
    QTest::newRow("list") << QStringLiteral("- 第一项\n- 最后一项");
    QTest::newRow("code") << QStringLiteral("```cpp\nint a = 1;\n```");
    QTest::newRow("table") << QStringLiteral("| A | B |\n| --- | --- |\n| 最后一行 | 内容 |");
    QTest::newRow("quote") << QStringLiteral("> 引用的最后一行");
}

void MainWindowLayoutTest::markdownBubbleHasCompactBottomSpacing() {
    QFETCH(QString, text);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), text);
    MainWindow window(app);
    window.resize(1200, 850);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* view = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    auto* bubble = window.findChild<QWidget*>(QStringLiteral("messageBubbleIncoming"));
    QVERIFY(view != nullptr);
    QVERIFY(bubble != nullptr);
    QVERIFY(bubble->isAncestorOf(view));
    QTRY_VERIFY(view->height() > 0);
    QTest::qWait(100);
    // 部件的高度就是内容的高度，一个像素的富余都不留。
    // 原来那条路要靠压 lastBlock 的 bottomMargin 才做得到，自绘这边是
    // 排版的结果直接当高度——这条断言卡的是「有人又在外面加余量」。
    QCOMPARE(view->height(), view->heightForWidth(view->width()));
    const int bottomInset = bubble->height() - (view->mapTo(bubble, QPoint()).y() + view->height());
    QVERIFY2(bottomInset >= 0 && bottomInset <= UiZoom::s(8) + 1,
             qPrintable(QStringLiteral("bubble bottom inset=%1").arg(bottomInset)));
    QVERIFY(view->height() >= view->contentHeight());
}

// 审批按钮的可见状态与发送结构化决策绑定，不能仅更新本地按钮而没有真实发送。
void MainWindowLayoutTest::rendersApprovalButtonsAndSendsStructuredDecision() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("multi-ai-code"), QStringLiteral("Multi-AI Code"));

    RemoteIMMessage request;
    request.id = QStringLiteral("approval-message-1");
    request.fromUserId = QStringLiteral("multi-ai-code");
    request.toUserId = QStringLiteral("desktop-user");
    request.text = QStringLiteral("Codex 请求执行一条高风险命令");
    request.direction = RemoteIMMessageDirection::Incoming;
    request.status = RemoteIMMessageStatus::Received;
    request.origin = RemoteIMMessageOrigin::Machine;
    request.hasApprovalRequest = true;
    request.approvalRequest = RemoteIMApprovalRequest{
        QStringLiteral("approval-ui-1"),
        {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::ApprovePrefix, RemoteIMApprovalAction::Reject}};
    app.chatState().appendMessageForRestore(request);

    MainWindow window(app);
    window.show();
    QCoreApplication::processEvents();

    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) != nullptr);
    auto* prefixButton = window.findChild<QPushButton*>(QStringLiteral("approvalApprovePrefixButton"));
    QVERIFY(prefixButton != nullptr);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("approvalRejectButton")) != nullptr);

    fakeClient->failNext(QStringLiteral("network unavailable"));
    fakeClient->deferNextSend();
    QTest::mouseClick(prefixButton, Qt::LeftButton);
    QCoreApplication::processEvents();

    auto* sendingLabel = window.findChild<QLabel*>(QStringLiteral("approvalSentLabel"));
    QVERIFY(sendingLabel != nullptr);
    QVERIFY(sendingLabel->text().contains(QStringLiteral("正在发送")));

    // 网络回调到达前切走再切回，会销毁点击时的气泡。失败处理必须依据消息模型
    // 重建当前气泡，不能只操作已经失效的旧控件指针。
    app.addContact(QStringLiteral("other-peer"), QStringLiteral("Other"));
    app.selectPeer(QStringLiteral("multi-ai-code"));
    QCoreApplication::processEvents();
    confirmNextContactDeletion();  // 关闭发送失败提示的模态框，继续检查按钮是否恢复。
    fakeClient->finishDeferredSend();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    prefixButton = window.findChild<QPushButton*>(QStringLiteral("approvalApprovePrefixButton"));
    QVERIFY(prefixButton != nullptr);
    QVERIFY(prefixButton->isVisible());
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("approvalSentLabel")) == nullptr);

    QTest::mouseClick(prefixButton, Qt::LeftButton);
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

    QCOMPARE(fakeClient->lastTextPeerId(), QStringLiteral("multi-ai-code"));
    QCOMPARE(fakeClient->lastApprovalToken(), QStringLiteral("approval-ui-1"));
    QCOMPARE(fakeClient->lastApprovalAction(), RemoteIMApprovalAction::ApprovePrefix);
    auto* sentLabel = window.findChild<QLabel*>(QStringLiteral("approvalSentLabel"));
    QVERIFY(sentLabel != nullptr);
    QVERIFY(sentLabel->text().contains(QStringLiteral("已发送")));

    // 再切走/切回强制重建：已发送状态来自出站决定消息，而不是旧气泡控件。
    app.selectPeer(QStringLiteral("other-peer"));
    app.selectPeer(QStringLiteral("multi-ai-code"));
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("approvalSentLabel")) != nullptr);
}

void MainWindowLayoutTest::restoresSubmittedApprovalStateFromDatabase() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString databasePath = dir.filePath(QStringLiteral("messages.db"));
    {
        LocalMessageDatabase database(databasePath);
        QVERIFY(database.isOpen());
        database.upsertContact(RemoteIMContact{QStringLiteral("multi-ai-code"), QStringLiteral("Multi-AI Code")});

        RemoteIMMessage request;
        request.id = QStringLiteral("approval-restart-request");
        request.fromUserId = QStringLiteral("multi-ai-code");
        request.toUserId = QStringLiteral("desktop-user");
        request.text = QStringLiteral("Codex 请求执行一条高风险命令");
        request.direction = RemoteIMMessageDirection::Incoming;
        request.status = RemoteIMMessageStatus::Received;
        request.origin = RemoteIMMessageOrigin::Machine;
        request.createdAtMillis = 1700000000100LL;
        request.hasApprovalRequest = true;
        request.approvalRequest =
            RemoteIMApprovalRequest{QStringLiteral("approval-restart-1"),
                                    {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}};
        QVERIFY(database.insertMessageIfAbsent(request, QStringLiteral("multi-ai-code")));

        RemoteIMMessage decision;
        decision.id = QStringLiteral("approval-restart-decision");
        decision.fromUserId = QStringLiteral("desktop-user");
        decision.toUserId = QStringLiteral("multi-ai-code");
        decision.text = QStringLiteral("审批操作：同意本次");
        decision.direction = RemoteIMMessageDirection::Outgoing;
        decision.status = RemoteIMMessageStatus::Sent;
        decision.origin = RemoteIMMessageOrigin::Human;
        decision.createdAtMillis = 1700000000200LL;
        decision.hasApprovalDecision = true;
        decision.approvalDecision =
            RemoteIMApprovalDecision{QStringLiteral("approval-restart-1"), RemoteIMApprovalAction::ApproveOnce};
        QVERIFY(database.insertMessageIfAbsent(decision, QStringLiteral("multi-ai-code")));
    }

    auto client = std::make_unique<FakeRemoteIMClient>();
    auto database = std::make_unique<LocalMessageDatabase>(databasePath);
    QVERIFY(database->isOpen());
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client), std::move(database));
    app.selectPeer(QStringLiteral("multi-ai-code"));

    MainWindow window(app);
    window.show();
    QCoreApplication::processEvents();

    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) == nullptr);
    auto* sentLabel = window.findChild<QLabel*>(QStringLiteral("approvalSentLabel"));
    QVERIFY(sentLabel != nullptr);
    QVERIFY(sentLabel->text().contains(QStringLiteral("已发送")));
}

// 服务端最终审批状态优先于延迟到达的本机发送回执，防止已经失效的按钮重新出现。
void MainWindowLayoutTest::authoritativeApprovalResolutionOverridesLateSentDecision() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("multi-ai-code"), QStringLiteral("Multi-AI Code"));

    RemoteIMMessage request;
    request.id = QStringLiteral("approval-authoritative-request");
    request.fromUserId = QStringLiteral("multi-ai-code");
    request.toUserId = QStringLiteral("desktop-user");
    request.text = QStringLiteral("需要审批");
    request.direction = RemoteIMMessageDirection::Incoming;
    request.status = RemoteIMMessageStatus::Received;
    request.origin = RemoteIMMessageOrigin::Machine;
    request.hasApprovalRequest = true;
    request.approvalRequest =
        RemoteIMApprovalRequest{QStringLiteral("approval-authoritative-1"),
                                {RemoteIMApprovalAction::ApproveOnce, RemoteIMApprovalAction::Reject}};
    app.chatState().appendMessageForRestore(request);

    RemoteIMMessage resolution;
    resolution.id = QStringLiteral("approval-authoritative-resolution");
    resolution.fromUserId = QStringLiteral("multi-ai-code");
    resolution.toUserId = QStringLiteral("desktop-user");
    resolution.text = QStringLiteral("该审批收到新的 IM 消息后已自动拒绝");
    resolution.direction = RemoteIMMessageDirection::Incoming;
    resolution.status = RemoteIMMessageStatus::Received;
    resolution.origin = RemoteIMMessageOrigin::Machine;
    resolution.hasApprovalDecision = true;
    resolution.approvalDecision =
        RemoteIMApprovalDecision{QStringLiteral("approval-authoritative-1"), RemoteIMApprovalAction::AutoDeclined};
    app.chatState().appendMessageForRestore(resolution);

    RemoteIMMessage lateDecision;
    lateDecision.id = QStringLiteral("approval-authoritative-late-decision");
    lateDecision.fromUserId = QStringLiteral("desktop-user");
    lateDecision.toUserId = QStringLiteral("multi-ai-code");
    lateDecision.text = QStringLiteral("审批操作：同意本次");
    lateDecision.direction = RemoteIMMessageDirection::Outgoing;
    lateDecision.status = RemoteIMMessageStatus::Sent;
    lateDecision.origin = RemoteIMMessageOrigin::Human;
    lateDecision.hasApprovalDecision = true;
    lateDecision.approvalDecision =
        RemoteIMApprovalDecision{QStringLiteral("approval-authoritative-1"), RemoteIMApprovalAction::ApproveOnce};
    app.chatState().appendMessageForRestore(lateDecision);

    MainWindow window(app);
    window.show();
    QCoreApplication::processEvents();

    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("approvalApproveOnceButton")) == nullptr);
    auto* resolvedLabel = window.findChild<QLabel*>(QStringLiteral("approvalSentLabel"));
    QVERIFY(resolvedLabel != nullptr);
    QVERIFY(resolvedLabel->text().contains(QStringLiteral("自动拒绝")));
}

void MainWindowLayoutTest::tencentRecallOnlyAfterAcknowledgement() {
    class RecallClient final : public FakeRemoteIMClient {
    public:
        bool supportsRecall() const override { return true; }
        void recallMessage(const QString& peer, const QString& group, const QString& id,
                           RemoteIMCompletion done) override {
            QCOMPARE(peer, QStringLiteral("peer"));
            QVERIFY(group.isEmpty());
            QCOMPARE(id, QStringLiteral("sdk#0"));
            pending = std::move(done);
        }
        RemoteIMCompletion pending;
    };
    auto client = std::make_unique<RecallClient>();
    auto* transport = client.get();
    RemoteIMApplication app("owner", std::move(client));
    app.addContact("peer", "Peer");
    app.connectToService(123456, "test-sig");
    QTRY_VERIFY(app.connectionReady());
    RemoteIMMessage sent;
    sent.id = "sdk#0";
    sent.fromUserId = "owner";
    sent.toUserId = "peer";
    sent.direction = RemoteIMMessageDirection::Outgoing;
    sent.status = RemoteIMMessageStatus::Sent;
    sent.createdAtMillis = QDateTime::currentMSecsSinceEpoch();
    sent.text = QStringLiteral("发错了");
    app.chatState().appendMessageForRestore(sent);
    QVERIFY(app.canRecall(sent));
    auto invalid = sent;
    invalid.createdAtMillis -= 121000;
    QVERIFY(!app.canRecall(invalid));
    invalid = sent;
    invalid.status = RemoteIMMessageStatus::Pending;
    QVERIFY(!app.canRecall(invalid));
    invalid = sent;
    invalid.direction = RemoteIMMessageDirection::Incoming;
    QVERIFY(!app.canRecall(invalid));
    MainWindow window(app);
    window.resize(940, 640);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* label = window.findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(label);
    bool clicked = false;
    QTimer::singleShot(50, &window, [&] {
        auto* popup = QApplication::activePopupWidget();
        if (!popup) return;
        for (auto* button : popup->findChildren<QToolButton*>()) {
            if (!button->defaultAction() || button->defaultAction()->objectName() != "messageRecallAction") continue;
            const auto capture = qEnvironmentVariable("MAICHAT_RECALL_SHOT");
            if (!capture.isEmpty()) popup->grab().save(capture + "-menu.png");
            clicked = true;
            button->click();
            return;
        }
        popup->close();
    });
    const auto pos = label->rect().center();
    QContextMenuEvent menu(QContextMenuEvent::Mouse, pos, label->mapToGlobal(pos));
    QApplication::sendEvent(label, &menu);
    QVERIFY(clicked && transport->pending);
    QCOMPARE(app.chatState().messagesWith("peer").last().text, sent.text);
    transport->pending(true, {});
    QTRY_COMPARE(app.chatState().messagesWith("peer").last().text, QStringLiteral("消息已撤回"));
    QVERIFY(!app.canRecall(app.chatState().messagesWith("peer").last()));
    emit transport->messageRecalled("sdk#0", "peer", {});
    QCOMPARE(app.chatState().messagesWith("peer").size(), 1);
    QTRY_VERIFY(window.findChild<MarkdownLabel*>("messageMarkdownView") &&
                window.findChild<MarkdownLabel*>("messageMarkdownView")->plainText().contains(QStringLiteral("消息已撤回")));
    const auto capture = qEnvironmentVariable("MAICHAT_RECALL_SHOT");
    if (!capture.isEmpty()) QVERIFY(window.grab().save(capture + "-result.png"));
}

void MainWindowLayoutTest::messageMenuCopiesRenderedTextWithoutDuplicateTips() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    const QString markdown = QStringLiteral(
        "# 原始标题\n\n"
        "**加粗** 与 `code`\n\n"
        "- 列表项\n\n"
        "```cpp\nint answer = 42;\n```\n\n"
        "[链接](https://example.com?a=1&b=2)");
    app.chatState().receiveText(QStringLiteral("phone-user"), markdown);

    MainWindow window(app);
    auto* markdownView = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(markdownView);
    window.resize(920, 620);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto rendered = markdownView->plainText();
    QVERIFY(rendered.contains(QStringLiteral("加粗")));
    QVERIFY(!rendered.contains(QStringLiteral("**加粗**")));

    QStringList names;
    QStringList duplicateTips;
    QTimer::singleShot(60, &window, [&] {
        auto* popup = QApplication::activePopupWidget();
        if (!popup) return;
        QToolButton* copy = nullptr;
        for (auto* button : popup->findChildren<QToolButton*>()) {
            names << button->text();
            if (button->text() == QStringLiteral("复制")) copy = button;
            const auto pos = button->rect().center();
            QHelpEvent hover(QEvent::ToolTip, pos, button->mapToGlobal(pos));
            QApplication::sendEvent(button, &hover);
            if (button->toolTip() == button->text() ||
                (QToolTip::isVisible() && QToolTip::text() == button->text()))
                duplicateTips << button->text();
        }
        const auto capture = qEnvironmentVariable("MAICHAT_MENU_CAPTURE");
        if (!capture.isEmpty()) popup->grab().save(capture);
        QToolTip::hideText();
        if (copy) copy->click();
        else popup->close();
    });
    const auto pos = QPoint(8, 8);
    QContextMenuEvent menu(QContextMenuEvent::Mouse, pos, markdownView->mapToGlobal(pos));
    QApplication::sendEvent(markdownView, &menu);
    QCOMPARE(QApplication::clipboard()->text(), rendered);
    QVERIFY2(duplicateTips.isEmpty(), qPrintable(duplicateTips.join(", ")));
    QCOMPARE(names, QStringList({QStringLiteral("引用"), QStringLiteral("转发"),
                                 QStringLiteral("复制"), QStringLiteral("全选")}));
    QVERIFY(!window.findChild<QAction*>(QStringLiteral("copyOriginalDataAction")));
}

void MainWindowLayoutTest::addContactButtonRemainsVisibleWithoutSearch() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    const QList<QPushButton*> addButtons = window.findChildren<QPushButton*>(QStringLiteral("addConversationButton"));

    QVERIFY(navRail != nullptr);
    // 去掉手动搜索后，添加联系人入口仍应保留在会话栏。
    QCOMPARE(addButtons.size(), 1);
    QVERIFY2(addButtons.first()->parentWidget() != navRail, "加号已从导航栏移出，不该还挂在导航栏上");

    auto* conversations = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    auto* search = window.findChild<QLineEdit*>(QStringLiteral("globalSearchBox"));
    auto* contactsSearch = window.findChild<QLineEdit*>(QStringLiteral("contactsSearchBox"));
    QVERIFY(conversations != nullptr);
    QVERIFY(search != nullptr);
    QVERIFY(contactsSearch != nullptr);
    auto* toolbar = conversations->parentWidget()->findChild<QWidget*>(QStringLiteral("conversationToolbar"));
    QVERIFY(toolbar);
    QCOMPARE(addButtons.first()->parentWidget(), toolbar);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(addButtons.first()->isVisible());
    QVERIFY(search->isHidden());
    QVERIFY(contactsSearch->isHidden());
}

void MainWindowLayoutTest::remoteViewerIsIndependentWindow() {
    const QString owner = QStringLiteral("fixture-owner");
    const QString peer = QStringLiteral("fixture-peer");
    RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
    app.addContact(peer, QStringLiteral("测试好友"));
    app.selectPeer(peer);
    QStringList sent;
    QString session;
    MainWindow window(app);
    // 拦截所有信令，只测试邀请到取消的窗口生命周期，不接入真实电脑。
    window.setDesktopSignalSender([&](const QJsonObject& body, auto done) {
        const auto signal = body["signal"].toObject();
        sent << signal["type"].toString();
        session = signal["sessionId"].toString();
        if (done) done();
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* controller = window.findChild<RemoteDesktopController*>();
    auto* stack = window.findChild<QStackedWidget*>("contentStack");
    auto* back = window.findChild<QPushButton*>("remoteViewerReturnButton");
    QVERIFY(controller && stack && back);
    auto* original = stack->currentWidget();
    const auto originalState = window.windowState();
    controller->setMediaCredential(RemoteDesktopSignals::mediaUserId(owner, controller->localDeviceId()),
                                   "test-only", QDateTime::currentSecsSinceEpoch() + 300);
    controller->requestView(peer, {}, "owned-device");
    QCOMPARE(sent, QStringList{"invite"});
    RemoteDesktopViewPanel* viewer = nullptr;
    for (auto* top : QApplication::topLevelWidgets()) {
        if (auto* panel = qobject_cast<RemoteDesktopViewPanel*>(top); panel && panel->isVisible())
            viewer = panel;
    }
    QVERIFY(viewer && viewer->isWindow() && !viewer->parentWidget());
    QVERIFY(QTest::qWaitForWindowExposed(viewer));
    QCOMPARE(stack->currentWidget(), original);
    QVERIFY(!viewer->isModal() && !viewer->testAttribute(Qt::WA_TranslucentBackground));
    auto* card = viewer->cardFor(peer);
    QVERIFY(card);
    void* handle = viewer->renderWindowHandle();
    QVERIFY(handle);
    viewer->resize(800, 560);
    QTRY_COMPARE(card->size(), viewer->size());
    // 模拟宽屏内容，确认上下留边均为不透明黑色。测试不连接真实的媒体端。
    viewer->setStreamActive(true);
    auto* surface = card->renderSurface();
    auto* frame = new QWidget(surface);
    frame->setStyleSheet("background:#3673aa;");
    const QSize fit = QSize(1920, 1080).scaled(surface->size(), Qt::KeepAspectRatio);
    frame->resize(fit);
    frame->move(surface->rect().center() - frame->rect().center());
    frame->show();
    QCoreApplication::processEvents();
    const auto grab = surface->grab().toImage();
    QVERIFY(!grab.isNull());
    QCOMPARE(grab.pixelColor(grab.width()/2, 3), QColor(Qt::black));
    QCOMPARE(grab.pixelColor(grab.width()/2, grab.height()-4), QColor(Qt::black));
    QCOMPARE(grab.pixelColor(grab.rect().center()), QColor("#3673aa"));
    const auto capture = qEnvironmentVariable("MAICHAT_VIEWER_WINDOW_CAPTURE");
    if (!capture.isEmpty()) QVERIFY(viewer->grab().save(capture));
    delete frame;
    viewer->showMinimized();
    QTRY_VERIFY(viewer->isMinimized());
    back->click();
    QTRY_VERIFY(!viewer->isMinimized() && viewer->isVisible());
    QCOMPARE(viewer->renderWindowHandle(), handle);
    QCOMPARE(viewer->sessionCount(), 1);
    QCOMPARE(sent.size(), 1);
    viewer->enterFullScreen(peer);
    QTRY_VERIFY(viewer->windowState().testFlag(Qt::WindowFullScreen));
    QVERIFY(!window.isFullScreen());
    QCOMPARE(stack->currentWidget(), original);
    QTest::keyClick(viewer, Qt::Key_Escape);
    QTRY_VERIFY(!viewer->windowState().testFlag(Qt::WindowFullScreen));
    QCOMPARE(viewer->renderWindowHandle(), handle);
    QVERIFY(viewer->close());
    QTRY_COMPARE(controller->viewerState(), RemoteDesktop::ViewerState::Idle);
    QCOMPARE(sent, QStringList({"invite", "stop"}));
    QVERIFY(!viewer->isVisible() && !viewer->isSessionVisible());
    QCOMPARE(stack->currentWidget(), original);
    QCOMPARE(app.chatState().selectedPeerId(), peer);
    QCOMPARE(window.windowState() & ~Qt::WindowActive, originalState & ~Qt::WindowActive);
    QVERIFY(window.isVisible());
    // 同账号复用同一窗口，远端停止时不应回送第二次停止。
    controller->requestView(owner, {}, "own-other-device");
    QTRY_VERIFY(viewer->isVisible() && viewer->cardFor(owner));
    RemoteDesktopSignals::Signal stop;
    stop.type = RemoteDesktopSignals::Type::Stop;
    stop.sessionId = session;
    stop.sourceDeviceId = "own-other-device";
    stop.targetDeviceId = controller->localDeviceId();
    QVERIFY(controller->handleIncomingText(owner, RemoteDesktopSignals::encodeSignal(stop)));
    QTRY_VERIFY(!viewer->isVisible());
    QCOMPARE(sent, QStringList({"invite", "stop", "invite"}));
    QCOMPARE(stack->currentWidget(), original);
}

void MainWindowLayoutTest::remoteComputerButtonsKeepAccountScope() {
    // 使用本地假信令，验证无好友时的入口和选中好友后的两个独立目标。
    for (bool withFriend : {false, true}) {
        const QString owner = QStringLiteral("desktop-owner");
        const QString peer = QStringLiteral("desktop-peer");
        RemoteIMApplication app(owner, std::make_unique<FakeRemoteIMClient>());
        if (withFriend) {
            app.addContact(peer, QStringLiteral("测试好友"));
            app.selectPeer(peer);
        }
        MainWindow window(app);
        QStringList queries;
        window.setDesktopSignalSender([&](const QJsonObject& body, std::function<void()> done) {
            queries << body.value("peer").toString();
            if (done) done();
        });
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto* mine = window.findChild<QPushButton*>("myComputerButton");
        auto* other = window.findChild<QPushButton*>("remoteDesktopButton");
        auto* add = window.findChild<QPushButton*>("addConversationButton");
        QVERIFY(mine && other && add && mine->isVisible() && !mine->icon().isNull());
        QVERIFY(mine->geometry().right() < add->geometry().left());
        const auto capture = qEnvironmentVariable("MAICHAT_REMOTE_HEADER_CAPTURE");
        if (withFriend && !capture.isEmpty())
            QVERIFY(window.grab(QRect(0, 0, window.width(), 140)).save(capture));
        for (auto* entry : {mine, other}) {
            if (entry == other && !withFriend) continue;
            QVERIFY(entry->isEnabled());
            QString title;
            QTimer closer; closer.setSingleShot(true);
            connect(&closer, &QTimer::timeout, &window, [&] {
                if (auto* dialog = window.findChild<QDialog*>("remoteDesktopDeviceDialog")) {
                    title = dialog->windowTitle();
                    dialog->reject();
                }
            });
            closer.start(120);
            entry->click();
            QCOMPARE(title, entry == mine ? QStringLiteral("我的电脑") : QStringLiteral("对方的电脑"));
            QCOMPARE(queries, QStringList{entry == mine ? owner : peer});
            queries.clear();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
    }
}

void MainWindowLayoutTest::conversationHeaderNamesActions() {
    ScopedMessageHeaderFont font;
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* pane = window.findChild<QWidget*>(QStringLiteral("conversationPane"));
    auto* title = window.findChild<QLabel*>(QStringLiteral("conversationSectionTitle"));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addConversationButton"));
    QVERIFY(pane && add);
    QVERIFY(title == nullptr);
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("friendRequestsButton")) == nullptr);
    QCOMPARE(pane->layout()->contentsMargins().left(), 0);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("emptyMessageTitle")) != nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("emptyMessageSubtitle")) == nullptr);
    QCOMPARE(add->accessibleName(), QStringLiteral("添加会话或好友"));
    QVERIFY(add->accessibleDescription().contains(QStringLiteral("好友申请")));
    QVERIFY(add->text().isEmpty());
    QVERIFY(!add->icon().isNull());
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_CONVERSATION_HEADER");
    if (!capture.isEmpty()) {
        const QRect header(0, 0, pane->width(), add->mapTo(pane, QPoint(0, add->height())).y() + UiZoom::s(12));
        QVERIFY(pane->grab(header).save(QString::fromUtf8(capture)));
    }
    const QByteArray full = qgetenv("MAICHAT_CAPTURE_COMPACT_MESSAGES");
    if (!full.isEmpty()) QVERIFY(window.grab().save(QString::fromUtf8(full)));
}

void MainWindowLayoutTest::codexFriendOpensOnlyCurrentDeviceRoom() {
    RemoteIMApplication app("connector-fixture", std::make_unique<FakeRemoteIMClient>());
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("cloud-fixture"); });
    QJsonObject lastHistory;
    DesktopSessionSyncCoordinator sync(
        [&](const QString& path, const QByteArray&, const QJsonObject& body,
            DesktopSessionSyncCoordinator::Completion done) {
            if (path == "session-sync/history") lastHistory = body;
            done({{"ok", true}, {"messages", QJsonArray{}}}, {});
        },
        [] { return nullptr; }, nullptr, "fixture-desktop", "Fixture");
    window.setSessionSyncCoordinator(&sync);
    window.resize(1160, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QJsonObject room{{"device_slot", "windows"},    {"device_id", "owned-pc"}, {"device_name", "Windows"},
                     {"login_session_id", "first"}, {"online", true},          {"id", "hcx_owned"},
                     {"title", "Codex · Project"}};
    auto other = room;
    other.insert("id", "unrelated-native");
    sync.acceptCatalog({room, other});
    auto* add = window.findChild<QPushButton*>("addConversationButton");
    QVERIFY(add);
    add->click();
    auto* menu = add->findChild<QMenu*>("conversationAddMenu");
    QVERIFY(menu);
    auto* friends = menu->findChild<QMenu*>("codexFriendsMenu");
    QVERIFY(friends);
    QCOMPARE(friends->actions().size(), 3);
    QVERIFY(friends->actions().first()->text().contains("Project"));
    const auto capture = qEnvironmentVariable("MAICHAT_CAPTURE_CODEX_FRIENDS");
    if (!capture.isEmpty()) {
        friends->popup(menu->pos());
        QTRY_VERIFY(friends->isVisible());
        QVERIFY(friends->grab().save(capture));
    }
    auto* action = friends->actions().first();
    auto replaced = room;
    replaced.insert("login_session_id", "replacement");
    sync.acceptCatalog({replaced});
    action->trigger();
    QVERIFY(lastHistory.isEmpty());
    sync.acceptCatalog({room});
    action->trigger();
    QTRY_COMPARE(lastHistory["session_id"].toString(), QString("hcx_owned"));
    auto* connector = window.findChild<QWidget*>("hostCodexPage");
    QVERIFY(connector && connector->isVisible());
    RemoteAgentPanel* remote = nullptr;
    for (auto* stack : connector->findChildren<QStackedWidget*>()) {
        if (auto* current = dynamic_cast<RemoteAgentPanel*>(stack->currentWidget())) remote = current;
    }
    QVERIFY(remote && remote->isVisible());
    QCOMPARE(remote->session()["id"].toString(),QString("hcx_owned"));
    window.setSessionSyncCoordinator(nullptr);
}

void MainWindowLayoutTest::conversationAddMenuKeepsActionsAndAnchorsToButton() {
    ScopedMessageHeaderFont font;
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.selectPeer(QStringLiteral("phone-user"));
    int requestLoads = 0;
    QString decidedId;
    bool accepted = false;
    RemoteIMApplication::AccountFriendOperations operations;
    operations.list = [](auto completion) {
        completion({RemoteIMApplication::AccountFriend{QStringLiteral("m_friend"), QStringLiteral("iPhone"),
                                                       QStringLiteral("phone-user")}},
                   {});
    };
    operations.requests = [&requestLoads](auto completion) {
        ++requestLoads;
        completion(
            {RemoteIMApplication::AccountFriendRequest{QStringLiteral("request-id"), QStringLiteral("m_pending"),
                                                       QStringLiteral("待处理好友"), QStringLiteral("pending-user")}},
            {});
    };
    operations.decide = [&decidedId, &accepted](const QString& id, bool allow, auto completion) {
        decidedId = id;
        accepted = allow;
        completion(true, {});
    };
    app.setAccountFriendOperations(std::move(operations));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* add = window.findChild<QPushButton*>(QStringLiteral("addConversationButton"));
    auto* pane = window.findChild<QWidget*>(QStringLiteral("conversationPane"));
    QVERIFY(add && pane);
    QTest::mouseClick(add, Qt::LeftButton);
    auto visibleMenu = [add]() -> QMenu* {
        for (auto* menu : add->findChildren<QMenu*>(QStringLiteral("conversationAddMenu")))
            if (menu->isVisible()) return menu;
        return nullptr;
    };
    QMenu* menu = nullptr;
    QTRY_VERIFY((menu = visibleMenu()) != nullptr);
    QVERIFY(menu->windowFlags().testFlag(Qt::FramelessWindowHint));
    QVERIFY(menu->testAttribute(Qt::WA_TranslucentBackground));
    QCOMPARE(menu->accessibleName(), add->accessibleName());
    auto* create = menu->findChild<QAction*>(QStringLiteral("createGroupAction"));
    auto* friendAction = menu->findChild<QAction*>(QStringLiteral("addFriendAction"));
    auto* requests = menu->findChild<QAction*>(QStringLiteral("friendRequestsAction"));
    auto* codex = menu->findChild<QMenu*>("codexFriendsMenu");
    QVERIFY(create && friendAction && requests && codex);
    QCOMPARE(codex->title(), QString("连接 Codex 好友"));
    QVERIFY(!codex->actions().first()->isEnabled());
    QVERIFY(!create->icon().isNull() && !friendAction->icon().isNull() && !requests->icon().isNull());
    const QPoint buttonBottomRight = add->mapToGlobal(QPoint(add->width() - 1, add->height()));
    const QRect available = add->screen()->availableGeometry();
    const int expectedRight = qMin(buttonBottomRight.x(), available.right());
    QVERIFY(qAbs(menu->geometry().right() - expectedRight) <= 2);
    QVERIFY(menu->geometry().top() >= buttonBottomRight.y());
    QVERIFY(menu->geometry().top() < buttonBottomRight.y() + add->height());
    QVERIFY(menu->actionGeometry(requests).height() > menu->fontMetrics().height());
    const QString capture = qEnvironmentVariable("MAICHAT_CAPTURE_MESSAGE_ADD_MENU");
    if (!capture.isEmpty()) {
        // 两张截图均抓取本测试自己的 Qt 子树，不使用桌面截屏混入其他运行中的 App。
        QVERIFY(menu->grab().save(capture));
        const QFileInfo file(capture);
        const QRect header(0, 0, pane->width(), add->mapTo(pane, QPoint(0, add->height())).y() + UiZoom::s(12));
        QVERIFY(pane->grab(header).save(file.dir().filePath(file.completeBaseName() + QStringLiteral("-header.png"))));
    }
    QTest::keyClick(menu, Qt::Key_Escape);
    QTRY_VERIFY(visibleMenu() == nullptr);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    QTRY_VERIFY(add->hasFocus());

    // 键盘也可打开同一菜单；审批从菜单进入后仍调用真实业务路径，不丢掉必要能力。
    QTest::keyClick(add, Qt::Key_Space);
    QTRY_VERIFY((menu = visibleMenu()) != nullptr);
    requests = menu->findChild<QAction*>(QStringLiteral("friendRequestsAction"));
    QVERIFY(requests);
    QTest::mouseClick(menu, Qt::LeftButton, Qt::NoModifier, menu->actionGeometry(requests).center());
    QTRY_COMPARE(requestLoads, 1);
    auto* dialog = window.findChild<QDialog*>(QStringLiteral("friendRequestsDialog"));
    QVERIFY(dialog && dialog->isVisible());
    if (const auto path = qEnvironmentVariable("MAICHAT_FRIEND_REQUEST_CAPTURE"); !path.isEmpty()) {
        QTest::qWait(60);
        QVERIFY(dialog->grab().save(path));
    }
    QPushButton* accept = nullptr;
    for (auto* button : dialog->findChildren<QPushButton*>())
        if (button->text() == QStringLiteral("同意")) accept = button;
    QVERIFY(accept);
    QTest::mouseClick(accept, Qt::LeftButton);
    QCOMPARE(decidedId, QStringLiteral("request-id"));
    QVERIFY(accepted);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    dialog->close();
}

void MainWindowLayoutTest::selfAvatarOpensProfileSettings() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    MainWindow window(app);
    window.setMaiChatAccountIdProvider([] { return QStringLiteral("m_desktop"); });
    window.setMaiChatNicknameProvider([] { return QStringLiteral("我的昵称"); });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* avatarButton = window.findChild<QPushButton*>(QStringLiteral("navLogoContainer"));
    auto* profileCard = window.findChild<QWidget*>(QStringLiteral("selfProfileCard"));
    auto* profileAvatar = window.findChild<QLabel*>(QStringLiteral("selfProfileAvatar"));
    auto* profileName = window.findChild<QLabel*>(QStringLiteral("selfProfileName"));
    auto* profileId = window.findChild<QLabel*>(QStringLiteral("selfProfileId"));
    auto* stack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* settingsPage = window.findChild<QWidget*>(QStringLiteral("profilePage"));
    QVERIFY(avatarButton && profileCard && profileAvatar && profileName && profileId);
    QVERIFY(stack && settingsPage);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    QTest::mouseClick(avatarButton, Qt::LeftButton);
    QCOMPARE(stack->currentWidget(), settingsPage);
    QCOMPARE(profileName->text(), QStringLiteral("我的昵称"));
    QCOMPARE(profileId->text(), QStringLiteral("MaiChat 账号  m_desktop"));
    QVERIFY(!profileAvatar->pixmap().isNull());
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("phone-user"));
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_SELF_PROFILE");
    if (!capture.isEmpty()) QVERIFY(settingsPage->grab().save(QString::fromUtf8(capture)));
}

void MainWindowLayoutTest::navigationTextIsLeftAlignedAndContactsDoNotShowMessagePreview() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("这条消息不应该显示在通讯录"));

    MainWindow window(app);
    // 原来这里断言样式表含 text-align:left——那是导航按钮还有文字时的要求。
    // 现在是纯图标，改为直接钉住「没有文字」这个事实。
    auto* messagesNavButton = window.findChild<QPushButton*>(QStringLiteral("messagesNavButton"));
    QVERIFY(messagesNavButton != nullptr);
    QVERIFY(messagesNavButton->text().isEmpty());

    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    QVERIFY(contactsNavButton != nullptr);
    contactsNavButton->click();

    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
    QVERIFY(contactsList != nullptr);
    QVERIFY(contactsList->count() > 0);
    auto* item = contactsList->item(0);
    QVERIFY(item != nullptr);
    QVERIFY(item->data(Qt::UserRole + 2).toString().isEmpty());
    QVERIFY(item->data(Qt::UserRole + 3).toString().isEmpty());
}

void MainWindowLayoutTest::sectionTitleFollowsSelectedNavigation() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("通讯录里不应该显示这条消息摘要"));

    MainWindow window(app);
    const auto labels = window.findChildren<QLabel*>();
    for (QLabel* label : labels) {
        QVERIFY(label->text() != QStringLiteral("远程 IM"));
    }

    auto* messagesTitle = window.findChild<QLabel*>(QStringLiteral("messagesSectionTitle"));
    auto* conversationTitle = window.findChild<QLabel*>(QStringLiteral("conversationSectionTitle"));
    auto* contactsTitle = window.findChild<QLabel*>(QStringLiteral("contactsSectionTitle"));
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* contactsPage = window.findChild<QWidget*>(QStringLiteral("contactsPage"));
    auto* conversationList = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));

    // 会话栏不重复展示消息标题；添加操作与列表仍保留。
    QVERIFY(messagesTitle == nullptr);
    QVERIFY(conversationTitle == nullptr);
    QVERIFY2(contactsTitle == nullptr, "通讯录页的标题应当已被搜索框取代");
    for (QLabel* label : labels) {
        QVERIFY2(label->text() != QStringLiteral("通讯录"), "不该再有「通讯录」这行标题文字");
    }
    auto* search = window.findChild<QLineEdit*>(QStringLiteral("globalSearchBox"));
    QVERIFY2(search != nullptr && search->isHidden(), "会话搜索入口应隐藏");
    auto* contactsSearch = window.findChild<QLineEdit*>(QStringLiteral("contactsSearchBox"));
    QVERIFY2(contactsSearch != nullptr && contactsSearch->isHidden(), "通讯录搜索入口应隐藏");
    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contentStack != nullptr);
    QVERIFY(contactsPage != nullptr);
    QVERIFY(conversationList != nullptr);
    QVERIFY(contactsList != nullptr);

    contactsNavButton->click();
    QCOMPARE(contentStack->currentWidget(), contactsPage);
    QCOMPARE(contactsList->count(), 1);
    QVERIFY(contactsList->item(0)->data(Qt::UserRole + 2).toString().isEmpty());
    QVERIFY(contactsList->item(0)->data(Qt::UserRole + 3).toString().isEmpty());
    QVERIFY(
        conversationList->item(0)->data(Qt::UserRole + 2).toString().contains(QStringLiteral("通讯录里不应该显示")));
}

// 通讯录页的搜索框必须搜联系人（而不是搜消息），且要和消息搜索一样容错：
// 严格 contains 的话，备注名记岔一个字就什么都搜不出来。
void MainWindowLayoutTest::visibleContactsNavigationSwitchesMiddlePane() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("消息页摘要"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* contactsPage = window.findChild<QWidget*>(QStringLiteral("contactsPage"));
    auto* messagesPage = window.findChild<QWidget*>(QStringLiteral("messagesPage"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));

    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contentStack != nullptr);
    QVERIFY(contactsPage != nullptr);
    QVERIFY(messagesPage != nullptr);
    QVERIFY(contactsList != nullptr);

    QTest::mouseClick(contactsNavButton, Qt::LeftButton);

    QTRY_COMPARE(contentStack->currentWidget(), contactsPage);
    QVERIFY(!messagesPage->isVisible());
    QVERIFY(contactsPage->isVisible());
    QCOMPARE(contactsList->count(), 1);
    QVERIFY(contactsList->item(0)->data(Qt::UserRole + 2).toString().isEmpty());
}

void MainWindowLayoutTest::navigationSelectionFollowsContentStackCurrentPage() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    auto* messageNavButton = window.findChild<QPushButton*>(QStringLiteral("messagesNavButton"));
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contentStack = window.findChild<QStackedWidget*>(QStringLiteral("contentStack"));
    auto* messagesPage = window.findChild<QWidget*>(QStringLiteral("messagesPage"));
    auto* contactsPage = window.findChild<QWidget*>(QStringLiteral("contactsPage"));

    QVERIFY(messageNavButton != nullptr);
    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contentStack != nullptr);
    QVERIFY(messagesPage != nullptr);
    QVERIFY(contactsPage != nullptr);

    contactsNavButton->click();
    QCOMPARE(contentStack->currentWidget(), contactsPage);
    QCOMPARE(contactsNavButton->property("selected").toBool(), true);

    contentStack->setCurrentWidget(messagesPage);

    QCOMPARE(messageNavButton->property("selected").toBool(), true);
    QCOMPARE(contactsNavButton->property("selected").toBool(), false);
}

void MainWindowLayoutTest::contactsDirectoryUsesSingleLineRows() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("house-obs-studio"), QStringLiteral("house-obs-studio"));

    MainWindow window(app);
    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));

    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contactsList != nullptr);

    contactsNavButton->click();

    QCOMPARE(contactsList->count(), 1);
    QVERIFY(contactsList->item(0)->sizeHint().height() <= 56);
    QVERIFY(contactsList->sizeHintForRow(0) <= 56);
}

void MainWindowLayoutTest::receivedMessagesKeepTheSameLeftEdge_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("short") << QStringLiteral("好");
    QTest::newRow("below-old-threshold") << QString(49, QChar(0x6587));
    QTest::newRow("at-old-threshold") << QString(50, QChar(0x6587));
    QTest::newRow("above-old-threshold") << QString(51, QChar(0x6587));
    QTest::newRow("multiline") << QStringLiteral("第一行\n第二行");
}

void MainWindowLayoutTest::receivedMessagesKeepTheSameLeftEdge() {
    QFETCH(QString, text);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), text);
    MainWindow window(app);
    window.resize(1200, 850);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAvatarIncoming")) == nullptr);
    auto* view = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    auto* row = window.findChild<QWidget*>(QStringLiteral("messageRowIncoming"));
    QVERIFY(row);
    QVERIFY(view);
    QTRY_COMPARE(view->mapTo(row, QPoint()).x(), 0);
    // 正文首行按排版行距调整上下留白，总内边距仍为两侧各 8。
    const int padding = UiZoom::s(8);
    const int inset = qMin(padding, qRound(UiZoom::textPixels(UiZoom::TextRole::Body) *
                                            TypographyTokens::kLineGapRatio / 2));
    QTRY_COMPARE(view->mapTo(row, QPoint()).y(), padding + inset);
    QTRY_VERIFY(view->width() >= row->contentsRect().width() - UiZoom::s(14) - 2);
}

void MainWindowLayoutTest::wideChatUsesWiderMessageBubbles() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fakeClient = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    RemoteIMMessage outgoingMessage;
    outgoingMessage.id = QStringLiteral("outgoing-avatar-anchor");
    outgoingMessage.fromUserId = QStringLiteral("desktop-user");
    outgoingMessage.toUserId = QStringLiteral("phone-user");
    outgoingMessage.direction = RemoteIMMessageDirection::Outgoing;
    outgoingMessage.status = RemoteIMMessageStatus::Sent;
    outgoingMessage.text = QStringLiteral("用于定位本方头像列");
    app.chatState().appendMessageForRestore(outgoingMessage);

    MainWindow window(app);
    window.resize(1680, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    fakeClient->emitIncomingText(QStringLiteral("phone-user"),
                                 QStringLiteral("这是一段比较长的 AICLI 输出内容，用来验证桌面宽屏下消息气泡不会过窄，"
                                                "否则右侧会出现大片没有意义的空白，文本也会被迫换成太多行。"));

    auto* incomingBubble = window.findChild<QWidget*>(QStringLiteral("messageBubbleIncoming"));
    QVERIFY(incomingBubble != nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAvatarIncoming")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAvatarOutgoing")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageAuthorLabel")) == nullptr);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("messageRelationBadge")) == nullptr);
    QTRY_VERIFY(incomingBubble->maximumWidth() >= 820);
    QTRY_VERIFY(incomingBubble->minimumWidth() >= 820);
    auto* incomingRow = incomingBubble->parentWidget();
    QTRY_COMPARE(incomingBubble->mapTo(incomingRow, QPoint()).x(), 0);
    QTRY_VERIFY(incomingBubble->width() >= incomingRow->contentsRect().width() - 2);
    auto* outgoingRow = window.findChild<QWidget*>(QStringLiteral("messageRowOutgoing"));
    QVERIFY(outgoingRow);
    auto* outgoingView = outgoingRow->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(outgoingView);
    QVERIFY(outgoingView->plainText().endsWith(outgoingView->property("messageTimestamp").toString()));
}

void MainWindowLayoutTest::restoredLongMessagesExpandAfterWindowIsShown() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(
        QStringLiteral("phone-user"),
        QStringLiteral("这是一段在窗口显示前就已经存在的历史长消息，用来模拟登录后拉取到的 AICLI 输出。"
                       "窗口完成布局后，这类历史消息也应该使用宽屏消息区的可用宽度，不能继续保持窄气泡。"));

    MainWindow window(app);
    window.resize(1680, 900);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* incomingBubble = window.findChild<QWidget*>(QStringLiteral("messageBubbleIncoming"));
    QVERIFY(incomingBubble != nullptr);
    auto* messageScroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    QVERIFY(messageScroll != nullptr);
    QTRY_VERIFY2(incomingBubble->minimumWidth() >= 820,
                 qPrintable(QStringLiteral("min=%1 max=%2 viewport=%3 expanded=%4")
                                .arg(incomingBubble->minimumWidth())
                                .arg(incomingBubble->maximumWidth())
                                .arg(messageScroll->viewport()->width())
                                .arg(incomingBubble->property("expandedTextBubble").toBool())));
}

void MainWindowLayoutTest::slashCommandMenuSendsWithoutChangingDraft() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* button = window.findChild<QPushButton*>(QStringLiteral("composerCommandButton"));
    auto* menu = window.findChild<QMenu*>(QStringLiteral("composerCommandMenu"));
    QVERIFY(editor && button && menu);
    const auto definitions = slashCommandDefinitions();
    QCOMPARE(menu->actions().size(), definitions.size());
    for (qsizetype index = 0; index < definitions.size(); ++index)
        QCOMPARE(menu->actions().at(index)->objectName(), definitions.at(index).objectName);
    QSignalSpy shown(menu, &QMenu::aboutToShow);
    editor->setPlainText(QStringLiteral("Keep my draft"));
    QEvent enterButton(QEvent::Enter);
    QApplication::sendEvent(button, &enterButton);
    QVERIFY(menu->isVisible());
    QCOMPARE(shown.count(), 1);
    QEvent repeatedEnter(QEvent::Enter);
    QApplication::sendEvent(button, &repeatedEnter);
    QCOMPARE(shown.count(), 1);
    QEvent leaveButton(QEvent::Leave);
    QApplication::sendEvent(button, &leaveButton);
    QVERIFY(menu->isVisible());
    auto* action = menu->findChild<QAction*>(QStringLiteral("slashCommandButton_status"));
    QVERIFY(action);
    action->trigger();
    QCOMPARE(fake->lastText(), QStringLiteral("/status"));
    QCOMPARE(editor->toPlainText(), QStringLiteral("Keep my draft"));
    menu->hide();
    button->click();
    QVERIFY(!menu->isVisible());
    button->setFocus();
    QTest::keyClick(button, Qt::Key_Space);
    QVERIFY(menu->isVisible());
    menu->hide();
    app.addContact(QStringLiteral("other-user"), QStringLiteral("Other"));
    app.selectPeer(QStringLiteral("phone-user"));
    QApplication::sendEvent(button, &enterButton);
    QVERIFY(menu->isVisible());
    app.selectPeer(QStringLiteral("other-user"));
    action->trigger();
    QCOMPARE(fake->lastTextPeerId(), QStringLiteral("phone-user"));
}

void MainWindowLayoutTest::typingSlashDoesNotOpenCommandMenu() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* menu = window.findChild<QMenu*>(QStringLiteral("composerCommandMenu"));
    QVERIFY(editor && menu);
    editor->setFocus();
    editor->setPlainText(QStringLiteral("/goal "));
    QTextCursor cursor = editor->textCursor();
    cursor.movePosition(QTextCursor::End);
    editor->setTextCursor(cursor);
    QInputMethodEvent composing(QStringLiteral("n"), {});
    QApplication::sendEvent(editor, &composing);
    QInputMethodEvent committed(QString(), {});
    committed.setCommitString(QStringLiteral("你好"));
    QApplication::sendEvent(editor, &committed);
    QCOMPARE(editor->toPlainText(), QStringLiteral("/goal 你好"));
    QVERIFY(!menu->isVisible());
}

void MainWindowLayoutTest::deleteKeyClearsMessagesButKeepsContactInConversationList() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("remove me"));
    app.addContact(QStringLiteral("other-user"), QStringLiteral("Other"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* conversationList = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(conversationList != nullptr);

    conversationList->setCurrentRow(0);
    conversationList->setFocus();
    QCOMPARE(conversationList->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("phone-user"));
    confirmNextContactDeletion();
    QTest::keyClick(conversationList, Qt::Key_Delete);

    // 会话列表只清空聊天记录：好友保留（删除好友是通讯录的功能）。
    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 0);
    QCOMPARE(app.chatState().contacts().size(), 2);
    QCOMPARE(app.chatState().contacts().first().userId, QStringLiteral("phone-user"));
}

void MainWindowLayoutTest::deleteKeyRemovesContactAndMessagesFromContactsList() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("remove me"));
    app.addContact(QStringLiteral("other-user"), QStringLiteral("Other"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* contactsNavButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    auto* contactsList = window.findChild<QListWidget*>(QStringLiteral("contactsList"));
    QVERIFY(contactsNavButton != nullptr);
    QVERIFY(contactsList != nullptr);

    contactsNavButton->click();
    contactsList->setCurrentRow(0);
    contactsList->setFocus();
    QCOMPARE(contactsList->currentItem()->data(Qt::UserRole).toString(), QStringLiteral("phone-user"));
    confirmNextContactDeletion();
    QTest::keyClick(contactsList, Qt::Key_Delete);

    QCOMPARE(app.chatState().messagesWith(QStringLiteral("phone-user")).size(), 0);
    QCOMPARE(app.chatState().contacts().size(), 1);
    QCOMPARE(app.chatState().contacts().first().userId, QStringLiteral("other-user"));
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("other-user"));
}

void MainWindowLayoutTest::navigationIconsDoNotUsePrivateFontGlyphProperties() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);

    for (const QString& objectName : {QStringLiteral("messagesNavButton"), QStringLiteral("contactsNavButton"),
                                      QStringLiteral("settingsNavButton")}) {
        auto* button = window.findChild<QPushButton*>(objectName);
        QVERIFY(button != nullptr);
        QVERIFY(!button->property("navGlyph").isValid());
        QVERIFY(!button->icon().isNull());
    }
}

void MainWindowLayoutTest::conversationListShowsUnreadBadgeAndClearsOnOpen() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    // 非选中会话收到两条实时消息 → 红点数 2；选中会话（phone-user）不计。
    app.chatState().receiveText(QStringLiteral("phone-user"), QStringLiteral("已读消息"));
    app.chatState().receiveText(QStringLiteral("mac-user"), QStringLiteral("未读一"));
    app.chatState().receiveText(QStringLiteral("mac-user"), QStringLiteral("未读二"));

    MainWindow window(app);
    auto* conversationList = window.findChild<QListWidget*>(QStringLiteral("conversationList"));
    QVERIFY(conversationList != nullptr);
    QCOMPARE(conversationList->count(), 2);

    int phoneRow = -1;
    int macRow = -1;
    for (int row = 0; row < conversationList->count(); ++row) {
        const QString userId = conversationList->item(row)->data(Qt::UserRole).toString();
        if (userId == QStringLiteral("phone-user")) phoneRow = row;
        if (userId == QStringLiteral("mac-user")) macRow = row;
    }
    QVERIFY(phoneRow >= 0);
    QVERIFY(macRow >= 0);
    QCOMPARE(conversationList->item(phoneRow)->data(Qt::UserRole + 4).toInt(), 0);
    QCOMPARE(conversationList->item(macRow)->data(Qt::UserRole + 4).toInt(), 2);

    // 点开该会话（触发 selectPeer + stateChanged 重刷）：红点清零。
    conversationList->setCurrentRow(macRow);
    for (int row = 0; row < conversationList->count(); ++row) {
        const QString userId = conversationList->item(row)->data(Qt::UserRole).toString();
        if (userId == QStringLiteral("mac-user")) macRow = row;
    }
    QCOMPARE(conversationList->item(macRow)->data(Qt::UserRole + 4).toInt(), 0);
    QCOMPARE(app.chatState().unreadCount(QStringLiteral("mac-user")), 0);
}

void MainWindowLayoutTest::everyNavButtonIsStyledConsistently() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);

    // 导航按钮样式是按 objectName 逐个列举的，新增一项时极易漏进选择器——
    // 漏了就掉回 QPushButton 默认居中布局，与其余项对不齐（远程页上线时就踩过）。
    // 这里断言每个导航按钮都出现在样式表里，且共用同一条左对齐规则。
    const QString styleSheet = window.styleSheet();
    const QStringList navObjectNames{QStringLiteral("messagesNavButton"), QStringLiteral("cloudNavButton"),
                                     QStringLiteral("agentNavButton"), QStringLiteral("connectorNavButton"),
                                     QStringLiteral("contactsNavButton"),
                                     QStringLiteral("settingsNavButton")};

    for (const QString& name : navObjectNames) {
        auto* button = window.findChild<QPushButton*>(name);
        QVERIFY2(button != nullptr, qPrintable(name));
        QVERIFY2(styleSheet.contains(QStringLiteral("#%1 ").arg(name)) ||
                     styleSheet.contains(QStringLiteral("#%1,").arg(name)),
                 qPrintable(QStringLiteral("%1 缺少基础样式规则").arg(name)));
        QVERIFY2(styleSheet.contains(QStringLiteral("#%1[selected=\"true\"]").arg(name)),
                 qPrintable(QStringLiteral("%1 缺少选中态样式规则").arg(name)));
    }

    // 所有导航按钮左边缘应当一致（同在导航栏布局里，宽度相同）。
    const int width = window.findChild<QPushButton*>(navObjectNames.first())->width();
    for (const QString& name : navObjectNames) {
        QCOMPARE(window.findChild<QPushButton*>(name)->width(), width);
    }
}

void MainWindowLayoutTest::accountAvatarFollowsIMProfile() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    auto* logo = window.findChild<QLabel*>(QStringLiteral("navLogo"));
    QVERIFY(logo);
    QVERIFY(!logo->pixmap().isNull());
    QCOMPARE(logo->accessibleName(), QStringLiteral("desktop-user"));
    fake->selfProfileReceived(QStringLiteral("desktop-user"), QStringLiteral("My Name"),
                              QStringLiteral("https://example.com/new-avatar.jpg"));
    QCOMPARE(app.selfProfile().avatarUrl, QStringLiteral("https://example.com/new-avatar.jpg"));
    QCOMPARE(logo->accessibleName(), QStringLiteral("My Name"));
    fake->selfProfileReceived(QStringLiteral("other-user"), QStringLiteral("Other"),
                              QStringLiteral("https://example.com/other.jpg"));
    QCOMPARE(app.selfProfile().displayName, QStringLiteral("My Name"));
    QCOMPARE(logo->accessibleName(), QStringLiteral("My Name"));
    QCOMPARE(app.chatState().contacts().size(), 0);
}

void MainWindowLayoutTest::connectionStatusLivesInSelfProfile() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto* statusDot = window.findChild<QLabel*>(QStringLiteral("connectionStatusDot"));
    auto* statusText = window.findChild<QLabel*>(QStringLiteral("selfConnectionStatus"));
    auto* logoContainer = window.findChild<QWidget*>(QStringLiteral("navLogoContainer"));
    auto* profileCard = window.findChild<QWidget*>(QStringLiteral("selfProfileCard"));
    auto* chatHeader = window.findChild<QWidget*>(QStringLiteral("chatHeader"));
    QVERIFY(statusDot != nullptr);
    QVERIFY(statusText != nullptr);
    QVERIFY(logoContainer != nullptr);
    QVERIFY(profileCard != nullptr);
    QVERIFY(chatHeader != nullptr);
    QVERIFY(profileCard->isAncestorOf(statusDot));
    QVERIFY(profileCard->isAncestorOf(statusText));
    QVERIFY(!logoContainer->isAncestorOf(statusDot));
    QVERIFY(!chatHeader->isAncestorOf(statusDot));
    QCOMPARE(statusDot->text(), QString());
    QCOMPARE(statusDot->property("connected").toBool(), false);
    QCOMPARE(statusText->text(), QStringLiteral("消息未连接"));

    // 形状必须真是个圆。QSS 的 border-radius 在非整数缩放倍率下会塌成圆角方块
    // （尺寸与圆角各自四舍五入，半径小于半边长），所以这里直接看画出来的像素：
    // 四角透明、中心不透明。断言「有个 QLabel 在那儿」是看不出方块的。
    const QPixmap painted = statusDot->pixmap();
    QVERIFY2(!painted.isNull(), "状态点没有画出来");
    const QImage image = painted.toImage();
    QCOMPARE(qAlpha(image.pixel(0, 0)), 0);
    QCOMPARE(qAlpha(image.pixel(image.width() - 1, 0)), 0);
    QCOMPARE(qAlpha(image.pixel(0, image.height() - 1)), 0);
    QVERIFY2(qAlpha(image.pixel(image.width() / 2, image.height() / 2)) > 200, "状态点中心是透明的，等于没画");

    app.connectToService(1, QStringLiteral("test-user-sig"));
    QTRY_COMPARE(statusDot->property("connected").toBool(), true);
    QCOMPARE(statusText->text(), QStringLiteral("消息已连接"));
    QCOMPARE(statusDot->text(), QString());
    QVERIFY(statusDot->toolTip().contains(QStringLiteral("已连接")));
    app.disconnectFromService();
    QTRY_COMPARE(statusText->text(), QStringLiteral("消息未连接"));
}

void MainWindowLayoutTest::fileBubbleOffersContextMenu() {
    QTemporaryDir dir;
    const QString sourcePath = dir.filePath(QStringLiteral("report.md"));
    {
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.write("# 报告\n正文");
    }

    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveFile(QStringLiteral("phone-user"), sourcePath, QStringLiteral("report.md"),
                                QStringLiteral("text/markdown"), 10);

    MainWindow window(app);
    auto* fileButton = window.findChild<QPushButton*>(QStringLiteral("messageFileButton"));
    QVERIFY(fileButton != nullptr);
    // 自定义右键菜单（预览 / 保存到本地）挂在文件气泡按钮上。
    QCOMPARE(fileButton->contextMenuPolicy(), Qt::CustomContextMenu);
}

void MainWindowLayoutTest::imageBubbleOffersContextMenu() {
    QTemporaryDir dir;
    const QString imagePath = dir.filePath(QStringLiteral("shot.png"));
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(imagePath));

    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveImage(QStringLiteral("phone-user"), imagePath, 8, 8, 100);

    MainWindow window(app);
    auto* imageLabel = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(imageLabel != nullptr);
    // 自定义右键菜单（复制 / 预览 / 保存到本地）挂在图片缩略图上。
    QCOMPARE(imageLabel->contextMenuPolicy(), Qt::CustomContextMenu);
}

// 静态像素回归使用真实预览 Dialog；Alpha 通道容器不能直接等同于透明内容。
void MainWindowLayoutTest::imagePreviewZoomsAndPans_data() {
    QTest::addColumn<bool>("nativePinch");
    QTest::newRow("mouse-wheel-and-drag") << false;
    QTest::newRow("native-pinch-and-trackpad-pan") << true;
}

void MainWindowLayoutTest::imagePreviewZoomsAndPans() {
    QFETCH(bool, nativePinch);
    QImage pixels(640, 480, QImage::Format_RGB32);
    {
        QPainter painter(&pixels);
        painter.fillRect(QRect(0, 0, 320, 240), Qt::red);
        painter.fillRect(QRect(320, 0, 320, 240), Qt::green);
        painter.fillRect(QRect(0, 240, 320, 240), Qt::blue);
        painter.fillRect(QRect(320, 240, 320, 240), Qt::yellow);
    }
    QPixmap original = QPixmap::fromImage(pixels);
    original.setDevicePixelRatio(nativePinch ? 2 : 1);
    ImagePreviewDialog preview(original);
    preview.resize(320, 240);
    preview.show();
    QVERIFY(QTest::qWaitForWindowExposed(&preview));
    const WId identity = preview.winId();
    const auto captureEvidence = [&](const QString& stage) {
        const QString directory = qEnvironmentVariable("MAICHAT_IMAGE_ZOOM_EVIDENCE_DIR");
        if (directory.isEmpty()) return;
        QVERIFY(QDir().mkpath(directory));
        QVERIFY(preview.grab().save(QDir(directory).filePath(QString::fromLatin1(QTest::currentDataTag()) +
                                                             QStringLiteral("-") + stage + QStringLiteral(".png"))));
    };
    const auto sample = [&] {
        const QPixmap frame = preview.grab();
        return frame.toImage().pixelColor(qRound(170 * frame.devicePixelRatioF()),
                                          qRound(130 * frame.devicePixelRatioF()));
    };
    QCOMPARE(sample(), QColor(Qt::yellow));
    captureEvidence(QStringLiteral("fit"));
    const QPointF anchor(80, 60);
    const QPointF global = preview.mapToGlobal(anchor.toPoint());
    if (nativePinch) {
        // Use Cocoa's public Qt event contract, including its begin/end sequence.
        // This reaches a real native window; it does not claim hardware touch injection.
        for (const auto type : {Qt::BeginNativeGesture, Qt::ZoomNativeGesture, Qt::EndNativeGesture}) {
            QNativeGestureEvent event(type, QPointingDevice::primaryPointingDevice(), 2, anchor, anchor, global,
                                      type == Qt::ZoomNativeGesture ? 1.0 : 0.0, {});
            QApplication::sendEvent(&preview, &event);
        }
    } else {
        QWheelEvent event(anchor, global, {}, QPoint(0, 480), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(&preview, &event);
    }
    QCOMPARE(sample(), QColor(Qt::red));
    captureEvidence(QStringLiteral("zoom"));
    QCOMPARE(preview.winId(), identity);
    if (nativePinch) {
        QWheelEvent event(anchor, global, QPoint(-140, -100), {}, Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate,
                          false);
        QApplication::sendEvent(&preview, &event);
    } else {
        QTest::mousePress(&preview, Qt::LeftButton, Qt::NoModifier, QPoint(160, 120));
        QMouseEvent move(QEvent::MouseMove, QPointF(20, 20), preview.mapToGlobal(QPoint(20, 20)), Qt::NoButton,
                         Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&preview, &move);
        QTest::mouseRelease(&preview, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    }
    QVERIFY2(preview.isVisible(), "A pan must not trigger the original click-to-close path");
    QCOMPARE(sample(), QColor(Qt::yellow));
    captureEvidence(QStringLiteral("pan"));
    QTest::mouseClick(&preview, Qt::LeftButton);
    QVERIFY(preview.isVisible());
    QTest::mouseDClick(&preview, Qt::LeftButton);
    QVERIFY(preview.isVisible());
    QCOMPARE(sample(), QColor(Qt::yellow));
    captureEvidence(QStringLiteral("reset"));
    QCOMPARE(preview.sourceImage().cacheKey(), original.cacheKey());
    QCOMPARE(preview.winId(), identity);
    // At fit size the original one-click close remains available.
    QTest::mouseClick(&preview, Qt::LeftButton);
    QVERIFY(!preview.isVisible());
}

void MainWindowLayoutTest::imagePreviewZoomKeepsHighDpiSourceAcrossResize() {
    QPixmap original(640, 480);
    original.fill(Qt::red);
    original.setDevicePixelRatio(2);
    ImagePreviewDialog preview(original);
    preview.resize(320, 240);
    preview.show();
    QVERIFY(QTest::qWaitForWindowExposed(&preview));
    const auto pinch = [&](qreal value) {
        const QPointF point(100, 70);
        QNativeGestureEvent event(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2, point, point,
                                  preview.mapToGlobal(point.toPoint()), value, {});
        QApplication::sendEvent(&preview, &event);
    };
    pinch(1000);
    preview.resize(420, 280);
    QCoreApplication::processEvents();
    QTest::mousePress(&preview, Qt::LeftButton, Qt::NoModifier, QPoint(200, 140));
    QMouseEvent move(QEvent::MouseMove, QPointF(-20000, -20000), QPointF(-20000, -20000), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(&preview, &move);
    QTest::mouseRelease(&preview, Qt::LeftButton, Qt::NoModifier, QPoint(20, 20));
    const QPixmap frame = preview.grab();
    const QImage capture = frame.toImage();
    for (const QPoint point : {QPoint(20, 20), QPoint(400, 20), QPoint(20, 260), QPoint(400, 260)})
        QCOMPARE(capture.pixelColor(qRound(point.x() * frame.devicePixelRatioF()),
                                    qRound(point.y() * frame.devicePixelRatioF())),
                 QColor(Qt::red));
    QVERIFY(preview.isVisible());
    QCOMPARE(preview.sourceImage().size(), QSize(640, 480));
    QCOMPARE(preview.sourceImage().devicePixelRatioF(), 2.0);
    QCOMPARE(preview.sourceImage().cacheKey(), original.cacheKey());
    pinch(-0.999999999);
    QTest::mouseClick(&preview, Qt::LeftButton);
    QVERIFY(!preview.isVisible());
}

void MainWindowLayoutTest::imagePreviewPreciseZeroPixelDoesNotZoom() {
    QPixmap original(640, 480);
    original.fill(Qt::red);
    ImagePreviewDialog preview(original);
    preview.resize(320, 240);
    preview.show();
    QVERIFY(QTest::qWaitForWindowExposed(&preview));
    const QPointF point(100, 70);
    // Cocoa can truncate a fractional precise pixel delta to zero while still
    // reporting a nonzero angle delta. This is a pan-stream no-op, not zoom.
    QWheelEvent event(point, preview.mapToGlobal(point.toPoint()), {}, QPoint(0, 1), Qt::NoButton, Qt::NoModifier,
                      Qt::ScrollUpdate, false);
    QApplication::sendEvent(&preview, &event);
    QTest::mouseClick(&preview, Qt::LeftButton);
    QVERIFY2(!preview.isVisible(), "Zero-pixel precise scrolling must leave fit-size click-to-close intact");
}

void MainWindowLayoutTest::imagePreviewZoomConvergesWhileClosing_data() {
    QTest::addColumn<int>("closeKind");
    QTest::newRow("escape") << 0;
    QTest::newRow("enter") << 1;
    QTest::newRow("window-close") << 2;
}

void MainWindowLayoutTest::imagePreviewZoomConvergesWhileClosing() {
    QFETCH(int, closeKind);
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-zoom-close.png"));
    QImage image(640, 480, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.fillRect(QRect(0, 0, 320, 240), Qt::red);
        painter.fillRect(QRect(320, 0, 320, 240), Qt::green);
        painter.fillRect(QRect(0, 240, 320, 240), Qt::blue);
        painter.fillRect(QRect(320, 240, 320, 240), Qt::yellow);
    }
    QVERIFY(image.save(path));
    RemoteIMApplication app(QStringLiteral("owned-zoom-close"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned"));
    app.chatState().receiveImage(QStringLiteral("owned-peer"), path, 640, 480, 100);
    app.selectPeer(QStringLiteral("owned-peer"));
    MainWindow window(app);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* source = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(source);
    QTRY_VERIFY(!source->pixmap().isNull() && source->isVisible() && !source->visibleRegion().isEmpty());
    const auto cleanup = qScopeGuard([&] {
        for (auto* dialog : window.findChildren<ImagePreviewDialog*>()) {
            dialog->setCloseHandler({});
            dialog->close();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    });
    QTest::mouseClick(source, Qt::LeftButton);
    QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview && preview->isVisible());
    auto* canvas = preview->findChild<QLabel*>(QStringLiteral("imagePreviewCanvas"));
    QVERIFY(canvas);
    // The animation starts with a full-size media canvas inside the white shell.
    QTRY_COMPARE(canvas->size(), QSize(640, 480));
    QTest::qWait(30);
    const WId identity = preview->winId();
    const QPointF anchor(preview->width() / 4.0, preview->height() / 4.0);
    QNativeGestureEvent zoom(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2, anchor, anchor,
                             preview->mapToGlobal(anchor.toPoint()), 1.0, {});
    QApplication::sendEvent(preview, &zoom);
    QWheelEvent pan(anchor, preview->mapToGlobal(anchor.toPoint()), QPoint(15, 10), {}, Qt::NoButton, Qt::NoModifier,
                    Qt::ScrollUpdate, false);
    QApplication::sendEvent(preview, &pan);
    const auto boundary = [](const QImage& frame) {
        const int row = frame.height() / 8;
        for (int x = 0; x < frame.width(); ++x) {
            const QColor color = frame.pixelColor(x, row);
            if (color.green() > 200 && color.red() < 40 && color.blue() < 40) return qreal(x) / frame.width();
        }
        return -1.0;
    };
    const qreal zoomedBoundary = boundary(preview->grab().toImage());
    QVERIFY(zoomedBoundary > 0.7);
    if (closeKind == 0)
        QTest::keyClick(preview, Qt::Key_Escape);
    else if (closeKind == 1)
        QTest::keyClick(preview, Qt::Key_Return);
    else
        preview->close();
    QVERIFY2(preview && preview->isVisible(), "The same window must perform the close handoff");
    const qreal initialBoundary = boundary(preview->grab().toImage());
    QVERIFY2(initialBoundary > 0.7, "Closing must not reset the image transform before animation");
    bool intermediate = false;
    bool converged = false;
    qreal lastBoundary = initialBoundary;
    QList<QImage> frames;
    QElapsedTimer timeout;
    timeout.start();
    while (preview && timeout.elapsed() < 1500) {
        if (preview->isVisible()) {
            QCOMPARE(preview->winId(), identity);
            const QImage frame = preview->grab().toImage();
            const qreal fraction = boundary(frame);
            lastBoundary = fraction;
            intermediate = intermediate || (fraction > 0.55 && fraction < 0.70);
            converged = converged || (fraction >= 0.48 && fraction <= 0.53);
            frames.push_back(frame);
        }
        QTest::qWait(7);
    }
    QVERIFY(preview.isNull());
    qInfo() << "[zoom-close-transform]" << "initial" << initialBoundary << "last" << lastBoundary << "frames"
            << frames.size() << "intermediate" << intermediate << "converged" << converged;
    QVERIFY2(intermediate, "The image transform must converge continuously while the same native window shrinks");
    QVERIFY2(converged, "The last visible image must approach the full source thumbnail rather than a zoomed crop");
    QVERIFY(source->isVisible());
    const QString evidence = qEnvironmentVariable("MAICHAT_IMAGE_ZOOM_EVIDENCE_DIR");
    if (!evidence.isEmpty()) {
        QVERIFY(QDir().mkpath(evidence));
        // Compress after the animation, so evidence I/O does not stall its frames.
        for (const qsizetype index : {qsizetype(0), frames.size() / 2, frames.size() - 1})
            QVERIFY(frames[index].save(QDir(evidence).filePath(QStringLiteral("close-") +
                                                               QString::fromLatin1(QTest::currentDataTag()) +
                                                               QStringLiteral("-%1.png").arg(index))));
    }
}

void MainWindowLayoutTest::imagePreviewCloseProgressContinuesWhenGeometryStops_data() {
    QTest::addColumn<bool>("constantGeometry");
    QTest::newRow("constant-geometry") << true;
    QTest::newRow("positive-edges-shrink-up-left") << false;
}

void MainWindowLayoutTest::imagePreviewCloseProgressContinuesWhenGeometryStops() {
    QFETCH(bool, constantGeometry);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-close-plateau.png"));
    QImage image(640, 480, QImage::Format_RGB32);
    {
        QPainter painter(&image);
        painter.fillRect(QRect(0, 0, 320, 240), Qt::red);
        painter.fillRect(QRect(320, 0, 320, 240), Qt::green);
        painter.fillRect(QRect(0, 240, 320, 240), Qt::blue);
        painter.fillRect(QRect(320, 240, 320, 240), Qt::yellow);
    }
    QVERIFY(image.save(path));
    RemoteIMApplication app(QStringLiteral("owned-close-plateau"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned"));
    app.chatState().receiveImage(QStringLiteral("owned-peer"), path, 640, 480, 100);
    app.selectPeer(QStringLiteral("owned-peer"));
    MainWindow window(app);
    window.resize(1200, 800);
    window.move(100, 100);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* source = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(source);
    QTRY_VERIFY(!source->pixmap().isNull() && source->isVisible() && !source->visibleRegion().isEmpty());
    const auto cleanup = qScopeGuard([&] {
        for (auto* dialog : window.findChildren<ImagePreviewDialog*>()) {
            dialog->setCloseHandler({});
            dialog->close();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    });
    QTest::mouseClick(source, Qt::LeftButton);
    QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview && preview->isVisible());
    auto* canvas = preview->findChild<QLabel*>(QStringLiteral("imagePreviewCanvas"));
    QVERIFY(canvas);
    // The shell added around the media is outside the animated canvas.
    QTRY_COMPARE(canvas->size(), QSize(640, 480));
    QTest::qWait(30);
    const WId identity = preview->winId();
    const qint64 sourceCacheKey = preview->sourceImage().cacheKey();
    const QPointF anchor(preview->width() / 4.0, preview->height() / 4.0);
    QNativeGestureEvent zoom(Qt::ZoomNativeGesture, QPointingDevice::primaryPointingDevice(), 2, anchor, anchor,
                             preview->mapToGlobal(anchor.toPoint()), 1000.0, {});
    QApplication::sendEvent(preview, &zoom);
    QTest::keyClick(preview, Qt::Key_Escape);
    QVERIFY2(preview && preview->isVisible(), "The source must remain valid for an animated close");
    QPropertyAnimation* closing = nullptr;
    for (auto* animation : preview->findChildren<QPropertyAnimation*>()) {
        if (animation->propertyName() == QByteArrayLiteral("geometry") &&
            animation->state() == QAbstractAnimation::Running)
            closing = animation;
    }
    QVERIFY(closing);
    // Read the production endpoint after native framing, lazy thumbnail layout
    // and the current screen DPR have settled. Reconstructing it before opening
    // can describe an earlier pixmap/layout state rather than this actual close.
    const QRect destination = closing->endValue().toRect();
    QVERIFY(destination.left() > 0 && destination.top() > 0 && !destination.isEmpty());
    QCOMPARE(closing->duration(), 220);
    QCOMPARE(closing->easingCurve().type(), QEasingCurve::OutCubic);
    // Keep the real widget and animation, but control time so timer scheduling
    // cannot hide an integer-geometry plateau or turn this into a timing flake.
    closing->pause();
    closing->setCurrentTime(0);
    // Keep the real close target and either remove geometric movement entirely,
    // or make every positive edge shrink toward it and plateau before 220ms.
    const QRect start = constantGeometry
                            ? destination
                            : QRect(destination.topLeft() + QPoint(100, 100), destination.size() + QSize(80, 60));
    closing->setStartValue(start);
    QCOMPARE(preview->geometry(), start);
    const auto boundary = [&] {
        const QImage frame = preview->grab().toImage();
        const int row = frame.height() / 8;
        for (int x = 0; x < frame.width(); ++x) {
            const QColor color = frame.pixelColor(x, row);
            if (color.green() > 200 && color.red() < 40 && color.blue() < 40)
                return qreal(x) / frame.width();
        }
        return -1.0;
    };
    qreal intermediateBoundary = -1;
    for (int time = 1; time <= 200; ++time) {
        closing->setCurrentTime(time);
        if (time == 160) intermediateBoundary = boundary();
    }
    const qreal plateauBoundary = boundary();
    qInfo() << "[zoom-close-geometry-plateau]" << "constant" << constantGeometry << "start" << start
            << "destination" << destination << "intermediate" << intermediateBoundary << "at200ms"
            << plateauBoundary;
    QCOMPARE(preview->geometry(), destination);
    QVERIFY2(intermediateBoundary > 0.62 && intermediateBoundary < 0.70,
             "Image content must converge continuously even if the geometry never changes");
    QVERIFY2(plateauBoundary > 0.49 && plateauBoundary < 0.52,
             "The image clock must keep advancing after integer geometry reaches its destination");
    closing->setCurrentTime(219);
    const qreal finalBoundary = boundary();
    QVERIFY(finalBoundary > 0.49 && finalBoundary < 0.51);
    QCOMPARE(preview->winId(), identity);
    QCOMPARE(preview->sourceImage().cacheKey(), sourceCacheKey);
    QVERIFY(preview->isVisible());
}

void MainWindowLayoutTest::imagePreviewUsesLightGrayCanvasOnlyForActualTransparency() {
    const QColor foreground(32, 160, 64);
    const auto check = [&](const QImage& input, const QColor& canvas) {
        const QPixmap original = QPixmap::fromImage(input, Qt::NoOpaqueDetection);
        QVERIFY(original.hasAlphaChannel());
        const QImage before = original.toImage();
        ImagePreviewDialog preview(original);
        QCOMPARE(preview.canvasColor(), canvas);
        preview.resize(360, 240);
        preview.show();
        QVERIFY(QTest::qWaitForWindowExposed(&preview));
        QCoreApplication::processEvents();
        preview.resize(362, 242);
        QCoreApplication::processEvents();
        preview.resize(360, 240);
        QCoreApplication::processEvents();
        const QPixmap capture = preview.grab();
        const QImage pixels = capture.toImage();
        const qreal dpr = capture.devicePixelRatioF();
        auto* viewport = preview.findChild<QLabel*>(QStringLiteral("imagePreviewCanvas"));
        QVERIFY(viewport);
        QCOMPARE(viewport->geometry(), preview.rect());
        QCOMPARE(pixels.pixelColor(0, qRound(120 * dpr)), canvas);
        QCOMPARE(pixels.pixelColor(qRound(6 * dpr), qRound(6 * dpr)), canvas);
        QCOMPARE(pixels.pixelColor(qRound(180 * dpr), qRound(120 * dpr)), foreground);
        QCOMPARE(preview.sourceImage().toImage(), before);
        QCOMPARE(original.toImage(), before);
        QCOMPARE(preview.canvasColor(), canvas);
        preview.close();
    };
    QImage transparent(256, 192, QImage::Format_RGBA8888);
    transparent.fill(Qt::transparent);
    {
        QPainter painter(&transparent);
        painter.fillRect(QRect(32, 24, 192, 144), foreground);
    }
    check(transparent, QColor(QStringLiteral("#ededed")));
    QImage opaque(256, 192, QImage::Format_RGBA8888);
    opaque.fill(foreground);
    check(opaque, QColor(10, 10, 10));
}

void MainWindowLayoutTest::incomingImagePixelsAlignWithBodyAndPreview_data() {
    QTest::addColumn<QSize>("pixels");
    QTest::addColumn<qreal>("zoom");
    for (const qreal zoom : {1.0, 2.0}) {
        QTest::newRow(qPrintable(QStringLiteral("portrait-%1").arg(zoom))) << QSize(180, 400) << zoom;
        QTest::newRow(qPrintable(QStringLiteral("landscape-%1").arg(zoom))) << QSize(600, 200) << zoom;
        QTest::newRow(qPrintable(QStringLiteral("small-%1").arg(zoom))) << QSize(60, 90) << zoom;
    }
}

void MainWindowLayoutTest::incomingImagePixelsAlignWithBodyAndPreview() {
    QFETCH(QSize, pixels);
    QFETCH(qreal, zoom);
    ScopedMessageHeaderFont fonts;
    const qreal oldZoom = UiZoom::factor();
    const auto restoreZoom = qScopeGuard([oldZoom] { UiZoom::setFactor(oldZoom); });
    UiZoom::setFactor(zoom);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-alignment.png"));
    QImage original(pixels, QImage::Format_RGBA8888);
    original.fill(QColor(32, 151, 211));
    QVERIFY(original.save(path));
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app(QStringLiteral("owner"), std::move(client));
    app.addContact(QStringLiteral("peer"), QStringLiteral("Owned alignment"));
    app.selectPeer(QStringLiteral("peer"));
    emit fake->incomingText(QStringLiteral("peer"), QStringLiteral("图片对齐基准：正文与缩略图共用可见左沿。"));
    app.chatState().receiveImage(QStringLiteral("peer"), path, pixels.width(), pixels.height(), QFileInfo(path).size());
    MainWindow window(app);
    window.resize(1280, 850);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* body = window.findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    auto* image = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(body && image);
    QTRY_VERIFY(!image->pixmap().isNull());
    // Cache hits and late decodes must fit the original logical slot,
    // even when the pixmap needs a fractional pixel ratio.
    const auto logicalSize = image->pixmap().deviceIndependentSize();
    QVERIFY(logicalSize.width() <= UiZoom::s(280));
    QVERIFY(logicalSize.height() <= UiZoom::s(200));
    QTRY_VERIFY(image->width() >= image->pixmap().width() / image->pixmap().devicePixelRatioF() &&
                image->height() >= image->pixmap().height() / image->pixmap().devicePixelRatioF());
    QCoreApplication::processEvents();
    const auto ink = [](QWidget* widget, bool photo) {
        const QImage snapshot = widget->grab().toImage();
        int left = snapshot.width(), top = snapshot.height(), right = -1, bottom = -1;
        for (int y = 0; y < snapshot.height(); ++y) for (int x = 0; x < snapshot.width(); ++x) {
            const QColor c = snapshot.pixelColor(x, y);
            const bool visible = photo ? c.red() < 80 && c.green() > 90 && c.green() < 210 && c.blue() > 150
                                       : c.alpha() > 200 && c.red() < 180 && c.green() < 180 && c.blue() < 180;
            if (!visible) continue;
            left = qMin(left, x); top = qMin(top, y); right = qMax(right, x); bottom = qMax(bottom, y);
        }
        const qreal ratio = snapshot.devicePixelRatio();
        return right < left ? QRectF() : QRectF(left / ratio, top / ratio, (right-left+1) / ratio, (bottom-top+1) / ratio);
    };
    const QRectF photo = ink(image, true);
    const QRectF text = ink(body, false);
    QVERIFY(!photo.isEmpty() && !text.isEmpty());
    const qreal imageX = image->mapTo(&window, QPoint()).x() + photo.left();
    const qreal bodyX = body->mapTo(&window, QPoint()).x() + text.left();
    qInfo("thumbnail_alignment source=%dx%d zoom=%.1f body=%.2f image=%.2f", pixels.width(), pixels.height(), zoom, bodyX, imageX);
    const QString capture = qEnvironmentVariable("MAICHAT_IMAGE_ALIGNMENT_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(window.grab().save(QDir(capture).filePath(QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png"))));
    }
    QVERIFY2(qAbs(imageX - bodyX) <= UiZoom::s(2), "Visible image pixels must align with the body, not the centered placeholder");
    const QRect expected(image->mapToGlobal(photo.topLeft().toPoint()), photo.size().toSize());
    const QRect sourceFrame = image->geometry();
    const QSizeF natural = QSizeF(image->pixmap().size()) / image->pixmap().devicePixelRatioF();
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    QVERIFY(scroll);
    const QRect viewport(scroll->viewport()->mapToGlobal(QPoint()), scroll->viewport()->size());
    const bool entireImageVisible = qAbs(photo.width() - natural.width()) <= 1 &&
        qAbs(photo.height() - natural.height()) <= 1 && viewport.contains(expected);
    qInfo("thumbnail_preview full_source=%d", entireImageVisible ? 1 : 0);
    QTest::mouseClick(image, Qt::LeftButton, Qt::NoModifier, photo.center().toPoint());
    QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview && preview->isVisible());
    const auto opening = preview->findChildren<QPropertyAnimation*>();
    if (entireImageVisible) {
        QVERIFY(!opening.isEmpty());
        QCOMPARE(opening.last()->startValue().toRect(), expected);
    } else {
        // A clipped pixmap has no valid whole-image source rect. Open directly
        // instead of manufacturing an animation from a scaled visible fragment.
        QVERIFY(opening.isEmpty());
    }
    QTest::keyClick(preview, Qt::Key_Escape);
    const auto closing = preview->findChildren<QPropertyAnimation*>();
    if (entireImageVisible) {
        QVERIFY(!closing.isEmpty());
        QCOMPARE(closing.last()->endValue().toRect(), expected);
    } else {
        QVERIFY(closing.isEmpty());
    }
    QTRY_VERIFY(preview.isNull());
    QCOMPARE(image->geometry(), sourceFrame);
}

void MainWindowLayoutTest::imageBubbleUsesNativePixmapPreview() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("chat-photo.png"));
    QImage original(3024, 1898, QImage::Format_RGBA8888);
    original.fill(Qt::red);
    QVERIFY(original.save(path, "PNG"));

    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveImage(QStringLiteral("phone-user"), path, 3024, 1898, QFileInfo(path).size());
    MainWindow window(app);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* label = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(label != nullptr);
    QTRY_VERIFY(!label->pixmap().isNull());
    QCOMPARE(label->pixmap().toImage().pixelColor(0, 0), QColor(Qt::red));
    QVERIFY(label->findChild<QWidget*>(QStringLiteral("maiGraphicsImageOverlay")) == nullptr);

    ImagePreviewDialog preview(QPixmap::fromImage(original), &window);
    preview.show();
    QVERIFY(QTest::qWaitForWindowExposed(&preview));
    auto* canvas = preview.findChild<QLabel*>(QStringLiteral("imagePreviewCanvas"));
    QVERIFY(canvas);
    const QSizeF fitted = QSizeF(original.size()).scaled(canvas->size(), Qt::KeepAspectRatio);
    // Only integer size rounding can separate the initial viewport from the
    // fitted image reaches the borderless window bounds.
    QVERIFY(canvas->width() - fitted.width() <= 1);
    QVERIFY(canvas->height() - fitted.height() <= 1);
}

// 放大与缩回全程只由同一可见窗口承载像素，不在末尾移交给另一个原生窗口。
void MainWindowLayoutTest::imagePreviewKeepsTheSameVisibleWindowDuringAnimation() {
    QTemporaryDir directory;
    const QString path = directory.filePath(QStringLiteral("owned-transition.png"));
    QImage image(960, 540, QImage::Format_RGB32);
    image.fill(Qt::red);
    {
        QPainter painter(&image);
        painter.fillRect(QRect(0, 0, 960, 16), QColor(20, 220, 80));
        painter.fillRect(QRect(0, 524, 960, 16), QColor(20, 80, 230));
        for (int y = 40; y < 200; y += 4)
            for (int x = 700; x < 900; x += 4) painter.fillRect(QRect(x, y, 4, 4), (x + y) % 8 ? Qt::white : Qt::black);
    }
    QVERIFY(image.save(path));
    RemoteIMApplication app(QStringLiteral("owned-same-preview"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("owned-peer"), QStringLiteral("Owned"));
    app.chatState().receiveImage(QStringLiteral("owned-peer"), path, image.width(), image.height(), 100);
    app.selectPeer(QStringLiteral("owned-peer"));
    MainWindow window(app);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* source = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(source);
    QTRY_VERIFY(!source->pixmap().isNull());
    QTRY_VERIFY(source->width() >= source->pixmap().width() / source->pixmap().devicePixelRatioF() &&
                source->height() >= source->pixmap().height() / source->pixmap().devicePixelRatioF());
    QTRY_VERIFY(source->isVisible());
    QTRY_VERIFY2_WITH_TIMEOUT(!source->visibleRegion().isEmpty(),
        "The source thumbnail must be actually exposed before a user can click it", 5000);
    const auto cleanup = qScopeGuard([&] {
        for (auto* dialog : window.findChildren<ImagePreviewDialog*>()) {
            dialog->setCloseHandler({});
            dialog->close();
        }
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    });
    QTest::mouseClick(source, Qt::LeftButton);
    QPointer<ImagePreviewDialog> preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview);
    QVERIFY2(preview->isVisible(), "The image must already belong to its final native window while expanding");
    const auto identity = preview->winId();
    const QRect initialGeometry = preview->geometry();
    const QString evidence = qEnvironmentVariable("MAICHAT_OWN_MEDIA_EVIDENCE_DIR");
    if (!evidence.isEmpty()) QVERIFY(QDir().mkpath(evidence));
    for (int frame = 0; frame < 18; ++frame) {
        QVERIFY(preview && preview->isVisible());
        QCOMPARE(preview->winId(), identity);
        const QImage pixels = preview->grab().toImage();
        const QColor center = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2);
        QVERIFY(center.red() > 220 && center.green() < 35 && center.blue() < 35);
        if (!evidence.isEmpty() && (frame == 0 || frame == 5 || frame == 17))
            QVERIFY(pixels.save(QDir(evidence).filePath(QStringLiteral("same-preview-%1.png").arg(frame))));
        QTest::qWait(20);
    }
    qInfo() << "[same-preview-native-window]" << identity << "initial" << initialGeometry << "settled"
            << preview->geometry();
    QVERIFY(initialGeometry != preview->geometry());
    QTest::mouseClick(preview, Qt::LeftButton);
    QVERIFY(preview && preview->isVisible());
    int closingFrames = 0;
    bool closingMoved = false;
    const QRect closingStart = preview->geometry();
    QElapsedTimer timeout;
    timeout.start();
    while (preview && timeout.elapsed() < 1500) {
        if (preview->isVisible()) {
            ++closingFrames;
            closingMoved = closingMoved || preview->geometry() != closingStart;
            QCOMPARE(preview->winId(), identity);
            const QImage pixels = preview->grab().toImage();
            const QColor center = pixels.pixelColor(pixels.width() / 2, pixels.height() / 2);
            QVERIFY(center.red() > 220 && center.green() < 35 && center.blue() < 35);
        }
        QTest::qWait(20);
    }
    QVERIFY(preview.isNull());
    QVERIFY(closingFrames >= 2 && closingMoved);
    QVERIFY(source->isVisible() && source->graphicsEffect() == nullptr);
}

void MainWindowLayoutTest::maximizedImageBubbleOpensOnlyOnePreview() {
    QTemporaryDir dir;
    const QString imagePath = dir.filePath(QStringLiteral("shot.png"));
    const QSize originalSize(320, 180);
    QImage image(originalSize, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(imagePath));

    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveImage(QStringLiteral("phone-user"), imagePath, originalSize.width(), originalSize.height(),
                                 100);

    app.selectPeer(QStringLiteral("phone-user"));
    MainWindow window(app);
    window.showMaximized();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* imageLabel = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(imageLabel != nullptr);
    QTRY_VERIFY(!imageLabel->pixmap().isNull());
    QTRY_VERIFY(imageLabel->isVisible());
    // 新窗口从第一帧即显示；不能像旧快照路径那样依靠 220ms 等待偷偷稳定源缩略图。
    QCoreApplication::processEvents();

    // 连续到达的点击事件也只能复用当前预览，不能叠出多个预览窗口。
    QCOMPARE(window.findChildren<ImagePreviewDialog*>().size(), 0);
    QTest::mouseClick(imageLabel, Qt::LeftButton);
    QCOMPARE(window.findChildren<ImagePreviewDialog*>().size(), 1);
    QTest::mouseClick(imageLabel, Qt::LeftButton);
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("imagePreviewTransitionSnapshot")) == nullptr);
    QVERIFY(window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"))->isVisible());
    const QByteArray capture = qgetenv("MAICHAT_TEST_CAPTURE_PATH");
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        QVERIFY(window.screen()
                    ->grabWindow(0, window.x(), window.y(), window.width(), window.height())
                    .save(QString::fromUtf8(capture)));
    }
    QTRY_COMPARE(window.findChildren<ImagePreviewDialog*>().size(), 1);
    auto* preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview != nullptr);
    QTRY_VERIFY(preview->isVisible());
    QVERIFY(!(preview->windowState() & Qt::WindowFullScreen));
    QVERIFY(preview->windowFlags().testFlag(Qt::FramelessWindowHint));
    QTRY_COMPARE(preview->size(), originalSize);
    QTest::qWait(20);

    const QSize resizedPreview(420, 260);
    preview->resize(resizedPreview);
    QTRY_COMPARE(preview->size(), resizedPreview);

    QTest::mouseClick(preview, Qt::LeftButton);
    // 来源已被布局/滚动裁切时允许直接关闭；不能为了旧快照断言强行补画不可见来源。
    QVERIFY(window.findChild<QLabel*>(QStringLiteral("imagePreviewTransitionSnapshot")) == nullptr);
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        QVERIFY(window.screen()
                    ->grabWindow(0, window.x(), window.y(), window.width(), window.height())
                    .save(QString::fromUtf8(capture) + QStringLiteral(".close.png")));
    }
    QTRY_VERIFY(window.findChildren<ImagePreviewDialog*>().isEmpty());
    QTRY_VERIFY(imageLabel->graphicsEffect() == nullptr);
    QVERIFY(imageLabel->isVisible());
    QTest::mouseClick(imageLabel, Qt::LeftButton);
    auto* reopened = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(reopened);
    QTRY_VERIFY(reopened->isVisible());
    reopened->close();
    QTRY_VERIFY(window.findChildren<ImagePreviewDialog*>().isEmpty());
    QTRY_VERIFY(imageLabel->graphicsEffect() == nullptr);
}

void MainWindowLayoutTest::imagePreviewNativeHandoffRecording() {
    const QString prefix = qEnvironmentVariable("MAICHAT_PREVIEW_RECORD_PREFIX");
    if (prefix.isEmpty()) QSKIP("Owned visual recording fixture requires an explicit private evidence path");
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("owned-preview.png"));
    QImage pixels(2000, 1200, QImage::Format_RGB32);
    pixels.fill(QColor(220, 40, 60));
    {
        QPainter painter(&pixels);
        painter.fillRect(QRect(0, 0, 2000, 40), QColor(30, 220, 90));
        painter.fillRect(QRect(0, 1160, 2000, 40), QColor(30, 90, 220));
        painter.fillRect(QRect(980, 0, 40, 1200), QColor(250, 210, 30));
        // Fine detail distinguishes a low-resolution thumbnail stretched to full size
        // from the original bitmap that the native preview eventually presents.
        for (int y = 300; y < 900; y += 2)
            for (int x = 1400; x < 1900; x += 2)
                painter.fillRect(QRect(x, y, 2, 2), ((x + y) / 2) % 2 ? Qt::black : Qt::white);
    }
    QVERIFY(pixels.save(path));
    auto database = std::make_unique<LocalMessageDatabase>(directory.filePath(QStringLiteral("owned-im.db")));
    RemoteIMApplication app(QStringLiteral("owned-preview-user"), std::make_unique<FakeRemoteIMClient>(),
                            std::move(database));
    app.addContact(QStringLiteral("owned-preview-peer"), QStringLiteral("Owned preview peer"));
    app.chatState().receiveImage(QStringLiteral("owned-preview-peer"), path, pixels.width(), pixels.height(),
                                 QFileInfo(path).size());
    MainWindow window(app);
    window.setWindowTitle(QStringLiteral("MaiChat owned preview recording"));
    window.setScreen(QGuiApplication::primaryScreen());
    window.setWindowFlag(Qt::WindowStaysOnTopHint);
    window.showMaximized();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    if (window.screen()->geometry().topLeft() != QPoint())
        QSKIP("This physical-pixel fixture requires the primary screen at the native origin");
    window.raise();
    window.activateWindow();
    auto* label = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    QVERIFY(label);
    QTRY_VERIFY(!label->pixmap().isNull());
    QTest::qWait(400);

    QJsonObject evidence;
    QJsonArray gestures;
    const auto rectangle = [](const QRect& rect) {
        return QJsonArray{rect.x(), rect.y(), rect.width(), rect.height()};
    };
    const qreal dpr = window.devicePixelRatioF();
    const QRect capture = window.frameGeometry().intersected(window.screen()->availableGeometry());
    evidence.insert(QStringLiteral("capturePhysical"),
                    QJsonArray{qRound(capture.x() * dpr), qRound(capture.y() * dpr), qRound(capture.width() * dpr),
                               qRound(capture.height() * dpr)});
    evidence.insert(QStringLiteral("dpr"), dpr);
    evidence.insert(QStringLiteral("sourceLogical"), rectangle(QRect(label->mapToGlobal(QPoint()), label->size())));
    evidence.insert(QStringLiteral("sourceFile"), path);
    evidence.insert(QStringLiteral("ready"), true);
    const auto save = [&] {
        evidence.insert(QStringLiteral("gestures"), gestures);
        QSaveFile file(prefix + QStringLiteral(".json"));
        if (!file.open(QIODevice::WriteOnly)) return false;
        file.write(QJsonDocument(evidence).toJson());
        return file.commit();
    };
    QVERIFY(save());
    // An external desktop compositor recorder starts after the owned window is exposed.
    // Do not QWidget::grab() while animating: it repaints synchronously and misses native handoff.
    QTest::qWait(2500);
#ifdef Q_OS_WIN
    const QPoint probeLogical = label->mapToGlobal(QPoint(label->width() / 4, label->height() / 2));
    const POINT probe{qRound(probeLogical.x() * dpr), qRound(probeLogical.y() * dpr)};
    const DWORD processId = GetCurrentProcessId();
    struct PixelSample {
        qint64 ms;
        int phase;
        COLORREF color;
    };
    std::vector<PixelSample> samples;
    std::atomic<bool> sampling{true};
    std::atomic<int> phase{0};
    std::atomic<int> occluded{0};
    const HDC initialDc = GetDC(nullptr);
    const COLORREF expected = GetPixel(initialDc, probe.x, probe.y);
    ReleaseDC(nullptr, initialDc);
    QElapsedTimer sampleClock;
    sampleClock.start();
    std::thread sampler([&] {
        const HDC dc = GetDC(nullptr);
        while (sampling.load()) {
            const int currentPhase = phase.load();
            if (currentPhase) {
                DWORD owner = 0;
                GetWindowThreadProcessId(WindowFromPoint(probe), &owner);
                if (owner == processId)
                    samples.push_back({sampleClock.elapsed(), currentPhase, GetPixel(dc, probe.x, probe.y)});
                else
                    ++occluded;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        ReleaseDC(nullptr, dc);
    });
    auto stopSampler = qScopeGuard([&] {
        sampling = false;
        if (sampler.joinable()) sampler.join();
    });
#endif
    for (int cycle = 0; cycle < 3; ++cycle) {
        gestures.append(QJsonObject{{QStringLiteral("cycle"), cycle},
                                    {QStringLiteral("kind"), QStringLiteral("open")},
                                    {QStringLiteral("unixMs"), QDateTime::currentMSecsSinceEpoch()}});
        QVERIFY(save());
#ifdef Q_OS_WIN
        phase = 1;
#endif
        QTest::mouseClick(label, Qt::LeftButton);
        QTest::qWait(700);
#ifdef Q_OS_WIN
        phase = 0;
#endif
        auto* preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
        QVERIFY(preview && preview->isVisible());
        evidence.insert(QStringLiteral("previewLogical"), rectangle(preview->geometry()));
        QVERIFY(save());
        QTest::qWait(500);
        gestures.append(QJsonObject{{QStringLiteral("cycle"), cycle},
                                    {QStringLiteral("kind"), QStringLiteral("close")},
                                    {QStringLiteral("unixMs"), QDateTime::currentMSecsSinceEpoch()}});
        QVERIFY(save());
#ifdef Q_OS_WIN
        phase = 2;
#endif
        QTest::mouseClick(preview, Qt::LeftButton);
        QTRY_VERIFY(window.findChildren<ImagePreviewDialog*>().isEmpty());
        QTest::qWait(500);
#ifdef Q_OS_WIN
        phase = 0;
#endif
    }
#ifdef Q_OS_WIN
    sampling = false;
    sampler.join();
    QJsonArray badPixels;
    for (const auto& sample : samples) {
        if (sample.color == CLR_INVALID || qAbs(int(GetRValue(sample.color)) - int(GetRValue(expected))) > 8 ||
            qAbs(int(GetGValue(sample.color)) - int(GetGValue(expected))) > 8 ||
            qAbs(int(GetBValue(sample.color)) - int(GetBValue(expected))) > 8)
            badPixels.append(QJsonObject{{QStringLiteral("ms"), sample.ms},
                                         {QStringLiteral("phase"), sample.phase},
                                         {QStringLiteral("rgb"), qint64(sample.color)}});
    }
    evidence.insert(QStringLiteral("probePhysical"), QJsonArray{int(probe.x), int(probe.y)});
    evidence.insert(QStringLiteral("expectedRgb"), qint64(expected));
    evidence.insert(QStringLiteral("pixelSampleCount"), int(samples.size()));
    evidence.insert(QStringLiteral("occludedSamples"), occluded.load());
    evidence.insert(QStringLiteral("badPixels"), badPixels);
#endif
    evidence.insert(QStringLiteral("done"), true);
    QVERIFY(save());
    // Keep the owned window covering the capture rectangle until the recorder has stopped.
    QTest::qWait(2000);
#ifdef Q_OS_WIN
    QVERIFY2(occluded == 0, "Owned image probe became occluded; do not classify that as a product failure");
    QVERIFY2(badPixels.isEmpty(),
             qPrintable(QString::fromUtf8(QJsonDocument(badPixels).toJson(QJsonDocument::Compact))));
#endif
}

void MainWindowLayoutTest::imagePreviewKeepsConversationBackgroundStable_data() {
    QTest::addColumn<bool>("maximized");
    QTest::newRow("normal") << false;
    QTest::newRow("maximized") << true;
}

void MainWindowLayoutTest::imagePreviewKeepsConversationBackgroundStable() {
    QFETCH(bool, maximized);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("chat-photo.png"));
    const QSize originalSize(320, 180);
    QImage image(originalSize, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(path));

    RemoteIMApplication app(QStringLiteral("desktop-user"), std::make_unique<FakeRemoteIMClient>());
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));
    app.chatState().receiveImage(QStringLiteral("phone-user"), path, originalSize.width(), originalSize.height(), 100);
    MainWindow window(app);
    window.resize(1280, 800);
    if (maximized)
        window.showMaximized();
    else
        window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.activateWindow();
    auto* label = window.findChild<QLabel*>(QStringLiteral("messageImageLabel"));
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    QVERIFY(label && scroll);
    QTRY_VERIFY(!label->pixmap().isNull());
    QTest::qWait(100);

    // Observe rendered conversation pixels, away from both image endpoints and
    // native title/navigation chrome. Ordinary window activation may change the
    // chrome, but opening an image must not darken and brighten the conversation.
    const QRect viewport(scroll->viewport()->mapTo(&window, QPoint()), scroll->viewport()->size());
    const QRect source(label->mapTo(&window, QPoint()), label->size());
    const QRect target(window.rect().center() - QPoint(originalSize.width() / 2, originalSize.height() / 2),
                       originalSize);
    const QRect imageMotionBounds = source.united(target).adjusted(-48, -48, 48, 48);
    const QPixmap baseline = window.grab();
    const QImage baselinePixels = baseline.toImage();
    const qreal dpr = baseline.devicePixelRatioF();
    QVector<QPoint> samples;
    QVector<QColor> colors;
    for (int yPercent : {20, 50, 80}) {
        for (int xPercent : {20, 50, 80}) {
            const QPoint point(viewport.left() + viewport.width() * xPercent / 100,
                               viewport.top() + viewport.height() * yPercent / 100);
            const QRect patch(point - QPoint(6, 6), QSize(12, 12));
            if (!viewport.contains(patch) || imageMotionBounds.intersects(patch)) continue;
            const QColor center = baselinePixels.pixelColor(qRound(point.x() * dpr), qRound(point.y() * dpr));
            if (center.red() < 180 || center.green() < 180 || center.blue() < 180) continue;
            bool uniform = true;
            for (int dy : {-5, 0, 5}) {
                for (int dx : {-5, 0, 5}) {
                    const QColor pixel =
                        baselinePixels.pixelColor(qRound((point.x() + dx) * dpr), qRound((point.y() + dy) * dpr));
                    if (qAbs(pixel.red() - center.red()) > 2 || qAbs(pixel.green() - center.green()) > 2 ||
                        qAbs(pixel.blue() - center.blue()) > 2)
                        uniform = false;
                }
            }
            if (uniform) {
                samples.append(point);
                colors.append(center);
            }
        }
    }
    QVERIFY2(samples.size() >= 2, "Need two unobscured, plain conversation background patches");

    const QString capturePrefix = QString::fromUtf8(qgetenv("MAICHAT_TEST_CAPTURE_PATH"));
    QStringList failures;
    QVector<QPair<QString, QPixmap>> captures;
    const auto captureScreen = [&](const QString& phase) {
        if (capturePrefix.isEmpty()) return;
        const QPoint origin = window.mapToGlobal(QPoint());
        const QString file = capturePrefix + QLatin1Char('.') + QString::fromLatin1(QTest::currentDataTag()) +
                             QLatin1Char('.') + phase + QStringLiteral(".png");
        captures.append(
            qMakePair(file, window.screen()->grabWindow(0, origin.x(), origin.y(), window.width(), window.height())));
    };
    captureScreen(QStringLiteral("before"));
    const auto sampleFrame = [&](const QString& phase) {
        // QWidget::grab composites actual child painting, including translucent
        // overlays, without depending on another application's screen position.
        const QPixmap frame = window.grab();
        const QImage pixels = frame.toImage();
        const qreal frameDpr = frame.devicePixelRatioF();
        for (int i = 0; i < samples.size(); ++i) {
            const QPoint point = samples.at(i);
            const QColor actual = pixels.pixelColor(qRound(point.x() * frameDpr), qRound(point.y() * frameDpr));
            const QColor expected = colors.at(i);
            if (qAbs(actual.red() - expected.red()) > 3 || qAbs(actual.green() - expected.green()) > 3 ||
                qAbs(actual.blue() - expected.blue()) > 3) {
                failures.append(QStringLiteral("%1 at (%2,%3): background %4 became %5")
                                    .arg(phase)
                                    .arg(point.x())
                                    .arg(point.y())
                                    .arg(expected.name(), actual.name()));
            }
        }
        captureScreen(phase);
    };
    const auto sampleTransition = [&](const QString& phase, QElapsedTimer& clock) {
        for (int time : {0, 50, 100, 150, 250, 400}) {
            const int wait = time - static_cast<int>(clock.elapsed());
            if (wait > 0) QTest::qWait(wait);
            sampleFrame(QStringLiteral("%1-%2ms-actual-%3ms").arg(phase).arg(time).arg(clock.elapsed()));
        }
    };

    QElapsedTimer opening;
    opening.start();
    QTest::mouseClick(label, Qt::LeftButton);
    sampleTransition(QStringLiteral("opening"), opening);
    auto* preview = window.findChild<ImagePreviewDialog*>(QStringLiteral("imagePreviewDialog"));
    QVERIFY(preview);
    QTRY_VERIFY(preview->isVisible());
    if (!preview->windowFlags().testFlag(Qt::FramelessWindowHint))
        failures.append(QStringLiteral("Image preview exposes native window title and buttons"));
    sampleFrame(QStringLiteral("preview-visible"));

    QElapsedTimer closing;
    closing.start();
    QTest::mouseClick(preview, Qt::LeftButton);
    sampleTransition(QStringLiteral("closing"), closing);
    QTRY_VERIFY(window.findChildren<ImagePreviewDialog*>().isEmpty());
    sampleFrame(QStringLiteral("closed"));
    // PNG compression is deferred until after the gestures so saving evidence
    // cannot consume an animation's sampling interval.
    for (const auto& capture : captures) {
        if (!capture.second.save(capture.first))
            failures.append(QStringLiteral("Could not save screen capture: ") + capture.first);
    }
    // Collect both directions before asserting so a failing entrance still
    // yields closing frames and useful evidence for the same reproduction.
    QVERIFY2(failures.isEmpty(), qPrintable(failures.join(QLatin1Char('\n'))));
}

void MainWindowLayoutTest::copyAttachmentToPathCopiesOverwritesAndReportsErrors() {
    QTemporaryDir dir;
    const QString sourcePath = dir.filePath(QStringLiteral("weekly.md"));
    {
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly));
        source.write("# 周报内容");
    }
    RemoteIMFileAttachment attachment{sourcePath, QStringLiteral("weekly.md"), QStringLiteral("text/markdown"), 0};

    // 正常保存：内容一致。
    const QString targetPath = dir.filePath(QStringLiteral("saved/weekly.md"));
    QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("saved")));
    QString error;
    QVERIFY(MainWindow::copyAttachmentToPath(attachment, targetPath, &error));
    QFile saved(targetPath);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("# 周报内容"));
    saved.close();

    // 目标已存在：覆盖（「另存为」对话框已确认过覆盖语义）。
    {
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::WriteOnly | QIODevice::Truncate));
        source.write("# 更新后的周报");
    }
    QVERIFY(MainWindow::copyAttachmentToPath(attachment, targetPath, &error));
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("# 更新后的周报"));
    saved.close();

    // 源缓存缺失（未下载完成/被清理）：失败并给出原因。
    RemoteIMFileAttachment missing{dir.filePath(QStringLiteral("gone.md")), QStringLiteral("gone.md"), QString(), 0};
    QVERIFY(!MainWindow::copyAttachmentToPath(missing, dir.filePath(QStringLiteral("out.md")), &error));
    QVERIFY(!error.isEmpty());

    // 空目标路径：失败。
    QVERIFY(!MainWindow::copyAttachmentToPath(attachment, QStringLiteral("  "), &error));
    QVERIFY(!error.isEmpty());
}

void MainWindowLayoutTest::ctrlShortcutsZoomWholeUi() {
    UiZoom::setFactor(1.0);
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("phone-user"), QStringLiteral("iPhone"));

    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // Cocoa 的窗口快捷键要求活动窗口；先确认真实焦点，再发送键盘事件。
    window.raise();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));

    // Zoom after constructing both conversation headers. Switching from
    // the local page to an already-created remote view must keep the seam.
    auto* creator = window.findChild<QPushButton*>("agentNavButton");
    QVERIFY(creator);
    creator->click();
    auto* rows = window.findChild<QListWidget*>("agentSessionEntries");
    auto* local = window.findChild<QWidget*>("conversationSourceHeader");
    auto* remote = window.findChild<QWidget*>("remoteAgentHeader");
    auto* rule = window.findChild<QWidget*>("remoteAgentHeaderDivider");
    QVERIFY(rows && local && remote && rule);
    const auto verifyHeader = [&] {
        QTRY_COMPARE(rows->geometry().top(), UiZoom::s(54));
        QCOMPARE(local->height(), UiZoom::s(54));
        QCOMPARE(remote->height() + rule->height(), local->height());
    };
    verifyHeader();

    // Ctrl+= 放大一档并弹出百分比浮层。
    QTest::keyClick(&window, Qt::Key_Equal, Qt::ControlModifier);
    QCOMPARE(qRound(UiZoom::factor() * 100), 110);
    verifyHeader();
    auto* toast = window.findChild<QLabel*>(QStringLiteral("toast"));
    QVERIFY(toast != nullptr);
    QVERIFY(toast->isVisible());
    QCOMPARE(toast->text(), QStringLiteral("110%"));
    // 代码级最小宽高随倍率重放（520 × 1.1 = 572）。
    auto* chatContentPane = window.findChild<QWidget*>(QStringLiteral("chatContentPane"));
    QVERIFY(chatContentPane != nullptr);
    QCOMPARE(chatContentPane->minimumWidth(), 572);
    // 导航栏缩放后仍须是定宽窄条。这里重放的曾经是「带文字时代」的 160~260，
    // 会把构造时的定宽顶掉——缩放一次导航栏就胖回去，还在旁边留出一条空白列。
    auto* navRail = window.findChild<QWidget*>(QStringLiteral("navRail"));
    QVERIFY(navRail != nullptr);
    QCOMPARE(navRail->minimumWidth(), navRail->maximumWidth());
    QCOMPARE(navRail->maximumWidth(), 70);  // 64 × 1.1

    // Ctrl+- 缩回，Ctrl+0 复位；最小宽高须一并还原，否则布局缩不回去。
    QTest::keyClick(&window, Qt::Key_Minus, Qt::ControlModifier);
    QCOMPARE(qRound(UiZoom::factor() * 100), 100);
    QCOMPARE(chatContentPane->minimumWidth(), 520);
    QTest::keyClick(&window, Qt::Key_Equal, Qt::ControlModifier);
    QTest::keyClick(&window, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(qRound(UiZoom::factor() * 100), 100);
    QCOMPARE(chatContentPane->minimumWidth(), 520);
    verifyHeader();
    QCOMPARE(window.minimumWidth(), 980);

    UiZoom::setFactor(1.0);
}

namespace {

QStringList visibleLabels(QListWidget* list) {
    QStringList labels;
    for (int i = 0; i < list->count(); ++i) {
        const auto* item = list->item(i);
        if (!item->isHidden()) labels.append(item->data(Qt::UserRole + 1).toString());
    }
    return labels;
}

QListWidget* openContactsPage(MainWindow& window) {
    auto* navButton = window.findChild<QPushButton*>(QStringLiteral("contactsNavButton"));
    if (navButton) navButton->click();
    return window.findChild<QListWidget*>(QStringLiteral("contactsList"));
}

}  // namespace

void MainWindowLayoutTest::contactDirectoryShowsUngroupedContacts() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));

    MainWindow window(app);
    QListWidget* list = openContactsPage(window);
    QVERIFY(list != nullptr);

    // 一个分组都没建过的人不该被迫看见分组结构：连「未分组」表头也不该出现。
    QCOMPARE(visibleLabels(list), QStringList({"Alice", "Bob"}));

}

void MainWindowLayoutTest::contactDirectoryIgnoresSavedGroups() {
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app(QStringLiteral("desktop-user"), std::move(client));
    app.addContact(QStringLiteral("alice"), QStringLiteral("Alice"));
    app.addContact(QStringLiteral("bob"), QStringLiteral("Bob"));
    QVERIFY(app.createContactGroup(QStringLiteral("同事")));
    QVERIFY(app.createContactGroup(QStringLiteral("家人")));
    app.setContactGroup(QStringLiteral("alice"), QStringLiteral("同事"));

    MainWindow window(app);
    QListWidget* list = openContactsPage(window);
    QVERIFY(list != nullptr);

    // No historical name, count or collapse affordance can replace a contact.
    QCOMPARE(list->count(), 2);
    QCOMPARE(visibleLabels(list), QStringList({"Alice", "Bob"}));
    app.setContactGroup(QStringLiteral("alice"), QStringLiteral("家人"));
    app.setContactGroup(QStringLiteral("bob"), QStringLiteral("同事"));
    QCOMPARE(visibleLabels(list), QStringList({"Alice", "Bob"}));
    for (int i = 0; i < list->count(); ++i) {
        QVERIFY(!list->item(i)->data(Qt::UserRole + 9).isValid());
        emit list->itemClicked(list->item(i));
        auto* name = window.findChild<QLabel*>("contactProfileName");
        QVERIFY(name);
        QCOMPARE(name->text(), i ? QString("Bob") : QString("Alice"));
    }
    QCOMPARE(app.chatState().contactGroups().size(), 2);
    const auto shot = qEnvironmentVariable("MAICHAT_FLAT_CONTACT_CAPTURE");
    if (!shot.isEmpty()) {
        window.resize(960,650);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.grab().save(shot));
    }
}

void MainWindowLayoutTest::contactDirectoryIgnoresEmptyGroups() {
    RemoteIMApplication app("desktop-user", std::make_unique<FakeRemoteIMClient>());
    QVERIFY(app.createContactGroup(QStringLiteral("空组")));
    MainWindow window(app);
    QListWidget* list = openContactsPage(window);
    QVERIFY(list);
    QCOMPARE(list->count(), 0);
}

void MainWindowLayoutTest::videoCoverRetainsPhysicalPixels() {
    QTemporaryDir dir;
    QImage image(960, 540, QImage::Format_RGB32);
    image.fill(Qt::red);
    const auto path = dir.filePath("cover.png");
    QVERIFY(image.save(path));
    RemoteIMApplication app("preview-user", std::make_unique<FakeRemoteIMClient>());
    app.addContact("phone-user", "Phone");
    app.selectPeer("phone-user");
    RemoteIMMessage message;
    message.fromUserId = "phone-user";
    message.toUserId = "preview-user";
    message.hasVideo = true;
    message.video.coverPath = path;
    app.chatState().appendMessageForRestore(message);
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* button = window.findChild<QPushButton*>("messageVideoButton");
    QVERIFY(button);
    const auto physical = (QSizeF(button->iconSize()) * button->devicePixelRatioF()).toSize();
    // 等待真正解码的红色封面，不能把高 DPI 占位图当作成功结果。
    QTRY_VERIFY(button->icon().pixmap(physical).toImage().pixelColor(5, 5).red() > 200);
    const auto rendered = button->icon().pixmap(physical);
    QVERIFY(rendered.width() >= physical.width());
    QVERIFY(rendered.height() >= physical.height());
}

void MainWindowLayoutTest::messageTextUsesNativeResolutionAndRegularBodyFont() {
    RemoteIMApplication app("preview-user", std::make_unique<FakeRemoteIMClient>());
    app.addContact("phone-user", "Phone");
    app.selectPeer("phone-user");
    app.chatState().receiveText("phone-user", QStringLiteral("清晰度验证 Native text 123\n\n**强调文字**"));
    MainWindow window(app);
    window.resize(1200, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* browser = window.findChild<MarkdownLabel*>("messageMarkdownView");
    QVERIFY(browser);
    const auto capture = browser->grab();
    const qreal dpr = browser->devicePixelRatioF();
    QCOMPARE(capture.devicePixelRatioF(), dpr);
    QCOMPARE(capture.size(), (QSizeF(browser->size()) * dpr).toSize());
    // 正文字号来自两端共用的那份主题。原来这里还顺带断言了字重是 Normal，
    // 挡的是 QTextDocument 把 CSS 的 700 读成 Black 那个坑；自绘之后没有 CSS，
    // 字重是主题里的常量，由 markdown_layout_test 直接盯着。
    QCOMPARE(browser->theme().bodyPixelSize, UiZoom::textPixels(UiZoom::TextRole::Body));
    for (auto* widget = static_cast<QWidget*>(browser); widget; widget = widget->parentWidget())
        QVERIFY2(!widget->graphicsEffect(), "Message text must not pass through a graphics-effect bitmap cache");
    qInfo() << "message-render-verification" << "dpr" << dpr << "logical" << browser->size() << "physical"
            << capture.size() << "body px" << browser->theme().bodyPixelSize;
}

void MainWindowLayoutTest::outgoingTextBubbleDoesNotReserveUnusedLineWidth_data() {
    QTest::addColumn<QString>("text");
    QTest::newRow("short") << QStringLiteral("Hello");
    QTest::newRow("more-than-fifty-characters") << QStringLiteral(
        "Please compare the tool execution limits and intermediate messages with the reference implementation.");
}

// Measure the actual painted body and inline timestamp, rather than assuming
// that a default QWidget size hint is the width of the visible message.
void MainWindowLayoutTest::outgoingTextBubbleDoesNotReserveUnusedLineWidth() {
    QFETCH(QString, text);
    ScopedMessageHeaderFont font;
    RemoteIMApplication app("compact-message-user", std::make_unique<FakeRemoteIMClient>());
    app.addContact("phone-user", "Phone");
    app.selectPeer("phone-user");
    MainWindow window(app);
    window.resize(1280, 820);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* editor = window.findChild<QTextEdit*>(QStringLiteral("messageEditor"));
    auto* send = window.findChild<QPushButton*>(QStringLiteral("sendButton"));
    QVERIFY(editor && send);
    editor->setPlainText(text);
    QTest::mouseClick(send, Qt::LeftButton);
    // Fake transport acceptance and delivery each refresh the row. Let both
    // finish before keeping widget pointers for the paint measurement.
    QTest::qWait(100);
    auto* bubble = window.findChild<QWidget*>(QStringLiteral("messageBubbleOutgoing"));
    QVERIFY(bubble);
    auto* body = bubble->findChild<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
    QVERIFY(body);
    QTRY_VERIFY(body->isVisible() && body->height() > 0);
    const QImage image = body->grab().toImage().convertToFormat(QImage::Format_RGB32);
    int lastInk = -1;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (pixel.red() < 180 && pixel.green() < 200) lastInk = qMax(lastInk, x);
        }
    QVERIFY(lastInk >= 0);
    const qreal emptyRight = body->width() - (lastInk + 1) / image.devicePixelRatioF();
    QVERIFY2(emptyRight <= UiZoom::s(20), qPrintable(QStringLiteral("Unused blue width: %1").arg(emptyRight)));
    const QByteArray capture = qgetenv("MAICHAT_CAPTURE_COMPACT_IM");
    if (!capture.isEmpty())
        QVERIFY(window.grab().save(QString::fromUtf8(capture) + QLatin1Char('-') +
                                   QString::fromLatin1(QTest::currentDataTag()) + QStringLiteral(".png")));
}

void MainWindowLayoutTest::renamedHeaderButtonsKeepTheirCompactAppearance() {
    RemoteIMApplication app("preview-user", std::make_unique<FakeRemoteIMClient>());
    app.addContact("phone-user", "Phone");
    app.selectPeer("phone-user");
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("moreButton")) == nullptr);
    for (const auto* name : {"remoteDesktopButton"}) {
        auto* button = window.findChild<QPushButton*>(QString::fromLatin1(name));
        QVERIFY(button);
        QCOMPARE(button->size(), QSize(UiZoom::s(28), UiZoom::s(28)));
        // 圆角处应露出白色标题栏，而不是原生灰色按钮底框。
        const auto image = button->grab().toImage();
        const auto corner = image.pixelColor(0, 0);
        QCOMPARE(corner.alpha(), 0);
    }
}


// 走实际App/ChatState/主窗口，不直接调用卡片setCard绕过消息归并和会话切换。
void MainWindowLayoutTest::remoteImToolCardUpdatesInPlaceAndRetainsDisclosure() {
    ScopedNotificationSettings settings;
    QTemporaryDir directory;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("tool-ui.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("工具展示测试"));
    app.addContact("other", QStringLiteral("另一会话"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // 录屏只覆盖本测试窗口，显式放进主屏，避免系统自动位置落到屏幕边界外。
    if (auto* screen = QGuiApplication::primaryScreen())
        window.move(screen->availableGeometry().topLeft() + QPoint(40, 40));
    QCoreApplication::processEvents();
    const bool recordVideo = qEnvironmentVariableIsSet("MAICHAT_TOOL_CARD_VIDEO_QA");
    if (recordVideo) QTest::qWait(4000);
    const QString screenshots = qEnvironmentVariable("MAICHAT_TOOL_CARD_CAPTURE_DIR");
    const auto capture = [&](const QString& name) {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
        QCoreApplication::processEvents();
        QTest::qWait(recordVideo ? 700 : 100);
        if (screenshots.isEmpty()) return true;
        QDir().mkpath(screenshots);
        return window.grab().save(QDir(screenshots).filePath(name + ".png"));
    };
    auto start = remoteToolEvent("tool_started", 0);
    auto item = start["item"].toObject();
    item["command"] = QStringLiteral("python3 -c \"print('工具😀 output')\"");
    start["item"] = item;
    emit fake->liveMessagesReceived(remoteToolFrames(start, "ui-start"));
    QTRY_COMPARE(window.findChildren<RemoteIMToolCardWidget*>().size(), 1);
    QPointer<RemoteIMToolCardWidget> card = window.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card); QVERIFY(!card->isExpanded());
    QCOMPARE(app.chatState().messageCountWith("peer"), 1);
    QVERIFY(capture("tool-running-collapsed"));
    auto summaries = window.findChildren<QPushButton*>(QStringLiteral("remoteImToolGroupSummary"));
    QCOMPARE(summaries.size(), 1);
    QVERIFY(!card->isVisible());
    QTest::mouseClick(summaries.first(), Qt::LeftButton);
    QTRY_VERIFY(card->isVisible());
    QVERIFY(card->height() < UiZoom::s(80));
    QTest::mouseClick(card->disclosureButton(), Qt::LeftButton);
    QVERIFY(card->isExpanded());
    emit fake->liveMessagesReceived(remoteToolFrames(remoteToolEvent("tool_output_delta", 1,
        QStringLiteral("工具😀 第一段\n")), "ui-output"));
    QTRY_VERIFY(card->card().value("output").toString().contains(QStringLiteral("第一段")));
    QCOMPARE(window.findChild<RemoteIMToolCardWidget*>(), card.data());
    QVERIFY(card->isExpanded());
    QLabel* output = nullptr;
    for (auto* label : card->findChildren<QLabel*>("remoteAgentToolFieldText"))
        if (label->property("detailField").toString() == "output") output = label;
    QVERIFY(output); QCOMPARE(output->textFormat(), Qt::PlainText);
    QVERIFY(output->textInteractionFlags() & Qt::TextSelectableByMouse);
    output->setSelection(0, 2);
    const QString selected = output->selectedText();
    QVERIFY(capture("tool-running-expanded"));
    auto done = remoteToolEvent("tool_completed", 2, QStringLiteral("工具😀 第一段\n检查完成：退出码 7\n"));
    item["status"] = "failed"; item["exitCode"] = 7; item["durationMs"] = 420;
    item["aggregatedOutput"] = QStringLiteral("工具😀 第一段\n检查完成：退出码 7\n");
    done["item"] = item;
    emit fake->liveMessagesReceived(remoteToolFrames(done, "ui-completed"));
    QTRY_COMPARE(card->card().value("phase").toString(), QStringLiteral("failed"));
    QCOMPARE(window.findChild<RemoteIMToolCardWidget*>(), card.data());
    QCOMPARE(output->selectedText(), selected);
    QVERIFY(card->isExpanded());
    QVERIFY(card->disclosureButton()->text().contains(QStringLiteral("失败")));
    QVERIFY(card->findChild<QLabel*>("remoteAgentToolDetail")->text().contains(QStringLiteral("退出码 7")));
    QCOMPARE(app.chatState().messageCountWith("peer"), 1);
    QVERIFY(capture("tool-failed-expanded"));
    QVERIFY(card->height() > UiZoom::s(100));
    app.selectPeer("other");
    QTRY_VERIFY(window.findChildren<RemoteIMToolCardWidget*>().isEmpty());
    app.selectPeer("peer");
    QTRY_COMPARE(window.findChildren<RemoteIMToolCardWidget*>().size(), 1);
    card = window.findChild<RemoteIMToolCardWidget*>();
    QVERIFY(card->isExpanded());
    if (!recordVideo) window.resize(940, 650);
    QCoreApplication::processEvents();
    QVERIFY(card->width() <= window.width());
    QTest::mouseClick(card->disclosureButton(), Qt::LeftButton);
    QVERIFY(!card->isExpanded());
    QVERIFY(capture("tool-failed-collapsed"));
    QVERIFY(card->height() < UiZoom::s(80));
    if (recordVideo) QTest::qWait(5000);
    RemoteIMToolCardWidget tooltipProbe("owned-tooltip");
    tooltipProbe.setPreparedCard(prepareRemoteIMToolCardPresentation(QString::fromUtf8(QJsonDocument(
        QJsonObject{{"toolType", "commandExecution"}, {"phase", "running"},
            {"item", QJsonObject{{"command", "echo a & <img src=file:///private/owned-fixture>"}}}})
        .toJson(QJsonDocument::Compact))));
    const QString tooltip = tooltipProbe.disclosureButton()->toolTip();
    QVERIFY(tooltip.contains(QStringLiteral("正在运行")));
    QVERIFY(tooltip.contains(QStringLiteral("&lt;img")));
    QVERIFY(!tooltip.contains(QStringLiteral("<img")));
}

namespace {

// 每个命令同时拥有独立的 wire itemId、item.id 和消息/传输标识，避免把更新同一张卡误当成分组。
QJsonObject imToolGroupFixtureEvent(const QString& kind, const QString& itemId, int sequence,
                                  const QString& turn = QStringLiteral("owned-turn"),
                                  const QString& output = QStringLiteral("owned command output\n")) {
    auto event = remoteToolEvent(kind, sequence, output);
    event["itemId"] = itemId;
    event["turnId"] = turn;
    event["messageId"] = QStringLiteral("group-event-%1-%2-%3").arg(turn, itemId).arg(sequence);
    if (event.contains("item")) {
        auto item = event["item"].toObject();
        item["id"] = itemId;
        item["command"] = QStringLiteral("printf '%1 owned fixture'").arg(itemId);
        event["item"] = item;
    }
    return event;
}

void deliverImToolGroupFixture(FakeRemoteIMClient* client, const QJsonObject& event, const QString& transfer,
                               const QString& peer = QStringLiteral("peer")) {
    auto frames = remoteToolFrames(event, transfer);
    for (auto& frame : frames) frame.fromUserId = peer;
    emit client->liveMessagesReceived(frames);
}

QList<QWidget*> currentImToolRows(MainWindow& window) {
    QList<QWidget*> rows;
    auto* layout = window.findChild<QVBoxLayout*>(QStringLiteral("messageLayout"));
    if (!layout) return rows;
    for (int index = 0; index < layout->count(); ++index) {
        auto* row = layout->itemAt(index)->widget();
        if (row && row->findChild<RemoteIMToolCardWidget*>()) rows.append(row);
    }
    return rows;
}

QList<RemoteIMToolCardWidget*> currentImToolCards(MainWindow& window) {
    QList<RemoteIMToolCardWidget*> cards;
    for (auto* row : currentImToolRows(window)) cards.append(row->findChild<RemoteIMToolCardWidget*>());
    return cards;
}

QList<QPushButton*> currentImToolGroupSummaries(MainWindow& window) {
    QList<QPushButton*> summaries;
    for (auto* row : currentImToolRows(window))
        summaries.append(row->findChildren<QPushButton*>(QStringLiteral("remoteImToolGroupSummary")));
    return summaries;
}

bool captureImToolGroupFixture(QWidget& window, const QString& name) {
    const QString directory = qEnvironmentVariable("MAICHAT_IM_TOOL_GROUP_CAPTURE_DIR");
    if (directory.isEmpty()) return true;
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    QCoreApplication::processEvents();
    return QDir().mkpath(directory) && window.grab().save(QDir(directory).filePath(name + QStringLiteral(".png")));
}

}  // namespace

// 普通 IM 的同轮命令默认只露出一个汇总；收起不删除原消息行或卡片，展开仍显示同一批对象。
// Exercise the actual host binding. Reopening an expanded row after it is
// rebuilt must load the snapshot even if the user never clicks it again.
void MainWindowLayoutTest::studioFileSnapshotOnReopen_data() {
    QTest::addColumn<bool>("retry");
    QTest::newRow("ready-on-receipt") << false;
    QTest::newRow("missing-then-retry") << true;
}

void MainWindowLayoutTest::studioFileSnapshotOnReopen() {
    QFETCH(bool,retry);
    auto client = std::make_unique<StudioFixture>();
    RemoteIMApplication app("local-owner", std::move(client));
    app.connectToService(123456, "local-only");
    app.addContact("friend", "普通联系人");
    app.selectPeer("friend");
    const auto owner = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto item = QString(64,'a');
    const auto turn = QStringLiteral("desktop-12345678-1234-4abc-8def-123456789abc");
    const auto wire = QStringLiteral(R"({"messageVersion":1,"sessionId":"room","turnId":"%1","role":"assistant","id":"%2","seq":1,"created":0,"completed":0,"active":false,"parts":[{"kind":"tool","tool":"fileChange","state":"completed","id":"%2","created":0,"file":{"path":"App/Code.swift","action":"add","additions":1,"deletions":0}}]})").arg(turn,item);
    const QJsonObject source{{"deviceId","pc"},{"imUserId","ms_owned"},{"grantId","v1"},
                              {"deviceName","Fixture"},{"platform","mac"}};
    auto row=source;
    row.insert("session","room"); row.insert("turnId",turn); row.insert("itemId",item);
    row.insert("position",1); row.insert("seq",1); row.insert("kind","tool");
    row.insert("text",wire); row.insert("created",100); row.insert("expires",4102444800000LL);
    int reads=0;
    MainWindow window(app);
    window.resize(1100,740);
    window.setMaiChatAccountIdProvider([owner] { return owner; });
    window.setStudioRelay([&](QString operation,QJsonObject query,auto done) {
        if (operation=="history") return done(200,{{"ownerId",owner},{"human","local-owner"},
            {"sources",QJsonArray{source}},{"rows",QJsonArray{row}},{"now",1000},{"next",1}});
        if (operation=="poll") return done(200,{{"messages",QJsonArray{}},{"more",false}});
        if (operation!="detail") return done(404,{});
        if (++reads<=2 && retry) return done(404,{});
        query["ok"]=true;
        query["content"]="struct Code {\n    let text = \"snapshot line\"\n}\n";
        query["truncated"]=false;
        done(200,query);
    });
    window.setStudioDevicesProvider([&](auto reply) {
        QJsonObject peer{{"device_id","pc"},{"device_name","Fixture"},{"platform","mac"},{"online",true},
                         {"im_user_id","ms_owned"},{"transport","maiim"},{"grant_id","v1"},{"expires",4102444800000LL}};
        reply(QJsonObject{{"app_id","maistudio"},{"owner_id",owner},{"human","local-owner"},
                          {"delivery_version",2},{"devices",QJsonArray{peer}}},QString());
    });
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* studio = window.findChild<StudioSessions*>();
    auto* list = window.findChild<QListWidget*>("conversationList");
    QTRY_COMPARE(studio->recent().size(),1);
    QTRY_COMPARE(reads,1); // No selection or disclosure yet.
    const auto key=studio->recent().first().key;
    const auto recent=[&]() -> QListWidgetItem* {
        for(int i=0;i<list->count();++i)
            if (list->item(i)->data(Qt::UserRole).toString()==key) return list->item(i);
        return nullptr;
    };
    QTRY_VERIFY(recent());
    QTest::mouseClick(list->viewport(),Qt::LeftButton,Qt::NoModifier,list->visualItemRect(recent()).center());
    const auto current=[&]() -> RemoteIMToolCardWidget* {
        for(auto* card : window.findChildren<RemoteIMToolCardWidget*>())
            if (card->isVisible() && studioFileCompleted(card->card())) return card;
        return nullptr;
    };
    QTRY_VERIFY(current());
    QCOMPARE(reads,1);
    QTest::mouseClick(current()->disclosureButton(),Qt::LeftButton);
    QCOMPARE(reads,retry?2:1);
    QVERIFY(current()->isExpanded());
    const auto hasMissing = [&] {
        for (const auto* label : current()->findChildren<QLabel*>())
            if (label->text().contains("未找到这次变更的快照")) return true;
        return false;
    };
    QCOMPARE(hasMissing(),retry);
    if (!retry) QVERIFY(current()->findChild<QPlainTextEdit*>());
    QListWidgetItem* other=nullptr;
    for(int i=0;i<list->count();++i)
        if (list->item(i)->data(Qt::UserRole).toString()=="friend") other=list->item(i);
    QVERIFY(other);
    QTest::mouseClick(list->viewport(),Qt::LeftButton,Qt::NoModifier,list->visualItemRect(other).center());
    QTRY_VERIFY(!current());
    QTRY_VERIFY(recent());
    QTest::mouseClick(list->viewport(),Qt::LeftButton,Qt::NoModifier,list->visualItemRect(recent()).center());
    QTRY_VERIFY(current() && current()->isExpanded());
    QTRY_COMPARE_WITH_TIMEOUT(reads,retry?3:1,1200);
    QTRY_VERIFY(current()->findChild<QPlainTextEdit*>());
    QVERIFY(current()->findChild<QPlainTextEdit*>()->toPlainText().contains("snapshot line"));
    QTest::mouseClick(current()->disclosureButton(),Qt::LeftButton);
    QTest::mouseClick(current()->disclosureButton(),Qt::LeftButton);
    QCOMPARE(reads,retry?3:1);
    QVERIFY(current()->findChild<QPlainTextEdit*>()->toPlainText().contains("snapshot line"));
    const auto capture = qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    if (!capture.isEmpty()) {
        QTest::qWait(100);
        QVERIFY(window.grab().save(capture + "/inbox.png"));
    }
}

// The file header and its snapshot share a single frame. Paths, line
// numbers and decorations must never become part of copied source.
void MainWindowLayoutTest::studioFileLayout() {
    QWidget page;
    auto* layout = new QVBoxLayout(&page);
    layout->setAlignment(Qt::AlignTop);
    const auto path = QStringLiteral(".cache/agy31/src/MaiChat/desktop/src/connector/AntigravityPanel.h");
    const auto source = QStringLiteral("#pragma once\n\n#include \"connector/AntigravitySession.h\"\n"
        "#include \"ui/ConversationMessageView.h\"\n#include \"MaiConversationSession.h\"\n"
        "#include <QPointer>\n#include <QStackedWidget>\n#include <QJsonArray>\n\n"
        "class ConversationSourceView;\nclass QLineEdit;\nclass QLabel;\nclass QCheckBox;\n");
    const auto make = [&](QString action, QString name, QString text) {
        const auto id = QString::number(layout->count()+1).rightJustified(64,'0');
        const QJsonObject file{{"action",action},{"path",name},{"additions",2},{"deletions",1}};
        const QJsonObject item{{"file",file},{"content",text},{"truncated",false}};
        const QJsonObject data{{"scopeKey","[\"studio\",\"p\",\"s\"]"},{"item",item},
                               {"toolType","fileChange"},{"itemId",id},{"phase","completed"}};
        auto* card = new RemoteIMToolCardWidget(id,&page);
        card->setPreparedCard(prepareRemoteIMToolCardPresentation(
            QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))));
        layout->addWidget(card);
        return card;
    };
    auto* first = make("add",path,source);
    auto* second = make("update","src/connector/AntigravityPanel.cpp",
        "@@ -17,3 +17,4 @@\n void Panel::open() {\n-    connect();\n+    detect();\n+    render();\n }");
    make("update","src/connector/AntigravitySession.cpp","");
    page.resize(880,730);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QTest::mouseClick(first->disclosureButton(), Qt::LeftButton);
    QTest::mouseClick(second->disclosureButton(), Qt::LeftButton);
    auto* raw = first->findChild<QPlainTextEdit*>();
    QVERIFY(raw);
    QTRY_VERIFY(raw->isVisible());
    const auto capture = qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    const auto shot = [&](QString name) {
        QTest::qWait(100);
        if (!capture.isEmpty()) QVERIFY(page.grab().save(capture+"/"+name+".png"));
    };
    shot("wide");
    page.resize(355,760);
    shot("narrow");
    QCOMPARE(raw->toPlainText(),source);
    QVERIFY(raw->horizontalScrollBar()->maximum()>0);
    auto* gutter = raw->findChild<QWidget*>("studioLineNumbers");
    QVERIFY(gutter && gutter->isVisible());
    const auto x = gutter->x();
    raw->horizontalScrollBar()->setValue(raw->horizontalScrollBar()->maximum());
    QCOMPARE(gutter->x(),x);
    QVERIFY(raw->viewport()->geometry().left() >= gutter->geometry().right());
    QVERIFY(first->width() <= 355);
    QVERIFY(second->isExpanded());
}

void MainWindowLayoutTest::studioFileCards() {
    QWidget page;
    auto* layout=new QVBoxLayout(&page);
    const auto add=[&](QString action,QString path,QString content,QString phase="completed") {
        const auto id=QString::number(layout->count()+1).rightJustified(64,'0');
        QJsonObject file{{"action",action},{"path",path},{"additions",2},{"deletions",1}};
        if (action=="rename") file["oldPath"]="App/Old.swift";
        QJsonObject item{{"file",file},{"content",content},{"truncated",action=="delete"}};
        const QJsonObject data{{"scopeKey","[\"studio\",\"p\",\"s\"]"},{"item",item},
                               {"toolType","fileChange"},{"itemId",id},{"phase",phase}};
        auto* card=new RemoteIMToolCardWidget(id,&page);
        card->setPreparedCard(prepareRemoteIMToolCardPresentation(
            QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact))));
        layout->addWidget(card);
        return card;
    };
    layout->setSpacing(UiZoom::s(10));
    layout->setAlignment(Qt::AlignTop);
    auto* update=add("update","App/Login.swift","--- a\n+++ b\n@@ -3,2 +3,3 @@\n context\n-old\n+first\n+second");
    auto* added=add("add","App/Foo.cpp","+++ literal\n@@ -1 +1 @@\n"+QString(300,'a'));
    auto* removed=add("delete","App/Removed.cpp","old body");
    auto* renamed=add("rename","App/New.swift","");
    auto* denied=add("delete","App/Kept.swift","private","declined");
    layout->addStretch();
    page.resize(550,700);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QVERIFY(!update->isExpanded() && !added->isExpanded());
    const auto collapsed = qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    if (!collapsed.isEmpty()) QVERIFY(page.grab().save(collapsed + "/collapsed.png"));
    QVERIFY(update->disclosureButton()->height() >= UiZoom::s(42));
    QVERIFY(!page.findChild<QPlainTextEdit*>());
    const auto click=[](RemoteIMToolCardWidget* card) {
        auto* b=card->disclosureButton();
        QTest::mouseClick(b,Qt::LeftButton,Qt::NoModifier,QPoint(b->width()-5,b->height()/2));
    };
    click(update);
    click(added);
    auto* diff=update->findChild<QPlainTextEdit*>();
    auto* raw=added->findChild<QPlainTextEdit*>();
    QVERIFY(diff && raw && raw->isReadOnly() && update->isExpanded());
    QCOMPARE(diff->toPlainText(),QStringLiteral("context\nold\nfirst\nsecond"));
    QCOMPARE(diff->extraSelections().size(),3);
    QVERIFY(raw->toPlainText().startsWith("+++ literal\n@@ -1 +1 @@\n"));
    QVERIFY(added->disclosureButton()->accessibleName().contains("新增"));
    QVERIFY(added->findChild<QWidget*>("studioFileAction"));
    QVERIFY(!denied->findChild<QWidget*>("studioFileAction"));
    QVERIFY(raw->extraSelections().isEmpty());
    QTRY_VERIFY(raw->horizontalScrollBar()->maximum()>0);
    click(removed);
    click(renamed);
    click(denied);
    QVERIFY(!denied->findChild<QPlainTextEdit*>());
    QVERIFY(removed->findChild<QPlainTextEdit*>()->toPlainText().contains("old body"));
    auto labels=[](QWidget* w) {
        QStringList text;
        for (auto* label:w->findChildren<QLabel*>()) text.append(label->text());
        return text;
    };
    QVERIFY(!labels(added).contains("新增") && !labels(update).contains("修改"));
    QVERIFY(labels(renamed).contains("App/Old.swift → App/New.swift"));
    QVERIFY(labels(denied).contains("已拒绝") && !labels(denied).contains("已删除"));
    QVERIFY(labels(removed).contains("内容已截断"));
    auto* next=add("update","App/Another.swift","");
    QVERIFY(update->isExpanded() && !next->isExpanded());
    const auto capture=qEnvironmentVariable("MAICHAT_STUDIO_CAPTURE");
    QTest::qWait(80);
    if (!capture.isEmpty()) QVERIFY(page.grab().save(capture+"/files.png"));
    click(added);
    QVERIFY(!added->isExpanded() && update->isExpanded());
}

void MainWindowLayoutTest::editedFilesUseOneReadOnlyProjection() {
    const QString changes = R"([{"path":"src/File.cpp","kind":{"type":"update"},"diff":"@@ -3,2 +3,2 @@\n-old\n+new\n kept"},{"path":"test.txt","kind":{"type":"add"},"diff":"line"}])";
    RemoteIMToolCardWidget card("owned-files");
    card.setPreparedCard(prepareRemoteIMToolCardPresentation(
        QStringLiteral(R"({"toolType":"fileChange","phase":"completed","item":{"changes":%1}})").arg(changes)));
    card.setExpanded(true);
    card.resize(700,card.sizeHint().height());
    card.show();
    QTest::qWait(50);
    const auto headers=card.findChildren<QToolButton*>("editedFileHeader");
    QCOMPARE(headers.size(),2);
    QVERIFY(headers.first()->text().contains("File.cpp"));
    QCOMPARE(card.findChild<QLabel*>("editedLinesAdded")->text(),QString("+1"));
    QCOMPARE(card.findChild<QLabel*>("editedLinesRemoved")->text(),QString("−1"));
    const auto fields=card.findChildren<QPlainTextEdit*>("editedFileDiff");
    QCOMPARE(fields.size(),2);
    QVERIFY(fields.first()->isReadOnly());
    QVERIFY(fields.first()->toPlainText().contains("- old"));
    QVERIFY(fields.first()->toPlainText().contains("+ new"));
    QVERIFY(captureImToolGroupFixture(card,QStringLiteral("edited-files")));
    headers.first()->click();
    QVERIFY(!fields.first()->isVisible() && fields.last()->isVisible());
    ConversationToolPresentation native;
    native.toolName="apply_patch";
    native.partId="owned-patch";
    native.state="completed";
    native.fields[ConversationToolField::Input].text="*** Begin Patch\n*** Update File: Test.swift\n@@\n-x\n+y\n*** End Patch";
    card.setPresentation(native);
    card.setExpanded(true);
    QCOMPARE(card.findChildren<QToolButton*>("editedFileHeader").size(),1);
}

void MainWindowLayoutTest::remoteImShellDisclosureKeepsViewport_data() {
    QTest::addColumn<bool>("atTail");
    QTest::newRow("history") << false;
    QTest::newRow("tail") << true;
}

void MainWindowLayoutTest::remoteImShellDisclosureKeepsViewport() {
    QFETCH(bool, atTail);
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("disclosure.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Shell 详情测试"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1260, 860);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (int i = 0; i < 12; ++i) fake->emitIncomingText("peer", QString("前一条消息 %1").arg(i));
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 12);
    for (int i = 0; i < 2; ++i) {
        const auto id = QString("test-%1").arg(i);
        const auto output = QStringLiteral("Checking build target · 检查测试输出\n").repeated(75)
                            + QStringLiteral("long-file-name-").repeated(20);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_completed", id, 1, "owned-turn", output), id + "-done");
    }
    QTRY_COMPARE(currentImToolCards(window).size(), 2);
    if (!atTail) {
        for (int i = 0; i < 10; ++i) fake->emitIncomingText("peer", QString("后续消息 %1").arg(i));
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), 24);
    }
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    auto* bar = scroll->verticalScrollBar();
    auto* viewport = scroll->viewport();
    auto* summary = currentImToolGroupSummaries(window).first();
    auto* card = currentImToolCards(window).first();
    auto* button = card->disclosureButton();
    const auto top = [viewport](QWidget* widget) { return widget->mapTo(viewport, QPoint()).y(); };
    const auto tag = QString::fromLatin1(QTest::currentDataTag());
    QTest::qWait(180);
    if (!atTail) bar->setValue(bar->value() + top(summary) - 140);
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(button->isVisible());
    QTest::qWait(150);
    if (atTail) {
        // Receiving a new message at the end arms automatic bottom following.
        bar->setValue(bar->maximum());
        fake->emitIncomingText("peer", QStringLiteral("最新一条消息"));
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), 15);
        QTest::qWait(100);
        QCOMPARE(bar->value(), bar->maximum());
    }
    QVERIFY(captureImToolGroupFixture(*viewport, tag + "-start"));
    const int expected = top(button);
    QVERIFY(expected >= 0 && expected + button->height() <= viewport->height());

    // The final position alone misses intermediate paints with a partial
    // field height. Track both the command and the preceding group title.
    class PaintObserver final : public QObject {
    public:
        std::function<void()> sample;
        bool eventFilter(QObject*, QEvent* event) override {
            if (event->type() == QEvent::Paint) sample();
            return false;
        }
    } observer;
    const int summaryY = top(summary);
    QList<int> positions, titles, heights;
    observer.sample = [&] {
        positions.append(top(button));
        titles.append(top(summary));
        heights.append(card->height());
    };
    scroll->widget()->installEventFilter(&observer);
    viewport->installEventFilter(&observer);
    button->installEventFilter(&observer);
    const int folded = card->height();
    for (int i = 0; i < 6; ++i) {
        const bool opening = i % 2 == 0;
        const int before = card->height();
        positions.clear();
        titles.clear();
        heights.clear();
        QTest::mouseClick(button, Qt::LeftButton);
        QTest::qWait(120);
        QCOMPARE(card->isExpanded(), opening);
        if (opening) QVERIFY(card->height() > viewport->height());
        else QCOMPARE(card->height(), folded);
        QVERIFY(!positions.isEmpty());
        qInfo() << tag << "toggle" << i << "paints" << positions.size() << "anchor" << expected
                << "card height" << before << card->height();
        QCOMPARE(top(button), expected);
        for (int y : positions) QCOMPARE(y, expected);
        for (int y : titles) QCOMPARE(y, summaryY);
        for (int h : heights) QVERIFY(h == before || h == card->height());
        if (i < 2) QVERIFY(captureImToolGroupFixture(*viewport, tag + (opening ? "-open" : "-closed")));
    }
}

void MainWindowLayoutTest::remoteImSingleToolSummaryAndThreeDetailFields() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("single-fields.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned single tool"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto started = imToolGroupFixtureEvent("tool_started", "single-fields", 0);
    auto completed = imToolGroupFixtureEvent("tool_completed", "single-fields", 1);
    const QString command = QStringLiteral("python3 - <<'PY'\nprint('owned original only once')\nPY");
    for (auto* event : {&started, &completed}) {
        auto item = event->value("item").toObject();
        item["command"] = command;
        item["cwd"] = QStringLiteral("/owned/workspace");
        (*event)["item"] = item;
    }
    deliverImToolGroupFixture(fake, started, "single-start");
    deliverImToolGroupFixture(fake, completed, "single-done");
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    auto* summary = currentImToolGroupSummaries(window).first();
    QCOMPARE(summary->property("toolGroupCount").toInt(), 1);
    QVERIFY(summary->text().contains(QStringLiteral("Shell 执行 1 次")));
    auto* card = currentImToolCards(window).first();
    QVERIFY(!card->isVisible());
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(card->isVisible());
    QVERIFY(card->disclosureButton()->text().contains(QStringLiteral("已运行")));
    QTest::mouseClick(card->disclosureButton(), Qt::LeftButton);
    QTRY_VERIFY(card->isExpanded());
    const auto fields = [card] {
        QHash<QString, QString> values;
        for (auto* text : card->findChildren<QLabel*>(QStringLiteral("remoteAgentToolFieldText")))
            if (text->isVisible()) values[text->property("detailField").toString()] = text->text();
        return values;
    };
    QVERIFY(!card->findChild<QLabel*>(QStringLiteral("remoteAgentToolDetail"))->text().contains(QStringLiteral("Shell")));
    // Disclosure creates labels before the ordinary async field reads finish.
    // Await the original canonical values rather than sampling placeholders.
    QTRY_COMPARE(fields().value("input"), command);
    QVERIFY(!fields().contains("cwd"));
    QVERIFY(card->findChild<QPushButton*>("hostShellCopy")->isEnabled());
    QVERIFY(card->findChild<QLabel*>("hostShellStatus")->isVisible());
    QTRY_VERIFY(fields().value("output").contains(QStringLiteral("owned command output")));
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("single-summary-three-fields")));
    const QString input = QStringLiteral("{\"cmd\":\"echo owned\",\"workdir\":\"relative\",\"max_output_tokens\":256}");
    QVERIFY(AgentToolDetailRow::parametersText("shell", input).contains(QStringLiteral("max_output_tokens")));
    QCOMPARE(AgentToolDetailRow::workingDirectoryText("shell", input,
        QStringLiteral("{\"initial_working_directory\":\"/owned/actual\"}")), QStringLiteral("/owned/actual"));
    QCOMPARE(AgentToolDetailRow::parametersText("shell", input + " trailing error"), input + " trailing error");
}

void MainWindowLayoutTest::remoteImExternalToolsPreserveShellCount() {
    ScopedNotificationSettings settings;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("external-tools.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("测试电脑"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1050, 660);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (int i = 0; i < 8; ++i) {
        const QString id = QStringLiteral("call-%1").arg(i);
        for (int phase = 0; phase <= 1; ++phase) {
            auto event = imToolGroupFixtureEvent(phase ? "tool_completed" : "tool_started", id, phase);
            if (i < 2) {
                event["toolType"] = "webSearch";
                event["item"] = QJsonObject{{"id", id}, {"type", "webSearch"}, {"query", "Codex"}};
            } else if (i == 7 && phase) {
                auto item = event["item"].toObject();
                item["exitCode"] = 1;
                item["status"] = "failed";
                event["item"] = item;
            }
            deliverImToolGroupFixture(fake, event, id + QString::number(phase));
        }
    }
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    auto* summary = currentImToolGroupSummaries(window).first();
    QTRY_COMPARE(summary->property("toolGroupCount").toInt(), 8);
    QVERIFY2(summary->text().contains("工具调用 2 次 · Shell 执行 6 次 · 有失败"), qPrintable(summary->text()));
    QVERIFY(!summary->text().contains("内置"));
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("external-tools")));
}

void MainWindowLayoutTest::remoteImToolCommandsGroupAndCollapseByDefault() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("group-default.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned tool group"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (int index = 1; index <= 3; ++index) {
        const QString id = QStringLiteral("default-call-%1").arg(index);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_completed", id, 1), id + "-done");
    }
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 3);
    QTRY_COMPARE(currentImToolRows(window).size(), 3);
    QTRY_COMPARE(currentImToolCards(window).size(), 3);
    const auto cards = currentImToolCards(window);
    QStringList ids;
    for (auto* card : cards) {
        ids.append(card->id());
        const auto metadata = card->card();
        for (const QString& field : {QStringLiteral("scopeKey"), QStringLiteral("peerId"),
                                     QStringLiteral("sourceSessionId"), QStringLiteral("threadId"),
                                     QStringLiteral("turnId")})
            QVERIFY2(!metadata.value(field).toString().isEmpty(), qPrintable(field));
    }
    ids.removeDuplicates();
    QCOMPARE(ids.size(), 3);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    auto* summary = currentImToolGroupSummaries(window).first();
    QTRY_VERIFY(summary->isVisible() && summary->width() >= UiZoom::s(100));
    QCOMPARE(summary->property("toolGroupCount").toInt(), 3);
    QVERIFY(summary->property("toolGroupExpanded").isValid());
    QVERIFY(!summary->property("toolGroupExpanded").toBool());
    QVERIFY(currentImToolRows(window).first()->isAncestorOf(summary));
    for (auto* card : cards) QVERIFY(!card->isVisible());
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("same-turn-default-collapsed")));
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(summary->property("toolGroupExpanded").toBool());
    QCOMPARE(currentImToolCards(window), cards);
    for (auto* card : cards) {
        QTRY_VERIFY(card->isVisible() && card->width() >= UiZoom::s(100));
        QVERIFY(!card->isExpanded());  // 分组展开与单张卡片详情是各自独立的披露状态。
    }
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("same-turn-expanded-original-cards")));
}

// 新命令及原命令输出增量不能重建汇总或已有卡片，也不能把用户已经展开的内容重新收起。
void MainWindowLayoutTest::remoteImToolGroupRetainsDisclosureAcrossIncrementalUpdates() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("group-incremental.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned incremental group"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (int index = 1; index <= 3; ++index) {
        const QString id = QStringLiteral("incremental-call-%1").arg(index);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
    }
    QTRY_COMPARE(currentImToolCards(window).size(), 3);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QPointer<QPushButton> summary = currentImToolGroupSummaries(window).first();
    QTRY_VERIFY(summary->isVisible() && summary->width() >= UiZoom::s(100));
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(summary->property("toolGroupExpanded").toBool());
    const auto originals = currentImToolCards(window);
    QPointer<RemoteIMToolCardWidget> first = originals.first();
    QTRY_VERIFY(first->isVisible());
    QTest::mouseClick(first->disclosureButton(), Qt::LeftButton);
    QTRY_VERIFY(first->isExpanded());
    // The shared tool summary is part of the first actual message, with
    // the same compact transition into details as the Creator timeline.
    auto* firstRow = currentImToolRows(window).front();
    QTRY_VERIFY(firstRow->isAncestorOf(summary));
    const auto gap = [&] {
        return first->disclosureButton()->mapTo(firstRow, QPoint()).y() -
               summary->mapTo(firstRow, QPoint()).y() - summary->height();
    };
    QTRY_VERIFY(gap() >= 0 && gap() <= UiZoom::s(22));
    deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", "incremental-call-4", 0),
                              QStringLiteral("incremental-fourth-start"));
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 4);
    QTRY_COMPARE(currentImToolRows(window).size(), 4);
    QTRY_COMPARE(currentImToolCards(window).size(), 4);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QVERIFY(summary);
    QCOMPARE(currentImToolGroupSummaries(window).first(), summary.data());
    QCOMPARE(summary->property("toolGroupCount").toInt(), 4);
    QVERIFY(summary->property("toolGroupExpanded").toBool());
    const auto afterAppend = currentImToolCards(window);
    for (int index = 0; index < originals.size(); ++index) QCOMPARE(afterAppend.at(index), originals.at(index));
    deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_output_delta", "incremental-call-1", 1,
        QStringLiteral("owned-turn"), QStringLiteral("owned incremental output marker\n")),
        QStringLiteral("incremental-first-output"));
    QTRY_VERIFY(first && first->card().value("output").toString().contains(QStringLiteral("owned incremental output marker")));
    QCOMPARE(currentImToolCards(window).first(), first.data());
    QCOMPARE(currentImToolGroupSummaries(window).first(), summary.data());
    QVERIFY(first->isExpanded());
    QVERIFY(summary->property("toolGroupExpanded").toBool());
    QCOMPARE(summary->property("toolGroupCount").toInt(), 4);
    for (auto* card : currentImToolCards(window)) QTRY_VERIFY(card->isVisible());
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("fourth-command-and-output-preserve-expanded-state")));
}

// 普通消息结束相邻命令段，turn 与 peer 都是明确边界；切换会话不会把其他会话的汇总带进来。
void MainWindowLayoutTest::remoteImToolGroupsRespectTextTurnAndPeerBoundaries() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("group-boundaries.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned first peer"));
    app.addContact("other", QStringLiteral("Owned other peer"));
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto sendPair = [&](const QString& prefix, const QString& turn, const QString& peer) {
        for (int index = 1; index <= 2; ++index) {
            const QString id = prefix + QString::number(index);
            deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0, turn), id + "-start", peer);
        }
    };
    sendPair("before-text-", "owned-turn", "peer");
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 2);
    fake->emitIncomingText("peer", QStringLiteral("Owned ordinary message boundary"));
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 3);
    sendPair("after-text-", "owned-turn", "peer");
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 5);
    sendPair("next-turn-", "different-owned-turn", "peer");
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 7);
    QTRY_COMPARE(currentImToolCards(window).size(), 6);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 3);
    for (auto* summary : currentImToolGroupSummaries(window)) {
        QCOMPARE(summary->property("toolGroupCount").toInt(), 2);
        QVERIFY(!summary->property("toolGroupExpanded").toBool());
    }
    const auto ordinaryVisible = [&] {
        for (auto* body : window.findChildren<MarkdownLabel*>(QStringLiteral("messageMarkdownView")))
            if (body->isVisible() && body->plainText().contains(QStringLiteral("Owned ordinary message boundary")))
                return true;
        return false;
    };
    const auto ordinaryVisibilityDiagnostic = [&] {
        const auto bodies = window.findChildren<MarkdownLabel*>(QStringLiteral("messageMarkdownView"));
        const auto messages = app.chatState().messagesWith("peer");
        qInfo() << "IM_TOOL_BOUNDARY_DIAGNOSTIC" << "bodies" << bodies.size()
                << "toolRows" << currentImToolRows(window).size()
                << "groups" << currentImToolGroupSummaries(window).size() << "messages" << messages.size();
        for (auto* body : bodies) {
            qInfo() << "IM_TOOL_BOUNDARY_BODY" << body->objectName() << "geometry" << body->geometry()
                    << "visible" << body->isVisible() << "hidden" << body->isHidden()
                    << "plainText" << body->plainText();
            for (auto* ancestor = body->parentWidget(); ancestor; ancestor = ancestor->parentWidget())
                qInfo() << "IM_TOOL_BOUNDARY_ANCESTOR" << ancestor->objectName()
                        << "geometry" << ancestor->geometry() << "visible" << ancestor->isVisible()
                        << "hidden" << ancestor->isHidden();
        }
        for (int index = 0; index < messages.size(); ++index) {
            const auto& message = messages.at(index);
            qInfo() << "IM_TOOL_BOUNDARY_MODEL" << index << "id" << message.id
                    << "tool" << message.hasToolCard << "direction" << static_cast<int>(message.direction)
                    << "text" << message.text;
        }
        return QStringLiteral("Owned ordinary boundary text must remain visible with its complete plain text; see IM_TOOL_BOUNDARY diagnostics");
    };
    // 新增工具行会再派发一次内容布局；仍要求完整正文可见，但每轮都重新取实际视图与排版文本。
    QTRY_VERIFY2(ordinaryVisible(), qPrintable(ordinaryVisibilityDiagnostic()));
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("ordinary-text-and-turn-boundaries")));
    QStringList expectedIds;
    for (auto* card : currentImToolCards(window)) expectedIds.append(card->id());
    QCOMPARE(expectedIds.size(), 6);
    sendPair("other-peer-", "owned-turn", "other");
    QTRY_COMPARE(app.chatState().messageCountWith("other"), 2);
    QCOMPARE(currentImToolCards(window).size(), 6);
    app.selectPeer("other");
    QTRY_COMPARE(currentImToolCards(window).size(), 2);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QCOMPARE(currentImToolGroupSummaries(window).first()->property("toolGroupCount").toInt(), 2);
    for (auto* card : currentImToolCards(window)) QCOMPARE(card->card().value("peerId").toString(), QStringLiteral("other"));
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("other-peer-only-owned-group")));
    app.selectPeer("peer");
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 3);
    QCOMPARE(app.chatState().messageCountWith("peer"), 7);
    QTRY_VERIFY(ordinaryVisible());
    // One of the six initial rows is text. The first tool is represented
    // by its run header until disclosure, but must retain its original ID.
    QCOMPARE(currentImToolCards(window).size(), 5);
    for (int index = 0; index < 3; ++index) {
        auto* summary = currentImToolGroupSummaries(window).at(index);
        QCOMPARE(summary->property("toolGroupCount").toInt(), 2);
        QVERIFY(!summary->property("toolGroupExpanded").toBool());
        summary->click();
        QTRY_VERIFY(currentImToolGroupSummaries(window).at(index)->property("toolGroupExpanded").toBool());
    }
    QTRY_COMPARE(currentImToolCards(window).size(), 6);
    QStringList visibleIds;
    for (auto* card : currentImToolCards(window)) {
        QVERIFY(card->isVisible());
        visibleIds.append(card->id());
    }
    QCOMPARE(visibleIds, expectedIds);
    QVERIFY(ordinaryVisible());
    for (int index = 0; index < 3; ++index)
        currentImToolGroupSummaries(window).at(index)->click();
    // 旧历史只有卡片外壳而缺少 thread/turn 身份时，保留独立可见卡片，不能猜成同轮命令。
    const QString scope = currentImToolCards(window).first()->card().value("scopeKey").toString();
    QVERIFY(!scope.isEmpty());
    for (int index = 1; index <= 2; ++index) {
        auto legacy = remoteToolCard(scope, QStringLiteral("legacy-group-card-%1").arg(index), 0);
        legacy.createdAtMillis = QDateTime::currentMSecsSinceEpoch() + index;
        const auto data = QJsonDocument::fromJson(legacy.toolCardJson.toUtf8()).object();
        QVERIFY(data.value("threadId").toString().isEmpty());
        QVERIFY(data.value("turnId").toString().isEmpty());
        app.chatState().appendMessageForRestore(legacy);
    }
    emit app.stateChanged();
    QTRY_COMPARE(currentImToolCards(window).size(), 8);
    QCOMPARE(currentImToolGroupSummaries(window).size(), 3);
    int visibleLegacy = 0;
    for (auto* card : currentImToolCards(window))
        if (card->id().startsWith(QStringLiteral("legacy-group-card-")) && card->isVisible()) {
            ++visibleLegacy;
            QCOMPARE(card->card().value(QStringLiteral("output")).toString(), QStringLiteral("42"));
        }
    QCOMPARE(visibleLegacy, 2);
}

// 分组统计已知的完整逻辑命令段，默认仍保留 6/30 行渲染预算；显式展开才把这一段补齐。
void MainWindowLayoutTest::remoteImToolGroupExpansionMaterializesTheKnownRun() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("group-render-window.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned long tool group"));
    app.selectPeer("peer");
    for (int index = 1; index <= 36; ++index) {
        const QString id = QStringLiteral("long-call-%1").arg(index);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
    }
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 36);
    const auto known = app.chatState().messagesWith("peer");
    MainWindow window(app);
    QCOMPARE(currentImToolCards(window).size(), 6);  // 构造同步路径，尚未轮转补排版定时器。
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_COMPARE(currentImToolCards(window).size(), 6);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QPointer<QPushButton> summary = currentImToolGroupSummaries(window).first();
    QTRY_VERIFY(summary->isVisible() && summary->width() >= UiZoom::s(100));
    QCOMPARE(summary->property("toolGroupCount").toInt(), 36);
    QVERIFY(!summary->property("toolGroupExpanded").toBool());
    const auto originals = currentImToolCards(window);
    QCOMPARE(originals.first()->id(), known.at(30).id);
    QVERIFY(currentImToolRows(window).first()->isAncestorOf(summary));
    for (auto* card : originals) QVERIFY(!card->isVisible());
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("known-36-rendered-6-collapsed")));
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_COMPARE(currentImToolCards(window).size(), 36);
    QTRY_COMPARE(currentImToolRows(window).size(), 36);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QVERIFY(summary);
    QCOMPARE(currentImToolGroupSummaries(window).first(), summary.data());
    QVERIFY(summary->property("toolGroupExpanded").toBool());
    QCOMPARE(summary->property("toolGroupCount").toInt(), 36);
    const auto all = currentImToolCards(window);
    QCOMPARE(all.first()->id(), known.first().id);
    QVERIFY(currentImToolRows(window).first()->isAncestorOf(summary));
    for (int index = 0; index < originals.size(); ++index) QCOMPARE(all.at(index + 30), originals.at(index));
    for (auto* card : all) QTRY_VERIFY(card->isVisible());
    QVERIFY(window.findChild<QPushButton*>(QStringLiteral("loadEarlierButton")) == nullptr);
    QCOMPARE(app.chatState().messageCountWith("peer"), 36);
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("known-36-expanded-with-original-cards")));
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(!summary->property("toolGroupExpanded").toBool());
    QTest::mouseClick(summary, Qt::LeftButton);
    QTRY_VERIFY(summary->property("toolGroupExpanded").toBool());
    QCOMPARE(currentImToolCards(window), all);
}

// 点真实引用块走现有 jump/highlight 路径：目标既在折叠组内，又在初始渲染窗口外。
void MainWindowLayoutTest::clickingQuoteExpandsAndFindsAHiddenToolGroupMember() {
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont font;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("group-quote-target.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", QStringLiteral("Owned quoted tool group"));
    app.selectPeer("peer");
    for (int index = 1; index <= 36; ++index) {
        const QString id = QStringLiteral("quoted-call-%1").arg(index);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
    }
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 36);
    const auto target = app.chatState().messagesWith("peer").first();
    RemoteIMQuote quote;
    quote.msgId = target.id;
    quote.senderId = QStringLiteral("peer");
    quote.digest = QStringLiteral("Owned first command quoted from the folded run");
    quote.kind = QStringLiteral("text");
    app.sendText(QStringLiteral("Owned quote navigation fixture"), quote, true);
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 37);
    // This case navigates stable history, not the pending-send timeline. Fake
    // ACK time normalization is published only after the actual durable receipt.
    QTRY_VERIFY(app.chatState().messagesWith("peer").last().hasQuote &&
                app.chatState().messagesWith("peer").last().status == RemoteIMMessageStatus::Sent &&
                app.chatState().messagesWith("peer").last().quote.msgId == target.id);
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QTRY_COMPARE(currentImToolCards(window).size(), 5);  // 另一个渲染位置由末尾的普通引用回复占据。
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QCOMPARE(currentImToolGroupSummaries(window).first()->property("toolGroupCount").toInt(), 36);
    QVERIFY(!currentImToolGroupSummaries(window).first()->property("toolGroupExpanded").toBool());
    const auto targetCard = [&]() -> RemoteIMToolCardWidget* {
        for (auto* card : currentImToolCards(window)) if (card->id() == target.id) return card;
        return nullptr;
    };
    QVERIFY(targetCard() == nullptr);
    auto* block = window.findChild<QWidget*>(QStringLiteral("messageQuoteBlock"));
    auto* scroll = window.findChild<QScrollArea*>(QStringLiteral("messageScroll"));
    QVERIFY(block && scroll);
    QCOMPARE(block->property("quoteTargetId").toString(), target.id);
    QTRY_VERIFY(block->isVisible() && block->height() > 0);
    scroll->ensureWidgetVisible(block);
    QTRY_VERIFY(QRect(block->mapTo(scroll->viewport(), QPoint()), block->size()).intersects(scroll->viewport()->rect()));
    QTest::mouseClick(block, Qt::LeftButton);
    QTRY_COMPARE(currentImToolCards(window).size(), 36);
    QTRY_VERIFY(currentImToolGroupSummaries(window).first()->property("toolGroupExpanded").toBool());
    QTRY_VERIFY(targetCard() && targetCard()->isVisible());
    QWidget* targetRow = nullptr;
    int highlighted = 0;
    for (auto* row : currentImToolRows(window)) {
        if (!row->property("searchHit").toBool()) continue;
        ++highlighted;
        targetRow = row;
    }
    QCOMPARE(highlighted, 1);
    QVERIFY(targetRow != nullptr);
    QCOMPARE(targetRow->findChild<RemoteIMToolCardWidget*>(), targetCard());
    QTRY_VERIFY(QRect(targetRow->mapTo(scroll->viewport(), QPoint()), targetRow->size()).intersects(scroll->viewport()->rect()));
    QCOMPARE(app.chatState().messageCountWith("peer"), 37);
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("quoted-hidden-member-expanded-and-highlighted")));
}

// 实际标题栏取证与正常 App 使用相同 DPI 配置，避免默认 QtTest 的 96 DPI/1x 图标路径。
static void verifyHistoryScroll(bool continueScrolling);

void MainWindowLayoutTest::longHistoryReusesOffscreenTextWithoutChangingTheAnchor() {
    ScopedNotificationSettings settings;
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>());
    app.addContact("peer", "Owned text");
    for (int i = 0; i < 180; ++i) {
        RemoteIMMessage m;
        m.id = QString::number(i);
        m.fromUserId = "peer";
        m.toUserId = "owner";
        m.createdAtMillis = 1000 + i;
        m.text = QString("owned text %1").arg(i);
        app.chatState().appendMessageForRestore(m);
    }
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    auto* bar = scroll->verticalScrollBar();
    auto rows = [&] { return scroll->widget()->findChildren<QWidget*>("messageRowIncoming"); };
    auto bodies = [&] { return scroll->widget()->findChildren<MarkdownLabel*>("messageMarkdownView"); };
    QTRY_COMPARE(rows().size(), 30);
    for (int page = 2; page <= 5; ++page) {
        bar->setValue(100);
        const QPointF point(scroll->viewport()->rect().center());
        QWheelEvent wheel(point, scroll->viewport()->mapToGlobal(point.toPoint()), QPoint(0, 24), QPoint(0, 24),
                          Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
        QApplication::sendEvent(scroll->viewport(), &wheel);
        QTRY_COMPARE(rows().size(), page * 30);
        QTest::qWait(100);
    }
    const int height = bar->maximum();
    QTRY_VERIFY_WITH_TIMEOUT(bodies().size() < 80, 2500);
    const auto inspect = [&] {
        int visible = 0;
        for (auto* row : rows()) {
            const QRect rect(row->mapTo(scroll->viewport(), QPoint()), row->size());
            if (!scroll->viewport()->rect().intersects(rect)) continue;
            auto* body = row->findChild<MarkdownLabel*>("messageMarkdownView");
            if (!body || !body->isVisible() || body->markdown() != "owned text " + row->property("logicalMessageId").toString())
                return false;
            ++visible;
        }
        return visible > 2;
    };
    bar->setValue(0);
    QTRY_VERIFY(inspect());
    const auto oldBodies = bodies();
    QList<QPointer<MarkdownLabel>> saved;
    for (auto* body : oldBodies) saved.append(body);
    bar->setValue(height);
    QTRY_VERIFY(inspect());
    QTest::qWait(180);
    QVERIFY(bodies().size() < 80);
    QCOMPARE(bar->maximum(), height);
    bar->setValue(0);
    QTRY_VERIFY(inspect());
    QCOMPARE(bar->maximum(), height);
    QVERIFY(std::any_of(saved.begin(), saved.end(), [&](auto body) { return body && bodies().contains(body); }));
    qInfo() << "owned text history rows" << rows().size() << "bodies" << bodies().size();
}

void MainWindowLayoutTest::continuousScrollPreservesWheelStepsAcrossPrepend() {
    verifyHistoryScroll(true);
}

void MainWindowLayoutTest::scrollingNearHistoryPrefetchesWithoutMovingTheReadingAnchorAndCancelsOnSwitch() {
    verifyHistoryScroll(false);
}

static void verifyHistoryScroll(bool continueScrolling) {
    ScopedNotificationSettings settings;
    auto client = std::make_unique<FakeRemoteIMClient>();
    RemoteIMApplication app("owner", std::move(client));
    app.addContact("peer", "Owned history");
    for (int i = 0; i < 120; ++i) {
        RemoteIMMessage message;
        message.id = QStringLiteral("prefetch-%1").arg(i);
        message.fromUserId = "peer";
        message.toUserId = "owner";
        message.text = QStringLiteral("Owned history %1").arg(i);
        message.createdAtMillis = i;
        app.chatState().appendMessageForRestore(message);
    }
    app.selectPeer("peer");
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    auto rows = [&] { return window.findChildren<QWidget*>("messageRowIncoming").size(); };
    QTRY_COMPARE(rows(), 30);
    auto* bar = scroll->verticalScrollBar();
    bar->setValue(qMin(100, bar->maximum()));
    QTest::qWait(100);
    QCOMPARE(rows(), 30);  // 程序定位本身不得偷偷读取更多历史。
    QPointer<QWidget> anchor;
    for (auto* label : window.findChildren<MarkdownLabel*>()) {
        const int y = label->mapTo(scroll->viewport(), QPoint()).y();
        if (label->plainText().startsWith("Owned history") && y > 100 && y < scroll->viewport()->height() - 100) {
            anchor = label;
            break;
        }
    }
    QVERIFY(anchor);
    if (continueScrolling) {
        // A second trackpad step can arrive between the synchronous prepend and
        // its delayed range corrections. Every accepted step must remain visible.
        const QPointF point(scroll->viewport()->rect().center());
        const auto wheel = [&] {
            const int before = bar->value();
            QWheelEvent event(point, scroll->viewport()->mapToGlobal(point.toPoint()), QPoint(0, 24), QPoint(0, 24),
                              Qt::NoButton, Qt::NoModifier, Qt::ScrollUpdate, false);
            QApplication::sendEvent(scroll->viewport(), &event);
            return before - bar->value();
        };
        const int original = anchor->mapTo(scroll->viewport(), QPoint()).y();
        int moved = wheel();
        QVERIFY(moved > 0);
        int steps = 0;
        QTimer input;
        input.setTimerType(Qt::PreciseTimer);
        QObject::connect(&input, &QTimer::timeout, &window, [&] {
            if (rows() <= 30) return;
            moved += wheel();
            if (++steps == 5) input.stop();
        });
        input.start(2);
        QTRY_COMPARE(steps, 5);
        QTRY_COMPARE(rows(), 60);
        QTest::qWait(40);
        QVERIFY(anchor);
        const int actual = anchor->mapTo(scroll->viewport(), QPoint()).y() - original;
        QVERIFY2(qAbs(actual - moved) <= 2, qPrintable(QString("wheel=%1 actual=%2").arg(moved).arg(actual)));
        return;
    }
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("history-before-prefetch")));
    const QPointF point(scroll->viewport()->rect().center());
    QWheelEvent event(point, scroll->viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scroll->viewport(), &event);
    const int afterWheel = anchor->mapTo(scroll->viewport(), QPoint()).y();
    QTRY_VERIFY(rows() > 30);
    QVERIFY(window.findChild<QPushButton*>("loadEarlierButton") == nullptr);
    QTRY_COMPARE(rows(), 60);
    QVERIFY(anchor);
    qInfo() << "history_anchor" << "after_wheel" << afterWheel << "after_prefetch"
            << anchor->mapTo(scroll->viewport(), QPoint()).y() << "bar" << bar->value() << bar->maximum() << "rows"
            << rows();
    QVERIFY(qAbs(anchor->mapTo(scroll->viewport(), QPoint()).y() - afterWheel) <= 2);
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("history-after-prefetch-anchor-retained")));
    QCOMPARE(app.chatState().messageCountWith("peer"), 120);
    app.addContact("other", "Owned other");
    app.chatState().receiveText("other", "Owned other peer");
    bar->setValue(0);
    QWheelEvent next(point, scroll->viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, 120), Qt::NoButton,
                     Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scroll->viewport(), &next);
    QTest::qWait(1);
    app.selectPeer("other");
    QTest::qWait(150);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("other"));
    QCOMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), 1);
    for (auto* label : window.findChildren<MarkdownLabel*>()) QVERIFY(!label->plainText().startsWith("Owned history"));
}

void MainWindowLayoutTest::streamingToolRunKeepsMountedCardsBounded() {
    ScopedNotificationSettings settings;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", "Owned stream");
    app.selectPeer("peer");
    MainWindow window(app);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    for (int i = 0; i < 67; ++i) {
        const QString id = QStringLiteral("owned-tool-%1").arg(i);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id);
    }
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 67);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    auto* header = currentImToolGroupSummaries(window).first();
    QTRY_COMPARE(header->property("toolGroupCount").toInt(), 67);
    QVERIFY(currentImToolCards(window).size() <= 6);
    header->click();
    QTRY_COMPARE(currentImToolCards(window).size(), 67);
    const auto originals = app.chatState().messagesWith("peer");
    const auto cards = currentImToolCards(window);
    for (int i = 0; i < 67; ++i) QCOMPARE(cards[i]->id(), originals[i].id);
}

void MainWindowLayoutTest::foldedToolHistoryPrefetchesEarlierContext() {
    ScopedNotificationSettings settings;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    app.addContact("peer", "Owned folded history");
    app.addContact("other", "Other");
    app.selectPeer("peer");
    for (int i = 0; i < 60; ++i) {
        RemoteIMMessage message;
        message.id = QStringLiteral("context-%1").arg(i);
        message.fromUserId = "peer";
        message.toUserId = "owner";
        message.text = QStringLiteral("Owned earlier context %1").arg(i);
        message.createdAtMillis = i;
        app.chatState().appendMessageForRestore(message);
    }
    for (int i = 0; i < 100; ++i) {
        const QString id = QStringLiteral("prefetch-call-%1").arg(i);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_completed", id, 1), id + "-done");
    }
    // The production tool reducer publishes asynchronously. Freeze the full
    // local fixture before opening its render window, not midway through live
    // inserts (which legitimately create more than the initial 30 rows).
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), 160);
    for (int i = 0; i < 5; ++i) {
        RemoteIMMessage message;
        message.id = QStringLiteral("tail-%1").arg(i);
        message.fromUserId = "peer";
        message.toUserId = "owner";
        message.text = QStringLiteral("Owned recent %1").arg(i);
        message.createdAtMillis = QDateTime::currentMSecsSinceEpoch() + 100000 + i;
        app.chatState().appendMessageForRestore(message);
    }
    MainWindow window(app);
    window.resize(1100, 760);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // A folded tail cannot spend the whole viewport budget on hidden rows.
    // Wait for real local context before injecting any history gesture. The
    // first 30 slots include 24 earlier texts, one group and five recent texts.
    const auto hasContext = [&] {
        for (auto* label : window.findChildren<MarkdownLabel*>("messageMarkdownView"))
            if (label->markdown().startsWith("Owned earlier context")) return true;
        return false;
    };
    QTRY_VERIFY(hasContext());
    QTRY_COMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), 30);
    QCOMPARE(currentImToolCards(window).size(), 1);
    QCOMPARE(currentImToolGroupSummaries(window).first()->property("toolGroupCount").toInt(), 100);
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    QVERIFY(window.findChild<QPushButton*>("loadEarlierButton") == nullptr);
    scroll->verticalScrollBar()->setValue(0);
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("folded-history-before-prefetch")));
    const QPointF point(scroll->viewport()->rect().center());
    QWheelEvent wheel(point, scroll->viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scroll->viewport(), &wheel);
    QTRY_COMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), 60);
    QCOMPARE(currentImToolCards(window).size(), 1);
    QCOMPARE(app.chatState().messageCountWith("peer"), 165);
    QTRY_COMPARE(currentImToolGroupSummaries(window).size(), 1);
    QVERIFY(!currentImToolGroupSummaries(window).first()->property("toolGroupExpanded").toBool());
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("folded-history-after-prefetch")));
    currentImToolGroupSummaries(window).first()->click();
    QTRY_COMPARE(currentImToolCards(window).size(), 100);
    QCOMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), 159);
    currentImToolGroupSummaries(window).first()->click();
    app.selectPeer("other");
    app.chatState().receiveText("other", "Owned other peer");
    QTest::qWait(150);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("other"));
    for (auto* label : window.findChildren<MarkdownLabel*>())
        QVERIFY(!label->plainText().startsWith("Owned earlier context"));
}


// The visible row budget is different from the raw-message budget: a run of
// tool messages can paint only one compact summary. Observe the actual entry
// before injecting the single older-history gesture used in the field report.
void MainWindowLayoutTest::foldedTailEntryReadsWithoutWheel_data() {
    QTest::addColumn<int>("tools");
    QTest::addColumn<bool>("latePage");
    QTest::addColumn<bool>("includeBody");
    QTest::newRow("four-tools-long-body") << 4 << false << true;
    QTest::newRow("hundred-tools-one-summary") << 100 << false << true;
    QTest::newRow("four-tools-delayed-local-page") << 4 << true << true;
    QTest::newRow("pure-folded-tail-keeps-hidden-budget") << 100 << false << false;
}
void MainWindowLayoutTest::foldedTailEntryReadsWithoutWheel() {
    QFETCH(int, tools);
    QFETCH(bool, latePage);
    QFETCH(bool, includeBody);
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont fonts;
    QTemporaryDir directory;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client),
        std::make_unique<LocalMessageDatabase>(directory.filePath("entry.db")));
    app.connectToService(123456, "owned-test-signature");
    QTRY_VERIFY(app.connectionReady());
    RemoteIMMessage context;
    context.id = "owned-entry-body";
    context.fromUserId = "peer";
    context.toUserId = "owner";
    context.createdAtMillis = 1;
    context.text = QStringLiteral("OWNED_ENTRY_BODY\n\n") +
        QStringLiteral("这段已存在的正文，进入消息页后应直接可读，不需要再次滚动。**文字**与 `code`。\n\n").repeated(18);
    QSemaphore entered, release;
    bool held = false;
    const auto releaseReader = qScopeGuard([&] {
        if (held) release.release();
        for (auto* pool : app.findChildren<QThreadPool*>()) pool->waitForDone();
    });
    if (latePage) {
        QTRY_VERIFY(app.findChildren<QFutureWatcherBase*>().isEmpty());
        LocalMessageDatabase seed(directory.filePath("entry.db"));
        QVERIFY(seed.persistMessageMetadata(context, "peer").ok);
        auto* readerPool = app.findChild<QThreadPool*>();
        QVERIFY(readerPool && readerPool->objectName() != "messagePersistencePool");
        readerPool->setMaxThreadCount(1);
        held = true;
        readerPool->start([&] { entered.release(); release.acquire(); });
        QVERIFY(entered.tryAcquire(1, 2000));
    }
    app.addContact("peer", "Owned folded entry");
    app.selectPeer("peer");
    if (!latePage && includeBody) app.chatState().appendMessageForRestore(context);
    for (int i = 0; i < tools; ++i) {
        const QString id = QStringLiteral("entry-call-%1").arg(i);
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_started", id, 0), id + "-start");
        deliverImToolGroupFixture(fake, imToolGroupFixtureEvent("tool_completed", id, 1), id + "-done");
    }
    QTRY_COMPARE(app.chatState().messageCountWith("peer"), tools + (!latePage && includeBody ? 1 : 0));
    class EntryPaints final : public QObject {
    public:
        int bodyPaints = 0;
        QWidget* owner = nullptr;
        bool eventFilter(QObject* object, QEvent* event) override {
            auto* body = qobject_cast<MarkdownLabel*>(object);
            if (event->type() == QEvent::Paint && body && owner && owner->isAncestorOf(body) &&
                body->markdown().startsWith("OWNED_ENTRY_BODY")) ++bodyPaints;
            return false;
        }
    } paints;
    MainWindow window(app);
    QCOMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(),
             qMin(6, tools + (!latePage && includeBody ? 1 : 0)));
    paints.owner = &window;
    qApp->installEventFilter(&paints);
    const auto removeObserver = qScopeGuard([&] { qApp->removeEventFilter(&paints); });
    window.resize(1512, 982);
    QElapsedTimer entryTime;
    entryTime.start();
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    QTest::qWait(100);
    if (latePage) {
        QCOMPARE(app.chatState().messageCountWith("peer"), tools);
        release.release();
        held = false;
        QTRY_COMPARE(app.chatState().messageCountWith("peer"), tools + 1);
    }
    QTest::qWait(500); // all initial six-row batches settle; no scroll/repaint injection
    const auto body = [&]() -> MarkdownLabel* {
        for (auto* label : window.findChildren<MarkdownLabel*>("messageMarkdownView"))
            if (label->markdown().startsWith("OWNED_ENTRY_BODY")) return label;
        return nullptr;
    };
    if (!includeBody) {
        QCOMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), 6);
        QCOMPARE(currentImToolGroupSummaries(window).size(), 1);
        QCOMPARE(currentImToolGroupSummaries(window).first()->property("toolGroupCount").toInt(), tools);
        QVERIFY(!body());
        return; // No earlier text exists: do not construct all hidden tool widgets.
    }
    // Observe the bounded asynchronous presentation without adding a scroll or
    // repaint. A raw page with many collapsed cards may need several frames.
    QElapsedTimer fillWait;
    fillWait.start();
    while ((!body() || paints.bodyPaints == 0) && fillWait.elapsed() < 2000) QTest::qWait(20);
    const bool mountedBefore = body();
    const int paintsBefore = paints.bodyPaints;
    const QRect beforeRect = body() ? QRect(body()->mapTo(scroll->viewport(), QPoint()), body()->size()) : QRect();
    const bool visibleBefore = beforeRect.intersects(scroll->viewport()->rect());
    qInfo() << "entry_before_wheel" << "readyMs" << entryTime.elapsed() << "raw" << app.chatState().messageCountWith("peer")
            << "rows" << window.findChildren<QWidget*>("messageRowIncoming").size()
            << "groups" << currentImToolGroupSummaries(window).size()
            << "mounted" << mountedBefore << "paintCount" << paintsBefore << "bodyRect" << beforeRect
            << "viewport" << scroll->viewport()->size() << "range/value"
            << scroll->verticalScrollBar()->maximum() << scroll->verticalScrollBar()->value();
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("entry-before-") + QTest::currentDataTag()));
    const QPointF point(scroll->viewport()->rect().center());
    QWheelEvent wheel(point, scroll->viewport()->mapToGlobal(point.toPoint()), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(scroll->viewport(), &wheel);
    QTRY_VERIFY(body());
    QTRY_VERIFY(paints.bodyPaints > 0);
    qInfo() << "entry_after_wheel" << "raw" << app.chatState().messageCountWith("peer")
            << "rows" << window.findChildren<QWidget*>("messageRowIncoming").size()
            << "mounted" << bool(body()) << "paintCount" << paints.bodyPaints
            << "range/value" << scroll->verticalScrollBar()->maximum() << scroll->verticalScrollBar()->value();
    QVERIFY(captureImToolGroupFixture(window, QStringLiteral("entry-after-") + QTest::currentDataTag()));
    QVERIFY2(mountedBefore, "The already-loaded context was absent until an older-history wheel");
    QVERIFY2(visibleBefore && paintsBefore > 0, "Entering must expose and paint context without a wheel");
}

// Sample geometry on actual viewport paints: an eventual final scroll value alone
// misses the visible jumps while six-row history batches are being laid out.
void MainWindowLayoutTest::peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill_data() {
    QTest::addColumn<bool>("photos");
    QTest::newRow("text") << false;
    QTest::newRow("image-history") << true;
}

void MainWindowLayoutTest::peerSwitchKeepsTheLatestMessageStableDuringDeferredHistoryFill() {
    QFETCH(bool, photos);
    QTemporaryDir folder;
    QVERIFY(folder.isValid());
    QImage pixels(1600, 1000, QImage::Format_RGB32);
    pixels.fill(QColor("#286fce"));
    ScopedNotificationSettings settings;
    ScopedMessageHeaderFont fonts;
    auto client = std::make_unique<FakeRemoteIMClient>();
    auto* fake = client.get();
    RemoteIMApplication app("owner", std::move(client));
    for (const QString& peer : {QStringLiteral("a"), QStringLiteral("b")}) {
        app.addContact(peer, "Owned " + peer);
        for (int i = 0; i < 80; ++i) {
            RemoteIMMessage message;
            message.id = QStringLiteral("owned-%1-%2").arg(peer).arg(i);
            message.fromUserId = peer;
            message.toUserId = "owner";
            message.text = QStringLiteral("Owned %1 %2\n\n").arg(peer).arg(i) +
                QStringLiteral("长正文用于检查切换好友时的原生排版和滚动稳定性。**中文加粗**与 `code`。\n\n").repeated(i % 4 + 1);
            // One visible photo and several earlier photos complete at
            // different times as the history batches are prepended.
            if (photos && i >= 51 && i % 4 == 2) {
                const auto path = folder.filePath(message.id + ".png");
                QVERIFY(pixels.save(path));
                message.text = "Owned screenshot";
                message.direction = RemoteIMMessageDirection::Outgoing;
                message.fromUserId = "owner";
                message.toUserId = peer;
                message.hasImage = true;
                message.image = {path, 0, 0, QFileInfo(path).size()};
            }
            message.createdAtMillis = i;
            app.chatState().appendMessageForRestore(message);
        }
    }
    app.selectPeer("a");
    MainWindow window(app);
    window.resize(1300, 850);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto* scroll = window.findChild<QScrollArea*>("messageScroll");
    QVERIFY(scroll);
    QTest::qWait(300);
    auto* contacts = window.findChild<QListWidget*>("conversationList");
    QVERIFY(contacts);
    const QString captureDir = qEnvironmentVariable("MAICHAT_IM_SWITCH_CAPTURE_DIR");
    if (!captureDir.isEmpty()) QVERIFY(QDir().mkpath(captureDir));
    int frame = 0;
    class PaintObserver final : public QObject {
    public:
        std::function<void()> sample;
        bool eventFilter(QObject*, QEvent* event) override {
            if (event->type() == QEvent::Paint && sample) sample();
            return false;
        }
    } observer;
    scroll->viewport()->installEventFilter(&observer);
    scroll->widget()->installEventFilter(&observer);
    for (const QString& peer : {QStringLiteral("b"), QStringLiteral("a"), QStringLiteral("b")}) {
        QList<int> bottoms;
        QList<QRect> photoRects;
        bool decoded = false;
        QPointer<MarkdownLabel> latest;
        observer.sample = [&] {
            if (!latest) {
                for (auto* label : window.findChildren<MarkdownLabel*>())
                    if (label->plainText().startsWith(QStringLiteral("Owned %1 79").arg(peer))) latest = label;
            }
            if (photos) {
                for (auto* image : window.findChildren<QLabel*>("messageImageLabel")) {
                    if (!image->isVisible()) continue;
                    const QRect rect(image->mapTo(scroll->viewport(), QPoint()), image->size());
                    if (!scroll->viewport()->rect().contains(rect.center())) continue;
                    photoRects.append(rect);
                    decoded |= !image->pixmap().isNull();
                }
            }
            if (latest) bottoms.append(latest->mapTo(scroll->viewport(), QPoint(0, latest->height())).y());
        };
        app.selectPeer(peer);
        QCOMPARE(app.chatState().selectedPeerId(), peer);
        for (int step = 0; step < 22; ++step) {
            QTest::qWait(16);
            if (!captureDir.isEmpty()) {
                // Only capture this fixture, even when another window overlaps it.
                const QPixmap pixels = window.grab();
                QVERIFY(pixels.save(QDir(captureDir).filePath(QStringLiteral("frame-%1.png").arg(frame++, 3, 10, QLatin1Char('0')))));
            }
        }
        observer.sample = {};
        QVERIFY(bottoms.size() >= 2);
        const auto limits = std::minmax_element(bottoms.begin(), bottoms.end());
        qInfo() << "owned_peer_paint_bottoms" << peer << bottoms;
        if (photos) {
            QVERIFY(decoded);
            QVERIFY(!photoRects.isEmpty());
            qInfo() << "photo_size" << window.devicePixelRatioF() << photoRects.first() << photoRects.size();
            for (const auto& rect : photoRects) QCOMPARE(rect, photoRects.first());
        }
        QVERIFY2(*limits.second - *limits.first <= 2,
                 qPrintable(QStringLiteral("Latest message moved %1 px across viewport paints").arg(*limits.second - *limits.first)));
    }
    scroll->viewport()->removeEventFilter(&observer);
    scroll->widget()->removeEventFilter(&observer);
    // A stale A batch must not resume after A→B→A before its 30ms delay.
    app.selectPeer("a"); app.selectPeer("b"); app.selectPeer("a");
    QTest::qWait(250);
    QCOMPARE(app.chatState().selectedPeerId(), QStringLiteral("a"));
    QCOMPARE(window.findChildren<QWidget*>("messageRowIncoming").size(), photos ? 23 : 30);
    QCOMPARE(window.findChildren<QWidget*>("messageRowOutgoing").size(), photos ? 7 : 0);
    // Once the reader leaves the tail, incoming content must not pull them back.
    auto* bar = scroll->verticalScrollBar();
    bar->setValue(bar->maximum() - 160);
    const int before = bar->value();
    fake->emitIncomingText("a", QStringLiteral("Owned new message while reading history"));
    QTest::qWait(150);
    QCOMPARE(app.chatState().messageCountWith("a"), 81);
    QVERIFY(qAbs(bar->value() - before) <= 2);
}

void MainWindowLayoutTest::attachmentTimestampsStayInsideAndLocalVideoRepairsAnOldPlaceholder() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString video = QFINDTESTDATA("fixtures/video-lifecycle.mp4");
    QVERIFY(!video.isEmpty());
    const QString image = directory.filePath("owned.png");
    QImage pixels(160, 90, QImage::Format_RGB32);
    pixels.fill(Qt::red);
    QVERIFY(pixels.save(image));
    const QString cover = directory.filePath("old-placeholder.png");
    pixels.fill(QColor(0x11, 0x18, 0x27));
    QVERIFY(pixels.save(cover));
    const QString file = directory.filePath("owned.txt");
    QFile text(file); QVERIFY(text.open(QIODevice::WriteOnly)); text.write("Owned attachment"); text.close();
    RemoteIMApplication app("owner", std::make_unique<FakeRemoteIMClient>());
    app.addContact("peer", "Owned media");
    app.selectPeer("peer");
    for (int kind = 0; kind < 3; ++kind) {
        RemoteIMMessage message;
        message.id = QStringLiteral("owned-media-%1").arg(kind);
        message.fromUserId = "owner"; message.toUserId = "peer";
        message.direction = RemoteIMMessageDirection::Outgoing;
        message.status = RemoteIMMessageStatus::Sent;
        message.createdAtMillis = QDateTime::currentMSecsSinceEpoch();
        message.text = QStringLiteral("Owned caption %1").arg(kind);
        message.hasImage = kind == 0; message.hasVideo = kind == 1; message.hasFile = kind == 2;
        message.image.localPath = image;
        message.video.localPath = video; message.video.coverPath = cover;
        message.file.localPath = file; message.file.fileName = "owned.txt";
        app.chatState().appendMessageForRestore(message);
    }
    MainWindow window(app);
    class AttachmentPaintObserver final : public QObject {
    public:
        QHash<QString, QList<bool>> contained;
        bool eventFilter(QObject* object, QEvent* event) override {
            if (event->type() == QEvent::Paint) {
                auto* media = qobject_cast<QWidget*>(object);
                QWidget* bubble = media ? media->parentWidget() : nullptr;
                if (bubble) contained[media->objectName()].append(bubble->rect().contains(
                    QRect(media->mapTo(bubble, QPoint()), media->size())));
            }
            return false;
        }
    } paintObserver;
    for (const char* name : {"messageImageLabel", "messageVideoButton", "messageFileButton"})
        for (QWidget* media : window.findChildren<QWidget*>(QString::fromLatin1(name)))
            media->installEventFilter(&paintObserver);
    window.resize(1300, 1000); window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto bubbles = window.findChildren<QWidget*>("messageBubbleOutgoing");
    QCOMPARE(bubbles.size(), 3);
    for (QWidget* bubble : bubbles) {
        // A timestamp can remain technically inside a collapsed bubble while the
        // attachment is clipped outside it. Verify the visible content as well.
        QWidget* attachment = bubble->findChild<QWidget*>("messageImageLabel");
        if (!attachment) attachment = bubble->findChild<QWidget*>("messageVideoButton");
        if (!attachment) attachment = bubble->findChild<QWidget*>("messageFileButton");
        QVERIFY(attachment);
        qInfo() << "owned_attachment_geometry" << attachment->objectName()
                << "bubble" << bubble->geometry() << "hint" << bubble->sizeHint()
                << "minimumHint" << bubble->minimumSizeHint()
                << "maximum" << bubble->maximumSize() << "media" << attachment->geometry();
        QTRY_VERIFY(bubble->rect().contains(QRect(attachment->mapTo(bubble, QPoint()), attachment->size())));
        auto* date = bubble->findChild<QLabel*>("messageTimeLabel");
        if (attachment->objectName() == "messageVideoButton") {
            QVERIFY(date);
            QCOMPARE(date->parentWidget(), bubble);
            QVERIFY(bubble->rect().contains(QRect(date->mapTo(bubble, QPoint()), date->size())));
        } else {
            QVERIFY(!date);
            auto* caption = bubble->findChild<MarkdownLabel*>("messageMarkdownView");
            QVERIFY(caption);
            QVERIFY(caption->plainText().endsWith(caption->property("messageTimestamp").toString()));
            QVERIFY(bubble->rect().contains(QRect(caption->mapTo(bubble, QPoint()), caption->size())));
        }
    }
    auto* button = window.findChild<QPushButton*>("messageVideoButton");
    QVERIFY(button);
    QTRY_VERIFY(button->icon().pixmap(button->iconSize()).toImage().pixelColor(5, 5).blue() > 180);
    for (const char* name : {"messageImageLabel", "messageVideoButton", "messageFileButton"}) {
        const QString key = QString::fromLatin1(name);
        QTRY_VERIFY(!paintObserver.contained.value(key).isEmpty());
        qInfo() << "owned_attachment_actual_paints_contained" << key << paintObserver.contained.value(key);
        QVERIFY(!paintObserver.contained.value(key).contains(false));
    }
    const QString capture = qEnvironmentVariable("MAICHAT_VIDEO_COVER_CAPTURE_DIR");
    if (!capture.isEmpty()) {
        QVERIFY(QDir().mkpath(capture));
        QVERIFY(window.grab().save(QDir(capture).filePath("attachments-with-internal-time.png")));
    }
}

int main(int argc, char* argv[]) {
    if (argc >= 2 && std::string(argv[1]) == "acp") {
        if ((argc != 3 && argc != 4) || std::string(argv[2]) != "--process-per-session") return 3;
        return acpFixture(argc == 4 ? argv[3] : "");
    }
    // Simulate only the documented CLI exit codes. No browser or account.
    if (argc >= 2 && std::string(argv[1]) == "login") {
        const auto dir = qEnvironmentVariable("MAICHAT_AGY_AUTH_FIXTURE");
        if (dir.isEmpty()) return 2;
        if (argc == 3 && std::string(argv[2]) == "--status")
            return QFile::exists(dir + "/signed-in") ? 0 : 1;
        if (argc != 2) return 2;
        const auto mode = qgetenv("MAICHAT_AGY_LOGIN_RESULT");
        if (mode == "wait") QThread::sleep(15);
        if (mode == "ok") return QFile(dir + "/signed-in").open(QIODevice::WriteOnly) ? 0 : 2;
        return 1;
    }
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::PassThrough);
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
#endif
    QApplication application(argc, argv);
    // Exercise the same native-control palette and Fusion style as the App.
    UiPalette::apply(application);
    MainWindowLayoutTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "MainWindowLayoutTest.moc"
