#include "MaiRemoteToolEvents.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "json.hpp"

using Json = nlohmann::json;
using Core = MaiRemoteToolEvents;
using Status = Core::Status;
#define CHECK(value) do { if (!(value)) throw std::runtime_error(std::string(__func__) + ": " #value); } while (false)

namespace {
const std::string scope = "[123,\"owner\"]";
const std::string peer = "peer";
const std::string source = "codex-session";

std::string base64(const std::string& bytes) {
    constexpr char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string encoded;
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

Json event(const std::string& kind, std::uint64_t sequence, const std::string& type = "commandExecution") {
    Json value{{"protocolVersion", 1}, {"provider", "codex"}, {"sessionId", source},
        {"kind", kind}, {"messageId", "codex-im-" + std::to_string(sequence)},
        {"threadId", "thread"}, {"turnId", "turn"}, {"itemId", "call"}, {"toolType", type},
        {"sequence", sequence}, {"replyId", "reply"}, {"taskId", "task"}};
    if (kind == "tool_output_delta") {
        value["delta"] = "partial\n";
        value["outputKind"] = "output";
    } else {
        value["truncated"] = false;
        value["originalBytes"] = 180;
        value["item"] = {{"id", "call"}, {"type", type}, {"command", "python3 - <<'PY'"},
            {"cwd", "/tmp"}, {"status", kind == "tool_started" ? "inProgress" : "completed"},
            {"aggregatedOutput", kind == "tool_started" ? Json(nullptr) : Json("finished\n")},
            {"exitCode", kind == "tool_started" ? Json(nullptr) : Json(0)}, {"durationMs", 42}};
    }
    return value;
}

std::vector<Json> framesFor(const std::string& raw, const std::string& transfer,
                            const std::string& session = source, std::size_t chunk = 5120) {
    const std::size_t count = (raw.size() + chunk - 1) / chunk;
    std::vector<Json> frames;
    for (std::size_t i = 0; i < count; ++i) frames.push_back({{"namespace", "multi-ai-code-tool"},
        {"version", 1}, {"transferId", transfer}, {"sourceSessionId", session},
        {"partIndex", i}, {"partCount", count}, {"data", base64(raw.substr(i * chunk, chunk))}});
    return frames;
}

Core::Result deliver(Core& core, const Json& value, const std::string& transfer,
                     const std::string& owner = scope, const std::string& sender = peer,
                     std::int64_t now = 1000) {
    Core::Result result;
    for (const auto& frame : framesFor(value.dump(), transfer, value.value("sessionId", source))) {
        result = core.processFrame(owner, sender, frame.dump(), now);
        CHECK(result.status == Status::Partial || result.status == Status::Updated ||
              result.status == Status::Duplicate || result.status == Status::Ignored);
    }
    return result;
}

Json card(const Core::Result& result) {
    CHECK(result.status == Status::Updated && result.cardJson);
    return Json::parse(*result.cardJson);
}

void shellLifecycleIsOneCardWithAuthoritativeFailedResult() {
    Core core;
    auto started = deliver(core, event("tool_started", 0), "start");
    auto first = card(started);
    CHECK(started.isNewCard && first["running"] && !first["completed"] && !first["failed"]);
    CHECK(first["title"] == "python3 - <<'PY'");
    auto output = event("tool_output_delta", 1);
    output["delta"] = "中文😀\n";
    auto update = deliver(core, output, "output");
    CHECK(!update.isNewCard && update.cardKey == started.cardKey);
    CHECK(card(update)["output"] == "中文😀\n");
    CHECK(deliver(core, output, "new-transfer-same-sequence").status == Status::Duplicate);
    auto finished = event("tool_completed", 4);
    finished["item"]["status"] = "failed";
    finished["item"]["exitCode"] = 7;
    finished["item"]["aggregatedOutput"] = "prefix\n中文😀\nsuffix\n";
    auto final = card(deliver(core, finished, "finished"));
    CHECK(final["failed"] && final["completed"] && !final["running"]);
    CHECK(final["phase"] == "failed" && final["item"]["exitCode"] == 7);
    CHECK(final["output"] == finished["item"]["aggregatedOutput"] && !final["incomplete"]);
    CHECK(deliver(core, event("tool_output_delta", 5), "late-output").status == Status::Ignored);
    CHECK(deliver(core, event("tool_started", 6), "late-start").status == Status::Ignored);
    CHECK(core.cardCount() == 1);
}

void partsCanArriveOutOfOrderAcrossUtf8Boundaries() {
    Core core;
    Json complete = event("tool_completed", 3);
    std::string text;
    for (int i = 0; i < 2300; ++i) text += "中文😀";
    complete["item"]["aggregatedOutput"] = text;
    auto frames = framesFor(complete.dump(), "unicode");
    CHECK(frames.size() > 2);
    for (std::size_t index = frames.size(); index-- > 0;) {
        auto result = core.processFrame(scope, peer, frames[index].dump(), 1000);
        if (index) {
            CHECK(result.status == Status::Partial);
            CHECK(core.processFrame(scope, peer, frames[index].dump(), 1001).status == Status::Duplicate);
        } else {
            const auto value = card(result);
            CHECK(value["output"] == text && value["phase"] == "completed" && !value["incomplete"]);
        }
    }
    CHECK(core.pendingTransferCount() == 0 && core.cardCount() == 1);
    CHECK(core.processFrame(scope, peer, frames.front().dump(), 1002).status == Status::Duplicate);
}

void transferPartsNeverCrossAccountsPeersOrSourceSessions() {
    Core core;
    auto complete = event("tool_completed", 0);
    complete["item"]["aggregatedOutput"] = std::string(6000, 'a');
    const auto frames = framesFor(complete.dump(), "same-transfer");
    CHECK(frames.size() == 2);
    CHECK(core.processFrame(scope, peer, frames[0].dump(), 1).status == Status::Partial);
    CHECK(core.processFrame("other-owner", peer, frames[1].dump(), 1).status == Status::Partial);
    CHECK(core.processFrame(scope, "other-peer", frames[1].dump(), 1).status == Status::Partial);
    auto otherSource = frames[1]; otherSource["sourceSessionId"] = "other-session";
    CHECK(core.processFrame(scope, peer, otherSource.dump(), 1).status == Status::Partial);
    CHECK(core.cardCount() == 0 && core.pendingTransferCount() == 4);
    CHECK(core.processFrame(scope, peer, frames[1].dump(), 2).status == Status::Updated);
    CHECK(core.cardCount() == 1);
    core.clearPeer(scope, peer);
    CHECK(core.cardCount() == 0 && core.pendingTransferCount() == 2);
    core.clearScope(scope);
    CHECK(core.pendingTransferCount() == 1);
    core.clear(); CHECK(core.pendingTransferCount() == 0);
}

void inconsistentPartsAndSourceIdentitiesAreRejected() {
    Core core;
    auto raw = event("tool_started", 0).dump();
    auto frames = framesFor(raw, "changed", source, 100);
    CHECK(core.processFrame(scope, peer, frames[0].dump(), 1).status == Status::Partial);
    auto corrupt = frames[0]; corrupt["data"] = base64("different");
    CHECK(core.processFrame(scope, peer, corrupt.dump(), 1).status == Status::Invalid);
    CHECK(core.pendingTransferCount() == 0);
    CHECK(core.processFrame(scope, peer, frames[0].dump(), 1).status == Status::Partial);
    auto countChange = frames[0]; countChange["partCount"] = 1;
    CHECK(core.processFrame(scope, peer, countChange.dump(), 1).status == Status::Invalid);
    CHECK(core.pendingTransferCount() == 0);
    auto wrongSource = framesFor(raw, "wrong-source", "different-session");
    CHECK(core.processFrame(scope, peer, wrongSource[0].dump(), 1).status == Status::Invalid);
    auto wrongType = event("tool_completed", 1); wrongType["item"]["type"] = "mcpToolCall";
    CHECK(core.processFrame(scope, peer, framesFor(wrongType.dump(), "wrong-type")[0].dump(), 1).status == Status::Invalid);
    deliver(core, event("tool_started", 0), "valid");
    auto changeType = event("tool_output_delta", 1, "mcpToolCall");
    CHECK(core.processFrame(scope, peer, framesFor(changeType.dump(), "changed-type")[0].dump(), 1).status == Status::Invalid);
}

void strictBase64EnvelopeAndVersionValidation() {
    Core core;
    auto base = framesFor(event("tool_started", 0).dump(), "invalid")[0];
    std::vector<Json> invalid;
    for (const auto& pair : std::vector<std::pair<const char*, Json>>{
        {"version", 2}, {"partCount", 0}, {"partCount", 129}, {"partIndex", -1},
        {"partIndex", 1}, {"transferId", " "}, {"sourceSessionId", ""}, {"data", "Zg= "},
        {"data", "Zh=="}, {"data", "Zm9="}, {"data", ""}, {"data", "_w=="}}) {
        auto item = base; item[pair.first] = pair.second; invalid.push_back(item);
    }
    for (const auto& value : invalid) CHECK(core.processFrame(scope, peer, value.dump(), 1).status == Status::Invalid);
    auto foreign = base; foreign["namespace"] = "another-protocol";
    CHECK(core.processFrame(scope, peer, foreign.dump(), 1).status == Status::NotTool);
    CHECK(core.processFrame(scope, peer, std::string(8193, 'x'), 1).status == Status::Invalid);
    CHECK(core.processFrame("", peer, base.dump(), 1).status == Status::Invalid);
    auto value = event("tool_started", 0); value["protocolVersion"] = 2;
    CHECK(core.processFrame(scope, peer, framesFor(value.dump(), "event-version")[0].dump(), 1).status == Status::Invalid);
    value = event("tool_started", 0); value["sequence"] = 9007199254740992ULL;
    CHECK(core.processFrame(scope, peer, framesFor(value.dump(), "unsafe-integer")[0].dump(), 1).status == Status::Invalid);
    std::string nested(80, '['); nested += '0'; nested.append(80, ']');
    CHECK(core.processFrame(scope, peer, framesFor(nested, "depth")[0].dump(), 1).status == Status::Invalid);
    CHECK(core.cardCount() == 0);
}

void resourceLimitsAndTtlDoNotPartiallyPublishCards() {
    Core::Limits limits; limits.maxPendingTransfers = 1; limits.maxPendingBytes = 1000;
    limits.transferTtlMs = 100; limits.maxCards = 1;
    Core core(limits);
    auto pieces = framesFor(event("tool_started", 0).dump(), "first", source, 100);
    CHECK(core.processFrame(scope, peer, pieces[0].dump(), 1000).status == Status::Partial);
    auto next = pieces[0]; next["transferId"] = "second";
    CHECK(core.processFrame(scope, peer, next.dump(), 1001).status == Status::LimitExceeded);
    CHECK(core.processFrame(scope, peer, next.dump(), 1100).status == Status::Partial);
    CHECK(core.pendingTransferCount() == 1 && core.cardCount() == 0);
    core.clear();
    deliver(core, event("tool_started", 0), "active");
    auto different = event("tool_completed", 0); different["itemId"] = "different"; different["item"]["id"] = "different";
    CHECK(core.processFrame(scope, peer, framesFor(different.dump(), "second-card")[0].dump(), 1200).status == Status::LimitExceeded);
    CHECK(core.cardCount() == 1);
    limits.maxCards = 10; limits.maxPendingBytes = 50;
    Core bytes(limits);
    CHECK(bytes.processFrame(scope, peer, pieces[0].dump(), 1).status == Status::LimitExceeded);
    CHECK(bytes.pendingTransferCount() == 0);
}


void completedCardsRotateWithinCountAndByteBudgetsWithoutEvictingActiveCalls() {
    const auto identified = [](const std::string& id, const std::string& kind) {
        auto value = event(kind, 0);
        value["itemId"] = id;
        if (value.contains("item")) value["item"]["id"] = id;
        return value;
    };
    Core::Limits limits; limits.maxCards = 2;
    Core core(limits);
    auto a = deliver(core, identified("a", "tool_completed"), "a-final", scope, peer, 1000);
    auto b = deliver(core, identified("b", "tool_completed"), "b-final", scope, peer, 2000);
    CHECK(a.isNewCard && b.isNewCard && core.cardCount() == 2);
    auto c = deliver(core, identified("c", "tool_started"), "c-start", scope, peer, 3000);
    CHECK(c.status == Status::Updated && c.isNewCard && core.cardCount() == 2);
    CHECK(core.cardByteCount() <= limits.maxCardBytes);
    // b较新，必须仍有完成屏障；a才是被淘汰的记录。
    auto lateB = identified("b", "tool_output_delta"); lateB["sequence"] = 1;
    CHECK(deliver(core, lateB, "b-late").status == Status::Ignored);
    CHECK(core.restoreCard(scope, peer, *a.cardJson).status == Status::Updated);
    auto activeC = identified("c", "tool_output_delta"); activeC["sequence"] = 1;
    CHECK(!deliver(core, activeC, "c-output").isNewCard);
    CHECK(core.cardCount() == 2);

    Core active(limits);
    deliver(active, identified("a", "tool_started"), "active-a");
    deliver(active, identified("b", "tool_started"), "active-b");
    const auto blocked = framesFor(identified("c", "tool_started").dump(), "active-c")[0];
    CHECK(active.processFrame(scope, peer, blocked.dump(), 3000).status == Status::LimitExceeded);
    CHECK(active.cardCount() == 2);
    auto activeA = identified("a", "tool_output_delta"); activeA["sequence"] = 1;
    CHECK(!deliver(active, activeA, "still-active-a").isNewCard);

    // 字节预算先于数量预算触发时也应轮换旧完成卡，而不是突破上限或拒绝所有后续调用。
    Core sample;
    const auto one = deliver(sample, identified("a", "tool_completed"), "sample", scope, peer, 1000);
    limits.maxCards = 100;
    limits.maxCardBytes = one.cardJson->size() * 2 + 16;
    Core bytes(limits);
    deliver(bytes, identified("a", "tool_completed"), "bytes-a", scope, peer, 1000);
    deliver(bytes, identified("b", "tool_completed"), "bytes-b", scope, peer, 2000);
    CHECK(bytes.cardCount() == 2 && bytes.cardByteCount() <= limits.maxCardBytes);
    CHECK(deliver(bytes, identified("c", "tool_completed"), "bytes-c", scope, peer, 3000).status == Status::Updated);
    CHECK(bytes.cardCount() == 2 && bytes.cardByteCount() <= limits.maxCardBytes);
    // 单条根本不能容纳时，规划不能先删旧卡再失败。
    auto huge = identified("d", "tool_completed"); huge["item"]["aggregatedOutput"] = std::string(2000, 'x');
    const auto before = bytes.cardByteCount();
    CHECK(bytes.processFrame(scope, peer, framesFor(huge.dump(), "huge")[0].dump(), 4000).status == Status::LimitExceeded);
    CHECK(bytes.cardCount() == 2 && bytes.cardByteCount() == before);
}

void truncationAndMissingSnapshotsStayVisible() {
    Core::Limits limits; limits.maxOutputBytes = 128;
    Core core(limits);
    auto delta = event("tool_output_delta", 3); delta["delta"] = std::string(300, 'x');
    auto partial = card(deliver(core, delta, "delta-first"));
    CHECK(partial["incomplete"] && partial["outputTruncated"] && partial["output"].get<std::string>().size() <= 128);
    auto complete = event("tool_completed", 4); complete["truncated"] = true;
    complete["item"]["aggregatedOutput"] = nullptr;
    CHECK(card(deliver(core, complete, "truncated-complete"))["incomplete"]);
    Core clean;
    auto onlyFinal = card(deliver(clean, event("tool_completed", 30), "only-final"));
    CHECK(!onlyFinal["incomplete"] && onlyFinal["phase"] == "completed");
    Core unknown;
    auto weird = event("tool_completed", 0); weird["item"]["status"] = "future-status";
    CHECK(card(deliver(unknown, weird, "unknown"))["phase"] == "unknown");
}

void allToolCategoriesKeepTheirOriginalItems() {
    for (const std::string type : {"commandExecution", "fileChange", "mcpToolCall", "dynamicToolCall",
            "webSearch", "imageGeneration", "collabAgentToolCall", "imageView", "sleep"}) {
        Core core; auto complete = event("tool_completed", 0, type);
        complete["item"]["arguments"] = Json{{"query", "中文"}, {"nested", Json{{"number", 42}}}};
        complete["item"]["result"] = Json{{"content", Json::array({Json{{"type", "text"}, {"text", "42"}}})}};
        auto value = card(deliver(core, complete, type));
        CHECK(value["item"] == complete["item"] && value["toolType"] == type);
    }
}

void restoredCanonicalCardsKeepIdentityAndCompletionBarrier() {
    Core first; auto original = deliver(first, event("tool_completed", 3), "complete");
    Core restored; auto result = restored.restoreCard(scope, peer, *original.cardJson);
    CHECK(result.status == Status::Updated && result.isNewCard && result.cardKey == original.cardKey);
    CHECK(restored.restoreCard("other-owner", peer, *original.cardJson).status == Status::Invalid);
    CHECK(restored.restoreCard(scope, "other-peer", *original.cardJson).status == Status::Invalid);
    CHECK(deliver(restored, event("tool_started", 4), "restart-start").status == Status::Ignored);
    CHECK(deliver(restored, event("tool_output_delta", 5), "restart-output").status == Status::Ignored);
    auto corrupt = Json::parse(*original.cardJson); corrupt["cardKey"] = "another-key";
    CHECK(restored.restoreCard(scope, peer, corrupt.dump()).status == Status::Invalid);
    Core names;
    auto one = event("tool_completed", 0); one["itemId"] = "a:b"; one["item"]["id"] = "a:b";
    auto two = one; two["itemId"] = "b"; two["item"]["id"] = "b"; two["turnId"] = "turn:a";
    CHECK(deliver(names, one, "one").cardKey != deliver(names, two, "two").cardKey);
}

Json fixture() {
    Json value = event("tool_completed", 3);
    value["item"]["status"] = "failed"; value["item"]["exitCode"] = 7;
    value["item"]["aggregatedOutput"] = "中文😀\nfixture output\n";
    return Json{{"scopeKey", scope}, {"peerId", peer}, {"event", value},
        {"frames", framesFor(value.dump(), "cross-language-fixture", source, 100)}};
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--fixtures") {
        std::cout << fixture().dump(2) << '\n'; return 0;
    }
    try {
        // 跨语言测试入口：读取TS编码后的同一组frame，运行真实共用核心再输出规范卡片。
        if (argc == 2 && std::string(argv[1]) == "--process-fixture") {
            Json input; std::cin >> input;
            Core core;
            Core::Result update;
            std::int64_t now = 1000;
            for (const auto& frame : input.at("frames")) {
                update = core.processFrame(input.at("scopeKey").get<std::string>(),
                    input.at("peerId").get<std::string>(), frame.dump(), now++);
                CHECK(update.status == Status::Partial || update.status == Status::Updated ||
                      update.status == Status::Duplicate || update.status == Status::Ignored);
            }
            CHECK(update.status == Status::Updated && update.cardJson);
            std::cout << Json{{"status", "updated"}, {"cardKey", update.cardKey},
                {"card", Json::parse(*update.cardJson)}}.dump() << '\n';
            return 0;
        }
        shellLifecycleIsOneCardWithAuthoritativeFailedResult();
        partsCanArriveOutOfOrderAcrossUtf8Boundaries();
        transferPartsNeverCrossAccountsPeersOrSourceSessions();
        inconsistentPartsAndSourceIdentitiesAreRejected();
        strictBase64EnvelopeAndVersionValidation();
        resourceLimitsAndTtlDoNotPartiallyPublishCards();
        completedCardsRotateWithinCountAndByteBudgetsWithoutEvictingActiveCalls();
        truncationAndMissingSnapshotsStayVisible();
        allToolCategoriesKeepTheirOriginalItems();
        restoredCanonicalCardsKeepIdentityAndCompletionBarrier();
        std::cout << "MaiRemoteToolEvents: 10 cases passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; return 1;
    }
}
