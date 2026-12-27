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
    // Keep each completed Codex item in wire order even within one turn.
    {
        auto steps=nlohmann::json::array();
        for (int i=0;i<5;++i) {
            const std::string id="part-"+std::to_string(i);
            nlohmann::json item={{"id",id},{"type",i%2?"CommandExecution":"AgentMessage"},{"status","completed"}};
            if (i%2==0) {
                item["phase"]=i==4?"final_answer":"commentary";
                item["content"]=nlohmann::json::array({{{"type","Text"},{"text",id}}});
            } else item["command"]="pwd";
            steps.push_back({{"turn_id","one-turn"},{"item",item},{"started_at_ms",1000+i},{"completed_at_ms",2000+i}});
        }
        nlohmann::json wire={{"thread_id",thread},{"sequence",1},{"kind","live_snapshot"},{"payload",{{"items",steps}}}};
        const auto events=maiProjectCodexConversationEvent(scope,wire.dump());
        if (events.size()!=1) return 70;
        const auto* snapshot=std::get_if<MaiConversationLiveSnapshot>(&events.front().body);
        if (!snapshot || snapshot->messages.size()!=5) return 71;
        for (int i=0;i<5;++i) {
            const auto& step=snapshot->messages[i];
            if (step.id!="part-"+std::to_string(i) || step.parts.size()!=1 ||
                step.parts[0].kind!=(i%2?MaiConversationPartKind::Tool:MaiConversationPartKind::Text)) return 72;
        }
    }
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
    // Two user snapshots and only the completed assistant item.
    if (snapshots != 3 || terminal != 1 || receipts != 1 || receiptMessage != userId || userId.empty() ||
        assistantId != "owned-answer")
        return 10;
    auto failed = packets.back();
    failed["payload"]["msg"]["error"] = {{"message", "owned failure"}};
    const auto failure = maiProjectCodexConversationEvent(scope, failed.dump());
    if (failure.size() != 2 || std::get<MaiConversationActivity>(failure.front().body).running ||
        std::get<MaiConversationTurnOutcome>(failure.back().body).state != MaiConversationTurnState::Failed)
        return 11;
    if (!maiProjectCodexConversationEvent(scope, "not-json").empty()) return 12;
    const auto historyPath =
        std::string(argv[1]).substr(0, std::string(argv[1]).find_last_of('/')) + "/owned_codex_history_events.json";
    std::ifstream historyFile(historyPath);
    const auto history = nlohmann::json::parse(historyFile);
    auto storedScope = scope;
    storedScope.identity.conversationId = history.front().at("thread_id").get<std::string>();
    std::vector<std::string> storedIds;
    for (const auto& packet : history) {
        const auto projected = maiProjectCodexConversationEvent(storedScope, packet.dump());
        if (projected.size() != 1 || !std::holds_alternative<MaiConversationHistoryResult>(projected[0].body))
            return 14;
        const auto& page = std::get<MaiConversationHistoryResult>(projected[0].body);
        if (page.messages.size() != 1 || page.requestId != packet.at("request_id").get<std::string>()) return 15;
        storedIds.push_back(page.messages.front().id);
        if (page.nextCursor != (packet["payload"]["next_cursor"].is_null()
                                    ? std::string()
                                    : packet["payload"]["next_cursor"].get<std::string>()))
            return 16;
    }
    if (storedIds.size() != 2 || storedIds.front() != "owned-answer" || storedIds.back().empty() ||
        storedIds.front() == storedIds.back())
        return 17;
    auto combined = history.front();
    combined["payload"]["items"].push_back(history.back()["payload"]["items"].front());
    const auto combinedPage = maiProjectCodexConversationEvent(storedScope, combined.dump());
    const auto& messages = std::get<MaiConversationHistoryResult>(combinedPage.front().body).messages;
    if (messages.size() != 2 || messages.front().role != MaiConversationRole::User ||
        messages.back().role != MaiConversationRole::Assistant)
        return 18;
    const auto separator = std::string(argv[1]).find_last_of("/\\");
    const auto directory =
        separator == std::string::npos ? std::string(".") : std::string(argv[1]).substr(0, separator);
    std::ifstream questionFile(directory + "/owned_codex_live_question.json");
    const auto questionPacket = nlohmann::json::parse(questionFile);
    auto questionScope = scope;
    questionScope.identity.conversationId = questionPacket.at("thread_id").get<std::string>();
    const auto questionEvents = maiProjectCodexConversationEvent(questionScope, questionPacket.dump());
    if (questionEvents.size() != 1 || !std::holds_alternative<MaiConversationQuestion>(questionEvents.front().body))
        return 19;
    const auto& question = std::get<MaiConversationQuestion>(questionEvents.front().body);
    if (question.questionId.empty() || question.questionId != questionPacket["payload"]["id"] ||
        question.fields.size() != 1 || question.fields.front().id != "owned_field" ||
        question.fields.front().options.size() != 2)
        return 20;
    auto closedQuestion = questionPacket;
    closedQuestion["kind"] = "question_closed";
    closedQuestion["payload"] = question.questionId;
    const auto removedQuestion = maiProjectCodexConversationEvent(questionScope, closedQuestion.dump());
    if (removedQuestion.size() != 1 ||
        !std::holds_alternative<MaiConversationQuestionRemoved>(removedQuestion.front().body))
        return 21;
    std::ifstream toolFile(directory + "/owned_codex_local_tool.json");
    const auto toolPackets = nlohmann::json::parse(toolFile);
    int runningTools = 0, completedTools = 0;
    for (const auto& packet : toolPackets) {
        auto toolScope = scope;
        toolScope.identity.conversationId = packet.at("thread_id").get<std::string>();
        const auto projected = maiProjectCodexConversationEvent(toolScope, packet.dump());
        if (projected.size() != 1 || !std::holds_alternative<MaiConversationMessage>(projected.front().body)) return 22;
        const auto& message = std::get<MaiConversationMessage>(projected.front().body);
        if (message.id != packet["payload"]["msg"]["item"]["id"] || message.parts.size() != 1) return 23;
        const auto& part = message.parts.front();
        // Actual command/output stay with the source's authorized lazy read.
        // The shared metadata event must not turn them into generic prose.
        if (part.kind != MaiConversationPartKind::Tool || part.toolName != "exec_command" || !part.text.empty() ||
            !part.attachmentId.empty())
            return 24;
        if (part.toolState == MaiConversationToolState::Running && (part.exitCode || part.durationMillis)) return 52;
        if (part.toolState == MaiConversationToolState::Completed &&
            (part.exitCode != 0 || !part.durationMillis || *part.durationMillis != 0.022875)) return 53;
        runningTools += part.toolState == MaiConversationToolState::Running;
        completedTools += part.toolState == MaiConversationToolState::Completed;
    }
    if (runningTools != 1 || completedTools != 1) return 25;
    std::ifstream approvalFile(directory + "/owned_codex_live_approval.json");
    const auto approvalPacket = nlohmann::json::parse(approvalFile);
    auto approvalScope = scope;
    approvalScope.identity.conversationId = approvalPacket.at("thread_id").get<std::string>();
    const auto approvals = maiProjectCodexConversationEvent(approvalScope, approvalPacket.dump());
    if (approvals.size() != 1 || !std::holds_alternative<MaiConversationApproval>(approvals.front().body)) return 26;
    const auto& approval = std::get<MaiConversationApproval>(approvals.front().body);
    if (approval.permissionId != approvalPacket["payload"]["id"] || approval.permissionId == approval.messageId ||
        approval.choices.empty() || approval.choices.front().kind != MaiConversationPermissionChoiceKind::Approve)
        return 27;
    auto withdrawn = approvalPacket;
    withdrawn["kind"] = "approval_closed";
    withdrawn["payload"] = approval.permissionId;
    const auto closedApproval = maiProjectCodexConversationEvent(approvalScope, withdrawn.dump());
    if (closedApproval.size() != 1 ||
        !std::holds_alternative<MaiConversationApprovalRemoved>(closedApproval.front().body))
        return 28;
    auto storedApproval = approvalPacket;
    storedApproval["kind"] = "core_event";
    storedApproval["payload"] = {{"msg", {{"type", "exec_approval_request"}, {"call_id", approval.messageId}}}};
    if (!maiProjectCodexConversationEvent(approvalScope, storedApproval.dump()).empty()) return 29;
    auto toolPage = approvalPacket;
    toolPage["kind"] = "tool_page";
    toolPage["request_id"] = "owned-field";
    toolPage["payload"] = {{"message_id", "owned-tool"}, {"field", "output"},
                             {"text", "Owned explicit output"}, {"next_cursor", "original-cursor"}};
    const auto fields = maiProjectCodexConversationEvent(approvalScope, toolPage.dump());
    if (fields.size() != 1 || !std::holds_alternative<MaiConversationToolPage>(fields.front().body)) return 30;
    const auto& field = std::get<MaiConversationToolPage>(fields.front().body);
    if (field.messageId != "owned-tool" || field.partId != "owned-tool" || !field.hasMore ||
        field.nextCursor != "original-cursor" || field.requestId != "owned-field") return 31;
    toolPage["payload"]["field"] = "private_reasoning";
    if (!maiProjectCodexConversationEvent(approvalScope, toolPage.dump()).empty()) return 32;
    std::ifstream modelFile(directory + "/owned_codex_model_configuration.json");
    const auto modelPacket = nlohmann::json::parse(modelFile);
    auto modelScope = scope; modelScope.identity.conversationId = modelPacket.at("thread_id").get<std::string>();
    const auto modelEvents = maiProjectCodexConversationEvent(modelScope, modelPacket.dump());
    if (modelEvents.size() != 1 || !std::holds_alternative<MaiConversationModelState>(modelEvents.front().body)) return 33;
    const auto& model = std::get<MaiConversationModelState>(modelEvents.front().body);
    if (model.modelId != "owned-A2" || model.effort != "low" || model.choices.size() != 2 ||
        model.requestId != "select-A2") return 34;
    for (const auto& choice : model.choices)
        if (choice.id == "owned-B") return 35; // Another credential owner is not a same-root option.
    auto policy = modelPacket;
    policy["kind"] = "permission_policy";
    policy["payload"] = {{"policy", "assisted"}};
    auto settings = maiProjectCodexConversationEvent(modelScope, policy.dump());
    if (settings.size() != 1) return 36;
    const auto& confirmed = std::get<MaiConversationPermissionState>(settings.front().body);
    if (confirmed.requestId != "select-A2" || confirmed.policy != MaiConversationPermissionPolicy::Assisted) return 37;
    policy["payload"]["policy"] = "unrecognized";
    if (!maiProjectCodexConversationEvent(modelScope, policy.dump()).empty()) return 38;
    policy["payload"]["policy"] = nullptr;
    settings = maiProjectCodexConversationEvent(modelScope, policy.dump());
    if (settings.size() != 1 || std::get<MaiConversationPermissionState>(settings.front().body).policy) return 39;
    std::puts("actual owned Codex item projection and terminal/owner controls passed");
    return 0;
}
