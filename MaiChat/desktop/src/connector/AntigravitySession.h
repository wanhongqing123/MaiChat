#pragma once
#include "connector/ConnectorStatus.h"

#include "MaiConversationProtocol.h"
#include <QJsonObject>
#include <QHash>
#include <QProcess>
#include <QPointer>
class ConnectorTools;
class ConnectorMcp;
#include <QTimer>

// One ACP stdio stream per open conversation. Credentials and native
// history belong to the official CLI, never to the MaiChat transcript.
class AntigravitySession final : public QObject, public MaiConversationSource {
public:
    AntigravitySession();
    ~AntigravitySession() override;
    void start(const QString& program, const QString& workspace, const QString& resumeId = {});
    void login();
    void bindTools(ConnectorTools*,ConnectorMcp*);
    void unbindTools();
    QJsonObject readHistory(const QJsonObject& args,QString& error) const;
    bool toolsAttached() const { return attached_; }
    QString workspace() const { return workspace_; }
    QString currentTurn() const { return QString::fromStdString(turn_); }
    bool busy() const { return prompt_ != 0 || setting_ != 0 || reloading_; }
    // Explicit local launch overrides expire when the conversation closes.
    bool canReload() const { return canReload_; }
    QString permission() const { return permission_; }
    bool selectPermission(const QString& value);
    std::function<void()> settingsReset;
    // Only advertised ACP modes can be shared. Launch permissions stay local.
    void sharedMode(const QString& value, std::function<void(QJsonObject)> reply);
    using Choices = QList<QPair<QString, QString>>;
    std::function<void(const QString&, const Choices&)> modesChanged;
    std::function<void()> modeRejected;
    void selectMode(const QString& value);
    ConnectorStatus status() const {
        if (!pending_.isEmpty() || !decisions_.isEmpty()) return ConnectorStatus::Approval;
        return busy() ? ConnectorStatus::Running : outcome_;
    }
    bool connected() const { return ready_ || reloading_; }
    QString id() const { return session_; }
    std::function<void()> loginRequired, opened, changed;
    std::function<void(QString)> failed;

    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand) override;
    void close() override;
private:
    QPointer<ConnectorTools> tools_;
    QPointer<ConnectorMcp> mcp_;
    QHash<QString,std::function<void(bool)>> decisions_;
    bool delegated_ = false, interrupting_ = false, attached_ = false;
    QJsonObject attachTools();
    void receive();
    void handle(const QJsonObject&);
    void update(const QJsonObject&);
    void question(const QJsonObject&);
    void begin();
    void launch();
    void restoreSettings();
    std::function<void(QJsonObject)> modeReply_;
    QString permission_ = "inherit", requestedPermission_ = "inherit";
    bool canReload_ = false, retiring_ = false, reloading_ = false;
    QString restoreModel_, restoreEffort_, restoreMode_;
    int restoreStep_ = 0;
    struct Setting {
        QString id, current;
        Choices choices;
        bool legacy = false;
        bool accepts(const QString& value) const;
    };
    Setting model_, effort_, mode_;
    int setting_ = 0;
    QString option_, value_;
    std::string modelRequest_;
    void readSettings(const QJsonObject& result);
    void publishSettings(const std::string& request = {});
    bool select(Setting&, const QString& value, const std::string& request);
    void settingsResult(const QJsonObject& result, bool success);
    void archiveText();
    size_t archived_ = 0;
    QHash<QByteArray, int> occurrences_;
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
