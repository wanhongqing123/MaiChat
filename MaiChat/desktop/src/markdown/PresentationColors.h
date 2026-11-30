// Build-time presentation colors shared by legacy QSS and HTML templates.
// This helper only sees style strings/constants, never Markdown source or pixels.
#pragma once

#include <QRegularExpression>
#include <QString>
#include "markdown/TypographyTokens.h"

namespace PresentationColors {
inline QString resolveHex(const QString& source) {
    QString key = source.toLower();
    QString alpha;
    if (key.size() == 4) {
        key = QStringLiteral("#%1%1%2%2%3%3").arg(key.at(1)).arg(key.at(2)).arg(key.at(3));
    } else if (key.size() == 9) {
        alpha = key.mid(1, 2);
        key = QLatin1Char('#') + key.mid(3);
    }
    for (const auto& entry : TypographyTokens::kLegacyUiColors) {
        if (key != QString::fromLatin1(entry.source)) continue;
        const auto replacement = QString::fromLatin1(entry.replacement);
        if (replacement == key) return source;
        return alpha.isEmpty() ? replacement : QLatin1Char('#') + alpha + replacement.mid(1);
    }
    return source;
}

inline QString resolveStyle(const QString& source) {
    // Consume URL tokens whole so resource names, fragments and filenames are
    // never treated as colors. Only property-value positions accept hex colors.
    static const QRegularExpression tokens(
        QStringLiteral("url\\([^)]*\\)|(?<=[:\\s,])#(?:[0-9a-f]{8}|[0-9a-f]{6}|[0-9a-f]{3})(?![0-9a-f])"),
        QRegularExpression::CaseInsensitiveOption);
    QString result;
    result.reserve(source.size());
    int cursor = 0;
    auto matches = tokens.globalMatch(source);
    while (matches.hasNext()) {
        const auto match = matches.next();
        result += source.mid(cursor, match.capturedStart() - cursor);
        const auto token = match.captured();
        if (token.startsWith(QLatin1Char('#'))) {
            result += resolveHex(token);
        } else {
            result += token;
        }
        cursor = match.capturedEnd();
    }
    result += source.mid(cursor);
    return result;
}
}  // namespace PresentationColors
