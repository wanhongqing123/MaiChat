#pragma once
#include <QWidget>
#include <QHash>
#include <QPointer>
class DesktopSessionSyncCoordinator;
#include <QStringList>

class ConversationSourceView;

// Construct lazily. Opening the page never starts an external program.
class HostCodexPage final : public QWidget {
  public:
    explicit HostCodexPage(const QString& account, QWidget* parent = nullptr);
    ~HostCodexPage() override;
    void setSessionSync(DesktopSessionSyncCoordinator* sync);

  private:
    // Live views keep their typed bindings, drafts and permission controls.
    QHash<QString, ConversationSourceView*> views_;
    QStringList recent_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QHash<QString,QString> shares_;
    void revokeShares();
};
