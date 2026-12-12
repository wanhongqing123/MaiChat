// 文件作用：桌面端共用界面；MainWindow 负责窗口呈现、输入处理和状态反馈，本文件给出其声明。
// 类型关系：MainWindow final : public QMainWindow；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 MainWindow 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：app/RemoteIMApplication.h、diagnostics/RemoteDiagnosticsController.h、model/MessageNotification.h、
// remote/RemoteDesktopController.h；实现与这些接口协作。
#pragma once

#include "ui/ConversationMessageView.h"
#include "MaiCodexCredentialBridge.h"

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMutex>
#include <QPair>
#include <QPoint>
#include <QPointer>
#include <QPushButton>
#include <QRect>
#include <QScrollArea>
#include <QStackedWidget>
#include <QTextEdit>
#include <QTextDocumentFragment>
#include <QVBoxLayout>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

#include "app/RemoteIMApplication.h"
#include "auth/DesktopVideoCircleAccess.h"
#include "auth/DesktopAuthClient.h"
#include "diagnostics/RemoteDiagnosticsController.h"
#include "model/MessageNotification.h"
#include "remote/RemoteDesktopController.h"
#include "remote/RemoteDesktopSettings.h"
#include "ui/RemoteInputCapture.h"
#include "MaiSessionStore.h"

class SharingIndicatorBar;
class AgentController;
class MaiToolRegistry;
class AgentChatPanel;
class AgentToolGroupWidget;
class AgentSessionList;
class DesktopCodexBackend;
class MaiSharedToolService;
class ConversationSourceView;
class DesktopSessionSyncCoordinator;
class DesktopSessionImBridge;
class DesktopScreenCaptureControl;
class RemoteAgentPanel;
class RemoteDesktopViewPanel;
class QButtonGroup;
class QCheckBox;
class QDialog;
class QCloseEvent;
class QMimeData;
class QMenu;
class QResizeEvent;
class QShowEvent;
class QSplitter;
class QSplitterHandle;
class QLineEdit;
class QHBoxLayout;
class QListWidgetItem;
class QSystemTrayIcon;
class QTimer;
class QImage;
class QPixmap;
class ImagePreviewDialog;
class VideoCircleDialog;
class CloudDriveDialog;
class DesktopPasswordChangeRequests;
struct MaiCloudVod;

class ConversationHistoryTrigger;

class MainWindow final : public QMainWindow {
public:
    using FriendQrCompletion = std::function<void(const QString&, const QByteArray&, const QString&)>;
    explicit MainWindow(RemoteIMApplication& app, QWidget* parent = nullptr);
    // 普通宿主可共用进程采集控制器；借用的控制器必须比窗口活得更久。
    MainWindow(RemoteIMApplication& app, DesktopScreenCaptureControl& captureControl,
               QWidget* parent = nullptr);
    MainWindow(RemoteIMApplication& app, int imSdkAppId,
               QWidget* parent = nullptr);
    MainWindow(RemoteIMApplication& app, int imSdkAppId,
               std::function<QString()> arkApiKeyProvider,
               std::function<QPair<QString, QString>()> wanCredentialsProvider,
               QWidget* parent = nullptr,
               DesktopScreenCaptureControl* captureControl = nullptr,
               std::unique_ptr<MaiSessionStore> preparedStore = nullptr,
               std::function<QPair<QString, QString>()> initialMediaAccess = {},
               std::function<DesktopVideoCircleAccess()> initialVideoAccess = {});
    ~MainWindow() override;

    // 开始回复某条消息：右键菜单调它，测试也直接调它。
    void beginReplyTo(const RemoteIMMessage& message);

    // GUI 线程的普通文件预览/另存为入口；IM 和 AI 文件卡片复用同一实现。
    // 调用方须先核当前账号/工作区及 localPath；不发送或自动执行文件。
    void openFilePreview(const RemoteIMFileAttachment& attachment);

    // Host-only actions shared by ordinary IM and the two Creator adapters.
    // prepare completes once on the GUI thread, after any source-worker I/O.
    // Source-owned reply/quote/permission/tool callbacks remain unchanged.
    void bindConversationHostActions(
        ConversationMessageView* row, ConversationMessageView::Actions sourceActions,
        ConversationMessageView::ForwardPreparer prepare);


    // 通知点击统一入口：定位会话并唤起窗口，保留最大化/全屏状态。
    void openConversationFromNotification(const QString& peerId);
    // 会话失效时先把远程桌面 stop 信令交给 IM，再由调用方登出 IM SDK。
    void prepareForAccountDisconnect(std::function<void()> completion);
    void finishAccountDisconnect();
    void setLogoutHandler(std::function<void()> handler);
    using RemoteDesktopCredentialCompletion =
        std::function<void(const QString &, const QString &, qint64)>;
    using RemoteDesktopCredentialProvider =
        std::function<void(const QString &, RemoteDesktopCredentialCompletion)>;
    void setRemoteDesktopCredentialProvider(RemoteDesktopCredentialProvider provider);
    // 账号服务下发的 GLM/DeepSeek Key 只存在当前窗口进程内，切换账号时清空。
    void setAccountModelKeys(QHash<QString, QString> keys, const QString& error = {});
    void setAccountModelKeysResult(const DesktopAuthClient::AccountModelKeysResult& result);
    DesktopAuthClient::AccountModelKeyProvider accountModelKeyProvider() const;
    void setAccountModelCredentialAcquirer(DesktopAuthClient::AccountModelCredentialAcquirer acquirer,
        DesktopAuthClient::AccountModelCredentialAcquirer refresh = {});
    // Builds only an adapter over this window's ONE account model service.
    // Captures the installed login/service lifetime. Replacing or clearing
    // callbacks revokes old bridges; key rotation within that service stays live.
    // Returns null before a host service is installed.
    // Caller retains it through native shutdown; construction performs no I/O.
    std::shared_ptr<MaiCodexCredentialBridge> createCodexCredentialBridge(
        const QString& provider, quint64 generation) const;
    void setModelKeyRefreshHandler(std::function<void()> handler);
    void setMediaServiceAccessProvider(std::function<QPair<QString, QString>()> provider);
    void setVideoCircleAccessProvider(std::function<DesktopVideoCircleAccess()> provider);
    void setFriendQrProvider(std::function<void(FriendQrCompletion)> provider);
    void setMaiChatAccountIdProvider(std::function<QString()> provider);
    void setMaiChatNicknameProvider(std::function<QString()> provider);
    void setMaiChatNicknameUpdater(
        std::function<void(const QString&, RemoteIMCompletion)> updater);
    // Settings 与 Agent 共用本地表单；setter 只调用普通鉴权 API，不经过工具协议。
    void setMaiChatPasswordSetter(
        std::function<void(const QString&, std::function<void(const QString&)>)> setter,
        std::function<QString()> sessionIdentity);
    AgentController* activeAgentController() const { return agentController_; }
    // Main-thread setup for both the production registrar and ordinary hosts.
    // Pins the configured/current account and this controller generation.
    void registerSessionImBindingTool(MaiToolRegistry& registry);
    void setSessionSyncCoordinator(DesktopSessionSyncCoordinator* coordinator);
    // IM、创作中心和视频圈共用独立顶层窗口，不改变原页面布局与会话状态。
    bool openVideoWindow(const QString& path, const QStringList& playlist = {},
                         int64_t startPositionUs = 0);
    // 云盘界面与云盘工具复用独立窗口；换账号即关闭，点播源由播放器持有至退出。
    bool openCloudVideo(const QString& name, std::shared_ptr<MaiCloudVod> source);

    // 把 IM 收/发的文件附件从本地缓存拷贝到 targetPath（存在则覆盖）。
    // 纯文件操作、不弹 UI，供右键「保存到本地」与单测复用；失败时经
    // errorMessage 返回原因。
    static bool copyAttachmentToPath(const RemoteIMFileAttachment& attachment,
                                     const QString& targetPath,
                                     QString* errorMessage = nullptr);

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void showEvent(QShowEvent* event) override;
#ifdef Q_OS_WIN
    bool nativeEvent(const QByteArray& eventType, void* message, qintptr* result) override;
#endif

private:
    void updateWindowChromeBackground(bool active);
    // 外框只覆盖客户区的最外一像素，不占布局；柔和阴影交给系统合成器。
    void updateWindowBoundary();
    // Windows 窗口控制固定在独立顶部标题栏，与业务页标题及滚动区域分开。
    void updateWindowCaptionControls();
    void toggleWindowMaximized();
    void wireRemoteAgentPanel();
    void buildUi();
    void applyStyle();
    void bindSignals();
    void refresh();
    void refreshSelectedConversation();
    void refreshContacts();
    void refreshContactDirectory();
    void refreshContactProfile();
    QList<RemoteIMContact> acceptedContacts() const;
    // 通讯录分组：表头和联系人共用 contactsList_，表头是一种特殊行。
    QListWidgetItem* makeContactItem(const RemoteIMContact& contact);
    void appendContactGroupSection(const QString& groupName,
                                   const QList<RemoteIMContact>& members);
    void toggleContactGroupCollapsed(const QString& groupName);
    void openForwardDialog(const RemoteIMMessage& message, const std::function<bool()>& current);
    void renameContactGroup(const QString& groupName);
    void deleteContactGroup(const QString& groupName);
    void appendMoveToGroupMenu(QMenu& menu, const QString& userId, const QString& currentGroup);
    void showContactGroupContextMenu(QListWidget* list, QListWidgetItem* item, const QPoint& pos);
    void refreshSettings();
    void refreshMessages();
    void syncComposerPeer(const QString& peerId);
    void rebuildMessageList(const QString& peerId, const QList<RemoteIMMessage>& messages);
    void applyIncrementalMessageUpdate(const QList<RemoteIMMessage>& messages);
    // 渲染窗口（只画尾部一批，更早的由「加载更早」分批补；见 cpp 里的成本记录）。
    void prependRenderWindow(const QList<RemoteIMMessage>& messages, int newHeadIndex, bool keepViewport);
    // Finish the local presentation after entry/late page publication, in small
    // batches; never read SDK history or outrun a newer user scroll.
    void scheduleMessageWindowFill(int delayMs = 0);
    bool ensureMessageRendered(const QString& messageId);
    QJsonObject cachedImToolCardData(const RemoteIMMessage& message);
    void reconcileImToolGroups(const QList<RemoteIMMessage>& messages);
    void applyImToolGroupVisibility();
    void setImToolGroupExpanded(const QString& key, bool expanded);
    void expandImToolGroupForMessage(const QString& messageId);
    void requestEarlierMessages();
    void cancelEarlierMessages();
    void continueEarlierMessages(const QString& peerId, quint64 generation, int pages, const QString& targetId);
    void updateActivityBubble();
    void scrollMessagesToBottom();
    void applyConversationFilter();
    void applyContactFilter();
    // 搜索按页分工：消息页搜消息（顺带把有命中的会话留在左列），
    // 通讯录页搜联系人。Ctrl+F 聚焦当前页的那个框，Esc 清空/收起结果面板。
    void focusPageSearch();
    void focusGlobalSearch();
    void refreshGlobalSearchResults();
    void openGlobalSearchResult(QListWidgetItem* item);
    void closeGlobalSearchResults();
    void layoutGlobalSearchResults();
    // 搜索状态下点左列会话时，落到该会话里最贴切的那条命中。
    // 排序规则与结果面板一致（先分数、后时间），否则同一次搜索里两个入口会跳到不同消息。
    QString bestSearchHitId(const QString& peerId, const QString& needle) const;
    void highlightMessage(const QString& messageId);
    void clearMessageSearchHighlight();
    void showMessagesPage();
    // ---- 新消息系统通知 ----
    void setUpMessageNotifications();
    void handleIncomingMessageForNotification(const QString& peerId, const RemoteIMMessage& message);
    void updateDoNotDisturbPreference(bool enabled);
    // MaiChat 正在前台且未最小化时不弹系统通知；失焦或最小化才需要提醒。
    bool appIsForegroundVisible() const;
    void showContactsPage();
    void showProfilePage();
    void showSettingsPage();
    void showRemotePage();
    void showCloudDrivePage();
    void showAgentPage();
    void rebuildAgentPage();
    void ensureCodexBackend(bool createSession, const QString& model = {});
    void chooseNewCodexModel();
    void positionSessionBindingEntry();
    void openSessionBindingDialog();
    void refreshSessionBinding();
    void saveSessionBindings();
    void restoreSessionBindings();
    QString sessionBindingSettingsKey();
    void probeVideoCircleAvailability();
    void probeCloudDriveAvailability();
    void openVideoCircle(const QString& completedCardJson = {}, const QString& sourcePath = {});
    void openCloudDrive(const QString& suggestedVideo = {});
    void requestAgentModelChange(const QString& model);
    void syncNavigationSelection();
    void updateNavigationSelection(QPushButton* selectedButton);
    void openAddContactDialog();
    void openFriendRequestsDialog();
    void openCreateGroupDialog();
    void openGroupConversation(const QString& groupId);
    void refreshGroupConversation();
    struct GroupAnchor {
        QString id;
        int top = 0;
    };
    GroupAnchor groupViewportAnchor() const;
    QWidget* createGroupMessageRow(const RemoteIMGroupMessage& message);
    void requestEarlierGroupMessages();
    void cancelEarlierGroupMessages();
    // 处理消息框里的 Ctrl+V：把剪贴板里的图片/文件作为内联对象插入到输入框中（不立即发送），
    // 返回 true 表示已消费；否则返回 false 交给 QTextEdit 默认粘贴文本。
    bool handleComposerPaste();
    // 粘贴与拖拽共用的 mime 路由：本地文件 URL → 内联附件，图像数据 → 内联图片。
    // 返回 true 表示已消费；false 交给 QTextEdit 默认处理（插入文本）。
    // 拖拽必须走这里：QTextEdit 默认会把 file:/// URL 当成纯文本插进输入框，
    // 于是「拖一个文件进来」变成发出一行路径字符串，附件根本没产生。
    bool insertComposerMimeData(const QMimeData* mime);
    void insertComposerImage(const QImage& image);
    // 本地图片文件：按原文件路径内联，发送时直接发原图，不做 PNG 重编码。
    void insertComposerImageFile(const QString& localPath);
    void insertComposerFile(const QString& localPath);
    void insertComposerVideo(const QString& localPath);
    // 文件/视频在输入框里都用一枚「卡片」缩略图表示。两者只差图标和资源名前缀，
    // 画法共用这一处。
    void insertComposerChip(const QString& localPath, const QString& icon, const QString& resourcePrefix);
    // 输入框里一枚内联附件：kind 决定发送时走哪条 IM 通道，path 为本地原文件路径。
    struct ComposerAttachment {
        enum class Kind { Image, File, Video };
        Kind kind;
        QString path;
        // 附件在输入框文档里的位置。发送时要靠它判断配文排在附件上面还是下面
        // ——用户在输入框里怎么排的，发出去就该是什么样。
        int position = 0;
    };
    // 按文档顺序取出输入框里内联的图片/文件附件（发送时用于与配文合并）。
    QList<ComposerAttachment> collectComposerAttachments() const;
    // 第一个附件之前是否已经有非空白文字。空白不算——只敲了个回车再插图，
    // 用户的意思仍然是「图在上面」。
    bool composerTextPrecedesFirstAttachment(int firstAttachmentPosition) const;
    // 输入框里是否有内联的图片/文件附件。
    bool composerHasAttachments() const;
    RemoteIMQuote pendingQuote_;
    bool hasPendingQuote_ = false;
    struct ComposerDraft {
        QTextDocumentFragment content;
        RemoteIMQuote quote;
        bool hasQuote = false;
    };
    QHash<QString, ComposerDraft> composerDrafts_;
    QString composerPeerId_;
    QWidget* pendingReplyBar_ = nullptr;
    QLabel* pendingReplyLabel_ = nullptr;
    void openImagePreview(const QString& imagePath, QWidget* source = nullptr,
                          const QPixmap* decodedImage = nullptr);
    void openVideoPreview(const ConversationMessageView::VideoPlayback& playback);
    void syncVideoDock();
    void forwardLocalVideo(const QString& path);
    // 右键菜单入口：弹「另存为」对话框（默认下载目录 + 原文件名），把附件保存到用户选的位置。
    void saveFileAttachmentToLocal(const RemoteIMFileAttachment& attachment);
    QWidget* createMessageBubble(const RemoteIMMessage& message);
    // 右键「回复」：把目标消息压成快照存进 pendingQuote_，并在输入框上方显示提示条。

    void cancelPendingReply();
    void refreshPendingReplyBar();
    // 点引用块跳到原文。跨端只承诺定位到同一条逻辑 SDK 消息：
    // desktop 把一条 SDK 消息按 elem 拆成多行，命中多行时锚定下标最小的那条。
    void jumpToQuotedMessage(const QString& sdkMsgId);
    using ApprovalDisplayState = ConversationMessageView::ApprovalState;
    ApprovalDisplayState approvalDisplayState(const RemoteIMMessage& message) const;
    int messageBubbleMaximumWidth() const;
    void applyMessageBubbleWidth(QWidget* bubble, bool expanded) const;
    void settleMessageLayout();
    void updateMessageBubbleWidths();
    QWidget* createSettingsRow(const QString& title, QLabel* valueLabel, const QString& helperText);
    void sendCurrentText();
    void updateComposerState();
    void showSlashCommandMenu();
    void sendSlashCommand(const QString& command);
    // 会话列表右键：只提供「删除消息」（清空聊天记录、好友保留）。
    // 「删除好友」是通讯录（contactsList_）的专属功能。
    // 整体缩放（飞书式 Ctrl+= / Ctrl+- / Ctrl+0）：改倍率 → 重放全局字体与样式表、
    // 重建列表与消息气泡，并弹出百分比提示浮层。
    void changeUiZoom(qreal delta);
    void resetUiZoom();
    void applyUiZoom(bool showToastPopup);
    // 代码级最小宽高（不在样式表里）需要在每次倍率变化时重放，否则放大后
    // 再缩小会被旧的大最小值卡住，布局缩不回去。
    void applyScaledFixedGeometry();
    void showZoomToast();
    // 居中黑色气泡提示。缩放百分比与「定位不到原消息」共用一个浮层：
    // 两者都是一句话、都自动消失，各建一个只会让它们互相盖住。
    void showToast(const QString& text, int fontPx, int durationMs);
    // 远程桌面入口：可用性随会话选中状态与 TRTC 是否编译进来变化。
    void requestRemoteDesktop();
    void requestRemoteDiagnostics();
    void refreshDiagnosticsStatus();
    void updateRemoteDesktopButton();
    void setupRemoteDesktop();
    void handleRemoteDesktopConsent(const QString& fromUserId);
    void openRemoteDesktopViewer(const QString& peerUserId);
    void closeRemoteDesktopViewer();
    void stopRemoteDesktopForShutdown(std::function<void()> completion = {});
    void applyRemoteDesktopFullScreen(bool fullScreen);
    void toggleRemoteDesktopControl(const QString& peerUserId);
    void promptRemoteDesktopPassword(const QString& peerUserId);
    QWidget* buildRemoteDesktopSettingsPanel(QWidget* parent);
    void refreshRemoteDesktopSettings();
    void editRemoteDesktopPassword();
    void editRemoteDesktopProxy();
    void showConversationContextMenu(const QPoint& pos);
    void showContactContextMenu(QListWidget* list, const QPoint& pos);
    void deleteContactFromItem(QListWidgetItem* item);
    void clearMessagesFromItem(QListWidgetItem* item);
    void deleteSelectedContactFromList(QListWidget* list);
    QString contactName(const QString& userId) const;
    void updateConnectionIndicator();

    RemoteIMApplication& app_;
    int imSdkAppId_ = 0;
    std::function<QString()> arkApiKeyProvider_;
    std::function<QPair<QString, QString>()> wanCredentialsProvider_;
    std::function<QPair<QString, QString>()> mediaServiceAccessProvider_;
    std::function<DesktopVideoCircleAccess()> videoCircleAccessProvider_;
    VideoCircleDialog* videoCircleDialog_ = nullptr;
    CloudDriveDialog* cloudDriveDialog_ = nullptr;
    unsigned cloudDriveProbeGeneration_ = 0;
    bool cloudDriveAvailable_ = false;
    unsigned videoCircleProbeGeneration_ = 0;
    bool videoCircleAvailable_ = false;
    std::function<void(FriendQrCompletion)> friendQrProvider_;
    std::function<QString()> maiChatAccountIdProvider_;
    std::function<QString()> maiChatNicknameProvider_;
    std::function<void(const QString&, RemoteIMCompletion)> maiChatNicknameUpdater_;
    QString pendingNicknameDraft_;
    bool nicknameDraftPending_ = false;
    QHash<QString, QString> modelApiKeys_;
    struct ModelKeyState {
        QMutex mutex;
        QHash<QString, QString> keys;
        // Unique installed-service identity, not another credential cache.
        std::shared_ptr<const int> credentialBinding;
        DesktopAuthClient::AccountModelCredentialAcquirer acquire;
        DesktopAuthClient::AccountModelCredentialAcquirer refresh;
    };
    std::shared_ptr<ModelKeyState> modelKeyState_ = std::make_shared<ModelKeyState>();
    QString modelKeyError_;
    struct PendingModelSelection {
        QString model;
        QString owner;
        quint64 controllerGeneration = 0;
    };
    // Key 请求可跨过会话切换；按发起会话保存，不借用回调时当前页的 id。
    QHash<QString, PendingModelSelection> pendingModelSelections_;
    quint64 agentControllerGeneration_ = 0;
    std::function<void()> modelKeyRefreshHandler_;
    std::function<void()> logoutHandler_;
    RemoteDiagnosticsController* diagnostics_ = nullptr;
    QLabel* diagnosticsStatusLabel_ = nullptr;
    QPushButton* selfProfileButton_ = nullptr;
    QWidget* navRail_ = nullptr;
    QWidget* windowCaptionControls_ = nullptr;
    QWidget* windowBoundaryOutline_ = nullptr;
    QPushButton* windowMinimizeButton_ = nullptr;
    QPushButton* windowMaximizeButton_ = nullptr;
    QPushButton* windowCloseButton_ = nullptr;
    QRect windowCaptionDragRect_;
    bool windowMaximizePressed_ = false;
    QLineEdit* navSearchInput_ = nullptr;
    QLineEdit* contactsSearchInput_ = nullptr;
    QSystemTrayIcon* trayIcon_ = nullptr;
    QCheckBox* settingsDoNotDisturb_ = nullptr;
    // 系统只保留最近一个通知气泡，点击回调也不带任何负载，所以只能记住
    // 「最后弹的是谁」。多个联系人先后来消息时，点通知只能定位到最后那个。
    QString lastNotifiedPeerId_;
    // 启动补投不弹、同一联系人未查看前最多弹一次。计数与闸门放在可单测的模型里，
    // 避免这里只改显示文字却仍对每条消息调用一次 showMessage。
    MessageNotification::DeliveryTracker notificationTracker_;
    // 折叠状态只活在内存里：重启后一律展开。持久化它的收益很小，
    // 而"上次收起来的组这次还是收着的"反而容易让人以为联系人少了。
    QSet<QString> collapsedContactGroups_;
    QPushButton* messageNavButton_ = nullptr;
    QPushButton* cloudNavButton_ = nullptr;
    QPushButton* contactsNavButton_ = nullptr;
    QPushButton* settingsNavButton_ = nullptr;
    QPushButton* preferencesNavButton_ = nullptr;
    QStackedWidget* contentStack_ = nullptr;
    QWidget* videoDockSlot_ = nullptr;
    QWidget* videoDockPane_ = nullptr;
    QSplitter* videoContentSplitter_ = nullptr;
    int videoDockHorizontalExtent_ = 0;
    int videoDockVerticalExtent_ = 0;
    QPointer<QWidget> videoDialog_;
    QWidget* messagesPage_ = nullptr;
    QStackedWidget* chatConversationStack_ = nullptr;
    QWidget* groupConversationPane_ = nullptr;
    QLabel* groupTitleLabel_ = nullptr;
    QLabel* groupSubtitleLabel_ = nullptr;
    QScrollArea* groupMessageScroll_ = nullptr;
    QWidget* groupMessageContainer_ = nullptr;
    QVBoxLayout* groupMessageLayout_ = nullptr;
    QTextEdit* groupMessageEditor_ = nullptr;
    QPushButton* groupSendButton_ = nullptr;
    ConversationHistoryTrigger* groupHistoryTrigger_ = nullptr;
    QHash<QString, QWidget*> groupRows_;
    QHash<QString, GroupAnchor> groupAnchors_;
    QString renderedGroupId_;
    quint64 groupPageGeneration_ = 0;
    quint64 groupRestoreGeneration_ = 0;
    QMetaObject::Connection groupAnchorConnection_;
    bool groupRestoreApplying_ = false;
    quint64 groupRequestGeneration_ = 0;
    bool groupEarlierPending_ = false;
    bool groupEarlierIntent_ = false;
    std::shared_ptr<std::atomic_bool> groupHistoryCanceled_;
    QLabel* groupEmpty_ = nullptr;
    QString activeGroupId_;
    QWidget* cloudDrivePage_ = nullptr;
    QWidget* contactsPage_ = nullptr;
    QStackedWidget* contactProfileStack_ = nullptr;
    QLabel* contactProfileAvatar_ = nullptr;
    QLabel* contactProfileName_ = nullptr;
    QLabel* contactProfileId_ = nullptr;
    QPushButton* contactProfileMessageButton_ = nullptr;
    QPushButton* contactProfileDeleteButton_ = nullptr;
    QString selectedContactProfileUserId_;
    QWidget* profilePage_ = nullptr;
    QWidget* settingsPage_ = nullptr;
    QLabel* settingsProfileAvatar_ = nullptr;
    QLabel* settingsProfileName_ = nullptr;
    QLabel* settingsProfileId_ = nullptr;
    QLabel* settingsConnectionText_ = nullptr;
    QListWidget* conversationList_ = nullptr;
    QListWidget* contactsList_ = nullptr;
    QLabel* titleLabel_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    QPushButton* remoteDesktopButton_ = nullptr;
    QPushButton* remoteViewerReturnButton_ = nullptr;
    SharingIndicatorBar* sharingIndicator_ = nullptr;
    RemoteDesktopViewPanel* remoteDesktopView_ = nullptr;
    // 进全屏前窗口是不是最大化的：退出时要还原成原样，不能一律 showNormal。
    bool remoteFullScreenWasMaximized_ = false;
    std::unique_ptr<RemoteInputCapture> remoteInputCapture_;
    // TRTC 接收端编码帧尺寸。不能用 1920x1080 猜：source-aspect 策略生效后
    // 可能是 1728x1080；首帧回调前保持空，坐标采集也保持禁用。
    QSize remoteDesktopRemoteVideoSize_;
    QWidget* remotePage_ = nullptr;

    // ---- AI 助手 ----
    // 创作中心使用独立的 Agent 核心；只有用户显式选择的好友绑定，
    // 才由 Session IM bridge 在普通消息与该核心之间传递输入和回复。
    QWidget* agentPage_ = nullptr;
    // 进程本机采集状态不归属于任何本地或远端会话；重建会话面板时保留。
    DesktopScreenCaptureControl* screenCaptureControl_ = nullptr;
    QPushButton* agentNavButton_ = nullptr;
    AgentController* agentController_ = nullptr;
    // Consumed exactly once by the initial controller; no temporary store copy.
    std::unique_ptr<MaiSessionStore> preparedAgentStore_;
    // The bridge borrows the controller and is explicitly destroyed first.
    // Settings keep only account-scoped peer/Session choices; live work stays
    // in the adapter and is revoked on controller rebuild or account logout.
    DesktopSessionImBridge* sessionImBridge_ = nullptr;
    QPointer<QPushButton> sessionBindingAgentSend_;
    QPointer<QTextEdit> sessionBindingAgentEditor_;
    QPointer<QDialog> sessionBindingDialog_;
    bool restoringSessionBindings_ = false;
    QString sessionBindingSettingsScope_;
    AgentChatPanel* agentPanel_ = nullptr;
    RemoteAgentPanel* agentRemotePanel_ = nullptr;
    QStackedWidget* agentPanelStack_ = nullptr;
    AgentSessionList* agentSessions_ = nullptr;
    DesktopCodexBackend* codexBackend_ = nullptr;
    std::shared_ptr<MaiSharedToolService> sharedTools_;
    QString sharedToolsOwner_;
    std::shared_ptr<MaiSharedToolService> sharedToolService();
    ConversationSourceView* codexPanel_ = nullptr;
    bool codexCreatePending_ = false;
    QString codexRequestedModel_;
    bool codexOpenPending_ = false;
    DesktopSessionSyncCoordinator* sessionSync_ = nullptr;
    QJsonArray remoteAgentSessions_;
    QJsonArray remoteAgentDevices_;
    RemoteDesktopController* remoteDesktop_ = nullptr;
    bool remoteDesktopShutdown_ = false;
    bool remoteDesktopShutdownComplete_ = false;
    bool accountDisconnectPending_ = false;
    std::vector<std::function<void()>> remoteDesktopShutdownCallbacks_;
    std::unique_ptr<RemoteDesktopSettingsStore> remoteDesktopSettingsStore_;
    // 对端设了访问密码时，本次运行内记住，避免每次重试都问。不落盘。
    QHash<QString, QString> remoteDesktopPasswords_;
    QButtonGroup* remoteDesktopModeGroup_ = nullptr;
    QLabel* remoteDesktopPasswordValue_ = nullptr;
    QLabel* remoteDesktopControlValue_ = nullptr;
    QCheckBox* remoteDesktopControlToggle_ = nullptr;
    QLabel* remoteDesktopProxyValue_ = nullptr;
    QPushButton* settingsNicknameButton_ = nullptr;
    QPushButton* settingsPasswordButton_ = nullptr;
    DesktopPasswordChangeRequests* passwordChangeRequests_ = nullptr;
    QPushButton* settingsLogoutButton_ = nullptr;
    QScrollArea* messageScroll_ = nullptr;
    ConversationHistoryTrigger* historyTrigger_ = nullptr;
    QSplitterHandle* messageComposerHandle_ = nullptr;
    QMetaObject::Connection composerResizeRangeConn_;
    bool composerResizeStartedAtBottom_ = false;
    QString composerResizePeerId_;
    QWidget* messageContainer_ = nullptr;
    QVBoxLayout* messageLayout_ = nullptr;
    QWidget* activityBubble_ = nullptr;
    // 跟随最新期间覆盖分批排版的所有范围变化；用户离开底部即停止。
    QMetaObject::Connection messageScrollToBottomConn_;
    bool followingMessageBottom_ = false;
    bool adjustingMessageBottom_ = false;
    // 增量渲染状态：只有切换会话/空态变化才全量重建；平时新消息 append、
    // 翻页 prepend、状态变化原位替换，避免大历史下整屏重建气泡。
    QString renderedPeerId_;
    // A→B→A must not admit a delayed batch from the previous A view.
    quint64 messageRenderGeneration_ = 0;
    bool messageWindowFillScheduled_ = false;
    QStringList renderedMessageIds_;
    // 仅用户向上阅读时预取；切会话/重建令旧批次失效，避免后台刷新拖动视口。
    quint64 earlierMessagesGeneration_ = 0;
    bool earlierMessagesPending_ = false;
    std::shared_ptr<std::atomic_bool> earlierMessagesCanceled_;
    quint64 earlierAnchorGeneration_ = 0;
    QMetaObject::Connection earlierAnchorConnection_;
    QHash<QString, QWidget*> messageRowById_;
    QHash<QString, RemoteIMMessageStatus> renderedStatusById_;
    QHash<QString, bool> expandedToolCards_;
    struct ImToolCardPresentation {
        std::shared_ptr<const RemoteIMToolCardPresentation> prepared;
        QJsonObject card;
        QString identity;
        QString taskId;
    };
    // Output deltas supply worker-prepared snapshots. Retain only the current
    // owner/peer's grouping cache; never decode a canonical card on this thread.
    QHash<QString, ImToolCardPresentation> imToolCardPresentationById_;
    QString imToolCardPresentationOwner_;
    QString imToolCardPresentationPeer_;
    struct ImToolGroup {
        QString key;
        QStringList members;
        QStringList renderedMembers;
        QPointer<AgentToolGroupWidget> header;
    };
    struct ImToolGroupDisclosure {
        bool expanded = false;
        quint64 revision = 0;
    };
    QHash<QString, ImToolGroup> imToolGroups_;
    QHash<QString, QString> imToolGroupByMessageId_;
    // Group anchors can move when an earlier history page extends a run. Member
    // identities migrate the last explicit disclosure choice, not the widgets.
    QHash<QString, ImToolGroupDisclosure> imToolGroupDisclosureByKey_;
    QHash<QString, QString> imToolGroupKeyByMember_;
    quint64 imToolGroupDisclosureRevision_ = 0;
    // 与消息状态一并决定是否原位重建审批气泡。
    QHash<QString, ApprovalDisplayState> renderedApprovalStateById_;
    // 只保存一次网络请求的瞬时状态；成功状态由已落库的出站审批决定恢复。
    QSet<QString> submittingApprovalTokens_;
    QSet<QString> sentApprovalTokens_;
    QSet<QString> resolvedApprovalTokens_;
    QSet<QString> autoDeclinedApprovalTokens_;
    // 每个会话已渲染的窗口深度：记住用户翻过的位置，切走再切回不丢历史浏览进度。
    QHash<QString, int> renderedWindowByPeer_;
    // 顶栏搜索。范围是所有会话里「已加载」的消息——尚未自动分页读取的历史
    // 不在 ChatState 里，也就搜不到，结果面板上要如实说清楚。
    QPushButton* headerSearchButton_ = nullptr;
    QWidget* appTopBar_ = nullptr;
    QListWidget* globalSearchResults_ = nullptr;
    // 搜索要扫所有会话，不能挂在每次按键上跑：停顿后才执行，组词期间不跑。
    QTimer* globalSearchUpdateTimer_ = nullptr;
    // 上一趟搜索里「有命中」的会话。会话列表过滤直接复用，避免同一次输入扫两遍。
    QSet<QString> peersWithSearchHits_;
    QString messageSearchHighlightedId_;
    bool renderedEmptyView_ = false;
    QPushButton* addContactButton_ = nullptr;
    QPushButton* sendButton_ = nullptr;
    QTextEdit* messageEditor_ = nullptr;
    QPushButton* commandButton_ = nullptr;
    QMenu* commandMenu_ = nullptr;
    QPushButton* sessionBindingButton_ = nullptr;
    QWidget* sessionBindingBar_ = nullptr;
    QLabel* sessionBindingName_ = nullptr;
    QPushButton* sessionBindingUnbind_ = nullptr;
    // 「保存到本地」上次使用的目录：同一会话内多次保存不必每次从下载目录重新翻。
    QString lastAttachmentSaveDir_;
    // 图片预览只允许存在一个实例，避免重复点击或平台窗口事件重入后叠出多个预览。
    ImagePreviewDialog* imagePreviewDialog_ = nullptr;
    // 居中黑色气泡提示浮层（飞书式），零点几秒后自动隐藏。
    QLabel* toast_ = nullptr;
    QTimer* toastTimer_ = nullptr;
};
