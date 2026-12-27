#pragma once
#include "MaiConversationMessage.h"

namespace MaiConversation {
// Snapshot metadata is supplied by the authenticated owner. An optional
// ordinal orders items within a turn, independently of network delivery.
struct ConversationSnapshot {
    MaiConversationMessage message;
    bool active = false;
    std::uint64_t seq = 0;
    // Only single-text snapshots may be fragmented. Zero means atomic.
    unsigned fragmentIndex = 0;
    unsigned fragmentCount = 0;
};

// Public, display-only projection. Empty/nullopt means invalid or no public
// parts. The caller supplies the expected authenticated session on receive.
// Direction, delivery and sender identities are local transport facts.
std::string EncodeConversation(const std::string& session, const ConversationSnapshot& snapshot);
std::optional<ConversationSnapshot> DecodeConversation(const std::string& session, const std::string& json);
}
