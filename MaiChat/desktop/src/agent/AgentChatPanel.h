// 文件作用：桌面端创作中心和 Agent 会话；AgentChatPanel 负责面板呈现、输入处理和状态反馈，本文件给出其声明。
// 类型关系：AgentChatPanel final : public QWidget；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 AgentChatPanel 的类型和函数声明；参数、返回值和对象生命周期以此为准。
#pragma once

#include <QString>
#include <QStringList>
#include <QByteArray>
#include <QStringList>
#include <QWidget>
#include <functional>
#include <memory>

#include "ui/ConversationMessageView.h"

class AgentController;
class QImage;
class QLabel;
class QMimeData;
enum class MaiApprovalPolicy;
struct MaiMessage;
struct MaiMessagePart;
struct MaiSession;
struct MaiContextStatus;

// AI 助手的聊天页。
//
// ── 为什么不能照搬「跟人聊天」那一页 ──────────────────────────────
//
// 交互对齐 Codex 桌面端。差别不是审美偏好，是内容性质决定的：
//
//   **助手的回答不是气泡。** 人发的消息短，气泡合适；模型的回答动辄几百字带列表和代码，
//   塞进一个 520px 的窄气泡里就是一根面条，读起来极累。所以回答是整列宽的正文，
//   只有**用户**那一侧保留气泡。
//
//   **整个展示区是一个 MarkdownView**，不是一条消息一个部件。它自己排版自己绘制，
//   按可见区裁剪；跨消息选区、复制原始 Markdown、链接命中都在那一层。
//   主题和 IM 共用一份 MarkdownTheme——外观要调只改一个地方。
//
//   **正文使用页面可用宽度。** 只保留 MarkdownView 自己的页边距，不在宽屏上
//   人为留出两块空白。
//
//   **输入区与 IM 共用 ComposerTextEdit。** 发送按钮嵌在右下角；附件可通过
//   文件选择、拖放或粘贴进入，普通文件仅保留路径引用，图像/视频沿用媒体导入。
//   模型、权限和配置属于页面级设置，放到页头。
//
// ── 另外两种非气泡的东西 ────────────────────────────────────────
//
//   思考条   一行淡色文字（「思考了 3 秒 ›」），点开看草稿。默认收着但**要动**——
//            真实的推理模型思考期能有十几秒，那段时间一个正文字都不会来，
//            屏幕上完全没反应的话和卡死分不开。
//   工具行   默认只显示一行摘要，点开才看命令与输出。它表示「发生了一件事」，
//            不是「谁说了句话」。等授权时就地长出按钮，不弹对话框——
//            弹窗会打断阅读，而且会训练用户条件反射点「允许」。
//
// 线程：只在主线程上跑。AgentController 已经把核心的事件排队搬过来了。
class AgentChatPanel final : public QWidget {
    Q_OBJECT

public:
    // controller 必须活得比这个面板久。面板只借着用，不接管。
    explicit AgentChatPanel(AgentController& controller, QWidget* parent = nullptr);
    ~AgentChatPanel() override;

    // The window supplies ordinary IM forward/preview/save actions. Source
    // ownership, preparation and reply/tool/permission callbacks stay here.
    void setConversationHostBinder(ConversationMessageView::HostBinder binder);

    // 新建会话使用当前账号在应用数据目录下的默认工作区。
    void openSession(const QString& sessionId = QString());
    void setDefaultWorkspaceDirectory(const QString& directory);

    // 显式新建会话时先让用户挑工作目录；取消选择不改变当前会话。
    // 返回是否真正创建成功，供远端会话页面决定是否切回本机面板。
    bool chooseDirectoryAndCreateSession();
    void openNewSessionInDirectory(const QString& directory);

    // 更换当前会话的工作目录；没有打开会话时在选定目录新建。
    void openSessionInDirectory(const QString& directory);

    // 空白页可显示真实型号 ID 或连接状态；工具目录只用已确认的型号 ID 过滤。
    // 已有会话始终读取其实际配置，不让展示文案或凭据状态改变工具能力。
    void setModelLabel(const QString& label, bool configured = true);
    void setReasoningEffortLabel(const QString& effort);
    // 从当前会话的持久配置重投影；凭据刷新不会覆盖另一个会话的选择。
    void refreshModelConfiguration();
    // 账号凭据确认可用后，原位更新当前会话模型；不重建消息、编辑器或滚动视图。
    bool applySelectedModel(const QString& model);
    void setOpenVideoCallback(std::function<void(const QString&, const QStringList&)> callback);
    void setForwardMediaCallback(
        std::function<void(const QString&, const QString&)> callback);
    void setVideoCircleAvailable(bool available);
    void setCloudDriveAvailable(bool available);

    QString sessionId() const;

signals:
    // 会话列表该重拉了。三种时机：新建了一个、标题被自动填上了、
    // 一轮跑完（updated 变了，列表按它排序，位置会动）。
    void sessionListChanged();
    // Delivered at a GUI event-loop boundary after the currently fetched page
    // is fully projected and live controls are reconciled. It does not mean all
    // stored history is loaded or painted, nor promise one event per request.
    // Superseded page generations do not notify; a receiver may open another
    // session or destroy this panel.
    void historyPageReady(const QString& sessionId);
    void modelConfigurationRequested();
    void modelChangeRequested(const QString& model);
    void reasoningEffortChangeRequested(const QString& effort);
    void videoCircleRequested();
    void videoCirclePublishRequested(const QString& completedCardJson, const QString& sourcePath);
    void cloudDriveSaveRequested(const QString& sourcePath);

private:
    void createSessionInDirectory(const QString& directory);
    // 仅显式首建会话接管空白页草稿；浏览另一历史会话仍按原会话边界切换。
    void openSessionInternal(const QString& sessionId, bool keepBlankDraft);
    struct HistoryRead;
    void cancelHistoryRead();
    void cancelEarlierPageIntent();
    void startEarlierPageRead(const QString& sessionId, quint64 pageGeneration,
                              quint64 requestEpoch, const QString& before);
    void resumeHistoryWork();
    void requestHistoryRead(int pageSize, const QString& before, const QStringList& messageIds,
                            std::function<void()> completion);
    bool readSession(const QString& sessionId, MaiSession& out) const;
    bool readMessage(const QString& sessionId, const QString& messageId, MaiMessage& out) const;
    bool readBelongsToSession(const QString& owner) const;
    // Anchor-intent bookkeeping only; shared trigger owns pagination policy.
    bool eventFilter(QObject* watched, QEvent* event) override;
    void receiveStoredToolChange(const QString& sessionId, const QString& messageId,
                                 const QString& partId);
    // 这两个是这个面板专用的部件，别处用不上，所以做成嵌套私有类、定义在 .cpp 里。
    // 它们要能点（展开、授权），画不出来，所以嵌进 MarkdownView 里当部件用。
    class ThinkingLine;
    class ToolCard;
    class ToolGroupCard;
    class SubAgentCard;

    // 冷页先显示最近少量完整消息，其余分页内容在事件循环中分批补齐。
    // 正常切换复用预算内的最近页面与控件；流式期间不能整页重建。
    void reloadFromStore();
    void saveConversationPage();
    void refreshConversationFromStore(const MaiSession& session);
    // Only an explicit session open follows the latest message. Background
    // history batches reconcile live controls without moving a reading viewport.
    void restoreConversationControls(bool activeAssistantHasVisibleActivity, bool scrollToLatest = true);
    void schedulePendingHistory(int delayMs = 0);
    void projectPendingHistory();
    void applyPendingHistory();
    void notifyHistoryPageReady();
    // Live failure detail can arrive before its outcome is persisted. Otherwise
    // restore only the latest recorded failure while idle; one page-local item
    // is shared by live updates and replay, without repeating a model request.
    void refreshTurnFailureNotice(const QString* liveError = nullptr);
    // Only an accepted user text insertion acknowledges the visible failure;
    // draft restoration and asynchronous document changes do not dismiss it.
    void dismissTurnFailureForInput();
    void loadEarlierMessages();
    bool appendStoredMessage(const MaiMessage& message, const MaiSession& session,
                             const QByteArray& snapshotFingerprint = {});
    void appendStoredUserMessage(const MaiMessage& message, const MaiSession& session);

    // 这条事件是不是当前这个会话的。
    //
    // 子 Agent 并发跑在别的会话里，**正文类的事件必须滤掉**，否则它的回答会
    // 接进父的答案里。授权和提问是例外：子 Agent 没有自己的界面，滤掉的话
    // 它会永远挂在闸门上等一个永远不会来的点头。
    bool isCurrentSession(const QString& sessionId) const;

    // 别的会话在动。是当前会话的子 Agent 就更新它那张卡，不是就丢掉。
    //
    // **子任务的正文不进主对话流**：那是它自己的活，父要的是结论，
    // 而结论会通过 wait_agent 回到父这边、正常出现在回答里。全铺出来的话
    // 一屏里三个 agent 同时说话，谁也读不下去。
    void noteOtherSession(const QString& sessionId, const QString& text,
                          const QString& partId = QString());
    SubAgentCard* subAgentCardFor(const QString& sessionId);
    // Persisted spawn receipts own a child card's location, including replay
    // and child events delivered after following parent text was rendered.
    void recordSubAgentSpawn(const QString& messageId, const MaiMessagePart& part);
    void positionSubAgentCard(const QString& sessionId);

    void onSend();
    void onClear();
    // 只跟随实际摘要阶段，独立于消息历史；复用检查点/普通准备不创建新提示。
    void refreshCompactionNotice(const MaiContextStatus* status);
    bool insertComposerMimeData(const QMimeData* mime);
    // 普通文件仅保留本地引用；+选择与拖放共用验证，不读取正文或自动提交。
    void insertComposerFile(const QString& path);
    void insertComposerImage(const QImage& image);
    void insertComposerImageFile(const QString& path);
    void insertComposerVideoFile(const QString& path);
    void importComposerMediaFile(const QString& path, bool video, bool removeSourceAfterCopy = false);
    // GUI-thread settlement is idempotent: late/canceled copies cannot reclaim
    // the composer or attach media to an already canceled draft import.
    bool finishComposerMediaImport(const QString& destination);
    void cancelComposerMediaImports();
    void insertComposerAttachmentMarker(const QString& resourceName, const QString& sessionId);
    QString composerMediaDirectory() const;
    QStringList composerFilePaths() const;
    QStringList composerImagePaths() const;
    QStringList composerVideoPaths() const;
    void refreshComposerMediaTray();
    void removeComposerMedia(const QString& resourceName);
    void updateComposerPlaceholder();
    void appendUserImages(const QString& messageId, const QStringList& paths);
    void appendUserVideos(const QString& messageId, const QStringList& paths);

    // 流式期间往某条回答后面追加。攒一小会儿再刷进视图，
    // 每个 delta 都重排是 O(n^2)。
    void appendAnswerDelta(const QString& messageId, const QString& partId, const QString& delta);
    void recordMessageItem(const QString& messageId, const QString& itemId);
    void flushAnswers();

    // 流式期间按 partId 找（或建）对应的部件，只追加不重画。
    void startPendingThinking();
    void clearPendingThinking();
    bool refreshModelRetryProgress();
    // 同一消息里的工具只在连续片段内合组；迟到状态仍按 partId 回填原组。
    // 调用方借出已经读取的所属消息，只在本次同步调用期间使用，不再重复读取整段历史。
    ToolCard* toolCardFor(const QString& partId, const MaiMessage& message);
    ToolGroupCard* toolGroupFor(const QString& partId, const MaiMessage& message);
    void refreshToolCard(const QString& messageId, const QString& partId);
    void appendPdfPreview(const QString& messageId, const QString& partId, const QString& output,
                          const QString& workspace);
    bool appendAgentFileCard(const QString& messageId, const QString& partId, const QString& output,
                             const QString& workspace);
    bool appendAgentMediaCard(const QString& messageId, const QString& partId, const QString& output,
                              const QString& workspace);
    // Live updates and history render the same persisted image part exactly once.
    // Imported history remains passive; callers must exclude its reference-only projection.
    bool appendStoredImagePart(const QString& messageId, const QString& partId, const QString& path,
                               const QString& workspace);
    // Ordinary typed parts and explicit delivery receipts share the renderer and,
    // within one assistant message, the same unchanged canonical image file card.
    // Preserve captions/actions and original stored parts; never deduplicate across
    // messages or alter video/audio publication eligibility.
    bool appendResolvedMediaCard(const QString& messageId, const QString& partId, const QString& path,
                                 const QString& type, const QString& caption,
                                 const std::function<void()>& publishVideo = {});
    void appendTextMediaCards(const QString& messageId, const QString& text, const QString& workspace);
    QStringList currentVideoPaths() const;
    void showApproval(const QString& permissionId);

    // 模型中途问了一句。
    //
    // **不另起一个对话框，复用输入框。** 弹窗会打断阅读，而且这本来就是一次对话——
    // 问题当成一条消息显示出来，用户照常在下面打字回答，只是这一次回车发的是答案
    // 而不是新的 prompt。
    bool appendQuestionPart(const QString& owner, const QString& messageId, const MaiMessagePart& part);
    void markQuestionHistoryDirty(const QString& owner, const QString& partId = QString());
    void positionQuestionTranscript();
    void showQuestion(const QString& questionId);
    void clearQuestion();
    // 核心待回答列表是权威状态；协调迟到的回答/取消事件，不消费输入草稿。
    bool reconcileQuestion();

    // 按钮按下时才去查 permissionId。存一份在卡片上的话，
    // 多端同时开着时别人先裁决了，这里存的就是个过期的 id。
    void replyForPart(const QString& partId, bool forSession, bool approve);

    void appendUserBubble(const QString& text, const QString& quotedPreview = QString());
    void appendQuoteAction(const QString& messageId);
    void beginQuote(const QString& messageId);
    void clearQuote();
    void appendNotice(const QString& text, bool isError);
    void setRunning(bool running);
    void showEvent(QShowEvent* event) override;
    void refreshTaskEntry();
    void updateWelcomeVisibility();
    void scrollToBottom();
    void refreshContextSize();
    void selectApprovalPolicy(MaiApprovalPolicy policy);
    void updateApprovalPolicyUi();

    struct ConversationState;
    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
    std::function<void(const QString&, const QStringList&)> openVideo_;
    std::function<void(const QString&, const QString&)> forwardMedia_;
    QString defaultWorkspaceDirectory_;
    bool defaultWorkspaceConfigured_ = false;
};
