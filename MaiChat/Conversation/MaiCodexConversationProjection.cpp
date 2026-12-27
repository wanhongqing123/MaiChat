#include "MaiCodexConversationProjection.h"

#include "json.hpp"
#include "MaiConversationStep.h"
#include <limits>
#include <algorithm>

namespace {
using Json = nlohmann::json;
std::string string(const Json& value, const char* key) {
    const auto it = value.find(key);
    return it != value.end() && it->is_string() ? it->get<std::string>() : std::string();
}
std::int64_t number(const Json& value, const char* key) {
    const auto it = value.find(key);
    return it != value.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0;
}
// Native errors can carry request bodies, account guidance and untrusted text.
// Forward only known machine codes and structured HTTP status classes.
std::string failureCode(const Json& error) {
    const auto info = error.find("codex_error_info");
    const auto code = info != error.end() && info->is_string() ? info->get<std::string>() : string(error, "code");
    if (code == "server_is_overloaded" || code == "server_overloaded" || code == "policy_capacity_unavailable")
        return "overloaded";
    if (code == "unauthorized" || code == "invalid_api_key") return "unauthorized";
    if (code == "model_not_found") return "model_unavailable";
    if (code == "context_window_exceeded" || code == "context_length_exceeded") return "context_full";
    if (code == "usage_limit_exceeded" || code == "api_key_spend_limit_exceeded" ||
        code == "project_spend_limit_exceeded" || code == "organization_spend_limit_exceeded" ||
        code == "session_budget_exceeded" || code == "insufficient_quota") return "quota";
    if (code == "rate_limit_exceeded") return "rate_limited";
    if (code == "bad_request" || code == "invalid_prompt") return "bad_request";
    if (code == "internal_server_error") return "server_error";
    if (code == "sandbox_error") return "sandbox";
    if (info != error.end() && info->is_object()) {
        for (const auto* field : {"http_connection_failed", "response_stream_connection_failed",
                                  "response_stream_disconnected", "response_too_many_failed_attempts"}) {
            const auto detail = info->find(field);
            if (detail == info->end()) continue;
            const auto status = number(*detail, "http_status_code");
            if (status == 401) return "unauthorized";
            if (status == 403) return "access_denied";
            if (status == 404) return "model_unavailable";
            if (status == 429) return "rate_limited";
            if (status == 400 || status == 422) return "bad_request";
            if (status >= 500 && status < 600) return "server_error";
            return "connection";
        }
    }
    // API rejections can arrive as Other with a complete provider JSON
    // envelope in message. Only inspect bounded JSON, never match prose or
    // forward a provider-controlled field to UI, logging or sync.
    if (code.empty() || code == "other" || code == "invalid_request_error") {
        const auto message = error.find("message");
        Json parsed;
        if (message != error.end() && message->is_string()) {
            const auto& body = message->get_ref<const std::string&>();
            if (!body.empty() && body.size() <= 16384 && body.front() == '{')
                parsed = Json::parse(body, nullptr, false);
        }
        const auto detail = parsed.find("error");
        const auto& fields = detail != parsed.end() && detail->is_object() ? *detail : error;
        const auto reason = string(fields, "code");
        if (reason == "codex_byok_restricted_by_api_credit_promo") return "codex_credit_restriction";
        if (reason == "model_not_found") return "model_unavailable";
        if (reason == "insufficient_quota") return "quota";
        if (reason == "invalid_api_key") return "unauthorized";
        if (string(fields, "type") == "invalid_request_error") {
            if (string(fields, "param") == "reasoning.effort" &&
                (reason == "unsupported_value" || reason == "unsupported_parameter"))
                return "unsupported_effort";
            return "bad_request";
        }
    }
    if (code == "codex_byok_restricted_by_api_credit_promo") return "codex_credit_restriction";
    return "model_request_failed";
}

std::int64_t count(const Json& object, const char* field) {
    const auto it = object.find(field);
    if (it == object.end() || !it->is_number_integer()) return -1;
    const auto value = it->get<std::int64_t>();
    return value >= 0 ? value : -1;
}
struct Snapshot {
    std::optional<MaiConversationMessage> message;
    std::string hiddenId;
};
Snapshot projectSnapshot(const Json& msg) {
    Snapshot snapshot;
    const auto& item = msg.at("item");
    MaiConversationMessage message;
    message.id = string(item, "id");
    message.turnId = string(msg, "turn_id");
    if (message.id.empty()) return snapshot;
    message.createdMillis = number(msg, "started_at_ms");
    message.completedMillis = number(msg, "completed_at_ms");
    MaiConversationPart part;
    // Codex exposes one stable item identity for an atomic message's
    // text content; no synthetic backend content-part ID is created.
    part.id = message.id;
    part.createdMillis = message.createdMillis;
    const auto itemType = string(item, "type");
    if (itemType == "UserMessage" || itemType == "AgentMessage") {
        const bool user = itemType == "UserMessage";
        message.role = user ? MaiConversationRole::User : MaiConversationRole::Assistant;
        message.direction = user ? MaiConversationDirection::Outgoing : MaiConversationDirection::Incoming;
        message.delivery = user ? MaiConversationDelivery::Sent : MaiConversationDelivery::Received;
        if (!user && item.contains("moderation") && item["moderation"].is_object()) {
            const auto& moderation = item["moderation"];
            if (moderation.contains("display") && moderation["display"].is_object() &&
                string(moderation["display"], "mode") != "show") {
                snapshot.hiddenId = message.id;
                return snapshot;
            }
        }
        const auto& content = item.at("content");
        for (const auto& entry : content) {
            const auto entryType = string(entry, "type");
            if (entryType == "Text" || entryType == "text") part.text += string(entry, "text");
            // Only managed, typed desktop references are eligible for local
            // preview. Never interpret user text, image URLs or arbitrary paths.
            if (user && entryType == "desktop_image" && message.parts.size() < 10) {
                const auto key = string(entry, "key");
                if (key.size() != 12 || key.find_first_not_of(
                        "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") != std::string::npos)
                    continue;
                MaiConversationPart image;
                image.kind = MaiConversationPartKind::Image;
                image.id = image.attachmentId = "local-image-" + key;
                message.parts.push_back(std::move(image));
            }
        }
        // Completed-only sources normally suppress starts before delivery.
        // An older producer may still send them. Never publish their draft.
        if (!user && !maiConversationTextVisible(part.text, string(msg,"type") != "item_started" &&
            (!item.contains("status") || string(item,"status") == "completed"))) return snapshot;
        part.kind = MaiConversationPartKind::Text;
        if (!message.parts.empty()) {
            // Older desktop builds prepended this marker. Strip it only when
            // the native item itself supplies exactly the matching image count.
            const auto marker = std::string("[图片 × ") + std::to_string(message.parts.size()) + "]";
            if (part.text == marker) part.text.clear();
            else if (part.text.rfind(marker + "\n", 0) == 0) part.text.erase(0, marker.size() + 1);
            if (!part.text.empty()) message.parts.insert(message.parts.begin(), std::move(part));
            snapshot.message = std::move(message);
            return snapshot;
        }
    } else if (itemType == "CommandExecution" || itemType == "FileChange" || itemType == "McpToolCall" || itemType == "DynamicToolCall") {
        // The patch itself stays in the original item store until expanded.
        const std::string name = itemType == "CommandExecution" ? "exec_command" :
                        itemType == "FileChange" ? "fileChange" : string(item, "tool");
        std::optional<int> exitCode;
        std::optional<double> millis;
        // Live and stored native commands carry seconds/nanoseconds. Keep
        // status metadata separate from the lazy command and output pages.
        if (itemType == "CommandExecution") {
            if (const auto duration = item.find("duration"); duration != item.end() && duration->is_object() &&
                duration->contains("secs") && duration->at("secs").is_number_unsigned() &&
                duration->contains("nanos") && duration->at("nanos").is_number_unsigned() &&
                duration->at("nanos") < 1000000000)
                millis = duration->at("secs").get<double>() * 1000 +
                                      duration->at("nanos").get<double>() / 1000000;
            if (const auto code = item.find("exit_code"); code != item.end() && code->is_number_integer() &&
                code->get<double>() >= std::numeric_limits<int>::min() &&
                code->get<double>() <= std::numeric_limits<int>::max())
                exitCode = code->get<int>();
        }
        maiConversationSetTool(part, name, string(item, "status"), exitCode, millis);
    } else {
        return snapshot;  // Source-specific/opaque items are not generic text.
    }
    message.parts.push_back(std::move(part));
    snapshot.message = std::move(message);
    return snapshot;
}
}  // namespace

std::vector<MaiConversationEvent> maiProjectCodexConversationEvent(const MaiConversationScope& scope,
                                                                   std::string_view nativeEvent) {
    std::vector<MaiConversationEvent> result;
    if (nativeEvent.size() > 8 * 1024 * 1024) return result;
    try {
        const auto envelope = Json::parse(nativeEvent);
        if (string(envelope, "thread_id") != scope.identity.conversationId) return result;
        const auto nativeSequence = envelope.value("sequence", std::uint64_t(0));
        if (!nativeSequence || nativeSequence > std::numeric_limits<std::uint64_t>::max() / 2) return result;
        // One original user item can produce a receipt and a message. Give
        // both distinct delivery ordinals; native item/request IDs stay intact.
        auto sequence = nativeSequence * 2;
        const auto emit = [&](MaiConversationEventBody body) {
            result.push_back({scope, sequence++, std::move(body)});
        };
        const auto kind = string(envelope, "kind");
        if (kind == "input_started" || kind == "input_steered") {
            const auto request = string(envelope, "request_id");
            const auto& turns = envelope.at("payload");
            // The first ID is the actual turn. The optional second ID is its root.
            if (!request.empty() && turns.is_array() && !turns.empty() && turns.front().is_string()) {
                const auto& turn = turns.front().get_ref<const std::string&>();
                if (!turn.empty()) emit(MaiConversationInputTurn{request, turn});
            }
            return result;
        }
        if (kind == "error") {
            const auto code = string(envelope, "payload");
            const bool resync =
                code == "native_event_too_large_resync_required" || code == "live_snapshot_unavailable_resync_required";
            emit(MaiConversationFailure{string(envelope, "request_id"),
                                        resync ? "source_resync_required" : "codex_request_failed",
                                        resync ? "Backend delivery unavailable" : "Backend request failed"});
            return result;
        }
        if (kind == "live_snapshot") {
            const auto& payload = envelope.at("payload");
            if (!payload.at("items").is_array() || payload.at("items").size() > 150) return result;
            MaiConversationLiveSnapshot snapshot;
            snapshot.requestId = string(envelope, "request_id");
            snapshot.activity.turnId = string(payload, "running_turn");
            snapshot.activity.running = !snapshot.activity.turnId.empty();
            snapshot.historyReady = payload.value("history_ready", true);
            for (const auto& item : payload.at("items")) {
                auto projected = projectSnapshot(item);
                if (!projected.hiddenId.empty()) snapshot.removedMessageIds.push_back(std::move(projected.hiddenId));
                if (!projected.message) continue;
                // Live pages can include older turns and later tool messages.
                auto& activity = snapshot.activity;
                const auto& message = *projected.message;
                if (activity.running && message.turnId == activity.turnId && message.createdMillis > 0 &&
                    (!activity.startedMillis || message.createdMillis < activity.startedMillis))
                    activity.startedMillis = message.createdMillis;
                snapshot.messages.push_back(std::move(*projected.message));
            }
            emit(std::move(snapshot));
            return result;
        }
        if (kind == "approval") {
            const auto& payload = envelope.at("payload");
            MaiConversationApproval approval;
            approval.permissionId = string(payload, "id");
            approval.messageId = string(payload, "call_id");
            approval.partId = approval.messageId;
            approval.turnId = string(payload, "turn_id");
            approval.title = string(payload, "title");
            approval.summary = string(payload, "summary");
            if (approval.permissionId.empty() || approval.summary.size() > 256 * 1024 ||
                !payload.at("choices").is_array() || payload.at("choices").size() > 32)
                return result;
            for (const auto& choice : payload.at("choices")) {
                const auto kind = string(choice, "kind");
                approval.choices.push_back({string(choice, "key"), string(choice, "title"),
                                            kind == "approve"    ? MaiConversationPermissionChoiceKind::Approve
                                            : kind == "remember" ? MaiConversationPermissionChoiceKind::Remember
                                                                 : MaiConversationPermissionChoiceKind::Reject});
            }
            if (!approval.choices.empty()) emit(std::move(approval));
            return result;
        }
        if (kind == "approval_closed") {
            const auto id = string(envelope, "payload");
            if (!id.empty()) emit(MaiConversationApprovalRemoved{id});
            return result;
        }
        if (kind == "question") {
            const auto& payload = envelope.at("payload");
            MaiConversationQuestion question;
            question.questionId = string(payload, "id");
            question.messageId = string(payload, "call_id");
            question.partId = question.messageId;
            question.turnId = string(payload, "turn_id");
            const auto& fields = payload.at("questions");
            if (question.questionId.empty() || !fields.is_array() || fields.size() > 16) return result;
            for (const auto& field : fields) {
                MaiConversationQuestionField value;
                value.id = string(field, "id");
                value.header = string(field, "header");
                value.prompt = string(field, "question");
                value.allowOther = field.value("isOther", false);
                value.secret = field.value("isSecret", false);
                if (value.id.empty()) return result;
                if (field.contains("options") && field["options"].is_array())
                    for (const auto& option : field["options"])
                        value.options.push_back({string(option, "label"), string(option, "description")});
                question.fields.push_back(std::move(value));
            }
            emit(std::move(question));
            return result;
        }
        if (kind == "question_closed") {
            const auto id = string(envelope, "payload");
            if (!id.empty()) emit(MaiConversationQuestionRemoved{id});
            return result;
        }
        if (kind == "permission_policy") {
            const auto& policy = envelope.at("payload").at("policy");
            MaiConversationPermissionState state{string(envelope, "request_id"), std::nullopt};
            if (policy == "ask") state.policy = MaiConversationPermissionPolicy::Ask;
            else if (policy == "assisted") state.policy = MaiConversationPermissionPolicy::Assisted;
            else if (policy == "full_access") state.policy = MaiConversationPermissionPolicy::FullAccess;
            else if (!policy.is_null()) return result;
            emit(std::move(state));
            return result;
        }
        if (kind == "model_configuration") {
            const auto& payload = envelope.at("payload");
            MaiConversationModelState state;
            state.requestId = string(envelope, "request_id");
            state.modelId = string(payload, "model");
            state.effort = string(payload, "effort");
            if (state.modelId.empty() || !payload.at("choices").is_array() || payload.at("choices").size() > 16)
                return result;
            for (const auto& value : payload.at("choices")) {
                MaiConversationModelOption option;
                option.id = string(value, "id");
                option.contextWindow = std::max<std::int64_t>(0, count(value, "context_window"));
                if (option.id.empty() || option.id.size() > 256 || !value.at("efforts").is_array() ||
                    value.at("efforts").size() > 16)
                    return result;
                for (const auto& effort : value.at("efforts")) {
                    if (!effort.is_string() || effort.get_ref<const std::string&>().size() > 64) return result;
                    option.efforts.push_back(effort.get<std::string>());
                }
                state.choices.push_back(std::move(option));
            }
            if (std::none_of(state.choices.begin(), state.choices.end(),
                             [&](const auto& choice) { return choice.id == state.modelId; }))
                return result;
            emit(std::move(state));
            return result;
        }
        if (kind == "tool_page") {
            const auto& payload = envelope.at("payload");
            MaiConversationToolPage page;
            page.requestId = string(envelope, "request_id");
            page.messageId = string(payload, "message_id");
            page.partId = page.messageId;
            const auto field = string(payload, "field");
            if (field == "input")
                page.field = MaiConversationToolField::Input;
            else if (field == "working_directory")
                page.field = MaiConversationToolField::WorkingDirectory;
            else if (field == "output")
                page.field = MaiConversationToolField::Output;
            else if (field == "error")
                page.field = MaiConversationToolField::Error;
            else
                return result;
            page.text = string(payload, "text");
            // The owner translates the private Core cursor to a byte range.
            // Local readers also accept older engines without a total.
            page.totalBytes = payload.value("total_bytes", std::uint64_t(0));
            page.nextCursor = string(payload, "next_cursor");
            page.hasMore = !page.nextCursor.empty();
            if (page.messageId.empty() || page.text.size() > 32768 || page.nextCursor.size() > 4096) return result;
            emit(std::move(page));
            return result;
        }
        if (kind == "history_page") {
            const auto& payload = envelope.at("payload");
            const auto& items = payload.at("items");
            if (!items.is_array() || items.size() > 150) return result;
            MaiConversationHistoryResult page;
            page.requestId = string(envelope, "request_id");
            page.nextCursor = string(payload, "next_cursor");
            page.hasMore = !page.nextCursor.empty();
            for (const auto& item : items) {
                auto snapshot = projectSnapshot(item);
                if (snapshot.message) page.messages.push_back(std::move(*snapshot.message));
            }
            // The backend pages from newest to oldest; each UI page is in
            // conversation order, with the ORIGINAL cursor continuing older.
            std::reverse(page.messages.begin(), page.messages.end());
            emit(std::move(page));
            return result;
        }
        if (kind != "core_event") return result;
        const auto& msg = envelope.at("payload").at("msg");
        if (msg.contains("thread_id") && string(msg, "thread_id") != scope.identity.conversationId) return result;
        const auto type = string(msg, "type");
        if (type == "token_count") {
            const auto& info = msg.at("info");
            const auto& last = info.at("last_token_usage");
            MaiConversationUsage usage;
            usage.total = count(last, "total_tokens");
            if (usage.total <= 0) return result;  // No sample on a limits-only notification.
            usage.input = count(last, "input_tokens");
            usage.cached = count(last, "cached_input_tokens");
            usage.output = count(last, "output_tokens");
            usage.reasoning = count(last, "reasoning_output_tokens");
            usage.window = std::max<std::int64_t>(0, count(info, "model_context_window"));
            if (info.contains("total_token_usage")) usage.cumulative = count(info.at("total_token_usage"), "total_tokens");
            emit(std::move(usage));
        } else if (type == "agent_message_content_delta") {
            const auto item = string(msg, "item_id");
            if (!item.empty()) emit(MaiConversationTextDelta{item, item, string(msg, "delta")});
        } else if (type == "item_started" || type == "item_completed") {
            auto snapshot = projectSnapshot(msg);
            if (!snapshot.hiddenId.empty()) emit(MaiConversationMessageRemoved{snapshot.hiddenId});
            if (!snapshot.message) return result;
            if (string(msg.at("item"), "type") == "UserMessage" && type == "item_started") {
                const auto clientId = string(msg.at("item"), "client_id");
                if (!clientId.empty()) emit(MaiConversationInputReceipt{clientId, snapshot.message->id});
            }
            emit(std::move(*snapshot.message));
        } else if (type == "task_started" || type == "turn_started") {
            const auto turn = string(msg, "turn_id");
            const auto seconds = number(msg, "started_at");
            const auto started = seconds > 0 && seconds <= std::numeric_limits<std::int64_t>::max() / 1000
                ? seconds * 1000 : 0;
            if (!turn.empty()) emit(MaiConversationActivity{turn, true, started});
        } else if (type == "task_complete" || type == "turn_complete") {
            const auto turn = string(msg, "turn_id");
            if (!turn.empty()) {
                emit(MaiConversationActivity{turn, false});
                const bool failed = msg.contains("error") && !msg["error"].is_null();
                emit(MaiConversationTurnOutcome{turn, failed ? MaiConversationTurnState::Failed
                                                             : MaiConversationTurnState::Completed,
                                                 failed ? failureCode(msg.at("error")) : std::string{}});
            }
        } else if (type == "turn_aborted") {
            const auto turn = string(msg, "turn_id");
            if (!turn.empty()) {
                emit(MaiConversationActivity{turn, false});
                emit(MaiConversationTurnOutcome{turn, MaiConversationTurnState::Canceled});
            }
        } else if (type == "error") {
            // Original Codex login guidance must not become an application
            // authentication flow. Host renders its own typed failure/action.
            emit(
                MaiConversationFailure{string(envelope, "request_id"), failureCode(msg), "Model request failed"});
        }
    } catch (const Json::exception&) {
        // Malformed or future incompatible payloads cannot mutate a transcript.
    }
    return result;
}
