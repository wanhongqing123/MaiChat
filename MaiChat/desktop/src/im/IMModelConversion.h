#pragma once

#include "../../../IM/IIMClient.h"
#include "im/RemoteIMClient.h"

// The existing SQLite row remains authoritative. Translate a committed row
// for subscribers only after deduplication, never during history replay.
namespace IMModelConversion {
inline IM::ReceivedMessage received(const RemoteIMMessage& row) {
    IM::ReceivedMessage value;
    value.messageID = row.id.toStdString();
    value.sender = row.fromUserId.toStdString();
    value.receiver = row.toUserId.toStdString();
    value.timestampMillis = row.createdAtMillis;
    auto& content = value.content;
    content.text = row.text.toStdString();
    content.captionAbove = row.captionAbove;
    if (row.hasQuote)
        content.quote = IM::Quote{row.quote.msgId.toStdString(), row.quote.senderId.toStdString(),
                                  row.quote.digest.toStdString(), row.quote.kind.toStdString()};
    if (row.hasImage) {
        content.kind = IM::MessageKind::Image;
        content.path = row.image.localPath.toStdString();
        content.sizeBytes = qMax<qint64>(0, row.image.sizeBytes);
    } else if (row.hasFile) {
        content.kind = IM::MessageKind::File;
        content.fileName = row.file.fileName.toStdString();
        content.path = row.file.localPath.toStdString();
        content.sizeBytes = qMax<qint64>(0, row.file.sizeBytes);
    } else if (row.hasVoice) {
        content.kind = IM::MessageKind::Sound;
        content.duration = qMax(0, row.voice.durationSeconds);
        content.path = row.voice.localPath.toStdString();
    } else if (row.hasVideo) {
        content.kind = IM::MessageKind::Video;
        content.duration = qMax(0, row.video.durationSeconds);
        content.path = row.video.localPath.toStdString();
        content.snapshotPath = row.video.coverPath.toStdString();
        content.sizeBytes = qMax<qint64>(0, row.video.sizeBytes);
    }
    return value;
}

inline IM::ReceivedMessage received(const RemoteIMGroupMessage& row) {
    IM::ReceivedMessage value;
    value.messageID = row.id.toStdString();
    value.sender = row.senderId.toStdString();
    value.groupID = row.groupId.toStdString();
    value.timestampMillis = row.createdAtMillis;
    value.content.text = row.text.toStdString();
    return value;
}

inline IM::ValueCallback<bool> completed(RemoteIMCompletion done) {
    return {[done](bool ok) { if (done) done(ok, {}); },
            [done](IM::SendError, const std::string& error) {
                if (done) done(false, QString::fromStdString(error));
            }};
}
}
