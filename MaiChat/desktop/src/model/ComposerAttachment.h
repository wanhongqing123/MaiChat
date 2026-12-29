#pragma once

#include <QString>

// Ordered draft metadata, shared by the ordinary chat and workstation composer.
struct ComposerAttachment {
    enum class Kind { Image, File, Video };
    Kind kind;
    QString path;
    // Retain the caption placement selected at insertion, independent
    // of the visual position of the attachment strip.
    int position = 0;
};
