#include "MaiCodexConversationProjection.h"
#include "json.hpp"
#include <cstdio>
#include <fstream>

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    std::ifstream input(argv[1]);
    const auto packets = nlohmann::json::parse(input);
    const auto thread = packets.front().at("thread_id").get<std::string>();
    const MaiConversationScope scope{{"codex", "owned-maichat-account", thread}, 77};
    std::string userId, assistantId;
    int snapshots = 0, terminal = 0, receipts = 0;
    std::string receiptMessage;
    MaiConversationBinding binding;
    const auto boundScope = binding.activate(scope.identity);
    for (const auto& packet : packets) {
        const auto events = maiProjectCodexConversationEvent(boundScope, packet.dump());
        for (const auto& event : events) {
            if (event.scope.identity.conversationId != thread ||
                (event.sequence < packet.at("sequence").get<std::uint64_t>() * 2 ||
                 event.sequence > packet.at("sequence").get<std::uint64_t>() * 2 + 1) ||
                !binding.deliver(event))
                return 2;
            if (const auto* receipt = std::get_if<MaiConversationInputReceipt>(&event.body)) {
                ++receipts;
                if (receipt->requestId != "owned-input" || receipt->messageId.empty()) return 13;
                receiptMessage = receipt->messageId;
            }
            if (const auto* message = std::get_if<MaiConversationMessage>(&event.body)) {
                ++snapshots;
                if (message->role == MaiConversationRole::User) {
                    if (message->direction != MaiConversationDirection::Outgoing ||
                        message->delivery != MaiConversationDelivery::Sent)
                        return 3;
                    if (!userId.empty() && userId != message->id) return 4;
                    userId = message->id;
                } else {
                    if (message->direction != MaiConversationDirection::Incoming) return 5;
                    if (!assistantId.empty() && assistantId != message->id) return 6;
                    assistantId = message->id;
                }
                if (message->parts.size() != 1 || message->parts.front().id != message->id) return 7;
            }
            if (const auto* outcome = std::get_if<MaiConversationTurnOutcome>(&event.body)) {
                ++terminal;
                if (outcome->state != MaiConversationTurnState::Completed || outcome->turnId.empty()) return 8;
            }
        }
        auto wrong = scope;
        wrong.identity.conversationId = "different-owner";
        if (!maiProjectCodexConversationEvent(wrong, packet.dump()).empty()) return 9;
    }
    if (snapshots != 4 || terminal != 1 || receipts != 1 || receiptMessage != userId || userId.empty() ||
        assistantId != "owned-answer")
        return 10;
    auto failed = packets.back();
    failed["payload"]["msg"]["error"] = {{"message", "owned failure"}};
    const auto failure = maiProjectCodexConversationEvent(scope, failed.dump());
    if (failure.size() != 1 ||
        std::get<MaiConversationTurnOutcome>(failure.front().body).state != MaiConversationTurnState::Failed)
        return 11;
    if (!maiProjectCodexConversationEvent(scope, "not-json").empty()) return 12;
    std::puts("actual owned Codex item projection and terminal/owner controls passed");
    return 0;
}
