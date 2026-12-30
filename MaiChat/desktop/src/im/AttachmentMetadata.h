#pragma once

#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

// Ordinary v2 attachments and Studio share one wire contract. The size cap
// applies to descriptors, never to ordinary native file transfers.
namespace IMMetadata {
inline bool validFile(const QString& name, qint64 size, const QString& kind) {
    static const QRegularExpression reserved(R"(^(con|aux|nul|prn|com[1-9]|lpt[1-9])(\.|$))",
                                             QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression unsafe(R"([\\/:*?"<>|\x00-\x1f\x7f])");
    const auto ext = QFileInfo(name).suffix().toLower();
    // Studio recordings are file envelopes with a reserved display name.
    static const QRegularExpression voice(R"(^studio-voice-[1-9][0-9]{0,3}s[.]m4a\z)");
    const auto maximum = (kind == "image" || voice.match(name).hasMatch() ? 28 : 100) * 1024 * 1024;
    return size > 0 && size <= maximum && !name.isEmpty() && name == name.trimmed() && !name.endsWith('.') &&
           !name.contains(reserved) && name.toUtf8().size() <= 180 && !name.contains(unsafe) &&
           (kind == "file" ||
            (kind == "image" && QStringList{"jpg", "jpeg", "gif", "png", "webp"}.contains(ext)));
}
}  // namespace IMMetadata
