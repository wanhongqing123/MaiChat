#pragma once

#include <QByteArray>
#include <QString>
#include <optional>

// Ordinary display values derived on the source worker from an already-read
// canonical command receipt. They never replace raw field bytes or cursors.
struct CreatorCommandReceiptPreview {
    QString text;
    QString workingDirectory;
    QByteArray rawPrefix;
    qsizetype sourceBytes = 0;
};

std::optional<CreatorCommandReceiptPreview> prepareCreatorCommandReceipt(
    const QString& tool, const QByteArray& canonicalReceipt, qsizetype displayLimit = 12000);

// Apply a bounded same-version preview only after a real source field read
// agrees on its byte identity/total. Explicit continuation can project the full
// already-loaded value; no additional source read is performed for formatting.
QString creatorToolOutputDisplay(const QString& tool,
                                 const std::optional<CreatorCommandReceiptPreview>& preview,
                                 const QByteArray& loadedRaw, qsizetype totalBytes,
                                 bool explicitContinuation);
