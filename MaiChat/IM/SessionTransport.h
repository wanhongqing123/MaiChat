#ifndef MAICHAT_IM_SESSIONTRANSPORT_H
#define MAICHAT_IM_SESSIONTRANSPORT_H

#include <functional>
#include <string>
namespace IM {
// Provider-neutral interface used by creator, connector and Session-to-Session
// operations. A provider can support chat without implementing this extension.
class SessionTransport {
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

    enum class Status { Queued, Invalid, TooLarge, Disconnected };
    virtual ~SessionTransport() = default;
    virtual bool start(Configuration configuration) = 0;
    virtual bool updateBearer(std::string bearer) = 0;
    virtual void setNodes(const std::string& json) = 0;
    virtual Status request(const std::string& id, const std::string& operation, const std::string& body) = 0;
    virtual bool send(std::string message) = 0;
    virtual void stop() = 0;
    virtual bool isConnected() const = 0;
};

}

#endif
