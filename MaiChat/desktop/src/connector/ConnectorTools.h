#pragma once

#include <QCache>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QThreadPool>
#include <functional>
#include <memory>

#include "MaiConversationProtocol.h"
class MaiConversationSession;
class DesktopSessionSyncCoordinator;
class MaiSharedToolService;
class MaiSessionScheduleStore;
class MaiToolRegistry;

// One account-owned executor. Protocol adapters supply live session bindings,
// never authorization or account identity from model arguments.
class ConnectorTools : public QObject {
public:
    using Current = std::function<bool()>;
    using Reply = std::function<void(bool,QString)>;
    using Created = std::function<void(QString)>;
    struct Origin {
        QPointer<QObject> owner;
        QString backend, thread, turn, workspace, model;
        Current live;
        std::function<void(MaiConversationApproval,std::function<void(bool)>)> ask;
        std::function<void(QString)> dismiss;
        Reply reply;
        bool delegated = false;
    };
    struct Target {
        std::shared_ptr<MaiConversationSession> session;
        QString title, workspace, turn;
        bool busy = false, blocked = false;
    };
    struct Provider {
        Current ready;
        std::function<QStringList()> ids;
        std::function<Target(QString)> find;
        std::function<void(QString,QString,Created)> create;
        std::function<void(QString,QString,std::function<void(QString)>)> rename;
        std::function<void(QJsonObject,std::function<void(QJsonObject,QString)>)> history;
        std::function<bool(QString)> known;
    };
    ConnectorTools(QString account, QString workspace, std::shared_ptr<MaiSharedToolService> service,
                   Current current, QObject* parent);
    ~ConnectorTools() override;
    void addProvider(const QString& backend, Provider provider);
    void stateChanged(const QString& backend);
    void forget(const QString& id);
    void cancel(QObject* owner, const QJsonValue& request = QJsonValue(QJsonValue::Undefined));
    bool authorized() const;
    QJsonArray catalog() const;
    void invoke(Origin origin, const QJsonValue& rpcId, const QString& call, const QString& name,
                const QJsonValue& arguments);
    void create(const QString& backend, QString path, QString title, Created done);
    std::function<void(QString)> notice;
    std::function<QString(const QString&)> groupName;
    void setSync(DesktopSessionSyncCoordinator* sync);
    void receiveResult(const QJsonObject& session, const QJsonObject& payload);


protected:
    QString account_, defaultWorkspace_, settingsKey_;
    QCache<QString,QJsonObject> historyPages_{128};
    void poll();

private:
    struct Call;
    struct Input;
    using Job = std::shared_ptr<Call>;
    QHash<QString, Provider> providers_;
    QString providerFor(const QString& thread) const;
    bool ready(const QString& backend) const;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    std::shared_ptr<MaiSharedToolService> service_;
    std::shared_ptr<MaiToolRegistry> accountTools_;
    Current current_;
    QJsonArray specs_;
    QHash<QString, QJsonObject> schemas_;
    QHash<QString, Job> jobs_;
    QHash<QString, std::shared_ptr<Input>> inputs_;
    QCache<QString, QJsonObject> processed_{512};
    // Results stay private to the original caller and the current account.
    struct Task;
    QCache<QString, Task> tasks_{256};
    void taskStatus(const Job& job);
    bool reserve(const Job& job);
    QTimer timer_;
    QThreadPool scheduler_;
    quint64 epoch_ = 0;
    bool polling_ = false;
    std::shared_ptr<MaiSessionScheduleStore> store_;
    bool live(const Job& job) const;
    void finish(const Job& job, const QJsonObject& result, const QString& error = {});
    void fail(const Job& job, const QString& error);
    void approve(const Job& job);
    void execute(const Job& job);
    void sessionCommand(const Job& job);
    void remoteCommand(const Job& job);
    void submit(const QString& thread, const QString& message, const Job& job, const QString& task = {});
};
