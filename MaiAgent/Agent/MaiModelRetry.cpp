// 文件作用：统一直接模型调用与 Agent 恢复的退避、等待和取消语义。
#include "MaiModelRetry.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <limits>
#include <random>
#include <string>
#include <thread>

#include <curl/curl.h>
#include <json.hpp>

#include "MaiModelClient.h"

namespace {

std::uint64_t retrySeed() noexcept {
    try {
        std::random_device device;
        return (static_cast<std::uint64_t>(device()) << 32) ^ device();
    } catch (...) {
        // Timing jitter has no identity/authentication role. An unavailable
        // entropy source must not turn a recoverable model error into fatal.
        static std::atomic<std::uint64_t> sequence{0};
        const auto clock = std::chrono::steady_clock::now().time_since_epoch().count();
        return static_cast<std::uint64_t>(clock) ^
               ((sequence.fetch_add(1, std::memory_order_relaxed) + 1) *
                UINT64_C(0x9e3779b97f4a7c15));
    }
}

double retryUnitSample() noexcept {
    try {
        // Like the existing ID helpers, use one standard engine per thread;
        // unlike their security-independent seed path, recovery catches failure.
        static thread_local std::mt19937_64 generator(retrySeed());
        // Chromium's unit-interval conversion uses the same 53 mantissa bits.
        return static_cast<double>(generator() >> 11) * 0x1.0p-53;
    } catch (...) {
        return 0.5;
    }
}

bool validJitterRatio(double ratio) noexcept {
    return std::isfinite(ratio) && ratio >= 0 && ratio <= 1;
}

}  // namespace

bool MaiModelRetry::isTransient(long status, bool transportRetryable, std::string_view body) {
    if (status >= 400 && status < 500 && status != 408 && status != 429) return false;
    if (status == 429) {
        const auto parsed = nlohmann::json::parse(body, nullptr, false);
        if (parsed.is_object()) {
            const auto error = parsed.value("error", nlohmann::json{});
            if (error.is_object()) {
                for (const char* key : {"code", "type"}) {
                    const auto found = error.find(key);
                    if (found != error.end() && found->is_string()) {
                        const auto value = found->get<std::string>();
                        if (value == "insufficient_quota" ||
                            value == "billing_hard_limit_reached" || value == "budget_exhausted")
                            return false;
                    }
                }
            }
        }
    }
    return transportRetryable || status == 408 || status == 429 || status >= 500;
}

bool MaiModelRetry::isContextLengthCode(std::string_view code) {
    return code == "context_length_exceeded" || code == "context_window_exceeded";
}
bool MaiModelRetry::isContextLengthError(std::string_view body) {
    const auto parsed = nlohmann::json::parse(body, nullptr, false);
    if (!parsed.is_object()) return false;
    const auto error = parsed.value("error", nlohmann::json{});
    if (!error.is_object()) return false;
    const auto code = error.value("code", nlohmann::json{});
    return code.is_string() && isContextLengthCode(code.get_ref<const std::string&>());
}

bool MaiModelRetry::isTransientProviderCode(std::string_view code, long retryAfterMs) {
    if (code == "server_is_overloaded") return retryAfterMs >= 0;
    return code == "server_error" || code == "rate_limit_exceeded" || code == "overloaded_error";
}

MaiError MaiModelRetry::advise(MaiError error, const MaiModelConfig& config, bool sawOutput,
                               long retryAfterMs, bool connectionWaitAllowed) {
    const bool waitForConnection =
        connectionWaitAllowed && config.waitForConnection && config.maxRetries > 0 && !sawOutput;
    return error.withRetryAdvice(
        {std::max(0, config.maxRetries),
         waitForConnection ? std::max(0L, config.connectionRetryInitialDelayMs)
                           : config.retryInitialDelayMs,
         retryAfterMs, sawOutput, waitForConnection,
         waitForConnection ? std::clamp(config.connectionRetryMaximumDelayMs, 0L, 60000L) : 60000L,
         waitForConnection ? 0.0 : 0.1});
}

std::optional<MaiModelRetryAttempt> MaiModelRetry::nextAttempt(const MaiRetryAdvice& advice,
                                                               MaiModelRetryState& state) {
    if (advice.maxRetries <= 0) return std::nullopt;
    if (advice.waitForConnection && !advice.sawOutput) {
        const long delay = delayMilliseconds(advice, state.connectionRetries);
        if (state.connectionRetries < std::numeric_limits<int>::max()) ++state.connectionRetries;
        return MaiModelRetryAttempt{state.connectionRetries, 0, delay, true};
    }
    if (state.retryLimit < 0) state.retryLimit = advice.maxRetries;
    state.retryLimit = std::min(state.retryLimit, advice.maxRetries);
    if (state.retries >= state.retryLimit) return std::nullopt;
    const long delay = delayMilliseconds(advice, state.retries);
    return MaiModelRetryAttempt{++state.retries, state.retryLimit, delay, false};
}

long MaiModelRetry::delayMilliseconds(const MaiRetryAdvice& advice, int retryIndex) noexcept {
    const double sample =
        validJitterRatio(advice.jitterRatio) && advice.jitterRatio > 0 ? retryUnitSample() : 0.5;
    return delayMilliseconds(advice, retryIndex, sample);
}

long MaiModelRetry::delayMilliseconds(const MaiRetryAdvice& advice, int retryIndex,
                                      double unitSample) noexcept {
    const long maximumDelay = std::clamp(advice.maximumDelayMs, 0L, 60000L);
    long delay = std::clamp(advice.initialDelayMs, 0L, maximumDelay);
    for (int index = 0; index < retryIndex && delay > 0 && delay < maximumDelay; ++index)
        delay = std::min(maximumDelay, delay * 2);
    const double ratio = validJitterRatio(advice.jitterRatio) ? advice.jitterRatio : 0;
    if (!std::isfinite(unitSample) || unitSample < 0 || unitSample > 1) unitSample = 0.5;
    const double jittered = static_cast<double>(delay) * (1.0 + ratio * (2.0 * unitSample - 1.0));
    delay = static_cast<long>(std::clamp(jittered, 0.0, static_cast<double>(maximumDelay)));
    // Retry-After is a minimum deadline, even when it exceeds the local cap.
    return std::max(delay, advice.retryAfterMs);
}

long MaiModelRetry::parseDelayMilliseconds(std::string_view value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) return -1;
    value = value.substr(first, value.find_last_not_of(" \t\r\n") - first + 1);
    if (std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        long seconds = 0;
        for (char c : value) {
            if (seconds > (86400 - (c - '0')) / 10) return -1;
            seconds = seconds * 10 + (c - '0');
        }
        return seconds * 1000;
    }
    // 日期只接受标准 GMT 形式，避免日期解析器把符号/小数解释成相对日期。
    if (value.size() != 29 || value.substr(value.size() - 3) != "GMT") return -1;
    const std::string text(value);
    const auto deadline = curl_getdate(text.c_str(), nullptr);
    if (deadline < 0) return -1;
    const auto seconds = std::max(std::difftime(deadline, std::time(nullptr)), 0.0);
    return seconds <= 86400 ? static_cast<long>(seconds * 1000) : -1;
}

MaiRetryWaitResult MaiModelRetry::wait(long milliseconds, const std::atomic<bool>& cancel,
                                       const std::function<bool()>& hasPendingInput) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(0L, milliseconds));
    for (;;) {
        if (cancel.load(std::memory_order_relaxed)) return MaiRetryWaitResult::Canceled;
        if (hasPendingInput && hasPendingInput()) return MaiRetryWaitResult::InputPending;
        // 向上取整剩余毫秒，不能因截断小数而早于服务方截止时间返回 Ready。
        const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(
                                   deadline - std::chrono::steady_clock::now())
                                   .count();
        if (remaining <= 0) return MaiRetryWaitResult::Ready;
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min<long long>(10, remaining)));
    }
}
