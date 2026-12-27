#pragma once

#include "MaiConversationMessage.h"
#include <cmath>
#include <string_view>

// A public step has the same semantics irrespective of provider or transport.
// Keep native identifiers and lazy-read names at the source. The public wire
// names the operation, never the executable handler or its arguments.
inline std::string_view maiConversationOperation(std::string_view name) {
    return name == "exec_command" || name == "shell" ? "commandExecution" : name;
}

// Item completion and turn completion are distinct. A source may commit a
// step during a running turn. A draft or hidden item is never a boundary.
inline bool maiConversationTextVisible(std::string_view text, bool committed, bool permitted = true) {
    return committed && permitted && text.find_first_not_of(" \r\n\t") != std::string_view::npos;
}

inline MaiConversationToolState maiConversationToolState(std::string_view status,
                                                        std::optional<int> exitCode = {}) {
    using State = MaiConversationToolState;
    if (status == "declined") return State::Declined;
    if (status == "interrupted" || status == "cancelled" || status == "canceled") return State::Canceled;
    if (status == "pending") return State::Pending;
    if (status == "running" || status == "in_progress" || status == "inProgress") return State::Running;
    if (status == "failed" || status == "error" || (exitCode && *exitCode != 0)) return State::Failed;
    if (status == "completed") return State::Completed;
    return State::Unknown;
}

inline void maiConversationSetTool(MaiConversationPart& part, std::string_view name, std::string_view status,
                                   std::optional<int> exitCode = {}, std::optional<double> duration = {}) {
    part.kind = MaiConversationPartKind::Tool;
    part.toolName = name;
    part.toolState = maiConversationToolState(status, exitCode);
    part.exitCode = exitCode;
    part.durationMillis = duration && std::isfinite(*duration) && *duration >= 0 ? duration : std::nullopt;
}

// Stable public names for the Qt and mobile renderers. Unknown values must
// never be presented as completed commands.
inline const char* maiConversationToolStateName(MaiConversationToolState state) {
    using State = MaiConversationToolState;
    switch (state) {
        case State::Pending: return "pending";
        case State::Running: return "running";
        case State::Completed: return "completed";
        case State::Failed: return "error";
        case State::Declined: return "declined";
        case State::Canceled: return "canceled";
        case State::Unknown: return "unknown";
    }
    return "unknown";
}
