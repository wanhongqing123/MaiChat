#pragma once

#include "model/RemoteIMMessage.h"

// One row owns at most one media item. The transport supplies a verified
// local path separately from display metadata, never a path from the wire.
struct ConversationAttachment {
    QString kind;
    QString name;
    QString mime;
    qint64 bytes = 0;
    int seconds = 0;
    int width = 0;
    int height = 0;
    QString cover;

    void apply(RemoteIMMessage& row, const QString& path) const {
        row.hasImage = kind == "image";
        row.hasVoice = kind == "audio";
        row.hasVideo = kind == "video";
        row.hasFile = kind == "file";
        if (row.hasImage) row.image = {path, width, height, bytes};
        else if (row.hasVoice) row.voice = {path, seconds};
        else if (row.hasVideo) row.video = {path, name, cover, seconds, bytes};
        else if (row.hasFile) row.file = {path, name, mime, bytes};
    }

    // A download completes on an existing row. Preserve dimensions, duration,
    // caption, message identity and the caller's delivery status.
    static void setPath(RemoteIMMessage& row, const QString& path) {
        if (row.hasImage) row.image.localPath = path;
        else if (row.hasVoice) row.voice.localPath = path;
        else if (row.hasVideo) row.video.localPath = path;
        else if (row.hasFile) row.file.localPath = path;
    }
};
