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
