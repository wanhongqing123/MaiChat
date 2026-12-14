#pragma once
#include "MaiConversationProtocol.h"
#include "connector/HostCodexTransport.h"
#include <QHash>
#include <QJsonArray>
#include <QSet>

// One connection per desktop page. Native thread IDs and loaded state belong
// to the host, never to the embedded agent's catalog or the phone channel.
class HostCodexSource final : public QObject, public MaiConversationSource {
    Q_OBJECT
  public:
    explicit HostCodexSource(QString account);
    void connectHost(const QString& program, bool attach, const QString& socket = {});
    void disconnectHost();
    void refresh(const QString& cursor = {});
    void selectThread(const QString& id);
    void createThread(const QString& directory);
    MaiConversationCapabilities capabilities() const override;
    void open(const MaiConversationScope&, EventHandler) override;
    void dispatch(MaiConversationCommand) override;
    void close() override;
  signals:
    void connectedChanged(bool connected, const QString& status);
    void catalogPage(const QJsonArray& data, const QString& nextCursor, bool append);
    void selected(const QString& thread, const QString& title);
    void notice(const QString& message);
    void busyChanged(bool busy);

  private:
    using Reply = std::function<void(const QJsonObject&, bool)>;
    HostCodexTransport transport_;
    QString account_, thread_, turn_, pendingInput_, model_, effort_;
    bool ready_ = false, selecting_ = false, fresh_ = false;
    quint64 serial_ = 0, generation_ = 0, sequence_ = 0, catalog_ = 0;
    QHash<QString, Reply> requests_;
    QHash<QString, QJsonValue> approvals_;
    QHash<QString, QStringList> questions_;
    QSet<QString> liveItems_;
    quint64 turnRevision_ = 0;
    std::vector<MaiConversationModelOption> models_;
    MaiConversationScope scope_;
    EventHandler handler_;
    void rpc(const QString& method, QJsonObject params, Reply reply);
    void receive(const QJsonObject&);
    void begin(QString method, const QJsonObject& params);
    void reset(const QString& reason);
    void publish(MaiConversationEventBody body);
    void publishModels(const std::string& request = {});
    void failure(const std::string& request, const QString& message);
    void updateTurn(const QString& id, qint64 started);
    void approval(const QJsonObject&);
    void history(const MaiConversationCommand&, const MaiConversationHistoryRead&);
};
