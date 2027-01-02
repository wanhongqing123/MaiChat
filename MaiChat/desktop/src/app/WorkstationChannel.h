#pragma once

#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <functional>

// One subscription per signed-in owner. The adapter authenticates the sender
// and binds download and settlement to that exact installation and login.
class WorkstationChannel : public QObject {
public:
    struct Device {
        QString name, im, platform;
        qint64 expires = 0;
        QString grant;
        // Display hint only. Older rosters omit presence and retain the
        // existing grant-based appearance. An offline inbox can still accept mail.
        bool online = true;
        // Controls must never fall through to the legacy chat transport.
        bool native = false;
    };
    using Roster = QMap<QString, Device>;
    using Reply = std::function<void(QJsonObject, QString)>;
    using Loader = std::function<void(Reply)>;
    using Relay = std::function<void(QString, QJsonObject, std::function<void(int, QJsonObject)>)>;
    enum class Submission { Accepted, Failed, Unknown };
    using Submitted = std::function<void(Submission)>;
    enum class Outcome { Stored, Retry, Downloading };
    using Finish = std::function<void(bool)>;
    struct Delivery {
        QString sender;
        QByteArray data;
        bool projection = false;
        QString name;
        qint64 size = 0;
        std::function<void(QString, Finish)> download;
        // Only asynchronous downloads need this continuation. Old transports
        // have no server settlement and leave it empty.
        Finish settle;
    };
    using Receiver = std::function<Outcome(const Delivery&)>;
    using Changed = std::function<void(const Roster&, const QString&)>;
    virtual void subscribe(Changed roster, Receiver receive) = 0;
    virtual void setRelay(Relay relay) = 0;
    virtual void configure(QString owner, QString login, Loader loader) = 0;
    virtual void refresh() = 0;
    // Session lists, input and files use the existing correlated envelope.
    virtual void send(const QString& device, const QByteArray& frame, const QString& path, const QString& name,
                      Submitted done) = 0;
};
