#pragma once

#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <chrono>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#ifdef __APPLE__
#include <os/log.h>
#endif

namespace MaiIM::Diagnostics {
using Event = nlohmann::json;
using Clock = std::chrono::steady_clock;

// Shared by the delivery state machine and transport worker. Never invoke a
// host callback under a client lock. Keep only bounded, preselected metadata.
struct Recent {
    std::mutex mutex;
    std::deque<std::string> lines;
    unsigned long long sequence = 0;
};
inline Recent& recent() {
    static Recent data;
    return data;
}
inline void record(Event event, bool failed=false) noexcept {
    try {
        auto& data=recent();
        std::lock_guard<std::mutex> guard(data.mutex);
        event["component"]="maiim.sdk";
        event["time_ms"]=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        event["seq"]=++data.sequence;
        auto line=event.dump();
        if (data.lines.size()>=256) data.lines.pop_front();
        data.lines.push_back(line);
#ifdef __APPLE__
        static os_log_t log=os_log_create("life.ichat.maiim","delivery");
        os_log_with_type(log,failed?OS_LOG_TYPE_ERROR:OS_LOG_TYPE_DEFAULT,"%{public}s",line.c_str());
#else
        (void)failed;
#endif
    } catch (...) { /* Telemetry must never consume or replay a ticket. */ }
}
inline long long elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now()-start).count();
}
inline void transport(const char* route,const char* phase,Clock::time_point start,int status=0) noexcept {
    try {
        record({{"op","connection"},{"transport",route},{"phase",phase},
            {"ms",elapsed(start)},{"status",status}},std::string_view(phase)=="failed");
    } catch (...) {}
}
}
