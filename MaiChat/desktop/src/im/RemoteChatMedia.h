#pragma once

#include "../../../MaiIM/MaiIMChat.h"
#include "MaiCurlDownload.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QStandardPaths>
#include <QtConcurrent>

// Ordinary attachments share the private object transfer with workstations.
// No signed URL or bearer is persisted. The uploader rechecks the digest of
// the exact bytes submitted after the asynchronous signing request.
namespace RemoteChatMedia {
// Raw transfer ceiling. The SDK validates the typed descriptor first.
constexpr qint64 limit = 100 * 1024 * 1024;

inline QByteArray digest(const QByteArray& bytes) {
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
inline QByteArray read(const QString& path, qint64 size) {
    QFile file(path);
    if (size < 1 || size > limit || !file.open(QIODevice::ReadOnly) || file.size() != size) return {};
    return file.read(size);
}
inline bool transfer(const QByteArray& url, const QString& path, qint64 size, bool upload,
                     const QByteArray& expected = {}) {
    if (size < 1 || size > limit) return false;
    const auto local = path.toUtf8();
    const auto bytes = upload ? read(path, size) : QByteArray{};
    if (upload && (bytes.size() != size || (!expected.isEmpty() && digest(bytes) != expected))) return false;
    if (!upload && !expected.isEmpty() && digest(read(path, size)) == expected) return true;
    MaiDownloadOptions options{};
    options.url_utf8 = url.constData();
    options.target_path_utf8 = local.constData();
    options.max_bytes = size;
    MaiDownloadResult result{};
    mai_studio_transfer(&options, upload ? bytes.constData() : nullptr, 0, &result);
    if (result.status != MAI_DOWNLOAD_OK) return false;
    if (!upload && !expected.isEmpty() && digest(read(path, size)) != expected) {
        QFile::remove(path);
        return false;
    }
    return true;
}

inline MaiIM::ChatTransfer objects(QObject* parent) {
    return [guard=QPointer<QObject>(parent)](std::string method, std::string url, std::string path,
                        quint64 size, std::string sha, std::function<void(bool)> done) {
        if (!guard) return;
        auto* task = new QFutureWatcher<bool>(guard);
        QObject::connect(task, &QFutureWatcher<bool>::finished, guard, [task, done] {
            task->deleteLater();
            done(task->result());
        });
        task->setFuture(QtConcurrent::run([=] {
            const auto name = QString::fromStdString(path);
            if (method == "GET" && !QDir().mkpath(QFileInfo(name).absolutePath())) return false;
            return transfer(QByteArray::fromStdString(url), name, size, method == "PUT", QByteArray::fromStdString(sha));
        }));
    };
}

// Wait for metadata on a worker before the first POST, without reading a
// potentially large file on the GUI thread.
inline void prepare(QObject* owner, const MaiIM::OutgoingMessage& item,
                    std::function<void(MaiIM::OutgoingMessage)> done) {
    if (item.message.path.empty()) return done(item);
    auto* task = new QFutureWatcher<MaiIM::OutgoingMessage>(owner);
    QObject::connect(task, &QFutureWatcher<MaiIM::OutgoingMessage>::finished, owner, [task, done] {
        task->deleteLater();
        done(task->result());
    });
    task->setFuture(QtConcurrent::run([request=MaiIM::OutgoingMessage(item)]() mutable {
        auto& m = request.message;
        const auto path = QString::fromStdString(m.path);
        const auto bytes = read(path, QFileInfo(path).size());
        m.sizeBytes = bytes.size();
        if (!bytes.isEmpty()) m.sha256 = digest(bytes).toStdString();
        return request;
    }));
}
}
