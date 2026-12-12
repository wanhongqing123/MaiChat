// 文件作用：为iOS/Android宿主暴露同一只读归并核心；只转换ABI与JSON，不复制工具协议校验。
#include "MaiRemoteToolEventsC.h"

#include "MaiRemoteToolEvents.h"
#include "json.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>

namespace {
using Json = nlohmann::json;
using Events = MaiRemoteToolEvents;
constexpr std::size_t kMaxRequestBytes = 16 * 1024 * 1024;
constexpr std::uint64_t kMaxSafeInteger = 9007199254740991ULL;

const char* statusName(Events::Status status) {
    switch (status) {
    case Events::Status::NotTool: return "not_tool";
    case Events::Status::Invalid: return "invalid";
    case Events::Status::Partial: return "partial";
    case Events::Status::Duplicate: return "duplicate";
    case Events::Status::Updated: return "updated";
    case Events::Status::Ignored: return "ignored";
    case Events::Status::LimitExceeded: return "limit_exceeded";
    }
    return "invalid";
}

Json response(Events::Status status) {
    return {{"status", statusName(status)}, {"cardKey", ""}, {"isNewCard", false}};
}

Json response(const Events::Result& result) {
    auto value = response(result.status);
    value["cardKey"] = result.cardKey;
    value["isNewCard"] = result.isNewCard;
    if (result.cardJson) value["cardJson"] = *result.cardJson;
    return value;
}

std::string field(const Json& request, const char* name) {
    const auto found = request.find(name);
    return found != request.end() && found->is_string() ? found->get<std::string>() : std::string();
}

bool identity(const std::string& value, std::size_t maximum) {
    return !value.empty() && value.size() <= maximum && value.find_first_not_of(" \t\r\n") != std::string::npos;
}

bool nowMilliseconds(const Json& request, std::int64_t* value) {
    const auto found = request.find("nowMs");
    if (found == request.end() || !found->is_number_integer()) return false;
    if (found->is_number_unsigned()) {
        const auto number = found->get<std::uint64_t>();
        if (number > kMaxSafeInteger) return false;
        *value = static_cast<std::int64_t>(number);
    } else {
        *value = found->get<std::int64_t>();
        if (*value < 0 || static_cast<std::uint64_t>(*value) > kMaxSafeInteger) return false;
    }
    return true;
}

char* ownedString(const char* bytes, std::size_t size) {
    auto* result = static_cast<char*>(std::malloc(size + 1));
    if (!result) return nullptr;
    std::memcpy(result, bytes, size);
    result[size] = '\0';
    return result;
}

char* invalidResponse() {
    constexpr char invalid[] = "{\"status\":\"invalid\",\"cardKey\":\"\",\"isNewCard\":false}";
    return ownedString(invalid, sizeof(invalid) - 1);
}

Json dispatch(Events& core, const Json& request) {
    const auto invalid = response(Events::Status::Invalid);
    if (!request.is_object()) return invalid;
    const auto operation = field(request, "op");
    const auto scope = field(request, "scopeKey");
    const auto peer = field(request, "peerId");
    std::int64_t now = 0;
    if (operation == "process") {
        if (!request.contains("frameJson") || !request["frameJson"].is_string() || !nowMilliseconds(request, &now)) return invalid;
        return response(core.processFrame(scope, peer, field(request, "frameJson"), now));
    }
    if (operation == "restore") {
        if (!request.contains("cardJson") || !request["cardJson"].is_string()) return invalid;
        return response(core.restoreCard(scope, peer, field(request, "cardJson")));
    }
    if (operation == "clear") {
        if (request.contains("scopeKey")) {
            if (!identity(scope, 4096)) return invalid;
            core.clearScope(scope);
        } else core.clear();
        return response(Events::Status::Updated);
    }
    if (operation == "clear_peer") {
        if (!identity(scope, 4096) || !identity(peer, 256)) return invalid;
        core.clearPeer(scope, peer);
        return response(Events::Status::Updated);
    }
    if (operation == "export_pending") {
        if (!nowMilliseconds(request, &now)) return invalid;
        const auto snapshot = core.exportPendingSnapshot(scope, now);
        if (snapshot.empty()) return invalid;
        auto value = response(Events::Status::Updated);
        value["snapshotJson"] = snapshot;
        return value;
    }
    if (operation == "restore_pending") {
        const bool restored = request.contains("snapshotJson") && request["snapshotJson"].is_string() &&
            nowMilliseconds(request, &now) && core.restorePendingSnapshot(scope, field(request, "snapshotJson"), now);
        auto value = response(restored ? Events::Status::Updated : Events::Status::Invalid);
        value["restored"] = restored;
        return value;
    }
    return invalid;
}
} // namespace

extern "C" void* maiRemoteToolEventsCreate(void) {
    try { return new Events(); }
    catch (...) { return nullptr; }
}

extern "C" void maiRemoteToolEventsDestroy(void* handle) {
    try { delete static_cast<Events*>(handle); }
    catch (...) { /* 任何异常都不能跨宿主语言边界。 */ }
}

extern "C" char* maiRemoteToolEventsRequest(void* handle, const char* raw) {
    try {
        if (!handle || !raw) return invalidResponse();
        std::size_t size = 0;
        while (size <= kMaxRequestBytes && raw[size]) ++size;
        if (size > kMaxRequestBytes) return invalidResponse();
        const auto request = Json::parse(raw, raw + size, [](int depth, Json::parse_event_t, Json&) {
            if (depth > 16) throw std::runtime_error("ABI request exceeds nesting budget");
            return true;
        }, false);
        const auto serialized = dispatch(*static_cast<Events*>(handle), request).dump();
        return ownedString(serialized.data(), serialized.size());
    } catch (...) { return invalidResponse(); }
}

extern "C" void maiRemoteToolEventsFree(char* response) {
    std::free(response);
}

extern "C" int maiRemoteToolEventsIsNonToolFrame(const char* bytes, std::size_t length) {
    return MaiRemoteToolEvents::isNonToolFrame(bytes, length) ? 1 : 0;
}
