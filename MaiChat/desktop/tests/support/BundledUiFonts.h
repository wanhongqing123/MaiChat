#pragma once

#include <QDir>
#include <QFontDatabase>
#include <QResource>

// Visual fixtures must register the same packaged faces as main.cpp; choosing
// a family name alone silently tests system fallback when the face is absent.
inline bool registerBundledUiFonts() {
    Q_INIT_RESOURCE(resources);
    const QDir directory(QStringLiteral(":/maichat/fonts"));
    const auto files = directory.entryList({QStringLiteral("*.ttf"), QStringLiteral("*.otf")}, QDir::Files);
    if (files.isEmpty()) return false;
    for (const auto& file : files)
        if (QFontDatabase::addApplicationFont(directory.filePath(file)) < 0) return false;
    return true;
}
