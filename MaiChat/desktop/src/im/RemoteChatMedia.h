#pragma once

#include "MaiCurlDownload.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>

// Ordinary attachments share the private object transfer with workstations.
// No signed URL or bearer is persisted. The uploader rechecks the digest of
// the exact bytes submitted after the asynchronous signing request.
namespace RemoteChatMedia {
constexpr qint64 limit = 20 * 1024 * 1024;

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
}
