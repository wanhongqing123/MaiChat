// Qt bridge around the shared C++ Session WebSocket client.
#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>

#include <functional>
#include <memory>

#include "../../../IM/SessionTransport.h"

class DesktopSessionSyncChannel final : public QObject {
public:
    using Factory = std::function<std::unique_ptr<IM::SessionTransport>(IM::SessionTransport::Handler)>;
    using Completion = std::function<void(const QJsonObject&, const QString&)>;
    using CatalogHandler = std::function<void(const QJsonArray&)>;
    using DeviceHandler = std::function<void(const QJsonArray&)>;
    using InboxHandler = std::function<void(const QJsonArray&)>;
    using StateHandler = std::function<void()>;

    DesktopSessionSyncChannel(QUrl url, std::function<QString()> bearerProvider, QObject* parent = nullptr,
                              QByteArray trustedCaPem = {}, Factory factory = {});
    ~DesktopSessionSyncChannel() override;

    void setNodesProvider(std::function<QByteArray()> provider) { nodesProvider_ = std::move(provider); }
    void setCatalogHandler(CatalogHandler handler);
    using StudioHandler = std::function<void(const QString&, const QJsonObject&)>;
    void setStudioHandler(StudioHandler handler) { studioHandler_ = std::move(handler); }
    void setDeviceHandler(DeviceHandler handler);
    void setInboxHandler(InboxHandler handler);
    using DesktopHandler = std::function<void(const QString&, const QJsonObject&)>;
    void setDesktopHandler(DesktopHandler handler) { desktopHandler_ = std::move(handler); }
    void setConnectedHandler(StateHandler handler);
    void setDisconnectedHandler(StateHandler handler);
    void start();
    void refreshBearerNow();
    void request(const QString& path, const QByteArray& method, const QJsonObject& body, Completion completion);

private:
    void startWhenReady();
    void openConnection(const QString& proxy);
    void sendReauthorization(const QByteArray& token);
    void resetConnection(const QString& error);
    void consume(IM::SessionTransport::Event event, const QByteArray& bytes);
    void failPending(const QString& error);

    const Factory factory_;
    QUrl url_;
    std::function<QString()> bearerProvider_;
    std::function<QByteArray()> nodesProvider_;
    QByteArray trustedCaPem_;
    std::unique_ptr<IM::SessionTransport> socket_;
    QTimer retryTimer_;
    QTimer tokenTimer_;
    QHash<QString, Completion> pending_;
    QHash<QString, QJsonArray> directories_;
    CatalogHandler catalogHandler_;
    StudioHandler studioHandler_;
    DeviceHandler deviceHandler_;
    InboxHandler inboxHandler_;
    DesktopHandler desktopHandler_;
    StateHandler connectedHandler_;
    StateHandler disconnectedHandler_;
    bool started_ = false;
    bool connected_ = false;
    bool proxyLookupPending_ = false;
    quint64 generation_ = 0;
    QByteArray connectingBearer_;
    QByteArray authorizedBearer_;
    QByteArray pendingReauthBearer_;
    QString pendingReauthId_;
};
