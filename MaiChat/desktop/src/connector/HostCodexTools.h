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

class HostCodexConnection;
class HostCodexSource;
class DesktopSessionSyncCoordinator;
class MaiSharedToolService;
class MaiSessionScheduleStore;
class MaiToolRegistry;

// Owner-thread bridge for the bundled CLI. The CLI receives declarations only.
// Only this account's live client can admit a request and respond to its RPC.
class HostCodexTools final : public QObject {
  public:
    using Current = std::function<bool()>;
    HostCodexTools(HostCodexConnection* host, std::shared_ptr<MaiSharedToolService> service, Current current,
                   QObject* parent);
    ~HostCodexTools() override;
    std::function<QString(const QString&)> groupName;
    bool enabled() const { return enabled_; }
    void setEnabled(bool enabled);
    void setSync(DesktopSessionSyncCoordinator* sync);
    void receiveResult(const QJsonObject& session, const QJsonObject& payload);

  private:
    struct Call;
    struct Input;
    using Job = std::shared_ptr<Call>;
    QPointer<HostCodexConnection> host_;
    QPointer<DesktopSessionSyncCoordinator> sync_;
    std::shared_ptr<MaiSharedToolService> service_;
    std::shared_ptr<MaiToolRegistry> accountTools_;
    Current current_;
    QString settingsKey_;
    bool enabled_ = false;
    QJsonArray specs_;
    QHash<QString, QJsonObject> schemas_;
    QHash<QString, Job> jobs_;
    QHash<QString, std::shared_ptr<Input>> inputs_;
    QCache<QString, QJsonObject> processed_{512};
    QCache<QString, QJsonObject> historyPages_{128};
    bool reserve(const Job& job);
    QTimer timer_;
    QThreadPool scheduler_;
    quint64 epoch_ = 0;
    bool polling_ = false;
    bool catalogReady_ = false;
    std::shared_ptr<MaiSessionScheduleStore> store_;
    bool active() const;
    bool privateRoom(const QString& thread) const;
    void start(const QJsonObject& request, HostCodexSource* source);
    void cancel(HostCodexSource* source, const QJsonValue& request);
    bool live(const Job& job) const;
    void finish(const Job& job, const QJsonObject& result, const QString& error = {});
    void fail(const Job& job, const QString& error);
    void approve(const Job& job);
    void execute(const Job& job);
    void sessionCommand(const Job& job);
    void remoteCommand(const Job& job);
    void submit(const QString& thread, const QString& message, const Job& job, const QString& task = {});
    void poll();
    void reset();
};
