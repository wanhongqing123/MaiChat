#include "agent/CreatorToolSourceDisplay.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <algorithm>

namespace {
bool commandReceipt(const QString& tool) {
    return tool == QStringLiteral("exec_command") || tool == QStringLiteral("write_stdin") ||
           tool == QStringLiteral("shell");
}

// The existing Creator detail formatter, moved from the retired ToolCard's
// argument/output renderer into one ordinary value projection. The receipt is
// parsed once; metadata formatting receives the object, never another parser.
QString metadataText(const QJsonObject& object, qsizetype maximum) {
    QStringList lines;
    qsizetype length = 0;
    for (const auto& key : object.keys()) {
        const auto value = object.value(key);
        QString text;
        if (value.isString()) {
            const auto source = value.toString();
            text =
                key +
                (source.contains(QLatin1Char('\n')) || source.size() > 64 ? QStringLiteral(":\n")
                                                                          : QStringLiteral(": ")) +
                source.left(maximum);
        } else if (value.isDouble()) {
            const double number = value.toDouble();
            text = key + QStringLiteral(": ") +
                   (number == static_cast<double>(static_cast<qlonglong>(number))
                        ? QString::number(static_cast<qlonglong>(number))
                        : QString::number(number));
        } else if (value.isBool()) {
            text = key + QStringLiteral(": ") +
                   (value.toBool() ? QStringLiteral("true") : QStringLiteral("false"));
        } else if (value.isNull() || value.isUndefined()) {
            text = key + QStringLiteral(": null");
        } else {
            const auto nested =
                value.isArray() ? QJsonDocument(value.toArray()) : QJsonDocument(value.toObject());
            text = key + QStringLiteral(": ") +
                   QString::fromUtf8(nested.toJson(QJsonDocument::Compact)).left(240);
        }
        lines.append(text.left(qMax<qsizetype>(0, maximum - length)));
        length += lines.back().size() + 1;
        if (length >= maximum) break;
    }
    return lines.join(QLatin1Char('\n'));
}
}  // namespace

std::optional<CreatorCommandReceiptPreview> prepareCreatorCommandReceipt(const QString& tool,
                                                                         const QByteArray& bytes,
                                                                         qsizetype displayLimit) {
    if (!commandReceipt(tool) || bytes.trimmed().isEmpty() || !bytes.trimmed().startsWith('{'))
        return std::nullopt;
    QJsonParseError error;
    const auto document = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return std::nullopt;
    auto object = document.object();
    if (!object.value(QStringLiteral("output")).isString()) return std::nullopt;
    const QString output = object.take(QStringLiteral("output")).toString();
    CreatorCommandReceiptPreview result;
    result.workingDirectory = object.take(QStringLiteral("initial_working_directory")).toString();
    const auto metadataLimit =
        displayLimit > 0 ? qMin<qsizetype>(2000, displayLimit) : qsizetype(12000);
    const QString metadata = metadataText(object, metadataLimit);
    const QString prefix = metadata.isEmpty() ? QString() : metadata + QStringLiteral("\n\n");
    const auto remaining =
        displayLimit > 0 ? qMax<qsizetype>(0, displayLimit - prefix.size()) : output.size();
    result.text = prefix + output.left(remaining);
    // Preserve stdout newlines, backslashes and trailing spaces byte-for-text;
    // only an explicit marker describes a bounded initial display preview.
    if (remaining < output.size())
        result.text += QStringLiteral("\n\n…（输出预览，可继续加载详情）");
    result.sourceBytes = bytes.size();
    result.rawPrefix = QByteArray(bytes.constData(), qMin<qsizetype>(4096, bytes.size()));
    return result;
}

QString creatorToolOutputDisplay(const QString& tool,
                                 const std::optional<CreatorCommandReceiptPreview>& preview,
                                 const QByteArray& raw, qsizetype totalBytes,
                                 bool explicitContinuation) {
    if (!preview || preview->sourceBytes != totalBytes || raw.size() > totalBytes)
        return QString::fromUtf8(raw);
    const auto prefixBytes = qMin(raw.size(), preview->rawPrefix.size());
    if (raw.first(prefixBytes) != preview->rawPrefix.first(prefixBytes))
        return QString::fromUtf8(raw);
    if (explicitContinuation && raw.size() == totalBytes)
        if (const auto full = prepareCreatorCommandReceipt(tool, raw, 0)) return full->text;
    return preview->text;
}
