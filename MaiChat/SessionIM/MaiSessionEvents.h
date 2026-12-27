#pragma once

#include "../Conversation/MaiRemoteEvent.h"

// Session Sync binding. The existing room, owner epoch, history cursor,
// delivery and lazy-read fields remain transport responsibilities.
namespace MaiConversation {
inline std::string sessionEvents(const std::string& operation, const std::string& bytes) {
    if (operation != "publish") return bytes;
    using Json = nlohmann::json;
    auto body = Json::parse(bytes, nullptr, false);
    if (!body.is_object() || !body.contains("messages") || !body["messages"].is_array()) return bytes;
    const auto value = [](const Json& obj, const char* key) {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    const auto room = value(body, "session_id"), turn = value(body, "turnId");
    if (room.empty()) return bytes;
    const bool busy = body.contains("busy") && body["busy"] == true;
    body["conversation"] =
        remoteHeader({"activity", room, turn, turn.empty() ? room : turn, busy ? "running" : "idle"});
    if (body.contains("outcome")) {
        const auto terminal = body.at("outcome");
        const auto id = value(terminal, "id"), state = value(terminal, "state");
        if (!id.empty() && (state == "completed" || state == "canceled" || state == "error"))
            body["outcome"] = remoteHeader({state == "error" ? "error" : "result", room, id, id, state});
        else
            body.erase("outcome");
    }
    for (auto& row : body["messages"]) {
        if (!row.is_object() || value(row, "id").empty()) continue;
        const auto id = value(row, "id");
        const auto rowTurn = value(row, "turnId");
        RemoteEvent event{value(row, "role") == "user" ? "input" : "message", room, rowTurn, id};
        const auto parts = row.find("parts");
        if (parts != row.end() && parts->is_array() && parts->size() == 1 && value(parts->front(), "kind") == "tool") {
            event.kind = "tool";
            event.state = value(parts->front(), "state");
        }
        const auto chunk = row.find("textChunk");
        if (chunk != row.end() && chunk->is_object() && !value(*chunk, "id").empty() && chunk->contains("index") &&
            (*chunk)["index"].is_number_unsigned() && chunk->contains("count") &&
            (*chunk)["count"].is_number_unsigned()) {
            // The storage key addresses a physical piece. The event ID is
            // the logical message, always using one-based fragment indexes.
            event.id = value(*chunk, "id");
            event.index = (*chunk)["index"].get<unsigned>() + 1;
            event.count = (*chunk)["count"].get<unsigned>();
        }
        row["conversation"] = remoteHeader(event);
    }
    for (const auto* name : {"permissions", "questions"}) {
        auto it = body.find(name);
        if (it == body.end() || !it->is_array()) continue;
        // Routing controls have a separate 16 KiB relay budget. Keep
        // optional display identity out of an already full control list.
        auto annotated = *it;
        for (auto& item : annotated) {
            const auto key = value(item, "id");
            if (!key.empty())
                item["conversation"] =
                    remoteHeader({name[0] == 'p' ? "approval" : "question", room, turn, key, "pending"});
        }
        if (annotated.dump().size() <= 16 * 1024 &&
            body.dump().size() + annotated.dump().size() - it->dump().size() <= 95 * 1024)
            *it = std::move(annotated);
    }
    return body.dump();
}
}  // namespace MaiConversation
