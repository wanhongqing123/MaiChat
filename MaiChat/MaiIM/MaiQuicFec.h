// Bounded forward error correction outside the QUIC packet. The original
// ciphertext always travels unchanged. Two independent repair symbols can
// recover a lost packet, which must still pass QUIC's authentication.
#pragma once
#include "MaiQuicStream.h"
#include "MaiSessionProbePacket.h"
#include <openssl/sha.h>
#include <array>
#include <map>

namespace maiquic {
class Repair {
    // y = left + x * right in GF(256), polynomial x^8+x^4+x^3+x^2+1.
    static unsigned char mul(unsigned char a,unsigned char b) {
        unsigned char result=0;
        while (b) {
            if (b&1) result^=a;
            b>>=1;
            a=static_cast<unsigned char>((a<<1)^((a&128)?0x11d:0));
        }
        return result;
    }
    static unsigned char inverse(unsigned char x) {
        unsigned char y=1;
        for (int i=0;i<7;++i) { x=mul(x,x); y=mul(y,x); }
        return y;
    }
    static std::string tag(const std::string& data) {
        unsigned char digest[SHA256_DIGEST_LENGTH];
        SHA256(reinterpret_cast<const unsigned char*>(data.data()),data.size(),digest);
        return std::string(reinterpret_cast<char*>(digest),12);
    }
    struct Entry {
        std::string first;
        unsigned char x=0;
        bool complete=false;
        Clock::time_point expires;
    };
    std::map<std::string,Entry> pending;
    std::deque<std::string> order;
    Entry& remember(const std::string& key) {
        const auto now=Clock::now();
        while (!order.empty() && (order.size()>=4096 || pending.at(order.front()).expires<=now)) {
            pending.erase(order.front());
            order.pop_front();
        }
        auto found=pending.try_emplace(key);
        if (found.second) {
            order.push_back(key);
            found.first->second.expires=now+std::chrono::seconds(3);
        }
        return found.first->second;
    }
public:
    static constexpr size_t header=19, maximum=1450;
    static bool coded(const std::string& data) { return data.compare(0,4,"\x19MF1")==0; }
    static bool eligible(const std::string& data) {
        // Do not multiply handshake traffic or pure small ACKs.
        return data.size()>=64 && data.size()<=maximum && (uint8_t(data[0])&0xc0)==0x40;
    }
    template<class Emit>
    static void encode(const std::string& data,unsigned count,Emit emit) {
        if (!eligible(data)) return;
        const size_t half=(data.size()+1)/2;
        std::string symbol="\x19MF1"+tag(data);
        symbol+=char(data.size()>>8);
        symbol+=char(data.size()&255);
        symbol.resize(header+half);
        for (unsigned x=1;x<=count && x<=8;++x) {
            symbol[18]=char(x);
            for (size_t i=0;i<half;++i)
                symbol[header+i]=char(uint8_t(data[i])^mul(x,i+half<data.size()?uint8_t(data[i+half]):0));
            emit(symbol);
        }
    }
    // A checksum is only for grouping and accidental corruption. No packet
    // from this layer can reach a Session handler without QUIC verification.
    bool receive(const std::string& peer,std::string& data,bool& supported) {
        supported=false;
        if (!coded(data)) {
            if (!eligible(data)) return true;
            auto& e=remember(peer+tag(data));
            if (e.complete) return false;
            e.complete=true;
            return true;
        }
        if (data.size()<=header) return false;
        const size_t length=size_t(uint8_t(data[16]))*256+uint8_t(data[17]);
        const size_t half=(length+1)/2;
        const uint8_t x=data[18];
        if (!x || x>8 || length<64 || length>maximum || data.size()!=header+half) return false;
        const auto id=data.substr(4,12);
        auto& e=remember(peer+id);
        // The original often arrives before the parity. A matching tag
        // signals a capable peer without waiting for a real packet loss.
        if (e.complete) { supported=true; return false; }
        if (e.x==x) return false;
        if (!e.x) {
            e.first=data.substr(header);
            e.x=x;
            return false;
        }
        if (e.first.size()!=half) return false;
        std::string result(length,0);
        const uint8_t divisor=inverse(x^e.x);
        for (size_t i=0;i<half;++i) {
            const auto right=mul(uint8_t(e.first[i])^uint8_t(data[header+i]),divisor);
            result[i]=char(uint8_t(e.first[i])^mul(e.x,right));
            if (i+half<length) result[i+half]=char(right);
        }
        if (!eligible(result) || tag(result)!=id) return false;
        e.complete=true;
        supported=true;
        data.swap(result);
        return true;
    }
};

// OpenSSL datagram BIOs retain source/destination addresses. A rejected or
// over-budget repair never delays an original packet. QUIC alone handles
// congestion, stream ordering, packet authentication and retransmission.
class FecPort {
    using Bio=std::unique_ptr<BIO,decltype(&BIO_free)>;
    Bio wire{nullptr,BIO_free},pipe{nullptr,BIO_free};
    Repair repair;
    struct Path {
        Clock::time_point enabled{},weak{},window{};
        size_t spent=0;
    };
    std::map<std::string,Path> paths;
    bool server=false;
    Clock::time_point interval{};
    size_t extra=0, probes=0;
    static std::string address(const BIO_ADDR* addr) {
        char bytes[16];
        size_t size=sizeof(bytes);
        if (!BIO_ADDR_rawaddress(addr,bytes,&size)) return {};
        const auto port=BIO_ADDR_rawport(addr);
        return std::string(bytes,size)+std::string(reinterpret_cast<const char*>(&port),sizeof(port));
    }
    static bool write(BIO* target,BIO_ADDR* peer,BIO_ADDR* local,const std::string& packet) {
        BIO_MSG msg{const_cast<char*>(packet.data()),packet.size(),peer,local,0};
        size_t done=0;
        return BIO_sendmmsg(target,&msg,sizeof(msg),1,0,&done)>0 && done==1;
    }
public:
    bool bind(SSL* ssl,int fd,bool listener) {
        server=listener;
        wire.reset(BIO_new_dgram(fd,BIO_NOCLOSE));
        BIO *a=nullptr,*b=nullptr;
        if (!wire || !BIO_new_bio_dgram_pair(&a,512*1024,&b,512*1024)) return false;
        pipe.reset(b);
        SSL_set_bio(ssl,a,a);
        return BIO_dgram_set_caps(a,BIO_DGRAM_CAP_HANDLES_SRC_ADDR|BIO_DGRAM_CAP_PROVIDES_DST_ADDR)
            && BIO_dgram_set_caps(b,BIO_DGRAM_CAP_HANDLES_DST_ADDR|BIO_DGRAM_CAP_PROVIDES_SRC_ADDR)
            && BIO_dgram_set_local_addr_enable(b,1) && SSL_set_blocking_mode(ssl,0);
    }
    void pump(bool incoming,unsigned occupancy=0) {
        std::unique_ptr<BIO_ADDR,decltype(&BIO_ADDR_free)> addr(BIO_ADDR_new(),BIO_ADDR_free);
        if (!addr) return;
        std::array<char,65536> data;
        const auto now=Clock::now();
        if (now>=interval) {
            interval=now+std::chrono::seconds(1);
            extra=probes=0;
            for (auto it=paths.begin();it!=paths.end();) {
                if (it->second.enabled<=now) it=paths.erase(it);
                else ++it;
            }
        }
        for (int n=0;n<512;++n) {
            size_t done=0;
            BIO_MSG msg{data.data(),data.size(),incoming?addr.get():nullptr,incoming?nullptr:addr.get(),0};
            if (BIO_recvmmsg(incoming?wire.get():pipe.get(),&msg,sizeof(msg),1,0,&done)<=0 || !done) break;
            std::string packet(data.data(),msg.data_len);
            const auto key=address(addr.get());
            if (key.empty()) continue;
            if (incoming) {
                // Reply before allocating any peer or FEC state. Never
                // echo a reply, a malformed packet, or arbitrary payloads.
                if (server && maisession::probeRequest(packet)) {
                    if (probes<512) {
                        ++probes;
                        maisession::answerProbe(packet,occupancy);
                        write(wire.get(),addr.get(),nullptr,packet);
                    }
                    continue;
                }
                bool supported=false;
                bool received=repair.receive(key,packet,supported);
                if (supported && (paths.size()<2048 || paths.count(key))) {
                    auto& path=paths[key];
                    path.enabled=now+std::chrono::seconds(60);
                    if (received) path.weak=now+std::chrono::seconds(10);
                }
                if (received) write(pipe.get(),nullptr,addr.get(),packet);
                continue;
            }
            if (!write(wire.get(),addr.get(),nullptr,packet) || !Repair::eligible(packet)) continue;
            if (server && !paths.count(key)) continue;
            auto& path=paths[key];
            if (!server) path.enabled=now+std::chrono::seconds(60);
            if (now>=path.window) { path.window=interval; path.spent=0; }
            // A short burst of repair traffic on interactive packets. Never
            // add unbounded redundancy to sustained uploads or fan-out.
            size_t bytes=Repair::header+(packet.size()+1)/2;
            unsigned count=path.weak>now?8:3;
            if (path.spent+bytes*count>24576 || extra+bytes*count>512*1024) continue;
            Repair::encode(packet,count,[&](const auto& symbol){
                path.spent+=symbol.size();
                extra+=symbol.size();
                write(wire.get(),addr.get(),nullptr,symbol);
            });
        }
    }
};
} // namespace maiquic
