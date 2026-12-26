// One MaiIM connection on the Session worker. QUIC provides reliable UDP,
// TLS 1.3 and separate stream recovery for history and interactive traffic.
#pragma once
#include "MaiQuicFec.h"
#include <openssl/pem.h>
#include <asio.hpp>
#include <functional>

namespace maiquic {
class ClientChannel {
    using Udp = asio::ip::udp;
    asio::io_context& io;
    Udp::resolver resolver;
    Udp::socket udp;
    asio::steady_timer timer;
    FecPort port;
    Context ctx{nullptr,SSL_CTX_free};
    Connection tls{nullptr,SSL_free}, main{nullptr,SSL_free}, history{nullptr,SSL_free};
    Parser liveParser, historyParser;
    Queue writes;
    std::string host, token;
    Clock::time_point deadline, nextPing;
    bool open = false, ping = false, pathResponded = false;
    std::function<void()> connected;
    std::function<bool(const std::string&,bool)> deliver;

    bool start(const Udp::endpoint& target) {
        udp.open(target.protocol());
#ifdef SO_NOSIGPIPE
        // Some Apple network filters return EPIPE on an unreachable path.
        // Keep that failure local to this candidate and try the next IP.
        int suppress = 1;
        if (::setsockopt(udp.native_handle(), SOL_SOCKET, SO_NOSIGPIPE, &suppress, sizeof(suppress)) != 0)
            return false;
#endif
        udp.bind(Udp::endpoint(target.protocol(),0));
        udp.non_blocking(true);
        tls.reset(SSL_new(ctx.get()));
        if (!tls || !port.bind(tls.get(),int(udp.native_handle()),false) || !configure(tls.get())) return false;
        std::unique_ptr<BIO_ADDR,decltype(&BIO_ADDR_free)> peer(BIO_ADDR_new(),BIO_ADDR_free);
        if (!peer) return false;
        if (target.address().is_v4()) {
            auto bytes=target.address().to_v4().to_bytes();
            if (!BIO_ADDR_rawmake(peer.get(),AF_INET,bytes.data(),bytes.size(),htons(target.port()))) return false;
        } else {
            auto bytes=target.address().to_v6().to_bytes();
            if (!BIO_ADDR_rawmake(peer.get(),AF_INET6,bytes.data(),bytes.size(),htons(target.port()))) return false;
        }
        return SSL_set1_initial_peer_addr(tls.get(),peer.get()) && SSL_set1_host(tls.get(),host.c_str()) &&
            SSL_set_tlsext_host_name(tls.get(),host.c_str()) &&
            SSL_set_alpn_protos(tls.get(),protocol,sizeof(protocol))==0;
    }
    bool receive(Kind kind,const std::string& bytes) {
        if (!open) {
            if (kind!=Welcome || !bytes.empty()) return false;
            open=true;
            connected();
        } else if (kind==Ping && bytes.empty()) {
            if (!writes.push(record(Pong,{}))) return false;
        } else if (kind!=Pong || !bytes.empty()) {
            if ((kind!=Text && kind!=Binary) || !deliver(bytes,kind==Binary)) return false;
        }
        ping=false;
        nextPing=Clock::now()+std::chrono::seconds(15);
        deadline=nextPing+std::chrono::seconds(3);
        return true;
    }
    bool process() {
        if (!SSL_handle_events(tls.get())) return false;
        if (!main) {
            ERR_clear_error();
            int rc=SSL_connect(tls.get());
            if (rc!=1) return pending(tls.get(),rc);
            const unsigned char* alpn=nullptr;
            unsigned int length=0;
            SSL_get0_alpn_selected(tls.get(),&alpn,&length);
            if (length!=protocol[0] || std::memcmp(alpn,protocol+1,length) ||
                SSL_get_verify_result(tls.get())!=X509_V_OK) return false;
            main.reset(SSL_new_stream(tls.get(),SSL_STREAM_FLAG_NO_BLOCK));
            // No early data. Only send the login after certificate and ALPN verification.
            if (!main || !writes.push(record(Auth,token))) return false;
            token.clear();
            deadline=Clock::now()+std::chrono::seconds(5);
        }
        if (!readStream(main.get(),liveParser,maxReply,[this](Kind k,const std::string& p){
            return receive(k,p);
        })) return false;
        if (!history) {
            history.reset(SSL_accept_stream(tls.get(),SSL_ACCEPT_STREAM_NO_BLOCK));
            if (history && SSL_get_stream_id(history.get())!=3) return false;
        }
        if (SSL_get_accept_stream_queue_len(tls.get())) return false;
        if (history && !readStream(history.get(),historyParser,32768+12,[this](Kind k,const std::string& p){
            return open && k==Binary && p.size()>=8 && (p[1]==3 || p[1]==4) && deliver(p,true);
        })) return false;
        if (open && !ping && Clock::now()>=nextPing) {
            if (!writes.push(record(Ping,{}))) return false;
            ping=true;
        }
        return writes.flush(main.get());
    }
    void pump() {
        if (Clock::now()>=deadline) return io.stop();
        port.pump(true);
        bool ok=process();
        port.pump(false);
        if (!ok) return io.stop();
        auto until=open && !ping ? nextPing : deadline;
        int remaining=int(std::chrono::duration_cast<std::chrono::milliseconds>(until-Clock::now()).count());
        timer.expires_after(std::chrono::milliseconds(std::max(1,timeout(tls.get(),remaining))));
        timer.async_wait([this](asio::error_code error){ if (!error) pump(); });
    }
    void wait() {
        udp.async_wait(Udp::socket::wait_read,[this](asio::error_code error){
            if (error) return io.stop();
            // A silent UDP port should not add a full retransmission delay
            // to WSS startup. Allow an active handshake time for recovery.
            if (!pathResponded) {
                pathResponded=true;
                deadline=Clock::now()+std::chrono::seconds(2);
            }
            pump();
            if (!io.stopped()) wait();
        });
    }
public:
    ClientChannel(asio::io_context& worker,std::function<void()> ready,
                  std::function<bool(const std::string&,bool)> message)
        :io(worker),resolver(io),udp(io),timer(io),connected(std::move(ready)),deliver(std::move(message)) {}
    ~ClientChannel() {
        if (tls && open) SSL_shutdown_ex(tls.get(),SSL_SHUTDOWN_FLAG_RAPID,nullptr,0);
    }
    void send(const std::string& bytes,bool binary) {
        if (!open || bytes.size()>maxRequest || !writes.push(record(binary?Binary:Text,bytes))) return io.stop();
        // Recheck a quiet path promptly after activity, without resetting
        // the deadline indefinitely when the application keeps writing.
        if (!ping) {
            nextPing=std::min(nextPing,Clock::now()+std::chrono::seconds(1));
            deadline=nextPing+std::chrono::seconds(3);
        }
        // A received history fragment may synchronously generate a credit.
        // Defer pumping until the current parser invocation has returned.
        io.post([this]{ pump(); });
    }
    void run(const std::string& domain,const std::string& ip,const std::string& port,const std::string& ca,const std::string& bearer) {
        host=domain;
        token=bearer;
        ctx.reset(SSL_CTX_new(OSSL_QUIC_client_method()));
        if (!ctx) return;
        SSL_CTX_set_verify(ctx.get(),SSL_VERIFY_PEER,nullptr);
        std::unique_ptr<BIO,decltype(&BIO_free)> pem(BIO_new_mem_buf(ca.data(),int(ca.size())),BIO_free);
        if (!pem) return;
        bool trusted=false;
        while (X509* cert=PEM_read_bio_X509(pem.get(),nullptr,nullptr,nullptr)) {
            if (X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx.get()),cert)) trusted=true;
            X509_free(cert);
        }
        ERR_clear_error();
        if (!trusted) return;
        deadline=Clock::now()+std::chrono::milliseconds(400);
        timer.expires_at(deadline);
        timer.async_wait([this](asio::error_code error){ if (!error) io.stop(); });
        if (!ip.empty()) {
            const Udp::endpoint target(asio::ip::make_address_v4(ip),static_cast<unsigned short>(std::stoul(port)));
            if (!start(target)) return;
            pump();
            if (!io.stopped()) wait();
        } else resolver.async_resolve(host,port,[this](asio::error_code error,Udp::resolver::results_type rows){
            if (error || rows.empty()) return io.stop();
            auto target=rows.begin()->endpoint();
            for (const auto& row:rows) if (row.endpoint().address().is_v4()) { target=row.endpoint(); break; }
            if (!start(target)) return io.stop();
            pump();
            if (!io.stopped()) wait();
        });
        io.run();
    }
};
} // namespace maiquic
