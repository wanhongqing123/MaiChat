#include "MaiCodexCredentialBridge.h"
#include <array>
#include <cstring>
#include <string>
#include <vector>

int main() {
    bool current = true;
    bool replaceDuringRead = false;
    int reads = 0;
    std::string key = "owned-cached";
    std::vector<bool> requests;
    MaiCodexCredentialBridge bridge(
        17,
        [&] {
            ++reads;
            if (replaceDuringRead) {
                current = false;
                return std::string("owned-new-account-key");
            }
            return key;
        },
        [&](bool refresh, const std::atomic<bool>& canceled) {
            requests.push_back(refresh);
            if (!current || canceled.load()) return false;
            if (refresh) key = "owned-refreshed";
            return true;
        });
    std::array<std::uint8_t, 128> output{};
    std::size_t written = 999;
    auto callback = bridge.nativeCallback();
    if (callback(17, 0, output.data(), output.size(), &written, &bridge) != 0 ||
        std::string(reinterpret_cast<char*>(output.data()), written) != "owned-cached")
        return 1;
    requests.clear();
    if (callback(17, 1, output.data(), output.size(), &written, &bridge) != 0 ||
        std::string(reinterpret_cast<char*>(output.data()), written) != "owned-refreshed" ||
        requests != std::vector<bool>{true, false})
        return 2;
    const int before = reads;
    if (callback(18, 0, output.data(), output.size(), &written, &bridge) != 2 || written != 0 || reads != before)
        return 3;
    output.fill(0x7f);
    replaceDuringRead = true;
    if (callback(17, 0, output.data(), output.size(), &written, &bridge) == 0 || written != 0 || output[0] != 0x7f)
        return 4;
    current = true;
    replaceDuringRead = false;
    bridge.cancel();
    const int canceledReads = reads;
    if (callback(17, 0, output.data(), output.size(), &written, &bridge) != 3 || written != 0 || reads != canceledReads)
        return 5;
    return 0;
}
