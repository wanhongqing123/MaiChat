#pragma once
#include "im/RemoteIMClient.h"
#include "../../../MaiIM/MaiIM.h"
#include <QJsonObject>
#include <QMap>
#include <QSet>

// Each authorized installation is a managed friend. Its conversations keep
// separate identities and must not enter the ordinary one-to-one IM store.
class StudioSessions final : public QObject {
    Q_OBJECT
  public:
    using Reply = std::function<void(QJsonObject, QString)>;
    using Relay = std::function<void(QString, QJsonObject, std::function<void(int,QJsonObject)>)>;
    void setRelay(Relay relay) { relay_ = std::move(relay); }
    using Loader = std::function<void(Reply)>;
    explicit StudioSessions(RemoteIMClient& client, QObject* parent = nullptr);
    void configure(QString owner, QString human, Loader loader);
    void refresh();
    void list(const QString& device);
    bool select(const QString& key);
    void leave();
    QString send(QString text, const QString& path, bool image);
    void saveDraft(const QString& text, const QString& path, bool image, int position);
    QJsonObject draft() const;
    QString selected() const { return selected_; }
    QString currentDevice() const { return device_; }
    QString title() const;
    QList<RemoteIMMessage> messages() const;
    struct Item {
        QString key, sessionId, title, detail;
        int unread = 0;
    };
    QList<Item> entries() const;
    int unread() const;
    QString notice() const { return notice_; }
    struct Friend {
        QString device, im, name, platform;
        int unread = 0;
        int avatarNumber = 0;
    };
    QList<Friend> friends(const QString& nickname) const;
    QString friendName(const QString& device, const QString& nickname) const;
    void setReading(bool reading);
  signals:
    void changed();
    void problem(const QString& message);

  private:
    struct Device {
        QString name, im, platform;
        qint64 expires;
        bool native = false;
        QString grant;
    };
    struct Catalog {
        QString id;
        QMap<QString, QString> entries;
    };
    bool active(const QString& device) const;
    QString key(const QString& device, const QString& session) const;
    bool persist(const QString& key);
    void updateRoster(const QJsonObject& result, const QString& error);
    void installRelay();
    void poll(quint64 generation);
    void drive(MaiIM::Step step, QString path, Reply done);
    MaiIM::MessageManager::Transport studioTransport(const QString& device, const Device& peer);
    enum class Submission { Accepted, Failed, Unknown };
    using Submitted = std::function<void(Submission)>;
    void sendToDevice(const QString& device, const QByteArray& data, const QString& path,
                      const QString& name, Submitted done);
    void acceptMail(const MaiIM::Message& message);
    void acknowledge(const QString& id);
    void postpone(const QString& id);
    Relay relay_;
    qint64 nextRoster_ = 0;
    bool stored_ = true;
    std::shared_ptr<MaiIM::Client> inbox_;
    QJsonObject nativePeers_, nativeGrants_;
    void receive(const QString& login, const QString& sender, const QByteArray& bytes, const QString& url,
                 const QString& name, qint64 size, const QJsonObject& mail = {});
    void completed(const QString& key, const QString& id, Submission status);
    void load(const QString& key);
    void commitRows(const QString& key, QJsonArray rows, bool incoming);
    RemoteIMClient& client_;
    Loader loader_;
    QString owner_, human_, root_, device_, selected_, notice_;
    QMap<QString, Device> devices_;
    QMap<QString, Catalog> pending_;
    QMap<QString, QJsonObject> rooms_;
    QSet<QString> downloading_;
    quint64 generation_ = 0, refreshID_ = 0;
    // Offline C2C delivery can precede the first authenticated roster response.
    // Keep only a bounded, memory-only backlog for this login.
    QList<std::function<void()>> waitingForRoster_;
    bool refreshing_ = false;
    bool reading_ = false;
};
