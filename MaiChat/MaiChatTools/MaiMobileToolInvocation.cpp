#include "MaiMobileToolInvocation.h"

#include <unordered_map>

#include <json.hpp>

#include "MaiIdGenerator.h"
#include "MaiMobileToolHost.h"

namespace {
std::mutex& registryMutex() {
    static auto* value = new std::mutex;
    return *value;
}
auto& registry() {
    static auto* value = new std::unordered_map<std::string, std::weak_ptr<MaiMobileToolInvocation>>;
    return *value;
}
}  // namespace
MaiMobileToolInvocation::MaiMobileToolInvocation() = default;
std::shared_ptr<MaiMobileToolInvocation> MaiMobileToolInvocation::create(const MaiToolContext* context,
                                                                         std::shared_ptr<std::atomic<bool>> binding) {
    auto ticket = std::shared_ptr<MaiMobileToolInvocation>(new MaiMobileToolInvocation);
    ticket->mId = MaiIdGenerator::generate("inv");
    ticket->mBinding = std::move(binding);
    nlohmann::json metadata{{"id", ticket->mId}};
    if (context) {
        ticket->mCancel = context->cancel;
        metadata.update({{"sessionId", context->sessionId},
                         {"turnId", context->turnId},
                         {"callId", context->callId},
                         {"workspace", context->root}});
    }
    ticket->mJson = metadata.dump();
    std::lock_guard<std::mutex> lock(registryMutex());
    registry()[ticket->mId] = ticket;
    return ticket;
}
MaiMobileToolInvocation::~MaiMobileToolInvocation() {
    finish();
}
bool MaiMobileToolInvocation::isCurrent() const {
    std::lock_guard<std::mutex> lock(mMutex);
    if (!mActive) return false;
    if (!mBinding || !mBinding->load() || (mCancel && mCancel->load())) {
        mActive = false;
        mCancel = nullptr;
        return false;
    }
    return true;
}
void MaiMobileToolInvocation::finish() {
    {
        std::lock_guard<std::mutex> lock(mMutex);
        mActive = false;
        mCancel = nullptr;
    }
    std::lock_guard<std::mutex> lock(registryMutex());
    registry().erase(mId);
}
const std::string& MaiMobileToolInvocation::json() const {
    return mJson;
}
extern "C" int maiMobileToolInvocationCurrent(const char* id) {
    if (!id) return 0;
    try {
        std::shared_ptr<MaiMobileToolInvocation> ticket;
        {
            std::lock_guard<std::mutex> lock(registryMutex());
            const auto found = registry().find(id);
            if (found != registry().end()) ticket = found->second.lock();
        }
        return ticket && ticket->isCurrent() ? 1 : 0;
    } catch (...) {
        return 0;
    }
}
