#pragma once

#include <QString>

// Display name only. Qt settings, stored credentials and application IDs
// must keep their original keys when the desktop product is renamed.
namespace DesktopBrand {
inline QString displayName() { return QStringLiteral("麦作"); }
}
