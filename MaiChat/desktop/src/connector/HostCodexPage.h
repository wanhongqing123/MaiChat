#pragma once
#include "ui/ConversationMessageView.h"
#include <QWidget>
#include <QSet>
#include <QJsonArray>
#include <functional>
#include <memory>
#include <QHash>
#include <QPointer>
class DesktopSessionSyncCoordinator;
#include <QStringList>

class MaiSharedToolService;
class HostCodexTools;
class QLabel;
class QStackedWidget;
class AgentSessionList;
class ConversationSourceView;
class RemoteAgentPanel;
class HostCodexConnection;
class AntigravityPanel;

// Construct lazily. Opening the page never starts an external program.
class HostCodexPage final : public QWidget {
  public:
    explicit HostCodexPage(const QString& account, QWidget* parent = nullptr,
                           ConversationMessageView::HostBinder localHost = {});
    ~HostCodexPage() override;
    void setToolbarBackground(const QColor& color);
    void setToolService(std::shared_ptr<MaiSharedToolService> service, std::function<bool()> current,
                        std::function<QString(const QString&)> groupName);
    void setSessionSync(DesktopSessionSyncCoordinator* sync);
    void setRemoteDevices(const QJsonArray& devices);
    void receiveCommandResult(const QJsonObject& session, const QJsonObject& payload);
    void setRemoteSessions(const QJsonArray& rows);
    void openRemoteSession(const QJsonObject& row);
    RemoteAgentPanel* remotePanel() const { return remote_; }
    std::function<RemoteAgentPanel*(QWidget*)> makeRemotePanel;

  private:
    void showEvent(QShowEvent* event) override;
    // The catalog remains authoritative even when its device is collapsed.
    AgentSessionList* tree_ = nullptr;
    QStringList order_;
    QHash<QString, QString> titles_;
    QHash<QString, QString> directories_;
    QSet<QString> cursors_;
    QJsonArray pendingRows_;
    QHash<QString, QJsonObject> pendingRenames_;
    bool hasRemoteDevices_ = false, hasRemoteRows_ = false;
    void projectCatalog();
    std::function<void()> refreshSidebar_;
    // Live views keep their typed bindings, drafts and permission controls.
    QHash<QString, ConversationSourceView*> views_;
    QStringList recent_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QHash<QString,QString> shares_;
    void revokeShares();
    void bindCreation();
    void runCommand(const QString& id, const QString& name, const QString& arg, std::function<void(QJsonObject)> reply);
    AntigravityPanel* google_ = nullptr;
    HostCodexTools* tools_ = nullptr;
    HostCodexConnection* connection_ = nullptr;
    QLabel* notice_ = nullptr;
    QStackedWidget* pages_ = nullptr;
    RemoteAgentPanel* remote_ = nullptr;
    std::function<void(const QJsonArray&)> updateRemoteRows_;
};
