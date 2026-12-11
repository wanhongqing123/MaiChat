#include "MaiConversationProtocol.h"

#include <atomic>
#include <limits>
#include <utility>

namespace {
// 代际跨 binding 生命周期唯一，防止窗口/来源适配器销毁重建后接受旧对象的回调。
std::atomic<std::uint64_t> nextGeneration{1};

std::uint64_t allocateGeneration() {
    auto next = nextGeneration.load(std::memory_order_relaxed);
    while (next != std::numeric_limits<std::uint64_t>::max()) {
        if (nextGeneration.compare_exchange_weak(next, next + 1, std::memory_order_relaxed)) return next;
    }
    return 0;
}
}  // namespace

MaiConversationSource::~MaiConversationSource() = default;

MaiConversationScope MaiConversationBinding::activate(MaiConversationIdentity identity) {
    invalidate();
    mScope.identity = std::move(identity);
    if (!mScope.identity.backendId.empty() && !mScope.identity.conversationId.empty()) {
        mScope.generation = allocateGeneration();
        mActive = mScope.generation != 0;
    }
    return mScope;
}

void MaiConversationBinding::invalidate() {
    mActive = false;
    mLastSequence = 0;
    mScope.generation = 0;
}

bool MaiConversationBinding::accepts(const MaiConversationScope& scope) const {
    return mActive && scope.generation == mScope.generation && scope.identity.backendId == mScope.identity.backendId &&
           scope.identity.accountId == mScope.identity.accountId &&
           scope.identity.conversationId == mScope.identity.conversationId;
}

bool MaiConversationBinding::deliver(const MaiConversationEvent& event) {
    if (!accepts(event.scope) || event.sequence == 0 || event.sequence <= mLastSequence) return false;
    mLastSequence = event.sequence;
    return true;
}
