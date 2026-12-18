// MaiIM over QUIC. Stream 0 is bidirectional, stream 3 carries only bulk
// replies. Length is big endian and excludes the five byte record header.
#pragma once
#include <openssl/ssl.h>
#include <openssl/quic.h>
#include <openssl/err.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <deque>
#include <memory>
#include <string>

namespace maiquic {
using Clock = std::chrono::steady_clock;
using Connection = std::unique_ptr<SSL, decltype(&SSL_free)>;
using Context = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
inline constexpr unsigned char protocol[] = {7,'m','a','i','i','m','/','1'};
enum Kind : unsigned char { Auth=1, Welcome, Text, Binary, Ping, Pong };
constexpr size_t maxReply = 1024 * 1024, maxRequest = 96 * 1024;

inline bool pending(SSL* ssl, int rc) {
    int code = SSL_get_error(ssl, rc);
    return code == SSL_ERROR_WANT_READ || code == SSL_ERROR_WANT_WRITE;
}

inline bool attach(SSL* ssl, int fd) {
    auto* bio = BIO_new_dgram(fd, BIO_NOCLOSE);
    if (!bio) return false;
    SSL_set_bio(ssl, bio, bio);
    return SSL_set_blocking_mode(ssl, 0) == 1;
}

inline bool configure(SSL* ssl) {
    return SSL_set_default_stream_mode(ssl, SSL_DEFAULT_STREAM_MODE_NONE) &&
        SSL_set_incoming_stream_policy(ssl, SSL_INCOMING_STREAM_POLICY_ACCEPT, 0);
}

inline int timeout(SSL* ssl, int ceiling) {
    timeval tv{};
    int infinite = 0;
    if (!SSL_get_event_timeout(ssl, &tv, &infinite) || infinite || tv.tv_sec > 1) return ceiling;
    return std::min(ceiling, int(tv.tv_sec * 1000 + (tv.tv_usec + 999) / 1000));
}

inline std::string record(Kind kind, const std::string& payload) {
    std::string out(1, char(kind));
    for (int shift=24; shift>=0; shift-=8) out.push_back(char((payload.size() >> shift) & 255));
    return out + payload;
}

struct Parser {
    std::string input;
    template<class Sink>
    bool feed(const char* bytes, size_t n, size_t limit, Sink sink) {
        input.append(bytes, n);
        size_t offset = 0;
        while (input.size() - offset >= 5) {
            auto kind = Kind(uint8_t(input[offset]));
            uint32_t size = 0;
            for (int i=1; i<=4; ++i) size = (size<<8) | uint8_t(input[offset+i]);
            if (kind < Auth || kind > Pong || size > limit) return false;
            if (input.size()-offset-5 < size) break;
            if (!sink(kind, input.substr(offset+5, size))) return false;
            offset += size+5;
        }
        input.erase(0, offset);
        return true;
    }
};

// Keep SSL_write's original buffer and byte count until a nonblocking retry
// succeeds. Bound queue depth separately so tiny frames cannot exhaust memory.
struct Queue {
    std::deque<std::string> frames;
    size_t total = 0, offset = 0;
    bool push(std::string frame) {
        if (total + frame.size() > 2*maxReply || frames.size() >= 512) return false;
        total += frame.size();
        frames.push_back(std::move(frame));
        return true;
    }
    void consume(size_t n) {
        offset += n;
        if (offset == frames.front().size()) {
            total -= offset;
            frames.pop_front();
            offset = 0;
        }
    }
    bool flush(SSL* stream) {
        while (!frames.empty()) {
            const auto& item = frames.front();
            ERR_clear_error();
            int n = SSL_write(stream, item.data()+offset, int(item.size()-offset));
            if (n <= 0) return pending(stream,n);
            consume(size_t(n));
        }
        return true;
    }
};

template<class Sink>
bool readStream(SSL* stream, Parser& parser, size_t limit, Sink sink) {
    char data[16384];
    for (;;) {
        ERR_clear_error();
        int n = SSL_read(stream, data, sizeof(data));
        if (n <= 0) return pending(stream,n);
        if (!parser.feed(data, size_t(n), limit, sink)) return false;
    }
}
} // namespace maiquic
