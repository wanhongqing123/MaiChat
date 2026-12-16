#pragma once
#include <QDir>
#include <QJsonObject>
#include <QProcess>
#include <QTimer>
#include <functional>
#include <memory>

// Both desktop engines read only their own workspace, using fixed Git options.
inline void readConversationDiff(QObject* owner, const QString& cwd, const QString& arg, std::function<void(QJsonObject)> reply) {
    const auto failure = [](const QString& text) { return QJsonObject{{"error", text}}; };
    const auto success = [](const QString& text) { return QJsonObject{{"ok", true}, {"text", text}}; };
    if (!arg.isEmpty() && arg != "--cached" && arg != "--staged")
        return reply(failure(QObject::tr("使用 /diff 或 /diff --cached")));
    if (!QDir::isAbsolutePath(cwd) || !QDir(cwd).exists())
        return reply(failure(QObject::tr("工作目录不可用")));
    auto* git = new QProcess(owner);
    git->setWorkingDirectory(cwd);
    git->setStandardErrorFile(QProcess::nullDevice());
    auto data = std::make_shared<QByteArray>();
    constexpr int limit = 128 * 1024;
    auto drain = [git, data] {
        const auto bytes = git->readAllStandardOutput();
        if (data->size() <= limit) data->append(bytes.left(limit + 1 - data->size()));
        if (data->size() > limit) git->kill();
    };
    QObject::connect(git, &QProcess::readyReadStandardOutput, git, drain);
    QObject::connect(git, &QProcess::errorOccurred, git, [git, reply, failure](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        git->deleteLater();
        reply(failure(QObject::tr("无法启动 Git")));
    });
    QObject::connect(git, &QProcess::finished, git, [git, data, drain, reply, failure, success](int code, QProcess::ExitStatus status) {
        drain();
        git->deleteLater();
        if (data->size() > limit)
            return reply(success(QString::fromUtf8(data->left(limit)) + QObject::tr("\n…差异已截断")));
        if (code != 0 || status != QProcess::NormalExit)
            return reply(failure(QObject::tr("读取差异失败，请检查工作目录是否为已有提交的 Git 仓库")));
        reply(success(data->isEmpty() ? QObject::tr("没有已跟踪文件的差异") : QString::fromUtf8(*data)));
    });
    QTimer::singleShot(12000, git, [git] { if (git->state() != QProcess::NotRunning) git->kill(); });
    git->start("git", {"--no-pager", "-c", "core.fsmonitor=false", "diff", "--no-ext-diff", "--no-textconv",
                       "--no-color", arg.isEmpty() ? "HEAD" : "--cached", "--"});
}
