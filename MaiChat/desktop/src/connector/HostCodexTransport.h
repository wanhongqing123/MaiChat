#pragma once
#include <QObject>
#include <QJsonObject>
#include <QProcess>
#include <memory>

// A client of the user's external Codex installation. No embedded SDK or
// MaiChat credential service participates in this optional desktop connection.
class HostCodexTransport final : public QObject {
    Q_OBJECT
  public:
    explicit HostCodexTransport(QObject* parent = nullptr);
    ~HostCodexTransport() override;
    static QString locate();
    void start(const QString& executable, bool attach, const QString& socketPath = {});
    bool send(const QJsonObject& message);
    void stop();

  signals:
    void connected();
    void message(const QJsonObject& object);
    void closed(const QString& reason);

  private:
    class Socket;
    std::unique_ptr<Socket> socket_;
    QProcess* process_ = nullptr;
    QByteArray buffer_;
    void receive();
    void decode(const QByteArray& bytes);
    void fail(const QString& reason);
};
