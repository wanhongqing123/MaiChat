// Local OpenSSL QUIC experiment. This executable only exchanges test frames
// on loopback. Node drives the actual Session service through standard I/O.
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/quic.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>

using Clock = std::chrono::steady_clock;
static void check(bool valid,const char* name) {
    if (valid) return;
    std::cerr << name << " failed\n";
    ERR_print_errors_fp(stderr);
    std::exit(1);
}
struct Endpoint {
    int fd = socket(AF_INET,SOCK_DGRAM,0);
    sockaddr_in addr{};
    Endpoint() {
        addr.sin_family=AF_INET;
        addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        socklen_t len=sizeof(addr);
        check(fd>=0 && !bind(fd,reinterpret_cast<sockaddr*>(&addr),len) &&
              !getsockname(fd,reinterpret_cast<sockaddr*>(&addr),&len) && !fcntl(fd,F_SETFL,O_NONBLOCK),"bind");
    }
    ~Endpoint() { close(fd); }
    void attach(SSL* ssl) {
        auto* bio=BIO_new_dgram(fd,BIO_NOCLOSE);
        check(bio,"datagram");
        SSL_set_bio(ssl,bio,bio);
        check(SSL_set_blocking_mode(ssl,0),"nonblocking");
    }
};
static const unsigned char protocol[] = {5,'m','a','i','i','m'};
static int selectProtocol(SSL*,const unsigned char** out,unsigned char* length,
                          const unsigned char* in,unsigned int n,void*) {
    if (n!=sizeof(protocol) || CRYPTO_memcmp(in,protocol,n)!=0) return SSL_TLSEXT_ERR_ALERT_FATAL;
    *out=protocol+1;
    *length=5;
    return SSL_TLSEXT_ERR_OK;
}
static bool ready(SSL* ssl,int n) {
    if (n>0) return true;
    const int error=SSL_get_error(ssl,n);
    check(error==SSL_ERROR_WANT_READ || error==SSL_ERROR_WANT_WRITE,"QUIC operation");
    return false;
}

int main(int argc,char** argv) {
    if (argc!=4) return 2;
    const int loss=std::atoi(argv[3]);
    check(loss>=0 && loss<=60,"loss");
    auto* server=SSL_CTX_new(OSSL_QUIC_server_method());
    auto* client=SSL_CTX_new(OSSL_QUIC_client_method());
    check(server && client && SSL_CTX_use_certificate_chain_file(server,argv[1]) &&
          SSL_CTX_use_PrivateKey_file(server,argv[2],SSL_FILETYPE_PEM) &&
          SSL_CTX_load_verify_locations(client,argv[1],nullptr),"test TLS");
    SSL_CTX_set_verify(client,SSL_VERIFY_PEER,nullptr);
    SSL_CTX_set_alpn_select_cb(server,selectProtocol,nullptr);
    Endpoint host,proxy,viewer;
    auto* listener=SSL_new_listener(server,0);
    auto* phone=SSL_new(client);
    check(listener && phone,"endpoints");
    host.attach(listener);
    viewer.attach(phone);
    check(SSL_listen(listener),"listen");
    auto* address=BIO_ADDR_new();
    check(BIO_ADDR_rawmake(address,AF_INET,&proxy.addr.sin_addr,4,proxy.addr.sin_port) &&
          SSL_set1_initial_peer_addr(phone,address) && SSL_set1_host(phone,"localhost") &&
          SSL_set_tlsext_host_name(phone,"localhost") &&
          !SSL_set_alpn_protos(phone,protocol,sizeof(protocol)),"peer");
    BIO_ADDR_free(address);
    SSL* owner=nullptr;
    bool connected=false;
    std::mt19937 random(683);
    size_t sent=0,dropped=0;
    auto deadline=Clock::now()+std::chrono::seconds(10);
    auto pump=[&] {
        check(Clock::now()<deadline,"deadline");
        check(SSL_handle_events(listener) && SSL_handle_events(phone),"events");
        bool moved=false;
        for (;;) {
            sockaddr_in source{};
            socklen_t n=sizeof(source);
            char packet[65536];
            const auto size=recvfrom(proxy.fd,packet,sizeof(packet),0,reinterpret_cast<sockaddr*>(&source),&n);
            if (size<=0) break;
            if (source.sin_addr.s_addr!=htonl(INADDR_LOOPBACK) ||
                (source.sin_port!=viewer.addr.sin_port && source.sin_port!=host.addr.sin_port)) continue;
            moved=true;
            if (connected) {
                ++sent;
                if (int(random()%100)<loss) { ++dropped; continue; }
            }
            auto& target=source.sin_port==viewer.addr.sin_port?host.addr:viewer.addr;
            check(sendto(proxy.fd,packet,size,0,reinterpret_cast<sockaddr*>(&target),sizeof(target))==size,"forward");
        }
        if (!moved) usleep(100);
    };
    bool a=false,b=false;
    while (!a || !b) {
        if (!a) a=ready(phone,SSL_connect(phone));
        if (!owner) owner=SSL_accept_connection(listener,SSL_ACCEPT_CONNECTION_NO_BLOCK);
        if (owner && !b) b=ready(owner,SSL_accept(owner));
        pump();
    }
    check(SSL_get_verify_result(phone)==X509_V_OK,"identity");
    connected=true;
    auto transfer=[&](SSL* from,SSL* to,const std::string& line) {
        std::string frame=line+"\n",result;
        size_t written=0;
        while (result.size()<frame.size()) {
            if (written<frame.size()) {
                const int n=SSL_write(from,frame.data()+written,int(frame.size()-written));
                if (ready(from,n)) written+=n;
            }
            pump();
            char data[4096];
            const int n=SSL_read(to,data,sizeof(data));
            if (ready(to,n)) result.append(data,n);
        }
        check(result==frame,"stream integrity");
        std::cout<<result<<std::flush;
    };
    std::string line;
    while (std::getline(std::cin,line)) {
        deadline=Clock::now()+std::chrono::seconds(15);
        transfer(phone,owner,line);
        check(bool(std::getline(std::cin,line)),"reply");
        transfer(owner,phone,line);
    }
    std::cerr<<"datagrams="<<sent<<" dropped="<<dropped<<"\n";
    SSL_free(owner); SSL_free(phone); SSL_free(listener);
    SSL_CTX_free(client); SSL_CTX_free(server);
}
