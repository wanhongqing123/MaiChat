#pragma once

#include "MaiConversationProtocol.h"
#include <QString>

// The local row and the same-account viewer must see the same phase.
// A missing terminal status must never be advertised as an active command.
inline QString desktopConversationToolState(MaiConversationToolState state) {
    switch (state) {
        case MaiConversationToolState::Pending: return QStringLiteral("pending");
        case MaiConversationToolState::Running: return QStringLiteral("running");
        case MaiConversationToolState::Completed: return QStringLiteral("completed");
        case MaiConversationToolState::Failed: return QStringLiteral("error");
        case MaiConversationToolState::Declined: return QStringLiteral("declined");
        case MaiConversationToolState::Canceled: return QStringLiteral("canceled");
        case MaiConversationToolState::Unknown: return QStringLiteral("unknown");
    }
    return QStringLiteral("unknown");
}
