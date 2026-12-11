#pragma once
#include <QObject>
#include <QJsonObject>
#include <QPointer>
#include <QString>
#include <deque>
#include <memory>
#include "agent/DesktopCodexRuntime.h"
#include "MaiConversationProtocol.h"

// Account/model owner for the original in-process Codex engine. Views borrow
// sources; changing transcript visibility never stops this owner. Configuration
// and credentials are supplied by the existing host account/model service.
// Public calls/signals belong to the constructing host event loop. Loading and
// metadata parsing use workers. Only account teardown closes a ready engine.
class DesktopCodexBackend final : public QObject {
    Q_OBJECT
public:
    struct Configuration {
        QString libraryPath;
        QString account;
        QJsonObject options;
        std::shared_ptr<MaiCodexCredentialBridge> credentials;
        DesktopCodexRuntime::CredentialRoutes credentialRoutes;
    };
    explicit DesktopCodexBackend(Configuration configuration, QObject* parent = nullptr);
    ~DesktopCodexBackend() override;
    void start();
    bool createSession(const QString& model = {});
    bool resumeSession(const QString& originalThreadId);
    void refreshCatalog();
    bool hasMoreSessions() const;
    void loadMoreSessions();
    std::shared_ptr<MaiConversationSource> source(const QString& originalThreadId);
    const std::vector<MaiConversationSessionInfo>& sessions() const;
    bool isReady() const;
    bool hasFailed() const;
    bool canRetryStart() const;
    QString account() const;
    QString configuredModel() const;

signals:
    void readyChanged(bool ready);
    void sessionsChanged();
    void sessionReady(const QString& originalThreadId);
    void failed(const QString& code);

private:
    struct Metadata;
    Configuration configuration_;
    std::unique_ptr<DesktopCodexRuntime> runtime_;
    std::vector<MaiConversationSessionInfo> sessions_;
    std::vector<MaiConversationSessionInfo> liveSessions_;
    std::deque<QByteArray> pending_;
    std::size_t pendingBytes_ = 0;
    bool loading_ = false, ready_ = false, parsing_ = false, failed_ = false;
    bool catalogDirty_ = false, appendCatalog_ = false;
    bool everReady_ = false;
    QString catalogCursor_;
    QString catalogRequest_;
    QString pendingSessionRequest_;
    void enqueue(const QByteArray& event);
    void parseNext();
    void apply(Metadata metadata);
    void fail(const QString& code);
};
