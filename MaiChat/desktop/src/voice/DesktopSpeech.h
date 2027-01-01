#pragma once
#include <QByteArray>
#include <QString>
#include <atomic>
#include <functional>
#include <memory>

namespace DesktopSpeech {
using Cancel = std::shared_ptr<std::atomic_bool>;
using Reply = std::function<void(QString text, QString error)>;
using Recognize = std::function<void(QByteArray, Cancel, Reply)>;
struct Result {
    QString text;
    QString error;
};
using Post = std::function<Result(const QByteArray&)>;
// Worker only. A failed chunk invalidates the whole transcript; retry uses
// the original PCM, never a partial result.
Result recognize(const QByteArray& pcm, const Cancel& cancelled, const Post& post);
}
