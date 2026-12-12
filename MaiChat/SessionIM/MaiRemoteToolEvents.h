#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

// 只归并远端已有工具调用的只读显示状态；不调用 Agent、SDK、模型、工具或文件系统。
// 账号/连接代际由宿主先过滤，scopeKey 使用稳定的 SDKAppID/owner 身份串；同一实例由
// 宿主状态线程串行访问。跨端共用此核心，平台只适配 SDK 字节、持久化和界面通知。
class MaiRemoteToolEvents final {
public:
    enum class Status { NotTool, Invalid, Partial, Duplicate, Updated, Ignored, LimitExceeded };
    struct Result {
        Status status = Status::Invalid;
        std::string cardKey;
        std::optional<std::string> cardJson;
        bool isNewCard = false;
    };
    struct Limits {
        std::size_t maxPendingTransfers = 64;
        std::size_t maxPendingBytes = 4 * 1024 * 1024;
        std::int64_t transferTtlMs = 120000;
        std::size_t maxCards = 4096;
        std::size_t maxCardBytes = 32 * 1024 * 1024;
        std::size_t maxOutputBytes = 256 * 1024;
    };

    MaiRemoteToolEvents();
    explicit MaiRemoteToolEvents(Limits limits);
    ~MaiRemoteToolEvents();
    MaiRemoteToolEvents(MaiRemoteToolEvents&&) noexcept;
    MaiRemoteToolEvents& operator=(MaiRemoteToolEvents&&) noexcept;
    MaiRemoteToolEvents(const MaiRemoteToolEvents&) = delete;
    MaiRemoteToolEvents& operator=(const MaiRemoteToolEvents&) = delete;

    // 只对能明确判定为其他 namespace 的合法对象返回 true。其余仍由 processFrame 校验。
    static bool isNonToolFrame(const char* bytes, std::size_t length) noexcept;

    // 仅 Updated 返回规范卡片 JSON；Partial/重复/无效帧不得新增聊天行或计未读。
    // frameJson 是 Tencent custom data 的原始 UTF-8，不是普通文本/Markdown。
    Result processFrame(const std::string& scopeKey, const std::string& peerId,
                        const std::string& frameJson, std::int64_t nowMs);
    // 恢复本核心输出的卡片，不把不受信任的普通消息正文当成工具记录；scope/peer 必须匹配。
    Result restoreCard(const std::string& scopeKey, const std::string& peerId,
                       const std::string& cardJson);
    // 仅供宿主持久化未完成传输；不是网络协议，也不含卡片或已完成transfer。
    // nowMs须为非负JSON安全整数；导出过滤过期/未来片段，空串表示参数无效。
    // 恢复经同一processFrame校验后原子合并；
    // 任何冲突/预算/完整transfer均失败且不改变原状态，不能在恢复中生成聊天卡片。
    std::string exportPendingSnapshot(const std::string& scopeKey, std::int64_t nowMs) const;
    bool restorePendingSnapshot(const std::string& scopeKey, const std::string& snapshotJson,
                                std::int64_t nowMs);
    void clear();
    void clearScope(const std::string& scopeKey);
    void clearPeer(const std::string& scopeKey, const std::string& peerId);
    std::size_t pendingTransferCount() const;
    std::size_t cardCount() const;
    // 已归并卡片的规范JSON字节预算；完成卡可被窗口淘汰，宿主数据库仍保留历史。
    std::size_t cardByteCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
