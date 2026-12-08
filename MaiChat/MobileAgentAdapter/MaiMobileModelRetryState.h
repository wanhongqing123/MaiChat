#pragma once

#include "MaiEventBus.h"

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>

struct MaiMobileModelRetry {
    std::string sessionId;
    std::string turnId;
    MaiModelRetryStatus status;
};

// Transient, non-consuming projection of existing typed Core events. The bridge
// holds its mutex while observing/reading; this class performs no I/O, parsing,
// scheduling or UI work. Unknown/closed turns cannot revive a reconnect banner.
// A replacement account/Agent must clear this projection after the old Core's
// callback lifetime barrier. Ordinary snapshots never consume another session.
class MaiMobileModelRetryState {
public:
    void observe(const MaiEvent& event);
    std::optional<MaiMobileModelRetry> current(const std::string& sessionId,
                                              const std::string& activeTurnId, bool busy) const;
    void clear();

private:
    struct Entry {
        std::string turnId;
        std::unordered_set<std::string> messageIds;
        std::optional<MaiModelRetryStatus> retry;
        bool closed = false;
        bool deleted = false;
    };
    std::unordered_map<std::string, Entry> mEntries;
};
