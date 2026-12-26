#pragma once

// UTF-8 JSON ABI shared by the Swift, Qt and Node-API clients. No network,
// filesystem, account credentials or UI callbacks cross this ownership boundary.
// A call owns its result until maiim_free. Multiple HTTP tickets may run at
// once. Stop platform callbacks before destroying the installation's client.
#ifdef __cplusplus
extern "C" {
#endif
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
    Message CreateCustomMessage(const std::string& frame);
    Message CreateFileMessage(const std::string& frame, const std::string& attachment);
    Step SendMessage(const Message& message);
    Step DownloadFile(const Message& message);
    Step GetDeviceList();
    Step Poll();
    Step Ack(const std::vector<std::string>& ids);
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
