#include <websocketpp/client.hpp>
#include <websocketpp/config/core_client.hpp>
#include "connector/HostCodexTransport.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFileInfo>
#include <QDir>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>
#include <utility>
namespace {
constexpr int maxFrame = 16 * 1024 * 1024;
}

// 'app-server proxy' is a byte tunnel to an existing local Unix socket.
// It expects an HTTP upgrade followed by WebSocket frames, unlike --stdio.
// Use the existing websocketpp codec with process pipes as its only I/O.
class HostCodexTransport::Socket {
    using Client = websocketpp::client<websocketpp::config::core_client>;

  public:
    Client client;
    Client::connection_ptr connection;
    bool open(HostCodexTransport* owner) {
        client.clear_access_channels(websocketpp::log::alevel::all);
        client.clear_error_channels(websocketpp::log::elevel::all);
        client.set_max_message_size(maxFrame);
        websocketpp::lib::error_code ec;
        connection = client.get_connection("ws://localhost/", ec);
        if (ec || !connection) return false;
        connection->set_write_handler([owner](auto, const char* data, size_t size) {
            if (!owner->process_ || owner->process_->write(data, qint64(size)) != qint64(size))
                return websocketpp::error::make_error_code(websocketpp::error::general);
            return websocketpp::lib::error_code{};
        });
        connection->set_open_handler([owner](auto) { emit owner->connected(); });
        connection->set_message_handler([owner](auto, Client::message_ptr frame) {
            owner->decode(QByteArray::fromStdString(frame->get_payload()));
        });
        connection->set_fail_handler([owner](auto) { owner->fail(tr("本机后台握手失败")); });
        connection->set_close_handler([owner](auto) { owner->fail(tr("本机后台已关闭连接")); });
        connection->start();
        return true;
    }
};

HostCodexTransport::HostCodexTransport(QObject* parent) : QObject(parent) {}
HostCodexTransport::~HostCodexTransport() { stop(); }

#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
namespace {
// Keep this tree separate from ~/.codex and the embedded backend's account
// storage. Only an opaque account partition is used as a path component.
QString connectorRoot(const QString& account) {
    if (account.trimmed().isEmpty()) return {};
#ifdef Q_OS_WIN
    // Local AppData is per Windows user and independent of the CLI and embedded Agent.
    const auto base = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA"));
    if (base.isEmpty() || !QDir::isAbsolutePath(base) || !QFileInfo(base).isDir()) return {};
#else
    const auto base = QDir::home().filePath("Library/Application Support");
#endif
    const auto digest = QCryptographicHash::hash(account.toUtf8(), QCryptographicHash::Sha256).toHex().left(24);
    return QDir(base).filePath(QStringLiteral("MaiChat/Connector/") + QString::fromLatin1(digest));
}

bool prepareProfile(const QString& root) {
    if (root.isEmpty()) return false;
    const QDir dir(root);
    // Do not follow a redirected component into .codex or another account.
    const auto container = QFileInfo(root).absolutePath();
    for (const auto& path : {QFileInfo(container).absolutePath(), container, root,
                             dir.filePath("home"), dir.filePath("workspace")}) {
        const QFileInfo info(path);
        if (info.isSymLink() || info.isJunction() || !QDir().mkpath(path,
                QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner)) return false;
    }
    return true;
}
}  // namespace
#endif

QString HostCodexTransport::defaultWorkspace(const QString& account) {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const auto root = connectorRoot(account);
    if (!root.isEmpty()) return QDir(root).filePath("workspace");
#else
    Q_UNUSED(account);
#endif
    return {};
}

bool HostCodexTransport::matchesProfile(const QString& reportedHome) const {
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    // A proxy can attach to an already running server with a different profile.
    // Check the handshake before reading any account, login or thread data.
    if (!process_ || reportedHome.isEmpty()) return false;
    const QFileInfo expected(process_->processEnvironment().value("CODEX_HOME"));
    const QFileInfo actual(reportedHome);
    return actual.isAbsolute() && actual.isDir() && expected.isDir() &&
           !expected.isSymLink() && !expected.isJunction() && actual == expected;
#else
    Q_UNUSED(reportedHome);
    return true;
#endif
}

QString HostCodexTransport::locate() {
    QDir bin(QCoreApplication::applicationDirPath());
#if defined(Q_OS_MACOS)
    // Never search Homebrew, npm, PATH or the separate Codex.app.
    const QString relative = bin.dirName() == "MacOS"
        ? QStringLiteral("../Resources/connector/bin/codex") : QStringLiteral("connector/bin/codex");
    const QFileInfo file(QDir::cleanPath(bin.filePath(relative)));
#elif defined(Q_OS_WIN)
    const QFileInfo file(bin.filePath("connector/bin/codex.exe"));
#else
    const QFileInfo file(QStandardPaths::findExecutable("codex"));
#endif
    return file.isAbsolute() && file.isFile() && file.isExecutable() && !file.isSymLink()
        ? file.absoluteFilePath() : QString();
}

void HostCodexTransport::start(const QString& executable, bool attach, const QString& socketPath,
                               const QString& account) {
    stop();
    socket_.reset();
    QFileInfo f(executable);
    if (!f.isAbsolute() || !f.isFile() || !f.isExecutable()
#ifdef Q_OS_WIN
        || f.suffix().compare("exe", Qt::CaseInsensitive)
#endif
    ) {
        emit closed(tr("找不到可运行的 Codex，请检查安装"));
        return;
    }
    if (attach && !socketPath.isEmpty() && !QDir::isAbsolutePath(socketPath)) {
        emit closed(tr("请输入本机套接字的绝对路径"));
        return;
    }
    auto env = QProcessEnvironment::systemEnvironment();
    QString workspace = QDir::homePath();
    auto path = f.absolutePath() + QDir::listSeparator() + env.value("PATH");
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    const auto root = connectorRoot(account);
    if (!prepareProfile(root)) {
        emit closed(tr("无法创建独立的 Codex 连接器目录"));
        return;
    }
    // Scope all overrides to this child. A launching terminal may already
    // point at an unrelated profile, state database, thread or credentials.
    for (const QString& key : env.keys())
        if (key.startsWith("CODEX_", Qt::CaseInsensitive)) env.remove(key);
    env.remove("OPENAI_API_KEY");
    const auto home = QDir(root).filePath("home");
    workspace = QDir(root).filePath("workspace");
    env.insert("CODEX_HOME", home);
    env.insert("CODEX_SQLITE_HOME", home);
    env.insert("PWD", workspace);
    const auto toolsPath = QDir::cleanPath(f.dir().filePath("../codex-path"));
    path = f.absolutePath() + QDir::listSeparator() + toolsPath + QDir::listSeparator() + env.value("PATH");
#else
    Q_UNUSED(account);
    for (auto k : {"CODEX_ORIGINATOR", "CODEX_SEND_CODEX_HEADERS", "CODEX_USER_AGENT",
                   "CODEX_INTERNAL_ORIGINATOR_OVERRIDE"})
        env.remove(k);
#endif
    auto* p = process_ = new QProcess(this);
    p->setWorkingDirectory(workspace);
    env.insert("PATH", path);
    p->setProcessEnvironment(env);
    p->setStandardErrorFile(QProcess::nullDevice());
    connect(p, &QProcess::errorOccurred, this, [this](auto) { fail(tr("无法连接 Codex，请检查安装路径和版本")); });
    connect(p, &QProcess::finished, this, [this] { fail(tr("Codex 已断开，请重新连接")); });
    connect(p, &QProcess::readyReadStandardOutput, this, &HostCodexTransport::receive);
    connect(p, &QProcess::started, this, [this, attach] {
        if (!attach) {
            emit connected();
            return;
        }
        socket_ = std::make_unique<Socket>();
        if (!socket_->open(this)) fail(tr("无法访问本机 Codex 后台"));
    });
    QStringList args{"app-server", attach ? "proxy" : "--stdio"};
    if (attach && !socketPath.isEmpty()) args << "--sock" << socketPath;
    p->start(f.absoluteFilePath(), args);
}

void HostCodexTransport::stop() {
    buffer_.clear();
    if (!process_) return;
    auto* old = std::exchange(process_, nullptr);
    disconnect(old, nullptr, this, nullptr);
    // Closing a proxy must never terminate the already running server. Only
    // retire the child pipe we own. Do not block the UI during shutdown.
    old->setParent(QCoreApplication::instance());
    connect(old, &QProcess::finished, old, &QObject::deleteLater);
    old->closeWriteChannel();
    if (old->state() == QProcess::NotRunning)
        old->deleteLater();
    else
        QTimer::singleShot(2000, old, [old] {
            if (old->state() != QProcess::NotRunning) old->kill();
        });
}

void HostCodexTransport::fail(const QString& reason) {
    if (!process_) return;
    stop();
    emit closed(reason);
}

bool HostCodexTransport::send(const QJsonObject& message) {
    if (!process_ || process_->state() != QProcess::Running || process_->bytesToWrite() > maxFrame) return false;
    const auto frame = QJsonDocument(message).toJson(QJsonDocument::Compact);
    if (frame.size() > maxFrame) return false;
    if (!socket_) return process_->write(frame + '\n') == frame.size() + 1;
    return !socket_->connection->send(frame.toStdString(), websocketpp::frame::opcode::text);
}

void HostCodexTransport::decode(const QByteArray& bytes) {
    const auto doc = QJsonDocument::fromJson(bytes);
    if (!doc.isObject()) return fail(tr("Codex 返回了无法解析的数据"));
    emit message(doc.object());
}

void HostCodexTransport::receive() {
    auto* p = process_;
    if (!p) return;
    if (socket_) {
        const auto bytes = p->readAllStandardOutput();
        if (socket_->connection->read_all(bytes.constData(), bytes.size()) != size_t(bytes.size()))
            fail(tr("本机 Codex 后台连接异常"));
        return;
    }
    buffer_ += p->readAllStandardOutput();
    int lines = 0;
    while (process_ == p && ++lines <= 64) {
        const auto end = buffer_.indexOf('\n');
        if (end > maxFrame || (end < 0 && buffer_.size() > maxFrame)) return fail(tr("Codex 返回数据过大"));
        if (end < 0) return;
        const auto line = buffer_.left(end);
        buffer_.remove(0, end + 1);
        if (!line.trimmed().isEmpty()) decode(line);
    }
    if (process_ == p && !buffer_.isEmpty()) QTimer::singleShot(0, this, [this] { receive(); });
}
