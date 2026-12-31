#pragma once
#include "connector/ConnectorStatus.h"

#include "MaiConversationProtocol.h"
#include <QJsonObject>
#include <QHash>
#include <QProcess>
#include <QTimer>

// One ACP stdio stream per open conversation. Credentials and native
// history belong to the official CLI, never to the MaiChat transcript.
class AntigravitySession final : public QObject, public MaiConversationSource {
public:
    AntigravitySession();
    ~AntigravitySession() override;
    void start(const QString& program, const QString& workspace, const QString& resumeId = {});
    void login();
    bool busy() const { return prompt_ != 0; }
    ConnectorStatus status() const {
        if (!pending_.isEmpty()) return ConnectorStatus::Approval;
        return busy() ? ConnectorStatus::Running : outcome_;
    }
    bool connected() const { return ready_; }
    QString id() const { return session_; }
    std::function<void()> loginRequired, opened, changed;
    std::function<void(QString)> failed;

    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand) override;
    void close() override;
private:
    void receive();
    void handle(const QJsonObject&);
    void update(const QJsonObject&);
    void question(const QJsonObject&);
    void begin();
    void fail(const QString&);
    void finish(MaiConversationTurnState);
    bool write(QJsonObject frame);
    int request(const QString&, QJsonObject params);
    void publish(MaiConversationEventBody body);
    void append(const QString&, bool user, bool reasoning = false);
    QProcess process_;
    QTimer timeout_;
    QByteArray buffer_;
    QString workspace_, session_;
    bool ready_ = false, stopped_ = false, loginAvailable_ = false, signingIn_ = false;
    int serial_ = 0, init_ = 0, auth_ = 0, opening_ = 0, prompt_ = 0;
    ConnectorStatus outcome_ = ConnectorStatus::Idle;
    std::string turn_;
    std::vector<MaiConversationMessage> history_;
    struct Pending { QJsonValue rpc; QHash<QString, QString> choices; };
    QHash<QString, Pending> pending_;
    EventHandler sink_;
    MaiConversationScope scope_;
    std::uint64_t sequence_ = 0;
};
