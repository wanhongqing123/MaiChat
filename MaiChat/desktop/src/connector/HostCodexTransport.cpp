#include <websocketpp/client.hpp>
#include <websocketpp/config/core_client.hpp>
#include "connector/HostCodexTransport.h"
#include <QCoreApplication>
#include <QDir>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QTimer>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <appmodel.h>
#include <vector>
#endif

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

QString HostCodexTransport::locate() {
    QStringList candidates;
#ifdef Q_OS_WIN
    const QString arch =
#ifdef Q_PROCESSOR_ARM_64
        "arm64";
#else
        "x64";
#endif
    const auto triple = arch == "arm64" ? "aarch64-pc-windows-msvc" : "x86_64-pc-windows-msvc";
    candidates << QStandardPaths::findExecutable("codex.exe");
    for (const auto& root : qEnvironmentVariable("PATH").split(';', Qt::SkipEmptyParts)) {
        const auto base = root + "/node_modules/@openai/codex/";
        const auto platform = "node_modules/@openai/codex-win32-" + arch + "/";
        // npm can nest or hoist the platform package. The launcher also
        // supports bundled vendor files. Older releases used codex/ instead of bin/.
        const auto vendor = QString("vendor/%1/").arg(triple);
        const auto bin = vendor + "bin/codex.exe";
        const auto legacy = vendor + "codex/codex.exe";
        candidates << base + platform + bin << root + "/" + platform + bin << base + bin
                   << base + platform + legacy << base + legacy;
    }
#else
    candidates << QStandardPaths::findExecutable("codex") << "/opt/homebrew/bin/codex" << "/usr/local/bin/codex"
               << "/Applications/Codex.app/Contents/Resources/codex" << QDir::homePath() + "/.local/bin/codex";
#ifdef Q_OS_MACOS
    // Finder does not source shell profiles. Check user installations without
    // executing startup scripts or walking the user's entire home directory.
    const auto home = QDir::homePath();
    candidates << home + "/Applications/Codex.app/Contents/Resources/codex" << home + "/.npm-global/bin/codex"
               << home + "/.volta/bin/codex" << home + "/.real/.bin/node/bin/codex" << home + "/bin/codex";
    const auto addVersions = [&](const QString& base, const QString& suffix) {
        const QDir versions(home + base);
        const auto entries = versions.entryList({"v[0-9]*"}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Time);
        for (const auto& entry : entries) candidates << versions.filePath(entry) + suffix;
    };
    addVersions("/.nvm/versions/node", "/bin/codex");
    addVersions("/Library/Application Support/fnm/node-versions", "/installation/bin/codex");
#endif
#endif
    for (const auto& candidate : candidates) {
        QFileInfo f(candidate);
        if (f.isAbsolute() && f.isFile() && f.isExecutable()) return f.absoluteFilePath();
    }
#ifdef Q_OS_WIN
    // A Store install may have no execution alias. Resolve the current user's
    // registered package only after PATH and npm, without scanning WindowsApps.
    constexpr auto family = L"OpenAI.Codex_2p2nqsd0c76g0";
    UINT32 count = 0, chars = 0;
    if (FindPackagesByPackageFamily(family, PACKAGE_FILTER_HEAD, &count, nullptr, &chars, nullptr, nullptr) !=
            ERROR_INSUFFICIENT_BUFFER || !count || !chars)
        return {};
    std::vector<PWSTR> names(count);
    std::vector<wchar_t> buffer(chars);
    if (FindPackagesByPackageFamily(family, PACKAGE_FILTER_HEAD, &count, names.data(), &chars, buffer.data(), nullptr) !=
        ERROR_SUCCESS)
        return {};
    for (UINT32 i = 0; i < count; ++i) {
        UINT32 length = 0;
        if (GetPackagePathByFullName(names[i], &length, nullptr) != ERROR_INSUFFICIENT_BUFFER || !length) continue;
        std::vector<wchar_t> path(length);
        if (GetPackagePathByFullName(names[i], &length, path.data()) != ERROR_SUCCESS) continue;
        const QFileInfo cli(QDir(QString::fromWCharArray(path.data())), QStringLiteral("app/resources/codex.exe"));
        if (cli.isAbsolute() && cli.isFile() && cli.isExecutable()) return cli.absoluteFilePath();
    }
#endif
    return {};
}

void HostCodexTransport::start(const QString& executable, bool attach, const QString& socketPath) {
    stop();
    socket_.reset();
    QFileInfo f(executable);
    if (!f.isAbsolute() || !f.isFile() || !f.isExecutable()
#ifdef Q_OS_WIN
        || f.suffix().compare("exe", Qt::CaseInsensitive)
#endif
    ) {
        emit closed(tr("Codex 路径无效，清空后可自动查找"));
        return;
    }
    if (attach && !socketPath.isEmpty() && !QDir::isAbsolutePath(socketPath)) {
        emit closed(tr("请输入本机套接字的绝对路径"));
        return;
    }
    auto* p = process_ = new QProcess(this);
    p->setWorkingDirectory(QDir::homePath());
    auto env = QProcessEnvironment::systemEnvironment();
    // Do not pass the embedded engine's branding overrides to the official CLI.
    for (auto k :
         {"CODEX_ORIGINATOR", "CODEX_SEND_CODEX_HEADERS", "CODEX_USER_AGENT", "CODEX_INTERNAL_ORIGINATOR_OVERRIDE"})
        env.remove(k);
    auto path = f.absolutePath() + QDir::listSeparator() + env.value("PATH");
#ifdef Q_OS_MACOS
    // npm launchers use /usr/bin/env node. Keep the chosen installation first.
    path += ":/opt/homebrew/bin:/usr/local/bin";
#endif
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
