#include "SessionClient.h"
#include "Diagnostics.h"
#include "SessionRequests.h"
#include "MaiSessionReplica.h"

#ifndef MAIIM_STANDALONE
#include <MaiThread.h>
#endif

#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include <curl/curl.h>
#include <websocketpp/client.hpp>
#include <websocketpp/config/asio_client.hpp>

#include "MaiSessionProbe.h"
#include "MaiSessionTls.h"
#if OPENSSL_VERSION_NUMBER >= 0x30300000L && !defined(OPENSSL_NO_QUIC)
#include "MaiSessionQuic.h"
#define MAI_SESSION_QUIC 1
#elif defined(MAIIM_STANDALONE)
#error "The distributed SDK requires QUIC-enabled OpenSSL"
#endif

namespace {

// 仅替换 TCP 目的地址；WebSocket URI、Host、TLS SNI 与证书校验仍使用原域名。
template <typename Config>
class RoutedTransport : public websocketpp::transport::asio::endpoint<Config> {
    using Base = websocketpp::transport::asio::endpoint<Config>;
public:
    void setDialAddress(std::string address) { address_ = std::move(address); }
protected:
    void async_connect(typename Base::transport_con_ptr connection, websocketpp::uri_ptr uri,
                       websocketpp::transport::connect_handler callback) {
        if (address_.empty()) {
            Base::async_connect(connection, uri, callback);
            return;
        }
        const std::string host = address_.find(':') == std::string::npos ? address_ : "[" + address_ + "]";
        auto dial = websocketpp::lib::make_shared<websocketpp::uri>(
            "wss://" + host + ":" + uri->get_port_str() + "/");
        Base::async_connect(connection, dial, callback);
        // 基类同步保存 URI 后才异步解析；恢复原域名供后续 TLS 初始化使用。
        connection->set_uri(uri);
    }
private:
    std::string address_;
};

struct RoutedConfig : websocketpp::config::asio_tls_client {
    using transport_type = RoutedTransport<transport_config>;
};
using TransportClient = websocketpp::client<RoutedConfig>;

#ifdef MAI_SESSION_QUIC
// Desktop can reconstruct the socket on disconnect. Back off each failed
// address separately. Never retain account credentials here.
struct UdpCooldown {
    std::mutex mutex;
    std::map<std::string,maiquic::Clock::time_point> failures;
    bool ready(const std::string& url) {
        std::lock_guard<std::mutex> lock(mutex);
        const auto item=failures.find(url);
        return item==failures.end() || maiquic::Clock::now()>=item->second;
    }
    void delay(const std::string& url) {
        std::lock_guard<std::mutex> lock(mutex);
        if (failures.size()>=32) failures.erase(failures.begin());
        failures[url]=maiquic::Clock::now()+std::chrono::minutes(2);
    }
};
UdpCooldown udpCooldown;
#endif

struct ProxyAuthentication {
    std::string url;
    std::string username;
    std::string password;
    bool authenticated = false;
};

// Keep userinfo out of websocketpp's CONNECT authority. The offline contract
// exercises this parser without opening a socket or reading system settings.
bool parseProxyAuthentication(const std::string& address, ProxyAuthentication& output) {
    output = {};
    if (address.empty()) return true;
    if (address.size() >= 2048 || address.find_first_of("\r\n") != std::string::npos ||
        address.find('\0') != std::string::npos)
        return false;
    using Url = std::unique_ptr<CURLU, decltype(&curl_url_cleanup)>;
    Url parsed(curl_url(), curl_url_cleanup);
    if (!parsed || curl_url_set(parsed.get(), CURLUPART_URL, address.c_str(), 0) != CURLUE_OK) return false;
    const auto part = [&](CURLUPart field, std::string& value, unsigned flags = 0) {
        char* bytes = nullptr;
        const auto code = curl_url_get(parsed.get(), field, &bytes, flags);
        if (code == CURLUE_OK) value.assign(bytes);
        curl_free(bytes);
        return code;
    };
    std::string scheme, host, port, path, query, fragment;
    if (part(CURLUPART_SCHEME, scheme) != CURLUE_OK || scheme != "http" || part(CURLUPART_HOST, host) != CURLUE_OK ||
        host.empty() || part(CURLUPART_PORT, port, CURLU_DEFAULT_PORT) != CURLUE_OK || port.empty() ||
        part(CURLUPART_PATH, path) != CURLUE_OK || path != "/" || part(CURLUPART_QUERY, query) != CURLUE_NO_QUERY ||
        part(CURLUPART_FRAGMENT, fragment) != CURLUE_NO_FRAGMENT)
        return false;
    unsigned number = 0;
    for (const auto digit : port) {
        if (digit < '0' || digit > '9') return false;
        number = number * 10 + unsigned(digit - '0');
        if (number > 65535) return false;
    }
    if (number == 0) return false;
    ProxyAuthentication result;
    const auto userCode = part(CURLUPART_USER, result.username, CURLU_URLDECODE);
    const auto passwordCode = part(CURLUPART_PASSWORD, result.password, CURLU_URLDECODE);
    if ((userCode != CURLUE_OK && userCode != CURLUE_NO_USER) ||
        (passwordCode != CURLUE_OK && passwordCode != CURLUE_NO_PASSWORD))
        return false;
    const auto safeCredential = [](const std::string& value) {
        for (const unsigned char byte : value)
            if (byte < 0x20 || byte == 0x7f) return false;
        return true;
    };
    if (result.username.find(':') != std::string::npos || !safeCredential(result.username) ||
        !safeCredential(result.password))
        return false;
    result.authenticated = userCode == CURLUE_OK || passwordCode == CURLUE_OK;
    if (curl_url_set(parsed.get(), CURLUPART_USER, nullptr, 0) != CURLUE_OK ||
        curl_url_set(parsed.get(), CURLUPART_PASSWORD, nullptr, 0) != CURLUE_OK ||
        part(CURLUPART_URL, result.url) != CURLUE_OK)
        return false;
    output = std::move(result);
    return true;
}

size_t discardProbe(char*, size_t size, size_t count, void*) {
    return size * count;
}

// 不带凭据的 HTTPS 探测既验证 DoH 返回的地址，也不重放任何账号写操作。
std::string probeAddress(const std::string& caPem, const char* doh) {
#ifdef MAICHAT_SESSION_SYNC_TEST
    // 本地 fixture 注入已验证目的地址；正式构建绝不读取测试变量。
    if (std::string(doh) == "https://1.1.1.1/dns-query") {
        if (const char* address = std::getenv("MAICHAT_TEST_WSS_SECOND_ADDRESS")) return address;
    }
    if (const char* address = std::getenv("MAICHAT_TEST_WSS_ADDRESS")) return address;
#endif
    // 此模块可在账号或模型网络组件启动之前独立运行；不依赖它们初始化 curl。
    static std::once_flag curlInitialization;
    static CURLcode curlInitializationResult = CURLE_FAILED_INIT;
    std::call_once(curlInitialization, [] { curlInitializationResult = curl_global_init(CURL_GLOBAL_DEFAULT); });
    if (curlInitializationResult != CURLE_OK) return {};
    CURL* curl = curl_easy_init();
    if (!curl) return {};
    curl_blob ca{const_cast<char*>(caPem.data()), caPem.size(), CURL_BLOB_COPY};
    CURLcode code = CURLE_OK;
    auto set = [&](CURLoption option, auto value) {
        if (code == CURLE_OK) code = curl_easy_setopt(curl, option, value);
    };
    set(CURLOPT_URL, "https://ichat.life/api/v1/auth/me");
    set(CURLOPT_PROXY, "");
    set(CURLOPT_NOPROXY, "*");
    set(CURLOPT_DOH_URL, doh);
    set(CURLOPT_DOH_SSL_VERIFYPEER, 1L);
    set(CURLOPT_DOH_SSL_VERIFYHOST, 2L);
    set(CURLOPT_CAINFO_BLOB, &ca);
    set(CURLOPT_SSL_VERIFYPEER, 1L);
    set(CURLOPT_SSL_VERIFYHOST, 2L);
    set(CURLOPT_FOLLOWLOCATION, 0L);
    set(CURLOPT_NOSIGNAL, 1L);
    set(CURLOPT_CONNECTTIMEOUT_MS, 3500L);
    set(CURLOPT_TIMEOUT_MS, 4000L);
    set(CURLOPT_WRITEFUNCTION, discardProbe);
    if (code == CURLE_OK) code = curl_easy_perform(curl);
    long status = 0;
    char* address = nullptr;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_getinfo(curl, CURLINFO_PRIMARY_IP, &address);
    std::string result = code == CURLE_OK && status == 401 && address ? address : "";
    asio::error_code error;
    if (!result.empty()) asio::ip::make_address(result, error);
    if (error) result.clear();
    curl_easy_cleanup(curl);
    return result;
}

bool isValidConfiguration(const MaiIM::SessionClient::Configuration& value) {
    const websocketpp::uri uri(value.url);
    ProxyAuthentication proxy;
    return value.url.rfind("wss://", 0) == 0 && uri.get_valid() && !uri.get_host().empty() && value.url.size() < 4096 &&
           value.url.find_first_of("\r\n") == std::string::npos && !value.bearer.empty() &&
           value.bearer.size() <= 8192 && value.bearer.find_first_of("\r\n") == std::string::npos &&
           !value.caPem.empty() && value.proxyUrl.size() < 2048 &&
           value.proxyUrl.find_first_of("\r\n") == std::string::npos &&
           parseProxyAuthentication(value.proxyUrl, proxy);
}

}  // namespace

struct MaiIM::SessionClient::Runtime {
    explicit Runtime(Handler callback) : handler(std::move(callback)) {}

    mutable std::mutex mutex;
    std::condition_variable wake;
    std::thread worker;
    Configuration configuration;
    std::vector<MaiSessionRoute> nodes;
    // A login refresh may replace the candidates during a dial round.
    std::size_t nodeRevision=0;
    Handler handler;
    std::shared_ptr<TransportClient> client;
    std::shared_ptr<asio::io_context> directWorker;
    std::shared_ptr<MaiSessionReplica> replica;
    websocketpp::connection_hdl connection;
    bool stopped = true;
    bool connected = false;

    void notify(Event event, const std::string& detail = {}) {
        try {
            if (handler) handler(event, detail);
        } catch (...) { /* A platform callback cannot terminate the socket thread. */
        }
    }

    // Retain the same replica state across a transport change. Never copy
    // unconfirmed wire writes to a new connection or race two active logins.
    template<class Channel>
    bool tryDirect(const char* route,const Configuration& settings,const std::string& ip,const std::string& port,std::pair<std::string,std::string>& selection,
                   const std::shared_ptr<MaiSessionActions>& actions,maisession::RecentPaths& recent) {
        auto io=std::make_shared<asio::io_context>();
        {
            std::lock_guard<std::mutex> guard(mutex);
            if (stopped) return false;
            directWorker=io;
        }
        const auto start=Diagnostics::Clock::now();
        Diagnostics::transport(route,"dial",start);
        bool opened=false;
        maisession::Clock::time_point openedAt;
        try {
            const websocketpp::uri uri(settings.url);
            // Bind the writer after construction, before run() can signal
            // readiness. MSVC rejects a nested capture of its own initializer.
            MaiSessionWire::Sink write;
            Channel channel(*io,[&]{
                {
                    std::lock_guard<std::mutex> guard(mutex);
                    if (stopped) return;
                    auto framing=std::make_shared<MaiSessionWire>(write);
                    replica=std::make_shared<MaiSessionReplica>(settings.url,settings.cachePath,
                        [framing](const std::string& bytes){ framing->write(bytes); },
                        [this](const std::string& bytes){ notify(Event::Message,bytes); },framing,actions);
                    replica->restoreSelection(selection);
                    connected=opened=true;
                    openedAt=maisession::Clock::now();
                }
                Diagnostics::transport(route,"connected",start);
                notify(Event::Connected);
            },[this](const std::string& bytes,bool binary) {
                if (!replica) return false;
                if (binary) return replica->receiveBinary(bytes);
                replica->incoming(bytes);
                return true;
            });
            write=[&channel](const std::string& bytes,bool binary){ channel.send(bytes,binary); };
            channel.run(uri.get_host(),ip,port,settings.caPem,settings.bearer);
        } catch (...) { /* Fall back without logging credentials or payloads. */ }
        {
            std::lock_guard<std::mutex> guard(mutex);
            connected=false;
            if (replica) selection=replica->selection();
            replica.reset();
            directWorker.reset();
            if (stopped) return false;
        }
        Diagnostics::transport(route,opened?"disconnected":"failed",start);
        recent.record(ip,opened);
        if (opened) notify(Event::Disconnected);
        return opened && maisession::Clock::now()-openedAt>std::chrono::seconds(5);
    }

    void loop() {
#ifndef MAIIM_STANDALONE
        // The standalone library does not depend on the host agent runtime.
        MaiThread::setCurrentName("mai-sync-ws");
#endif
        std::pair<std::string,std::string> selection;
        auto actions=std::make_shared<MaiSessionActions>();
        unsigned fallback = 0;
        // A failed direct WSS endpoint must not pin retries to the first node.
        std::size_t wssAttempt = 0;
        std::vector<MaiSessionRoute> orderedRound;
        std::size_t roundRevision=0;
        maisession::RecentPaths recent;
        std::string dialAddress;
        while (true) {
            Configuration settings;
            std::vector<MaiSessionRoute> routes;
            {
                std::lock_guard<std::mutex> guard(mutex);
                if (stopped) return;
                settings = configuration;
                if (roundRevision!=nodeRevision) {
                    roundRevision=nodeRevision;
                    wssAttempt=0;
                    dialAddress.clear();
                }
                routes = nodes;
            }
            const websocketpp::uri origin(settings.url);
            auto path=origin.get_resource();
            const bool session=path=="/api/v1/session-sync/ws" || path=="/v1/session-sync/ws";
            // Keep the public origin stable for certificate checks, HTTP Host
            // and local transcript partitions. Only the transport peer changes.
            // A configured CONNECT proxy owns every attempt, including retries.
            // Do not probe, substitute a destination IP, or resolve via direct DoH.
            const bool addressed=session && settings.proxyUrl.empty() && !routes.empty();
            if (!addressed) {
                auto port=settings.tcpPort;
                if (!port && origin.get_host()=="ichat.life" && origin.get_port()==443) port=8443;
                routes={{"",origin.get_port(),port,origin.get_port()}};
            }
            if (!addressed) wssAttempt = 0;
            // Preserve the measured order through WSS retries. Never open
            // direct probes behind a proxy or interrupt a healthy connection.
            if (addressed && wssAttempt) {
                routes=orderedRound;
            } else if (addressed) {
                if (settings.proxyUrl.empty() && routes.size()>1) {
                    auto probe=std::make_shared<asio::io_context>();
                    {
                        std::lock_guard<std::mutex> guard(mutex);
                        if (stopped) return;
                        directWorker=probe;
                    }
                    try {
#ifdef MAI_SESSION_QUIC
                        const bool useUdp=std::any_of(routes.begin(),routes.end(),[&](const auto& route){
                            return route.quic && udpCooldown.ready(settings.url+"#"+route.ip);
                        });
#else
                        const bool useUdp=false;
#endif
                        maisession::rankRoutes(*probe,routes,useUdp,recent);
                    } catch (...) { /* Sampling failures must not prevent login. */ }
                    std::lock_guard<std::mutex> guard(mutex);
                    directWorker.reset();
                    if (stopped) return;
                    if (roundRevision!=nodeRevision) continue;
                    settings=configuration;
                }
                orderedRound=routes;
            }
            if (session && settings.proxyUrl.empty() && dialAddress.empty() && !wssAttempt) {
                // A long-lived channel can outlast the network it was chosen
                // on. Re-sample after disconnect, but exhaust alternatives
                // normally if a peer repeatedly closes just after admission.
                bool resample=false;
#ifdef MAI_SESSION_QUIC
                for (const auto& route:routes) {
                    auto key=settings.url+"#"+route.ip;
                    if (!route.quic || !udpCooldown.ready(key)) continue;
                    resample=tryDirect<maiquic::ClientChannel>("quic",settings,route.ip,std::to_string(route.quic),
                        selection,actions,recent) && routes.size()>1;
                    std::lock_guard<std::mutex> guard(mutex);
                    if (stopped) return;
                    udpCooldown.delay(key);
                    if (roundRevision!=nodeRevision) resample=true;
                    if (resample) break;
                    settings=configuration;
                }
                if (resample) continue;
#endif
                for (const auto& route:routes) {
                    if (!route.tls) continue;
                    resample=tryDirect<maiquic::TlsChannel>("tls",settings,route.ip,std::to_string(route.tls),
                        selection,actions,recent) && routes.size()>1;
                    std::lock_guard<std::mutex> guard(mutex);
                    if (stopped) return;
                    if (roundRevision!=nodeRevision) resample=true;
                    if (resample) break;
                    settings=configuration;
                }
                if (resample) continue;
            }
            std::string wssAddress=dialAddress;
            std::vector<std::string> wssCandidates;
            if (addressed) {
                for (const auto& row:routes) if (row.wss) wssCandidates.push_back(row.ip);
                if (wssAttempt >= wssCandidates.size()) wssAttempt = 0;
                wssAddress = wssCandidates.at(wssAttempt);
            }
            auto endpoint = std::make_shared<TransportClient>();
            endpoint->setDialAddress(wssAddress);
            endpoint->clear_access_channels(websocketpp::log::alevel::all);
            endpoint->clear_error_channels(websocketpp::log::elevel::all);
            endpoint->init_asio();
            endpoint->set_open_handshake_timeout(10000);
            endpoint->set_close_handshake_timeout(5000);
            endpoint->set_max_message_size(1024 * 1024);
            endpoint->set_tls_init_handler([certificate = settings.caPem](websocketpp::connection_hdl) {
                auto context = websocketpp::lib::make_shared<asio::ssl::context>(asio::ssl::context::tls_client);
                context->set_verify_mode(asio::ssl::verify_peer);
                context->add_certificate_authority(asio::buffer(certificate));
                if (SSL_CTX_set_min_proto_version(context->native_handle(), TLS1_2_VERSION) != 1)
                    throw std::runtime_error("TLS version setup failed");
                return context;
            });
            const std::string host = websocketpp::uri(settings.url).get_host();
            endpoint->set_socket_init_handler(
                [host](websocketpp::connection_hdl, asio::ssl::stream<asio::ip::tcp::socket>& stream) {
                    if (SSL_set_tlsext_host_name(stream.native_handle(), host.c_str()) != 1)
                        throw std::runtime_error("TLS host setup failed");
                    stream.set_verify_callback(asio::ssl::host_name_verification(host));
                });
            // A blackholed IP must not consume the full connection deadline
            // while other authenticated WSS candidates are still available.
            asio::steady_timer routeTimer(endpoint->get_io_service());
            const auto start=Diagnostics::Clock::now();
            Diagnostics::transport("wss","dial",start);
            int responseStatus=0;
            bool opened = false;
            std::string failure;
            bool httpRejected = false;
            bool retryableStatus = false;
            endpoint->set_open_handler([this, start, &opened, &selection, &routeTimer, actions](websocketpp::connection_hdl handle) {
                routeTimer.cancel();
                opened = true;
                {
                    std::lock_guard<std::mutex> guard(mutex);
                    this->connection = handle;
                    // Serialize both directions on this endpoint's worker. An
                    // old connection cannot enqueue work onto its replacement.
                    auto framing = std::make_shared<MaiSessionWire>(
                        [weak=std::weak_ptr<TransportClient>(client),handle](const std::string& bytes,bool binary) {
                            if (auto current=weak.lock()) {
                                websocketpp::lib::error_code ec;
                                current->send(handle,bytes,binary ? websocketpp::frame::opcode::binary :
                                    websocketpp::frame::opcode::text,ec);
                            }
                        });
                    replica = std::make_shared<MaiSessionReplica>(configuration.url,configuration.cachePath,
                        [framing](const std::string& bytes) { framing->write(bytes); },
                        [this](const std::string& bytes) { notify(Event::Message,bytes); },framing,actions);
                    replica->restoreSelection(selection);
                    connected = true;
                }
                Diagnostics::transport("wss","connected",start);
                notify(Event::Connected);
            });
            endpoint->set_message_handler([this](websocketpp::connection_hdl, TransportClient::message_ptr message) {
                if (message->get_opcode()==websocketpp::frame::opcode::text)
                    replica->incoming(message->get_payload());
                else if (!replica->receiveBinary(message->get_payload())) {
                    websocketpp::lib::error_code error;
                    client->close(connection,websocketpp::close::status::protocol_error,"Invalid session frame",error);
                }
            });
            endpoint->set_close_handler([this](websocketpp::connection_hdl) {
                {
                    std::lock_guard<std::mutex> guard(mutex);
                    connected = false;
                }
                notify(Event::Disconnected);
            });
            endpoint->set_fail_handler(
                [&responseStatus, &failure, &httpRejected, &retryableStatus, &routeTimer, weak = std::weak_ptr<TransportClient>(endpoint)](websocketpp::connection_hdl handle) {
                    routeTimer.cancel();
                    const auto active = weak.lock();
                    if (!active) return;
                    const auto failed = active->get_con_from_hdl(handle);
                    failure = failed->get_ec().message();
                    const auto status = failed->get_response_code();
                    responseStatus=static_cast<int>(status);
                    httpRejected = status >= 400;
                    retryableStatus = status == 502 || status == 503 || status == 504;
                });
            websocketpp::lib::error_code error;
            auto dial = endpoint->get_connection(settings.url, error);
#ifdef MAICHAT_SESSION_SYNC_TEST
            // Simulate a failed direct DNS route without contacting any external host.
            if (settings.proxyUrl.empty() && wssAddress.empty() && std::getenv("MAICHAT_TEST_WSS_ADDRESS"))
                error = websocketpp::error::make_error_code(websocketpp::error::invalid_uri);
#endif
            if (!error) {
                dial->append_header("Authorization", "Bearer " + settings.bearer);
                if (!settings.proxyUrl.empty()) {
                    ProxyAuthentication proxy;
                    if (!parseProxyAuthentication(settings.proxyUrl, proxy)) {
                        error = websocketpp::error::make_error_code(websocketpp::error::invalid_uri);
                    } else {
                        dial->set_proxy(proxy.url, error);
                        if (!error && proxy.authenticated)
                            dial->set_proxy_basic_auth(proxy.username, proxy.password, error);
                    }
                }
            }
            if (error) {
                failure = error.message();
            } else {
                {
                    std::lock_guard<std::mutex> guard(mutex);
                    if (stopped) return;
                    client = endpoint;
                }
                if (addressed && wssAttempt+1 < wssCandidates.size()) {
                    routeTimer.expires_after(std::chrono::milliseconds(1500));
                    routeTimer.async_wait([&opened,weak=std::weak_ptr<TransportClient>(endpoint)](asio::error_code ec) {
                        if (!ec && !opened) {
                            if (auto current=weak.lock()) current->stop();
                        }
                    });
                }
                endpoint->connect(dial);
                try {
                    endpoint->run();
                } catch (...) {
                    failure = "WebSocket transport failed";
                }
            }
            Diagnostics::transport("wss",opened?"disconnected":"failed",start,responseStatus);
            if (addressed && settings.proxyUrl.empty()) recent.record(wssAddress,opened);
            if (addressed && !opened && (!httpRejected || retryableStatus) &&
                wssAttempt+1 < wssCandidates.size()) {
                // No Session request was admitted on this connection. Try
                // the next address before notifying the UI or backing off.
                ++wssAttempt;
                continue;
            }
            wssAttempt = 0;
            if (opened) {
                fallback = 0;
                dialAddress.clear();
            } else if (settings.proxyUrl.empty() && !addressed && !httpRejected && origin.get_host() == "ichat.life" &&
                       (websocketpp::uri(settings.url).get_port() == 443
#ifdef MAICHAT_SESSION_SYNC_TEST
                        || std::getenv("MAICHAT_TEST_WSS_ADDRESS") != nullptr
#endif
                       ) && fallback < 2) {
                // 只在账号域名的系统线路失败后尝试可信探测，不改变其他服务的代理策略。
                // 上一个备用地址握手失败后必须丢弃它，才能继续探测下一条线路。
                dialAddress.clear();
                while (fallback < 2 && dialAddress.empty()) {
                    {
                        std::lock_guard<std::mutex> guard(mutex);
                        if (stopped) return;
                    }
                    const char* doh = fallback++ == 0 ? "https://223.5.5.5/dns-query" :
                                                       "https://1.1.1.1/dns-query";
                    dialAddress = probeAddress(settings.caPem, doh);
                }
                if (!dialAddress.empty()) continue;
            }
            if (!opened && !failure.empty()) notify(Event::Error, failure);
            if (!opened && fallback >= 2) {
                fallback = 0;
                dialAddress.clear();
            }
            {
                std::unique_lock<std::mutex> guard(mutex);
                connected = false;
                if (replica) selection = replica->selection();
                replica.reset();
                if (client == endpoint) client.reset();
                if (stopped) return;
                wake.wait_for(guard, std::chrono::seconds(2), [this] { return stopped; });
            }
        }
    }
};

MaiIM::SessionClient::SessionClient(Handler handler) : mRuntime(std::make_shared<Runtime>(std::move(handler))) {}

MaiIM::SessionClient::~SessionClient() {
    stop();
}

bool MaiIM::SessionClient::start(Configuration configuration) {
    if (!isValidConfiguration(configuration)) return false;
    const auto runtime = mRuntime;
    std::lock_guard<std::mutex> guard(runtime->mutex);
    if (!runtime->stopped || runtime->worker.joinable()) return false;
    runtime->configuration = std::move(configuration);
    runtime->stopped = false;
    runtime->worker = std::thread([runtime] { runtime->loop(); });
    return true;
}

void MaiIM::SessionClient::setNodes(const std::string& json) {
    auto routes=MaiSessionRoute::parse(json);
    std::lock_guard<std::mutex> guard(mRuntime->mutex);
    if (mRuntime->nodes==routes) return;
    mRuntime->nodes=std::move(routes);
    ++mRuntime->nodeRevision;
}

bool MaiIM::SessionClient::updateBearer(std::string bearer) {
    if (bearer.empty() || bearer.size() > 8192 || bearer.find_first_of("\r\n") != std::string::npos) return false;
    std::lock_guard<std::mutex> guard(mRuntime->mutex);
    mRuntime->configuration.bearer = std::move(bearer);
    return true;
}

MaiIM::SessionClient::Status MaiIM::SessionClient::request(
    const std::string& id, const std::string& operation, const std::string& body) {
    auto result = session::encode(id, operation, body);
    if (result.status != Status::Queued) return result.status;
    return enqueue(std::move(result.frames)) ? Status::Queued : Status::Disconnected;
}

bool MaiIM::SessionClient::send(std::string message) {
    if (message.empty() || message.size() > 8 * 1024 * 1024) return false;
    auto frame = nlohmann::json::parse(message, nullptr, false);
    if (!frame.is_object() || !frame.contains("id") || !frame["id"].is_string() ||
        !frame.contains("op") || !frame["op"].is_string() || !frame.contains("body")) return false;
    return request(frame["id"],frame["op"],frame["body"].dump()) == Status::Queued;
}

// Post the entire directory as one worker job. A heartbeat or control must
// never interleave pages and reset the relay's in-flight snapshot.
bool MaiIM::SessionClient::enqueue(std::vector<std::string> frames) {
    const auto runtime = mRuntime;
    std::shared_ptr<TransportClient> endpoint;
    std::shared_ptr<MaiSessionReplica> replica;
    {
        std::lock_guard<std::mutex> guard(runtime->mutex);
        if (runtime->stopped || !runtime->connected || !runtime->replica) return false;
        if (runtime->directWorker) {
            runtime->directWorker->post([current=runtime->replica,batch=std::move(frames)]{
                for (const auto& text:batch) current->outgoing(text);
            });
            return true;
        }
        if (!runtime->client) return false;
        endpoint = runtime->client;
        replica = runtime->replica;
    }
    endpoint->get_io_service().post([replica, batch = std::move(frames)] {
        for (const auto& text:batch) replica->outgoing(text);
    });
    return true;
}

void MaiIM::SessionClient::stop() {
    const auto runtime = mRuntime;
    std::shared_ptr<TransportClient> endpoint;
    std::thread worker;
    {
        std::lock_guard<std::mutex> guard(runtime->mutex);
        if (runtime->stopped && !runtime->worker.joinable()) return;
        runtime->stopped = true;
        if (runtime->directWorker) runtime->directWorker->stop();
        runtime->connected = false;
        endpoint = runtime->client;
        worker = std::move(runtime->worker);
    }
    runtime->wake.notify_all();
    if (endpoint) endpoint->stop();
    if (worker.joinable()) worker.join();
    {
        std::lock_guard<std::mutex> guard(runtime->mutex);
        runtime->client.reset();
        runtime->configuration.bearer.clear();
    }
}

bool MaiIM::SessionClient::isConnected() const {
    std::lock_guard<std::mutex> guard(mRuntime->mutex);
    return mRuntime->connected;
}
