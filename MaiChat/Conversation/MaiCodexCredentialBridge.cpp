#include "MaiCodexCredentialBridge.h"

#include <algorithm>
#include <cstring>
#include <utility>

namespace {
extern "C" std::int32_t maiCodexHostCredentialForward(std::uint64_t generation, std::uint32_t refresh,
                                                      std::uint8_t* output, std::size_t capacity, std::size_t* written,
                                                      void* context) {
    if (written) *written = 0;
    if (!context) return 2;
    // 不能让 C++ 异常穿过 C ABI；失败不返回缓存或其它来源的凭据。
    try {
        return static_cast<MaiCodexCredentialBridge*>(context)->provide(generation, refresh, output, capacity, written);
    } catch (...) {
        if (written) *written = 0;
        return 1;
    }
}
}  // namespace

MaiCodexCredentialBridge::MaiCodexCredentialBridge(std::uint64_t generation, Read read, Acquire acquire)
    : mGeneration(generation), mRead(std::move(read)), mAcquire(std::move(acquire)) {}
void MaiCodexCredentialBridge::cancel() {
    mCanceled.store(true);
}
MaiCodexCredentialBridge::Callback MaiCodexCredentialBridge::nativeCallback() {
    return maiCodexHostCredentialForward;
}

std::int32_t MaiCodexCredentialBridge::provide(std::uint64_t generation, std::uint32_t refresh, std::uint8_t* output,
                                               std::size_t capacity, std::size_t* written) {
    if (!written) return 1;
    *written = 0;
    if (generation == 0 || generation != mGeneration) return 2;
    if (mCanceled.load()) return 3;
    if (!output || capacity == 0 || refresh > 1 || !mAcquire || !mRead) return 1;
    if (!mAcquire(refresh != 0, mCanceled)) return mCanceled.load() ? 3 : 1;
    std::string key = mRead();
    const auto clear = [&key] { std::fill(key.begin(), key.end(), '\0'); };
    if (key.empty() || key.size() > capacity || key.size() > 65536 ||
        key.find_first_of(std::string("\r\n\0", 3)) != std::string::npos) {
        clear();
        return 1;
    }
    if (mCanceled.load() || !mAcquire(false, mCanceled)) {
        clear();
        return mCanceled.load() ? 3 : 1;
    }
    std::memcpy(output, key.data(), key.size());
    *written = key.size();
    clear();
    return 0;
}
