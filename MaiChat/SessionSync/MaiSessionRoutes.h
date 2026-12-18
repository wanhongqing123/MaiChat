// IP endpoints are data, not identities. The TLS name always comes from
// the application's trusted origin. Never pass a server-supplied name to DNS.
#pragma once
#include "../../MaiAgent/third_party/nlohmann/json.hpp"
#include <asio/ip/address_v4.hpp>
#include <set>
#include <string>
#include <vector>

struct MaiSessionRoute {
    std::string ip;
    unsigned short quic=0, tls=0, wss=0;

    // A token refresh with an identical ordered list keeps the retry cursor.
    bool operator==(const MaiSessionRoute& other) const {
        return ip==other.ip && quic==other.quic && tls==other.tls && wss==other.wss;
    }

    static std::vector<MaiSessionRoute> parse(const std::string& text) {
        if (text.empty() || text.size()>4096) return {};
        const auto list=nlohmann::json::parse(text,nullptr,false);
        if (!list.is_array() || list.empty() || list.size()>8) return {};
        std::vector<MaiSessionRoute> routes;
        std::set<std::string> seen;
        bool fallback=false;
        for (const auto& row:list) {
            if (!row.is_object() || !row.contains("ip") || !row["ip"].is_string()) return {};
            auto ip=row["ip"].get<std::string>();
            asio::error_code ec;
            auto addr=asio::ip::make_address_v4(ip,ec);
            if (ec || addr.to_string()!=ip || addr.is_unspecified() || addr.is_multicast() ||
                addr==asio::ip::address_v4::broadcast() || !seen.insert(ip).second) return {};
#ifndef MAICHAT_SESSION_SYNC_TEST
            const auto b=addr.to_bytes();
            if (addr.is_loopback() || b[0]==0 || b[0]==10 || (b[0]==169 && b[1]==254) ||
                (b[0]==172 && b[1]>=16 && b[1]<=31) || (b[0]==192 && b[1]==168) || b[0]>=240) return {};
#endif
            for (auto key:{"quic","tls","wss"})
                if (!row.contains(key) || !row[key].is_number_unsigned() || row[key]>65535) return {};
            MaiSessionRoute entry{ip,row["quic"].get<unsigned short>(),row["tls"].get<unsigned short>(),
                                  row["wss"].get<unsigned short>()};
            if ((!entry.quic && !entry.tls && !entry.wss) || (entry.wss && entry.wss!=443)) return {};
            if (entry.wss) fallback=true;
            routes.push_back(entry);
        }
        if (!fallback) return {};
        return routes;
    }
};
