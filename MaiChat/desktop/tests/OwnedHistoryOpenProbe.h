#pragma once
#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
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
                else {
                    ++probe->workerOpens;
                    const bool write = flags & SQLITE_OPEN_READWRITE;
                    if (write) {
                        probe->rejectReadFallback_.store(false);
                        const int ordinal = ++probe->workerWriteOpenAttempts;
                        if (ordinal == probe->rejectWorkerWriteOrdinal.load()) {
                            probe->rejectReadFallback_.store(true);
                            ++probe->rejectedWorkerOpens;
                            file->pMethods = nullptr;
                            return SQLITE_CANTOPEN;
                        }
                    } else if (probe->rejectReadFallback_.exchange(false)) {
                        // A read-only fallback must not turn the deliberately
                        // rejected writer open into a successful session.
                        ++probe->rejectedWorkerOpens;
                        file->pMethods = nullptr;
                        return SQLITE_CANTOPEN;
                    }
                }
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
    std::atomic<int> workerWriteOpenAttempts{0};
    std::atomic<int> rejectWorkerWriteOrdinal{0};
    std::atomic<int> rejectedWorkerOpens{0};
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
    std::atomic_bool rejectReadFallback_{false};
    QThread* owner_;
    sqlite3_vfs* base_;
    sqlite3_vfs forwarding_{};
    inline static std::atomic<HistoryOpenProbe*> active_{nullptr};
};

// Observe only statements against this fixture's existing IM file. The optional
// hold sits at an executed worker statement, so timer delivery proves that the
// owner stayed responsive while real SQLite work was pending.
class OwnedImSqlProbe {
public:
    explicit OwnedImSqlProbe(const QString& path)
        : path_(QFileInfo(path).canonicalFilePath()), owner_(QThread::currentThread()) {
        active_.store(this);
        sqlite3_auto_extension(reinterpret_cast<void (*)()>(&install));
    }
    ~OwnedImSqlProbe() {
        sqlite3_cancel_auto_extension(reinterpret_cast<void (*)()>(&install));
        active_.store(nullptr);
    }
    std::atomic_bool enabled{false}, hold{false}, rejectMessages{false};
    std::atomic<int> ownerReads{0}, workerReads{0}, ownerWrites{0}, workerWrites{0};
    QSemaphore entered, release;
    QByteArray heldSql;

private:
    bool owns(sqlite3* database) const {
        return QFileInfo(QString::fromUtf8(sqlite3_db_filename(database, "main"))).canonicalFilePath() == path_;
    }
    static int install(sqlite3* database, char**, const sqlite3_api_routines*) {
        sqlite3_set_authorizer(database,
            [](void* context, int operation, const char* table, const char*, const char*, const char*) {
                auto* probe = active_.load();
                return probe && probe->enabled.load() && probe->rejectMessages.load() &&
                       probe->owns(static_cast<sqlite3*>(context)) && operation == SQLITE_INSERT && table &&
                       QByteArray(table) == "messages" ? SQLITE_DENY : SQLITE_OK;
            }, database);
        sqlite3_trace_v2(database, SQLITE_TRACE_STMT,
            [](unsigned, void* context, void* statement, void*) {
                auto* probe = active_.load();
                if (!probe || !probe->enabled.load() || !probe->owns(static_cast<sqlite3*>(context))) return 0;
                const QByteArray sql = QByteArray(sqlite3_sql(static_cast<sqlite3_stmt*>(statement))).trimmed().toLower();
                const bool read = sql.startsWith("select");
                const bool write = sql.startsWith("insert") || sql.startsWith("update") || sql.startsWith("delete");
                if (!read && !write) return 0;
                const bool owner = QThread::currentThread() == probe->owner_;
                if (read) owner ? ++probe->ownerReads : ++probe->workerReads;
                if (write) owner ? ++probe->ownerWrites : ++probe->workerWrites;
                if (!owner && sql.contains(probe->heldSql) && probe->hold.exchange(false)) {
                    probe->entered.release();
                    probe->release.acquire();
                }
                return 0;
            }, database);
        return SQLITE_OK;
    }
    QString path_;
    QThread* owner_;
    inline static std::atomic<OwnedImSqlProbe*> active_{nullptr};
};
