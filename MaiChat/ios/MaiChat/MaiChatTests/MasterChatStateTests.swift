// 文件作用：验证 IM 会话状态、消息排序和未读数的核心规则。
// 验证联系人、消息、引用和未读状态的转换规则。
// 按消息稳定标识校验去重与顺序。
import XCTest
@testable import MaiChatCore

// 轻量测试目标编译消息布局，但不链接 App 的诊断服务。
final class AppDiagnosticLog: @unchecked Sendable {
    // 共用消息布局也写 debug 事件；替身保持正式日志级别的调用契约。
    // Match the levels used by the production scroll observer.
    enum Level { case debug, info, warning }
    static let shared = AppDiagnosticLog()
    func record(level: Level, category: String, event: String, fields: [String: String]) {}
}

final class MasterChatStateTests: XCTestCase {
    private func ownedToolCard(
        key: String = "owned-card", sequence: UInt64 = 0,
        fields: [String: Any] = [:]
    ) throws -> RemoteIMToolCard {
        var object: [String: Any] = [
            "schema": "multi-ai-code-tool-card", "version": 1,
            "cardKey": key, "scopeKey": "owned-scope", "peerId": "owned-peer",
            "sourceSessionId": "owned-session", "threadId": "owned-thread", "turnId": "owned-turn",
            "toolType": "commandExecution", "title": "Owned tool", "phase": "running", "output": "",
            "running": true, "failed": false, "completed": false, "incomplete": false,
            "outputTruncated": false, "sequence": NSNumber(value: sequence),
            "item": ["command": "Owned original command"]
        ]
        object.merge(fields) { _, new in new }
        let json = String(decoding: try JSONSerialization.data(withJSONObject: object, options: .sortedKeys),
                          as: UTF8.self)
        return try XCTUnwrap(RemoteIMToolCard(canonicalJSON: json))
    }

    private func ownedToolMessage(
        _ card: RemoteIMToolCard?, id: UUID = UUID(), createdAt: TimeInterval = 100,
        from: String? = nil, to: String = "owned-owner", direction: RemoteIMMessageDirection = .incoming,
        groupID: String? = nil, quote: RemoteIMQuote? = nil,
        image: RemoteIMImageAttachment? = nil, file: RemoteIMFileAttachment? = nil,
        voice: RemoteIMVoiceAttachment? = nil, video: RemoteIMVideoAttachment? = nil,
        approval: RemoteIMApprovalRequest? = nil, decision: RemoteIMApprovalDecision? = nil
    ) -> RemoteIMMessage {
        RemoteIMMessage(id: id, remoteID: card?.cardKey, fromUserID: from ?? card?.peerID ?? "owned-peer",
                        toUserID: to, groupID: groupID, text: card?.title ?? "Owned ordinary message",
                        quote: quote, voiceAttachment: voice, imageAttachment: image,
                        fileAttachment: file, videoAttachment: video, approvalRequest: approval,
                        approvalDecision: decision, toolCard: card, direction: direction,
                        status: .received, createdAt: Date(timeIntervalSince1970: createdAt))
    }

    func testToolCardDecodesCanonicalDisplayFieldsWithoutCreatingLegacyIdentity() throws {
        let card = try ownedToolCard(sequence: 7, fields: [
            "taskId": "owned-task", "output": "Owned output", "incomplete": true, "outputTruncated": true
        ])
        XCTAssertEqual(card.lastSequence, 7)
        XCTAssertEqual(card.peerID, "owned-peer")
        XCTAssertEqual(card.sourceSessionID, "owned-session")
        XCTAssertEqual(card.threadID, "owned-thread")
        XCTAssertEqual(card.turnID, "owned-turn")
        XCTAssertEqual(card.taskID, "owned-task")
        XCTAssertEqual(card.command, "Owned original command")
        XCTAssertEqual(card.output, "Owned output")
        XCTAssertTrue(card.running)
        XCTAssertTrue(card.incomplete)
        XCTAssertTrue(card.outputTruncated)
        XCTAssertFalse(card.failed)
        XCTAssertFalse(card.completed)
        XCTAssertNil(RemoteIMToolCard(canonicalJSON: "{\"title\":\"Owned legacy record\"}"))
        var object = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(card.canonicalJSON.utf8)) as? [String: Any])
        object["threadId"] = ""
        let missingIdentity = String(decoding: try JSONSerialization.data(withJSONObject: object), as: UTF8.self)
        XCTAssertNil(RemoteIMToolCard(canonicalJSON: missingIdentity))
    }

    func testToolHeadingUsesToolIdentityInsteadOfCommandOrQuerySummary() throws {
        let original = "/bin/zsh -lc \"python3 - <<'PY'\nprint('owned original')\nPY\""
        let shell = try ownedToolCard(fields: ["title": original, "item": ["command": original]])
        XCTAssertEqual(shell.toolName, "shell")
        XCTAssertEqual(shell.command, original)
        XCTAssertEqual(shell.title, original)
        let builtin = try ownedToolCard(fields: ["toolType": "dynamicToolCall", "title": "Owned argument summary",
            "item": ["tool": "file_read"]])
        XCTAssertEqual(builtin.toolName, "file_read")
        let query = try ownedToolCard(fields: ["toolType": "webSearch", "title": "Owned query text",
            "item": ["query": "Owned query text", "tool": 17]])
        XCTAssertEqual(query.toolName, "webSearch")
        let blank = try ownedToolCard(fields: ["item": ["tool": "  ", "command": original]])
        XCTAssertEqual(blank.toolName, "shell")
        let data = try JSONEncoder().encode(ownedToolMessage(shell))
        let restored = try JSONDecoder().decode(RemoteIMMessage.self, from: data)
        XCTAssertEqual(restored.toolCard?.toolName, "shell")
        XCTAssertEqual(restored.toolCard?.command, original)
    }

    func testToolDisplayFieldsRetainStructuredParametersAndUseOnlyReportedDirectories() throws {
        let json = "{\"path\":\"/owned/input.txt\",\"id\":9007199254740993,\"enabled\":false,\"nested\":{\"paths\":[\"a\",\"b\"]}}"
        let fields = ToolCallDisplayFields(canonicalCardJSON:
            "{\"item\":{\"arguments\":\(json),\"cwd\":\"/owned/workspace\",\"exitCode\":0,\"durationMs\":120}}")
        XCTAssertTrue(fields.parameters.contains("/owned/input.txt"))
        XCTAssertTrue(fields.parameters.contains("9007199254740993"))
        XCTAssertTrue(fields.parameters.contains("false"))
        XCTAssertEqual(fields.workingDirectory, "/owned/workspace")
        XCTAssertEqual(fields.metadata, "0.12 秒 · 退出码 0")
        XCTAssertEqual(ToolCallDisplayFields(canonicalCardJSON:
            "{\"item\":{\"durationMs\":true,\"exitCode\":false}}").metadata, "")
        XCTAssertEqual(ToolCallDisplayFields(canonicalCardJSON:
            "{\"item\":{\"durationMs\":-1,\"exitCode\":1.5}}").metadata, "")
        let args = "{\"cmd\":\"printf 'owned'\",\"workdir\":\"relative\",\"max_output_tokens\":256}"
        let requested = ToolCallDisplayFields(toolName: "shell", input: args, output: nil)
        XCTAssertEqual(requested.workingDirectory, "relative")
        XCTAssertTrue(requested.directoryIsRequested)
        XCTAssertTrue(requested.parameters.contains("max_output_tokens"))
        XCTAssertEqual(requested.parameters.components(separatedBy: "printf 'owned'").count, 2)
        let observed = ToolCallDisplayFields(toolName: "shell", input: args,
            output: "{\"initial_working_directory\":\"/owned/actual\"}")
        XCTAssertEqual(observed.workingDirectory, "/owned/actual")
        XCTAssertFalse(observed.directoryIsRequested)
        for raw in ["{\"cmd\":\"owned\",", args + " trailing failure", "[1,2]"] {
            let partial = ToolCallDisplayFields(toolName: "shell", input: raw, output: nil)
            XCTAssertEqual(partial.parameters, raw)
            XCTAssertNil(partial.workingDirectory)
        }
        let other = ToolCallDisplayFields(toolName: "file_read", input: args, output: nil)
        XCTAssertEqual(other.parameters, args)
        XCTAssertNil(other.workingDirectory)
    }

    func testToolCardMessageCodableStoresOnlyCanonicalJSONAndReadsOlderHistory() throws {
        let message = ownedToolMessage(try ownedToolCard(sequence: 3))
        let data = try JSONEncoder().encode(message)
        var object = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(object["toolCardJSON"] as? String, message.toolCard?.canonicalJSON)
        XCTAssertNil(object["toolCard"])
        XCTAssertNil(object["scopeKey"])
        XCTAssertEqual(try JSONDecoder().decode(RemoteIMMessage.self, from: data), message)
        object["toolCardJSON"] = nil
        let legacy = try JSONDecoder().decode(RemoteIMMessage.self,
            from: JSONSerialization.data(withJSONObject: object))
        XCTAssertNil(legacy.toolCard)
        XCTAssertEqual(legacy.id, message.id)
        XCTAssertEqual(legacy.text, message.text)
        let legacyObject = try XCTUnwrap(JSONSerialization.jsonObject(
            with: JSONEncoder().encode(legacy)) as? [String: Any])
        XCTAssertNil(legacyObject["toolCardJSON"])
        let damagedValues: [Any] = ["invalid canonical JSON", ["unexpected": true]]
        for damaged in damagedValues {
            object["toolCardJSON"] = damaged
            let restored = try JSONDecoder().decode(RemoteIMMessage.self,
                from: JSONSerialization.data(withJSONObject: object))
            XCTAssertNil(restored.toolCard)
            XCTAssertEqual(restored.text, message.text)
        }
    }

    func testReadingWindowBoundsCatchUpAndReleasesRemovedTail() {
        let rows = (0..<3000).map { _ in ownedToolMessage(nil) }
        let window = ConversationHistoryWindow()
        var reads = 0
        let page = window.imPage(rows, readingThrough: rows[39].id, id: \.id) {
            reads += 1
            return $0
        }
        XCTAssertEqual(page, Array(rows[20..<60]))
        XCTAssertLessThanOrEqual(reads, 42)
        let latest = window.imPage(rows, readingThrough: UUID(), id: \.id) { $0 }
        XCTAssertEqual(latest, Array(rows.suffix(20)))
    }

    func testVisiblePageProjectsOnlyRecentRowsAndAnEntireBoundaryRun() throws {
        let group = try (0..<4).map { ownedToolMessage(try ownedToolCard(key: "tool-\($0)")) }
        let suffix = (0..<19).map { _ in ownedToolMessage(nil) }
        let rows = Array(repeating: ownedToolMessage(nil), count: 3000) + group + suffix
        var reads = 0
        let lazyRows = rows.lazy.map { message in
            reads += 1
            return message
        }
        let page = ConversationHistoryWindow().imPage(lazyRows)
        XCTAssertEqual(page, group + suffix)
        // One additional lookup determines that the oldest tool group ended.
        XCTAssertEqual(reads, page.count + 1)
        XCTAssertEqual(RemoteIMToolTimelineProjection.rowCount(page[...]), 20)
        XCTAssertEqual(RemoteIMToolTimelineProjection.suffixSize(rows, limit: 20), page.count)
    }

    func testToolTimelineGroupsTypedCardsAndKeepsOriginalIDsOrderAndSummary() throws {
        let first = ownedToolMessage(try ownedToolCard(key: "owned-a"), createdAt: 300)
        let second = ownedToolMessage(try ownedToolCard(key: "owned-b"), createdAt: 100)
        let builtin = ownedToolMessage(try ownedToolCard(key: "owned-c", fields: ["toolType": "webSearch"]))
        let items = RemoteIMToolTimelineProjection.items([first, second, builtin])
        XCTAssertEqual(items.count, 1)
        guard case let .toolGroup(group) = items[0] else { return XCTFail("Expected a typed group") }
        XCTAssertEqual(group.id, first.id)
        XCTAssertEqual(items[0].id, first.id)
        XCTAssertEqual(group.messages.map(\.id), [first.id, second.id, builtin.id])
        XCTAssertEqual(group.summary, "内置工具调用 1 次 · Shell 执行 2 次 · 运行中")
        let appended = ownedToolMessage(try ownedToolCard(key: "owned-d"))
        let extended = RemoteIMToolTimelineProjection.items([first, second, builtin, appended])
        guard case let .toolGroup(updated) = extended[0] else { return XCTFail("Expected an extended group") }
        XCTAssertEqual(updated.id, group.id)
        XCTAssertEqual(updated.identity, group.identity)
        guard case let .toolGroup(single)? = RemoteIMToolTimelineProjection.items([first]).first else {
            return XCTFail("A single typed tool must use the same disclosure layer")
        }
        XCTAssertEqual(single.messages, [first])
        XCTAssertEqual(single.summary, "Shell 执行 1 次 · 运行中")
    }

    func testToolTimelineIdentityFieldsAndMissingTaskFormBoundaries() throws {
        let first = ownedToolMessage(try ownedToolCard(key: "owned-a"))
        for field in ["scopeKey", "peerId", "sourceSessionId", "threadId", "turnId", "taskId"] {
            let next = ownedToolMessage(try ownedToolCard(key: "owned-b", fields: [field: "other-owned-value"]))
            let groups = RemoteIMToolTimelineProjection.items([first, next])
            XCTAssertEqual(groups.count, 2, field)
            for (item, expected) in zip(groups, [first, next]) {
                guard case let .toolGroup(group) = item else { return XCTFail("Expected independent single tool groups") }
                XCTAssertEqual(group.messages, [expected], field)
            }
        }
        let taskA = ownedToolMessage(try ownedToolCard(key: "owned-task-a", fields: ["taskId": "owned-task-a"]))
        let taskB = ownedToolMessage(try ownedToolCard(key: "owned-task-b", fields: ["taskId": "owned-task-b"]))
        XCTAssertEqual(RemoteIMToolTimelineProjection.items([taskA, first, taskB]).count, 3)
        let otherOwner = ownedToolMessage(try ownedToolCard(key: "owned-other-owner"), to: "another-owner")
        XCTAssertEqual(RemoteIMToolTimelineProjection.items([first, otherOwner]).count, 2)
    }

    func testToolTimelineOrdinaryAttachmentApprovalAndQuoteRowsBreakRuns() throws {
        let a = ownedToolMessage(try ownedToolCard(key: "owned-a"))
        let b = try ownedToolCard(key: "owned-boundary")
        let c = ownedToolMessage(try ownedToolCard(key: "owned-c"))
        let boundaries = [
            ownedToolMessage(nil),
            ownedToolMessage(b, image: RemoteIMImageAttachment(localFilePath: "owned-image")),
            ownedToolMessage(b, file: RemoteIMFileAttachment(localFilePath: "owned-file", fileName: "owned.txt", mimeType: "text/plain")),
            ownedToolMessage(b, voice: RemoteIMVoiceAttachment(localFilePath: "owned-voice", durationSeconds: 1)),
            ownedToolMessage(b, video: RemoteIMVideoAttachment(localPath: "owned-video", durationSeconds: 1, width: 2, height: 2, sizeBytes: 4)),
            ownedToolMessage(b, quote: RemoteIMQuote(messageID: "owned-quote", senderID: "owned-peer", digest: "Owned quote", kind: "text")),
            ownedToolMessage(b, approval: RemoteIMApprovalRequest(token: "approval-owned-card", actions: [.approveOnce, .reject])),
            ownedToolMessage(b, decision: RemoteIMApprovalDecision(token: "approval-owned-card", action: .resolved)),
            ownedToolMessage(b, groupID: "owned-group")
        ]
        for boundary in boundaries {
            let projected = RemoteIMToolTimelineProjection.items([a, boundary, c])
            XCTAssertEqual(projected.count, 3)
            XCTAssertEqual(projected[1], .message(boundary))
            for (item, expected) in [(projected[0], a), (projected[2], c)] {
                guard case let .toolGroup(group) = item else { return XCTFail("Boundary must keep independent groups") }
                XCTAssertEqual(group.messages, [expected])
            }
        }
    }

    func testConnectorDoesNotClaimExternalToolsAreBuiltIn() {
        let cards = [(shell: true, phase: "completed", running: false, failed: false),
                     (shell: false, phase: "unknown", running: false, failed: false)]
        XCTAssertEqual(ConversationToolSummary.title(cards, external: true), "工具调用 1 次 · Shell 执行 1 次 · 状态未知")
        XCTAssertEqual(ConversationToolSummary.title(cards), "内置工具调用 1 次 · Shell 执行 1 次 · 状态未知")
    }

    func testTerminalGroupsDistinguishCompleteAndPartialCancellation() {
        for (phases, label) in [(["canceled"], "已取消"), (["interrupted","canceled"], "已取消"),
                                (["completed", "canceled"], "部分取消"), (["declined", "declined"], "已拒绝"),
                                (["completed", "unknown"], "状态未知")] {
            let cards = phases.map { (shell: true, phase: $0, running: false, failed: false) }
            XCTAssertTrue(ConversationToolSummary.title(cards).hasSuffix("· " + label))
        }
    }

    func testToolGroupSummaryUsesExecutionCategoryAndStatusPriority() throws {
        let complete = ["phase": "completed", "running": false, "completed": true] as [String: Any]
        let baseline = ownedToolMessage(try ownedToolCard(key: "owned-complete", fields: complete))
        for (phase, expected) in [("running", "运行中"), ("pending", "等待授权"), ("failed", "有失败"),
                                  ("canceled", "部分取消"), ("declined", "有拒绝"), ("unknown", "状态未知"), ("completed", "已完成")] {
            let current = ownedToolMessage(try ownedToolCard(key: "owned-status", fields: [
                "phase": phase, "running": phase == "running", "failed": phase == "failed", "completed": phase != "running"
            ]))
            guard case let .toolGroup(group) = RemoteIMToolTimelineProjection.items([baseline, current])[0]
            else { return XCTFail("Expected a group") }
            XCTAssertEqual(group.summary, "Shell 执行 2 次 · \(expected)")
        }
        let shellNamedBuiltin = ownedToolMessage(try ownedToolCard(key: "owned-builtin-a", fields: [
            "toolType": "webSearch", "title": "Owned shell wording", "phase": "completed", "running": false, "completed": true
        ]))
        let otherBuiltin = ownedToolMessage(try ownedToolCard(key: "owned-builtin-b", fields: ["toolType": "fileChange"]))
        guard case let .toolGroup(group) = RemoteIMToolTimelineProjection.items([shellNamedBuiltin, otherBuiltin])[0]
        else { return XCTFail("Expected a built-in group") }
        XCTAssertEqual(group.summary, "内置工具调用 2 次 · 运行中")
    }

    func testToolCardUpsertUpdatesStableIDWithoutRepeatingInsertionOrChangingOrder() throws {
        var state = MasterChatState(ownerUserID: "owned-owner")
        try state.upsertFriend(userID: "selected-other-peer")
        state.selectPeer(userID: "selected-other-peer")
        let first = ownedToolMessage(try ownedToolCard(), createdAt: 100)
        XCTAssertTrue(state.upsertToolCardMessage(first))
        XCTAssertEqual(state.selectedPeerID, "selected-other-peer")
        let update = ownedToolMessage(try ownedToolCard(sequence: 1, fields: ["output": "Owned incremental output"]),
                                     id: first.id, createdAt: 500)
        XCTAssertFalse(state.upsertToolCardMessage(update))
        XCTAssertFalse(state.upsertToolCardMessage(update))
        XCTAssertFalse(state.upsertToolCardMessage(first))
        XCTAssertEqual(state.messageCount(with: "owned-peer"), 1)
        XCTAssertEqual(state.messages.count, 1)
        XCTAssertEqual(state.messages(with: "owned-peer").first?.id, first.id)
        XCTAssertEqual(state.messages(with: "owned-peer").first?.createdAt, first.createdAt)
        XCTAssertEqual(state.message(id: first.id)?.toolCard?.output, "Owned incremental output")
        XCTAssertFalse(state.upsertToolCardMessage(ownedToolMessage(try ownedToolCard(sequence: 2))))
        XCTAssertEqual(state.messageCount(with: "owned-peer"), 1)
    }

    func testToolCardUpsertRejectsWrongOwnerPeerDirectionAndIdentityCollisions() throws {
        let card = try ownedToolCard()
        for rejected in [ownedToolMessage(card, from: "other-peer"), ownedToolMessage(card, to: "other-owner"),
                         ownedToolMessage(card, direction: .outgoing), ownedToolMessage(card, groupID: "owned-group"),
                         ownedToolMessage(nil)] {
            var state = MasterChatState(ownerUserID: "owned-owner")
            XCTAssertFalse(state.upsertToolCardMessage(rejected))
            XCTAssertTrue(state.messages.isEmpty)
            XCTAssertTrue(state.contacts.isEmpty)
        }
        var state = MasterChatState(ownerUserID: "owned-owner")
        let original = ownedToolMessage(card)
        XCTAssertTrue(state.upsertToolCardMessage(original))
        let foreignScope = ownedToolMessage(try ownedToolCard(sequence: 1, fields: ["scopeKey": "other-scope"]), id: original.id)
        XCTAssertFalse(state.upsertToolCardMessage(foreignScope))
        XCTAssertEqual(state.message(id: original.id), original)
    }

    func testToolCardReloadKeepsStableIdentityAndAcceptsLaterUpdatesWithoutNewRows() throws {
        let first = ownedToolMessage(try ownedToolCard(sequence: 2))
        let persisted = try JSONEncoder().encode([first])
        let restored = try JSONDecoder().decode([RemoteIMMessage].self, from: persisted)
        var state = MasterChatState(ownerUserID: "owned-owner", contacts: [], messages: restored)
        let update = ownedToolMessage(try ownedToolCard(sequence: 3, fields: ["output": "Owned restored output"]), id: first.id)
        XCTAssertFalse(state.upsertToolCardMessage(update))
        state.mergeMessages(restored)
        XCTAssertEqual(state.messages.count, 1)
        XCTAssertEqual(state.message(id: first.id)?.toolCard?.lastSequence, 3)
        XCTAssertEqual(state.message(remoteID: first.remoteID)?.toolCard?.output, "Owned restored output")
    }

    func testMachineApprovalTerminalEncodesAsResolvedWireFrame() throws {
        for action in [RemoteIMApprovalAction.resolved, .autoDeclined] {
            let metadata = RemoteIMCloudMetadata(origin: .machine,
                interaction: .approvalDecision(token: "approval-owned-terminal", action: action))
            let data = RemoteIMCloudMetadataCodec.encode(metadata)
            let object = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            let interaction = try XCTUnwrap(object["interaction"] as? [String: Any])
            XCTAssertEqual(interaction["kind"] as? String, "approval-resolved")
            XCTAssertEqual(interaction["outcome"] as? String, action.rawValue)
            XCTAssertNil(interaction["action"])
            XCTAssertEqual(RemoteIMCloudMetadataCodec.decode(data), metadata)
        }
    }
    func testGroupActivationMarkerHasExactWirePayload() {
        let payload = Data(#"{"type":"maichat_group_activation","v":1}"#.utf8)
        XCTAssertEqual(RemoteIMGroupActivationCodec.encode(), payload)
        XCTAssertTrue(RemoteIMGroupActivationCodec.isActivation(payload))
        XCTAssertFalse(RemoteIMGroupActivationCodec.isActivation(
            Data(#"{"type":"maichat_group_activation","v":2}"#.utf8)
        ))
        XCTAssertFalse(RemoteIMGroupActivationCodec.isActivation(Data("ordinary message".utf8)))
    }

    func testOtherLoginReadRequiresLatestMessageInTheSameConversation() throws {
        var state = MasterChatState(ownerUserID: "owner")
        try state.upsertFriend(userID: "alice")
        _ = state.receiveText("first", fromUserID: "alice", remoteID: "mi_first")
        _ = state.receiveGroupText("group", groupID: "alice", fromUserID: "alice", remoteID: "mi_group")
        _ = state.receiveText("second", fromUserID: "alice", remoteID: "mi_last")
        let peer = RemoteIMConversationID.direct("alice")
        XCTAssertNil(state.reconciledUnread(in: peer, latest: "mi_first", local: 2, remote: 0))
        XCTAssertNil(state.reconciledUnread(in: peer, latest: "mi_group", local: 2, remote: 0))
        XCTAssertEqual(state.reconciledUnread(in: .group("alice"), latest: "mi_group", local: 1, remote: 0), 0)
        XCTAssertEqual(state.reconciledUnread(in: peer, latest: "mi_last", local: 2, remote: 1), 1)
        XCTAssertNil(state.reconciledUnread(in: peer, latest: "mi_last", local: 1, remote: 1))
        XCTAssertNil(state.reconciledUnread(in: peer, latest: "mi_last", local: 0, remote: 2))
        XCTAssertNil(state.reconciledUnread(in: peer, latest: "mi_last", local: 2, remote: -1))
    }

    func testGroupMessagesStaySeparateFromDirectConversationsAndSurviveContactRemoval() throws {
        var state = MasterChatState(ownerUserID: "owner")
        try state.upsertFriend(userID: "alice")
        let direct = try state.queueOutgoingText(to: "alice", text: "私聊")
        let group = try state.queueOutgoingGroupText(to: "group-1", text: "群聊")
        let incoming = try XCTUnwrap(state.receiveGroupText(
            "来自 Alice", groupID: "group-1", fromUserID: "alice", remoteID: "group-msg-1"
        ))
        XCTAssertEqual(state.messages(with: "alice"), [direct])
        XCTAssertEqual(state.messages(inGroup: "group-1"), [group, incoming])
        XCTAssertNil(state.contacts.first(where: { $0.userID == "group-1" }))
        state.selectGroup(groupID: "group-1")
        XCTAssertEqual(state.selectedConversation, .group("group-1"))
        state.selectPeer(userID: "alice")
        XCTAssertEqual(state.selectedConversation, .direct("alice"))
        state.removeContactAndMessages(userID: "alice")
        XCTAssertTrue(state.messages(with: "alice").isEmpty)
        XCTAssertEqual(state.messages(inGroup: "group-1"), [group, incoming])
    }

    func testGroupSelfEchoBeforeSendReceiptReconcilesOneRow() throws {
        var state = MasterChatState(ownerUserID: "owner")
        let queued = try state.queueOutgoingGroupText(to: "group-1", text: "你好")
        let echo = try XCTUnwrap(state.receiveGroupText(
            "你好", groupID: "group-1", fromUserID: "owner", remoteID: "sdk-msg-1"
        ))
        try state.reconcileOutgoingGroupDelivery(
            id: queued.id, remoteID: "sdk-msg-1", createdAt: echo.createdAt
        )
        XCTAssertNil(state.message(id: queued.id))
        XCTAssertEqual(state.messages(inGroup: "group-1"), [echo])
    }

    func testFriendLinkCarriesOnlyAccountIDAndRejectsOtherQRTypes() throws {
        let userID = "u0123456789abcdef01234567"
        let url = try XCTUnwrap(MaiChatFriendLink.url(for: userID))
        XCTAssertEqual(MaiChatFriendLink.userID(from: url.absoluteString), userID)
        XCTAssertNil(MaiChatFriendLink.userID(
            from: "maichat://auth/desktop?request_id=123e4567-e89b-42d3-a456-426614174000"))
        XCTAssertNil(MaiChatFriendLink.userID(from: url.absoluteString + "&token=secret"))
        XCTAssertNil(MaiChatFriendLink.url(for: "invalid id"))
    }

    func testActivitySignalRoundTripsAndClampsTTL() throws {
        let signal = try XCTUnwrap(RemoteIMActivitySignal(
            activityID: "turn:task-1",
            kind: .machineTool,
            active: true,
            ttlMilliseconds: 60_000,
            startedAtMilliseconds: 1_700_000_000_000,
            taskStartedAtMilliseconds: 1_699_999_995_000
        ))
        XCTAssertEqual(signal.ttlMilliseconds, 30_000)
        XCTAssertEqual(RemoteIMActivityCodec.decode(RemoteIMActivityCodec.encode(signal)), signal)
        let legacy = Data("""
            {"namespace":"multi-ai-code-activity","version":1,"activityId":"legacy:1",\
            "sequence":1,"kind":"machine-thinking","active":true,\
            "startedAtMs":1700000000000,"taskStartedAtMs":1699999995000,"ttlMs":12000}
            """.utf8)
        XCTAssertNil(RemoteIMActivityCodec.decode(legacy))
        let incompleteCurrent = Data("""
            {"namespace":"multi-ai-code-activity","version":2,"activityId":"incomplete:1",\
            "sequence":1,"kind":"machine-thinking","active":true,"ttlMs":12000}
            """.utf8)
        XCTAssertNil(RemoteIMActivityCodec.decode(incompleteCurrent))
        XCTAssertNil(RemoteIMActivitySignal(
            activityID: "../invalid",
            kind: .humanTyping,
            active: true,
            ttlMilliseconds: 12_000
        ))
    }
    func testPreparedAttachmentsKeepOriginalRecipientAfterSelectionChanges() throws {
        var state = MasterChatState(ownerUserID: "owner")
        try state.upsertFriend(userID: "peer-a")
        try state.upsertFriend(userID: "peer-b")
        state.selectPeer(userID: "peer-a")
        let originalRecipient = try XCTUnwrap(state.selectedPeerID)
        // 附件编码或文件复制仍在进行时切换会话。
        state.selectPeer(userID: "peer-b")
        let voice = try state.queueOutgoingVoice(filePath: "/tmp/voice.m4a", durationSeconds: 1, to: originalRecipient)
        let image = try state.queueOutgoingImage(filePath: "/tmp/image.jpg", to: originalRecipient)
        let video = try state.queueOutgoingVideo(filePath: "/tmp/video.mp4", coverPath: nil,
            durationSeconds: 1, width: 20, height: 20, sizeBytes: 100, to: originalRecipient)
        let file = try state.queueOutgoingFile(filePath: "/tmp/file.md", fileName: "file.md",
            mimeType: "text/markdown", to: originalRecipient)
        XCTAssertEqual([voice, image, video, file].map(\.toUserID), Array(repeating: "peer-a", count: 4))
        XCTAssertTrue(state.messages(with: "peer-b").isEmpty)
        XCTAssertEqual(state.selectedPeerID, "peer-b")
    }

    func testOutgoingMediaCaptionStaysWithItsAttachmentWhenForwarded() throws {
        var state = MasterChatState(ownerUserID: "owner")
        try state.upsertFriend(userID: "alice")
        try state.upsertFriend(userID: "bob")
        let image = try state.queueOutgoingImage(
            filePath: "/tmp/agent-image.png", to: "alice", caption: "  生成的图片  ")
        let video = try state.queueOutgoingVideo(
            filePath: "/tmp/agent-video.mp4", coverPath: nil,
            durationSeconds: 8, width: 1280, height: 720, sizeBytes: 400,
            to: "alice", caption: "生成的视频")
        let file = try state.queueOutgoingFile(
            filePath: "/tmp/agent-audio.mp3", fileName: "agent-audio.mp3",
            mimeType: "audio/mpeg", to: "alice", caption: "生成的音频")
        XCTAssertEqual(state.messages(with: "alice").count, 3)
        XCTAssertEqual([image, video, file].map(\.mediaCaption),
                       ["生成的图片", "生成的视频", "生成的音频"])
        let forwarded = try state.queueForwardedMessage(video, to: "bob")
        XCTAssertEqual(forwarded.text, "生成的视频")
        XCTAssertEqual(forwarded.mediaCaptionForForwarding, "生成的视频")
        XCTAssertNotNil(forwarded.videoAttachment)
        XCTAssertEqual(state.messages(with: "bob").count, 1)
    }

    func testFC1PreservesSourceHunksAndIndependentRows() throws {
        func card(_ action: String, _ content: String, phase: String = "completed") throws -> RemoteIMToolCard {
            let file: [String:Any] = ["path":"App/Login.swift","action":action,"additions":2,"deletions":1]
            let item: [String:Any] = ["tool":"fileChange","file":file,"content":content,"truncated":true]
            return try ownedToolCard(key:action,fields:["item":item,"toolType":"fileChange","phase":phase,
                "running":false,"completed":true])
        }
        let patch = "--- a/file\n+++ b/file\n@@ -2,2 +7,2 @@\n line\n---old\n+++new\n@@ -40 +51 @@\n-x\n+y\n"
        let update = try card("update",patch)
        let change = try XCTUnwrap(update.fileChange)
        XCTAssertTrue(change.truncated && change.succeeded)
        let rows = change.lines()
        XCTAssertEqual(rows.map(\.number),[nil,nil,nil,7,3,8,nil,40,51])
        // Different hunk offsets must survive even on unchanged context lines.
        XCTAssertEqual(rows.map(\.oldNumber),[nil,nil,nil,2,3,nil,nil,40,nil])
        XCTAssertEqual(rows.map(\.newNumber),[nil,nil,nil,7,nil,8,nil,nil,51])
        XCTAssertEqual(rows.map(\.kind),[.header,.header,.header,.neutral,.deletion,.addition,.header,.deletion,.addition])
        let raw = "+source\r\n\r\n-\tline\r\n"
        for action in ["add","delete"] {
            let file = try card(action,raw)
            let lines = try XCTUnwrap(file.fileChange).lines()
            XCTAssertEqual(lines.map { String($0.text) },["+source","","-\tline"])
            XCTAssertEqual(lines.map(\.number),[1,2,3])
            XCTAssertEqual(lines.map(\.oldNumber), action == "delete" ? [1,2,3] : [nil,nil,nil])
            XCTAssertEqual(lines.map(\.newNumber), action == "add" ? [1,2,3] : [nil,nil,nil])
            XCTAssertTrue(lines.allSatisfy { $0.kind == .neutral })
            let messages = [ownedToolMessage(update),ownedToolMessage(file)]
            XCTAssertEqual(RemoteIMToolTimelineProjection.items(messages).count,2)
            XCTAssertEqual(RemoteIMToolTimelineProjection.rowCount(messages[...]),2)
        }
        XCTAssertFalse(try XCTUnwrap(card("update",patch,phase:"declined").fileChange).succeeded)
    }

    func testLegacyHTMLAttachmentDigest() {
        let diff = RemoteIMFileAttachment(
            localFilePath: "/tmp/repo.diff.html",
            fileName: "remote-im-diff-repo-\(String(repeating: "a", count: 64)).html",
            mimeType: "text/html"
        )
        let ordinary = RemoteIMFileAttachment(
            localFilePath: "/tmp/report.html",
            fileName: "report.html",
            mimeType: "text/html"
        )
        XCTAssertEqual(
            RemoteIMAttachmentIntegrity.expectedSHA256(fileName: diff.fileName),
            String(repeating: "a", count: 64)
        )
        XCTAssertNil(RemoteIMAttachmentIntegrity.expectedSHA256(fileName: ordinary.fileName))
    }

    func testNewMessageNotificationPolicyOnlyNotifiesInBackground() {
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: -1), 0)
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: 0), 0)
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: 58), 58)
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: 1_608), 99)
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: false,
            isApplicationActive: false,
            incomingUserID: "peer-a"
        ))
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: true,
            isApplicationActive: true,
            incomingUserID: "peer-a"
        ))
        // 即使前台打开的是别人的会话，也只更新列表/红点，不弹系统横幅。
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: true,
            isApplicationActive: true,
            incomingUserID: "peer-a"
        ))
        XCTAssertTrue(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: true,
            isApplicationActive: false,
            incomingUserID: "peer-a"
        ))
    }

    func testDoNotDisturbSuppressesNewMessageAlertsWithoutChangingBadgePolicy() {
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: true, isApplicationActive: false,
            incomingUserID: "peer-a", doNotDisturb: true
        ))
        XCTAssertTrue(RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: true, isApplicationActive: false,
            incomingUserID: "peer-a", doNotDisturb: false
        ))
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: 12), 12)
    }

    @MainActor func testDoNotDisturbPersistsAndInvalidatesPreparedNotifications() throws {
        let suite = "MaiChat.DNDTests.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let preferences = RemoteIMNotificationPreferences(defaults: defaults)
        XCTAssertFalse(preferences.isDoNotDisturbEnabled)
        let beforeMute = try XCTUnwrap(preferences.prepareNotification())
        XCTAssertTrue(preferences.allowsNotification(beforeMute))
        XCTAssertTrue(preferences.setDoNotDisturb(true))
        XCTAssertNil(preferences.prepareNotification())
        XCTAssertFalse(preferences.allowsNotification(beforeMute))
        XCTAssertTrue(RemoteIMNotificationPreferences(defaults: defaults).isDoNotDisturbEnabled)
        XCTAssertFalse(preferences.setDoNotDisturb(true))
        XCTAssertTrue(preferences.setDoNotDisturb(false))
        XCTAssertFalse(preferences.allowsNotification(beforeMute))
        let afterMute = try XCTUnwrap(preferences.prepareNotification())
        XCTAssertTrue(preferences.allowsNotification(afterMute))
        XCTAssertFalse(RemoteIMNotificationPreferences(defaults: defaults).allowsNotification(afterMute))
        XCTAssertFalse(RemoteIMNotificationPreferences(defaults: defaults).isDoNotDisturbEnabled)
    }

    /// 验证新消息通知只展示用户可读预览。
    /// 本地附件路径不得泄漏到系统通知正文。
    func testNotificationUsesPlainMarkdownBeforeTruncating() {
        let source = "查完了。**没有匹配**，查看[报告](https://example.invalid/private)和 `file_name`"
        let message = RemoteIMMessage(fromUserID: "peer", toUserID: "owner", text: source,
                                      direction: .incoming, status: .received, createdAt: Date())
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.preview(for: message), "查完了。没有匹配，查看报告和 file_name")
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.aggregatedPreview(for: message, pendingCount: 2, limit: 6),
                       "2 条新消息：查完了。没有…")
        XCTAssertEqual(message.text, source)
    }

    func testNewMessageNotificationPreviewDoesNotExposeAttachmentPath() {
        let image = RemoteIMMessage(
            fromUserID: "peer-a",
            toUserID: "ios-user",
            text: "[图片消息] private-photo.png",
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: "/private/account/token/private-photo.png"
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 1)
        )
        let captioned = RemoteIMMessage(
            fromUserID: "peer-a",
            toUserID: "ios-user",
            text: "  请看这张图\n然后回复  ",
            imageAttachment: RemoteIMImageAttachment(localFilePath: "/tmp/photo.png"),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 2)
        )
        let sensitiveFile = RemoteIMMessage(
            fromUserID: "peer-a",
            toUserID: "ios-user",
            text: "[文件消息] 2026年薪资表.xlsx",
            fileAttachment: RemoteIMFileAttachment(
                localFilePath: "/private/hr/2026年薪资表.xlsx",
                fileName: "2026年薪资表.xlsx",
                mimeType: "application/vnd.openxmlformats-officedocument.spreadsheetml.sheet"
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 3)
        )

        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.preview(for: image), "图片消息")
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.preview(for: image).contains("/private"))
        XCTAssertEqual(
            RemoteIMNewMessageNotificationPolicy.preview(for: captioned),
            "请看这张图 然后回复"
        )
        XCTAssertEqual(RemoteIMNewMessageNotificationPolicy.preview(for: sensitiveFile), "文件消息")
        XCTAssertFalse(RemoteIMNewMessageNotificationPolicy.preview(for: sensitiveFile).contains("薪资"))
        XCTAssertEqual(
            RemoteIMNewMessageNotificationPolicy.aggregatedPreview(
                for: captioned,
                pendingCount: 3
            ),
            "3 条新消息：请看这张图 然后回复"
        )

        let longText = RemoteIMMessage(
            fromUserID: "peer-a",
            toUserID: "ios-user",
            text: String(repeating: "x", count: 200),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 4)
        )
        let longPreview = RemoteIMNewMessageNotificationPolicy.preview(for: longText)
        XCTAssertEqual(longPreview.count, 81)
        XCTAssertTrue(longPreview.hasSuffix("…"))
    }
    func testExplicitRecipientSendDoesNotUseSelectedConversation() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertContact(userID: "alice", relation: .friend)
        try state.upsertContact(userID: "bob", relation: .friend)
        state.selectPeer(userID: "alice")

        try state.queueOutgoingText(to: "bob", text: "只发给 Bob")

        XCTAssertTrue(state.messages(with: "alice").isEmpty)
        XCTAssertEqual(state.messages(with: "bob").count, 1)
        XCTAssertEqual(state.messages(with: "bob").first?.toUserID, "bob")
    }

    func testForwardingCreatesNewPlainMessageWithoutChangingSelectedConversation() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertContact(userID: "alice", relation: .friend)
        try state.upsertContact(userID: "bob", relation: .friend)
        state.selectPeer(userID: "alice")
        let source = RemoteIMMessage(
            remoteID: "sdk-original",
            fromUserID: "alice",
            toUserID: "ios-master",
            text: "需要转发的正文",
            quote: RemoteIMQuote(
                messageID: "sdk-quoted",
                senderID: "someone",
                digest: "不应继承的引用",
                kind: "text"
            ),
            approvalRequest: RemoteIMApprovalRequest(
                token: "approval-forwarding-test",
                actions: [.approveOnce, .reject]
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 1)
        )

        let forwarded = try state.queueForwardedMessage(
            source,
            to: "bob",
            now: Date(timeIntervalSince1970: 2)
        )

        XCTAssertEqual(state.selectedPeerID, "alice")
        XCTAssertEqual(forwarded.toUserID, "bob")
        XCTAssertEqual(forwarded.text, "需要转发的正文")
        XCTAssertNil(forwarded.remoteID)
        XCTAssertNil(forwarded.quote)
        XCTAssertNil(forwarded.approvalRequest)
        XCTAssertEqual(forwarded.status, .pending)
        XCTAssertEqual(state.messages(with: "bob"), [forwarded])
    }

    func testBroadcastSelectionDeduplicatesAndTracksGroupTriState() {
        let contacts = [
            RemoteIMContact(userID: "alice", displayName: "Alice", groupName: "同事"),
            RemoteIMContact(userID: "amy", displayName: "Amy", groupName: "同事"),
            RemoteIMContact(userID: "bob", displayName: "Bob"),
        ]
        XCTAssertEqual(
            RemoteIMBroadcastSelectionPolicy.uniqueRecipientIDs(
                [" alice ", "", "bob", "alice", "  "]
            ),
            ["alice", "bob"]
        )
        var selected: Set<String> = ["alice", "bob"]
        XCTAssertEqual(
            RemoteIMBroadcastSelectionPolicy.groupState(
                groupName: "同事", contacts: contacts, selectedUserIDs: selected
            ),
            .partial
        )
        selected = RemoteIMBroadcastSelectionPolicy.settingGroup(
            groupName: "同事",
            contacts: contacts,
            selectedUserIDs: selected,
            selected: true
        )
        XCTAssertEqual(selected, ["alice", "amy", "bob"])
        XCTAssertEqual(
            RemoteIMBroadcastSelectionPolicy.groupState(
                groupName: "同事", contacts: contacts, selectedUserIDs: selected
            ),
            .all
        )
    }

    func testBroadcastDeliveryTrackerNamesEveryFailureWithoutSuccessNoise() {
        var tracker = RemoteIMBroadcastDeliveryTracker(total: 3)
        tracker.record(userID: "alice", succeeded: false)
        tracker.record(userID: "bob", succeeded: true)
        tracker.record(userID: " carol ", succeeded: false)

        XCTAssertEqual(tracker.total, 3)
        XCTAssertEqual(tracker.failedUserIDs, ["alice", "carol"])
    }

    func testBroadcastRecipientFilterDoesNotMutateSelectionAndKeepsGroupTotal() {
        let contacts = [
            RemoteIMContact(userID: "alice", displayName: "Alice", groupName: "同事"),
            RemoteIMContact(userID: "amy", displayName: "Amy", groupName: "同事"),
            RemoteIMContact(userID: "carol", displayName: "Carol", groupName: "家人"),
            RemoteIMContact(userID: "bob", displayName: "Bob"),
        ]
        var pickerState = RemoteIMBroadcastRecipientPickerState()
        pickerState.toggleGroup(groupName: "同事", contacts: contacts)
        pickerState.setFilterText("ali")

        let items = pickerState.visibleItems(
            groups: [
                RemoteIMContactGroup(name: "同事", sortOrder: 0),
                RemoteIMContactGroup(name: "家人", sortOrder: 1),
            ],
            contacts: contacts
        )

        XCTAssertEqual(pickerState.selectedUserIDs, ["alice", "amy"])
        XCTAssertEqual(items, [
            .group(name: "同事", memberCount: 2),
            .contact(contacts[0], indented: true),
        ])
        pickerState.setFilterText("")
        XCTAssertEqual(pickerState.selectedUserIDs, ["alice", "amy"])
    }

    func testAvatarWatchUpdatesOnlyExistingContactsAndPreservesSelection() throws {
        var state = MasterChatState(ownerUserID: "owner")
        try state.upsertContact(userID: "alice", relation: .friend, displayName: "Alice")
        try state.upsertContact(userID: "bob", relation: .friend, avatarURL: "old")
        XCTAssertTrue(state.createContactGroup(name: "同事"))
        XCTAssertTrue(state.setContactGroup(userID: "alice", groupName: "同事"))
        state.selectPeer(userID: "bob")
        state.selectGroup(groupID: "project")
        let urls = ["alice": "new", "bob": "", "removed": "obsolete"]
        var expected = state.contacts
        let alice = try XCTUnwrap(expected.firstIndex { $0.userID == "alice" })
        expected[alice].avatarURL = "new"
        XCTAssertTrue(state.updateContactAvatars(urls))
        XCTAssertFalse(state.updateContactAvatars(urls))
        XCTAssertEqual(state.contacts, expected)
        XCTAssertEqual(state.selectedPeerID, "bob")
        XCTAssertEqual(state.selectedGroupID, "project")
    }

    func testContactGroupsRenameDeleteAndPreserveProfileAssignments() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        XCTAssertTrue(state.createContactGroup(name: " 同事 "))
        XCTAssertTrue(state.createContactGroup(name: "未分组"))
        XCTAssertFalse(state.createContactGroup(name: "同事"))
        XCTAssertFalse(state.createContactGroup(name: "  "))
        try state.upsertContact(userID: "mac-office", relation: .friend, displayName: "Mac")
        XCTAssertTrue(state.setContactGroup(userID: "mac-office", groupName: "同事"))

        try state.upsertContact(
            userID: "mac-office",
            relation: .friend,
            displayName: "办公室电脑",
            avatarURL: "https://example.com/avatar.png"
        )
        XCTAssertEqual(state.contacts.first?.groupName, "同事")
        XCTAssertTrue(state.renameContactGroup(from: "同事", to: "工作"))
        XCTAssertEqual(state.contacts.first?.groupName, "工作")
        XCTAssertFalse(state.renameContactGroup(from: "工作", to: "未分组"))
        XCTAssertTrue(state.deleteContactGroup(name: "工作"))
        XCTAssertEqual(state.contacts.first?.groupName, "")
        XCTAssertEqual(state.contactGroups.map(\.name), ["未分组"])
    }

    func testContactGroupInitializationSelfHealsDanglingAssignmentsAndSortsStably() {
        let state = MasterChatState(
            ownerUserID: "ios-master",
            contacts: [
                RemoteIMContact(userID: "a", displayName: "A", groupName: "幽灵组"),
                RemoteIMContact(userID: "b", displayName: "B", groupName: "同事"),
            ],
            contactGroups: [
                RemoteIMContactGroup(name: "家人", sortOrder: 2),
                RemoteIMContactGroup(name: "同事", sortOrder: 1),
            ],
            messages: []
        )

        XCTAssertEqual(state.contactGroups.map(\.name), ["同事", "家人"])
        XCTAssertEqual(state.contacts.first(where: { $0.userID == "a" })?.groupName, "")
        XCTAssertEqual(state.contacts.first(where: { $0.userID == "b" })?.groupName, "同事")
    }

    func testLegacyContactJSONDefaultsToUngrouped() throws {
        let data = Data(
            #"{"userID":"mac-office","displayName":"Mac","relation":"friend"}"#.utf8
        )
        let contact = try JSONDecoder().decode(RemoteIMContact.self, from: data)
        XCTAssertEqual(contact.groupName, "")
    }

    func testContactDirectoryIgnoresSavedGroupsAndOmitsManagedDevices() {
        let contacts = [
            RemoteIMContact(userID: "alice", displayName: "Alice"),
            RemoteIMContact(userID: "amy", displayName: "Amy", groupName: "旧分组"),
            RemoteIMContact(userID: "bob", displayName: "Bob", groupName: "已删除"),
            RemoteIMContact(userID: "mac", displayName: "Mac", groupName: "旧分组"),
            RemoteIMContact(userID: "pending", displayName: "Pending")
        ]
        let visible = RemoteIMContactDirectory.visible(contacts,
            accepted: ["alice","amy","bob","mac"], managed: ["mac"])
        XCTAssertEqual(visible.map(\.userID), ["alice","amy","bob"])
        XCTAssertEqual(visible[1].groupName, "旧分组")
    }

    func testApprovalRequestUsesVersionedActionsInsteadOfParsingMessageText() {
        let request = RemoteIMApprovalRequest(
            token: "approval-token-1",
            actions: [.approveOnce, .approvePrefix, .reject]
        )

        XCTAssertEqual(request?.actions.map(\.title), ["同意本次", "同意并记住", "拒绝"])
        XCTAssertEqual(RemoteIMApprovalAction.approveOnce.decisionDisplayText, "审批操作：同意本次")
        XCTAssertTrue(request?.allows(.approvePrefix) == true)
    }

    func testApprovalRequestRejectsInvalidTokensAndActionSets() {
        XCTAssertNil(RemoteIMApprovalRequest(token: "token-1", actions: [.approveOnce, .reject]))
        XCTAssertNil(RemoteIMApprovalRequest(token: "approval-", actions: [.approveOnce, .reject]))
        XCTAssertNil(RemoteIMApprovalRequest(token: "approval-good", actions: [.approveOnce]))
        XCTAssertNil(RemoteIMApprovalRequest(
            token: "approval-good",
            actions: [.approveOnce, .approveOnce, .reject]
        ))
        XCTAssertNil(RemoteIMApprovalRequest(
            token: "approval-good",
            actions: [.approveOnce, .reject, .autoDeclined]
        ))
    }

    func testIncomingApprovalRequestIsStoredOnTheMessage() {
        var state = MasterChatState(ownerUserID: "whq-iphone")
        let request = RemoteIMApprovalRequest(
            token: "approval-token-1",
            actions: [.approveOnce, .reject]
        )!
        let message = state.receiveText(
            "Codex 请求执行一条高风险命令",
            fromUserID: "mac-multi-ai-code",
            remoteID: "approval-message",
            approvalRequest: request,
            now: Date(timeIntervalSince1970: 91)
        )

        XCTAssertEqual(message.approvalRequest, request)
        XCTAssertEqual(state.messages.first?.approvalRequest, request)
    }

    func testOutgoingApprovalDecisionIsStoredOnTheMessage() throws {
        var state = MasterChatState(ownerUserID: "whq-iphone")
        try state.upsertContact(
            userID: "mac-multi-ai-code",
            relation: .friend,
            displayName: "Mac"
        )
        state.selectPeer(userID: "mac-multi-ai-code")

        let message = try state.queueOutgoingApprovalDecision(
            token: "approval-token-1",
            action: .approvePrefix,
            now: Date(timeIntervalSince1970: 92)
        )

        XCTAssertEqual(
            message.approvalDecision,
            RemoteIMApprovalDecision(token: "approval-token-1", action: .approvePrefix)
        )
        XCTAssertEqual(state.messages.first?.approvalDecision, message.approvalDecision)
    }

    func testApprovalCloudMetadataV2RoundTripsRequestsAndDecisions() {
        let request = RemoteIMApprovalRequest(
            token: "approval-wire-1",
            actions: [.approveOnce, .approvePrefix, .reject]
        )!
        let requestMetadata = RemoteIMCloudMetadata(
            origin: .machine,
            interaction: .approvalRequest(request)
        )
        let decisionMetadata = RemoteIMCloudMetadata(
            origin: .human,
            interaction: .approvalDecision(token: request.token, action: .approveOnce)
        )

        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(RemoteIMCloudMetadataCodec.encode(requestMetadata)),
            requestMetadata
        )
        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(RemoteIMCloudMetadataCodec.encode(decisionMetadata)),
            decisionMetadata
        )
        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(Data(
                    #"""
                        {"namespace":"multi-ai-code","version":2,"origin":"machine",\#
                        "interaction":{"kind":"approval-request","token":"approval-wire-1",\#
                        "actions":["approve-once","approve-prefix","reject"]}}
                        """#
                        .utf8)),
            requestMetadata
        )
        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(Data(
                    #"""
                        {"namespace":"multi-ai-code","version":2,"origin":"human",\#
                        "interaction":{"kind":"approval-decision","token":"approval-wire-1",\#
                        "action":"approve-once"}}
                        """#
                        .utf8)),
            decisionMetadata
        )
    }

    func testCaptionPlacementMetadataIsOptionalAndDoesNotBumpProtocolVersion() throws {
        let above = RemoteIMCloudMetadata(origin: .human, captionAbove: true)
        let aboveData = RemoteIMCloudMetadataCodec.encode(above)
        let aboveObject = try XCTUnwrap(
            JSONSerialization.jsonObject(with: aboveData) as? [String: Any]
        )
        XCTAssertEqual(aboveObject["version"] as? Int, 2)
        XCTAssertEqual(aboveObject["captionAbove"] as? Bool, true)
        XCTAssertEqual(RemoteIMCloudMetadataCodec.decode(aboveData), above)

        let defaultMetadata = RemoteIMCloudMetadata(origin: .human)
        let defaultData = RemoteIMCloudMetadataCodec.encode(defaultMetadata)
        let defaultObject = try XCTUnwrap(
            JSONSerialization.jsonObject(with: defaultData) as? [String: Any]
        )
        XCTAssertNil(defaultObject["captionAbove"])
        XCTAssertEqual(RemoteIMCloudMetadataCodec.decode(defaultData)?.captionAbove, false)
        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(Data(
                #"{"namespace":"multi-ai-code","version":2,"origin":"human"}"#.utf8
            ))?.captionAbove,
            false
        )
    }

    func testQuoteMetadataRoundTripsAndMalformedQuoteDoesNotPoisonOtherFields() {
        let quote = RemoteIMQuote(
            messageID: "sdk-message-1",
            senderID: "mac",
            digest: "第二步已经完成",
            kind: "text"
        )
        let metadata = RemoteIMCloudMetadata(origin: .human, captionAbove: true, quote: quote)
        XCTAssertEqual(
            RemoteIMCloudMetadataCodec.decode(RemoteIMCloudMetadataCodec.encode(metadata)),
            metadata
        )
        let malformed = RemoteIMCloudMetadataCodec.decode(Data(
            #"{"namespace":"multi-ai-code","version":3,"origin":"human","captionAbove":true,"quote":"broken"}"#.utf8
        ))
        XCTAssertEqual(malformed?.origin, .human)
        XCTAssertEqual(malformed?.captionAbove, true)
        XCTAssertNil(malformed?.quote)
    }

    func testQuoteDigestHidesAttachmentPlaceholdersAndBasenamesFiles() {
        let image = RemoteIMMessage(
            remoteID: "image-sdk",
            fromUserID: "mac",
            toUserID: "ios",
            text: "[图片消息] /private/photo.jpg",
            imageAttachment: RemoteIMImageAttachment(localFilePath: "/private/photo.jpg"),
            direction: .incoming,
            status: .received,
            createdAt: Date()
        )
        XCTAssertEqual(RemoteIMMessageQuotePolicy.quote(for: image)?.digest, "[图片]")

        let file = RemoteIMMessage(
            fromUserID: "mac",
            toUserID: "ios",
            text: "[文件消息] 2026年薪资表.xlsx",
            fileAttachment: RemoteIMFileAttachment(
                localFilePath: "/private/payroll.xlsx",
                fileName: #"C:\薪资\2026年薪资表.xlsx"#,
                mimeType: "application/xlsx"
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date()
        )
        XCTAssertEqual(RemoteIMMessageQuotePolicy.quote(for: file)?.digest, "[文件] 2026年薪资表.xlsx")
    }

    func testRemoteMessageDecodesLegacyHistoryWithoutCaptionPlacement() throws {
        let legacyJSON =
            #"""
                {"id":"44444444-4444-4444-4444-444444444444","fromUserID":"mac","toUserID":"ios","text":"[图片消息]\#
                 photo.png","direction":"incoming","status":"received","createdAt":0}
                """#
        let decoder = JSONDecoder()
        decoder.dateDecodingStrategy = .secondsSince1970
        let message = try decoder.decode(RemoteIMMessage.self, from: Data(legacyJSON.utf8))

        XCTAssertFalse(message.captionAbove)
        let encoded = try JSONEncoder().encode(message)
        let object = try XCTUnwrap(JSONSerialization.jsonObject(with: encoded) as? [String: Any])
        XCTAssertNil(object["captionAbove"])
    }

    func testApprovalCloudMetadataRejectsOldOrWrongDirectionProtocols() {
        XCTAssertNil(RemoteIMCloudMetadataCodec.decode(Data(
            #"{"namespace":"multi-ai-code","version":1,"origin":"machine"}"#.utf8
        )))
        XCTAssertNil(RemoteIMCloudMetadataCodec.decode(Data(
                    #"""
                        {"namespace":"multi-ai-code","version":2,"origin":"human",\#
                        "interaction":{"kind":"approval-request","token":"approval-wire-1",\#
                        "actions":["approve-once","reject"]}}
                        """#
                        .utf8)))
        XCTAssertNil(RemoteIMCloudMetadataCodec.decode(Data(
                    #"""
                        {"namespace":"multi-ai-code","version":2,"origin":"machine",\#
                        "interaction":{"kind":"approval-decision","token":"approval-wire-1",\#
                        "action":"approve-once"}}
                        """#
                        .utf8)))
    }

    func testApprovalResolvedMetadataBecomesAnAuthoritativeIncomingDecision() {
        let autoDeclined = RemoteIMCloudMetadataCodec.decode(Data(
                #"""
                    {"namespace":"multi-ai-code","version":2,"origin":"machine",\#
                    "interaction":{"kind":"approval-resolved","token":"approval-wire-1","outcome":"auto-declined"}}
                    """#
                    .utf8))
        XCTAssertEqual(
            autoDeclined?.approvalDecision,
            RemoteIMApprovalDecision(token: "approval-wire-1", action: .autoDeclined)
        )
        XCTAssertNil(RemoteIMCloudMetadataCodec.decode(Data(
                    #"""
                        {"namespace":"multi-ai-code","version":2,"origin":"human",\#
                        "interaction":{"kind":"approval-resolved","token":"approval-wire-1",\#
                        "outcome":"auto-declined"}}
                        """#
                        .utf8)))
    }

    func testPeerPolicyRejectsBlankAndCurrentLoginAccount() {
        XCTAssertFalse(RemoteIMPeerPolicy.isValidPeer(userID: "", ownerUserID: "whq-iphone"))
        XCTAssertFalse(
            RemoteIMPeerPolicy.isValidPeer(
                userID: " whq-iphone ",
                ownerUserID: "whq-iphone"
            )
        )
        XCTAssertTrue(
            RemoteIMPeerPolicy.isValidPeer(
                userID: "mac-multi-ai-code",
                ownerUserID: "whq-iphone"
            )
        )
    }

    func testInitializationDropsCurrentAccountContactAndSelfConversation() {
        let selfMessage = RemoteIMMessage(
            remoteID: "self-sync-message",
            fromUserID: "whq-iphone",
            toUserID: "whq-iphone",
            text: "这条是同账号多端同步，不是收到的消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 100)
        )
        let peerMessage = RemoteIMMessage(
            remoteID: "peer-message",
            fromUserID: "mac-multi-ai-code",
            toUserID: "whq-iphone",
            text: "正常好友消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 110)
        )

        let state = MasterChatState(
            ownerUserID: "whq-iphone",
            contacts: [
                RemoteIMContact(
                    userID: "whq-iphone",
                    displayName: "whq-iphone",
                    relation: .friend
                ),
                RemoteIMContact(
                    userID: "mac-multi-ai-code",
                    displayName: "mac-multi-ai-code",
                    relation: .friend
                ),
            ],
            messages: [selfMessage, peerMessage],
            selectedPeerID: "whq-iphone"
        )

        XCTAssertEqual(state.contacts.map(\.userID), ["mac-multi-ai-code"])
        XCTAssertEqual(state.messages, [peerMessage])
        XCTAssertEqual(state.selectedPeerID, "mac-multi-ai-code")
        XCTAssertTrue(state.messages(with: "whq-iphone").isEmpty)
    }

    func testCannotAddCurrentLoginAccountAsContact() {
        var state = MasterChatState(ownerUserID: "whq-iphone")

        XCTAssertThrowsError(try state.upsertFriend(userID: " whq-iphone ")) { error in
            XCTAssertEqual(error as? MasterChatStateError, .selfContactNotAllowed)
        }
        XCTAssertTrue(state.contacts.isEmpty)
    }

    func testSelfSyncedIncomingTextDoesNotCreateConversation() {
        var state = MasterChatState(ownerUserID: "whq-iphone")

        state.receiveText(
            "从另一台同账号设备同步过来的已发送消息",
            fromUserID: "whq-iphone",
            remoteID: "self-sync-message"
        )

        XCTAssertTrue(state.contacts.isEmpty)
        XCTAssertTrue(state.messages.isEmpty)
        XCTAssertNil(state.selectedPeerID)
    }

    func testAddsTrustedFriendAndQueuesOutgoingMessage() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        try state.upsertSlave(userID: "mac-quark-pc", displayName: "Quark PC")
        state.selectPeer(userID: "mac-quark-pc")
        let message = try state.queueOutgoingText("帮我看下构建失败", now: Date(timeIntervalSince1970: 100))

        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
        XCTAssertEqual(state.contacts.first?.relation, .friend)
        XCTAssertEqual(state.selectedPeerID, "mac-quark-pc")
        XCTAssertEqual(message.toUserID, "mac-quark-pc")
        XCTAssertEqual(message.direction, .outgoing)
        XCTAssertEqual(message.status, .pending)
        XCTAssertEqual(state.messages, [message])
    }

    func testReceivesMarkdownReplyFromSelectedFriend() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertSlave(userID: "mac-quark-pc", displayName: "Quark PC")
        state.selectPeer(userID: "mac-quark-pc")

        let reply = state.receiveText(
            """
            ## 结果

            | 文件 | 状态 |
            | --- | --- |
            | build.log | 失败 |
            """,
            fromUserID: "mac-quark-pc",
            now: Date(timeIntervalSince1970: 120)
        )

        XCTAssertEqual(reply.fromUserID, "mac-quark-pc")
        XCTAssertEqual(reply.direction, .incoming)
        XCTAssertEqual(reply.status, .received)
        XCTAssertEqual(reply.createdAt, Date(timeIntervalSince1970: 120))
        XCTAssertTrue(reply.text.contains("| 文件 | 状态 |"))
        XCTAssertEqual(state.messages, [reply])
    }

    func testReceivesAICLIOutputWithoutProtocolLabel() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let reply = state.receiveText(
            """
            【AICLI 输出】
            ## 结果

            - **SDK 层**：`sdk-ios`
            - **核心层**：`MediaPlayer`
            """,
            fromUserID: "mac-quark-pc",
            now: Date(timeIntervalSince1970: 121)
        )

        XCTAssertFalse(reply.text.contains("AICLI 输出"))
        XCTAssertTrue(reply.text.hasPrefix("## 结果"))
        XCTAssertTrue(reply.text.contains("- **SDK 层**"))
    }

    func testReceivesHiddenMarkedAICLIOutputWithoutProtocolMarker() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        let hiddenPrefix = "\u{2063}\u{200B}\u{200C}\u{200D}\u{2063}"

        let reply = state.receiveText(
            hiddenPrefix + "构建已通过",
            fromUserID: "mac-quark-pc",
            now: Date(timeIntervalSince1970: 122)
        )

        XCTAssertEqual(reply.text, "构建已通过")
    }

    func testChatDetailSwipeBackOnlyAcceptsLeftEdgeRightDrag() {
        XCTAssertTrue(
            ChatDetailSwipeBackPolicy.shouldReturnToConversationList(
                startX: 12,
                translationWidth: 92,
                translationHeight: 10
            )
        )
        XCTAssertFalse(
            ChatDetailSwipeBackPolicy.shouldReturnToConversationList(
                startX: 54,
                translationWidth: 120,
                translationHeight: 8
            )
        )
        XCTAssertFalse(
            ChatDetailSwipeBackPolicy.shouldReturnToConversationList(
                startX: 12,
                translationWidth: 34,
                translationHeight: 6
            )
        )
        XCTAssertFalse(
            ChatDetailSwipeBackPolicy.shouldReturnToConversationList(
                startX: 12,
                translationWidth: 110,
                translationHeight: 96
            )
        )
    }

    func testUpdatesQueuedMessageStatusAfterDelivery() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertSlave(userID: "mac-quark-pc", displayName: "Quark PC")
        let queued = try state.queueOutgoingText("跑一下测试")

        try state.updateMessageStatus(id: queued.id, status: .sent)

        XCTAssertEqual(state.messages.first?.status, .sent)
    }

    func testQueuesOutgoingVoiceMessageWithPlayableAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")

        let message = try state.queueOutgoingVoice(
            filePath: "/tmp/remote-im-voice.m4a",
            durationSeconds: 6,
            now: Date(timeIntervalSince1970: 130)
        )

        XCTAssertEqual(message.text, "[语音消息 6s]")
        XCTAssertEqual(message.voiceAttachment?.localFilePath, "/tmp/remote-im-voice.m4a")
        XCTAssertEqual(message.voiceAttachment?.durationSeconds, 6)
        XCTAssertEqual(message.direction, .outgoing)
        XCTAssertEqual(message.status, .pending)
        XCTAssertEqual(state.messages, [message])
    }

    func testReceivesVoiceMessageWithPlayableAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let message = state.receiveVoice(
            filePath: "/tmp/incoming-voice.m4a",
            durationSeconds: 4,
            fromUserID: "mac-quark-pc",
            remoteID: "voice-uuid",
            now: Date(timeIntervalSince1970: 140)
        )

        XCTAssertEqual(message.text, "[语音消息 4s]")
        XCTAssertEqual(message.voiceAttachment?.localFilePath, "/tmp/incoming-voice.m4a")
        XCTAssertEqual(message.voiceAttachment?.durationSeconds, 4)
        XCTAssertEqual(message.voiceAttachment?.remoteID, "voice-uuid")
        XCTAssertEqual(message.direction, .incoming)
        XCTAssertEqual(message.status, .received)
        XCTAssertEqual(message.createdAt, Date(timeIntervalSince1970: 140))
        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
    }

    func testQueuesOutgoingImageMessageWithLocalAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")

        let message = try state.queueOutgoingImage(
            filePath: "/tmp/outgoing-photo.png",
            width: 640,
            height: 480,
            sizeBytes: 4096,
            now: Date(timeIntervalSince1970: 150)
        )

        XCTAssertEqual(message.text, "[图片消息] outgoing-photo.png")
        XCTAssertEqual(message.imageAttachment?.localFilePath, "/tmp/outgoing-photo.png")
        XCTAssertEqual(message.imageAttachment?.width, 640)
        XCTAssertEqual(message.imageAttachment?.height, 480)
        XCTAssertEqual(message.imageAttachment?.sizeBytes, 4096)
        XCTAssertEqual(message.direction, .outgoing)
        XCTAssertEqual(message.status, .pending)
        XCTAssertEqual(state.messages, [message])
    }

    func testReceivesImageMessageWithLocalAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let message = state.receiveImage(
            filePath: "/tmp/incoming-photo.png",
            fromUserID: "mac-quark-pc",
            remoteID: "image-uuid",
            width: 320,
            height: 240,
            sizeBytes: 2048,
            now: Date(timeIntervalSince1970: 160)
        )

        XCTAssertEqual(message.text, "[图片消息] incoming-photo.png")
        XCTAssertEqual(message.imageAttachment?.localFilePath, "/tmp/incoming-photo.png")
        XCTAssertEqual(message.imageAttachment?.remoteID, "image-uuid")
        XCTAssertEqual(message.imageAttachment?.width, 320)
        XCTAssertEqual(message.imageAttachment?.height, 240)
        XCTAssertEqual(message.imageAttachment?.sizeBytes, 2048)
        XCTAssertEqual(message.direction, .incoming)
        XCTAssertEqual(message.status, .received)
        XCTAssertEqual(message.createdAt, Date(timeIntervalSince1970: 160))
        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
    }

    func testReceivesImageCaptionAndPreservesMetadataPlacement() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let message = state.receiveImage(
            filePath: "/tmp/incoming-photo.png",
            fromUserID: "mac-quark-pc",
            remoteID: "image-caption-uuid",
            caption: "文字应该在图片上面",
            captionAbove: true,
            now: Date(timeIntervalSince1970: 161)
        )

        XCTAssertEqual(message.text, "文字应该在图片上面")
        XCTAssertTrue(message.captionAbove)
        XCTAssertNotNil(message.imageAttachment)
    }

    func testReceivesVideoProgressivelyWithoutDuplicatingMessage() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let metadataMessage = state.receiveVideo(
            filePath: "/tmp/video-1.mp4",
            coverFilePath: nil,
            durationSeconds: 12,
            width: 1280,
            height: 720,
            sizeBytes: 4_096,
            fromUserID: "mac-quark-pc",
            remoteID: "video-uuid",
            now: Date(timeIntervalSince1970: 161)
        )
        let coverMessage = state.receiveVideo(
            filePath: "/tmp/video-1.mp4",
            coverFilePath: "/tmp/video-1.jpg",
            durationSeconds: 12,
            width: 1280,
            height: 720,
            sizeBytes: 4_096,
            fromUserID: "mac-quark-pc",
            remoteID: "video-uuid",
            now: Date(timeIntervalSince1970: 161)
        )

        XCTAssertEqual(state.messages.count, 1)
        XCTAssertEqual(metadataMessage.id, coverMessage.id)
        XCTAssertEqual(coverMessage.text, "[视频消息 12s]")
        XCTAssertEqual(coverMessage.videoAttachment?.localPath, "/tmp/video-1.mp4")
        XCTAssertEqual(coverMessage.videoAttachment?.coverPath, "/tmp/video-1.jpg")
        XCTAssertEqual(coverMessage.videoAttachment?.durationSeconds, 12)
        XCTAssertEqual(coverMessage.videoAttachment?.width, 1280)
        XCTAssertEqual(coverMessage.videoAttachment?.height, 720)
        XCTAssertEqual(coverMessage.videoAttachment?.sizeBytes, 4_096)
        XCTAssertEqual(state.message(remoteID: "video-uuid"), coverMessage)
    }

    func testQueuesOutgoingVideoWithCoverAndMetadata() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")

        let message = try state.queueOutgoingVideo(
            filePath: "/tmp/outgoing-video.mp4",
            coverPath: "/tmp/outgoing-video.jpg",
            durationSeconds: 9,
            width: 1920,
            height: 1080,
            sizeBytes: 12_345,
            now: Date(timeIntervalSince1970: 161.5)
        )

        XCTAssertEqual(message.text, "[视频消息 9s]")
        XCTAssertEqual(message.videoAttachment?.localPath, "/tmp/outgoing-video.mp4")
        XCTAssertEqual(message.videoAttachment?.coverPath, "/tmp/outgoing-video.jpg")
        XCTAssertEqual(message.videoAttachment?.durationSeconds, 9)
        XCTAssertEqual(message.videoAttachment?.width, 1920)
        XCTAssertEqual(message.videoAttachment?.height, 1080)
        XCTAssertEqual(message.videoAttachment?.sizeBytes, 12_345)
        XCTAssertEqual(message.direction, .outgoing)
        XCTAssertEqual(message.status, .pending)
        XCTAssertEqual(state.messages, [message])
    }

    func testVideoPreviewRequiresDownloadedLocalFile() throws {
        let fileURL = FileManager.default.temporaryDirectory
            .appendingPathComponent("maichat-video-\(UUID().uuidString).mp4")
        defer { try? FileManager.default.removeItem(at: fileURL) }
        let message = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "",
            videoAttachment: RemoteIMVideoAttachment(
                localPath: fileURL.path,
                durationSeconds: 5,
                width: 640,
                height: 360,
                sizeBytes: 3
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 162)
        )

        XCTAssertNil(RemoteIMVideoPreviewPolicy.previewItem(for: message))
        try Data([0, 1, 2]).write(to: fileURL)
        XCTAssertEqual(
            RemoteIMVideoPreviewPolicy.previewItem(for: message)?.localFilePath,
            fileURL.path
        )
    }

    func testReceivesMarkdownFileMessageWithLocalAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        let message = state.receiveFile(
            filePath: "/tmp/remote-im/report.md",
            fromUserID: "mac-quark-pc",
            fileName: "report.md",
            mimeType: "text/markdown",
            remoteID: "file-uuid",
            sizeBytes: 4096,
            now: Date(timeIntervalSince1970: 163)
        )

        XCTAssertEqual(message.text, "[文件消息] report.md")
        XCTAssertEqual(message.fileAttachment?.localFilePath, "/tmp/remote-im/report.md")
        XCTAssertEqual(message.fileAttachment?.fileName, "report.md")
        XCTAssertEqual(message.fileAttachment?.mimeType, "text/markdown")
        XCTAssertEqual(message.fileAttachment?.remoteID, "file-uuid")
        XCTAssertEqual(message.fileAttachment?.sizeBytes, 4096)
        XCTAssertTrue(message.isFileMessage)
        XCTAssertEqual(message.direction, .incoming)
        XCTAssertEqual(message.status, .received)
        XCTAssertEqual(message.createdAt, Date(timeIntervalSince1970: 163))
        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
    }

    func testQueuesOutgoingFileMessageWithLocalAttachment() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")

        let message = try state.queueOutgoingFile(
            filePath: "/tmp/report.pdf",
            fileName: "report.pdf",
            mimeType: "application/pdf",
            sizeBytes: 8192,
            now: Date(timeIntervalSince1970: 164)
        )

        XCTAssertEqual(message.text, "[文件消息] report.pdf")
        XCTAssertEqual(message.fileAttachment?.localFilePath, "/tmp/report.pdf")
        XCTAssertEqual(message.fileAttachment?.fileName, "report.pdf")
        XCTAssertEqual(message.fileAttachment?.mimeType, "application/pdf")
        XCTAssertEqual(message.fileAttachment?.sizeBytes, 8192)
        XCTAssertEqual(message.status, .pending)
    }

    func testClearsConversationMessagesWithoutRemovingContact() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")
        _ = try state.queueOutgoingText("hello")

        state.removeMessages(with: "mac-quark-pc")

        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
        XCTAssertEqual(state.selectedPeerID, "mac-quark-pc")
        XCTAssertTrue(state.messages.isEmpty)
    }

    func testDeduplicatesIncomingMessagesByRemoteID() {
        var state = MasterChatState(ownerUserID: "ios-master")

        let first = state.receiveText(
            "first",
            fromUserID: "mac-quark-pc",
            remoteID: "sdk-message-1",
            now: Date(timeIntervalSince1970: 165)
        )
        let duplicate = state.receiveText(
            "duplicate callback",
            fromUserID: "mac-quark-pc",
            remoteID: "sdk-message-1",
            now: Date(timeIntervalSince1970: 166)
        )

        XCTAssertEqual(first, duplicate)
        XCTAssertEqual(state.messages, [first])
    }

    func testAdoptsSDKReceiptForOutgoingMessage() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")
        let queued = try state.queueOutgoingText("hello")
        let serverDate = Date(timeIntervalSince1970: 167)

        try state.updateMessageDelivery(
            id: queued.id,
            remoteID: "sdk-message-2",
            createdAt: serverDate
        )

        XCTAssertEqual(state.messages.first?.remoteID, "sdk-message-2")
        XCTAssertEqual(state.messages.first?.createdAt, serverDate)
        XCTAssertEqual(state.messages.first?.status, .sent)
    }

    func testImagePreviewPolicyCreatesPreviewItemForImageMessage() {
        let messageID = UUID(uuidString: "22222222-2222-2222-2222-222222222222")!
        let message = RemoteIMMessage(
            id: messageID,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "[图片消息] incoming-photo.png",
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: "/tmp/incoming-photo.png",
                remoteID: "image-uuid",
                width: 320,
                height: 240,
                sizeBytes: 2048
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 161)
        )

        let previewItem = RemoteIMImagePreviewPolicy.previewItem(for: message)

        XCTAssertEqual(previewItem?.id, messageID)
        XCTAssertEqual(previewItem?.localFilePath, "/tmp/incoming-photo.png")
    }

    func testImagePreviewPolicyIgnoresNonImageMessage() {
        let message = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "普通文本",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 162)
        )

        XCTAssertNil(RemoteIMImagePreviewPolicy.previewItem(for: message))
    }

    func testPresenceStatusPolicyKeepsOnlyCurrentContacts() {
        let merged = RemoteIMPresenceStatusPolicy.merged(
            current: [
                "mac-online": .offline,
                "stale-contact": .online
            ],
            updates: [
                " mac-online ": .online,
                "mac-offline": .offline,
                "unknown-contact": .online,
                "": .online
            ],
            contactUserIDs: [
                "mac-online",
                "mac-offline"
            ]
        )

        XCTAssertEqual(merged, [
            "mac-online": .online,
            "mac-offline": .offline
        ])
        XCTAssertTrue(RemoteIMPresenceStatus.online.isOnline)
        XCTAssertFalse(RemoteIMPresenceStatus.offline.isOnline)
        XCTAssertFalse(RemoteIMPresenceStatus.unknown.isOnline)
    }

    func testFiltersMessagesByConversationPeer() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertSlave(userID: "mac-quark-pc")
        try state.upsertSlave(userID: "mac-apollo-u3player")

        state.selectPeer(userID: "mac-quark-pc")
        let quarkRequest = try state.queueOutgoingText("看一下 quark")
        let quarkReply = state.receiveText("quark 已处理", fromUserID: "mac-quark-pc")

        state.selectPeer(userID: "mac-apollo-u3player")
        let apolloRequest = try state.queueOutgoingText("看一下 apollo")

        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [quarkRequest, quarkReply])
        XCTAssertEqual(state.messages(with: "mac-apollo-u3player"), [apolloRequest])
        XCTAssertEqual(state.latestMessage(with: "mac-quark-pc"), quarkReply)
    }

    func testConversationMessagesAreReturnedChronologicallyAfterLiveUpdates() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        state.selectPeer(userID: "mac-quark-pc")

        let newest = try state.queueOutgoingText(
            "最新消息",
            now: Date(timeIntervalSince1970: 300)
        )
        let oldest = state.receiveText(
            "最早消息",
            fromUserID: "mac-quark-pc",
            now: Date(timeIntervalSince1970: 100)
        )
        let middle = state.receiveText(
            "中间消息",
            fromUserID: "mac-quark-pc",
            now: Date(timeIntervalSince1970: 200)
        )

        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [oldest, middle, newest])
        XCTAssertEqual(state.latestMessage(with: "mac-quark-pc"), newest)
        XCTAssertEqual(state.messageCount(with: "mac-quark-pc"), 3)
    }

    func testMergesPagedMessagesWithoutDuplicatingConversationSummary() {
        let summary = RemoteIMMessage(
            id: UUID(uuidString: "11111111-1111-1111-1111-111111111111")!,
            remoteID: "remote-summary",
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "最新消息",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 300)
        )
        let earlier = RemoteIMMessage(
            id: UUID(uuidString: "22222222-2222-2222-2222-222222222222")!,
            remoteID: "remote-earlier-page",
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "更早消息",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 100)
        )
        var state = MasterChatState(
            ownerUserID: "ios-master",
            contacts: [],
            messages: [summary]
        )

        state.mergeMessages([earlier, summary])

        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [earlier, summary])
        XCTAssertEqual(state.messages.count, 2)
        XCTAssertEqual(state.contacts.map(\.userID), ["mac-quark-pc"])
    }

    func testHistoryMergeDoesNotRegressNewerInMemoryDeliveryState() throws {
        let messageID = UUID(uuidString: "33333333-3333-3333-3333-333333333333")!
        let stalePending = RemoteIMMessage(
            id: messageID,
            remoteID: "sdk-message",
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "待发送",
            direction: .outgoing,
            status: .pending,
            createdAt: Date(timeIntervalSince1970: 200)
        )
        var currentSent = stalePending
        currentSent.status = .sent
        var state = MasterChatState(
            ownerUserID: "ios-master",
            contacts: [],
            messages: [currentSent]
        )

        state.mergeMessages([stalePending])

        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [currentSent])
    }

    func testConversationIndexRemainsConsistentAfterDeliveryUpdatesAndRemoval() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        try state.upsertFriend(userID: "mac-apollo-u3player")

        state.selectPeer(userID: "mac-quark-pc")
        let pending = try state.queueOutgoingText(
            "正在处理",
            now: Date(timeIntervalSince1970: 300)
        )
        let earlier = state.receiveText(
            "收到",
            fromUserID: "mac-quark-pc",
            remoteID: "remote-earlier",
            now: Date(timeIntervalSince1970: 100)
        )
        state.selectPeer(userID: "mac-apollo-u3player")
        let unrelated = try state.queueOutgoingText(
            "另一个会话",
            now: Date(timeIntervalSince1970: 200)
        )

        try state.updateMessageDelivery(
            id: pending.id,
            remoteID: "remote-pending",
            createdAt: Date(timeIntervalSince1970: 50)
        )

        XCTAssertEqual(state.messages(with: "mac-quark-pc").map(\.id), [pending.id, earlier.id])
        XCTAssertEqual(state.latestMessage(with: "mac-quark-pc")?.id, earlier.id)
        XCTAssertEqual(state.messageCount(with: "mac-quark-pc"), 2)
        XCTAssertEqual(state.messages(with: "mac-apollo-u3player"), [unrelated])

        state.removeMessages(with: "mac-quark-pc")

        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [])
        XCTAssertEqual(state.messageCount(with: "mac-quark-pc"), 0)
        XCTAssertEqual(state.latestMessage(with: "mac-quark-pc"), nil)
        XCTAssertEqual(state.messages(with: "mac-apollo-u3player"), [unrelated])
    }

    func testRemovesContactAndConversationHistory() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertFriend(userID: "mac-quark-pc")
        try state.upsertFriend(userID: "mac-apollo-u3player")

        state.selectPeer(userID: "mac-quark-pc")
        let quarkRequest = try state.queueOutgoingText("看一下 quark")
        let quarkReply = state.receiveText("quark 已处理", fromUserID: "mac-quark-pc")

        state.selectPeer(userID: "mac-apollo-u3player")
        let apolloRequest = try state.queueOutgoingText("看一下 apollo")

        state.removeContactAndMessages(userID: " mac-quark-pc ")

        XCTAssertEqual(state.contacts.map(\.userID), ["mac-apollo-u3player"])
        XCTAssertEqual(state.messages, [apolloRequest])
        XCTAssertEqual(state.messages(with: "mac-quark-pc"), [])
        XCTAssertFalse(state.messages.contains(quarkRequest))
        XCTAssertFalse(state.messages.contains(quarkReply))
        XCTAssertEqual(state.selectedPeerID, "mac-apollo-u3player")
    }

    func testRestoresPersistedConversationMessages() throws {
        let incoming = RemoteIMMessage(
            id: UUID(uuidString: "11111111-1111-1111-1111-111111111111")!,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "处理完成",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 200)
        )
        let outgoing = RemoteIMMessage(
            id: UUID(uuidString: "22222222-2222-2222-2222-222222222222")!,
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "继续看一下",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 210)
        )

        let restored = MasterChatState(
            ownerUserID: " ios-master ",
            contacts: [
                RemoteIMContact(userID: "mac-quark-pc", displayName: "Quark PC")
            ],
            messages: [incoming, outgoing],
            selectedPeerID: "mac-quark-pc"
        )

        XCTAssertEqual(restored.ownerUserID, "ios-master")
        XCTAssertEqual(restored.messages(with: "mac-quark-pc"), [incoming, outgoing])
        XCTAssertEqual(restored.latestMessage(with: "mac-quark-pc"), outgoing)
        XCTAssertEqual(restored.selectedPeerID, "mac-quark-pc")
    }

    func testMessageHistoryRoundTripsThroughJSON() throws {
        let voiceMessage = RemoteIMMessage(
            id: UUID(uuidString: "33333333-3333-3333-3333-333333333333")!,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "[语音消息 4s]",
            voiceAttachment: RemoteIMVoiceAttachment(
                localFilePath: "/tmp/incoming-voice.m4a",
                durationSeconds: 4,
                remoteID: "voice-uuid"
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 220)
        )

        let data = try JSONEncoder().encode([voiceMessage])
        let decoded = try JSONDecoder().decode([RemoteIMMessage].self, from: data)

        XCTAssertEqual(decoded, [voiceMessage])
    }

    func testImageMessageHistoryRoundTripsThroughJSON() throws {
        let imageMessage = RemoteIMMessage(
            id: UUID(uuidString: "44444444-4444-4444-4444-444444444444")!,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "[图片消息] incoming-photo.png",
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: "/tmp/incoming-photo.png",
                remoteID: "image-uuid",
                width: 320,
                height: 240,
                sizeBytes: 2048
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 230)
        )

        let data = try JSONEncoder().encode([imageMessage])
        let decoded = try JSONDecoder().decode([RemoteIMMessage].self, from: data)

        XCTAssertEqual(decoded, [imageMessage])
    }

    func testLegacySlaveContactsAreStoredAsFriends() throws {
        var state = MasterChatState(ownerUserID: "ios-master")

        try state.upsertFriend(userID: "ios-friend")
        try state.upsertSlave(userID: "mac-quark-pc")

        XCTAssertEqual(state.contacts.map(\.userID), ["ios-friend", "mac-quark-pc"])
        XCTAssertEqual(state.contacts.map(\.relation), [.friend, .friend])
    }

    func testAvatarMonogramPrefersNicknameAndFallsBackToUserID() {
        XCTAssertEqual(
            RemoteIMAvatarMonogramPolicy.text(
                displayName: "iPhone User",
                userID: "whq-iphone"
            ),
            "IU"
        )
        XCTAssertEqual(
            RemoteIMAvatarMonogramPolicy.text(
                displayName: "钟颖娟",
                userID: "whq-iphone"
            ),
            "颖娟"
        )
        XCTAssertEqual(
            RemoteIMAvatarMonogramPolicy.text(
                displayName: "whq-iphone",
                userID: "whq-iphone"
            ),
            "W"
        )
    }

    func testContactProfileUpdateKeepsUsefulMetadataWhenFallbackIsEmpty() throws {
        var state = MasterChatState(ownerUserID: "ios-master")
        try state.upsertContact(
            userID: "whq-iphone",
            relation: .friend,
            displayName: "iPhone User",
            avatarURL: "https://example.com/avatar.png"
        )

        try state.upsertContact(
            userID: "whq-iphone",
            relation: .friend,
            displayName: "whq-iphone",
            avatarURL: ""
        )

        XCTAssertEqual(state.contacts.first?.displayName, "iPhone User")
        XCTAssertEqual(state.contacts.first?.avatarURL, "https://example.com/avatar.png")
    }

    func testContactAvatarURLRoundTripsThroughJSON() throws {
        let contact = RemoteIMContact(
            userID: "whq-iphone",
            displayName: "iPhone User",
            avatarURL: "https://example.com/avatar.png"
        )

        let data = try JSONEncoder().encode(contact)
        let decoded = try JSONDecoder().decode(RemoteIMContact.self, from: data)

        XCTAssertEqual(decoded, contact)
    }

    func testDraftSubmitPolicyOnlySubmitsSingleReturnEvents() {
        XCTAssertTrue(RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: "\n"))
        XCTAssertTrue(RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: "\r\n"))
        XCTAssertFalse(RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: "hello"))
        XCTAssertFalse(RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: "\n\n"))
        XCTAssertFalse(
            RemoteIMDraftSubmitPolicy.shouldSubmit(
                replacementText: "## 标题\n\n- 第一项\n- 第二项\n"
            )
        )
    }

    func testTimestampTextMatchesDesktopDateRules() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(secondsFromGMT: 8 * 60 * 60)!

        let now = calendar.date(from: DateComponents(
            year: 2026,
            month: 7,
            day: 6,
            hour: 10,
            minute: 0
        ))!
        let today = calendar.date(from: DateComponents(
            year: 2026,
            month: 7,
            day: 6,
            hour: 16,
            minute: 13
        ))!
        let yesterday = calendar.date(from: DateComponents(
            year: 2026,
            month: 7,
            day: 5,
            hour: 23,
            minute: 53
        ))!
        let older = calendar.date(from: DateComponents(
            year: 2026,
            month: 7,
            day: 4,
            hour: 14,
            minute: 18
        ))!

        XCTAssertEqual(
            RemoteIMTimestampTextPolicy.displayText(for: today, now: now, calendar: calendar),
            "16:13"
        )
        XCTAssertEqual(
            RemoteIMTimestampTextPolicy.displayText(for: yesterday, now: now, calendar: calendar),
            "昨天 23:53"
        )
        XCTAssertEqual(
            RemoteIMTimestampTextPolicy.displayText(for: older, now: now, calendar: calendar),
            "7 月 4 日 14:18"
        )
        // 列表与详情分开投影，历史列表不附时分，昨天也显示实际日期。
        XCTAssertEqual(RemoteIMTimestampTextPolicy.conversationListText(for: today, now: now, calendar: calendar), "16:13")
        XCTAssertEqual(RemoteIMTimestampTextPolicy.conversationListText(for: yesterday, now: now, calendar: calendar), "7月5日")
        XCTAssertEqual(RemoteIMTimestampTextPolicy.conversationListText(for: older, now: now, calendar: calendar), "7月4日")
        let lastYear = calendar.date(from: DateComponents(year: 2025, month: 12, day: 31, hour: 23, minute: 59, second: 42))!
        XCTAssertEqual(RemoteIMTimestampTextPolicy.conversationListText(for: lastYear, now: now, calendar: calendar), "2025/12/31")
        let beforeMidnight = calendar.date(from: DateComponents(year: 2026, month: 7, day: 5, hour: 23, minute: 59, second: 59))!
        let afterMidnight = calendar.date(from: DateComponents(year: 2026, month: 7, day: 6, hour: 0, minute: 0, second: 1))!
        XCTAssertEqual(RemoteIMTimestampTextPolicy.conversationListText(for: beforeMidnight, now: afterMidnight, calendar: calendar), "7月5日")
    }

    func testRejectsBlankContactAndBlankOutgoingMessage() {
        var state = MasterChatState(ownerUserID: "ios-master")

        XCTAssertThrowsError(try state.upsertSlave(userID: "   ", displayName: "Blank"))
        XCTAssertThrowsError(try state.queueOutgoingText("   "))
    }

    func testInitialLoginRequiresOnlyUserID() {
        XCTAssertFalse(RemoteIMLoginCredentialPolicy.isComplete(userID: ""))
        XCTAssertTrue(RemoteIMLoginCredentialPolicy.isComplete(userID: "ios-owner"))
    }

    func testInitialLoginValidationExplainsWhyLoginCannotStart() {
        XCTAssertNil(RemoteIMLoginCredentialPolicy.validationError(userID: "ios-owner"))
        XCTAssertEqual(
            RemoteIMLoginCredentialPolicy.validationError(userID: ""),
            "请填写账号 ID"
        )
    }

    func testSavedAccountRestoresMainInterfaceAfterProcessRelaunch() {
        XCTAssertTrue(
            RemoteIMLoginCredentialPolicy.shouldRestoreSavedSession(userID: "ios-owner")
        )
        XCTAssertTrue(
            RemoteIMLoginCredentialPolicy.shouldRestoreSavedSession(userID: "  ios-owner  ")
        )
        XCTAssertFalse(
            RemoteIMLoginCredentialPolicy.shouldRestoreSavedSession(userID: "   ")
        )
        XCTAssertTrue(
            RemoteIMLoginCredentialPolicy.migratedReconnectOnLaunch(
                storedValue: nil,
                userID: "legacy-owner"
            )
        )
        XCTAssertFalse(
            RemoteIMLoginCredentialPolicy.shouldAutoConnectSavedSession(
                userID: "ios-owner",
                reconnectOnLaunch: false
            )
        )
        XCTAssertTrue(
            RemoteIMLoginCredentialPolicy.shouldAutoConnectSavedSession(
                userID: "ios-owner",
                reconnectOnLaunch: true
            )
        )
        XCTAssertFalse(
            RemoteIMLoginCredentialPolicy.shouldAutoConnectSavedSession(
                userID: "   ",
                reconnectOnLaunch: true
            )
        )

        // 首次登录可能在账号已落盘后才失败。用户的点击意图，而非网络结果，
        // 必须让下次冷启动仍可重试。
        let intentAfterFailedLogin = RemoteIMConnectionIntentPolicy.afterUserRequestedConnection()
        XCTAssertTrue(
            RemoteIMLoginCredentialPolicy.shouldAutoConnectSavedSession(
                userID: "new-owner",
                reconnectOnLaunch: intentAfterFailedLogin
            )
        )
        XCTAssertFalse(RemoteIMConnectionIntentPolicy.afterUserDisconnected())
    }

    func testAutomaticAndManualConnectionAttemptsShareOneGate() {
        var gate = RemoteIMConnectionAttemptGate()

        XCTAssertTrue(gate.begin())
        XCTAssertTrue(gate.isInFlight)
        XCTAssertFalse(gate.begin(), "手动入口不应穿过正在等待设置保存的自动连接")

        gate.end()
        XCTAssertFalse(gate.isInFlight)
        XCTAssertTrue(gate.begin(), "前一次连接结束后应允许用户重试")
    }

    func testVoiceModeTransitionPolicyRequiresCleanupOnlyOnChange() {
        XCTAssertFalse(
            RemoteIMVoiceModeTransitionPolicy.requiresCleanup(current: true, target: true)
        )
        XCTAssertFalse(
            RemoteIMVoiceModeTransitionPolicy.requiresCleanup(current: false, target: false)
        )
        XCTAssertTrue(
            RemoteIMVoiceModeTransitionPolicy.requiresCleanup(current: false, target: true)
        )
        XCTAssertTrue(
            RemoteIMVoiceModeTransitionPolicy.requiresCleanup(current: true, target: false)
        )
    }

    func testMessageListAutoScrollPolicyTargetsLatestMessageID() {
        let firstID = UUID(uuidString: "aaaaaaaa-aaaa-aaaa-aaaa-aaaaaaaaaaaa")!
        let latestID = UUID(uuidString: "bbbbbbbb-bbbb-bbbb-bbbb-bbbbbbbbbbbb")!
        let first = RemoteIMMessage(
            id: firstID,
            fromUserID: "ios-master",
            toUserID: "mac-quark-pc",
            text: "第一条",
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 100)
        )
        let latest = RemoteIMMessage(
            id: latestID,
            fromUserID: "mac-quark-pc",
            toUserID: "ios-master",
            text: "最新回复",
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 120)
        )

        XCTAssertEqual(
            MessageListAutoScrollPolicy.latestMessageID(from: [first, latest]),
            latestID
        )
    }

    func testMessageListAutoScrollPolicyIgnoresEmptyMessages() {
        XCTAssertNil(MessageListAutoScrollPolicy.latestMessageID(from: []))
    }

    func testVideoDownloadTrackingFollowsMetadataReadyAndFailureStages() {
        let key = "video-1"
        let downloading = RemoteIMVideoDownloadTrackingPolicy.updatedKeys(
            current: [],
            key: key,
            stage: .metadata,
            fileIsUsable: false
        )
        XCTAssertEqual(downloading, [key])
        XCTAssertEqual(
            RemoteIMVideoDownloadTrackingPolicy.updatedKeys(
                current: downloading,
                key: key,
                stage: .coverReady,
                fileIsUsable: false
            ),
            downloading
        )
        XCTAssertEqual(
            RemoteIMVideoDownloadTrackingPolicy.updatedKeys(
                current: downloading,
                key: key,
                stage: .videoReady,
                fileIsUsable: true
            ),
            []
        )
        XCTAssertEqual(
            RemoteIMVideoDownloadTrackingPolicy.updatedKeys(
                current: downloading,
                key: key,
                stage: .videoFailed,
                fileIsUsable: false
            ),
            []
        )
        XCTAssertEqual(
            RemoteIMVideoDownloadTrackingPolicy.updatedKeys(
                current: [],
                key: key,
                stage: .metadata,
                fileIsUsable: true
            ),
            []
        )
    }

    func testMessageCopyPolicyProvidesSelectableTextAndCompleteMetadata() {
        var calendar = Calendar(identifier: .gregorian)
        calendar.timeZone = TimeZone(secondsFromGMT: 0)!
        let message = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "whq-iphone",
            text: "构建已经完成。",
            fileAttachment: RemoteIMFileAttachment(
                localFilePath: "/tmp/report.md",
                fileName: "report.md",
                mimeType: "text/markdown",
                sizeBytes: 2048
            ),
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 1_750_000_000)
        )

        XCTAssertEqual(RemoteIMMessageCopyPolicy.selectionText(for: message), "构建已经完成。")
        let fullText = RemoteIMMessageCopyPolicy.fullText(for: message, calendar: calendar)
        XCTAssertTrue(fullText.contains("发送人：mac-quark-pc"))
        XCTAssertTrue(fullText.contains("接收人：whq-iphone"))
        XCTAssertTrue(fullText.contains("方向：收到"))
        XCTAssertTrue(fullText.contains("状态：已接收"))
        XCTAssertTrue(fullText.contains("类型：文件"))
        XCTAssertTrue(fullText.contains("构建已经完成。"))
        XCTAssertTrue(fullText.contains("附件：report.md，text/markdown，2048 字节"))
    }

    func testMessageCopyPreservesWhitespaceAndUnicodeWithoutEnvelope() {
        let source = "    你好 👩🏽‍💻\n\tprint(42)  \n"
        for group in [nil, "group"] {
            let message = RemoteIMMessage(fromUserID: "sender", toUserID: group ?? "owner", groupID: group,
                text: source, direction: .incoming, status: .received, createdAt: Date())
            XCTAssertEqual(RemoteIMMessageCopyPolicy.selectionText(for: message), source)
        }
    }

    func testMessageCopyPolicyPreservesMarkdownSource() {
        let markdown = """
        ## 标题

        **加粗**、`code` 和 [链接](https://example.com)

        ```swift
        print("hello")
        ```
        """
        let message = RemoteIMMessage(
            fromUserID: "mac-quark-pc",
            toUserID: "whq-iphone",
            text: markdown,
            direction: .incoming,
            status: .received,
            createdAt: Date(timeIntervalSince1970: 100)
        )

        XCTAssertEqual(RemoteIMMessageCopyPolicy.selectionText(for: message), markdown)
    }

    func testMessageCopyPolicyDescribesAttachmentOnlyMessages() {
        let message = RemoteIMMessage(
            fromUserID: "whq-iphone",
            toUserID: "mac-quark-pc",
            text: "",
            imageAttachment: RemoteIMImageAttachment(
                localFilePath: "/tmp/screenshot.png",
                width: 1170,
                height: 2532
            ),
            direction: .outgoing,
            status: .sent,
            createdAt: Date(timeIntervalSince1970: 100)
        )

        XCTAssertEqual(
            RemoteIMMessageCopyPolicy.selectionText(for: message),
            "[图片消息] screenshot.png"
        )
    }
}
