#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <optional>
#include <string>
#include <utility>

// Public event identity, independent of IM addresses and SDK delivery IDs.
// The content travels once, in the carrier's text, parts or attachment slot.
// This value is display metadata only: it cannot select an account or grant a command.
namespace MaiConversation {
struct RemoteEvent {
    std::string kind, sessionId, turnId, id, state;
    std::optional<std::uint64_t> seq;
    unsigned index = 0, count = 0;
};

inline nlohmann::json remoteHeader(const RemoteEvent& event) {
    using Json = nlohmann::json;
    Json header{{"ns", "mai.conversation"}, {"v", 1},        {"kind", event.kind}, {"sessionId", event.sessionId},
                {"turnId", event.turnId},   {"id", event.id}};
    if (!event.state.empty()) header["state"] = event.state;
    if (event.seq) header["seq"] = *event.seq;
    if (event.count) header["fragment"] = {{"index", event.index}, {"count", event.count}};
    return header;
}

inline std::optional<RemoteEvent> readRemoteHeader(const nlohmann::json& header) {
    using Json = nlohmann::json;
    if (!header.is_object()) return {};
    const auto field = [](const Json& obj, const char* key) {
        const auto it = obj.find(key);
        return it != obj.end() && it->is_string() ? it->get<std::string>() : std::string{};
    };
    RemoteEvent event{field(header, "kind"), field(header, "sessionId"), field(header, "turnId"), field(header, "id"),
                      field(header, "state")};
    if (event.kind != "message" && event.kind != "input" && event.kind != "tool" && event.kind != "tool.delta" &&
        event.kind != "activity" && event.kind != "receipt" && event.kind != "result" && event.kind != "error" &&
        event.kind != "approval" && event.kind != "question" && event.kind != "interrupt" &&
        event.kind != "attachment" && event.kind != "remove")
        return {};
    if (event.sessionId.empty() || event.id.empty() || event.sessionId.size() > 256 || event.turnId.size() > 256 ||
        event.id.size() > 256 || event.state.size() > 64)
        return {};
    if (header.contains("seq")) {
        if (!header["seq"].is_number_unsigned() || header["seq"] > 9007199254740991ULL) return {};
        event.seq = header["seq"].get<std::uint64_t>();
    }
    if (header.contains("fragment")) {
        const auto& f = header["fragment"];
        if (!f.contains("index") || !f.contains("count") || !f["index"].is_number_unsigned() ||
            !f["count"].is_number_unsigned() || f["count"] < 2 || f["count"] > 256 || f["index"] < 1 ||
            f["index"] > f["count"])
            return {};
        event.index = f["index"].get<unsigned>();
        event.count = f["count"].get<unsigned>();
    }
    if (header != remoteHeader(event)) return {};
    return event;
}
}  // namespace MaiConversation
