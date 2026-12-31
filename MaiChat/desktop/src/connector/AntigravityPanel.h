#pragma once

#include "connector/AntigravitySession.h"
#include "ui/ConversationMessageView.h"
#include "MaiConversationSession.h"
#include <QPointer>
#include <QStackedWidget>
#include <QJsonArray>

class ConversationSourceView;
class QLineEdit;
class QLabel;
class QCheckBox;
class QProgressBar;
class DesktopSessionSyncCoordinator;
class QPushButton;
struct MaiDownloadCancel;

// Provider-local UI state and account-scoped catalog. Only IDs explicitly
// created here are eligible for restore, never all sessions on the computer.
class AntigravityPanel final : public QWidget {
public:
    AntigravityPanel(const QString& account, QStackedWidget* pages, ConversationMessageView::HostBinder binder);
    ~AntigravityPanel() override;
    std::function<void()> catalogChanged, back;
    std::function<void(QString)> selected;
    std::function<void(QString)> notice;
    void setSync(DesktopSessionSyncCoordinator* sync);
    void configure(const QString& key = {});
    void select(const QString& key);
    void rename(const QString& key);
    void forget(const QString& key);
    bool owns(QWidget* page) const;
    bool connected() const;
    ConnectorStatus status(const QString& key) const;
    void disconnectSessions();
    bool hasRows() const { return !catalog_.isEmpty(); }
    void appendRows(std::vector<MaiConversationSessionInfo>& rows) const;
private:
    void render(const QString& error = {});
    void download();
    void launch();
    void cancel();
    void updateShares();
    void save();
    void release(const QString& key);
    bool anyBusy() const;
    QString account_, key_, program_, store_;
    QStackedWidget* pages_;
    ConversationMessageView::HostBinder binder_;
    QJsonArray catalog_;
    QHash<QString, std::shared_ptr<AntigravitySession>> sessions_;
    QHash<QString, ConversationSourceView*> views_;
    std::shared_ptr<AntigravitySession> opening_;
    std::shared_ptr<MaiDownloadCancel> cancel_;
    QCheckBox* share_;
    QProgressBar* progress_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QHash<QString, std::shared_ptr<MaiConversationSession>> channels_;
    QHash<QString, QString> rooms_;
    QLineEdit *directory_, *title_;
    QLabel *status_, *path_;
    QPushButton *install_, *browse_, *choose_, *connect_, *disconnect_, *cancelButton_;
    bool login_ = false;
};
