#pragma once
#include <QWidget>
#include <QJsonArray>
#include <functional>
#include <QHash>
#include <QPointer>
class DesktopSessionSyncCoordinator;
#include <QStringList>

class ConversationSourceView;
class RemoteAgentPanel;
class HostCodexConnection;

// Construct lazily. Opening the page never starts an external program.
class HostCodexPage final : public QWidget {
  public:
    explicit HostCodexPage(const QString& account, QWidget* parent = nullptr);
    ~HostCodexPage() override;
    void setSessionSync(DesktopSessionSyncCoordinator* sync);
    void setRemoteSessions(const QJsonArray& rows);
    RemoteAgentPanel* remotePanel() const { return remote_; }
    std::function<RemoteAgentPanel*(QWidget*)> makeRemotePanel;

  private:
    // Live views keep their typed bindings, drafts and permission controls.
    QHash<QString, ConversationSourceView*> views_;
    QStringList recent_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QHash<QString,QString> shares_;
    void revokeShares();
    void bindCreation();
    HostCodexConnection* connection_ = nullptr;
    RemoteAgentPanel* remote_ = nullptr;
    std::function<void(const QJsonArray&)> updateRemoteRows_;
};
