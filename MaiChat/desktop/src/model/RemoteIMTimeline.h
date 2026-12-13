#pragma once

#include "model/RemoteIMMessage.h"
#include "../../../Conversation/MaiTimelinePage.h"

// The SQLite worker and the UI must agree on which adjacent cards share a
// heading. Validate a prepared canonical identity, never command text or time.
inline std::optional<QString> imTimelineGroup(const RemoteIMMessage& message,
                                               const QString& peer, const QString& owner) {
    if (!message.hasToolCard || !message.toolCardPresentation || message.hasToolFrame ||
        message.origin != RemoteIMMessageOrigin::Machine || message.hasImage || message.hasFile ||
        message.hasVoice || message.hasVideo || message.hasQuote || message.hasApprovalRequest ||
        message.hasApprovalDecision) return {};
    const bool incoming = message.direction == RemoteIMMessageDirection::Incoming;
    if ((incoming ? message.fromUserId : message.toUserId) != peer ||
        (incoming ? message.toUserId : message.fromUserId) != owner || owner.isEmpty() || peer == owner) return {};
    const auto& card = message.toolCardPresentation->card;
    if (card.value("schema").toString() != "multi-ai-code-tool-card" || card.value("version").toInt() != 1 ||
        card.value("cardKey").toString() != message.id || card.value("peerId").toString() != peer) return {};
    QJsonArray identity{message.fromUserId, message.toUserId, incoming};
    for (const auto* field : {"scopeKey", "peerId", "sourceSessionId", "threadId", "turnId"}) {
        const auto value = card.value(QLatin1String(field)).toString();
        if (value.trimmed().isEmpty()) return {};
        identity.append(value);
    }
    // A missing task never joins two identified tasks, in either scan direction.
    const auto task = card.value("taskId");
    if (!task.isUndefined() && !task.isNull() && task.toString().trimmed().isEmpty()) return {};
    identity.append(task.isUndefined() ? QJsonValue(QJsonValue::Null) : task);
    return QString::fromUtf8(QJsonDocument(identity).toJson(QJsonDocument::Compact));
}
