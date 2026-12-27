#pragma once

#include "MaiConversationStep.h"
#include <QString>

// The local row and the same-account viewer must see the same phase.
// A missing terminal status must never be advertised as an active command.
inline QString desktopConversationToolState(MaiConversationToolState state) {
    return QString::fromLatin1(maiConversationToolStateName(state));
}
