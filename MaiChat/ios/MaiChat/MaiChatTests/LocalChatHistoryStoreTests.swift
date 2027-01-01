// 文件作用：验证 IM 本地历史数据库的写入、读取、迁移和去重行为。
// 验证本地消息写入、分页、搜索和迁移后的读取结果。
// 覆盖账号隔离、中断恢复以及分页边界与记录数量。
import XCTest
@testable import MaiChatCore
import SQLite3

final class LocalChatHistoryStoreTests: XCTestCase {
    private func ownedToolFrames(kind: String = "tool_started", sequence: Int = 0,
                                 call: String = "owned-call", transfer: String = "owned-transfer",
                                 output: String = "Owned output", parts: Int = 1) throws -> [String] {
        var event: [String: Any] = ["protocolVersion": 1, "provider": "codex", "sessionId": "owned-source",
            "threadId": "owned-thread", "turnId": "owned-turn", "itemId": call,
            "messageId": "owned-event-\(call)-\(sequence)", "toolType": "commandExecution",
            "kind": kind, "sequence": sequence]
        if kind == "tool_output_delta" {
            event["delta"] = output
            event["outputKind"] = "output"
        } else {
            event["truncated"] = false
            event["originalBytes"] = 0
            event["item"] = ["id": call, "type": "commandExecution", "command": "Owned command",
                "status": kind == "tool_started" ? "inProgress" : "completed",
                "aggregatedOutput": kind == "tool_started" ? NSNull() : output as Any,
                "exitCode": kind == "tool_started" ? NSNull() : 0 as Any]
        }
        let bytes = try JSONSerialization.data(withJSONObject: event, options: .sortedKeys)
        let chunk = (bytes.count + parts - 1) / parts
        return try (0..<parts).map { index in
            let begin = min(index * chunk, bytes.count), end = min((index + 1) * chunk, bytes.count)
            let frame: [String: Any] = ["namespace": "multi-ai-code-tool", "version": 1,
                "transferId": transfer, "sourceSessionId": "owned-source", "partIndex": index,
                "partCount": parts, "data": bytes.subdata(in: begin..<end).base64EncodedString()]
            return String(decoding: try JSONSerialization.data(withJSONObject: frame), as: UTF8.self)
        }
    }

    private func ingestOwnedTool(_ frame: String, into store: LocalChatHistoryStore,
                                  owner: String = "ios-master", peer: String = "target",
                                  remoteID: String? = "owned-sdk-frame", nowMs: Int64? = nil)
        throws -> LocalChatToolFrameResult {
        try store.ingestToolFrame(frameJSON: frame, peerUserID: peer, remoteID: remoteID,
            createdAt: Date(timeIntervalSince1970: 100),
            nowMs: nowMs ?? Int64((Date().timeIntervalSince1970 * 1000).rounded()),
            sdkAppID: 1_600_148_979, ownerUserID: owner)
    }

    // An unrelated SDK custom object must not acquire a writer or invalidate
    // a partial transfer, even when another connection holds BEGIN IMMEDIATE.
    func testActivityBypassesToolWriterWhileBusy() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let frames = try ownedToolFrames(parts: 2)
        XCTAssertEqual(try ingestOwnedTool(frames[0], into: store).status, "partial")
        var db: OpaquePointer?
        XCTAssertEqual(sqlite3_open(root.appendingPathComponent("messages.sqlite3").path, &db), SQLITE_OK)
        defer { sqlite3_close(db) }
        XCTAssertEqual(sqlite3_exec(db, "BEGIN IMMEDIATE", nil, nil, nil), SQLITE_OK)
        for _ in 0..<32 {
            let result = try ingestOwnedTool(#"{"namespace":"owned-activity"}"#, into: store)
            XCTAssertEqual(result.status, "not_tool")
            XCTAssertFalse(result.applied || result.inserted)
        }
        XCTAssertEqual(sqlite3_exec(db, "ROLLBACK", nil, nil, nil), SQLITE_OK)
        XCTAssertTrue(try ingestOwnedTool(frames[1], into: store).inserted)
    }

    func testOnlyConfirmedOtherCustomObjectsBypassTheReducer() throws {
        XCTAssertTrue(LocalChatHistoryStore.isNonToolFrame(#"{"namespace":"multi-ai-code-activity"}"#))
        XCTAssertFalse(LocalChatHistoryStore.isNonToolFrame(try ownedToolFrames()[0]))
        XCTAssertFalse(LocalChatHistoryStore.isNonToolFrame(#"{"namespace":"multi-ai-code-\u0074ool"}"#))
        XCTAssertFalse(LocalChatHistoryStore.isNonToolFrame("not JSON"))
        XCTAssertFalse(LocalChatHistoryStore.isNonToolFrame("[]"))
        XCTAssertFalse(LocalChatHistoryStore.isNonToolFrame("{}" + String(repeating: " ", count: 8192)))
    }

    func testLateMultipartDeltaAfterRestartCannotReopenCompletedCard() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let finish = try ownedToolFrames(kind: "tool_completed", sequence: 2, output: "closed")[0]
        let stored = try ingestOwnedTool(finish, into: LocalChatHistoryStore(baseDirectoryURL: root))
        let late = try ownedToolFrames(kind: "tool_output_delta", sequence: 3, transfer: "late", parts: 2)
        XCTAssertEqual(try ingestOwnedTool(late[0], into: LocalChatHistoryStore(baseDirectoryURL: root)).status, "partial")
        let reopened = LocalChatHistoryStore(baseDirectoryURL: root)
        let ignored = try ingestOwnedTool(late[1], into: reopened)
        XCTAssertEqual(ignored.status, "ignored")
        XCTAssertFalse(ignored.applied || ignored.inserted)
        let page = try reopened.loadConversationPage(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                                                     peerUserID: "target", before: nil, limit: 20)
        XCTAssertEqual(page.messages.count, 1)
        XCTAssertEqual(page.messages.first?.id, stored.message?.id)
        XCTAssertEqual(page.messages.first?.toolCard?.output, "closed")
    }

    func testBackgroundToolWriterSurvivesBriefContention() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let writer = LocalChatHistoryStore(baseDirectoryURL: root).makePersistence()
        try await writer.prepareDatabase()
        let frame = try ownedToolFrames()[0]
        var db: OpaquePointer?
        XCTAssertEqual(sqlite3_open(root.appendingPathComponent("messages.sqlite3").path, &db), SQLITE_OK)
        defer { sqlite3_close(db) }
        XCTAssertEqual(sqlite3_exec(db, "BEGIN IMMEDIATE", nil, nil, nil), SQLITE_OK)
        async let received = writer.ingestToolFrame(frameJSON: frame, peerUserID: "target", remoteID: nil,
            createdAt: Date(), nowMs: 1200, sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        try await Task.sleep(for: .milliseconds(80))
        XCTAssertEqual(sqlite3_exec(db, "ROLLBACK", nil, nil, nil), SQLITE_OK)
        let result = try await received
        XCTAssertTrue(result.inserted && result.applied)
    }

    func testToolFrameUpdatesUseOneStableRowAndKeepTerminalSequenceAcrossRestart() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let start = try ownedToolFrames()[0]
        let first = try ingestOwnedTool(start, into: store)
        XCTAssertTrue(first.inserted && first.applied)
        let original = try XCTUnwrap(first.message)
        XCTAssertEqual(original.toolCard?.scopeKey, "[\"1600148979\",\"ios-master\"]")
        let duplicate = try ingestOwnedTool(start, into: store)
        XCTAssertFalse(duplicate.inserted || duplicate.applied)
        let updateFrame = try ownedToolFrames(kind: "tool_output_delta", sequence: 1, transfer: "owned-delta")[0]
        let restarted = LocalChatHistoryStore(baseDirectoryURL: root)
        let delta = try ingestOwnedTool(updateFrame, into: restarted, remoteID: "different-sdk-frame")
        XCTAssertFalse(delta.inserted)
        XCTAssertTrue(delta.applied)
        XCTAssertEqual(delta.message?.id, original.id)
        XCTAssertEqual(delta.message?.createdAt, original.createdAt)
        XCTAssertEqual(delta.message?.remoteID, original.remoteID)
        XCTAssertEqual(delta.message?.toolCard?.output, "Owned output")
        let finish = try ownedToolFrames(kind: "tool_completed", sequence: 2, transfer: "owned-finish", output: "Owned final")[0]
        let final = try ingestOwnedTool(finish, into: restarted)
        XCTAssertEqual(final.message?.id, original.id)
        XCTAssertTrue(final.message?.toolCard?.completed == true)
        let late = try ownedToolFrames(kind: "tool_output_delta", sequence: 3, transfer: "owned-late")[0]
        let ignored = try ingestOwnedTool(late, into: LocalChatHistoryStore(baseDirectoryURL: root))
        XCTAssertFalse(ignored.applied || ignored.inserted)
        var reopening = try XCTUnwrap(final.message)
        var stale = try XCTUnwrap(JSONSerialization.jsonObject(
            with: Data(XCTUnwrap(reopening.toolCard).canonicalJSON.utf8)) as? [String: Any])
        stale["sequence"] = 3; stale["phase"] = "running"; stale["running"] = true; stale["completed"] = false
        reopening.toolCard = RemoteIMToolCard(canonicalJSON: String(decoding:
            try JSONSerialization.data(withJSONObject: stale), as: UTF8.self))
        try persist([reopening], in: store)
        let page = try store.loadConversationPage(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                                                  peerUserID: "target", before: nil, limit: 20)
        XCTAssertEqual(page.messages.count, 1)
        XCTAssertEqual(page.messages[0].toolCard?.output, "Owned final")
        XCTAssertEqual(page.messages[0].toolCard?.lastSequence, 2)
    }

    func testToolFramePersistenceActorReturnsOnlyCommittedCanonicalRows() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let writer = LocalChatHistoryStore(baseDirectoryURL: root).makePersistence()
        let frames = try ownedToolFrames(parts: 2)
        let partial = try await writer.ingestToolFrame(frameJSON: frames[0], peerUserID: "target", remoteID: nil,
            createdAt: Date(timeIntervalSince1970: 100), nowMs: 1000, sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertNil(partial.message)
        XCTAssertFalse(partial.inserted || partial.applied)
        let complete = try await writer.ingestToolFrame(frameJSON: frames[1], peerUserID: "target", remoteID: nil,
            createdAt: Date(timeIntervalSince1970: 100), nowMs: 1100, sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertTrue(complete.inserted && complete.applied)
        XCTAssertNotNil(complete.message?.toolCard)
    }

    func testToolPendingFragmentsSurviveStoreReopenWithoutRenewingTTL() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let frames = try ownedToolFrames(parts: 2)
        let first = try ingestOwnedTool(frames[0], into: LocalChatHistoryStore(baseDirectoryURL: root), nowMs: 1000)
        XCTAssertEqual(first.status, "partial")
        XCTAssertNil(first.message)
        let complete = try ingestOwnedTool(frames[1], into: LocalChatHistoryStore(baseDirectoryURL: root), nowMs: 1100)
        XCTAssertTrue(complete.inserted && complete.applied)
        let expiredFrames = try ownedToolFrames(call: "owned-expired", transfer: "owned-expired-transfer", parts: 2)
        _ = try ingestOwnedTool(expiredFrames[0], into: LocalChatHistoryStore(baseDirectoryURL: root), nowMs: 2000)
        let expired = try ingestOwnedTool(expiredFrames[1], into: LocalChatHistoryStore(baseDirectoryURL: root), nowMs: 122_000)
        XCTAssertEqual(expired.status, "partial")
        XCTAssertFalse(expired.applied || expired.inserted)
    }

    func testToolCardAndPendingSnapshotRollbackTogetherAndReplayAfterDatabaseFailure() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let frames = try ownedToolFrames(parts: 2)
        _ = try ingestOwnedTool(frames[0], into: store)
        var handle: OpaquePointer?
        XCTAssertEqual(sqlite3_open(root.appendingPathComponent("messages.sqlite3").path, &handle), SQLITE_OK)
        let database = try XCTUnwrap(handle)
        defer { sqlite3_close(database) }
        try executeSQLite(database, sql: """
            CREATE TRIGGER owned_tool_failure BEFORE INSERT ON messages
            WHEN NEW.tool_card_json IS NOT NULL BEGIN SELECT RAISE(ABORT,'owned tool failure'); END;
            """)
        XCTAssertThrowsError(try ingestOwnedTool(frames[1], into: store))
        try executeSQLite(database, sql: "DROP TRIGGER owned_tool_failure")
        let repaired = try ingestOwnedTool(frames[1], into: store)
        XCTAssertTrue(repaired.inserted && repaired.applied)
        XCTAssertNotNil(repaired.message?.toolCard)
    }

    func testToolScopesStayIndependentAndWrongPeerCannotJoinAnotherPeersFragments() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let frames = try ownedToolFrames(parts: 2)
        _ = try ingestOwnedTool(frames[0], into: store)
        let otherOwner = try ingestOwnedTool(frames[1], into: store, owner: "other-owner")
        XCTAssertEqual(otherOwner.status, "partial")
        let otherPeer = try ingestOwnedTool(frames[1], into: store, peer: "other-peer")
        XCTAssertEqual(otherPeer.status, "partial")
        let complete = try ingestOwnedTool(frames[1], into: store)
        XCTAssertTrue(complete.inserted)
        XCTAssertEqual(complete.message?.toUserID, "ios-master")
        let selfPeer = try ingestOwnedTool(frames[0], into: store, peer: "ios-master")
        XCTAssertEqual(selfPeer.status, "invalid")
        for raw in ["ordinary custom data", "{}", "{\"namespace\":\"multi-ai-code-tool\"}"] {
            let rejected = try ingestOwnedTool(raw, into: store)
            XCTAssertFalse(rejected.inserted || rejected.applied)
            XCTAssertNil(rejected.message)
        }
    }

    func testToolMetadataCannotBeErasedByLegacyNilOrOlderSnapshotsAndCardKeyResolvesQuotes() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let first = try XCTUnwrap(ingestOwnedTool(ownedToolFrames()[0], into: store, remoteID: nil).message)
        let frame = try ownedToolFrames(kind: "tool_output_delta", sequence: 1, transfer: "owned-update")[0]
        let updated = try XCTUnwrap(ingestOwnedTool(frame, into: store).message)
        var legacy = first
        legacy.toolCard = nil
        legacy.text = "Owned legacy snapshot"
        try persist([legacy], in: store)
        try persist([first], in: store)
        let found = try store.message(remoteID: XCTUnwrap(updated.toolCard?.cardKey), sdkAppID: 1_600_148_979,
                                      ownerUserID: "ios-master", peerUserID: "target")
        XCTAssertEqual(found?.id, first.id)
        XCTAssertEqual(found?.toolCard?.lastSequence, 1)
        XCTAssertEqual(found?.toolCard?.output, "Owned output")
        XCTAssertNil(try store.message(remoteID: XCTUnwrap(updated.toolCard?.cardKey), sdkAppID: 1_600_148_979,
                                      ownerUserID: "other-owner", peerUserID: "target"))
    }

    func testToolRevisionReloadsOtherStoreUpdatesBeforeAppendingOutput() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let a = LocalChatHistoryStore(baseDirectoryURL: root), b = LocalChatHistoryStore(baseDirectoryURL: root)
        let first = try ingestOwnedTool(ownedToolFrames()[0], into: a)
        _ = try ingestOwnedTool(ownedToolFrames(kind: "tool_output_delta", sequence: 1, transfer: "owned-one", output: "one")[0], into: b)
        let second = try ingestOwnedTool(ownedToolFrames(kind: "tool_output_delta", sequence: 2, transfer: "owned-two", output: "two")[0], into: a)
        XCTAssertEqual(second.message?.id, first.message?.id)
        XCTAssertEqual(second.message?.toolCard?.output, "onetwo")
    }

    func testRemovingPeerAndPurgingAccountDoNotReviveCachedPendingFragments() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let a = try ownedToolFrames(call: "owned-a", transfer: "owned-a", parts: 2)
        let b = try ownedToolFrames(call: "owned-b", transfer: "owned-b", parts: 2)
        _ = try ingestOwnedTool(a[0], into: store)
        _ = try ingestOwnedTool(b[0], into: store, peer: "other-peer")
        _ = try store.applyMutations([.removeConversation(peerUserID: "target", sdkAppID: 1_600_148_979, ownerUserID: "ios-master")])
        XCTAssertFalse(try ingestOwnedTool(a[1], into: store).applied)
        XCTAssertTrue(try ingestOwnedTool(b[1], into: store, peer: "other-peer").inserted)
        try store.purgeAccount(ownerUserID: "ios-master", sdkAppID: 1_600_148_979)
        XCTAssertFalse(try ingestOwnedTool(a[0], into: store).applied)
        let page = try store.loadConversationPage(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                                                  peerUserID: "other-peer", before: nil, limit: 20)
        XCTAssertTrue(page.messages.isEmpty)
    }

    func testAncientRunningToolKeepsAccumulatedOutputBeyondRecent4096Rows() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        _ = try ingestOwnedTool(ownedToolFrames()[0], into: store)
        let baseline = try XCTUnwrap(ingestOwnedTool(
            ownedToolFrames(kind: "tool_output_delta", sequence: 1, transfer: "owned-prefix", output: "prefix")[0], into: store).message)
        let card = try XCTUnwrap(baseline.toolCard)
        let canonical = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(card.canonicalJSON.utf8)) as? [String: Any])
        let newer = try (0..<4096).map { index -> RemoteIMMessage in
            var value = canonical
            let item = "owned-newer-\(index)"
            let keyParts = [card.scopeKey, card.peerID, card.sourceSessionID, card.threadID, card.turnID, item]
            value["cardKey"] = "tool-card:" + String(decoding: try JSONSerialization.data(withJSONObject: keyParts, options: .withoutEscapingSlashes), as: UTF8.self)
            value["itemId"] = item
            var detail = try XCTUnwrap(value["item"] as? [String: Any])
            detail["id"] = item
            detail["status"] = "completed"
            value["item"] = detail
            value["phase"] = "completed"; value["running"] = false; value["completed"] = true
            value["output"] = ""
            let cloned = try XCTUnwrap(RemoteIMToolCard(canonicalJSON: String(decoding:
                JSONSerialization.data(withJSONObject: value), as: UTF8.self)))
            return RemoteIMMessage(fromUserID: "target", toUserID: "ios-master", text: "Owned newer tool",
                toolCard: cloned, direction: .incoming, status: .received,
                createdAt: Date(timeIntervalSince1970: 200 + Double(index)))
        }
        try persist(newer, in: store)
        let began = ProcessInfo.processInfo.systemUptime
        let result = try ingestOwnedTool(ownedToolFrames(kind: "tool_output_delta", sequence: 2,
            transfer: "owned-suffix", output: "suffix")[0], into: LocalChatHistoryStore(baseDirectoryURL: root))
        XCTAssertTrue(result.applied)
        XCTAssertFalse(result.inserted)
        XCTAssertEqual(result.message?.id, baseline.id)
        print("owned 4096 tool cold delta ms", (ProcessInfo.processInfo.systemUptime - began) * 1000)
        XCTAssertEqual(result.message?.toolCard?.output, "prefixsuffix")
    }

    private func assertMetadataFenceError(_ fence: IMIngressPersistenceFence,
                                          account: String = "owned", peer: String = "target", code: String,
                                          file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertThrowsError(try fence.capture(accountTag: account, peerID: peer), file: file, line: line) {
            XCTAssertEqual(($0 as? LocalChatMessageQueryError)?.code, code, file: file, line: line)
        }
    }

    func testMetadataFenceCancelRemovesOnlyItsPendingObligation() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        let control = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:control"))
        let waiting = try fence.capture(accountTag: "owned", peerID: "target")
        fence.cancel(control)
        fence.cancel(control)
        fence.finish(control, persisted: false)
        try await fence.wait(waiting, deadline: DispatchTime.now().uptimeNanoseconds)

        let failed = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:real-row"))
        fence.finish(failed, persisted: false)
        let skippedRetry = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:real-row"))
        fence.cancel(skippedRetry)
        fence.cancel(failed)
        // 撤销不能伪装成成功；被撤销票据的迟到完成也不能修复真实 DB 失败。
        fence.finish(skippedRetry, persisted: true)
        assertMetadataFenceError(fence, code: "history_persistence_failed")
        fence.finish(failed, persisted: true)
        let repaired = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(repaired, deadline: DispatchTime.now().uptimeNanoseconds)
    }

    func testMetadataFenceClearPeerInvalidatesOnlyItsOldTicketsAndCapture() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        let old = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:row"))
        let oldPending = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:old-pending"))
        let oldCapture = try fence.capture(accountTag: "owned", peerID: "target")
        let other = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "other", sourceID: "sdk:other"))
        let otherCapture = try fence.capture(accountTag: "owned", peerID: "other")
        fence.finish(old, persisted: false)
        fence.finish(other, persisted: false)
        fence.clearPeer(accountTag: "previous-owner", generation: generation, peerID: "target")
        fence.clearPeer(accountTag: "owned", generation: UUID(), peerID: "target")
        assertMetadataFenceError(fence, code: "history_persistence_failed")

        fence.clearPeer(accountTag: "owned", generation: generation, peerID: "target")
        let empty = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(empty, deadline: DispatchTime.now().uptimeNanoseconds)
        do {
            try await fence.wait(oldCapture, deadline: DispatchTime.now().uptimeNanoseconds)
            XCTFail("清历史之前的 capture 不能接纳新 peer 代际")
        } catch let error as LocalChatMessageQueryError { XCTAssertEqual(error.code, "canceled") }
        let current = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:row"))
        XCTAssertNotEqual(old.peerGeneration, current.peerGeneration)
        fence.finish(current, persisted: false)
        fence.finish(old, persisted: true)
        fence.finish(oldPending, persisted: false)
        fence.cancel(oldPending)
        assertMetadataFenceError(fence, code: "history_persistence_failed")
        fence.finish(current, persisted: true)
        let complete = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(complete, deadline: DispatchTime.now().uptimeNanoseconds)
        assertMetadataFenceError(fence, peer: "other", code: "history_persistence_failed")
        fence.finish(other, persisted: true)
        // 另一个 peer 的旧 capture 仍属于当前代际，清理目标 peer 不应取消它。
        try await fence.wait(otherCapture, deadline: DispatchTime.now().uptimeNanoseconds)
    }

    func testMetadataFenceOverflowSettlesEachTicketExactlyOnce() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        for index in 0..<4096 {
            let ticket = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
                peerID: "capacity", sourceID: "sdk:capacity-\(index)"))
            XCTAssertTrue(ticket.tracked)
        }
        let first = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:first-overflow"))
        let second = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:second-overflow"))
        XCTAssertFalse(first.tracked)
        XCTAssertFalse(second.tracked)
        fence.cancel(first)
        fence.cancel(first)
        fence.finish(first, persisted: true)
        fence.finish(first, persisted: false)
        assertMetadataFenceError(fence, code: "busy")
        fence.finish(second, persisted: false)
        assertMetadataFenceError(fence, code: "history_persistence_failed")
        fence.finish(second, persisted: true)
        let complete = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(complete, deadline: DispatchTime.now().uptimeNanoseconds)

        let older = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:same-overflow-row"))
        let newer = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:same-overflow-row"))
        fence.finish(newer, persisted: true)
        fence.finish(newer, persisted: true)
        assertMetadataFenceError(fence, code: "busy")
        // 包括 overflow 在内，较新的真实成功会盖住较旧的迟到失败。
        fence.finish(older, persisted: false)
        let ordered = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(ordered, deadline: DispatchTime.now().uptimeNanoseconds)
    }

    func testMetadataFenceOldOverflowCannotSettleNewPeerGeneration() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        for index in 0..<4096 {
            _ = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
                peerID: "capacity", sourceID: "sdk:capacity-\(index)"))
        }
        let old = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:same-row"))
        XCTAssertFalse(old.tracked)
        fence.clearPeer(accountTag: "owned", generation: generation, peerID: "target")
        let current = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "target", sourceID: "sdk:same-row"))
        XCTAssertFalse(current.tracked)
        fence.finish(old, persisted: true)
        fence.finish(old, persisted: false)
        fence.cancel(old)
        assertMetadataFenceError(fence, code: "busy")
        fence.finish(current, persisted: false)
        fence.finish(old, persisted: true)
        assertMetadataFenceError(fence, code: "history_persistence_failed")
        fence.finish(current, persisted: true)
        let complete = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(complete, deadline: DispatchTime.now().uptimeNanoseconds)
    }

    func testMetadataFenceClearPeerRemovesItsDebtOverflowWithoutClearingOthers() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        for index in 0...4096 {
            let ticket = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
                peerID: "target", sourceID: "sdk:failed-\(index)"))
            fence.finish(ticket, persisted: false)
        }
        let other = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation,
            peerID: "other", sourceID: "sdk:other-overflow"))
        fence.finish(other, persisted: false)
        fence.clearPeer(accountTag: "owned", generation: generation, peerID: "target")
        let complete = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(complete, deadline: DispatchTime.now().uptimeNanoseconds)
        assertMetadataFenceError(fence, peer: "other", code: "history_persistence_failed")
        fence.clearPeer(accountTag: "owned", generation: generation, peerID: "other")
        let otherComplete = try fence.capture(accountTag: "owned", peerID: "other")
        try await fence.wait(otherComplete, deadline: DispatchTime.now().uptimeNanoseconds)
    }

    func testToolHistoryCompletionCancelBeforeAttachRetainsCancellation() async throws {
        let completion = ToolHistoryCompletion<Int>()
        completion.cancel()
        XCTAssertFalse(completion.isPending)
        XCTAssertFalse(completion.finish(.success(7)))
        do {
            let _: Int = try await withCheckedThrowingContinuation { completion.attach($0) }
            XCTFail("注册前的取消不能丢失")
        } catch is CancellationError {} catch { XCTFail("意外完成结果：\(error)") }
    }

    func testToolHistoryCompletionSuccessWinsOverLateCancelAndFinish() async throws {
        let completion = ToolHistoryCompletion<Int>()
        XCTAssertTrue(completion.isPending)
        let result: Int = try await withCheckedThrowingContinuation {
            completion.attach($0)
            XCTAssertTrue(completion.finish(.success(42)))
            completion.cancel()
            XCTAssertFalse(completion.finish(.success(99)))
            XCTAssertFalse(completion.isPending)
        }
        XCTAssertEqual(result, 42)
        XCTAssertFalse(completion.finish(.failure(CancellationError())))
    }

    func testToolHistoryCompletionLateCallbackDoesNotStartFollowup() async throws {
        let completion = ToolHistoryCompletion<Int>()
        completion.cancel()
        var followupCount = 0
        let lateSDKCallback = {
            guard completion.isPending else { return }
            followupCount += 1
        }
        lateSDKCallback()
        XCTAssertEqual(followupCount, 0)
        do {
            let _: Int = try await withCheckedThrowingContinuation { completion.attach($0) }
            XCTFail("晚回调不应覆盖取消")
        } catch is CancellationError {} catch { XCTFail("意外完成结果：\(error)") }
    }

    func testToolHistoryCancellationHandlerBeforeAttachDoesNotSuspendForever() async {
        actor AttachmentGate {
            private var opened = false
            private var waiter: CheckedContinuation<Void, Never>?
            func wait() async {
                guard !opened else { return }
                await withCheckedContinuation { waiter = $0 }
            }
            func open() {
                opened = true
                waiter?.resume()
                waiter = nil
            }
        }
        let gate = AttachmentGate(), completion = ToolHistoryCompletion<Int>()
        let finished = XCTestExpectation(description: "cancel-before-attach completes")
        let task = Task {
            do {
                let _: Int = try await withTaskCancellationHandler {
                    await gate.wait()
                    XCTAssertFalse(completion.isPending)
                    return try await withCheckedThrowingContinuation { completion.attach($0) }
                } onCancel: {
                    completion.cancel()
                }
                XCTFail("已取消历史请求不应返回成功")
            } catch is CancellationError {} catch { XCTFail("意外完成结果：\(error)") }
            finished.fulfill()
        }
        // 即使 task 尚未开始，已取消任务注册 handler 时也会在 operation 前运行 onCancel。
        task.cancel()
        await gate.open()
        let result = await XCTWaiter.fulfillment(of: [finished], timeout: 1)
        XCTAssertEqual(result, .completed)
    }

    func testSameSDKMessageRetryClearsOnlyItsFailureDebt() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        let failed = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation, peerID: "target", sourceID: "sdk:one"))
        fence.finish(failed, persisted: false)
        // Re-registering the same trusted source is idempotent, not a magic success reset.
        fence.activate(accountTag: "owned", generation: generation)
        let other = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation, peerID: "target", sourceID: "sdk:two"))
        fence.finish(other, persisted: true)
        XCTAssertThrowsError(try fence.capture(accountTag: "owned", peerID: "target"))
        let repaired = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation, peerID: "target", sourceID: "sdk:one"))
        fence.finish(repaired, persisted: true)
        let complete = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(complete, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
    }

    func testMetadataFailureBeforeCaptureRemainsDebtUntilActualWriterRepair() async throws {
        let directory = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directory) }
        let writer = LocalChatHistoryStore(baseDirectoryURL: directory).makePersistence()
        try await writer.prepareDatabase()
        var handle: OpaquePointer?
        XCTAssertEqual(sqlite3_open(directory.appendingPathComponent("messages.sqlite3").path, &handle), SQLITE_OK)
        let blocker = try XCTUnwrap(handle)
        defer { sqlite3_close(blocker) }
        XCTAssertEqual(sqlite3_exec(blocker, "BEGIN IMMEDIATE", nil, nil, nil), SQLITE_OK)
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned", generation: generation)
        let ticket = try XCTUnwrap(fence.begin(accountTag: "owned", generation: generation, peerID: "target"))
        let message = RemoteIMMessage(remoteID: "owned-failed-write", fromUserID: "target", toUserID: "owner",
            text: "owned metadata", direction: .incoming, status: .received, createdAt: Date())
        do {
            _ = try await writer.insertIncomingMetadata(message, sdkAppID: 1, ownerUserID: "owner")
            XCTFail("owned failure writer unexpectedly committed")
        } catch { fence.finish(ticket, persisted: false) }
        // Failure happened before capture, not only while an existing waiter was already active.
        do {
            let capture = try fence.capture(accountTag: "owned", peerID: "target")
            try await fence.wait(capture, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
            XCTFail("failed metadata before capture disappeared from persistence debt")
        } catch {}
        XCTAssertEqual(sqlite3_exec(blocker, "ROLLBACK", nil, nil, nil), SQLITE_OK)
        let committed = try await writer.insertIncomingMetadata(message, sdkAppID: 1, ownerUserID: "owner")
        XCTAssertTrue(committed.inserted)
        fence.finish(ticket, persisted: true)
        let repaired = try fence.capture(accountTag: "owned", peerID: "target")
        try await fence.wait(repaired, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
    }

    func testMetadataFenceWaitsForEarlierRowsAndRejectsOldLogin() async throws {
        let fence = IMIngressPersistenceFence(), generation = UUID()
        fence.activate(accountTag: "owned-A", generation: generation)
        let first = try XCTUnwrap(fence.begin(accountTag: "owned-A", generation: generation, peerID: "target"))
        let captured = try fence.capture(accountTag: "owned-A", peerID: "target")
        let later = try XCTUnwrap(fence.begin(accountTag: "owned-A", generation: generation, peerID: "target"))
        fence.finish(first, persisted: true)
        // A later raw message may remain pending; the captured watermark must not wait for an endless stream.
        try await fence.wait(captured, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
        let awaitingLater = try fence.capture(accountTag: "owned-A", peerID: "target")
        fence.finish(later, persisted: false)
        do {
            try await fence.wait(awaitingLater, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
            XCTFail("failed DB metadata was treated as a complete fence")
        } catch {}
        fence.finish(later, persisted: true)
        let old = try fence.capture(accountTag: "owned-A", peerID: "target")
        fence.activate(accountTag: "owned-B", generation: UUID())
        do {
            try await fence.wait(old, deadline: DispatchTime.now().uptimeNanoseconds + 100_000_000)
            XCTFail("old login fence adopted new owner")
        } catch {}
    }

    func testRecallKeepsOriginalPositionAndRejectsStaleMedia() throws {
        let timestamp = Date(timeIntervalSince1970: 1234)
        let row = RemoteIMMessage(remoteID: "sdk-voice", fromUserID: "me", toUserID: "friend", text: "voice",
            voiceAttachment: .init(localFilePath: "clip.m4a", durationSeconds: 3),
            direction: .outgoing, status: .sent, createdAt: timestamp)
        XCTAssertTrue(row.canRecall(owner: "me", nativeChat: false, now: timestamp))
        XCTAssertFalse(row.canRecall(owner: "friend", nativeChat: false, now: timestamp))
        XCTAssertFalse(row.canRecall(owner: "me", nativeChat: true))
        var other = row
        other.status = .failed
        XCTAssertFalse(other.canRecall(owner: "me", nativeChat: false, now: timestamp))
        other.status = .pending
        XCTAssertFalse(other.canRecall(owner: "me", nativeChat: false, now: timestamp))
        other.status = .sent
        other.remoteID = "mi_test"
        XCTAssertTrue(other.canRecall(owner: "me", nativeChat: true))

        var chat = MasterChatState(ownerUserID: "me", contacts: [], messages: [row])
        chat.redactChatMessage(remoteID: "sdk-voice")
        chat.redactChatMessage(remoteID: "sdk-voice")
        chat.mergeMessages([row], historyPage: true)
        let saved = try XCTUnwrap(chat.message(id: row.id))
        XCTAssertEqual(saved.text, "消息已撤回")
        XCTAssertEqual(saved.createdAt, timestamp)
        XCTAssertNil(saved.voiceAttachment)
        XCTAssertFalse(saved.canRecall(owner: "me", nativeChat: false, now: timestamp))
        XCTAssertEqual(chat.messages(with: "friend").map(\.id), [row.id])

        chat.redactChatMessage(remoteID: "group-early")
        _ = chat.receiveGroupText("old", groupID: "g", fromUserID: "friend", remoteID: "group-early")
        XCTAssertEqual(chat.messages(inGroup: "g").first?.text, "消息已撤回")
        chat.redactChatMessage(remoteID: "video")
        for _ in 0..<2 {
            _ = chat.receiveVideo(filePath: "movie.mp4", coverFilePath: nil, durationSeconds: 1,
                width: 8, height: 8, sizeBytes: 200, fromUserID: "friend", remoteID: "video")
        }
        XCTAssertNil(chat.message(remoteID: "video")?.videoAttachment)
        XCTAssertEqual(chat.message(remoteID: "video")?.text, "消息已撤回")
    }

    func testTencentRecallEligibilityUsesOriginalSendTime() {
        let sent = Date(timeIntervalSince1970: 1000)
        for group in [nil, "group"] {
            let row = RemoteIMMessage(remoteID: "sdk-id", fromUserID: "me", toUserID: group ?? "friend",
                groupID: group, text: "message", direction: .outgoing, status: .sent, createdAt: sent)
            for (offset, allowed) in [(-1.0, false), (0.0, true), (120.0, true), (120.001, false)] {
                XCTAssertEqual(row.canRecall(owner: "me", nativeChat: false, now: sent.addingTimeInterval(offset)), allowed)
            }
        }
    }

    func testRecallBeforeGroupReceiptCannotRestoreMessage() throws {
        var chat = MasterChatState(ownerUserID: "me", contacts: [], messages: [])
        let pending = try chat.queueOutgoingGroupText(to: "group", text: "outgoing")
        XCTAssertFalse(pending.canRecall(owner: "me", nativeChat: false))
        chat.redactChatMessage(remoteID: "group-receipt")
        try chat.reconcileOutgoingGroupDelivery(id: pending.id, remoteID: "group-receipt", createdAt: nil)
        let messages = chat.messages(inGroup: "group")
        XCTAssertEqual(messages.map(\.id), [pending.id])
        XCTAssertEqual(messages.map(\.text), ["消息已撤回"])
        XCTAssertFalse(try XCTUnwrap(messages.first).canRecall(owner: "me", nativeChat: false))
    }

    func testReopenedRecallRejectsLateVideoAndCaption() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        var chat = MasterChatState(ownerUserID: "me")
        let original = chat.receiveVideo(filePath: "movie.mp4", coverFilePath: nil, durationSeconds: 3,
            width: 8, height: 8, sizeBytes: 200, fromUserID: "friend", remoteID: "late-video")
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        try persist([original], in: store, sdkAppID: 42, ownerUserID: "me")
        try store.redact(remoteID: "late-video", sdkAppID: 42, owner: "me")
        let page = try LocalChatHistoryStore(baseDirectoryURL: root).loadConversationPage(
            sdkAppID: 42, ownerUserID: "me", peerUserID: "friend", before: nil, limit: 5)
        var restored = MasterChatState(ownerUserID: "me", contacts: [], messages: page.messages)
        let late = restored.receiveVideo(filePath: "movie.mp4", coverFilePath: "cover.jpg", durationSeconds: 3,
            width: 8, height: 8, sizeBytes: 200, fromUserID: "friend", remoteID: "late-video", caption: "stale")
        XCTAssertEqual(late.id, original.id)
        XCTAssertEqual(late.text, "消息已撤回")
        XCTAssertNil(late.videoAttachment)
        XCTAssertNil(late.mediaCaption)
        XCTAssertEqual(restored.messages(with: "friend"), page.messages)
    }

    func testSDKRecallSurvivesReopenAndDoesNotCrossAccounts() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let row = RemoteIMMessage(remoteID: "sdk-replay", fromUserID: "friend", toUserID: "me",
            text: "original", mediaCaption: "caption", captionAbove: true,
            voiceAttachment: .init(localFilePath: "clip.m4a", durationSeconds: 3),
            direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 2000))
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        _ = try store.insertIncomingMetadata(row, sdkAppID: 42, ownerUserID: "me")
        try store.redact(remoteID: "sdk-replay", sdkAppID: 42, owner: "me")
        let reopened = LocalChatHistoryStore(baseDirectoryURL: root)
        _ = try reopened.applyMutations([.upsert([row], sdkAppID: 42, ownerUserID: "me")])
        let page = try reopened.loadConversationPage(sdkAppID: 42, ownerUserID: "me", peerUserID: "friend",
            before: nil, limit: 5)
        XCTAssertEqual(page.messages.map(\.text), ["消息已撤回"])
        XCTAssertEqual(page.messages.first?.id, row.id)
        XCTAssertNil(page.messages.first?.voiceAttachment)
        XCTAssertNil(page.messages.first?.mediaCaption)
        XCTAssertFalse(page.messages.first?.captionAbove ?? true)
        let different = try reopened.insertIncomingMetadata(row, sdkAppID: 43, ownerUserID: "me")
        XCTAssertEqual(different.message.text, "original")
        let other = RemoteIMMessage(remoteID: "sdk-replay", fromUserID: "friend", toUserID: "other", text: "other",
            direction: .incoming, status: .received, createdAt: Date())
        let independent = try reopened.insertIncomingMetadata(other, sdkAppID: 42, ownerUserID: "other")
        XCTAssertEqual(independent.message.text, "other")
        let late = RemoteIMMessage(remoteID: "sdk-before", fromUserID: "friend", toUserID: "me", text: "too late",
            direction: .incoming, status: .received, createdAt: Date())
        try reopened.redact(remoteID: "sdk-before", sdkAppID: 42, owner: "me")
        let early = try reopened.insertIncomingMetadata(late, sdkAppID: 42, ownerUserID: "me")
        XCTAssertTrue(early.recalled)
        XCTAssertEqual(early.message.text, "消息已撤回")
        try reopened.purgeAccount(ownerUserID: "me", sdkAppID: 42)
        let fresh = try reopened.insertIncomingMetadata(late, sdkAppID: 42, ownerUserID: "me")
        XCTAssertFalse(fresh.recalled)
        XCTAssertEqual(fresh.message.text, late.text)
    }

    func testRawMetadataWriterUsesActualDatabaseMembershipAcrossUIReload() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root), sdk = 1_600_148_979
        let first = RemoteIMMessage(remoteID: "owned-sdk-stable", fromUserID: "target", toUserID: "ios-master",
            text: "owned original", direction: .incoming, status: .received,
            createdAt: Date(timeIntervalSince1970: 1000.123))
        let initial = try await store.makePersistence().insertIncomingMetadata(first, sdkAppID: sdk, ownerUserID: "ios-master")
        XCTAssertTrue(initial.inserted)
        // A separate reader/writer object and an empty UI cache must still classify replay from SQLite.
        let replay = RemoteIMMessage(remoteID: first.remoteID, fromUserID: "target", toUserID: "ios-master",
            text: "must not overwrite original", direction: .incoming, status: .received, createdAt: Date())
        let second = try await LocalChatHistoryStore(baseDirectoryURL: root).makePersistence()
            .insertIncomingMetadata(replay, sdkAppID: sdk, ownerUserID: "ios-master")
        XCTAssertFalse(second.inserted)
        XCTAssertEqual(second.message.id, first.id)
        XCTAssertEqual(second.message.text, first.text)
        let page = try await store.makePersistence().queryMessages(sdkAppID: sdk, ownerUserID: "ios-master", generation: 1,
            request: LocalChatMessageQuery(filters: LocalChatMessageFilters(peerID: "target")))
        XCTAssertEqual(page.hits.count, 1)
        let other = RemoteIMMessage(remoteID: first.remoteID, fromUserID: "target", toUserID: "other-owner",
            text: "owned B", direction: .incoming, status: .received, createdAt: Date())
        let otherResult = try await store.makePersistence().insertIncomingMetadata(other, sdkAppID: sdk, ownerUserID: "other-owner")
        XCTAssertTrue(otherResult.inserted)
    }

    func testRawMetadataKeepsUnavailableMediaAndLocalIDWithoutInventingRemoteID() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let missing = root.appendingPathComponent("not-downloaded.png")
        let message = RemoteIMMessage(fromUserID: "target", toUserID: "ios-master", text: "[图片消息]",
            imageAttachment: RemoteIMImageAttachment(localFilePath: missing.path, width: 600, height: 400, sizeBytes: 123),
            direction: .incoming, status: .received, createdAt: Date())
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let receipt = try await store.makePersistence().insertIncomingMetadata(message, sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertTrue(receipt.inserted)
        XCTAssertNil(receipt.message.remoteID)
        XCTAssertEqual(receipt.message.id, message.id)
        XCTAssertFalse(FileManager.default.fileExists(atPath: missing.path))
        let replay = try await store.makePersistence().insertIncomingMetadata(message, sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertFalse(replay.inserted)
        XCTAssertEqual(replay.message.imageAttachment?.width, 600)
        let page = try await store.makePersistence().queryMessages(sdkAppID: 1_600_148_979, ownerUserID: "ios-master", generation: 1,
            request: LocalChatMessageQuery(filters: LocalChatMessageFilters(peerID: "target")))
        XCTAssertEqual(page.hits.map(\.kind), ["image"])
    }

    func testPersistedIMQueryLargeHistoryUsesIndexesAndAllowsConcurrentWrites() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let rows = (0..<100_000).map { index in
            RemoteIMMessage(id: UUID(uuidString: String(format: "20000000-0000-0000-0000-%012d", index))!,
                fromUserID: index % 8 == 0 ? "target" : "other", toUserID: "ios-master",
                text: (index % 1000 == 0 ? "rare common " : "common ") + String(repeating: "owned ", count: 12),
                direction: .incoming, status: .received,
                createdAt: Date(timeIntervalSince1970: 1000 + Double(index) / 1000))
        }
        try persist(rows, in: store)
        let reader = store.makePersistence()
        let scenarios = [("global", "common", ""), ("peer", "common", "target"),
                         ("rare", "rare", ""), ("nohit", "not-present", "")]
        for (name, query, peer) in scenarios {
            let start = DispatchTime.now().uptimeNanoseconds
            let page = try await reader.queryMessages(sdkAppID: 1_600_148_979,
                ownerUserID: "ios-master", generation: 1,
                request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: query, peerID: peer)))
            let milliseconds = Double(DispatchTime.now().uptimeNanoseconds - start) / 1_000_000
            print("OWNED IM 100k \(name) \(milliseconds)ms count=\(page.hits.count) more=\(page.hasMore)")
            XCTAssertLessThan(milliseconds, 5000)
            XCTAssertEqual(page.hits.count, name == "nohit" ? 0 : 50)
            if let cursor = page.nextCursor {
                let second = try await reader.queryMessages(sdkAppID: 1_600_148_979,
                    ownerUserID: "ios-master", generation: 1,
                    request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: query, peerID: peer), cursor: cursor))
                XCTAssertTrue(Set(page.hits.map(\.storedID)).isDisjoint(with: second.hits.map(\.storedID)))
            }
        }
        var handle: OpaquePointer?
        XCTAssertEqual(sqlite3_open_v2(root.appendingPathComponent("messages.sqlite3").path, &handle,
                                      SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nil), SQLITE_OK)
        let database = try XCTUnwrap(handle)
        defer { sqlite3_close(database) }
        for peerScoped in [false, true] {
            let sql = """
                EXPLAIN QUERY PLAN SELECT id,text FROM messages
                WHERE sdk_app_id='1600148979' AND owner_user_id='ios-master' AND group_id IS NULL
                  AND instr(lower(text),lower('common'))>0
                  \(peerScoped ? "AND (" + LocalChatMessageSQL.peer + ")='target'" : "")
                ORDER BY \(LocalChatMessageSQL.milliseconds) DESC,id DESC LIMIT 51
                """
            var statement: OpaquePointer?
            XCTAssertEqual(sqlite3_prepare_v2(database, sql, -1, &statement, nil), SQLITE_OK)
            let planStatement = try XCTUnwrap(statement)
            var plan: [String] = []
            while sqlite3_step(planStatement) == SQLITE_ROW {
                if let text = sqlite3_column_text(planStatement, 3) { plan.append(String(cString: text)) }
            }
            sqlite3_finalize(planStatement)
            print("OWNED IM PLAN \(peerScoped ? "peer" : "global") \(plan)")
            XCTAssertTrue(plan.contains { $0.contains(peerScoped ? "idx_im_query_peer_ms" : "idx_im_query_ms") })
            XCTAssertFalse(plan.contains { $0.contains("TEMP B-TREE") })
        }
        // 持有一个真实只读事务期间，普通持久化 actor 仍能写入；不靠测试 hook 假造并发。
        try executeSQLite(database, sql: "BEGIN; SELECT COUNT(*) FROM messages;")
        let start = DispatchTime.now().uptimeNanoseconds
        _ = try await reader.persist(mutations: [.upsert([
            RemoteIMMessage(fromUserID: "writer", toUserID: "ios-master", text: "concurrent write",
                            direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 2000))
        ], sdkAppID: 1_600_148_979, ownerUserID: "ios-master")])
        let writerMS = Double(DispatchTime.now().uptimeNanoseconds - start) / 1_000_000
        print("OWNED IM WAL held-reader writer \(writerMS)ms")
        XCTAssertLessThan(writerMS, 5000)
        try executeSQLite(database, sql: "ROLLBACK")
    }

    func testPersistedIMQueryFiltersBeforeLimitAndPaginatesEqualMilliseconds() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let target = (1...3).map { index in
            RemoteIMMessage(id: UUID(uuidString: String(format: "10000000-0000-0000-0000-%012d", index))!,
                fromUserID: "target", toUserID: "ios-master", text: "OWNED_QUERY 100%_literal",
                direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 10))
        }
        let noise = (0..<205).map { index in
            RemoteIMMessage(fromUserID: "other-peer", toUserID: "ios-master", text: "OWNED_QUERY noise",
                direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: Double(100 + index)))
        }
        try persist(target + noise, in: store)
        try persist(target, in: store, ownerUserID: "other-owner")
        let reader = store.makePersistence()
        let filters = LocalChatMessageFilters(query: "OWNED_QUERY", peerID: "target",
            kind: "text", direction: "incoming", sinceMS: 10000, untilMS: 10000)
        let first = try await reader.queryMessages(sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master", generation: 7,
            request: LocalChatMessageQuery(filters: filters, limit: 2))
        XCTAssertEqual(first.hits.map(\.id), [target[2].id.uuidString, target[1].id.uuidString])
        XCTAssertTrue(first.hasMore)
        let next = try XCTUnwrap(first.nextCursor)
        let second = try await reader.queryMessages(sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master", generation: 7,
            request: LocalChatMessageQuery(filters: filters, limit: 200, cursor: next))
        XCTAssertEqual(second.hits.map(\.id), [target[0].id.uuidString])
        XCTAssertFalse(second.hasMore)
        XCTAssertNil(second.nextCursor)
        XCTAssertFalse(second.isFirstPage)
        for (owner, generation) in [("other-owner", UInt64(7)), ("ios-master", UInt64(8))] {
            do {
                _ = try await reader.queryMessages(sdkAppID: 1_600_148_979, ownerUserID: owner,
                    generation: generation, request: LocalChatMessageQuery(filters: filters, cursor: next))
                XCTFail("Cursor accepted a different account/generation")
            } catch let error as LocalChatMessageQueryError { XCTAssertEqual(error.code, "invalid_input") }
        }
        let literal = try await reader.queryMessages(sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master", generation: 7,
            request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: "100%_literal")))
        XCTAssertEqual(literal.hits.count, 3)
    }

    func testPersistedIMQueryMissingDatabaseAndExpiredDeadlineAreErrors() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let reader = LocalChatHistoryStore(baseDirectoryURL: root).makePersistence()
        do {
            _ = try await reader.queryMessages(sdkAppID: nil, ownerUserID: "owner", generation: 1,
                request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: "absent")))
            XCTFail("Missing database reported empty success")
        } catch let error as LocalChatMessageQueryError { XCTAssertEqual(error.code, "not_configured") }
        XCTAssertFalse(FileManager.default.fileExists(atPath: root.path))
        do {
            _ = try await reader.queryMessages(sdkAppID: nil, ownerUserID: "owner", generation: 1,
                request: LocalChatMessageQuery(deadlineUptimeNanoseconds: 0))
            XCTFail("Expired queue/SQL deadline was ignored")
        } catch let error as LocalChatMessageQueryError { XCTAssertEqual(error.code, "busy") }
        let canceled = Task {
            withUnsafeCurrentTask { $0?.cancel() }
            return try await reader.queryMessages(sdkAppID: nil, ownerUserID: "owner", generation: 1,
                request: LocalChatMessageQuery())
        }
        do { _ = try await canceled.value; XCTFail("Canceled query succeeded") }
        catch is CancellationError {}
    }

    func testPersistedIMQueryRejectsReplacedDatabaseCursor() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let rows = (0..<3).map { index in
            RemoteIMMessage(fromUserID: "peer", toUserID: "ios-master", text: "query",
                direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: Double(index)))
        }
        try persist(rows, in: store)
        let reader = store.makePersistence()
        let first = try await reader.queryMessages(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            generation: 1, request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: "query"), limit: 1))
        let cursor = try XCTUnwrap(first.nextCursor)
        try FileManager.default.moveItem(at: root.appendingPathComponent("messages.sqlite3"),
                                        to: root.appendingPathComponent("previous.sqlite3"))
        try persist(rows, in: LocalChatHistoryStore(baseDirectoryURL: root))
        do {
            _ = try await reader.queryMessages(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                generation: 1, request: LocalChatMessageQuery(filters: LocalChatMessageFilters(query: "query"), cursor: cursor))
            XCTFail("Old cursor accepted a replaced SQLite file")
        } catch let error as LocalChatMessageQueryError { XCTAssertEqual(error.code, "invalid_input") }
    }

    func testGroupHistoryIsPersistedAndDoesNotLeakIntoDirectPeerHistory() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let direct = RemoteIMMessage(
            fromUserID: "alice", toUserID: "ios-master", text: "私聊",
            direction: .incoming, status: .received,
            createdAt: Date(timeIntervalSince1970: 100)
        )
        let group = RemoteIMMessage(
            remoteID: "group-message-1", fromUserID: "alice", toUserID: "group-1",
            groupID: "group-1", text: "群聊", direction: .incoming,
            status: .received, createdAt: Date(timeIntervalSince1970: 101)
        )
        try persist([direct, group], in: store)
        XCTAssertEqual(try conversationMessages(in: store, peerUserID: "alice"), [direct])
        XCTAssertEqual(
            try store.loadGroupConversationPage(
                sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                groupID: "group-1", before: nil, limit: 20
            ).messages,
            [group]
        )
        XCTAssertEqual(
            try store.loadGroupConversationSummaries(
                sdkAppID: 1_600_148_979, ownerUserID: "ios-master", groupIDs: ["group-1"]
            ),
            [group]
        )
        _ = try store.applyMutations([.removeConversation(
            peerUserID: "alice", sdkAppID: 1_600_148_979, ownerUserID: "ios-master"
        )])
        XCTAssertEqual(
            try store.loadGroupConversationPage(
                sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
                groupID: "group-1", before: nil, limit: 20
            ).messages,
            [group]
        )
    }

    func testGroupMetadataIsAccountScopedAndPurgedWithAccount() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let group = LocalChatHistoryGroup(groupID: "group-1", name: "三人群", memberCount: 3)
        try store.replaceGroups([group], sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertEqual(try store.loadGroups(sdkAppID: 1_600_148_979, ownerUserID: "ios-master"), [group])
        XCTAssertTrue(try store.loadGroups(sdkAppID: 1_600_148_979, ownerUserID: "other-owner").isEmpty)
        try store.purgeAccount(ownerUserID: "ios-master", sdkAppID: 1_600_148_979)
        XCTAssertTrue(try store.loadGroups(sdkAppID: 1_600_148_979, ownerUserID: "ios-master").isEmpty)
    }

    func testPendingGroupActivationSurvivesRestartAndCanBeCleared() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let group = LocalChatHistoryGroup(
            groupID: "group-pending", name: "待通知群", memberCount: 3, pendingActivation: true
        )
        try LocalChatHistoryStore(baseDirectoryURL: directoryURL).replaceGroups(
            [group], sdkAppID: 1_600_148_979, ownerUserID: "ios-master"
        )
        let reopened = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        XCTAssertEqual(try reopened.loadGroups(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master"
        ), [group])
        try reopened.replaceGroups([
            LocalChatHistoryGroup(groupID: group.groupID, name: group.name,
                                  memberCount: group.memberCount, pendingActivation: false)
        ], sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        XCTAssertEqual(try LocalChatHistoryStore(baseDirectoryURL: directoryURL).loadGroups(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master"
        ).first?.pendingActivation, false)
    }

    func testSchemaNineGroupMetadataMigratesPendingActivationToFalse() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)
        let databaseURL = directoryURL.appendingPathComponent("messages.sqlite3")
        var database: OpaquePointer?
        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let opened = try XCTUnwrap(database)
        try executeSQLite(opened, sql: """
            CREATE TABLE groups (
              sdk_app_id TEXT NOT NULL, owner_user_id TEXT NOT NULL,
              group_id TEXT NOT NULL, name TEXT NOT NULL,
              member_count INTEGER NOT NULL, updated_at REAL NOT NULL,
              PRIMARY KEY (sdk_app_id, owner_user_id, group_id)
            );
            INSERT INTO groups VALUES ('1600148979', 'ios-master', 'old-group', '旧群', 3, 1);
            PRAGMA user_version = 9;
            """)
        sqlite3_close(opened)
        database = nil
        let groups = try LocalChatHistoryStore(baseDirectoryURL: directoryURL).loadGroups(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master"
        )
        XCTAssertEqual(groups, [LocalChatHistoryGroup(
            groupID: "old-group", name: "旧群", memberCount: 3, pendingActivation: false
        )])
    }

    private func reserveRows(_ count: Int, group: Bool = false) -> [RemoteIMMessage] {
        (1...count).map { index in
            RemoteIMMessage(id: UUID(uuidString: String(format: "90000000-0000-4000-8000-%012d", index))!,
                fromUserID: "owned-peer", toUserID: group ? "owned-group" : "ios-master",
                groupID: group ? "owned-group" : nil, text: "Owned \(index)",
                direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 200))
        }
    }

    func testTimelineKeepsEntireToolRunInTwentiethSlotAndUsesRawCursor() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let account = LocalChatHistoryAccount(sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        var rows = reserveRows(231)
        let scope = LocalChatHistoryStore.toolScopeKey(sdkAppID: account.sdkAppID, ownerUserID: account.ownerUserID)
        for index in 144..<211 {
            let card: [String: Any] = ["schema": "multi-ai-code-tool-card", "version": 1,
                "cardKey": "owned-tool-\(index)", "scopeKey": scope, "peerId": "owned-peer",
                "sourceSessionId": "owned-session", "threadId": "owned-thread", "turnId": "owned-turn",
                "toolType": "commandExecution", "title": "Owned tool", "phase": "completed", "output": "",
                "running": false, "failed": false, "completed": true, "incomplete": false, "sequence": index]
            rows[index].toolCard = try XCTUnwrap(RemoteIMToolCard(canonicalJSON: String(
                decoding: JSONSerialization.data(withJSONObject: card), as: UTF8.self)))
        }
        try persist(rows, in: store)
        let cursor = LocalChatHistoryCursor(createdAt: rows[230].createdAt, messageID: rows[230].id)
        let raw = try store.loadConversationPage(sdkAppID: account.sdkAppID, ownerUserID: account.ownerUserID,
            peerUserID: "owned-peer", before: cursor, limit: 20)
        XCTAssertEqual(raw.messages.count, 20)
        let page = try store.loadConversationPage(sdkAppID: account.sdkAppID, ownerUserID: account.ownerUserID,
            peerUserID: "owned-peer", before: cursor, limit: 20, timeline: true)
        XCTAssertEqual(page.messages.map(\.id), rows[144..<230].map(\.id))
        XCTAssertEqual(RemoteIMToolTimelineProjection.items(page.messages).count, 20)
        let reader = LocalChatHistoryReserve(databasePath: store.persistentDatabasePath,
            account: account, target: .peer("owned-peer"))
        let prepared = await reader.refill(before: cursor)
        XCTAssertEqual(prepared.count, 146)
        let cached = await reader.take(before: cursor, limit: 20)
        XCTAssertEqual(cached, page)
        let next = await reader.take(before: .init(createdAt: rows[144].createdAt, messageID: rows[144].id), limit: 20)
        XCTAssertEqual(next?.messages.map(\.id), rows[124..<144].map(\.id))
        await reader.close()
    }

    func testRollingReserveRefillsAndExhaustsEqualTimestampPages() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let account = LocalChatHistoryAccount(sdkAppID: 1_600_148_979, ownerUserID: "ios-master")
        for group in [false, true] {
            let messages = reserveRows(173, group: group)
            try persist(messages, in: store)
            let reader = LocalChatHistoryReserve(databasePath: store.persistentDatabasePath,
                account: account, target: group ? .group("owned-group") : .peer("owned-peer"))
            var seen = Array(messages.suffix(20))
            var reads: [Int] = []
            while let oldest = seen.first {
                let cursor = LocalChatHistoryCursor(createdAt: oldest.createdAt, messageID: oldest.id)
                let extra = await reader.refill(before: cursor)
                if !extra.isEmpty { reads.append(extra.count) }
                let duplicate = await reader.refill(before: cursor)
                XCTAssertTrue(duplicate.isEmpty)
                let pulled = await reader.take(before: cursor, limit: 20)
                let page = try XCTUnwrap(pulled)
                XCTAssertFalse(page.messages.isEmpty)
                XCTAssertLessThanOrEqual(page.messages.count, 20)
                seen.insert(contentsOf: page.messages, at: 0)
                if !page.hasEarlierMessages { break }
                guard seen.count <= messages.count else { return XCTFail("Cursor did not advance") }
            }
            XCTAssertEqual(seen.map(\.id), messages.map(\.id))
            XCTAssertEqual(reads, [80, 40, 33])
            await reader.close()
            try store.purgeAccount(ownerUserID: account.ownerUserID)
        }
    }

    func testReserveRejectsChangedDatabaseWrongCursorAndClosedReader() async throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let rows = reserveRows(115)
        try persist(rows, in: store)
        let reader = LocalChatHistoryReserve(databasePath: store.persistentDatabasePath,
            account: .init(sdkAppID: 1_600_148_979, ownerUserID: "ios-master"), target: .peer("owned-peer"))
        let cursor = LocalChatHistoryCursor(createdAt: rows[95].createdAt, messageID: rows[95].id)
        let prepared = await reader.refill(before: cursor)
        XCTAssertEqual(prepared.count, 80)
        var revised = rows[90]
        revised.text = "revised in another connection"
        try persist([revised], in: LocalChatHistoryStore(baseDirectoryURL: root))
        let stale = await reader.take(before: cursor, limit: 20)
        XCTAssertNil(stale)
        let updated = await reader.refill(before: cursor)
        XCTAssertTrue(updated.contains(revised.text))
        let wrong = await reader.take(before: .init(createdAt: rows[96].createdAt, messageID: rows[96].id), limit: 20)
        XCTAssertNil(wrong)
        _ = await reader.refill(before: cursor)
        await reader.close()
        let late = await reader.take(before: cursor, limit: 20)
        let afterClose = await reader.refill(before: cursor)
        XCTAssertNil(late)
        XCTAssertTrue(afterClose.isEmpty)
    }

    func testGroupHistoryPagesByGroupIDAndStableCursor() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        func groupMessage(_ suffix: Int, groupID: String) -> RemoteIMMessage {
            RemoteIMMessage(
                id: UUID(uuidString: String(format: "90000000-0000-0000-0000-%012d", suffix))!,
                remoteID: "sdk-group-\(suffix)", fromUserID: "alice", toUserID: groupID,
                groupID: groupID, text: "消息\(suffix)", direction: .incoming,
                status: .received, createdAt: Date(timeIntervalSince1970: Double(suffix))
            )
        }
        let first = groupMessage(1, groupID: "group-a")
        let second = groupMessage(2, groupID: "group-a")
        let third = groupMessage(3, groupID: "group-a")
        let other = groupMessage(4, groupID: "group-b")
        try persist([first, second, third, other], in: store)
        let newest = try store.loadGroupConversationPage(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            groupID: "group-a", before: nil, limit: 2
        )
        XCTAssertEqual(newest.messages, [second, third])
        XCTAssertTrue(newest.hasEarlierMessages)
        let older = try store.loadGroupConversationPage(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            groupID: "group-a",
            before: LocalChatHistoryCursor(createdAt: second.createdAt, messageID: second.id),
            limit: 2
        )
        XCTAssertEqual(older.messages, [first])
        XCTAssertFalse(older.hasEarlierMessages)
        XCTAssertEqual(try store.loadGroupConversationPage(
            sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            groupID: "group-b", before: nil, limit: 2
        ).messages, [other])
    }



    override func setUpWithError() throws {
        try super.setUpWithError()
        try RemoteIMMediaStorage.prepareDirectories()
    }

    private struct LegacyStoredChatHistory: Codable {
        let schemaVersion: Int
        let sdkAppID: Int?
        let ownerUserID: String
        let messages: [RemoteIMMessage]
    }

    func testPersistsHistoryPerSDKAppIDAndOwnerUserID() throws {
        let directoryURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("maichat-history-\(UUID().uuidString)", isDirectory: true)
        defer { try? FileManager.default.removeItem(at: directoryURL) }

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let message = RemoteIMMessage(
            id: UUID(uuidString: "44444444-4444-4444-4444-444444444444")!,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "历史消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 300)
        )

        try persist([message], in: store)

        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            [message]
        )
        XCTAssertEqual(
            try conversationMessages(
                in: store,
                peerUserID: "mac-quark-pc",
                ownerUserID: "another-owner"
            ),
            []
        )
        XCTAssertEqual(
            try conversationMessages(
                in: store,
                peerUserID: "mac-quark-pc",
                sdkAppID: 9_999
            ),
            []
        )
        XCTAssertTrue(
            FileManager.default.fileExists(
                atPath: directoryURL.appendingPathComponent("messages.sqlite3").path
            )
        )
    }

    func testPersistsAttachmentCaptionPlacementAndDefaultsLegacyRowsBelow() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let captioned = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "文字在上面",
            mediaCaption: "文字在上面",
            captionAbove: true,
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: "/tmp/captioned.png",
                remoteID: "captioned-1"
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 300.5)
        )

        try persist([captioned], in: store)
        let restored = try XCTUnwrap(
            conversationMessages(in: store, peerUserID: "mac-quark-pc").first
        )
        XCTAssertEqual(restored.text, "文字在上面")
        XCTAssertEqual(restored.mediaCaption, "文字在上面")
        XCTAssertTrue(restored.captionAbove)
        XCTAssertNotNil(restored.imageAttachment)
    }

    func testPersistsQuoteSnapshotAndFindsOriginalByRemoteID() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let original = RemoteIMMessage(
            remoteID: "sdk-original-1",
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "原始消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 301)
        )
        let quote = RemoteIMQuote(
            messageID: "sdk-original-1",
            senderID: "mac-quark-pc",
            digest: "原始消息",
            kind: "text"
        )
        let reply = RemoteIMMessage(
            remoteID: "sdk-reply-1",
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "回复正文",
            quote: quote,
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 302)
        )
        try persist([original, reply], in: store)

        let messages = try conversationMessages(in: store, peerUserID: "mac-quark-pc")
        XCTAssertEqual(messages.last?.quote, quote)
        XCTAssertEqual(
            try store.message(
                remoteID: "sdk-original-1",
                sdkAppID: 1_600_148_979,
                ownerUserID: "ios-master",
                peerUserID: "mac-quark-pc"
            ),
            original
        )
    }

    /// 验证结构化审批请求可以原样持久化和恢复。
    /// 不依赖消息正文解析，防止文案变更影响审批状态。
    func testPersistsStructuredApprovalRequestWithoutParsingMessageText() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let request = RemoteIMApprovalRequest(
            token: "approval-persisted-1",
            actions: [.approveOnce, .approvePrefix, .reject]
        )!
        let message = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "审批正文不包含任何斜杠命令",
            approvalRequest: request,
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 301)
        )

        try persist([message], in: store)

        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc").first?.approvalRequest,
            request
        )

        let decision = RemoteIMApprovalDecision(
            token: request.token,
            action: .approvePrefix
        )!
        let decisionMessage = RemoteIMMessage(
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: decision.action.decisionDisplayText,
            approvalDecision: decision,
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 302)
        )
        let resolution = RemoteIMApprovalDecision(
            token: request.token,
            action: .autoDeclined
        )!
        let resolutionMessage = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "该审批已自动拒绝",
            approvalDecision: resolution,
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 303)
        )
        try persist([decisionMessage, resolutionMessage], in: store)
        let restored = try conversationMessages(
            in: store,
            peerUserID: "mac-quark-pc"
        )
        XCTAssertEqual(restored.count, 3)
        XCTAssertEqual(restored[1].approvalDecision, decision)
        XCTAssertEqual(restored.last?.approvalDecision, resolution)
    }

    func testUpsertDeduplicatesMessagesByIDAndConversationDeleteIsExplicit() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let messageID = UUID(uuidString: "55555555-5555-5555-5555-555555555555")!
        let pendingMessage = RemoteIMMessage(
            id: messageID,
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "待发送",
            direction: .outgoing,
            status: .pending,
            createdAt: Date(timeIntervalSince1970: 400)
        )
        let sentMessage = RemoteIMMessage(
            id: messageID,
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "已发送",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 401)
        )

        try persist([pendingMessage, sentMessage], in: store)
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            [sentMessage]
        )

        _ = try store.applyMutations(
            [
                .removeConversation(
                    peerUserID: "mac-quark-pc",
                    sdkAppID: 1_600_148_979,
                    ownerUserID: "ios-master"
                ),
            ]
        )
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            []
        )
    }

    /// 验证局部页面写入只更新变更消息。
    /// 未加载的历史页必须保留在数据库，不能因当前快照缺失而删除。
    func testPersistenceOnlyUpsertsChangedMessagesWithoutDeletingUnloadedHistory() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let firstID = UUID(uuidString: "77777777-7777-7777-7777-777777777777")!
        let secondID = UUID(uuidString: "88888888-8888-8888-8888-888888888888")!
        let thirdID = UUID(uuidString: "99999999-9999-9999-9999-999999999999")!
        let first = RemoteIMMessage(
            id: firstID,
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "第一条",
            direction: .outgoing,
            status: .pending,
            createdAt: Date(timeIntervalSince1970: 700)
        )
        let second = RemoteIMMessage(
            id: secondID,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "第二条",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 701)
        )
        try persist([first, second], in: store)

        let persistence = store.makePersistence()

        var deliveredFirst = first
        deliveredFirst.status = .sent
        let third = RemoteIMMessage(
            id: thirdID,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "第三条",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 702)
        )
        let changed = try await persistence.persist(
            mutations: [
                .upsert(
                    [deliveredFirst, third],
                    sdkAppID: 1_600_148_979,
                    ownerUserID: "ios-master"
                ),
            ]
        )
        XCTAssertEqual(changed.upsertedCount, 2)
        XCTAssertEqual(changed.removedCount, 0)
        XCTAssertEqual(changed.messageCount, 2)
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            [deliveredFirst, second, third]
        )
    }

    func testFirstIncrementalMutationMigratesLegacyHistoryBeforeWriting() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)

        let legacyA = makeMessage(idSuffix: 21, peer: "peer-a", time: 21)
        let legacyB = makeMessage(idSuffix: 22, peer: "peer-b", time: 22)
        let newMessage = makeMessage(idSuffix: 23, peer: "peer-a", time: 23)
        let legacyURL = directoryURL.appendingPathComponent("1600148979__ios-master.json")
        let legacyHistory = LegacyStoredChatHistory(
            schemaVersion: 1,
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            messages: [legacyA, legacyB]
        )
        try JSONEncoder().encode(legacyHistory).write(to: legacyURL, options: .atomic)

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let persistence = store.makePersistence()
        _ = try await persistence.persist(
            mutations: [
                .upsert(
                    [newMessage],
                    sdkAppID: 1_600_148_979,
                    ownerUserID: "ios-master"
                ),
            ]
        )

        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-a"),
            [legacyA, newMessage]
        )
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-b"),
            [legacyB]
        )
        XCTAssertFalse(FileManager.default.fileExists(atPath: legacyURL.path))
    }

    /// 验证会话历史按稳定游标分页加载。
    /// 相邻页无重复、无遗漏，末页正确终止。
    func testVoicePrecedesImmediateReplyAcrossReceiptAndHistoryPage() throws {
        let root = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: root) }
        let store = LocalChatHistoryStore(baseDirectoryURL: root)
        let second = Date(timeIntervalSince1970: 300)
        var voice = RemoteIMMessage(id: UUID(uuidString: "ffffffff-ffff-4fff-bfff-ffffffffffff")!,
            fromUserID: "ios-master", toUserID: "peer-a", text: "[语音消息 2s]",
            direction: .outgoing, status: .pending, createdAt: second.addingTimeInterval(0.75))
        let reply = RemoteIMMessage(id: UUID(uuidString: "00000000-0000-4000-8000-000000000001")!,
            fromUserID: "peer-a", toUserID: "ios-master", text: "语音下载地址无效",
            direction: .incoming, status: .received, createdAt: second)
        var live = MasterChatState(ownerUserID: "ios-master", contacts: [], messages: [voice])
        _ = live.receiveText(reply.text, fromUserID: "peer-a", now: second)
        try live.updateMessageDelivery(id: voice.id, remoteID: "receipt", createdAt: second)
        XCTAssertEqual(live.messages(with: "peer-a").first?.id, voice.id)
        try persist([voice], in: store)
        try persist([reply], in: store)
        voice.status = .sent
        voice.createdAt = second
        try persist([voice], in: store)
        let newest = try store.loadConversationPage(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            peerUserID: "peer-a", before: nil, limit: 1)
        XCTAssertEqual(newest.messages.map(\.id), [reply.id])
        let older = try store.loadConversationPage(sdkAppID: 1_600_148_979, ownerUserID: "ios-master",
            peerUserID: "peer-a", before: .init(createdAt: second, messageID: reply.id), limit: 1)
        var restored = MasterChatState(ownerUserID: "ios-master", contacts: [], messages: newest.messages)
        restored.mergeMessages(older.messages, historyPage: true)
        XCTAssertEqual(restored.messages(with: "peer-a").map(\.id), [voice.id, reply.id])
    }

    func testLoadsConversationHistoryInStableCursorPages() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let messages = (0 ..< 121).map { index in
            RemoteIMMessage(
                id: UUID(uuidString: String(format: "00000000-0000-0000-0000-%012d", index + 1))!,
                fromUserID: index.isMultiple(of: 2) ? "ios-master" : "peer-a",
                toUserID: index.isMultiple(of: 2) ? "peer-a" : "ios-master",
                text: "message-\(index)",
                direction: index.isMultiple(of: 2) ? .outgoing : .incoming,
                status: index.isMultiple(of: 2) ? .sent : .received,
                createdAt: Date(timeIntervalSince1970: TimeInterval(index / 3))
            )
        }
        try persist(messages, in: store)
        let persistence = store.makePersistence()

        let newest = try await persistence.loadConversationPage(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            peerUserID: "peer-a",
            before: nil,
            limit: 50
        )
        XCTAssertEqual(newest.messages.count, 50)
        XCTAssertTrue(newest.hasEarlierMessages)
        let middle = try await persistence.loadConversationPage(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            peerUserID: "peer-a",
            before: LocalChatHistoryCursor(
                createdAt: try XCTUnwrap(newest.messages.first).createdAt,
                messageID: try XCTUnwrap(newest.messages.first).id
            ),
            limit: 50
        )
        XCTAssertEqual(middle.messages.count, 50)
        XCTAssertTrue(middle.hasEarlierMessages)
        let oldest = try await persistence.loadConversationPage(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            peerUserID: "peer-a",
            before: LocalChatHistoryCursor(
                createdAt: try XCTUnwrap(middle.messages.first).createdAt,
                messageID: try XCTUnwrap(middle.messages.first).id
            ),
            limit: 50
        )
        XCTAssertEqual(oldest.messages.count, 21)
        XCTAssertFalse(oldest.hasEarlierMessages)

        let loaded = oldest.messages + middle.messages + newest.messages
        let expected = messages.sorted {
            if $0.createdAt != $1.createdAt { return $0.createdAt < $1.createdAt }
            return $0.id.uuidString < $1.id.uuidString
        }
        XCTAssertEqual(loaded, expected)
        XCTAssertEqual(Set(loaded.map(\.id)).count, 121)
    }

    func testLoadsOneLatestSummaryPerConversationAndDeletesOnlyRequestedPeer() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let peerAOld = makeMessage(idSuffix: 1, peer: "peer-a", time: 1)
        let peerANew = makeMessage(idSuffix: 2, peer: "peer-a", time: 3)
        let peerB = makeMessage(idSuffix: 3, peer: "peer-b", time: 2)
        try persist([peerAOld, peerANew, peerB], in: store)
        let persistence = store.makePersistence()

        let summaries = try await persistence.loadConversationSummaries(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            peerUserIDs: ["peer-a", "peer-b"]
        )
        XCTAssertEqual(summaries, [peerANew, peerB])

        let result = try await persistence.persist(
            mutations: [
                .removeConversation(
                    peerUserID: "peer-a",
                    sdkAppID: 1_600_148_979,
                    ownerUserID: "ios-master"
                ),
            ]
        )
        XCTAssertEqual(result.removedCount, 2)
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-a"),
            []
        )
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-b"),
            [peerB]
        )
    }

    /// 验证搜索覆盖各会话的完整持久化历史。
    /// 结果保持会话归属和时间顺序，当前界面未加载的页也能命中。
    func testSearchesCompletePersistedHistoryAcrossConversations() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let olderMatch = RemoteIMMessage(
            id: UUID(uuidString: "20000000-0000-0000-0000-000000000001")!,
            fromUserID: "peer-a",
            toUserID: "ios-master",
            text: "Build FAILED at 100%_safe",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 10)
        )
        let unrelated = RemoteIMMessage(
            id: UUID(uuidString: "20000000-0000-0000-0000-000000000002")!,
            fromUserID: "peer-a",
            toUserID: "ios-master",
            text: "ordinary status",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 20)
        )
        let newerMatch = RemoteIMMessage(
            id: UUID(uuidString: "20000000-0000-0000-0000-000000000003")!,
            fromUserID: "ios-master",
            toUserID: "peer-b",
            text: "please inspect build failed logs",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 30)
        )
        try persist([olderMatch, unrelated, newerMatch], in: store)
        try persist(
            [
                RemoteIMMessage(
                    fromUserID: "peer-c",
                    toUserID: "another-owner",
                    text: "build failed must stay isolated",
                    direction: .incoming,
                    status: .received,
                    createdAt: Date(timeIntervalSince1970: 40)
                ),
            ],
            in: store,
            ownerUserID: "another-owner"
        )

        let persistence = store.makePersistence()
        let hits = try await persistence.searchMessages(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            query: "BUILD failed",
            limit: 50
        )
        XCTAssertEqual(hits.map(\.peerUserID), ["peer-b", "peer-a"])
        XCTAssertEqual(hits.map(\.message.id), [newerMatch.id, olderMatch.id])

        // `%` 和 `_` 是消息中的普通字符，不是 LIKE 通配符。
        let literalHit = try await persistence.searchMessages(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            query: "100%_safe",
            limit: 1
        )
        XCTAssertEqual(literalHit.map(\.message.id), [olderMatch.id])
        let blankHits = try await persistence.searchMessages(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            query: "   ",
            limit: 50
        )
        XCTAssertTrue(blankHits.isEmpty)
    }

    /// 验证旧版数据库向联系人游标结构迁移。
    /// 迁移前后的消息数量、附件和会话归属必须一致。
    func testMigratesV2RowsToPeerCursorSchemaWithoutLosingMessages() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)
        let databaseURL = directoryURL.appendingPathComponent("messages.sqlite3")
        var database: OpaquePointer?
        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let openedDatabase = try XCTUnwrap(database)
        try executeSQLite(
            openedDatabase,
            sql: """
            PRAGMA user_version = 2;
            CREATE TABLE messages (
                sdk_app_id TEXT NOT NULL,
                owner_user_id TEXT NOT NULL,
                id TEXT NOT NULL,
                remote_id TEXT,
                from_user TEXT NOT NULL,
                to_user TEXT NOT NULL,
                text TEXT NOT NULL DEFAULT '',
                direction TEXT NOT NULL,
                status TEXT NOT NULL,
                created_at REAL NOT NULL,
                voice_attachment TEXT,
                image_attachment TEXT,
                file_attachment TEXT,
                PRIMARY KEY (sdk_app_id, owner_user_id, id)
            );
            INSERT INTO messages VALUES(
                '1600148979', 'ios-master', 'aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa',
                NULL, 'peer-a', 'ios-master', 'incoming', 'incoming', 'received', 1,
                NULL, NULL, NULL
            );
            INSERT INTO messages VALUES(
                '1600148979', 'ios-master', 'bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb',
                NULL, 'ios-master', 'peer-a', 'outgoing', 'outgoing', 'sent', 2,
                NULL, NULL, NULL
            );
            """
        )
        XCTAssertEqual(sqlite3_close(openedDatabase), SQLITE_OK)
        database = nil

        let page = try await LocalChatHistoryStore(baseDirectoryURL: directoryURL)
            .makePersistence()
            .loadConversationPage(
                sdkAppID: 1_600_148_979,
                ownerUserID: "ios-master",
                peerUserID: "peer-a",
                before: nil,
                limit: 50
            )

        XCTAssertEqual(page.messages.map(\.text), ["incoming", "outgoing"])
        XCTAssertTrue(page.messages.allSatisfy { $0.toolCard == nil })
        XCTAssertFalse(page.hasEarlierMessages)

        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let migratedDatabase = try XCTUnwrap(database)
        defer { sqlite3_close(migratedDatabase) }
        var versionStatement: OpaquePointer?
        XCTAssertEqual(
            sqlite3_prepare_v2(migratedDatabase, "PRAGMA user_version", -1, &versionStatement, nil),
            SQLITE_OK
        )
        let openedVersionStatement = try XCTUnwrap(versionStatement)
        defer { sqlite3_finalize(openedVersionStatement) }
        XCTAssertEqual(sqlite3_step(openedVersionStatement), SQLITE_ROW)
        XCTAssertEqual(sqlite3_column_int(openedVersionStatement, 0), 11)

        var columnStatement: OpaquePointer?
        XCTAssertEqual(
            sqlite3_prepare_v2(
                migratedDatabase,
                "SELECT COUNT(*) FROM pragma_table_info('messages') " +
                    "WHERE name IN ('video_attachment', 'approval_decision', " +
                    "'caption_above', 'media_caption', 'tool_card_json', 'tool_card_key', " +
                    "'tool_card_sequence', 'tool_card_completed')",
                -1,
                &columnStatement,
                nil
            ),
            SQLITE_OK
        )
        let openedColumnStatement = try XCTUnwrap(columnStatement)
        defer { sqlite3_finalize(openedColumnStatement) }
        XCTAssertEqual(sqlite3_step(openedColumnStatement), SQLITE_ROW)
        XCTAssertEqual(sqlite3_column_int(openedColumnStatement, 0), 8)

        var approvalColumnStatement: OpaquePointer?
        XCTAssertEqual(
            sqlite3_prepare_v2(
                migratedDatabase,
                "SELECT COUNT(*) FROM pragma_table_info('messages') WHERE name = 'approval_request'",
                -1,
                &approvalColumnStatement,
                nil
            ),
            SQLITE_OK
        )
        let openedApprovalColumnStatement = try XCTUnwrap(approvalColumnStatement)
        defer { sqlite3_finalize(openedApprovalColumnStatement) }
        XCTAssertEqual(sqlite3_step(openedApprovalColumnStatement), SQLITE_ROW)
        XCTAssertEqual(sqlite3_column_int(openedApprovalColumnStatement, 0), 1)
    }

    func testConversationPageQueryUsesPeerTimeIndex() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        try persist([makeMessage(idSuffix: 41, peer: "peer-a", time: 41)], in: store)

        var database: OpaquePointer?
        XCTAssertEqual(
            sqlite3_open(directoryURL.appendingPathComponent("messages.sqlite3").path, &database),
            SQLITE_OK
        )
        let openedDatabase = try XCTUnwrap(database)
        defer { sqlite3_close(openedDatabase) }
        var statement: OpaquePointer?
        XCTAssertEqual(
            sqlite3_prepare_v2(
                openedDatabase,
                """
                EXPLAIN QUERY PLAN
                SELECT id FROM messages
                WHERE sdk_app_id = '1600148979'
                  AND owner_user_id = 'ios-master'
                  AND peer_user_id = 'peer-a'
                ORDER BY created_at DESC, id DESC
                LIMIT 51
                """,
                -1,
                &statement,
                nil
            ),
            SQLITE_OK
        )
        let openedStatement = try XCTUnwrap(statement)
        defer { sqlite3_finalize(openedStatement) }
        var details: [String] = []
        while sqlite3_step(openedStatement) == SQLITE_ROW {
            if let detail = sqlite3_column_text(openedStatement, 3) {
                details.append(String(cString: detail))
            }
        }
        XCTAssertTrue(
            details.contains(where: { $0.contains("idx_messages_account_peer_time") }),
            "Unexpected query plan: \(details)"
        )
    }

    /// 验证图片、视频、语音及文件附件的数据库往返。
    /// 路径和元数据恢复后仍指向同一用户资源。
    func testPersistsMessageAttachments() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let voiceURL = RemoteIMMediaStorage.fileURL(
            category: .incomingVoices,
            fileName: "voice-\(UUID().uuidString).m4a"
        )
        let fileURL = RemoteIMMediaStorage.fileURL(
            category: .incomingFiles,
            fileName: "report-\(UUID().uuidString).md"
        )
        let videoURL = RemoteIMMediaStorage.fileURL(
            category: .incomingVideos,
            fileName: "video-\(UUID().uuidString).mp4"
        )
        let coverURL = RemoteIMMediaStorage.fileURL(
            category: .incomingVideoCovers,
            fileName: "video-\(UUID().uuidString).jpg"
        )

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let messages = [
            RemoteIMMessage(
                remoteID: "sdk-file-message-1",
                fromUserID: "mac-quark-pc",
                toUserID: "ios-master",
                text: "[语音]",
                voiceAttachment: RemoteIMVoiceAttachment(
                    localFilePath: voiceURL.path,
                    durationSeconds: 3,
                    remoteID: "voice-1"
                ),
                direction: .incoming,
                status: .received,
                createdAt: Date(timeIntervalSince1970: 500)
            ),
            RemoteIMMessage(
                fromUserID: "mac-quark-pc",
                toUserID: "ios-master",
                text: "report.md",
                fileAttachment: RemoteIMFileAttachment(
                    localFilePath: fileURL.path,
                    fileName: "report.md",
                    mimeType: "text/markdown",
                    remoteID: "file-1",
                    sizeBytes: 128
                ),
                direction: .incoming,
                status: .received,
                createdAt: Date(timeIntervalSince1970: 501)
            ),
            RemoteIMMessage(
                remoteID: "sdk-video-message-1",
                fromUserID: "mac-quark-pc",
                toUserID: "ios-master",
                text: "[视频消息 18s]",
                videoAttachment: RemoteIMVideoAttachment(
                    localPath: videoURL.path,
                    coverPath: coverURL.path,
                    durationSeconds: 18,
                    width: 1920,
                    height: 1080,
                    sizeBytes: 8_192
                ),
                direction: .incoming,
                status: .received,
                createdAt: Date(timeIntervalSince1970: 502)
            )
        ]

        try persist(messages, in: store)

        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            messages
        )
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc").first?.remoteID,
            "sdk-file-message-1"
        )
    }

    /// 验证新图片引用以相对路径保存到应用支持目录。
    /// 重新读取后仍能解析，避免沙盒路径变化造成附件失效。
    func testPersistsNewApplicationSupportImageAsRelativeReference() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }

        let fileName = "persistent-image-\(UUID().uuidString).png"
        let persistentURL = RemoteIMMediaStorage.fileURL(category: .outgoingImages, fileName: fileName)
        let bytes = Data([0x89, 0x50, 0x4E, 0x47])
        try bytes.write(to: persistentURL)
        defer { try? FileManager.default.removeItem(at: persistentURL) }

        let message = RemoteIMMessage(
            remoteID: "legacy-cache-image",
            fromUserID: "ios-master",
            toUserID: "peer-a",
            text: "[图片消息] \(fileName)",
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: persistentURL.path,
                width: 1,
                height: 1,
                sizeBytes: bytes.count
            ),
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 550)
        )

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        try persist([message], in: store)
        let loaded = try XCTUnwrap(
            conversationMessages(in: store, peerUserID: "peer-a").first
        )

        XCTAssertEqual(loaded.imageAttachment?.localFilePath, persistentURL.path)
        XCTAssertEqual(try Data(contentsOf: persistentURL), bytes)

        let databaseURL = directoryURL.appendingPathComponent("messages.sqlite3")
        var database: OpaquePointer?
        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let openedDatabase = try XCTUnwrap(database)
        defer { sqlite3_close(openedDatabase) }
        var statement: OpaquePointer?
        XCTAssertEqual(
            sqlite3_prepare_v2(openedDatabase, "SELECT image_attachment FROM messages LIMIT 1", -1, &statement, nil),
            SQLITE_OK
        )
        let openedStatement = try XCTUnwrap(statement)
        defer { sqlite3_finalize(openedStatement) }
        XCTAssertEqual(sqlite3_step(openedStatement), SQLITE_ROW)
        let storedJSON = sqlite3_column_text(openedStatement, 0).map { String(cString: $0) } ?? ""
        let storedAttachment = try JSONDecoder().decode(
            RemoteIMImageAttachment.self,
            from: try XCTUnwrap(storedJSON.data(using: .utf8))
        )
        XCTAssertEqual(storedAttachment.localFilePath, "Outgoing/Images/\(fileName)")
        XCTAssertFalse(storedJSON.contains("/Library/Caches/"))
    }

    func testRejectsLegacyAbsoluteMediaPathWithoutMigration() throws {
        let fileName = "legacy-image-\(UUID().uuidString).png"
        let legacyDirectory = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
            .appendingPathComponent("RemoteIMPickedImage", isDirectory: true)
        try FileManager.default.createDirectory(at: legacyDirectory, withIntermediateDirectories: true)
        let legacyURL = legacyDirectory.appendingPathComponent(fileName)
        let bytes = Data([1, 1, 1])
        try bytes.write(to: legacyURL)
        defer { try? FileManager.default.removeItem(at: legacyURL) }

        XCTAssertEqual(
            RemoteIMMediaStorage.persistentReference(for: legacyURL.path, category: .outgoingImages),
            ""
        )
        XCTAssertEqual(
            RemoteIMMediaStorage.resolvedPath(from: legacyURL.path, category: .outgoingImages),
            ""
        )
        XCTAssertEqual(try Data(contentsOf: legacyURL), bytes)
    }

    func testMigratesLegacyJSONHistoryIntoSQLite() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)

        let message = RemoteIMMessage(
            id: UUID(uuidString: "66666666-6666-6666-6666-666666666666")!,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "旧历史消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 600)
        )
        let legacyURL = directoryURL.appendingPathComponent("1600148979__ios-master.json")
        let legacyHistory = LegacyStoredChatHistory(
            schemaVersion: 1,
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            messages: [message]
        )
        try JSONEncoder().encode(legacyHistory).write(to: legacyURL, options: .atomic)

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "mac-quark-pc"),
            [message]
        )
        XCTAssertFalse(FileManager.default.fileExists(atPath: legacyURL.path))

        let reopenedStore = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        XCTAssertEqual(
            try conversationMessages(in: reopenedStore, peerUserID: "mac-quark-pc"),
            [message]
        )
    }

    func testLegacyMigrationDoesNotOverwriteNewerSQLiteMessageState() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)

        let messageID = UUID(uuidString: "abababab-abab-abab-abab-abababababab")!
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let sentMessage = RemoteIMMessage(
            id: messageID,
            fromUserID: "ios-master",
            toUserID: "peer-a",
            text: "已发送",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 700)
        )
        try persist([sentMessage], in: store)

        let stalePendingMessage = RemoteIMMessage(
            id: messageID,
            fromUserID: "ios-master",
            toUserID: "peer-a",
            text: "待发送",
            direction: .outgoing,
            status: .pending,
            createdAt: Date(timeIntervalSince1970: 699)
        )
        let legacyURL = directoryURL.appendingPathComponent("1600148979__ios-master.json")
        try JSONEncoder().encode(
            LegacyStoredChatHistory(
                schemaVersion: 1,
                sdkAppID: 1_600_148_979,
                ownerUserID: "ios-master",
                messages: [stalePendingMessage]
            )
        ).write(to: legacyURL, options: .atomic)

        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-a"),
            [sentMessage]
        )
        XCTAssertFalse(FileManager.default.fileExists(atPath: legacyURL.path))
    }

    func testOpeningFutureSchemaDoesNotDowngradeUserVersion() throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        try persist([makeMessage(idSuffix: 51, peer: "peer-a", time: 51)], in: store)

        let databaseURL = directoryURL.appendingPathComponent("messages.sqlite3")
        var database: OpaquePointer?
        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let openedDatabase = try XCTUnwrap(database)
        try executeSQLite(openedDatabase, sql: "PRAGMA user_version = 99")
        XCTAssertEqual(sqlite3_close(openedDatabase), SQLITE_OK)
        database = nil

        _ = try conversationMessages(in: store, peerUserID: "peer-a")

        XCTAssertEqual(sqlite3_open(databaseURL.path, &database), SQLITE_OK)
        let reopenedDatabase = try XCTUnwrap(database)
        defer { sqlite3_close(reopenedDatabase) }
        var statement: OpaquePointer?
        XCTAssertEqual(sqlite3_prepare_v2(reopenedDatabase, "PRAGMA user_version", -1, &statement, nil), SQLITE_OK)
        let openedStatement = try XCTUnwrap(statement)
        defer { sqlite3_finalize(openedStatement) }
        XCTAssertEqual(sqlite3_step(openedStatement), SQLITE_ROW)
        XCTAssertEqual(sqlite3_column_int(openedStatement, 0), 99)
    }

    func testEmptySummaryRequestStillMigratesLegacyHistory() async throws {
        let directoryURL = makeTemporaryDirectoryURL()
        defer { try? FileManager.default.removeItem(at: directoryURL) }
        try FileManager.default.createDirectory(at: directoryURL, withIntermediateDirectories: true)

        let message = makeMessage(idSuffix: 31, peer: "peer-a", time: 31)
        let legacyURL = directoryURL.appendingPathComponent("1600148979__ios-master.json")
        try JSONEncoder().encode(
            LegacyStoredChatHistory(
                schemaVersion: 1,
                sdkAppID: 1_600_148_979,
                ownerUserID: "ios-master",
                messages: [message]
            )
        ).write(to: legacyURL, options: .atomic)

        let store = LocalChatHistoryStore(baseDirectoryURL: directoryURL)
        let summaries = try await store.makePersistence().loadConversationSummaries(
            sdkAppID: 1_600_148_979,
            ownerUserID: "ios-master",
            peerUserIDs: []
        )

        XCTAssertTrue(summaries.isEmpty)
        XCTAssertFalse(FileManager.default.fileExists(atPath: legacyURL.path))
        XCTAssertEqual(
            try conversationMessages(in: store, peerUserID: "peer-a"),
            [message]
        )
    }

    private func makeTemporaryDirectoryURL() -> URL {
        FileManager.default.temporaryDirectory
            .appendingPathComponent("maichat-history-\(UUID().uuidString)", isDirectory: true)
    }

    private func persist(
        _ messages: [RemoteIMMessage],
        in store: LocalChatHistoryStore,
        sdkAppID: Int? = 1_600_148_979,
        ownerUserID: String = "ios-master"
    ) throws {
        _ = try store.applyMutations(
            [
                .upsert(
                    messages,
                    sdkAppID: sdkAppID,
                    ownerUserID: ownerUserID
                ),
            ]
        )
    }

    private func conversationMessages(
        in store: LocalChatHistoryStore,
        peerUserID: String,
        sdkAppID: Int? = 1_600_148_979,
        ownerUserID: String = "ios-master"
    ) throws -> [RemoteIMMessage] {
        try store.loadConversationPage(
            sdkAppID: sdkAppID,
            ownerUserID: ownerUserID,
            peerUserID: peerUserID,
            before: nil,
            limit: 1_000
        ).messages
    }

    private func executeSQLite(_ database: OpaquePointer, sql: String) throws {
        var errorPointer: UnsafeMutablePointer<CChar>?
        let result = sqlite3_exec(database, sql, nil, nil, &errorPointer)
        guard result == SQLITE_OK else {
            let message = errorPointer.map { String(cString: $0) } ?? "unknown SQLite error"
            sqlite3_free(errorPointer)
            throw NSError(
                domain: "LocalChatHistoryStoreTests.SQLite",
                code: Int(result),
                userInfo: [NSLocalizedDescriptionKey: message]
            )
        }
    }

    private func makeMessage(
        idSuffix: Int,
        peer: String,
        time: TimeInterval
    ) -> RemoteIMMessage {
        RemoteIMMessage(
            id: UUID(uuidString: String(format: "10000000-0000-0000-0000-%012d", idSuffix))!,
            fromUserID: peer,
            toUserID: "ios-master",
            text: "\(peer)-\(idSuffix)",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: time)
        )
    }
}

final class BackgroundWorkTests: XCTestCase {
    @MainActor
    func testFileAndParsingWorkLeaveMainThreadResponsive() async throws {
        let began = expectation(description: "file work began")
        let mainResponded = expectation(description: "main responded while file worker was busy")
        let release = DispatchSemaphore(value: 0)
        let fileTask = Task {
            try await RemoteIMBackgroundWork.file {
                XCTAssertFalse(Thread.isMainThread)
                began.fulfill()
                XCTAssertEqual(release.wait(timeout: .now() + 5), .success)
                return 42
            }
        }
        await fulfillment(of: [began], timeout: 5)
        DispatchQueue.main.async { mainResponded.fulfill(); release.signal() }
        await fulfillment(of: [mainResponded], timeout: 5)
        let value = try await fileTask.value
        XCTAssertEqual(value, 42)
        let parsingIsMain = try await RemoteIMBackgroundWork.parse { Thread.isMainThread }
        let metadataIsMain = try await RemoteIMBackgroundWork.metadata { Thread.isMainThread }
        XCTAssertFalse(parsingIsMain)
        XCTAssertFalse(metadataIsMain)
    }

    @MainActor
    func testCancellationPreventsObsoleteQueuedFileWork() async throws {
        let began = expectation(description: "first file work began")
        let release = DispatchSemaphore(value: 0)
        let first = Task {
            try await RemoteIMBackgroundWork.file {
                began.fulfill()
                XCTAssertEqual(release.wait(timeout: .now() + 5), .success)
            }
        }
        await fulfillment(of: [began], timeout: 5)
        let obsolete = Task {
            try await RemoteIMBackgroundWork.file {
                XCTFail("Cancelled work must not read or write files")
            }
        }
        await Task.yield()
        obsolete.cancel()
        release.signal()
        try await first.value
        do { try await obsolete.value; XCTFail("Expected cancellation") }
        catch is CancellationError { }
    }

    @MainActor
    func testAudioWorkerHasRunningRunLoopAndPreservesControlOrder() async throws {
        let began = expectation(description: "audio start began")
        let stopped = expectation(description: "audio stop executed")
        let timerFired = expectation(description: "audio run loop delivered timer")
        let release = DispatchSemaphore(value: 0)
        RemoteIMBackgroundWork.audioQueue.async {
            XCTAssertFalse(Thread.isMainThread)
            RemoteIMBackgroundWork.audioQueue.assertCurrent()
            began.fulfill()
            XCTAssertEqual(release.wait(timeout: .now() + 5), .success)
        }
        await fulfillment(of: [began], timeout: 5)
        RemoteIMBackgroundWork.audioQueue.async {
            RemoteIMBackgroundWork.audioQueue.assertCurrent()
            stopped.fulfill()
            Timer.scheduledTimer(withTimeInterval: 0.01, repeats: false) { _ in
                XCTAssertFalse(Thread.isMainThread)
                timerFired.fulfill()
            }
        }
        release.signal()
        await fulfillment(of: [stopped, timerFired], timeout: 5, enforceOrder: true)
        let audioIsMain = try await RemoteIMBackgroundWork.audio { Thread.isMainThread }
        XCTAssertFalse(audioIsMain)
    }
}
