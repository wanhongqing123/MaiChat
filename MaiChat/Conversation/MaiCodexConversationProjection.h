#pragma once
#include "MaiConversationProtocol.h"
#include <string_view>

// Pure Codex-to-common projection, invoked on the source worker before UI.
// Ignores legacy events without stable item IDs instead of inventing message
// identities. Raw tool fields/paths/reasoning carriers remain in the backend.
// User item client_id is an input receipt tied to its original item ID; native
// frame ordinals expand into distinct delivery ordinals for receipt + message.
std::vector<MaiConversationEvent> maiProjectCodexConversationEvent(const MaiConversationScope& scope,
                                                                   std::string_view nativeEvent);
