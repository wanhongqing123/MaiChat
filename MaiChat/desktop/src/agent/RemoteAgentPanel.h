// 文件作用：桌面端显示同账号其他设备的 Session；所有执行请求都回到所属设备。
#pragma once

#include <QHash>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QWidget>
#include "auth/DesktopVideoCircleAccess.h"
#include "ui/ConversationMessageView.h"

#include <functional>
#include <memory>

class RemoteAgentPanel final : public QWidget {
public:
    using Completion = std::function<void(const QString&)>;
    using CommandHandler = std::function<void(const QJsonObject&, const QJsonObject&, Completion)>;
    using HistoryHandler = std::function<void(const QJsonObject&, const QString&, int, Completion)>;
    using DownloadCompletion = std::function<void(const QString&, const QString&)>;
    using DownloadHandler = std::function<void(const QJsonObject&, const QString&, DownloadCompletion)>;
    using ImageAccessProvider = std::function<DesktopVideoCircleAccess()>;

    // outboxFile may select a private embedding/test store; empty uses app-local data.
    explicit RemoteAgentPanel(QWidget* parent = nullptr, const QString& outboxFile = {});
    ~RemoteAgentPanel() override;

    void setCommandHandler(CommandHandler handler);
    // Source adapters own reads and authorization; the window supplies only
    // ordinary IM host actions for the already-created shared message row.
    void setConversationHostBinder(ConversationMessageView::HostBinder binder);
    // The authenticated host supplies this scope; discovery JSON is not an
    // authority for account identity. Changes invalidate owner-bound reads/tasks.
    void setToolDetailScope(const QString& accountId, quint64 generation);
    void setWatchHandler(std::function<void(const QJsonObject&,bool)> handler);
    void setHistoryHandler(HistoryHandler handler);
    void setDownloadHandler(DownloadHandler handler);
    void setImageAccessProvider(ImageAccessProvider provider);
    void openSession(const QJsonObject& remote);
    void updateSession(const QJsonObject& remote);
    void receivePayload(const QJsonObject& remote, const QString& kind, const QJsonObject& payload);
    QJsonObject session() const;
    // 上传完成后保留原服务器附件引用，未知回执重试不得重新导入同一内容。
    void rememberPreparedPrompt(const QString& requestId, const QJsonObject& payload);
    // Ordinary task management bound to this authenticated owner snapshot.
    // Completion means a matching final owner receipt, not transport forwarding.
    // Session/account/transport replacement drops outstanding callbacks.
    void manageSessionTasks(const QJsonObject& request, std::function<void(const QJsonObject&)> completion);

private:
    void bindSession(const QJsonObject& remote, bool cleared);
    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
    void refreshHistory();
    void requestSessionModel();
    void sendSessionModelCommand(const QJsonObject& command);
    bool receiveSessionModelResult(const QJsonObject& owner, const QJsonObject& payload);
    void showSessionModelFailure(const QString& ownerKey, const QString& message);
    void invalidateReplacedModelOwner(const QJsonObject& owner);
    void updateSessionModelControls();
    void hideEvent(QHideEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void refreshTaskEntry();
    void openSessionTasks();
    bool sessionTasksAvailable() const;
    void invalidateSessionTasks();
    bool receiveSessionTaskResult(const QJsonObject& owner, const QJsonObject& payload);
    // Display only the exact owner's typed measurement; absence stays unknown.
    void updateContextUsage(const QJsonObject& payload = {});
    void observeOwnerBusy(bool busy);
    void requestContextRefresh();
    void positionActionPanel();
    void requestHistory(const QString& before, int limit);
    // Anchor-intent bookkeeping only; shared trigger owns pagination policy.
    bool eventFilter(QObject* watched, QEvent* event) override;
    void sendOrStop();
    bool persistOutbox();
    void dispatchQueued(const QString& ownerKey = {});
    void finishQueued(const QString& requestId, const QJsonObject& result, bool unknown = false);
    void recoverQueuedDraft(const QString& targetRequest = {});
    bool insertComposerMimeData(const class QMimeData* mime);
    void addComposerAttachments(const QStringList& paths);
    void refreshAttachments();
    void sendAction(const QJsonObject& action, bool clearDraft, const QJsonObject& question = {});
    void sendPrompt(const QJsonObject& action, const QString& retryId = {});
    void removeOptimisticMessage(const QString& id);
    void renderMessages(const QString& appendedRequest = {});
    void renderRows(const QList<QJsonObject>& ordered, const QHash<QString, QString>& answerEchoes,
                    const QSet<QString>& unconfirmedImages, bool appendOnly);
    void bindSharedMessageRow(const QString& itemId);
    void prepareVideoPlayback(const QString& itemId,
                              ConversationMessageView::VideoPlaybackCompletion completion);
    void rebindSharedMessageRows();
    void beginReply(const QString& messageId, const QString& preview);
    void clearReply();
    void syncToolDetailMetadata(const QJsonObject& tool);
    void activateToolDetail(const QJsonObject& tool, const QString& field);
    void drainReceivedCommands();
    void requestToolDetailPage(const QString& key, const QString& field);
    bool receiveToolDetailResult(const QJsonObject& owner, const QJsonObject& payload);
    void invalidateToolDetailRequests(bool clearCache);
    void refreshToolDetailViews();
    QJsonObject toolDetailPresentation(const QJsonObject& tool) const;
    ConversationToolPresentation sharedToolPresentation(const QJsonObject& tool) const;
    void prepareRemoteAttachment(ConversationMessageView* row, const QString& messageId,
                                 const QJsonObject& part, bool retry = false);
    void updateThinking();
    void renderRequests(const QJsonObject& payload);
    void updateControls();
    void showStatus(const QString& message, bool failure = false);
};
