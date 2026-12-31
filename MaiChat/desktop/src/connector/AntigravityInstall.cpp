#include "connector/AntigravityInstall.h"
#include "im/DesktopCurlAttachmentDownload.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QFileInfo>
#include <QObject>

namespace AntigravityInstall {
namespace {
// Pin each complete tuple from agentclientprotocol/registry antigravity-acp
// 1.6.2. Never interpret a remote command, manifest or installer script.
struct Asset { QByteArray url, digest; };
Asset package() {
#if defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
    return {"https://storage.googleapis.com/antigravity-public/antigravity-cli/1.6.2-5702762789470208/windows-x64/cli_windows_x64.exe",
            "3f01a04dff7563f0d88090016de55a3efcbc30fce91b129b0e74565474eb1054"};
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_ARM_64)
    return {"https://storage.googleapis.com/antigravity-public/antigravity-cli/1.6.2-5702762789470208/windows-arm/cli_windows_arm64.exe",
            "ca742caff430143c711c7d8742351ec5a40683a6160f6b9649d47fb36ccc8e3e"};
#elif defined(Q_OS_MACOS) && defined(Q_PROCESSOR_ARM_64)
    return {"https://storage.googleapis.com/antigravity-public/antigravity-cli/1.6.2-5702762789470208/darwin-arm/cli_mac_arm64.tar.gz",
            "4efcdc73c64d8b4021f0eab2b448da902fad8d7398c632fc32de66964e82e59a"};
#elif defined(Q_OS_MACOS) && defined(Q_PROCESSOR_X86_64)
    return {"https://storage.googleapis.com/antigravity-public/antigravity-cli/1.6.2-5702762789470208/darwin-x64/cli_mac_x64.tar.gz",
            "a721cb3281d1e503a5e176f2ad6747f163e4a9c89b2293fcc5b2105f1967c2e3"};
#else
    return {};
#endif
}
QString program() {
#ifdef Q_OS_WIN
    return "agy.exe";
#else
    return "agy";
#endif
}
QString executable(const QString& path) {
    QFileInfo f(path);
    if (!f.isAbsolute() || !f.isFile() || !f.isExecutable()) return {};
#ifdef Q_OS_WIN
    if (!path.endsWith(".exe", Qt::CaseInsensitive) || path.startsWith("//")) return {};
#endif
    return f.canonicalFilePath();
}
}

QString managed() {
    const auto root = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto hash = package().digest;
    if (root.isEmpty() || hash.isEmpty()) return {};
    return root + "/connectors/antigravity/" + QString::fromLatin1(hash.left(12)) + "/" + program();
}

QString locate() {
    QStringList dirs;
#ifdef Q_OS_WIN
    const auto local = QDir::fromNativeSeparators(qEnvironmentVariable("LOCALAPPDATA"));
    if (!local.isEmpty()) dirs << local + "/agy/bin";
#else
    dirs << QDir::homePath() + "/.local/bin" << "/opt/homebrew/bin" << "/usr/local/bin";
#endif
    // Do not search the project, current directory or relative PATH entries.
    dirs += qEnvironmentVariable("PATH").split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (const auto& dir : dirs) {
        if (!QDir::isAbsolutePath(dir) || QDir(dir) == QDir::current()) continue;
        const auto path = executable(QDir(dir).filePath(program()));
        if (!path.isEmpty()) return path;
    }
    return executable(managed());
}

bool verified(const QString& file) {
    QFile f(file);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    return f.open(QIODevice::ReadOnly) && hash.addData(&f) && hash.result().toHex() == package().digest;
}

QString stage(const std::shared_ptr<MaiDownloadCancel>& cancel, const QString& directory) {
    if (!cancel || package().url.isEmpty()) return QObject::tr("无法准备下载。");
    const auto path = QDir(directory).filePath("payload");
    // Share MaiChat's HTTPS trust roots, proxy policy and atomic transfer.
    const auto result = DesktopCurlAttachmentDownload::perform(
        QUrl::fromEncoded(package().url), path, 768LL * 1024 * 1024, {}, cancel, 60 * 60 * 1000);
    if (!result.ok())
        return QObject::tr("从 Google 下载失败，请检查网络后重试。");
    return unpack(directory);
}

QString unpack(const QString& directory) {
    const auto path = QDir(directory).filePath("payload");
    if (!verified(path)) return QObject::tr("安装文件校验失败，已停止安装。");
    QString binary = path;
#ifdef Q_OS_MACOS
    // Extract only the registry entry from the verified Google archive.
    QProcess tar;
    binary = QDir(directory).filePath("antigravity");
    tar.setStandardOutputFile(binary);
    tar.start("/usr/bin/tar", {"-xOzf", path, "antigravity"});
    if (!tar.waitForFinished(90000) || tar.exitStatus() != QProcess::NormalExit ||
        tar.exitCode() || QFileInfo(binary).size() <= 0) return QObject::tr("解压 Antigravity 失败。");
#endif
    if (!QFile::setPermissions(binary, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner) ||
        !QFile::rename(binary, QDir(directory).filePath("verified")))
        return QObject::tr("无法保存连接器，请检查目录权限或使用本机安装。");
    return {};
}
}
