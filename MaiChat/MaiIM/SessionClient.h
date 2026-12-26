// Optional native MaiIM session component for creator and connector rooms.
// Platform callers supply a correlation ID, operation and UTF-8 JSON body.
// A successful call means queued locally. Only a server receipt can commit it.
#pragma once

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MaiIMSessionHandle MaiIMSessionHandle;
typedef void (*MaiIMSessionEventCallback)(void* context, int event, const char* data, size_t length);

// Events: 1 connected, 2 disconnected, 3 text message, 4 transport error.
// The callback runs on the transport thread and may not destroy its handle.
MaiIMSessionHandle* maiimSessionCreate(MaiIMSessionEventCallback callback, void* context);
// Update the IP list for the next connection without disrupting a live link.
void maiimSessionSetNodes(MaiIMSessionHandle* handle, const char* json);
// On-device migration only, before opening the Session socket. Both keys are
// authenticated 32-byte local partition digests. No message data crosses here.
int maiimSessionImportViewerHistory(const char* path, const unsigned char* history,
                                      const unsigned char* source, size_t length);
// Configure the app-private cache before starting. Default is memory only.
void maiimSessionSetCache(MaiIMSessionHandle* handle, const char* path);
int maiimSessionStart(MaiIMSessionHandle* handle, const char* url, const char* bearer, const char* caPem,
                        const char* proxyUrl);
int maiimSessionUpdateBearer(MaiIMSessionHandle* handle, const char* bearer);
int maiimSessionRequest(MaiIMSessionHandle* handle, const char* id, const char* operation,
                        const char* body, size_t length);
// For hosts migrating from the original pre-encoded envelope API.
int maiimSessionSend(MaiIMSessionHandle* handle, const char* bytes, size_t length);
void maiimSessionStop(MaiIMSessionHandle* handle);
void maiimSessionDestroy(MaiIMSessionHandle* handle);

#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <vector>
#include <functional>
#include <memory>
#include <string>

namespace MaiIM {
class SessionClient final {
public:
    struct Configuration {
        std::string url;
        std::string bearer;
        std::string caPem;
        std::string proxyUrl;
        std::string cachePath;  // Empty selects an in-memory history window.
        // Zero selects the service default (8443 on the public origin).
        unsigned short tcpPort = 0;
    };

    enum class Event { Connected, Disconnected, Message, Error };
    using Handler = std::function<void(Event, const std::string&)>;

    // The handler runs on the socket thread. Callers must dispatch UI work and
    // must not destroy the socket from inside the handler. No callback runs
    // after stop() returns. A stopped instance may be started again.
    explicit SessionClient(Handler handler);
    ~SessionClient();

    SessionClient(const SessionClient&) = delete;
    SessionClient& operator=(const SessionClient&) = delete;

    // The wss:// URL supplies the trusted service origin for all transports.
    // A configured HTTP CONNECT proxy always selects WSS.
    // Returns false if the configuration is invalid or already running.
    bool start(Configuration configuration);
    // Supplies a refreshed account access token for the next connection.
    bool updateBearer(std::string bearer);
    // Only a trusted login or renewal response may update the next dial.
    // This does not disrupt an established, authenticated connection.
    void setNodes(const std::string& json);
    // Queues one text frame only while connected. Delivery requires a server
    // response; true does not mean the device executed the request.
    enum class Status { Queued, Invalid, TooLarge, Disconnected };
    Status request(const std::string& id, const std::string& operation, const std::string& body);
    bool send(std::string message);
    void stop();
    bool isConnected() const;

private:
    bool enqueue(std::vector<std::string> frames);
    struct Runtime;
    std::shared_ptr<Runtime> mRuntime;
};
} // namespace MaiIM
#endif
