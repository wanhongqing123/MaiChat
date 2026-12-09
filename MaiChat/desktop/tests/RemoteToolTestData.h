#pragma once
// Owned protocol fixtures shared by Desktop receiver/storage tests; no SDK or model calls.
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "model/RemoteIMMessage.h"

inline QJsonObject remoteToolEvent(const QString& kind, int sequence,
                                   const QString& output = QStringLiteral("42\n")) {
    QJsonObject event{{"kind", kind}, {"provider", "codex"}, {"protocolVersion", 1},
        {"sessionId", "source-session"}, {"messageId", QStringLiteral("event-%1").arg(sequence)},
        {"threadId", "thread"}, {"turnId", "turn"}, {"itemId", "call"},
        {"toolType", "commandExecution"}, {"sequence", sequence}};
    if (kind == QStringLiteral("tool_output_delta")) {
        event["delta"] = output; event["outputKind"] = "output";
    } else {
        const bool completed = kind == QStringLiteral("tool_completed");
        event["item"] = QJsonObject{{"id", "call"}, {"type", "commandExecution"},
            {"command", "printf marker"}, {"cwd", "/tmp"},
            {"status", completed ? "completed" : "inProgress"},
            {"aggregatedOutput", completed ? QJsonValue(output) : QJsonValue()},
            {"exitCode", completed ? QJsonValue(0) : QJsonValue()}};
        event["truncated"] = false; event["originalBytes"] = 120;
    }
    return event;
}

inline QList<RemoteIMMessage> remoteToolFrames(const QJsonObject& event, const QString& transfer,
                                               int chunkBytes = 5120) {
    const auto bytes = QJsonDocument(event).toJson(QJsonDocument::Compact);
    const int count = (bytes.size() + chunkBytes - 1) / chunkBytes;
    QList<RemoteIMMessage> result;
    for (int index = 0; index < count; ++index) {
        RemoteIMMessage message;
        message.id = transfer + QStringLiteral("-%1").arg(index);
        message.fromUserId = "peer"; message.toUserId = "owner";
        message.hasToolFrame = true;
        message.toolFrameJson = QString::fromUtf8(QJsonDocument(QJsonObject{
            {"namespace", "multi-ai-code-tool"}, {"version", 1},
            {"sourceSessionId", "source-session"}, {"transferId", transfer},
            {"partIndex", index}, {"partCount", count},
            {"data", QString::fromLatin1(bytes.mid(index * chunkBytes, chunkBytes).toBase64())}
        }).toJson(QJsonDocument::Compact));
        result.append(message);
    }
    return result;
}

inline RemoteIMMessage remoteToolCard(const QString& scope, const QString& key,
                                      int sequence, bool completed = false) {
    RemoteIMMessage card;
    card.id = key; card.fromUserId = "peer"; card.toUserId = "owner";
    card.createdAtMillis = 1000; card.text = "[tool] printf marker"; card.hasToolCard = true;
    card.toolCardJson = QString::fromUtf8(QJsonDocument(QJsonObject{
        {"schema", "multi-ai-code-tool-card"}, {"version", 1}, {"scopeKey", scope},
        {"peerId", "peer"}, {"cardKey", key}, {"sourceSessionId", "source-session"},
        {"sequence", sequence}, {"completed", completed}, {"output", "42"}
    }).toJson(QJsonDocument::Compact));
    card.toolCardPresentation = prepareRemoteIMToolCardPresentation(card.toolCardJson);
    return card;
}
