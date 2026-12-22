#pragma once
#include <QObject>
#include <QJsonObject>
#include <QProcess>
#include <memory>

// External Codex is a packaged CLI, independent of the embedded native agent.
class HostCodexTransport final : public QObject {
    Q_OBJECT
  public:
    explicit HostCodexTransport(QObject* parent = nullptr);
    ~HostCodexTransport() override;
    static QString locate();
    static QString defaultWorkspace(const QString& account);
    void start(const QString& executable, bool attach, const QString& socketPath, const QString& account);
    bool matchesProfile(const QString& reportedHome) const;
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
