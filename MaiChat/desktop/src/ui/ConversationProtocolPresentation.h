#pragma once

#include "MaiConversationProtocol.h"
#include "ui/ConversationMessageView.h"

// Source adapters retain backend actions/media preparation. Ordinary identity,
// direction, text, quote and delivery enter the ONE shared row through the same
// neutral protocol values, without passing a backend SDK/Core record to it.
MaiConversationMessage projectImConversationMessage(const RemoteIMMessage& source);
ConversationMessageView::Presentation conversationProtocolPresentation(const MaiConversationMessage& message,
                                                                       const MaiConversationPart* fragment,
                                                                       RemoteIMMessage preparedMedia = {},
                                                                       const QString& timestamp = {});

// IM, Studio and remote Agent rows retain one caption, even if the typed
// attachment precedes it. Actions on a fragment target the logical message.
ConversationMessageView::Presentation atomicConversationPresentation(
    const RemoteIMMessage& message, const QString& timestamp, const QString& logicalId = {});
