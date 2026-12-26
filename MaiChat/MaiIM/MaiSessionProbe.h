// A short admission-time sample on the Session worker. Only numeric endpoints
// from the validated login response are eligible. No TLS or account state
// enters a sample, and a missing reply never removes a fallback route.
#pragma once
#include "MaiSessionRoutes.h"
#include "MaiSessionProbePacket.h"
#include <asio.hpp>
#include <openssl/rand.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <memory>
#include <map>
#include <string_view>

namespace maisession {
using Clock=std::chrono::steady_clock;
using Millis=std::chrono::milliseconds;

struct Quality {
    std::array<int,3> rtt{};
    int count=0, occupancy=0, tcp=-1;

    int score() const {
        if (!count) return tcp<0?2000:1000+tcp;
        auto sorted=rtt;
        std::sort(sorted.begin(),sorted.begin()+count);
        // Millisecond equivalents. A partial sample is a loss hint, not a
        // long-term loss estimate. Penalize a busy ingress near capacity.
        return sorted[count/2]+(sorted[count-1]-sorted[0])/2+
               (3-count)*80+std::max(0,occupancy-75)*6;
    }
};

// Keep recent admission failures local to this socket. A small preference
// for the last working path avoids switching on sub-10 ms differences.
struct RecentPaths {
    std::string lastGood;
    std::map<std::string,Clock::time_point> failed;
    void record(const std::string& ip,bool opened) {
        if (ip.empty()) return;
        if (opened) {
            failed.erase(ip);
            lastGood=ip;
        } else {
            if (failed.size()>=16) failed.erase(failed.begin());
            failed[ip]=Clock::now()+std::chrono::seconds(30);
        }
    }
    int penalty(const std::string& ip,Clock::time_point now) const {
        const auto found=failed.find(ip);
        if (found!=failed.end() && found->second>now) return 120;
        return lastGood==ip?-10:0;
    }
};

class PathSample {
    using Udp=asio::ip::udp;
    using Tcp=asio::ip::tcp;
    Udp::socket udp;
    Tcp::socket tcp;
    asio::steady_timer timer;
    std::array<Clock::time_point,3> sent;
    std::array<std::string,3> requests;
    std::array<char,probeSize+1> buffer{};
    int issued=0;

    static int elapsed(Clock::time_point start) {
        return int(std::chrono::duration_cast<Millis>(Clock::now()-start).count());
    }
    void receive() {
        udp.async_receive(asio::buffer(buffer),[this](asio::error_code ec,size_t bytes){
            if (ec) return;
            if (bytes==probeSize && std::string_view(buffer.data(),4)=="\x19MR1" &&
                static_cast<unsigned char>(buffer[16])<=100) {
                for (int i=0;i<issued;++i) {
                    auto& request=requests[i];
                    if (request.empty() || request.compare(4,12,buffer.data()+4,12)!=0) continue;
                    quality.rtt[quality.count++]=elapsed(sent[i]);
                    quality.occupancy=std::max(quality.occupancy,int(buffer[16]));
                    request.clear(); // Reordered replies count once, duplicates never count.
                    break;
                }
            }
            if (quality.count<3) receive();
        });
    }
    void send() {
        auto& request=requests[issued];
        request.assign(probeSize,0);
        request.replace(0,4,"\x19MP1");
        if (RAND_bytes(reinterpret_cast<unsigned char*>(request.data()+4),12)!=1) return;
        sent[issued++]=Clock::now();
        asio::error_code ec;
        udp.send(asio::buffer(request),0,ec);
        if (issued<3) {
            timer.expires_after(Millis(20));
            timer.async_wait([this](asio::error_code ec){ if (!ec) send(); });
        }
    }
public:
    MaiSessionRoute route;
    Quality quality;
    PathSample(asio::io_context& io,const MaiSessionRoute& candidate)
        :udp(io),tcp(io),timer(io),route(candidate) {}

    void startUdp() {
        if (!route.quic) return;
        asio::error_code ec;
        // Connected UDP restricts replies to this exact IP and port.
        udp.connect({asio::ip::make_address_v4(route.ip),route.quic},ec);
        if (ec) return;
        udp.non_blocking(true,ec);
        if (ec) return;
        receive();
        send();
    }
    void startTcp() {
        // Older gateways and UDP-blocked networks can still measure SYN RTT.
        auto port=route.tls?route.tls:route.wss;
        if (!port) return;
        tcp.async_connect({asio::ip::make_address_v4(route.ip),port},
            [this,start=Clock::now()](asio::error_code ec){
                if (!ec) quality.tcp=elapsed(start);
                tcp.close(ec);
            });
    }
};

// One deadline for the whole list, even when a node silently drops traffic.
// stop() can interrupt this context just like an active Session connection.
inline void rankRoutes(asio::io_context& io,std::vector<MaiSessionRoute>& routes,bool useUdp,
                       const RecentPaths& recent={}) {
    if (routes.size()<2) return;
    std::vector<std::unique_ptr<PathSample>> samples;
    for (const auto& route:routes) {
        samples.push_back(std::make_unique<PathSample>(io,route));
        if (useUdp) samples.back()->startUdp();
    }
    asio::steady_timer fallback(io);
    const bool udp=useUdp && std::any_of(routes.begin(),routes.end(),[](const auto& r){ return r.quic; });
    fallback.expires_after(Millis(udp?65:0));
    fallback.async_wait([&](asio::error_code ec){
        if (ec) return;
        const bool anyUdp=std::any_of(samples.begin(),samples.end(),[](const auto& s){ return s->quality.count; });
        for (auto& sample:samples)
            if (!anyUdp || !sample->route.quic) sample->startTcp();
    });
    io.run_for(Millis(220));
    const auto now=Clock::now();
    std::stable_sort(samples.begin(),samples.end(),[&](const auto& a,const auto& b){
        return a->quality.score()+recent.penalty(a->route.ip,now) <
               b->quality.score()+recent.penalty(b->route.ip,now);
    });
    for (size_t i=0;i<routes.size();++i) routes[i]=samples[i]->route;
}
} // namespace maisession
