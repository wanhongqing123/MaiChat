// Dedicated TCP/TLS connection. The authenticated MaiIM records are identical
// to those on QUIC stream 0; there is no HTTP or WebSocket handshake.
#pragma once
#include "MaiQuicStream.h"
#include <asio.hpp>
#include <asio/ssl.hpp>
#include <functional>

namespace maiquic {
class TlsChannel {
    using Tcp=asio::ip::tcp;
    asio::io_context& io;
    Tcp::resolver resolver;
    asio::ssl::context context{asio::ssl::context::tls_client};
    asio::ssl::stream<Tcp::socket> socket;
    asio::steady_timer timer;
    std::array<char,16384> buffer{};
    Parser input;
    Queue writes;
    bool opened=false;
    std::function<void()> connected;
    std::function<bool(const std::string&,bool)> deliver;

    void expire(int ms) {
        timer.expires_after(std::chrono::milliseconds(ms));
        timer.async_wait([this](asio::error_code ec){ if (!ec) io.stop(); });
    }
    void write() {
        asio::async_write(socket,asio::buffer(writes.frames.front()),[this](asio::error_code ec,size_t count){
            if (ec) return io.stop();
            writes.consume(count);
            if (!writes.frames.empty()) write();
        });
    }
    void enqueue(Kind type,const std::string& data) {
        bool empty=writes.frames.empty();
        if (data.size()>maxRequest || !writes.push(record(type,data))) return io.stop();
        if (empty) write();
    }
    bool accept(Kind kind,const std::string& data) {
        if (!opened) {
            if (kind!=Welcome || !data.empty()) return false;
            opened=true;
            connected();
        } else if (kind==Ping && data.empty()) {
            enqueue(Pong,{});
        } else if ((kind!=Text && kind!=Binary) || !deliver(data,kind==Binary)) return false;
        expire(55000);
        return true;
    }
    void read() {
        socket.async_read_some(asio::buffer(buffer),[this](asio::error_code ec,size_t n){
            if (ec || !n || !input.feed(buffer.data(),n,maxReply,[this](Kind k,const std::string& data){
                return accept(k,data);
            })) return io.stop();
            read();
        });
    }
public:
    TlsChannel(asio::io_context& worker,std::function<void()> ready,
               std::function<bool(const std::string&,bool)> message)
        :io(worker),resolver(io),socket(io,context),timer(io),connected(std::move(ready)),deliver(std::move(message)) {}
    void send(const std::string& data,bool binary) { enqueue(binary?Binary:Text,data); }
    void run(const std::string& host,const std::string& ip,const std::string& port,const std::string& ca,const std::string& token) {
        context.add_certificate_authority(asio::buffer(ca));
        socket.set_verify_mode(asio::ssl::verify_peer);
        socket.set_verify_callback(asio::ssl::host_name_verification(host));
        SSL* ssl=socket.native_handle();
        if (!SSL_set_min_proto_version(ssl,TLS1_3_VERSION) ||
            !SSL_set_tlsext_host_name(ssl,host.c_str()) ||
            SSL_set_alpn_protos(ssl,protocol,sizeof(protocol))) return;
        expire(800);
        resolver.async_resolve(ip.empty()?host:ip,port,ip.empty()?Tcp::resolver::flags():
            Tcp::resolver::numeric_host | Tcp::resolver::numeric_service,[this,&token](asio::error_code ec,Tcp::resolver::results_type targets){
            if (ec) return io.stop();
            asio::async_connect(socket.next_layer(),targets,[this,&token](asio::error_code ec,Tcp::endpoint){
                if (ec) return io.stop();
                socket.next_layer().set_option(Tcp::no_delay(true));
                expire(3000);
                socket.async_handshake(asio::ssl::stream_base::client,[this,&token](asio::error_code ec){
                    if (ec) return io.stop();
                    const unsigned char* alpn=nullptr;
                    unsigned int size=0;
                    SSL_get0_alpn_selected(socket.native_handle(),&alpn,&size);
                    if (size!=protocol[0] || std::memcmp(alpn,protocol+1,size)!=0) return io.stop();
                    expire(5500);
                    enqueue(Auth,token);
                    read();
                });
            });
        });
        io.run();
    }
};
} // namespace maiquic
