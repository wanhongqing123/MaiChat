// Exercise the production scorer and real, loopback-only sockets. Both
// simulated installations receive the very same ordered candidate list.
#include "../MaiSessionProbe.h"
#include <cassert>
#include <iostream>

using namespace maisession;
using Udp=asio::ip::udp;
using Tcp=asio::ip::tcp;

struct Edge {
    asio::io_context& io;
    Udp::socket listener;
    Udp::endpoint source;
    std::array<char,256> buffer{};
    unsigned delay=0, occupancy=0, received=0, limit=3;

    Edge(asio::io_context& io):io(io),listener(io,{asio::ip::address_v4::loopback(),0}) {
        listen();
    }
    void listen() {
        listener.async_receive_from(asio::buffer(buffer),source,[this](asio::error_code ec,size_t size){
            if (ec) return;
            std::string data(buffer.data(),size);
            assert(probeRequest(data));
            ++received;
            if (received<=limit) {
                answerProbe(data,occupancy);
                auto timer=std::make_shared<asio::steady_timer>(io,Millis(delay));
                timer->async_wait([this,timer,data,to=source](asio::error_code error){
                    if (error) return;
                    listener.send_to(asio::buffer(data),to);
                    listener.send_to(asio::buffer(data),to); // duplicate
                });
            }
            // Neither an unknown nonce nor an impossible load is a sample.
            answerProbe(data,255);
            data.back()=char(101);
            listener.send_to(asio::buffer(data),source);
            data.back()=0;
            data[5]^=1;
            listener.send_to(asio::buffer(data),source);
            if (received<3) listen();
        });
    }
    MaiSessionRoute route() { return {"127.0.0.1",listener.local_endpoint().port(),0,443}; }
};

void choose(unsigned aDelay,unsigned bDelay,unsigned aLoad,unsigned aLimit,bool preferA) {
    asio::io_context io;
    Edge a(io),b(io);
    a.delay=aDelay;
    a.limit=aLimit;
    a.occupancy=aLoad;
    b.delay=bDelay;
    std::vector<MaiSessionRoute> routes{a.route(),b.route()};
    rankRoutes(io,routes,true);
    assert(a.received==3 && b.received==3);
    assert(routes.front().quic==(preferA?a:b).route().quic && routes.size()==2);
}

int main() {
    choose(2,42,0,3,true);
    choose(42,2,0,3,false);
    choose(2,42,100,3,false);
    choose(2,42,0,1,false);
    choose(2,42,0,0,false);
    {
        // Silent paths share one deadline, and cancellation is independent
        // of any remote response. No sample may discard the original list.
        asio::io_context io;
        Edge a(io),b(io);
        a.limit=b.limit=0;
        std::vector<MaiSessionRoute> routes{a.route(),b.route()};
        const auto original=routes;
        asio::steady_timer cancel(io,Millis(10));
        cancel.async_wait([&](auto){ io.stop(); });
        rankRoutes(io,routes,true);
        assert(io.stopped() && routes==original && a.received<3 && b.received<3);
    }
    RecentPaths recent;
    recent.record("a",true);
    assert(recent.penalty("a",Clock::now())<recent.penalty("b",Clock::now()));
    recent.record("a",false);
    assert(recent.penalty("a",Clock::now())>0);
    assert(recent.penalty("a",Clock::now()+std::chrono::minutes(1))<=0);
    Quality jitter{{1,2,141},3},stable{{30,30,30},3};
    assert(stable.score()<jitter.score());
    asio::io_context io;
    Tcp::acceptor open(io,{asio::ip::address_v4::loopback(),0});
    Tcp::acceptor closed(io,{asio::ip::address_v4::loopback(),0});
    std::vector<MaiSessionRoute> routes{{"127.0.0.1",0,closed.local_endpoint().port(),0},
                                         {"127.0.0.1",0,open.local_endpoint().port(),0}};
    closed.close();
    rankRoutes(io,routes,false);
    assert(routes[0].tls==open.local_endpoint().port());
    Tcp::socket peer(io);
    open.accept(peer);
    asio::error_code ec;
    char data;
    assert(peer.read_some(asio::buffer(&data,1),ec)==0 && ec==asio::error::eof);
    std::cout<<"Opposite network preferences, occupancy, loss, invalid replies and empty TCP probe: PASS\n";
}
