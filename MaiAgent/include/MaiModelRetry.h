// 文件作用：共享模型请求的恢复等待与服务方等待提示解析。
#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <string_view>

#include "MaiError.h"

enum class MaiRetryWaitResult { Ready, Canceled, InputPending };
struct MaiModelConfig;

// 一个请求循环的恢复状态；由直接 stream 或 TurnRunner 唯一持有，不跨线程共享。
// 连接等待与有限流恢复分开计数，连接失败不能耗尽尚未使用的流恢复预算。
struct MaiModelRetryState {
    int retries = 0;
    int retryLimit = -1;
    int connectionRetries = 0;
};

struct MaiModelRetryAttempt {
    int retry = 0;
    // 0 表示证实未发送的连接等待，其余值是额外流恢复次数上限。
    int limit = 0;
    long delayMs = 0;
    bool waitForConnection = false;
};

// 仅供传输适配器和 TurnRunner 共用，不能据此重新执行已有副作用的工具。
// 所有函数在调用线程运行；wait 阻塞工作线程，不持会话锁，每 10ms 检查取消/新输入。
class MaiModelRetry {
public:
    // 适配器只提供可验证的状态/传输事实；已知鉴权、付费拒绝和硬额度错误不恢复。
    static bool isTransient(long status, bool transportRetryable, std::string_view body);
    // 仅恢复协议中明确的临时错误码，不从人类文案推断；未知/额度/内容错误保持失败。
    // 仅认供应商机器错误码，不将普通 HTTP 400 或人类文案当作容量证据。
    static bool isContextLengthCode(std::string_view code);
    static bool isContextLengthError(std::string_view body);
    // 流内 server_is_overloaded 仅在有合法等待提示时可恢复，-1 表示无提示。
    static bool isTransientProviderCode(std::string_view code, long retryAfterMs = -1);
    static MaiError advise(MaiError error, const MaiModelConfig& config, bool sawOutput,
                           long retryAfterMs, bool connectionWaitAllowed = false);
    // 只更新调用方持有的状态并给出一次等待决定，不发送请求或等待。
    // maxRetries <= 0 总是返回空；等待连接只接受传输层提供的明确未发送凭据。
    static std::optional<MaiModelRetryAttempt> nextAttempt(const MaiRetryAdvice& advice,
                                                           MaiModelRetryState& state);
    // retryIndex从0开始；按advice比例抖动后仍受maximumDelayMs/60s限制，
    // 最后尊重服务方最低等待。抖动不是安全随机；熵失败不会产生新的模型错误。
    // jitterRatio为0或无效时不采样，保留旧手工advice的精确退避。
    static long delayMilliseconds(const MaiRetryAdvice& advice, int retryIndex) noexcept;
    // 普通纯计算入口，unitSample位于[0,1]；越界/非有限值用中点0.5。
    // 无效ratio视为0。无随机状态、无IO，可复现地计算同一等待策略。
    static long delayMilliseconds(const MaiRetryAdvice& advice, int retryIndex,
                                  double unitSample) noexcept;
    // 支持非负数字秒和标准日期；无效/过大值返回 -1，不从正文猜测等待。
    static long parseDelayMilliseconds(std::string_view value);
    static MaiRetryWaitResult wait(long milliseconds, const std::atomic<bool>& cancel,
                                   const std::function<bool()>& hasPendingInput = {});
};
