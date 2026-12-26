#pragma once

#include "Conversation.h"
#include <map>
#include <memory>
#include <mutex>

namespace IM {
class IIMEvents {
public:
    using Subscription = std::uint64_t;
    using Listener = std::function<void(const ReceivedMessage&)>;
    virtual ~IIMEvents() = default;
    virtual Subscription AddAdvancedMsgListener(Listener listener) = 0;
    virtual void RemoveAdvancedMsgListener(Subscription subscription) = 0;
};

// One registry per login. Publish only successful first inserts from the
// existing persistence pipeline. This does not add a second ingress or log.
class MessageEvents final : public IIMEvents {
public:
    Subscription AddAdvancedMsgListener(Listener listener) override {
        if (!listener) return 0;
        std::lock_guard<std::mutex> lock(mutex_);
        listeners_.emplace(++next_, std::move(listener));
        return next_;
    }
    void RemoveAdvancedMsgListener(Subscription subscription) override {
        std::lock_guard<std::mutex> lock(mutex_);
        listeners_.erase(subscription);
    }
    void OnRecvNewMessage(const ReceivedMessage& message) const {
        std::vector<Listener> snapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto& entry : listeners_) snapshot.push_back(entry.second);
        }
        for (const auto& listener : snapshot) listener(message);
    }
private:
    mutable std::mutex mutex_;
    Subscription next_ = 0;
    std::map<Subscription,Listener> listeners_;
};
}
