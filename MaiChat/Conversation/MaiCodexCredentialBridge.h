#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

// 宿主普通模型凭据接口到 Codex 原生 ABI 的适配，不保存另一份长期密钥缓存。
// read/acquire 复用 MaiChat 当前账号的同一服务，acquire 每次均核账号代际；
// refresh=true 走该服务的强制刷新，false 保留正常缓存快路。
// 每次调用在读取前、后都核对登录寿命，防止换号期间把新账号 Key 交给旧引擎。
class MaiCodexCredentialBridge {
public:
    using Read = std::function<std::string()>;
    using Acquire = std::function<bool(bool, const std::atomic<bool>&)>;
    using Callback = std::int32_t (*)(std::uint64_t, std::uint32_t, std::uint8_t*, std::size_t, std::size_t*, void*);
    MaiCodexCredentialBridge(std::uint64_t generation, Read read, Acquire acquire);
    // 可在宿主退出/换号时快速撤销；实例仍必须活到原生 destroy 成功。
    void cancel();
    static Callback nativeCallback();
    // 仅原生工作线程调用，不能在 UI 线程阻塞获取凭据。
    std::int32_t provide(std::uint64_t generation, std::uint32_t refresh, std::uint8_t* output, std::size_t capacity,
                         std::size_t* written);

private:
    std::uint64_t mGeneration;
    Read mRead;
    Acquire mAcquire;
    std::atomic<bool> mCanceled{false};
};
