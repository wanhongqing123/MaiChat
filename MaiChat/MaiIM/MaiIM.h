#pragma once

// UTF-8 JSON ABI shared by the Swift, Qt and Node-API clients. No network,
// filesystem, account credentials or UI callbacks cross this ownership boundary.
// A call owns its result until maiim_free. Multiple HTTP tickets may run at
// once. Stop platform callbacks before destroying the installation's client.
#ifdef __cplusplus
extern "C" {
#endif
// One capability decision per logical send. No vendor types are part of
// this contract. A legacy roster must have an explicit, authenticated origin.
typedef enum MaiIMRoute {
    MaiIMUnsupported = 0, MaiIMTencent = 1, MaiIMNative = 2
} MaiIMRoute;
MaiIMRoute maiim_resolve_route(const char* scope, const char* transport, const char* kind,
                               int legacy_roster);
typedef struct MaiIMClient MaiIMClient;
MaiIMClient* maiim_create(const char* config_json);
char* maiim_call(MaiIMClient* client, const char* request_json);
void maiim_free(char* result_json);
void maiim_destroy(MaiIMClient* client);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
#include <functional>
#include <memory>
#include <string>
#include <vector>
namespace MaiIM {
// An endpoint belongs to the authenticated account. Only the directory
// supplies the installation and epoch. A device name is never a route.
struct SessionAddress {
    std::string installation, session, epoch;
    bool matches(const SessionAddress& registered) const {
        return !installation.empty() && !session.empty() && !epoch.empty() &&
            installation==registered.installation && session==registered.session && epoch==registered.epoch;
    }
};
struct SessionRoute {
    SessionAddress to;
    // Omit for a human opening the target timeline from any owner device.
    std::string sourceSession;
};
// A message contains only the application frame and optional attachment
// metadata. File bytes remain with the uploader. A send success means relay
// acceptance; neither a delivery ACK nor a business receipt finishes a task.
struct Message {
    std::string json;
    explicit operator bool() const { return !json.empty(); }
};
struct Step {
    std::string json;
};
class Client {
public:
    using Listener = std::function<void(const Message&)>;
    explicit Client(const std::string& configuration);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    bool IsLoggedIn() const;
    Message CreateTextMessage(const SessionRoute& route, const std::string& text,
                              const std::string& requestId);
    Message CreateCustomMessage(const std::string& frame);
    Message CreateFileMessage(const std::string& frame, const std::string& attachment);
    Step SendMessage(const Message& message);
    Step DownloadFile(const Message& message);
    Step GetDeviceList();
    Step Poll();
    Step Ack(const std::vector<std::string>& ids);
    // Delay only uncommitted deliveries. This never advances the ACK position.
    Step Defer(const std::vector<std::string>& ids, int delayMs);
    Step Complete(const std::string& ticket, int status, const std::string& body = "{}", long long size = 0);
    // Callbacks run on the thread completing Poll, outside the state lock.
    // Remove a listener before its receiver is destroyed.
    unsigned long long AddAdvancedMsgListener(Listener listener);
    void RemoveAdvancedMsgListener(unsigned long long id);
private:
    std::unique_ptr<MaiIMClient> state_;
};
}
#endif
