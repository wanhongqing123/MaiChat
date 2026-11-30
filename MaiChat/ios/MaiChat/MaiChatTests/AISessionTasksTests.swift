// 文件作用：普通任务数据、原字节分页、编辑差异与 owner/attempt 防串扰契约。
import Foundation
import XCTest
import MaiChatCore

final class AISessionTasksTests: XCTestCase {
    private func metadata(title: String = "Owned task") -> [String: Any] {
        ["task_id": "task_one", "title": title, "status": "scheduled", "revision": 7,
         "execute_at_utc_ms": 1_700_000_000_123 as Int64, "repeat_interval_seconds": 60,
         "last_finished_at_utc_ms": 0, "last_outcome": "", "error": "",
         "error_truncated": false, "message_id": ""]
    }
    private func task(title: String = "Owned task") throws -> AISessionTaskSummary {
        try JSONDecoder().decode(AISessionTaskSummary.self,
            from: JSONSerialization.data(withJSONObject: metadata(title: title)))
    }
    private func page(_ bytes: Data, total: Int, offset: Int, complete: Bool,
                      revision: Int = 7, session: String = "session_one") throws -> AISessionTaskResponse {
        var item = metadata(); item["revision"] = revision
        let value: [String: Any] = ["ok": true, "session_id": session, "requestId": "request_one",
            "task": item, "instruction_base64": bytes.base64EncodedString(),
            "instruction_total_bytes": total, "instruction_offset_bytes": offset,
            "next_offset_bytes": complete ? 0 : offset + bytes.count, "complete": complete]
        let request = try AISessionTaskRequest(action: .get, requestID: "request_one", fields: [
            "task_id": .string("task_one"), "instruction_offset_bytes": .integer(Int64(offset)),
            "expected_revision": .integer(7)])
        return try AISessionTaskResponse.decode(JSONSerialization.data(withJSONObject: value),
            request: request, sessionID: "session_one")
    }
    func testOrdinaryRequestRetainsTypesAndHasNoImplicitForce() throws {
        let request = try AISessionTaskRequest(action: .create, requestID: "request_one", fields: [
            "title": .string("Owned task"), "instruction": .string("Line one\r\nLine two"),
            "execute_at_utc_ms": .integer(1_900_000_000_123), "repeat_interval_seconds": .integer(60)])
        let native = try XCTUnwrap(JSONSerialization.jsonObject(with: request.nativeData(sessionID: "session_one")) as? [String: Any])
        XCTAssertEqual(native["op"] as? String, "session_task_create")
        XCTAssertEqual(native["repeat_interval_seconds"] as? Int, 60)
        XCTAssertEqual(native["instruction"] as? String, "Line one\r\nLine two")
        XCTAssertNil(native["force"]); XCTAssertNil(native["action"])
        let payload = try XCTUnwrap(JSONSerialization.jsonObject(with: request.payloadData()) as? [String: Any])
        XCTAssertEqual(payload["action"] as? String, "session_task_create")
        XCTAssertNil(payload["session"]); XCTAssertNil(payload["op"])
        XCTAssertThrowsError(try AISessionTaskRequest(action: .list, requestID: "bad/id"))
        XCTAssertThrowsError(try AISessionTaskRequest(action: .list, requestID: "valid", fields: ["session": .string("other")]))
    }
    func testOrdinaryListDoesNotInventTotalOrOffsetFields() throws {
        let request = try AISessionTaskRequest(action: .list, requestID: "request_one")
        let data = Data(#"{"ok":true,"session_id":"session_one","requestId":"request_one","tasks":[],"has_more":false,"next_offset":0}"#.utf8)
        let response = try AISessionTaskResponse.decode(data, request: request, sessionID: "session_one")
        XCTAssertEqual(response.tasks?.count, 0)
        XCTAssertNil(response.total); XCTAssertNil(response.offset)
    }
    func testInstructionJoinsOriginalBytesBeforeUTF8Decode() throws {
        let original = Data((String(repeating: "a", count: 4095) + "中🙂\r\nSecond line").utf8)
        var pages = AISessionTaskInstructionPages(taskID: "task_one", revision: 7)
        try pages.append(page(original.prefix(4096), total: original.count, offset: 0, complete: false))
        XCTAssertThrowsError(try pages.text())
        try pages.append(page(original.dropFirst(4096), total: original.count, offset: 4096, complete: true))
        XCTAssertEqual(Data(try pages.text().utf8), original)
        XCTAssertTrue(pages.isComplete)
    }
    func testChangedRevisionAndCursorCannotMixPages() throws {
        var pages = AISessionTaskInstructionPages(taskID: "task_one", revision: 7)
        try pages.append(page(Data("abc".utf8), total: 6, offset: 0, complete: false))
        XCTAssertThrowsError(try page(Data("def".utf8), total: 6, offset: 3, complete: true, revision: 8))
        XCTAssertThrowsError(try pages.append(page(Data("de".utf8), total: 6, offset: 4, complete: true)))
        XCTAssertEqual(pages.nextOffset, 3)
        XCTAssertThrowsError(try pages.text())
        XCTAssertThrowsError(try page(Data("def".utf8), total: 6, offset: 3, complete: true, session: "other"))
    }
    func testCompleteInvalidUTF8DoesNotPublishReplacementText() throws {
        var pages = AISessionTaskInstructionPages(taskID: "task_one", revision: 7)
        try pages.append(page(Data([0xff]), total: 1, offset: 0, complete: true))
        XCTAssertThrowsError(try pages.text())
    }
    func testNoopAndTitleOnlyKeepCRLFAndOverdueTimeUntouched() throws {
        let original = try task()
        let noop = try AISessionTaskEditing.fields(original: original, originalInstruction: "one\r\ntwo",
            title: original.title, instruction: "one\ntwo", executeAtMs: original.executeAtMs,
            repeatSeconds: original.repeatSeconds)
        XCTAssertFalse(AISessionTaskEditing.hasChanges(noop))
        let edited = try AISessionTaskEditing.fields(original: original, originalInstruction: "one\r\ntwo",
            title: String(repeating: "x", count: 240), instruction: "one\ntwo",
            executeAtMs: original.executeAtMs, repeatSeconds: original.repeatSeconds)
        XCTAssertEqual(edited["title"], .string(String(repeating: "x", count: 240)))
        XCTAssertNil(edited["instruction"]); XCTAssertNil(edited["execute_at_utc_ms"])
        XCTAssertNil(edited["repeat_interval_seconds"])
        XCTAssertThrowsError(try AISessionTaskEditing.fields(original: original, originalInstruction: "one",
            title: String(repeating: "x", count: 241), instruction: "one",
            executeAtMs: original.executeAtMs, repeatSeconds: 60))
        let body = try AISessionTaskEditing.fields(original: original, originalInstruction: "one\r\ntwo",
            title: original.title, instruction: "one\nchanged", executeAtMs: original.executeAtMs, repeatSeconds: 60)
        XCTAssertEqual(body["instruction"], .string("one\r\nchanged"))
    }
    func testRetryIdentityIsStableOnlyForIdenticalPayload() throws {
        var retry = AISessionTaskRetryIdentity()
        let a = try AISessionTaskRequest.fingerprint(action: .cancel, fields: ["task_id": .string("task_one")])
        let first = retry.requestID(for: a)
        XCTAssertEqual(first, retry.requestID(for: a))
        let b = try AISessionTaskRequest.fingerprint(action: .cancel, fields: ["task_id": .string("task_two")])
        XCTAssertNotEqual(first, retry.requestID(for: b))
    }
    func testOldTimeoutCannotSettleNewAttemptButBoundBusinessReceiptCan() {
        let owner = AISessionTaskOwner(accountID: "account", sessionID: "session_one", slot: "mac",
            loginSessionID: "owner_login", selectionGeneration: 2, submissionGeneration: 4, displayName: "Owned Mac")
        let old = AISessionTaskAttemptFence(owner: owner, requestID: "request_one")
        let latest = AISessionTaskAttemptFence(owner: owner, requestID: "request_one")
        XCTAssertFalse(latest.acceptsFailure(attempt: old.attempt))
        XCTAssertTrue(latest.acceptsFailure(attempt: latest.attempt))
        XCTAssertTrue(latest.acceptsReceipt(currentOwner: owner, slot: "mac", login: "owner_login",
            session: "session_one", requestID: "request_one"))
        XCTAssertFalse(latest.acceptsReceipt(currentOwner: owner, slot: "mac", login: "old_login",
            session: "session_one", requestID: "request_one"))
        XCTAssertFalse(latest.acceptsReceipt(currentOwner: owner, slot: "windows", login: "owner_login",
            session: "session_one", requestID: "request_one"))
        let changed = AISessionTaskOwner(accountID: "other", sessionID: "session_one", slot: "mac",
            loginSessionID: "owner_login", selectionGeneration: 2, submissionGeneration: 5, displayName: "Owned Mac")
        XCTAssertFalse(latest.acceptsReceipt(currentOwner: changed, slot: "mac", login: "owner_login",
            session: "session_one", requestID: "request_one"))
    }
}
