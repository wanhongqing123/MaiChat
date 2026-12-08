#pragma once
#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QMutex>
#include <QMutexLocker>
#include <QThread>
#include <QUrl>
#include <atomic>
#include "../../../MaiAgent/third_party/sqlite/sqlite3.h"

// Observe the actual SQLite open boundary, not merely SQL scheduled after it.
// The fixture installs this forwarding VFS only while its owned pool is alive.
class HistoryOpenProbe {
public:
    explicit HistoryOpenProbe(const QString& path)
        : input_(path),
          canonical_(QFileInfo(path).canonicalFilePath()),
          path_(key(canonical_, windowsPaths())),
          owner_(QThread::currentThread()),
          base_(sqlite3_vfs_find(nullptr)) {
        forwarding_ = *base_;
        forwarding_.zName = "maichat-owned-history-open";
        forwarding_.xOpen = [](sqlite3_vfs*, const char* path, sqlite3_file* file, int flags, int* outFlags) {
            auto* probe = active_.load();
            if (path && (flags & SQLITE_OPEN_MAIN_DB)) {
                const QString raw = QString::fromUtf8(path);
                const QString normalized = key(raw, windowsPaths());
                const bool owner = QThread::currentThread() == probe->owner_;
                const bool matched = normalized == probe->path_;
                {
                    QMutexLocker lock(&probe->mutex_);
                    probe->observed_.append(
                        QStringLiteral("owned-vfs-open raw=%1 normalized=%2 thread=%3 matched=%4")
                            .arg(raw, normalized, owner ? QStringLiteral("owner") : QStringLiteral("worker"))
                            .arg(matched));
                }
                if (!matched) return probe->base_->xOpen(probe->base_, path, file, flags, outFlags);
                if (owner)
                    ++probe->ownerOpens;
                else
                    ++probe->workerOpens;
            }
            return probe->base_->xOpen(probe->base_, path, file, flags, outFlags);
        };
        active_.store(this);
        registered = sqlite3_vfs_register(&forwarding_, 1) == SQLITE_OK && !canonical_.isEmpty();
    }
    ~HistoryOpenProbe() {
        sqlite3_vfs_register(base_, 1);
        sqlite3_vfs_unregister(&forwarding_);
        active_.store(nullptr);
    }
    std::atomic<int> ownerOpens{0};
    std::atomic<int> workerOpens{0};
    bool registered = false;

    // String-only observer identity, not a production authorization/path check.
    // SQLite's Windows xOpen can use native separators, drive case or file URI
    // spellings unlike QFileInfo's canonical fixture path. Keep full-path equality.
    static QString key(QString path, bool windows) {
        if (path.startsWith(QStringLiteral("file:"), Qt::CaseInsensitive))
            path = QUrl::fromEncoded(path.toUtf8()).toLocalFile();
        if (windows) {
            path.replace(QLatin1Char('\\'), QLatin1Char('/'));
            if (path.startsWith(QStringLiteral("//?/UNC/"), Qt::CaseInsensitive))
                path = QStringLiteral("//") + path.mid(8);
            else if (path.startsWith(QStringLiteral("//?/")))
                path.remove(0, 4);
            if (path.size() > 3 && path[0] == QLatin1Char('/') && path[1].isLetter() && path[2] == QLatin1Char(':'))
                path.remove(0, 1);
        }
        path = QDir::cleanPath(QDir::fromNativeSeparators(path));
        return windows ? path.toCaseFolded() : path;
    }
    void report() {
        QMutexLocker lock(&mutex_);
        if (reported_) return;
        reported_ = true;
        qInfo().noquote()
            << QStringLiteral("owned-vfs-fixture input=%1 canonical=%2 normalized=%3").arg(input_, canonical_, path_);
        for (const QString& observation : observed_) qInfo().noquote() << observation;
    }

private:
    static bool windowsPaths() {
#ifdef Q_OS_WIN
        return true;
#else
        return false;
#endif
    }
    QString input_;
    QString canonical_;
    QString path_;
    QMutex mutex_;
    QStringList observed_;
    bool reported_ = false;
    QThread* owner_;
    sqlite3_vfs* base_;
    sqlite3_vfs forwarding_{};
    inline static std::atomic<HistoryOpenProbe*> active_{nullptr};
};
