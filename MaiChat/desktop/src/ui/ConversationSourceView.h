#pragma once

#include <QWidget>
#include "ui/ConnectorCommandButton.h"
#include <memory>
#include "MaiConversationProtocol.h"
#include "ui/ConversationMessageView.h"

// Protocol-only conversation host. Backend ownership and execution stay in the
// supplied source. Message rendering, menus and composer reuse the normal UI.
// The source must accept bounded open/dispatch/close calls on the GUI thread;
// its event handler may run on a worker. Detaching does not interrupt an Agent.
class ConversationSourceView final : public QWidget {
    Q_OBJECT
public:
    explicit ConversationSourceView(QWidget* parent = nullptr);
    ~ConversationSourceView() override;
    void setSource(std::shared_ptr<MaiConversationSource> source, MaiConversationIdentity identity);
    void detachSource();
    // A new page can accept example text before a native thread exists. Creation
    // stays with the account host. Only an explicit Send can submit the first draft.
    void beginDraft(MaiConversationIdentity owner, const MaiConversationModelState& models);
    bool isDraft() const;
    bool hasDraftText() const;
    void acceptDraft(std::shared_ptr<MaiConversationSource> source, MaiConversationIdentity identity,
                     const QString& requestedModel, const QString& submittedText);
    void setConversationHostBinder(ConversationMessageView::HostBinder binder);
    // The application supplies the same welcome surface and actual workspace
    // chooser as the local source. This layer never opens an Agent store.
    void setWelcome(QWidget* welcome);
    void enableFileReferences(std::function<bool(const QString&)> canSendImages = {},
                              std::function<QString()> workspace = {});
    void enableInlineImages(std::function<QString()> workspace = {},
                            std::function<QString(const std::string&)> imagePath = {});
    void setAgentCommands(ConnectorCommandButton::Handler handler);
    void enableConnectorCommands(ConnectorCommandButton::Handler handler);
    // Local connector settings do not imply support for the shared Codex policy commands.
    enum class ConnectorSetting { Mode, Permission };
    void setConnectorOptions(ConnectorSetting kind, const QString& current,
                             const QList<QPair<QString, QString>>& choices,
                             std::function<void(const QString&)> select);
    // The picker and local URL drops share the same composer-specific policy.
    void appendFiles(const QStringList& paths);
    // Only the local owner can offer new threads on another provider or
    // clear persisted history. A remote source controls its own choices.
    void setLocalCatalog(std::vector<MaiConversationModelOption> catalog);
    void historyCleared(const QString& thread);
    bool canClearHistory() const;
    void setClearingThread(const QString& thread);
    void appendDraft(const QString& value);
    void setTitle(const QString& title);
    MaiConversationIdentity identity() const;

signals:
    void attachRequested();
    void newProviderRequested(const QString& model);
    void clearRequested();
    void draftRequested(const QString& model, const QString& submittedText);
    void sourceError(const QString& code);
    void turnFinished();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    struct State;
    std::unique_ptr<State> state_;
    void receive(MaiConversationEvent event);
    void sendText();
    void showInputPreview();
    void clearInputPreview(const std::string& confirmedId = {}, bool failed = false);
    void removePreviewRows(const QStringList& keys);
    void appendImage(const QImage& image);
    void refreshAttachments();
    void inputNotice(const QString& message);
    std::string dispatch(MaiConversationCommandBody body);
    void upsert(const MaiConversationMessage& message, bool fromHistory = false, bool deferTool = false);
    void materializeTool(const QString& key);
    void readOlder();
    bool acceptHistory(MaiConversationHistoryResult page);
    void showQuestion(const MaiConversationQuestion& question);
    void presentQuestion();
    void answerQuestion();
    void closeQuestion(const std::string& id);
    void questionLine(const QString& value, bool outgoing);
    void selectPolicy(MaiConversationPermissionPolicy policy);
    void refreshComposer();
    void showUsage(const MaiConversationUsage&);
    void updateTurnNotice(const QString& failure = {});
    void refreshToolGroups();
    void removeMessage(const std::string& id);
    void applyActivity(const MaiConversationActivity& activity);
    void showApproval(const MaiConversationApproval& approval);
    void closeApproval(const std::string& id);
    void refreshLiveControls();
    void loadToolField(const ConversationToolFieldRequest& request);
    void refreshTool(const QString& key);
    void closeBinding();
    void browseProvider(const QString& provider);
    void showModelState(const MaiConversationModelState& state);
    void bindRowActions(ConversationMessageView* row, const std::string& messageId, const std::string& partId);
};
