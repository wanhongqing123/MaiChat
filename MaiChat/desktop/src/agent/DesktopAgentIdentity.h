#pragma once

#include <QByteArray>
#include <QtGlobal>

// The embedded library caches its client identity on first use. Configure
// once before the application and its workers start, for every account and
// provider. No login, credential, model or retry settings belong here.
inline bool configureDesktopAgentIdentity(const QByteArray& version) {
#ifdef Q_OS_MACOS
    constexpr auto platform = "macos";
#elif defined(Q_OS_WIN)
    constexpr auto platform = "windows";
#else
    constexpr auto platform = "desktop";
#endif
    const auto userAgent = QByteArray("maichat/") + version + " (" + platform + ")";
    return qunsetenv("CODEX_INTERNAL_ORIGINATOR_OVERRIDE") &&
           qputenv("CODEX_ORIGINATOR", "maichat") &&
           qputenv("CODEX_USER_AGENT", userAgent) &&
           qputenv("CODEX_SEND_CODEX_HEADERS", "0");
}
