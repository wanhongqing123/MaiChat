#include "MaiMobileCodexProjection.h"

#include <type_traits>
#include <json.hpp>

#include "MaiCodexConversationProjection.h"

namespace {
using Json = nlohmann::json;
Json message(const MaiConversationMessage& value, bool active) {
    Json parts = Json::array();
    for (const auto& part : value.parts) {
        const char* kind = part.kind == MaiConversationPartKind::Text    ? "text"
                           : part.kind == MaiConversationPartKind::Tool  ? "tool"
                           : part.kind == MaiConversationPartKind::Image ? "image"
                           : part.kind == MaiConversationPartKind::Audio ? "audio"
                           : part.kind == MaiConversationPartKind::Video ? "video"
                                                                         : "file";
        Json data{{"id", part.id}, {"kind", kind}};
        if (part.kind == MaiConversationPartKind::Tool) {
            const char* state = part.toolState == MaiConversationToolState::Pending     ? "pending"
                                : part.toolState == MaiConversationToolState::Running   ? "running"
                                : part.toolState == MaiConversationToolState::Completed ? "completed"
                                : part.toolState == MaiConversationToolState::Canceled  ? "canceled"
                                                                                        : "error";
            data.update({{"tool", part.toolName},
                         {"state", state},
                         {"callId", part.id},
                         {"turnId", value.turnId},
                         {"detailsAvailable", true},
                         {"detailRevision", state}});
        } else
            data["text"] = part.text;
        parts.push_back(std::move(data));
    }
    return {{"id", value.id},
            {"role", value.role == MaiConversationRole::User ? "user" : "assistant"},
            {"created", value.createdMillis},
            {"completed", value.completedMillis},
            {"active", active && value.role == MaiConversationRole::Assistant},
            {"turnId", value.turnId},
            {"parts", std::move(parts)}};
}
}  // namespace

std::string maiMobileCodexDisplayEvents(std::string_view account, std::uint64_t generation, std::string_view thread,
                                        std::string_view envelope) {
    using Json = nlohmann::json;
    const MaiConversationScope scope{{"codex", std::string(account), std::string(thread)}, generation};
    Json result = Json::array();
    const auto native = Json::parse(envelope, nullptr, false);
    const bool started =
        native.is_object() && native.value("kind", "") == "core_event" &&
        native.value("payload", Json::object()).value("msg", Json::object()).value("type", "") == "item_started";
    for (const auto& event : maiProjectCodexConversationEvent(scope, envelope)) {
        Json encoded;
        std::visit(
            [&](const auto& value) {
                using T = std::decay_t<decltype(value)>;
                if constexpr (std::is_same_v<T, MaiConversationMessage>)
                    encoded = {{"type", "message"}, {"value", message(value, started)}};
                else if constexpr (std::is_same_v<T, MaiConversationTextDelta>)
                    encoded = {{"type", "delta"},
                               {"messageId", value.messageId},
                               {"partId", value.partId},
                               {"text", value.text}};
                else if constexpr (std::is_same_v<T, MaiConversationMessageRemoved>)
                    encoded = {{"type", "removed"}, {"id", value.messageId}};
                else if constexpr (std::is_same_v<T, MaiConversationHistoryResult>) {
                    Json messages = Json::array();
                    for (const auto& m : value.messages) messages.push_back(message(m, false));
                    encoded = {{"type", "history"},
                               {"requestId", value.requestId},
                               {"messages", std::move(messages)},
                               {"cursor", value.nextCursor},
                               {"hasMore", value.hasMore}};
                } else if constexpr (std::is_same_v<T, MaiConversationLiveSnapshot>) {
                    Json messages = Json::array();
                    for (const auto& m : value.messages)
                        messages.push_back(message(m, value.activity.running && m.turnId == value.activity.turnId));
                    encoded = {{"type", "live"},
                               {"requestId", value.requestId},
                               {"messages", std::move(messages)},
                               {"removed", value.removedMessageIds},
                               {"busy", value.activity.running},
                               {"turnId", value.activity.turnId},
                               {"historyReady", value.historyReady}};
                } else if constexpr (std::is_same_v<T, MaiConversationActivity>)
                    encoded = {{"type", "activity"}, {"busy", value.running}, {"turnId", value.turnId}};
                else if constexpr (std::is_same_v<T, MaiConversationTurnOutcome>)
                    encoded = {{"type", "outcome"},
                               {"turnId", value.turnId},
                               {"state", value.state == MaiConversationTurnState::Completed  ? "completed"
                                         : value.state == MaiConversationTurnState::Canceled ? "canceled"
                                                                                             : "failed"}};
                else if constexpr (std::is_same_v<T, MaiConversationInputReceipt>)
                    encoded = {{"type", "receipt"}, {"requestId", value.requestId}, {"messageId", value.messageId}};
                else if constexpr (std::is_same_v<T, MaiConversationApproval>) {
                    Json choices = Json::array();
                    for (const auto& c : value.choices)
                        choices.push_back(
                            {{"key", c.key},
                             {"title", c.title},
                             {"kind", c.kind == MaiConversationPermissionChoiceKind::Approve    ? "approve"
                                      : c.kind == MaiConversationPermissionChoiceKind::Remember ? "remember"
                                                                                                : "reject"}});
                    encoded = {{"type", "approval"},           {"id", value.permissionId},
                               {"messageId", value.messageId}, {"partId", value.partId},
                               {"turnId", value.turnId},       {"title", value.title},
                               {"summary", value.summary},     {"choices", std::move(choices)}};
                } else if constexpr (std::is_same_v<T, MaiConversationApprovalRemoved>)
                    encoded = {{"type", "approval_removed"}, {"id", value.permissionId}};
                else if constexpr (std::is_same_v<T, MaiConversationQuestion>) {
                    Json fields = Json::array();
                    for (const auto& f : value.fields) {
                        Json options = Json::array();
                        for (const auto& o : f.options)
                            options.push_back({{"label", o.label}, {"description", o.description}});
                        fields.push_back({{"id", f.id},
                                          {"header", f.header},
                                          {"prompt", f.prompt},
                                          {"options", std::move(options)},
                                          {"allowOther", f.allowOther},
                                          {"secret", f.secret}});
                    }
                    encoded = {{"type", "question"},     {"id", value.questionId}, {"messageId", value.messageId},
                               {"partId", value.partId}, {"turnId", value.turnId}, {"fields", std::move(fields)}};
                } else if constexpr (std::is_same_v<T, MaiConversationQuestionRemoved>)
                    encoded = {{"type", "question_removed"}, {"id", value.questionId}};
                else if constexpr (std::is_same_v<T, MaiConversationToolPage>)
                    encoded = {{"type", "tool_page"},          {"requestId", value.requestId},
                               {"messageId", value.messageId}, {"partId", value.partId},
                               {"text", value.text},           {"cursor", value.nextCursor},
                               {"hasMore", value.hasMore}};
                else if constexpr (std::is_same_v<T, MaiConversationFailure>)
                    encoded = {{"type", "failure"},
                               {"requestId", value.requestId},
                               {"code", value.code},
                               {"message", value.message}};
                else if constexpr (std::is_same_v<T, MaiConversationModelState>) {
                    Json choices = Json::array();
                    for (const auto& c : value.choices)
                        choices.push_back({{"id", c.id}, {"efforts", c.efforts}, {"title", c.title}});
                    encoded = {{"type", "model"},
                               {"requestId", value.requestId},
                               {"model", value.modelId},
                               {"effort", value.effort},
                               {"choices", std::move(choices)}};
                }
            },
            event.body);
        if (!encoded.is_null()) result.push_back(std::move(encoded));
    }
    return result.dump();
}
