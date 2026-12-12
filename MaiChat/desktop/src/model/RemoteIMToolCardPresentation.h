#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <memory>
#include <optional>

// Transient ordinary display values, never persisted or serialized to the SDK.
// Prepare on source I/O with the canonical row; widgets only page these strings.
struct RemoteIMToolCardPresentation {
    QJsonObject card;
    QString toolName;
    QString state;
    QString detailSummary;
    QString note;
    QHash<QString, QString> fields;
};

// Missing facts stay absent. A zero duration or a successful exit is real
// data, so use the same optional-aware formatting for all Creator sources.
inline QString conversationExecutionSummary(std::optional<double> millis, std::optional<int> exitCode) {
    QStringList metadata;
    if (millis && *millis >= 0)
        metadata << QStringLiteral("%1 秒").arg(*millis / 1000.0, 0, 'f', 2);
    if (exitCode) metadata << QStringLiteral("退出码 %1").arg(*exitCode);
    return metadata.join(QStringLiteral(" · "));
}

inline std::shared_ptr<const RemoteIMToolCardPresentation> prepareRemoteIMToolCardPresentation(const QString& json) {
    const auto document = QJsonDocument::fromJson(json.toUtf8());
    if (!document.isObject()) return {};
    auto result = std::make_shared<RemoteIMToolCardPresentation>();
    result->card = document.object();
    const auto displayJson = [](const QJsonValue& value) -> QString {
        if (value.isNull() || value.isUndefined()) return {};
        if (value.isString()) return value.toString();
        if (value.isObject()) return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented));
        if (value.isArray()) return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Indented));
        return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
    };
    const auto& card = result->card;
    const auto item = card.value(QStringLiteral("item")).toObject();
    const QString type = card.value(QStringLiteral("toolType")).toString();
    if (type == QStringLiteral("commandExecution")) result->toolName = QStringLiteral("Shell");
    else if (type == QStringLiteral("fileChange")) result->toolName = QStringLiteral("文件修改");
    else if (type == QStringLiteral("webSearch")) result->toolName = QStringLiteral("网页搜索");
    else if (type == QStringLiteral("imageGeneration")) result->toolName = QStringLiteral("图片生成");
    else if (type == QStringLiteral("collabAgentToolCall")) result->toolName = QStringLiteral("协作任务");
    else if (type == QStringLiteral("imageView")) result->toolName = QStringLiteral("查看图片");
    else if (type == QStringLiteral("sleep")) result->toolName = QStringLiteral("等待");
    else result->toolName = item.value(QStringLiteral("tool")).toString();
    if (result->toolName.isEmpty()) result->toolName = QStringLiteral("工具调用");
    const QString phase = card.value(QStringLiteral("phase")).toString();
    result->state = phase == QStringLiteral("failed") ? QStringLiteral("error") : phase;
    const auto duration = item.value(QStringLiteral("durationMs"));
    const auto exitCode = item.value(QStringLiteral("exitCode"));
    result->detailSummary = conversationExecutionSummary(
        duration.isDouble() ? std::optional<double>(duration.toDouble()) : std::nullopt,
        exitCode.isDouble() ? std::optional<int>(exitCode.toInt()) : std::nullopt);
    QString input;
    if (item.value(QStringLiteral("command")).isString()) input = item.value(QStringLiteral("command")).toString();
    else {
        for (const auto& key : {"arguments", "changes", "query", "prompt", "revisedPrompt", "path", "durationMs"}) {
            const QString name = QString::fromLatin1(key);
            if (!item.contains(name)) continue;
            input = name == QStringLiteral("durationMs") ? QStringLiteral("%1 毫秒").arg(item.value(name).toDouble())
                : (name == QStringLiteral("arguments") || name == QStringLiteral("changes"))
                    ? displayJson(item.value(name)) : item.value(name).toString();
            break;
        }
    }
    QString output = card.value(QStringLiteral("output")).toString();
    if (output.isEmpty()) {
        for (const auto& key : {"aggregatedOutput", "result", "contentItems", "results"}) {
            const auto value = item.value(QString::fromLatin1(key));
            if (!value.isNull() && !value.isUndefined()) { output = displayJson(value); break; }
        }
    }
    const QString cwd = item.value(QStringLiteral("cwd")).toString();
    result->fields = {{QStringLiteral("input"), input},
        {QStringLiteral("cwd"), cwd.isEmpty() ? QStringLiteral("未提供") : cwd},
        {QStringLiteral("output"), output}, {QStringLiteral("error"), displayJson(item.value(QStringLiteral("error")))}};
    if (card.value(QStringLiteral("incomplete")).toBool() || card.value(QStringLiteral("truncated")).toBool() ||
        card.value(QStringLiteral("outputTruncated")).toBool()) result->note = QStringLiteral("部分详情不可用或输出已截断。");
    return result;
}
