#include "MaiRemoteToolEvents.h"
#include "../Conversation/MaiRemoteEvent.h"

#include <algorithm>
#include <deque>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

#include "json.hpp"

namespace {
using Json = nlohmann::json;
using Events = MaiRemoteToolEvents;
constexpr std::size_t kFrameBytes = 8192;
constexpr std::size_t kPartBytes = 5120;
constexpr std::size_t kEventBytes = 512 * 1024;
constexpr std::size_t kMaxParts = 128;
constexpr std::uint64_t kMaxSafeInteger = 9007199254740991ULL;
constexpr std::size_t kRememberedTransfers = 4096;

bool nonempty(const std::string& value, std::size_t maxBytes = 256) {
    return !value.empty() && value.size() <= maxBytes &&
        value.find_first_not_of(" \t\r\n") != std::string::npos;
}

bool validScope(const std::string& scope, const std::string& peer) {
    return nonempty(scope, 4096) && nonempty(peer);
}

std::string field(const Json& value, const char* name) {
    const auto found = value.find(name);
    return found != value.end() && found->is_string() ? found->get<std::string>() : std::string();
}

bool integer(const Json& value, const char* name, std::uint64_t* result) {
    const auto found = value.find(name);
    if (found == value.end() || !found->is_number_integer()) return false;
    if (found->is_number_unsigned()) {
        const auto number = found->get<std::uint64_t>();
        if (number > kMaxSafeInteger) return false;
        *result = number;
        return true;
    }
    const auto number = found->get<std::int64_t>();
    if (number < 0 || static_cast<std::uint64_t>(number) > kMaxSafeInteger) return false;
    *result = static_cast<std::uint64_t>(number);
    return true;
}

bool boolean(const Json& value, const char* name) {
    const auto found = value.find(name);
    return found != value.end() && found->is_boolean();
}

Json parseJson(const std::string& raw) {
    return Json::parse(raw, [](int depth, Json::parse_event_t, Json&) {
        if (depth > 64) throw std::runtime_error("JSON nesting exceeds protocol budget");
        return true;
    }, false);
}

// Keep the fast routing decision identical to processFrame, including JSON
// escaping, duplicate fields and the parser's depth limit.
bool otherNamespace(const Json& frame) {
    return frame.is_object() && field(frame, "namespace") != "multi-ai-code-tool";
}

bool toolType(const std::string& type) {
    static const std::vector<std::string> types{
        "commandExecution", "fileChange", "mcpToolCall", "dynamicToolCall", "webSearch",
        "imageGeneration", "collabAgentToolCall", "imageView", "sleep"};
    return std::find(types.begin(), types.end(), type) != types.end();
}

int base64Digit(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

// 标准、带padding的Base64；拒绝空白/别名/非零padding bits，避免同一part多种编码。
bool decodeBase64(const std::string& input, std::string* output) {
    if (input.empty() || input.size() % 4 || input.size() > ((kPartBytes + 2) / 3) * 4) return false;
    output->clear();
    output->reserve(input.size() / 4 * 3);
    for (std::size_t offset = 0; offset < input.size(); offset += 4) {
        const bool last = offset + 4 == input.size();
        const int a = base64Digit(static_cast<unsigned char>(input[offset]));
        const int b = base64Digit(static_cast<unsigned char>(input[offset + 1]));
        const bool pad2 = input[offset + 2] == '=';
        const bool pad3 = input[offset + 3] == '=';
        const int c = pad2 ? 0 : base64Digit(static_cast<unsigned char>(input[offset + 2]));
        const int d = pad3 ? 0 : base64Digit(static_cast<unsigned char>(input[offset + 3]));
        if (a < 0 || b < 0 || c < 0 || d < 0 || (pad2 && !pad3) ||
            ((pad2 || pad3) && !last) || (pad2 && (b & 15)) || (!pad2 && pad3 && (c & 3))) return false;
        output->push_back(static_cast<char>((a << 2) | (b >> 4)));
        if (!pad2) output->push_back(static_cast<char>((b << 4) | (c >> 2)));
        if (!pad3) output->push_back(static_cast<char>((c << 6) | d));
    }
    return !output->empty() && output->size() <= kPartBytes;
}

// 本地缓存保存原始分片字节；分片可以切开UTF-8标量，不能按文本重新编码。
std::string encodeBase64(const std::string& bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
    encoded.reserve((bytes.size() + 2) / 3 * 4);
    for (std::size_t at = 0; at < bytes.size(); at += 3) {
        const auto a = static_cast<unsigned char>(bytes[at]);
        const auto b = at + 1 < bytes.size() ? static_cast<unsigned char>(bytes[at + 1]) : 0;
        const auto c = at + 2 < bytes.size() ? static_cast<unsigned char>(bytes[at + 2]) : 0;
        encoded.push_back(alphabet[a >> 2]);
        encoded.push_back(alphabet[((a & 3) << 4) | (b >> 4)]);
        encoded.push_back(at + 1 < bytes.size() ? alphabet[((b & 15) << 2) | (c >> 6)] : '=');
        encoded.push_back(at + 2 < bytes.size() ? alphabet[c & 63] : '=');
    }
    return encoded;
}

bool pendingTimeValid(std::int64_t started, std::int64_t now, std::int64_t ttl) {
    return started >= 0 && started <= now && ttl > 0 && now - started < ttl;
}

std::size_t saturatingAdd(std::size_t left, std::size_t right) {
    return right > std::numeric_limits<std::size_t>::max() - left
        ? std::numeric_limits<std::size_t>::max() : left + right;
}

std::size_t pendingSnapshotByteLimit(const Events::Limits& limits) {
    // Base64最多扩展到4/3；余量覆盖JSON转义后的有界身份与128个分片槽。
    const auto transferOverhead = limits.maxPendingTransfers > std::numeric_limits<std::size_t>::max() / 10000
        ? std::numeric_limits<std::size_t>::max() : limits.maxPendingTransfers * 10000;
    return saturatingAdd(saturatingAdd(limits.maxPendingBytes, limits.maxPendingBytes / 2),
                         saturatingAdd(transferOverhead, 32768));
}

bool continuation(unsigned char value) { return (value & 0xc0) == 0x80; }

std::string prefixUtf8(const std::string& text, std::size_t bytes) {
    std::size_t end = std::min(bytes, text.size());
    while (end && end < text.size() && continuation(static_cast<unsigned char>(text[end]))) --end;
    return text.substr(0, end);
}

std::string limitedOutput(const std::string& text, std::size_t limit, bool* truncated) {
    if (text.size() <= limit) return text;
    *truncated = true;
    const std::string marker = "\n[output truncated]\n";
    if (limit <= marker.size() + 8) return prefixUtf8(text, limit);
    const auto prefixBytes = (limit - marker.size()) / 2;
    const auto suffixBytes = limit - marker.size() - prefixBytes;
    std::size_t suffixAt = text.size() - suffixBytes;
    while (suffixAt < text.size() && continuation(static_cast<unsigned char>(text[suffixAt]))) ++suffixAt;
    return prefixUtf8(text, prefixBytes) + marker + text.substr(suffixAt);
}

std::string title(const Json& item, const std::string& type) {
    std::string value = field(item, "command");
    if (value.empty()) {
        value = field(item, "tool");
        const std::string server = field(item, "server");
        if (!server.empty()) value = server + (value.empty() ? std::string() : ": " + value);
    }
    if (value.empty()) value = field(item, "query");
    if (value.empty()) value = field(item, "path");
    if (value.empty()) value = type;
    for (char& c : value) if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    return prefixUtf8(value, 512);
}

std::string jsonDisplay(const Json& value) {
    if (value.is_null()) return {};
    return value.is_string() ? value.get<std::string>() : value.dump(2);
}

// 返回上游实际提供的结果；不执行命令、不读取输出中的路径或远端资源。
std::optional<std::string> snapshotOutput(const Json& item) {
    for (const char* key : {"aggregatedOutput", "result", "contentItems", "results"}) {
        const auto found = item.find(key);
        if (found != item.end() && !found->is_null()) return jsonDisplay(*found);
    }
    return std::nullopt;
}

std::string phaseFor(const Json& item, const std::string& type) {
    const std::string status = field(item, "status");
    const auto success = item.find("success");
    const auto code = item.find("exitCode");
    const auto error = item.find("error");
    // Refused approval and interrupted execution have distinct meanings.
    if (status == "declined") return "declined";
    if (status == "canceled" || status == "cancelled" || status == "interrupted") return "canceled";
    if (status == "failed" || status == "error" ||
        (success != item.end() && success->is_boolean() && !success->get<bool>()) ||
        (code != item.end() && code->is_number_integer() && *code != 0) ||
        (error != item.end() && !error->is_null() && !(error->is_string() && error->get<std::string>().empty()))) {
        return "failed";
    }
    if (status == "completed" || status == "succeeded" || status == "success" || status == "done" ||
        (success != item.end() && success->is_boolean() && success->get<bool>())) return "completed";
    // 这几类上游条目没有status字段；生命周期本身就是其完成事实。
    if (status.empty() && (type == "webSearch" || type == "imageView" || type == "sleep")) return "completed";
    return "unknown";
}

std::string callKey(const std::string& scope, const std::string& peer, const Json& event) {
    return "tool-card:" + Json::array({scope, peer, field(event, "sessionId"), field(event, "threadId"),
                                        field(event, "turnId"), field(event, "itemId")}).dump();
}

bool validIdentity(const Json& value, const char* sessionName) {
    return nonempty(field(value, sessionName)) && nonempty(field(value, "threadId")) &&
        nonempty(field(value, "turnId")) && nonempty(field(value, "itemId")) && toolType(field(value, "toolType"));
}

Events::Result result(Events::Status status) { return {status, {}, std::nullopt, false}; }
} // namespace

struct MaiRemoteToolEvents::Impl {
    struct Transfer {
        std::string scope;
        std::string peer;
        std::string source;
        std::vector<std::optional<std::string>> parts;
        std::size_t bytes = 0;
        std::size_t received = 0;
        std::int64_t started = 0;
    };
    struct Card {
        std::string scope;
        std::string peer;
        Json value;
        std::size_t bytes = 0;
    };
    struct Seen {
        std::string scope;
        std::string peer;
        std::int64_t at = 0;
    };
    Limits limits;
    std::map<std::string, Transfer> pending;
    std::map<std::string, Card> cards;
    std::map<std::string, Seen> seen;
    std::deque<std::string> seenOrder;
    std::size_t pendingBytes = 0;
    std::size_t cardBytes = 0;

    explicit Impl(Limits value) : limits(value) {}

    void prune(std::int64_t now) {
        for (auto it = pending.begin(); it != pending.end();) {
            if (now >= it->second.started && now - it->second.started >= limits.transferTtlMs) {
                pendingBytes -= it->second.bytes;
                it = pending.erase(it);
            } else ++it;
        }
        while (!seenOrder.empty()) {
            const auto found = seen.find(seenOrder.front());
            if (found == seen.end()) seenOrder.pop_front();
            else if (now >= found->second.at && now - found->second.at >= limits.transferTtlMs) {
                seen.erase(found);
                seenOrder.pop_front();
            } else break;
        }
    }

    void remember(const std::string& key, const std::string& scope, const std::string& peer, std::int64_t now) {
        seen.emplace(key, Seen{scope, peer, now});
        seenOrder.push_back(key);
        while (seenOrder.size() > kRememberedTransfers) {
            seen.erase(seenOrder.front());
            seenOrder.pop_front();
        }
    }

    Result save(const std::string& key, const std::string& scope, const std::string& peer, Json value) {
        const auto found = cards.find(key);
        const bool isNew = found == cards.end();
        const std::size_t oldBytes = isNew ? 0 : found->second.bytes;
        const std::string serialized = value.dump();
        if ((isNew && limits.maxCards == 0) || serialized.size() > limits.maxCardBytes) {
            return result(Status::LimitExceeded);
        }
        // 本核心只是可恢复的显示窗口，持久卡片以宿主数据库为准。容量紧张时按
        // updatedAtMs淘汰最旧已结束记录，不能因历史工具累计而永久拒绝新调用；
        // 运行中记录和当前更新对象始终保留。先规划再提交，无法容纳时不破坏旧窗口。
        struct Eviction {
            std::string key;
            std::uint64_t updatedAt = 0;
            std::size_t bytes = 0;
        };
        std::size_t retainedCount = cards.size();
        std::size_t retainedBytes = cardBytes - oldBytes;
        const auto needsSpace = [&] {
            return (isNew && retainedCount >= limits.maxCards) ||
                   retainedBytes > limits.maxCardBytes - serialized.size();
        };
        std::vector<Eviction> candidates;
        if (needsSpace()) {
            for (const auto& entry : cards) {
                if (entry.first != key && entry.second.value.value("completed", false)) {
                    candidates.push_back({entry.first,
                        entry.second.value.at("updatedAtMs").get<std::uint64_t>(), entry.second.bytes});
                }
            }
            std::sort(candidates.begin(), candidates.end(), [](const Eviction& a, const Eviction& b) {
                return a.updatedAt < b.updatedAt || (a.updatedAt == b.updatedAt && a.key < b.key);
            });
        }
        std::size_t evicted = 0;
        while (needsSpace() && evicted < candidates.size()) {
            --retainedCount;
            retainedBytes -= candidates[evicted++].bytes;
        }
        if (needsSpace()) return result(Status::LimitExceeded);
        for (std::size_t index = 0; index < evicted; ++index) {
            cardBytes -= candidates[index].bytes;
            cards.erase(candidates[index].key);
        }
        cardBytes = cardBytes - oldBytes + serialized.size();
        cards[key] = Card{scope, peer, std::move(value), serialized.size()};
        return {Status::Updated, key, serialized, isNew};
    }

    Result apply(const std::string& scope, const std::string& peer, const std::string& source,
                 const std::string& decoded, std::int64_t now) {
        if (decoded.empty() || decoded.size() > kEventBytes) return result(Status::Invalid);
        const Json event = parseJson(decoded);
        std::uint64_t sequence = 0, version = 0;
        if (!event.is_object() || !integer(event, "protocolVersion", &version) || version != 1 ||
            field(event, "provider") != "codex" || !validIdentity(event, "sessionId") ||
            field(event, "sessionId") != source || !nonempty(field(event, "messageId")) ||
            !integer(event, "sequence", &sequence)) return result(Status::Invalid);
        const auto kind = field(event, "kind");
        if (kind != "tool_started" && kind != "tool_output_delta" && kind != "tool_completed") return result(Status::Invalid);
        // Keep the provider's per-call sequence for details. The display
        // event is bound to this call and never supplies an execution handle.
        std::optional<MaiConversation::RemoteEvent> header;
        if (event.contains("conversation")) {
            header = MaiConversation::readRemoteHeader(event.at("conversation"));
            if (!header || header->sessionId!=source || header->turnId!=field(event,"turnId") ||
                header->id!=field(event,"itemId") || header->kind!=(kind=="tool_output_delta" ? "tool.delta":"tool"))
                return result(Status::Invalid);
        }
        std::uint64_t originalBytes = 0;
        const std::string type = field(event, "toolType");
        Json item;
        if (kind == "tool_output_delta") {
            if (!event.contains("delta") || !event["delta"].is_string() || event["delta"].get_ref<const std::string&>().empty() ||
                (field(event, "outputKind") != "output" && field(event, "outputKind") != "progress")) return result(Status::Invalid);
        } else {
            const auto found = event.find("item");
            if (found == event.end() || !found->is_object() || field(*found, "id") != field(event, "itemId") ||
                field(*found, "type") != type || !boolean(event, "truncated") ||
                !integer(event, "originalBytes", &originalBytes)) return result(Status::Invalid);
            item = *found;
        }
        for (const char* optional : {"replyId", "taskId"}) {
            if (event.contains(optional) && !nonempty(field(event, optional))) return result(Status::Invalid);
        }
        const auto key = callKey(scope, peer, event);
        const auto found = cards.find(key);
        const bool isNew = found == cards.end();
        if (!isNew && field(found->second.value, "toolType") != type) return result(Status::Invalid);
        if (!isNew && found->second.value.value("completed", false)) return result(Status::Ignored);
        if (!isNew && sequence <= found->second.value.at("sequence").get<std::uint64_t>()) return result(Status::Duplicate);
        Json value = isNew ? Json{
            {"schema", "multi-ai-code-tool-card"}, {"version", 1}, {"scopeKey", scope}, {"peerId", peer},
            {"sourceSessionId", source}, {"threadId", field(event, "threadId")}, {"turnId", field(event, "turnId")},
            {"itemId", field(event, "itemId")}, {"toolType", type}, {"item", Json{{"id", field(event, "itemId")}, {"type", type}}},
            {"output", ""}, {"phase", "running"}, {"running", true}, {"completed", false}, {"failed", false},
            {"createdAtMs", now}, {"incomplete", kind != "tool_started" || sequence != 0}, {"truncated", false},
            {"originalBytes", 0}, {"outputTruncated", false}
        } : found->second.value;
        const bool gap = isNew ? sequence != 0 : sequence != value.at("sequence").get<std::uint64_t>() + 1;
        value["incomplete"] = value.value("incomplete", false) || gap;
        value["sequence"] = sequence;
        value["messageId"] = field(event, "messageId");
        value["updatedAtMs"] = now;
        value["cardKey"] = key;
        for (const char* optional : {"replyId", "taskId"}) if (event.contains(optional)) value[optional] = event[optional];
        bool outputTruncated = false;
        if (kind == "tool_output_delta") {
            const auto combined = field(value, "output") + field(event, "delta");
            value["output"] = limitedOutput(combined, limits.maxOutputBytes, &outputTruncated);
            value["outputKind"] = field(event, "outputKind");
            value["outputTruncated"] = value.value("outputTruncated", false) || outputTruncated;
            value["incomplete"] = value.value("incomplete", false) || value["outputTruncated"].get<bool>();
        } else {
            value["item"] = item;
            value["truncated"] = event["truncated"];
            value["originalBytes"] = originalBytes;
            if (kind == "tool_completed") {
                if (auto output = snapshotOutput(item)) {
                    value["output"] = limitedOutput(*output, limits.maxOutputBytes, &outputTruncated);
                    value["outputTruncated"] = outputTruncated;
                }
                auto phase = phaseFor(item, type);
                if (header) {
                    const auto& state = header->state;
                    if (state=="declined" || state=="canceled" || state=="error" || state=="unknown" || state=="completed")
                        phase = state=="error" ? "failed" : state;
                    else return result(Status::Invalid);
                }
                value["phase"] = phase;
                value["running"] = false;
                value["completed"] = true;
                value["failed"] = phase == "failed";
                // 完整终态快照修复漏掉start/delta时的显示；截断终态不能冒充完整输出。
                value["incomplete"] = event["truncated"].get<bool>() ||
                    value.value("outputTruncated", false) ||
                    (!snapshotOutput(item) && value.value("incomplete", false));
            } else {
                value["incomplete"] = value.value("incomplete", false) || event["truncated"].get<bool>();
            }
        }
        value["title"] = title(value["item"], type);
        return save(key, scope, peer, std::move(value));
    }
};

MaiRemoteToolEvents::MaiRemoteToolEvents() : MaiRemoteToolEvents(Limits{}) {}
MaiRemoteToolEvents::MaiRemoteToolEvents(Limits limits) : impl_(std::make_unique<Impl>(limits)) {}
MaiRemoteToolEvents::~MaiRemoteToolEvents() = default;
MaiRemoteToolEvents::MaiRemoteToolEvents(MaiRemoteToolEvents&&) noexcept = default;
MaiRemoteToolEvents& MaiRemoteToolEvents::operator=(MaiRemoteToolEvents&&) noexcept = default;

bool MaiRemoteToolEvents::isNonToolFrame(const char* bytes, std::size_t length) noexcept {
    if (!bytes || length > kFrameBytes) return false;
    try {
        return otherNamespace(parseJson(std::string(bytes, length)));
    } catch (...) {
        return false;
    }
}

MaiRemoteToolEvents::Result MaiRemoteToolEvents::processFrame(
    const std::string& scope, const std::string& peer, const std::string& raw, std::int64_t now) {
    try {
        if (!validScope(scope, peer) || now < 0 || raw.size() > kFrameBytes) return result(Status::Invalid);
        const Json frame = parseJson(raw);
        if (!frame.is_object()) return result(Status::Invalid);
        if (otherNamespace(frame)) return result(Status::NotTool);
        std::uint64_t version = 0, index = 0, count = 0;
        if (!integer(frame, "version", &version) || version != 1 ||
            !integer(frame, "partIndex", &index) || !integer(frame, "partCount", &count) ||
            count == 0 || count > kMaxParts || index >= count ||
            !nonempty(field(frame, "transferId")) || !nonempty(field(frame, "sourceSessionId"))) return result(Status::Invalid);
        std::string bytes;
        if (!decodeBase64(field(frame, "data"), &bytes)) return result(Status::Invalid);
        impl_->prune(now);
        const auto source = field(frame, "sourceSessionId");
        const auto key = Json::array({scope, peer, source, field(frame, "transferId")}).dump();
        if (impl_->seen.count(key)) return result(Status::Duplicate);
        if (count == 1) {
            if (const auto old = impl_->pending.find(key); old != impl_->pending.end()) {
                impl_->pendingBytes -= old->second.bytes;
                impl_->pending.erase(old);
                return result(Status::Invalid);
            }
            auto applied = impl_->apply(scope, peer, source, bytes, now);
            if (applied.status != Status::Invalid && applied.status != Status::LimitExceeded) impl_->remember(key, scope, peer, now);
            return applied;
        }
        auto found = impl_->pending.find(key);
        if (found == impl_->pending.end()) {
            if (impl_->pending.size() >= impl_->limits.maxPendingTransfers) return result(Status::LimitExceeded);
            Impl::Transfer transfer{scope, peer, source, std::vector<std::optional<std::string>>(static_cast<std::size_t>(count)), 0, 0, now};
            found = impl_->pending.emplace(key, std::move(transfer)).first;
        }
        auto& transfer = found->second;
        if (transfer.parts.size() != count) {
            impl_->pendingBytes -= transfer.bytes;
            impl_->pending.erase(found);
            return result(Status::Invalid);
        }
        auto& part = transfer.parts[static_cast<std::size_t>(index)];
        if (part) {
            if (*part == bytes) return result(Status::Duplicate);
            impl_->pendingBytes -= transfer.bytes;
            impl_->pending.erase(found);
            return result(Status::Invalid);
        }
        if (transfer.bytes + bytes.size() > kEventBytes ||
            bytes.size() > impl_->limits.maxPendingBytes - std::min(impl_->limits.maxPendingBytes, impl_->pendingBytes)) {
            impl_->pendingBytes -= transfer.bytes;
            impl_->pending.erase(found);
            return result(Status::LimitExceeded);
        }
        transfer.bytes += bytes.size();
        impl_->pendingBytes += bytes.size();
        ++transfer.received;
        part = std::move(bytes);
        if (transfer.received != transfer.parts.size()) return result(Status::Partial);
        std::string decoded;
        decoded.reserve(transfer.bytes);
        for (const auto& chunk : transfer.parts) decoded += *chunk;
        impl_->pendingBytes -= transfer.bytes;
        impl_->pending.erase(found);
        auto applied = impl_->apply(scope, peer, source, decoded, now);
        if (applied.status != Status::Invalid && applied.status != Status::LimitExceeded) impl_->remember(key, scope, peer, now);
        return applied;
    } catch (...) {
        // JSON/UTF-8错误或资源异常不能把SDK回调变成异常退出，也不回退为Agent输入。
        return result(Status::Invalid);
    }
}

MaiRemoteToolEvents::Result MaiRemoteToolEvents::restoreCard(
    const std::string& scope, const std::string& peer, const std::string& raw) {
    try {
        if (!validScope(scope, peer) || raw.size() > 2 * kEventBytes) return result(Status::Invalid);
        Json value = parseJson(raw);
        std::uint64_t version = 0, sequence = 0, created = 0, updated = 0, original = 0;
        if (!value.is_object() || field(value, "schema") != "multi-ai-code-tool-card" ||
            !integer(value, "version", &version) || version != 1 || field(value, "scopeKey") != scope ||
            field(value, "peerId") != peer || !validIdentity(value, "sourceSessionId") ||
            !integer(value, "sequence", &sequence) || !integer(value, "createdAtMs", &created) ||
            !integer(value, "updatedAtMs", &updated) || !integer(value, "originalBytes", &original) ||
            !boolean(value, "running") || !boolean(value, "completed") || !boolean(value, "failed") ||
            !boolean(value, "incomplete") || !boolean(value, "truncated") ||
            (value.contains("outputTruncated") && !boolean(value, "outputTruncated")) ||
            !value.contains("item") || !value["item"].is_object() ||
            field(value["item"], "id") != field(value, "itemId") ||
            field(value["item"], "type") != field(value, "toolType") ||
            !value.contains("output") || !value["output"].is_string() ||
            field(value, "output").size() > impl_->limits.maxOutputBytes) return result(Status::Invalid);
        const auto phase = field(value, "phase");
        const bool running = value["running"].get<bool>();
        const bool completed = value["completed"].get<bool>();
        const bool failed = value["failed"].get<bool>();
        if ((phase == "running" && (!running || completed || failed)) ||
            (phase != "running" && (running || !completed || (failed != (phase == "failed")))) ||
            (phase != "running" && phase != "completed" && phase != "failed" && phase != "declined" && phase != "canceled" && phase != "unknown")) return result(Status::Invalid);
        Json identity = value;
        identity["sessionId"] = field(value, "sourceSessionId");
        const auto key = callKey(scope, peer, identity);
        if (field(value, "cardKey") != key) return result(Status::Invalid);
        const auto old = impl_->cards.find(key);
        if (old != impl_->cards.end()) {
            if (old->second.value.value("completed", false)) return result(Status::Ignored);
            if (sequence <= old->second.value.at("sequence").get<std::uint64_t>()) return result(Status::Duplicate);
        }
        value["title"] = title(value["item"], field(value, "toolType"));
        return impl_->save(key, scope, peer, std::move(value));
    } catch (...) { return result(Status::Invalid); }
}

std::string MaiRemoteToolEvents::exportPendingSnapshot(const std::string& scope, std::int64_t now) const {
    try {
        if (!nonempty(scope, 4096) || now < 0 || static_cast<std::uint64_t>(now) > kMaxSafeInteger) return {};
        Json transfers = Json::array();
        for (const auto& entry : impl_->pending) {
            const auto& transfer = entry.second;
            if (transfer.scope != scope || !pendingTimeValid(transfer.started, now, impl_->limits.transferTtlMs)) continue;
            const auto identity = parseJson(entry.first);
            if (!identity.is_array() || identity.size() != 4 || !identity[3].is_string()) return {};
            Json parts = Json::array();
            for (const auto& part : transfer.parts) {
                if (part) parts.push_back(encodeBase64(*part));
                else parts.push_back(nullptr);
            }
            transfers.push_back({{"peerId", transfer.peer}, {"sourceSessionId", transfer.source},
                {"transferId", identity[3]}, {"startedMs", transfer.started}, {"parts", std::move(parts)}});
        }
        return Json{{"schema", "maichat-remote-tool-pending"}, {"version", 1},
            {"trustedScope", scope}, {"transfers", std::move(transfers)}}.dump();
    } catch (...) { return {}; }
}

bool MaiRemoteToolEvents::restorePendingSnapshot(
    const std::string& scope, const std::string& raw, std::int64_t now) {
    try {
        if (!nonempty(scope, 4096) || now < 0 || static_cast<std::uint64_t>(now) > kMaxSafeInteger ||
            raw.size() > pendingSnapshotByteLimit(impl_->limits)) return false;
        const auto snapshot = parseJson(raw);
        std::uint64_t version = 0;
        const auto transfers = snapshot.find("transfers");
        if (!snapshot.is_object() || field(snapshot, "schema") != "maichat-remote-tool-pending" ||
            !integer(snapshot, "version", &version) || version != 1 || field(snapshot, "trustedScope") != scope ||
            transfers == snapshot.end() || !transfers->is_array() ||
            transfers->size() > impl_->limits.maxPendingTransfers) return false;

        // 临时核心只验证不完整传输，所有存在的分片必须返回Partial；完整集合不能借恢复
        // 路径绕过普通事件归并/持久化。开始时间保留原值，重启不能延长片段TTL。
        MaiRemoteToolEvents validated(impl_->limits);
        for (const auto& transfer : *transfers) {
            std::uint64_t started = 0;
            const auto parts = transfer.find("parts");
            const auto peer = field(transfer, "peerId");
            const auto source = field(transfer, "sourceSessionId");
            const auto transferId = field(transfer, "transferId");
            if (!transfer.is_object() || !validScope(scope, peer) || !nonempty(source) || !nonempty(transferId) ||
                !integer(transfer, "startedMs", &started) ||
                !pendingTimeValid(static_cast<std::int64_t>(started), now, impl_->limits.transferTtlMs) ||
                parts == transfer.end() || !parts->is_array() || parts->size() < 2 || parts->size() > kMaxParts) return false;
            std::size_t received = 0;
            for (std::size_t index = 0; index < parts->size(); ++index) {
                const auto& part = (*parts)[index];
                if (part.is_null()) continue;
                if (!part.is_string()) return false;
                const Json frame{{"namespace", "multi-ai-code-tool"}, {"version", 1},
                    {"sourceSessionId", source}, {"transferId", transferId},
                    {"partIndex", index}, {"partCount", parts->size()}, {"data", part}};
                if (validated.processFrame(scope, peer, frame.dump(), static_cast<std::int64_t>(started)).status != Status::Partial)
                    return false;
                ++received;
            }
            if (!received || received == parts->size()) return false;
        }
        // 同一transfer重复声明（即便各声明互补）不构成规范快照。
        if (validated.impl_->pending.size() != transfers->size() || validated.cardCount()) return false;

        auto pending = impl_->pending;
        for (auto it = pending.begin(); it != pending.end();) {
            if (it->second.scope == scope && !pendingTimeValid(it->second.started, now, impl_->limits.transferTtlMs))
                it = pending.erase(it);
            else ++it;
        }
        for (const auto& entry : validated.impl_->pending) {
            const auto seen = impl_->seen.find(entry.first);
            if (seen != impl_->seen.end() && pendingTimeValid(seen->second.at, now, impl_->limits.transferTtlMs)) continue;
            const auto existing = pending.find(entry.first);
            if (existing == pending.end()) {
                pending.emplace(entry.first, entry.second);
                continue;
            }
            auto& merged = existing->second;
            const auto& incoming = entry.second;
            if (merged.parts.size() != incoming.parts.size()) return false;
            for (std::size_t index = 0; index < merged.parts.size(); ++index) {
                const auto& part = incoming.parts[index];
                if (!part) continue;
                if (merged.parts[index]) {
                    if (*merged.parts[index] != *part) return false;
                } else {
                    merged.parts[index] = *part;
                    merged.bytes += part->size();
                    ++merged.received;
                }
            }
            if (merged.received == merged.parts.size() || merged.bytes > kEventBytes) return false;
            merged.started = std::min(merged.started, incoming.started);
        }
        std::size_t bytes = 0;
        if (pending.size() > impl_->limits.maxPendingTransfers) return false;
        for (const auto& entry : pending) {
            if (entry.second.bytes > impl_->limits.maxPendingBytes - std::min(bytes, impl_->limits.maxPendingBytes)) return false;
            bytes += entry.second.bytes;
        }
        impl_->pending.swap(pending);
        impl_->pendingBytes = bytes;
        return true;
    } catch (...) { return false; }
}

void MaiRemoteToolEvents::clear() {
    impl_->pending.clear(); impl_->cards.clear(); impl_->seen.clear(); impl_->seenOrder.clear();
    impl_->pendingBytes = 0; impl_->cardBytes = 0;
}

void MaiRemoteToolEvents::clearScope(const std::string& scope) { clearPeer(scope, {}); }

void MaiRemoteToolEvents::clearPeer(const std::string& scope, const std::string& peer) {
    for (auto it = impl_->pending.begin(); it != impl_->pending.end();) {
        if (it->second.scope == scope && (peer.empty() || it->second.peer == peer)) {
            impl_->pendingBytes -= it->second.bytes; it = impl_->pending.erase(it);
        } else ++it;
    }
    for (auto it = impl_->cards.begin(); it != impl_->cards.end();) {
        if (it->second.scope == scope && (peer.empty() || it->second.peer == peer)) {
            impl_->cardBytes -= it->second.bytes; it = impl_->cards.erase(it);
        } else ++it;
    }
    for (auto it = impl_->seen.begin(); it != impl_->seen.end();) {
        if (it->second.scope == scope && (peer.empty() || it->second.peer == peer)) it = impl_->seen.erase(it);
        else ++it;
    }
    impl_->seenOrder.erase(std::remove_if(impl_->seenOrder.begin(), impl_->seenOrder.end(),
        [this](const std::string& key) { return !impl_->seen.count(key); }), impl_->seenOrder.end());
}

std::size_t MaiRemoteToolEvents::pendingTransferCount() const { return impl_->pending.size(); }
std::size_t MaiRemoteToolEvents::cardCount() const { return impl_->cards.size(); }

std::size_t MaiRemoteToolEvents::cardByteCount() const { return impl_->cardBytes; }
