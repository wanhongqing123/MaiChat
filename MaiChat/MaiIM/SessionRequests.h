// Private SDK request encoder. One correlation ID covers the complete
// directory. A rejected row never replaces the directory with a partial page.
#pragma once
#include "SessionClient.h"
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <algorithm>

namespace MaiIM::session {
using Status = SessionClient::Status;
struct Encoded {
    Status status;
    std::vector<std::string> frames;
};

inline Encoded encode(const std::string& id,const std::string& operation,const std::string& data) {
    using Json = nlohmann::json;
    constexpr size_t maxFrame = 96 * 1024;
    constexpr size_t maxCatalog = 4096;
    if (id.empty() || id.size()>128 || operation.empty() || operation.size()>64)
        return {Status::Invalid,{}};
    if (data.size() > (operation=="presence" ? 8*1024*1024 : 800*1024))
        return {Status::TooLarge,{}};
    auto body=Json::parse(data,nullptr,false);
    if (!body.is_object()) return {Status::Invalid,{}};
    const auto frame=[&](const Json& payload){
        return Json{{"id",id},{"op",operation},{"body",payload}}.dump();
    };
    if (operation!="presence") {
        auto packet=frame(body);
        if (packet.size()>(operation=="session.resolve" ? 800*1024 : maxFrame))
            return {Status::TooLarge,{}};
        return {Status::Queued,{std::move(packet)}};
    }
    if (!body.contains("sessions") || !body.at("sessions").is_array() ||
        body.contains("page") || body.contains("rows") || body.contains("final"))
        return {Status::Invalid,{}};
    // The replica adds negotiated capabilities before sending. Reserve space
    // even when a single directory would just fit the unnegotiated frame.
    constexpr size_t limit=maxFrame-512;
    if (body["sessions"].size()>maxCatalog) return {Status::TooLarge,{}};
    if (body["sessions"].size()<=200) {
        auto packet=frame(body);
        if (packet.size()<=limit) return {Status::Queued,{std::move(packet)}};
    }
    auto rows=std::move(body["sessions"]);
    body.erase("sessions");
    if (rows.empty()) return {Status::TooLarge,{}};
    Encoded result{Status::Queued,{}};
    for (size_t start=0;start<rows.size();) {
        body["page"]=start;
        body["rows"]=Json::array();
        body["final"]=false;
        auto bytes=frame(body).size();
        for (size_t i=start;i<rows.size() && i<start+80;++i) {
            const auto cost=rows[i].dump().size()+1;
            if (bytes+cost>limit) break;
            bytes+=cost;
            body["rows"].push_back(std::move(rows[i]));
        }
        if (body["rows"].empty()) return {Status::TooLarge,{}};
        start+=body["rows"].size();
        body["final"]=start==rows.size();
        result.frames.emplace_back(frame(body));
    }
    return result;
}
} // namespace MaiIM::session
