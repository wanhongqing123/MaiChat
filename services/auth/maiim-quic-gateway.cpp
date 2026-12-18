// POSIX UDP ingress for the Session service. OpenSSL owns TLS, packet recovery,
// flow and congestion control. Each authenticated TLS connection gets a private
// local stream to Node. Only Node can authorize a login or handle a Session.
#include "../../MaiChat/SessionSync/MaiQuicFec.h"
#include <arpa/inet.h>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace maiquic;
int negotiate(SSL*, const unsigned char** out, unsigned char* len, const unsigned char* in,
              unsigned int n, void*) {
    if (n != sizeof(protocol) || std::memcmp(in,protocol,n)) return SSL_TLSEXT_ERR_ALERT_FATAL;
    *out = protocol+1;
    *len = protocol[0];
    return SSL_TLSEXT_ERR_OK;
}

struct Peer {
    Connection tls, main{nullptr,SSL_free}, history{nullptr,SSL_free};
    int local = -1;
    Queue upstream, live, bulk;
    Parser replies, requests;
    Clock::time_point expires = Clock::now()+std::chrono::seconds(8);
    bool identified = false, admitted = false, ready = false;
    explicit Peer(SSL* connection) : tls(connection,SSL_free) {}
    ~Peer() {
        if (local >= 0) close(local);
        SSL_shutdown_ex(tls.get(), SSL_SHUTDOWN_FLAG_RAPID, nullptr, 0);
    }
    bool dispatch(Kind kind, const std::string& payload) {
        if (!identified) {
            if (kind != Auth || payload.empty() || payload.size() > 8192) return false;
            identified = true;
        } else if (admitted && kind==Ping && payload.empty()) {
            // The TLS helper can outlive a stalled parent. A locally fabricated
            // Pong would hide that outage and pin clients to a dead endpoint.
            return upstream.push(record(Ping,{}));
        } else if (!admitted || (kind!=Text && kind!=Binary && kind!=Pong)) return false;
        return upstream.push(record(kind,payload));
    }
    bool reply(Kind kind, const std::string& payload) {
        if (!admitted) {
            if (kind!=Welcome || !payload.empty()) return false;
            admitted = true;
            expires=Clock::now()+std::chrono::seconds(65);
        }
        // Only credit-controlled history fragments may overtake live records.
        if (kind==Binary && payload.size()>=8 && (payload[1]==3 || payload[1]==4)) {
            if (!history) history.reset(SSL_new_stream(tls.get(), SSL_STREAM_FLAG_UNI | SSL_STREAM_FLAG_NO_BLOCK));
            return history && bulk.push(record(kind,payload));
        }
        return live.push(record(kind,payload));
    }
    bool pump(const sockaddr_un& address, short events) {
        if (Clock::now() >= expires || events & (POLLERR|POLLHUP|POLLNVAL)) return false;
        if (!ready) {
            ERR_clear_error();
            int rc = SSL_accept(tls.get());
            if (rc != 1) return pending(tls.get(),rc);
            ready = true;
        }
        if (!main) {
            main.reset(SSL_accept_stream(tls.get(),SSL_ACCEPT_STREAM_NO_BLOCK));
            if (!main) return true;
            if (SSL_get_stream_id(main.get())!=0) return false;
            local = socket(AF_UNIX, SOCK_STREAM, 0);
            if (local < 0 || fcntl(local,F_SETFL,O_NONBLOCK) < 0 ||
                connect(local,reinterpret_cast<const sockaddr*>(&address),sizeof(address)) < 0) return false;
        }
        if (SSL_get_accept_stream_queue_len(tls.get())) return false;
        if (events & POLLIN) {
            char data[16384];
            for (int i=0; i<32; ++i) {
                ssize_t n = read(local,data,sizeof(data));
                if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
                if (n<=0 || !replies.feed(data,size_t(n),maxReply,
                    [this](Kind k,const std::string& p){ return reply(k,p); })) return false;
            }
        }
        if (!readStream(main.get(),requests,maxRequest,[this](Kind k,const std::string& p){
            if (admitted) expires=Clock::now()+std::chrono::seconds(65);
            return dispatch(k,p);
        })) return false;
        while (!upstream.frames.empty()) {
            const auto& frame=upstream.frames.front();
            ssize_t n=write(local,frame.data()+upstream.offset,frame.size()-upstream.offset);
            if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) break;
            if (n<=0) return false;
            upstream.consume(size_t(n));
        }
        return live.flush(main.get()) && (!history || bulk.flush(history.get()));
    }
};
} // namespace

int main(int argc,char** argv) {
    using namespace maiquic;
    if (argc!=6) return 2;
    signal(SIGPIPE,SIG_IGN);
    sockaddr_un address{};
    address.sun_family=AF_UNIX;
    if (std::strlen(argv[5])>=sizeof(address.sun_path)) return 2;
    std::memcpy(address.sun_path,argv[5],std::strlen(argv[5])+1);
    sockaddr_in listenAddress{};
    listenAddress.sin_family=AF_INET;
    int port=std::atoi(argv[2]);
    if (port<1 || port>65535 || inet_pton(AF_INET,argv[1],&listenAddress.sin_addr)!=1) return 2;
    listenAddress.sin_port=htons(uint16_t(port));
    int fd=socket(AF_INET,SOCK_DGRAM,0);
    if (fd<0 || fcntl(fd,F_SETFL,O_NONBLOCK)<0 ||
        bind(fd,reinterpret_cast<sockaddr*>(&listenAddress),sizeof(listenAddress))) return 3;
    Context ctx(SSL_CTX_new(OSSL_QUIC_server_method()),SSL_CTX_free);
    if (!ctx || !SSL_CTX_use_certificate_chain_file(ctx.get(),argv[3]) ||
        !SSL_CTX_use_PrivateKey_file(ctx.get(),argv[4],SSL_FILETYPE_PEM) ||
        !SSL_CTX_check_private_key(ctx.get())) return 4;
    SSL_CTX_set_alpn_select_cb(ctx.get(),negotiate,nullptr);
    FecPort datagrams;
    Connection listener(SSL_new_listener(ctx.get(),0),SSL_free);
    if (!listener || !datagrams.bind(listener.get(),fd,true) || !SSL_listen(listener.get())) return 5;
    std::puts("READY");
    std::fflush(stdout);
    constexpr unsigned capacity=512;
    std::vector<std::unique_ptr<Peer>> peers;
    for (;;) {
        // The control pipe closes with the parent service. It carries no traffic.
        std::vector<pollfd> pollers{{fd,POLLIN,0},{STDIN_FILENO,POLLIN,0}};
        for (const auto& peer:peers)
            pollers.push_back({peer->local,short(POLLIN | (peer->upstream.frames.empty()?0:POLLOUT)),0});
        int rc=poll(pollers.data(),pollers.size(),timeout(listener.get(),1000));
        if (rc<0 && errno==EINTR) continue;
        if (rc<0 || pollers[1].revents) break;
        datagrams.pump(true,unsigned(peers.size()*100/capacity));
        if (!SSL_handle_events(listener.get())) return 6;
        for (size_t i=peers.size();i>0;--i) {
            if (!peers[i-1]->pump(address,pollers[i+1].revents)) peers.erase(peers.begin()+i-1);
        }
        for (int i=0;i<32;++i) {
            SSL* conn=SSL_accept_connection(listener.get(),SSL_ACCEPT_CONNECTION_NO_BLOCK);
            if (!conn) break;
            auto peer=std::make_unique<Peer>(conn);
            if (peers.size()<capacity && configure(conn) && peer->pump(address,0)) peers.push_back(std::move(peer));
        }
        datagrams.pump(false);
    }
    return 0;
}
