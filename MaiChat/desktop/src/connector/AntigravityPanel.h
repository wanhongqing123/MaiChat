#pragma once

#include "connector/AntigravitySession.h"
#include "ui/ConversationMessageView.h"
#include "MaiConversationSession.h"
#include <QPointer>
#include <QStackedWidget>
#include <QJsonArray>

class ConnectorTools;
class ConnectorMcp;
class ConversationSourceView;
class DesktopSessionSyncCoordinator;
struct MaiDownloadCancel;

// Provider-local UI state and account-scoped catalog. Only IDs explicitly
// created here are eligible for restore, never all sessions on the computer.
class AntigravityPanel final : public QObject {
public:
    AntigravityPanel(const QString& account, QStackedWidget* pages, ConversationMessageView::HostBinder binder);
    ~AntigravityPanel() override;
    std::function<void()> catalogChanged, back;
    std::function<void(QString)> selected;
    std::function<void(QString)> notice;
    void setTools(ConnectorTools* tools);
    void setSync(DesktopSessionSyncCoordinator* sync);
    // The card handles install, login and creation without a setup page.
    void activate();
    void createSession();
    void browse();
    bool installed() const;
    bool working() const { return auth_ || cancel_ || opening_; }
    QString actionTitle() const;
    bool canShare(const QString& key) const;
    QString room(const QString& key) const { return rooms_.value(key); }
    bool sharing(const QString& key) const { return rooms_.contains(key); }
    void setSharing(const QString& key, bool enabled);
    void sharedMode(const QString& key, const QString& value, std::function<void(QJsonObject)> reply) {
        auto session = sessions_.value(key);
        if (!session || !sharing(key)) return reply({{"ok",false},{"error",tr("会话已停止共享")}});
        session->sharedMode(value, std::move(reply));
    }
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
    enum class Auth { Check, Login, Verify };
    void authenticate(Auth step);
    void render(const QString& error = {});
    void download();
    void launch(const QString& directory, const QString& key = {},
                std::function<void(QString)> created = {}, const QString& title = {});
    void renameTo(const QString& key, const QString& name);
    QPointer<ConnectorTools> tools_;
    QPointer<ConnectorMcp> mcp_;
    bool toolsOnline_ = false;
    std::function<void(QString)> created_;
    void cancel();
    void updateShares();
    void save();
    void release(const QString& key);
    bool anyBusy() const;
    QString account_, program_, store_;
    QStackedWidget* pages_;
    ConversationMessageView::HostBinder binder_;
    QJsonArray catalog_;
    QHash<QString, std::shared_ptr<AntigravitySession>> sessions_;
    QHash<QString, ConversationSourceView*> views_;
    std::shared_ptr<AntigravitySession> opening_;
    std::shared_ptr<MaiDownloadCancel> cancel_;
    QProcess* auth_ = nullptr;
    bool signedIn_ = false;
    bool loggingIn_ = false;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    QHash<QString, std::shared_ptr<MaiConversationSession>> channels_;
    QHash<QString, QString> rooms_;
};
