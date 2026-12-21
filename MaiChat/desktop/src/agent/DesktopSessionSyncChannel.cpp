#include "agent/DesktopSessionSyncChannel.h"

#include <algorithm>
#include <QFile>
#include <QDir>
#include <QStandardPaths>
#include <QDebug>
#include <QJsonDocument>
#include <QMetaObject>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>
#include <QPointer>
#include <QUuid>

#include "MaiSystemProxy.h"

#ifdef Q_OS_WIN
#include "network/DesktopServiceRoute.h"
#endif

namespace {

QString requestOperation(const QString& path, const QByteArray& method) {
    if (method == "POST" && (path == "session-sync/local.watch" || path == "session-sync/session.submit" || path == "session-sync/session.commit" ||
                             path == "session-sync/session.invoke" || path == "session-sync/session.resolve" ||
                             path == "session-sync/session.query" || path == "session-sync/session.control"))
        return path.section('/', -1);
    if (method == "POST" && path == "session-sync/desktop.signal") return "desktop.signal";
    if (method == "POST" && path == "session-sync/friend-session") return "friend-session";
    if (method == "POST" && path == QStringLiteral("session-sync/presence")) return QStringLiteral("presence");
    if (method == "POST" && path == QStringLiteral("session-sync/send")) return QStringLiteral("send");
    if (method == "POST" && path == QStringLiteral("session-sync/ack")) return QStringLiteral("ack");
    if (method == "POST" && path == QStringLiteral("session-sync/publish")) return QStringLiteral("publish");
    if (method == "GET" && path == QStringLiteral("session-sync/history")) return QStringLiteral("history");
    if (method == "POST" && path == QStringLiteral("session-sync/room-delete")) return QStringLiteral("room-delete");
    return {};
}

QString proxyForUrl(const QUrl& socketUrl) {
    QUrl lookup = socketUrl;
    lookup.setScheme(QStringLiteral("https"));
#ifdef Q_OS_WIN
    const DesktopServiceProxyRoute route = DesktopServiceRoute::current(DesktopServiceRoute::configured(lookup));
    if (route.mode == DesktopServiceProxyMode::Unsupported || route.mode == DesktopServiceProxyMode::Unavailable)
        return QStringLiteral("unsupported");
    return route.proxyUrl;
#else
    const auto proxy = maiSystemProxyForUrl(lookup.toEncoded().toStdString());
    if (proxy.mode == MaiSystemProxyMode::Direct) return {};
    if (proxy.mode != MaiSystemProxyMode::Http || proxy.url.rfind("http://", 0) != 0)
        return QStringLiteral("unsupported");
    return QString::fromStdString(proxy.url);
#endif
}

}  // namespace

DesktopSessionSyncChannel::DesktopSessionSyncChannel(QUrl url, std::function<QString()> bearerProvider, QObject* parent,
                                                     QByteArray trustedCaPem)
    : QObject(parent),
      url_(std::move(url)),
      bearerProvider_(std::move(bearerProvider)),
      trustedCaPem_(std::move(trustedCaPem)) {
    retryTimer_.setInterval(2000);
    connect(&retryTimer_, &QTimer::timeout, this, [this] { startWhenReady(); });
    tokenTimer_.setInterval(10000);
    connect(&tokenTimer_, &QTimer::timeout, this, [this] { refreshBearerNow(); });
}

DesktopSessionSyncChannel::~DesktopSessionSyncChannel() {
    if (socket_) socket_->stop();
}

void DesktopSessionSyncChannel::setCatalogHandler(CatalogHandler handler) {
    catalogHandler_ = std::move(handler);
}

void DesktopSessionSyncChannel::setDeviceHandler(DeviceHandler handler) {
    deviceHandler_ = std::move(handler);
}

void DesktopSessionSyncChannel::setInboxHandler(InboxHandler handler) {
    inboxHandler_ = std::move(handler);
}

void DesktopSessionSyncChannel::setConnectedHandler(StateHandler handler) {
    connectedHandler_ = std::move(handler);
}

void DesktopSessionSyncChannel::setDisconnectedHandler(StateHandler handler) {
    disconnectedHandler_ = std::move(handler);
}

void DesktopSessionSyncChannel::start() {
    if (started_) return;
    started_ = true;
    retryTimer_.start();
    tokenTimer_.start();
    startWhenReady();
}

void DesktopSessionSyncChannel::refreshBearerNow() {
    if (!socket_ || !bearerProvider_) return;
    const QByteArray token = bearerProvider_().toUtf8();
    if (token.isEmpty()) {
        resetConnection(QStringLiteral("账号登录已失效"));
        return;
    }
    if (nodesProvider_) socket_->setNodes(nodesProvider_().toStdString());
    if (!socket_->updateBearer(token.toStdString())) {
        resetConnection(QStringLiteral("账号登录已失效"));
        return;
    }
    if (connected_ && pendingReauthId_.isEmpty() && token != authorizedBearer_) sendReauthorization(token);
}

void DesktopSessionSyncChannel::sendReauthorization(const QByteArray& token) {
    pendingReauthId_ = QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
    pendingReauthBearer_ = token;
    const QJsonObject frame{
        {QStringLiteral("id"), pendingReauthId_},
        {QStringLiteral("op"), QStringLiteral("reauth")},
        {QStringLiteral("body"), QJsonObject{{QStringLiteral("access_token"), QString::fromUtf8(token)}}}};
    const QByteArray bytes = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    if (!socket_->send(bytes.toStdString())) {
        resetConnection(QStringLiteral("设备同步续权失败"));
        return;
    }
    const quint64 generation = generation_;
    const QString id = pendingReauthId_;
    QTimer::singleShot(15000, this, [this, generation, id] {
        if (generation == generation_ && pendingReauthId_ == id) resetConnection(QStringLiteral("设备同步续权超时"));
    });
}

void DesktopSessionSyncChannel::resetConnection(const QString& error) {
    // Only locally generated categories are logged. Never print transport
    // frames, authorization data or host-provided close reasons.
    if (connected_) qInfo() << "[session-sync] connection ended" << error;
    ++generation_;
    proxyLookupPending_ = false;
    if (socket_) {
        socket_->stop();
        socket_.reset();
    }
    connected_ = false;
    connectingBearer_.clear();
    authorizedBearer_.clear();
    pendingReauthBearer_.clear();
    pendingReauthId_.clear();
    failPending(error);
    if (disconnectedHandler_) disconnectedHandler_();
}

void DesktopSessionSyncChannel::startWhenReady() {
    if (socket_ || proxyLookupPending_ || !bearerProvider_) return;
    if (bearerProvider_().isEmpty() || url_.scheme() != QStringLiteral("wss")) return;
    // PAC/WPAD may block. Only immutable URL data crosses to the worker; the
    // QObject owns completion and ignores a result after reset/destruction.
    proxyLookupPending_ = true;
    const quint64 generation = ++generation_;
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, generation] {
        const QString proxy = watcher->result();
        watcher->deleteLater();
        if (generation != generation_) return;
        proxyLookupPending_ = false;
        if (proxy == QStringLiteral("unsupported")) return;
        openConnection(proxy);
    });
    watcher->setFuture(QtConcurrent::run([url = url_] { return proxyForUrl(url); }));
}

void DesktopSessionSyncChannel::openConnection(const QString& proxy) {
    if (socket_ || !bearerProvider_) return;
    // The account may renew or sign out while native proxy discovery runs.
    const QByteArray token = bearerProvider_().toUtf8();
    if (token.isEmpty()) return;
    QByteArray ca = trustedCaPem_;
    if (ca.isEmpty()) {
        Q_INIT_RESOURCE(AuthCertificates);
        QFile certificates(QStringLiteral(":/maichat/auth/cacert.pem"));
        if (!certificates.open(QIODevice::ReadOnly)) return;
        ca = certificates.readAll();
    }
    QPointer<DesktopSessionSyncChannel> guard(this);
    const quint64 generation = generation_;
    connectingBearer_ = token;
    authorizedBearer_.clear();
    pendingReauthBearer_.clear();
    pendingReauthId_.clear();
    socket_ = std::make_unique<MaiSessionSyncSocket>(
        [guard, generation](MaiSessionSyncSocket::Event event, const std::string& detail) {
            if (!guard) return;
            const QByteArray bytes(detail.data(), int(detail.size()));
            QMetaObject::invokeMethod(
                guard,
                [guard, event, bytes, generation] {
                    if (guard && guard->generation_ == generation) guard->consume(event, bytes);
                },
                Qt::QueuedConnection);
        });
    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto path = !directory.isEmpty() && QDir().mkpath(directory)
        ? QDir(directory).filePath("session-local.sqlite") : QString();
    const MaiSessionSyncSocket::Configuration settings{url_.toString(QUrl::FullyEncoded).toStdString(),
                                                       token.toStdString(), ca.toStdString(), proxy.toStdString(), path.toStdString()};
    if (nodesProvider_) socket_->setNodes(nodesProvider_().toStdString());
    if (!socket_->start(settings)) {
        socket_.reset();
        connectingBearer_.clear();
    }
}

void DesktopSessionSyncChannel::request(const QString& path, const QByteArray& method, const QJsonObject& body,
                                        Completion completion) {
    const QString operation = requestOperation(path, method);
    if (operation.isEmpty()) {
        completion({}, QStringLiteral("设备同步连接尚未建立"));
        return;
    }
    if (connected_ && socket_) refreshBearerNow();
    if (!connected_ || !socket_) {
        completion({}, QStringLiteral("设备同步连接尚未建立"));
        return;
    }
    if (!pendingReauthId_.isEmpty()) {
        completion({}, QStringLiteral("账号正在续权，请稍后重试"));
        return;
    }
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces).remove(QLatin1Char('-'));
    QJsonObject content = body;
    if (operation == "presence" && desktopHandler_) content.insert("remote_desktop", 1);
    const QJsonObject frame{
        {QStringLiteral("id"), id}, {QStringLiteral("op"), operation}, {QStringLiteral("body"), content}};
    const QByteArray bytes = QJsonDocument(frame).toJson(QJsonDocument::Compact);
    QList<QByteArray> packets;
    const auto rows = body["sessions"].toArray();
    if (operation == "presence" && (rows.size() > 200 || bytes.size() > 96 * 1024)) {
        // A directory replaces the previous snapshot only after the last
        // chunk arrives. Never send a truncated ordinary presence.
        auto page = content;
        page.remove("sessions");
        for (int first = 0; first < rows.size(); first += 80) {
            QJsonArray slice;
            for (int i = first; i < rows.size() && i < first + 80; ++i) slice.append(rows.at(i));
            page.insert("page",first);
            page.insert("rows",slice);
            page.insert("final",first + slice.size() == rows.size());
            packets.append(QJsonDocument(QJsonObject{{"id",id},{"op",operation},{"body",page}})
                               .toJson(QJsonDocument::Compact));
        }
    } else packets.append(bytes);
    if (packets.isEmpty() || rows.size() > 4096 || std::any_of(packets.cbegin(), packets.cend(),
        [&operation](const auto& packet) {
            const int limit = operation == "session.resolve" ? 800 : 96;
            return packet.isEmpty() || packet.size() > limit * 1024;
        })) {
        completion({}, QStringLiteral("设备同步请求过大"));
        return;
    }
    pending_.insert(id, std::move(completion));
    for (const auto& packet : packets) {
        if (socket_->send(packet.toStdString())) continue;
        const Completion failed = pending_.take(id);
        failed({}, QStringLiteral("设备同步连接中断"));
        return;
    }
    const bool historyRead = body.value(QStringLiteral("kind")) == QStringLiteral("history_request");
    QTimer::singleShot(15000, this, [this, id, historyRead] {
        if (!pending_.contains(id)) return;
        directories_.remove(id);
        const Completion expired = pending_.take(id);
        expired({}, historyRead ? QStringLiteral("会话读取超时，请稍后重试")
                                : QStringLiteral("操作状态未知，请先查看所属设备会话记录"));
    });
}

void DesktopSessionSyncChannel::consume(MaiSessionSyncSocket::Event event, const QByteArray& bytes) {
    if (event == MaiSessionSyncSocket::Event::Connected) {
        connected_ = true;
        qInfo() << "[session-sync] connection established";
        authorizedBearer_ = connectingBearer_;
        connectingBearer_.clear();
        if (connectedHandler_) connectedHandler_();
        refreshBearerNow();
        return;
    }
    if (event == MaiSessionSyncSocket::Event::Disconnected || event == MaiSessionSyncSocket::Event::Error) {
        resetConnection(QStringLiteral("设备同步连接中断"));
        return;
    }
    if (event != MaiSessionSyncSocket::Event::Message) return;
    const QJsonDocument document = QJsonDocument::fromJson(bytes);
    if (!document.isObject()) return;
    QJsonObject frame = document.object();
    const QString type = frame.value(QStringLiteral("type")).toString();
    const QString directoryId = frame["id"].toString();
    if (type == "directory") {
        if (!directoryId.isEmpty() && !pending_.contains(directoryId)) return;
        auto& rows = directories_[directoryId];
        if (frame["offset"].toInt(-1) == 0) rows = {};
        const auto chunk = frame["sessions"].toArray();
        if (frame["offset"].toInt(-1) != rows.size() || chunk.size() > 500 || rows.size() >= 32768)
            return resetConnection(tr("会话目录分页异常"));
        for (auto row : chunk) rows.append(row);
        return;
    }
    if (frame.contains("directorySize")) {
        if (!directoryId.isEmpty() && !pending_.contains(directoryId)) return;
        const auto rows = directories_.take(directoryId);
        if (frame["directorySize"].toInt(-1) != rows.size()) return resetConnection(tr("会话目录不完整"));
        if (type == "catalog") frame.insert("sessions",rows);
        else {
            auto body = frame["body"].toObject();
            body.insert("sessions",rows);
            frame.insert("body",body);
        }
    }
    if (type == "desktop.signal") {
        if (desktopHandler_) desktopHandler_(frame["from"].toString(), frame["signal"].toObject());
        return;
    }
    if (type == QStringLiteral("catalog")) {
        if (catalogHandler_) catalogHandler_(frame.value(QStringLiteral("sessions")).toArray());
        if (deviceHandler_) deviceHandler_(frame.value(QStringLiteral("devices")).toArray());
    } else if (type == "room.update" || type == "room.unread") {
        if (inboxHandler_) inboxHandler_(QJsonArray{frame});
    } else if (type == QStringLiteral("inbox")) {
        if (inboxHandler_) inboxHandler_(frame.value(QStringLiteral("messages")).toArray());
    } else if (type == QStringLiteral("response")) {
        const QString id = frame.value(QStringLiteral("id")).toString();
        if (id == pendingReauthId_ && !id.isEmpty()) {
            if (frame.value(QStringLiteral("status")).toInt() != 200) {
                resetConnection(QStringLiteral("设备同步续权失败"));
                return;
            }
            authorizedBearer_ = pendingReauthBearer_;
            pendingReauthBearer_.clear();
            pendingReauthId_.clear();
            refreshBearerNow();
            return;
        }
        if (!pending_.contains(id)) return;
        const Completion completion = pending_.take(id);
        const QJsonObject body = frame.value(QStringLiteral("body")).toObject();
        const int status = frame.value(QStringLiteral("status")).toInt();
        completion(status == 200 ? body : QJsonObject{},
                   status == 200 ? QString()
                                 : body.value(QStringLiteral("error")).toString(QStringLiteral("设备同步请求失败")));
    }
}

void DesktopSessionSyncChannel::failPending(const QString& error) {
    const auto pending = pending_;
    pending_.clear();
    directories_.clear();
    for (const Completion& completion : pending) completion({}, error);
}
