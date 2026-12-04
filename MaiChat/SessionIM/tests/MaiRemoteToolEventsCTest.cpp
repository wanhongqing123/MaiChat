#include "MaiRemoteToolEvents.h"
#include "MaiRemoteToolEventsC.h"

#include <cstdint>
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
const std::string source = "remote-session";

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

Json event(const std::string& kind, std::uint64_t sequence) {
    Json value{{"protocolVersion", 1}, {"provider", "codex"}, {"sessionId", source},
        {"kind", kind}, {"messageId", "remote-message-" + std::to_string(sequence)},
        {"threadId", "thread"}, {"turnId", "turn"}, {"itemId", "call"},
        {"toolType", "commandExecution"}, {"sequence", sequence}};
    if (kind == "tool_output_delta") {
        value["delta"] = "progress\n";
        value["outputKind"] = "output";
    } else {
        value["truncated"] = false;
        value["originalBytes"] = 100;
        value["item"] = {{"id", "call"}, {"type", "commandExecution"}, {"command", "fixture task"},
            {"status", kind == "tool_started" ? "inProgress" : "completed"},
            {"aggregatedOutput", kind == "tool_started" ? Json(nullptr) : Json("finished\n")},
            {"exitCode", kind == "tool_started" ? Json(nullptr) : Json(0)}};
    }
    return value;
}

std::vector<Json> framesFor(const std::string& raw, const std::string& transfer, std::size_t chunk = 5120) {
    const std::size_t count = (raw.size() + chunk - 1) / chunk;
    std::vector<Json> frames;
    for (std::size_t index = 0; index < count; ++index) {
        frames.push_back({{"namespace", "multi-ai-code-tool"}, {"version", 1},
            {"transferId", transfer}, {"sourceSessionId", source}, {"partIndex", index},
            {"partCount", count}, {"data", base64(raw.substr(index * chunk, chunk))}});
    }
    return frames;
}

class Bridge final {
public:
    Bridge() : handle_(maiRemoteToolEventsCreate()) { CHECK(handle_); }
    ~Bridge() { maiRemoteToolEventsDestroy(handle_); }
    Bridge(const Bridge&) = delete;
    Bridge& operator=(const Bridge&) = delete;

    Json request(const Json& request) {
        const auto raw = request.dump();
        char* response = maiRemoteToolEventsRequest(handle_, raw.c_str());
        CHECK(response);
        const std::string copied(response);
        maiRemoteToolEventsFree(response);
        const auto decoded = Json::parse(copied);
        CHECK(decoded.is_object() && decoded["status"].is_string());
        CHECK(decoded["cardKey"].is_string() && decoded["isNewCard"].is_boolean());
        return decoded;
    }

    Json process(const Json& frame, std::int64_t now = 1000,
                 const std::string& owner = scope, const std::string& sender = peer) {
        return request({{"op", "process"}, {"scopeKey", owner}, {"peerId", sender},
            {"frameJson", frame.dump()}, {"nowMs", now}});
    }

private:
    void* handle_;
};

Json deliver(Bridge& bridge, const Json& value, const std::string& transfer, std::int64_t now = 1000) {
    Json result;
    for (const auto& frame : framesFor(value.dump(), transfer)) result = bridge.process(frame, now);
    return result;
}

Core::Result deliver(Core& core, const Json& value, const std::string& transfer,
                     const std::string& owner = scope, const std::string& sender = peer) {
    Core::Result result;
    for (const auto& frame : framesFor(value.dump(), transfer))
        result = core.processFrame(owner, sender, frame.dump(), 1000);
    return result;
}

Json exportSnapshot(Bridge& bridge, std::int64_t now = 1000) {
    const auto response = bridge.request({{"op", "export_pending"}, {"scopeKey", scope}, {"nowMs", now}});
    CHECK(response["status"] == "updated" && response["snapshotJson"].is_string());
    return Json::parse(response["snapshotJson"].get<std::string>());
}

void bridgeKeepsLifecycleAndCanonicalRestoreSemantics() {
    Bridge bridge;
    const auto started = deliver(bridge, event("tool_started", 0), "start");
    CHECK(started["status"] == "updated" && started["isNewCard"] == true);
    const auto first = Json::parse(started.at("cardJson").get<std::string>());
    CHECK(first["schema"] == "multi-ai-code-tool-card" && first["running"] == true);
    const auto progress = deliver(bridge, event("tool_output_delta", 2), "progress");
    CHECK(progress["status"] == "updated" && progress["cardKey"] == started["cardKey"]);
    CHECK(progress["isNewCard"] == false);
    CHECK(deliver(bridge, event("tool_output_delta", 1), "reversed")["status"] == "duplicate");
    CHECK(deliver(bridge, event("tool_output_delta", 2), "progress")["status"] == "duplicate");
    auto completed = event("tool_completed", 3);
    completed["item"]["status"] = "failed";
    completed["item"]["exitCode"] = 7;
    const auto terminal = deliver(bridge, completed, "terminal");
    const auto final = Json::parse(terminal.at("cardJson").get<std::string>());
    CHECK(terminal["status"] == "updated" && final["failed"] == true && final["completed"] == true);
    CHECK(final["output"] == "finished\n");
    CHECK(deliver(bridge, event("tool_output_delta", 4), "late")["status"] == "ignored");

    Bridge restored;
    const auto restore = restored.request({{"op", "restore"}, {"scopeKey", scope}, {"peerId", peer},
        {"cardJson", terminal.at("cardJson")}});
    CHECK(restore["status"] == "updated" && restore["cardKey"] == terminal["cardKey"]);
    CHECK(deliver(restored, event("tool_started", 5), "later-start")["status"] == "ignored");
    auto foreign = framesFor(event("tool_started", 0).dump(), "foreign")[0];
    foreign["namespace"] = "another-protocol";
    CHECK(restored.process(foreign)["status"] == "not_tool");
}

void bridgeRestartsPartsSplitInsideUtf8ExactlyOnce() {
    Bridge original;
    auto value = event("tool_completed", 0);
    // Keep the intentional scalar split within the protocol's 128-part budget.
    value["aPadding"] = std::string(500, 'p');
    value["item"]["aggregatedOutput"] = std::string("\xF0\x9F\x98\x80") + std::string(6500, 'x');
    const auto raw = value.dump();
    const auto split = raw.find("\xF0\x9F\x98\x80") + 1;
    CHECK(split > 1 && split <= 5120);
    const auto frames = framesFor(raw, "utf8-restart", split);
    CHECK(frames.size() > 2);
    for (std::size_t index = frames.size(); --index > 0;)
        CHECK(original.process(frames[index])["status"] == "partial");
    const auto snapshot = exportSnapshot(original);
    CHECK(snapshot["trustedScope"] == scope && snapshot["transfers"].size() == 1);
    CHECK(snapshot["transfers"][0]["parts"][0].is_null());

    Bridge restarted;
    const auto restored = restarted.request({{"op", "restore_pending"}, {"scopeKey", scope},
        {"snapshotJson", snapshot.dump()}, {"nowMs", 1100}});
    CHECK(restored["status"] == "updated" && restored["restored"] == true);
    CHECK(!restored.contains("cardJson"));
    CHECK(restarted.process(frames.back(), 1101)["status"] == "duplicate");
    const auto completed = restarted.process(frames[0], 1102);
    CHECK(completed["status"] == "updated" && completed["isNewCard"] == true);
    const auto card = Json::parse(completed.at("cardJson").get<std::string>());
    CHECK(card["output"] == value["item"]["aggregatedOutput"] && card["incomplete"] == false);
    CHECK(restarted.process(frames[0], 1103)["status"] == "duplicate");
    CHECK(exportSnapshot(restarted, 1104)["transfers"].empty());
    // A stale cache cannot revive a transfer already remembered as complete.
    CHECK(restarted.request({{"op", "restore_pending"}, {"scopeKey", scope},
        {"snapshotJson", snapshot.dump()}, {"nowMs", 1105}})["restored"] == true);
    CHECK(exportSnapshot(restarted, 1105)["transfers"].empty());
}

void pendingExportFiltersExpiredFutureAndForeignScopes() {
    Core::Limits limits;
    limits.transferTtlMs = 100;
    Core core(limits);
    const auto frame = framesFor(event("tool_started", 0).dump(), "scope-pending", 100)[0];
    CHECK(core.processFrame(scope, peer, frame.dump(), 1000).status == Status::Partial);
    CHECK(core.processFrame("other-owner", peer, frame.dump(), 1000).status == Status::Partial);
    CHECK(Json::parse(core.exportPendingSnapshot(scope, 1099))["transfers"].size() == 1);
    CHECK(Json::parse(core.exportPendingSnapshot(scope, 1100))["transfers"].empty());
    CHECK(Json::parse(core.exportPendingSnapshot(scope, 999))["transfers"].empty());
    CHECK(core.pendingTransferCount() == 2);
    CHECK(core.exportPendingSnapshot(scope, -1).empty());
    CHECK(core.exportPendingSnapshot(scope, 9007199254740992LL).empty());
    Core restored(limits);
    const auto snapshot = core.exportPendingSnapshot(scope, 1050);
    CHECK(!restored.restorePendingSnapshot(scope, snapshot, -1));
    CHECK(!restored.restorePendingSnapshot(scope, snapshot, 9007199254740992LL));
    CHECK(!restored.restorePendingSnapshot(scope, snapshot, 1100));
    CHECK(restored.pendingTransferCount() == 0 && restored.cardCount() == 0);
    CHECK(restored.restorePendingSnapshot(scope, snapshot, 1099));
    CHECK(restored.pendingTransferCount() == 1);
    CHECK(Json::parse(restored.exportPendingSnapshot(scope, 1100))["transfers"].empty());
}

void malformedSnapshotsLeaveEveryExistingStateUntouched() {
    Core core;
    const auto terminal = deliver(core, event("tool_completed", 0), "terminal");
    CHECK(terminal.status == Status::Updated);
    const auto oldFrames = framesFor(event("tool_started", 0).dump(), "old-pending", 100);
    CHECK(core.processFrame(scope, peer, oldFrames[0].dump(), 1000).status == Status::Partial);
    CHECK(core.processFrame("other-owner", peer, oldFrames[0].dump(), 1000).status == Status::Partial);
    Core donor;
    const auto incoming = framesFor(event("tool_started", 0).dump(), "new-pending", 100);
    CHECK(donor.processFrame(scope, "new-peer", incoming[0].dump(), 1000).status == Status::Partial);
    const auto valid = Json::parse(donor.exportPendingSnapshot(scope, 1001));
    const auto before = core.exportPendingSnapshot(scope, 1001);
    const auto otherBefore = core.exportPendingSnapshot("other-owner", 1001);
    const auto cardBytes = core.cardByteCount();
    std::vector<Json> invalid;
    for (const auto& pair : std::vector<std::pair<const char*, Json>>{
        {"schema", "other-schema"}, {"version", 2}, {"trustedScope", "other-owner"},
        {"transfers", Json::object()}}) {
        auto broken = valid;
        broken[pair.first] = pair.second;
        invalid.push_back(std::move(broken));
    }
    for (const auto& pair : std::vector<std::pair<const char*, Json>>{
        {"peerId", " "}, {"sourceSessionId", ""}, {"transferId", ""}, {"startedMs", -1},
        {"startedMs", 1002}, {"startedMs", 9007199254740992ULL},
        {"parts", Json::array()}, {"parts", Json::array({nullptr, nullptr})},
        {"parts", Json::array({"Zg=="})}, {"parts", Json::array({"Zh==", nullptr})}}) {
        auto broken = valid;
        broken["transfers"][0][pair.first] = pair.second;
        invalid.push_back(std::move(broken));
    }
    auto full = valid;
    full["transfers"][0]["parts"] = Json::array();
    for (const auto& frame : incoming) full["transfers"][0]["parts"].push_back(frame["data"]);
    invalid.push_back(full);
    // A cache must not replace an already received byte range or reinterpret its indices.
    auto conflictingPart = valid;
    conflictingPart["transfers"][0]["peerId"] = peer;
    conflictingPart["transfers"][0]["transferId"] = "old-pending";
    conflictingPart["transfers"][0]["parts"][0] = base64("different bytes");
    invalid.push_back(std::move(conflictingPart));
    auto changedPartCount = valid;
    changedPartCount["transfers"][0]["peerId"] = peer;
    changedPartCount["transfers"][0]["transferId"] = "old-pending";
    changedPartCount["transfers"][0]["parts"].push_back(nullptr);
    invalid.push_back(std::move(changedPartCount));
    auto lateFailure = valid;
    auto brokenTransfer = valid["transfers"][0];
    brokenTransfer["transferId"] = "broken-second-transfer";
    brokenTransfer["parts"][0] = "bad base64";
    lateFailure["transfers"].push_back(std::move(brokenTransfer));
    invalid.push_back(std::move(lateFailure));
    for (const auto& broken : invalid) {
        CHECK(!core.restorePendingSnapshot(scope, broken.dump(), 1001));
        CHECK(core.exportPendingSnapshot(scope, 1001) == before);
        CHECK(core.exportPendingSnapshot("other-owner", 1001) == otherBefore);
        CHECK(core.pendingTransferCount() == 2 && core.cardCount() == 1 && core.cardByteCount() == cardBytes);
        CHECK(deliver(core, event("tool_completed", 0), "terminal").status == Status::Duplicate);
    }
    CHECK(!core.restorePendingSnapshot(scope, "{broken", 1001));
    CHECK(core.restorePendingSnapshot(scope, valid.dump(), 1001));
    CHECK(core.pendingTransferCount() == 3 && core.cardCount() == 1 && core.cardByteCount() == cardBytes);
    CHECK(core.exportPendingSnapshot("other-owner", 1001) == otherBefore);
}

void pendingMergeNeverPublishesCardsOrDiscardsExistingFragments() {
    const auto frames = framesFor(event("tool_started", 0).dump(), "merge", 100);
    CHECK(frames.size() > 2);
    Core core;
    CHECK(core.processFrame(scope, peer, frames[0].dump(), 1000).status == Status::Partial);
    Core donor;
    CHECK(donor.processFrame(scope, peer, frames[1].dump(), 1000).status == Status::Partial);
    CHECK(core.restorePendingSnapshot(scope, donor.exportPendingSnapshot(scope, 1001), 1001));
    CHECK(core.pendingTransferCount() == 1 && core.cardCount() == 0);
    CHECK(core.processFrame(scope, peer, frames[0].dump(), 1002).status == Status::Duplicate);
    CHECK(core.processFrame(scope, peer, frames[1].dump(), 1002).status == Status::Duplicate);
    Core allRemaining;
    for (std::size_t index = 1; index < frames.size(); ++index)
        CHECK(allRemaining.processFrame(scope, peer, frames[index].dump(), 1000).status == Status::Partial);
    const auto before = core.exportPendingSnapshot(scope, 1002);
    CHECK(!core.restorePendingSnapshot(scope, allRemaining.exportPendingSnapshot(scope, 1002), 1002));
    CHECK(core.exportPendingSnapshot(scope, 1002) == before && core.cardCount() == 0);
    Core::Result update;
    for (std::size_t index = 2; index < frames.size(); ++index)
        update = core.processFrame(scope, peer, frames[index].dump(), 1003);
    CHECK(update.status == Status::Updated && core.pendingTransferCount() == 0 && core.cardCount() == 1);
}

void snapshotBudgetsIncludeOtherScopesAndFailAtomically() {
    const auto initial = framesFor(event("tool_started", 0).dump(), "original", 100)[0];
    Core donor;
    for (const std::string transfer : {"one", "two"}) {
        auto frame = initial;
        frame["transferId"] = transfer;
        CHECK(donor.processFrame(scope, peer, frame.dump(), 1000).status == Status::Partial);
    }
    const auto snapshot = donor.exportPendingSnapshot(scope, 1001);
    for (const bool countBudget : {true, false}) {
        Core::Limits limits;
        limits.maxPendingTransfers = countBudget ? 2 : 10;
        limits.maxPendingBytes = countBudget ? 4096 : 250;
        Core limited(limits);
        CHECK(limited.processFrame(scope, peer, initial.dump(), 1000).status == Status::Partial);
        CHECK(limited.processFrame("other-owner", peer, initial.dump(), 1000).status == Status::Partial);
        const auto before = limited.exportPendingSnapshot(scope, 1001);
        const auto otherBefore = limited.exportPendingSnapshot("other-owner", 1001);
        CHECK(!limited.restorePendingSnapshot(scope, snapshot, 1001));
        CHECK(limited.pendingTransferCount() == 2 && limited.cardCount() == 0);
        CHECK(limited.exportPendingSnapshot(scope, 1001) == before);
        CHECK(limited.exportPendingSnapshot("other-owner", 1001) == otherBefore);
    }
}

void bridgeClearAndMalformedRequestsDoNotCrossScopes() {
    Bridge bridge;
    const auto frame = framesFor(event("tool_started", 0).dump(), "pending", 100)[0];
    CHECK(bridge.process(frame)["status"] == "partial");
    CHECK(bridge.process(frame, 1000, scope, "other-peer")["status"] == "partial");
    CHECK(bridge.process(frame, 1000, "other-owner", peer)["status"] == "partial");
    CHECK(deliver(bridge, event("tool_completed", 0), "terminal")["status"] == "updated");
    CHECK(bridge.request({{"op", "clear_peer"}, {"scopeKey", scope}, {"peerId", peer}})["status"] == "updated");
    const auto remaining = exportSnapshot(bridge);
    CHECK(remaining["transfers"].size() == 1 && remaining["transfers"][0]["peerId"] == "other-peer");
    CHECK(deliver(bridge, event("tool_started", 0), "terminal")["status"] == "updated");
    CHECK(bridge.request({{"op", "clear"}, {"scopeKey", scope}})["status"] == "updated");
    CHECK(exportSnapshot(bridge)["transfers"].empty());
    const auto foreign = bridge.request({{"op", "export_pending"}, {"scopeKey", "other-owner"}, {"nowMs", 1000}});
    CHECK(foreign["status"] == "updated");
    CHECK(Json::parse(foreign.at("snapshotJson").get<std::string>())["transfers"].size() == 1);
    CHECK(bridge.request({{"op", "clear"}})["status"] == "updated");
    CHECK(exportSnapshot(bridge)["transfers"].empty());
    const auto clearedForeign = bridge.request({{"op", "export_pending"}, {"scopeKey", "other-owner"}, {"nowMs", 1000}});
    CHECK(Json::parse(clearedForeign.at("snapshotJson").get<std::string>())["transfers"].empty());

    for (const Json request : {Json::object(), Json::array(), Json{{"op", "unknown"}},
        Json{{"op", "process"}, {"scopeKey", scope}, {"peerId", peer}, {"frameJson", frame}, {"nowMs", 1000}},
        Json{{"op", "process"}, {"scopeKey", scope}, {"peerId", peer}, {"frameJson", frame.dump()}, {"nowMs", -1}},
        Json{{"op", "process"}, {"scopeKey", scope}, {"peerId", peer}, {"frameJson", frame.dump()}, {"nowMs", 9007199254740992ULL}},
        Json{{"op", "clear_peer"}, {"scopeKey", scope}},
        Json{{"op", "restore_pending"}, {"scopeKey", scope}, {"snapshotJson", "broken"}, {"nowMs", 1000}}}) {
        const auto response = bridge.request(request);
        CHECK(response["status"] == "invalid");
        CHECK(!response.contains("cardJson"));
        if (request.is_object() && request.value("op", "") == "restore_pending")
            CHECK(response["restored"] == false);
    }
    char* invalidHandle = maiRemoteToolEventsRequest(nullptr, "{}");
    CHECK(invalidHandle);
    CHECK(Json::parse(invalidHandle)["status"] == "invalid");
    maiRemoteToolEventsFree(invalidHandle);
    void* handle = maiRemoteToolEventsCreate();
    CHECK(handle);
    for (const char* raw : {static_cast<const char*>(nullptr), "{broken"}) {
        char* response = maiRemoteToolEventsRequest(handle, raw);
        CHECK(response);
        CHECK(Json::parse(response)["status"] == "invalid");
        maiRemoteToolEventsFree(response);
    }
    maiRemoteToolEventsDestroy(handle);
    maiRemoteToolEventsDestroy(nullptr);
    maiRemoteToolEventsFree(nullptr);
}
} // namespace

int main() {
    try {
        bridgeKeepsLifecycleAndCanonicalRestoreSemantics();
        bridgeRestartsPartsSplitInsideUtf8ExactlyOnce();
        pendingExportFiltersExpiredFutureAndForeignScopes();
        malformedSnapshotsLeaveEveryExistingStateUntouched();
        pendingMergeNeverPublishesCardsOrDiscardsExistingFragments();
        snapshotBudgetsIncludeOtherScopesAndFailAtomically();
        bridgeClearAndMalformedRequestsDoNotCrossScopes();
        std::cout << "MaiRemoteToolEventsC: 7 cases passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
