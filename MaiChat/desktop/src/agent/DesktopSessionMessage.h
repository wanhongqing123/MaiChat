#pragma once

#include "MaiConversationWire.h"
#include <QJsonDocument>
#include <QJsonObject>
#include <utility>

// Both owner adapters start with the same public conversation snapshot. Legacy
// Session Sync viewers still use transport-specific fields for lazy reads.
inline QJsonObject desktopSessionMessage(const QString& session, MaiConversationMessage message, bool active) {
    const auto bytes = MaiConversation::EncodeConversation(session.toStdString(), {std::move(message), active});
    auto row = QJsonDocument::fromJson(QByteArray::fromStdString(bytes)).object();
    // The existing room carrier can add textChunk, owner-only detail keys
    // and media metadata later. It must not advertise strict v1 on that row.
    row.remove("messageVersion");
    return row;
}
