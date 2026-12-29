// 测试宿主与素材仅供 Debug 使用，正式页面不在本文件实现。
#if DEBUG
import Foundation
import UIKit
import Combine
import CryptoKit
import MaiChatCore

struct AIQuestionAnswerUITestRequest {
    let sessionID: String
    let questionID: String
    let requestID: String
    let text: String
}

@MainActor
final class AIAssistantModelUITestSupport: ObservableObject {
    var sessionSwitchEnabled = false
    var screenFrameAccountID: String?
    // Isolated composer fixtures confirm routing without contacting a model.
    var steeringHandler: ((AISteeringRequest) async throws -> String)?
    var remoteQuestionCommandHandler: (@MainActor (AIRemoteSession, String, [String: Any]) async throws -> Void)?
    var remoteQuestionAnswer = ""
    var remoteQuestionMessage: AIMessage?
    var questionHandler: ((AIQuestionAnswerUITestRequest) async throws -> String)?
    // Simulator-owned files replace only the final download boundary.
    var remoteImageSources: [String: URL] = [:]
    var remoteImageDownloadHandler: ((AIRemoteImageRequest, URL) async throws -> Void)?
    @Published var remoteImageDownloadCount = 0
    @Published var remoteImageRequestedIDs: [String] = []
    @Published var remoteImagePolicyResult = "未执行"
    #if targetEnvironment(simulator)
    // Replace only the peer I/O boundary. History intentionally has no model fields;
    // the production owner command/ACK path must discover the configuration.
    var olderRemotePage: ((String, Int) throws -> Data)?
    var sessionModelHistoryHandler: (@MainActor (AIRemoteSession) async throws -> Data)?
    var sessionModelCommandHandler: (@MainActor (AIRemoteSession, String, [String: Any]) async throws -> Void)?
    var sessionModelPublishHandler: (@MainActor (String, Data) async throws -> Void)?
    var sessionModelSnapshotHandler: (@MainActor (String) throws -> Data?)?
    var sessionModelCreateObserver: (@MainActor ([String: String]) -> Void)?
    // This replaces only peer I/O; owner reads still use the normal persisted C ABI.
    var toolDetailCommandHandler: (@MainActor (AIRemoteSession, String, AIRemoteToolDetailQuery) async throws -> Void)?
    @Published var toolDetailPolicyResult = "未执行"
    @Published var toolDetailCommandCount = 0
    @Published var toolDetailCapacityObservation = ""

    @Published var sessionModelPolicyResult = "未执行"
    @Published var openAIOwnedVisionStatus = "not imported"
    #endif
}

enum AIAssistantUITestMutation {
    case workspace(String)
    case remoteSessions([AIRemoteSession])
    case clearRemoteSelection
    case attachments([String: [AIImportedFile]], firstMessageSessionID: String)
    case selectedHistory(String, [AIMessage])
    case retryProgress(ConversationRetryStatus?)
    case remoteImagePage(Data, AIRemoteSession)
}

extension AIAssistantModel {
    func installVideoToolTestWorkspace(_ path: String) {
        applyUITestMutation(.workspace(path))
    }
}

#if targetEnvironment(simulator)
extension AIAssistantModel {
    /// Own SQLite data is prepared by the normal C++ store fixture. Only the
    /// transport peer is looped back; every displayed field comes from tool_detail.
    func installRemoteToolDetailUITestFixture(runChecks: Bool) async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { return }
        uiTestSupport.toolDetailPolicyResult = "运行中"
        do {
            // Independent atomic rows mirror desktop Core's same-turn sync projection.
            if ProcessInfo.processInfo.arguments.contains("--native-tool-run-test") {
                uiTestSupport.screenFrameAccountID = "owned-native"
                let peer = AIRemoteSession(sessionID: "native-room", title: "远端工具", updatedAt: nil, busy: false,
                    deviceSlot: "windows", deviceName: "Office PC", deviceID: "owned-pc",
                    loginSessionID: "owned-login", online: true, invokeEpoch: "owned-native-epoch")
                // 复用同账号远端历史解码，验证工具阶段与任务计时使用不同的起点。
                if ProcessInfo.processInfo.arguments.contains("--remote-activity-clock") {
                    let now = Int64(Date().timeIntervalSince1970 * 1000)
                    let rows: [[String: Any]] = [
                        ["id":"prompt", "sessionId":peer.sessionID, "turnId":"run", "role":"user",
                         "created":now-20000, "completed":now-20000, "active":false,
                         "parts":[["id":"input", "kind":"text", "text":"检查目录"]]],
                        ["id":"shell", "sessionId":peer.sessionID, "turnId":"run", "role":"assistant",
                         "created":now-3000, "completed":0, "active":true,
                         "parts":[["id":"shell", "kind":"tool", "state":"running", "tool":"exec_command"]]]
                    ]
                    var active = peer
                    active.busy = true
                    active.turnId = "run"
                    applyUITestMutation(.remoteSessions([active]))
                    let data = try JSONSerialization.data(withJSONObject:
                        ["ok":true, "busy":true, "turnId":"run", "messages":rows])
                    applyUITestMutation(.remoteImagePage(data, active))
                    ready = true; configured = true; historyLoaded = true
                    uiTestSupport.toolDetailPolicyResult = "远端工具"
                    return
                }
                if ProcessInfo.processInfo.arguments.contains("--creator-page-window") {
                    // The same transcript enters via a local buffer or the real
                    // remote page decoder. Only the history transport is simulated.
                    let rows = (1...47).map { n -> AIMessage in
                        let id = String(format: "cx_%02d", n)
                        return AIMessage(id:id, role:"assistant", created:Int64(n), completed:Int64(n), active:false,
                                         parts:[AIPart(id:id, kind:"text", text:"工作记录 \(n)")], sessionId:peer.sessionID)
                    }
                    if ProcessInfo.processInfo.arguments.contains("--creator-local-window") {
                        applyUITestMutation(.selectedHistory(peer.sessionID, rows))
                    } else {
                        let page: (String, Int) throws -> Data = { before, limit in
                            guard limit == 20, let end = before.isEmpty ? rows.count :
                                rows.firstIndex(where: { $0.id == before }) else { throw CancellationError() }
                            let start = max(0, end - limit)
                            let messages = try JSONSerialization.jsonObject(with: JSONEncoder().encode(Array(rows[start..<end].reversed())))
                            return try JSONSerialization.data(withJSONObject: ["ok":true, "mode":"page",
                                "messages":messages, "next_before":start == 0 ? "" : rows[start].id])
                        }
                        uiTestSupport.olderRemotePage = page
                        applyUITestMutation(.remoteSessions([peer]))
                        applyUITestMutation(.remoteImagePage(try page("", 20), peer))
                    }
                    ready = true; configured = true; historyLoaded = true
                    return
                }
                if ProcessInfo.processInfo.arguments.contains("--folded-remote-history") {
                    // Simulate an older cached eight-record first page. The
                    // next read must use the full shared 20-row budget.
                    let rows: [[String: Any]] = (1...17).map { index in
                        let id = String(format: "cx_%02d", index)
                        var part: [String: Any] = ["id": id, "kind": "tool", "state": "completed", "tool": "exec_command"]
                        if let text = [1: "历史开头", 12: "请整理成表格", 16: "我会整理对比结果。"][index] {
                            part = ["id": id, "kind": "text", "text": text]
                        }
                        return ["id": id, "sessionId": peer.sessionID, "turnId": index < 12 ? "a" : "b",
                            "role": index == 12 ? "user" : "assistant", "created": 1000 + index,
                            "completed": 2000 + index, "active": false, "parts": [part]]
                    }
                    let page: (String, Int) throws -> Data = { before, limit in
                        guard limit == (before.isEmpty ? 8 : 20), let end = before.isEmpty ? rows.count :
                            rows.firstIndex(where: { $0["id"] as? String == before }) else { throw CancellationError() }
                        let start = max(0, end - limit)
                        let cursor = start == 0 ? "" : String(format: "cx_%02d", start + 1)
                        return try JSONSerialization.data(withJSONObject: ["ok": true, "mode": "page",
                            "messages": Array(rows[start..<end].reversed()), "next_before": cursor])
                    }
                    uiTestSupport.olderRemotePage = page
                    applyUITestMutation(.remoteSessions([peer]))
                    applyUITestMutation(.remoteImagePage(try page("", 8), peer))
                    ready = true; configured = true; historyLoaded = true
                    uiTestSupport.toolDetailPolicyResult = "远端分页"
                    return
                }
                let revision = String(repeating: "a", count: 64)
                let rows: [[String: Any]] = (1...4).map { index in
                    let id = "cx_" + String(index)
                    var part: [String: Any] = ["id": id, "kind": "tool", "state": "completed",
                        "tool": ["exec_command", "write_stdin", "maichat_get_messages", "maichat_session_task_list"][index - 1],
                        "detailsAvailable": true, "detailRevision": revision]
                    // 同一轮的前三条有完整字段，最后一条仅有版本与摘要。
                    if index < 4 {
                        part["input"] = #"{"cmd":"echo sample","workdir":"/work/owned"}"#
                        part["output"] = "inline output"
                        part["error"] = ""
                    }
                    return ["id": id, "sessionId": peer.sessionID, "turnId": "turn", "role": "assistant",
                        "created": 1000 + index, "completed": 2000 + index, "active": false, "parts": [part]]
                }
                uiTestSupport.toolDetailCommandHandler = { [weak self] owner, id, query in
                    guard let self else { throw CancellationError() }
                    self.uiTestSupport.toolDetailCommandCount += 1
                    guard query.messageID == "cx_4", query.partID == "cx_4" else { throw CancellationError() }
                    let text = query.field == .output ? "已返回 1 个任务" : query.field == .input ? String(repeating: "参数 sample ", count: 38) + "limit=10" : ""
                    let result: [String: Any] = ["ok": true, "tool": "maichat_session_task_list", "state": "completed",
                        "requestId": query.requestID, "messageId": query.messageID, "partId": query.partID,
                        "sessionId": owner.sessionID, "field": query.field.rawValue, "offset": 0, "detailRevision": revision,
                        "text": text, "sourceBytesRead": text.utf8.count, "totalBytes": text.utf8.count,
                        "nextOffset": 0, "hasMore": false, "textIsValidUtf8": true]
                    // 不允许回调 ID 冒充查询 ID；错误外层编号不能先结算正确载荷。
                    var wrong = result
                    wrong["ok"] = false
                    wrong["error"] = "错误请求编号被接受"
                    await self.deliverToolDetailUITestReceipt(owner: owner, id: id, result: wrong, outerRequestID: id)
                    await self.deliverToolDetailUITestReceipt(owner: owner, id: id, result: result)
                }
                applyUITestMutation(.remoteSessions([peer]))
                let data = try JSONSerialization.data(withJSONObject: ["ok": true, "messages": rows, "busy": false])
                applyUITestMutation(.remoteImagePage(data, peer))
                ready = true; configured = true; historyLoaded = true
                uiTestSupport.toolDetailPolicyResult = "远端工具"
                return
            }
            // Replay the actual desktop test publisher's row and read receipts
            // through the normal iOS decoding and owner validation paths.
            if ProcessInfo.processInfo.arguments.contains("--connector-command-test") {
                let file = FileManager.default.temporaryDirectory.appendingPathComponent("connector-command.json")
                guard FileManager.default.fileExists(atPath: file.path) else {
                    uiTestSupport.toolDetailPolicyResult = "缺少桌面样本"
                    return
                }
                let sample = try JSONSerialization.jsonObject(with: Data(contentsOf: file)) as? [String: Any]
                guard let row = sample?["message"] as? [String: Any], let room = row["sessionId"] as? String,
                      let pages = sample?["pages"] as? [String: [String: Any]] else { throw CancellationError() }
                uiTestSupport.screenFrameAccountID = "owned-tool-detail-account"
                // Mix both room types on one desktop, as in a real device catalog.
                let now = Int64(Date().timeIntervalSince1970 * 1000)
                func roomRow(_ id: String, _ title: String) -> AIRemoteSession {
                    AIRemoteSession(sessionID: id, title: title, updatedAt: now, busy: false, deviceSlot: "mac",
                        deviceName: "MacBook Pro", deviceID: "owned-detail-device",
                        loginSessionID: "owned-detail-login", online: true, invokeEpoch: "owned-connector-epoch")
                }
                let remote = roomRow(room, "Codex · 查看当前分支")
                let native = roomRow("native-room", "整理项目文档")
                let other = roomRow("hcx_second", "Codex · 检查 OBS Studio 构建日志")
                let offline = AIRemoteSession(sessionID: "hcx_offline", title: "Codex · Windows 环境检查",
                    updatedAt: nil, busy: false, deviceSlot: "windows", deviceName: "Windows 电脑",
                    deviceID: "offline-pc", loginSessionID: "offline-login", online: false)
                uiTestSupport.toolDetailCommandHandler = { [weak self] owner, id, query in
                    guard let self, var result = pages[query.field.rawValue] else { throw CancellationError() }
                    self.uiTestSupport.toolDetailCommandCount += 1
                    result["requestId"] = query.requestID
                    await self.deliverToolDetailUITestReceipt(owner: owner, id: id, result: result)
                }
                applyUITestMutation(.remoteSessions([remote, native, other, offline]))
                let data = try JSONSerialization.data(withJSONObject: ["ok": true, "messages": [row], "busy": false])
                applyUITestMutation(.remoteImagePage(data, remote))
                guard let message = messages.first, let part = message.parts.first, let owner = remoteImageOwner else {
                    throw CancellationError()
                }
                if runChecks {
                    await loadRemoteToolDetails(owner: owner, messageID: message.id, part: part)
                    let details = remoteToolDetailState(owner: owner, messageID: message.id, partID: part.id)
                    let tool = AICreatorMessageProjection.tool(part, details: details)
                    guard tool.name == "shell",
                          tool.fields[.input]?.text.contains("git branch") == true,
                          tool.fields[.workingDirectory]?.text == "/work/project",
                          tool.fields[.output]?.text == "/work/project\nmain\n" else { throw CancellationError() }
                }
                ready = true; configured = true; historyLoaded = true
                uiTestSupport.toolDetailPolicyResult = "连接器命令通过"
                return
            }
            let manifest = try JSONSerialization.jsonObject(with: await prepareToolDetailUITestBackend()) as? [String: Any]
            guard let rooms = manifest?["rooms"] as? [[String: Any]], rooms.count == 2 else { throw CancellationError() }
            uiTestSupport.screenFrameAccountID = "owned-tool-detail-account"
            func peer(_ id: String, online: Bool = true, login: String = "owned-detail-login", slot: String = "windows") -> AIRemoteSession {
                AIRemoteSession(sessionID: id, title: "自有工具详情", updatedAt: 1, busy: false, deviceSlot: slot,
                    deviceName: "Owned desktop", deviceID: "owned-detail-device", loginSessionID: login, online: online)
            }
            let a = peer("ses_owned_detail_A"), b = peer("ses_owned_detail_B")
            func show(_ remote: AIRemoteSession, revision: String? = nil, state: String? = nil) throws -> (AIMessage, AIPart, AIRemoteImageOwner) {
                guard var value = rooms.first(where: { $0["session"] as? String == remote.sessionID })?["message"] as? [String: Any] else { throw CancellationError() }
                if var parts = value["parts"] as? [[String: Any]] {
                    if let revision { parts[0]["detailRevision"] = revision }
                    if let state { parts[0]["state"] = state }
                    value["parts"] = parts
                }
                let data = try JSONSerialization.data(withJSONObject: ["ok": true, "messages": [value], "busy": false])
                applyUITestMutation(.remoteSessions([remote, remote.sessionID == a.sessionID ? b : a]))
                applyUITestMutation(.remoteImagePage(data, remote))
                guard let message = messages.first, let part = message.parts.first, let owner = remoteImageOwner else { throw CancellationError() }
                return (message, part, owner)
            }
            var mode = "normal"
            var held: (AIRemoteSession, String, [String: Any])?
            uiTestSupport.toolDetailCommandHandler = { [weak self] remote, id, query in
                guard let self else { throw CancellationError() }
                self.uiTestSupport.toolDetailCommandCount += 1
                let payload = try JSONSerialization.jsonObject(with: JSONEncoder().encode(query)) as? [String: Any] ?? [:]
                if mode == "capacity" { return }
                let result = try await self.readToolDetailUITestOwner(session: remote.sessionID, payload: payload)
                if mode == "hold" { held = (remote, id, result); return }
                if mode == "wrong" {
                    for wrongPeer in [peer(remote.sessionID, login: "wrong-login"), peer(remote.sessionID, slot: "mac"), b] {
                        await self.deliverToolDetailUITestReceipt(owner: wrongPeer, id: id, result: result)
                    }
                    for key in ["requestId", "messageId", "partId", "field", "offset", "detailRevision", "state"] {
                        var wrong = result
                        if key == "offset" { wrong[key] = query.offset + 1 }
                        else if key == "field" { wrong[key] = query.field == .input ? "output" : "input" }
                        else if key == "detailRevision" { wrong[key] = String(repeating: "0", count: 64) }
                        else if key == "state" { wrong[key] = "completed" }
                        else { wrong[key] = "wrong-binding" }
                        await self.deliverToolDetailUITestReceipt(owner: remote, id: id, result: wrong)
                    }
                    await self.deliverToolDetailUITestReceipt(owner: remote, id: "wrong-command", result: result)
                    await self.deliverToolDetailUITestReceipt(owner: remote, id: id, result: result, outerRequestID: "wrong-outer")
                }
                // Real Android receipts have only command_id, not request_id.
                await self.deliverToolDetailUITestReceipt(owner: remote, id: id, result: result)
            }
            var checks = 0, failures: [String] = []
            func require(_ value: Bool, _ why: String) { checks += 1; if !value { failures.append(why) } }
            var fixture = try show(a)
            ready = true; configured = true; historyLoaded = true
            if runChecks {
                var legacy = fixture.1
                legacy.detailsAvailable = nil; legacy.detailRevision = nil
                require(!legacy.usesRemoteToolDetails, "legacy inline error must stay readable without capability")
                let query = AIRemoteToolDetailQuery(requestID: "owned-known-call", messageID: fixture.0.id,
                    partID: fixture.1.id, field: .input, offset: 0, limit: 4096, detailRevision: fixture.1.detailRevision)
                let queryPayload = try JSONSerialization.jsonObject(with: JSONEncoder().encode(query)) as? [String: Any] ?? [:]
                var valid = try await readToolDetailUITestOwner(session: a.sessionID, payload: queryPayload)
                valid["callId"] = "known-call"
                let validPage = try JSONDecoder().decode(AIRemoteToolDetailPage.self,
                    from: JSONSerialization.data(withJSONObject: valid))
                require(validPage.isValidPage(for: query, tool: fixture.1.tool, callID: "known-call", state: fixture.1.state), "known call control page invalid")
                // A completed rejection must not be reinterpreted as interruption.
                var denied = valid
                denied["state"] = "declined"
                let deniedPage = try JSONDecoder().decode(AIRemoteToolDetailPage.self,
                    from: JSONSerialization.data(withJSONObject: denied))
                require(deniedPage.isValidPage(for: query, tool: fixture.1.tool, callID: "known-call", state: "declined"),
                        "declined detail page invalid")
                require(!deniedPage.isValidPage(for: query, tool: fixture.1.tool, callID: "known-call", state: "canceled"),
                        "decline cannot be mistaken for cancellation")
                for replacement in [nil, ""] as [String?] {
                    var wrong = valid
                    if let replacement { wrong["callId"] = replacement } else { wrong.removeValue(forKey: "callId") }
                    let page = try JSONDecoder().decode(AIRemoteToolDetailPage.self,
                        from: JSONSerialization.data(withJSONObject: wrong))
                    require(!page.isValidPage(for: query, tool: fixture.1.tool, callID: "known-call", state: fixture.1.state),
                        "known metadata callId accepted missing/empty ACK")
                }
                mode = "capacity"
                let bounded = try await checkToolDetailUITestCapacity(a)
                require(bounded, "65 unacknowledged detail reads exceeded hard cache limit: " + uiTestSupport.toolDetailCapacityObservation)
                uiTestSupport.toolDetailCommandCount = 0
                mode = "normal"
                fixture = try show(a)
                let draftKey = "remote:windows:owned-detail-login:" + a.sessionID
                drafts[draftKey] = "owned detail draft"
                let originals = messages
                require(fixture.1.usesRemoteToolDetails && fixture.1.input == nil && fixture.1.output == nil &&
                    fixture.1.error == "short snapshot failure", "capability must win over inline error")
                require(fixture.1.callID == nil, "fixture must omit optional 129B metadata callId")
                mode = "wrong"
                await loadRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, part: fixture.1)
                var state = remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)
                require(state?.fields[.input]?.text.contains("never execute") == true,
                    "valid input ACK lost after wrong bindings: " + toolDetailUITestDiagnostic(owner: fixture.2, messageID: fixture.0.id, part: fixture.1))
                require(state?.fields[.output]?.text.contains("OWNED OUTPUT FIRST") == true, "owner C ABI output missing")
                require(state?.fields[.error]?.text.contains("OWNED ERROR ORIGINAL") == true, "inline error replaced original error")
                require(state?.fields[.output]?.hasMore == true && (state?.fields[.output]?.sourceBytesRead ?? 0) <= 4096,
                    "first page budget/hasMore")
                require(uiTestSupport.toolDetailCommandCount == 3, "expansion must read only three first pages")
                require(messages == originals && drafts[draftKey] == "owned detail draft", "details rewrote original parts/draft")
                mode = "normal"
                for _ in 0..<17 { await loadMoreRemoteToolDetail(owner: fixture.2, messageID: fixture.0.id, part: fixture.1, field: .output) }
                state = remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)
                require((state?.fields[.output]?.retainedFromOffset ?? 0) > 0 &&
                    (state?.fields[.output]?.chunks.count ?? 99) == 16, "tail cache not bounded")
                let beforeRestart = uiTestSupport.toolDetailCommandCount
                await loadRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, part: fixture.1, refresh: true)
                state = remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)
                require(uiTestSupport.toolDetailCommandCount == beforeRestart + 3 && state?.fields[.output]?.retainedFromOffset == 0 &&
                    state?.fields[.output]?.text.contains("OWNED OUTPUT FIRST") == true, "restart did not actually reread offset zero")
                let beforeOffline = uiTestSupport.toolDetailCommandCount
                fixture = try show(peer(a.sessionID, online: false))
                await loadRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, part: fixture.1)
                require(uiTestSupport.toolDetailCommandCount == beforeOffline &&
                    remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)?.fields[.input]?.loaded == true,
                    "offline warm cache lost")
                await loadRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, part: fixture.1, refresh: true)
                require(uiTestSupport.toolDetailCommandCount == beforeOffline &&
                    remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)?.fields[.input]?.error != nil,
                    "offline cold read dispatched")
                fixture = try show(a, revision: String(repeating: "0", count: 64), state: "running")
                let beforeBusy = uiTestSupport.toolDetailCommandCount
                await loadRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, part: fixture.1)
                require(uiTestSupport.toolDetailCommandCount == beforeBusy + 4 &&
                    remoteToolDetailState(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)?.fields[.error]?.loaded == true,
                    "ASCII busy did not restart under new revision")
                fixture = try show(a)
                mode = "hold"; held = nil
                let captured = fixture
                let reading = Task { await self.loadRemoteToolDetails(owner: captured.2, messageID: captured.0.id, part: captured.1, refresh: true) }
                for _ in 0..<50 { if held != nil { break }; try await Task.sleep(for: .milliseconds(10)) }
                require(held != nil, "pending scope test did not dispatch")
                _ = try show(b); error = "owned B status"; let bMessages = messages
                if let held { await deliverToolDetailUITestReceipt(owner: held.0, id: held.1, result: held.2) }
                reading.cancel(); await reading.value
                require(selectedRemote?.sessionID == b.sessionID && messages == bMessages && error == "owned B status", "late A receipt changed B")
                require(drafts[draftKey] == "owned detail draft", "switch lost A draft")
                mode = "normal"
                let validPayload: [String: Any] = ["requestId": "owned-request", "messageId": "msg_owned_detail_A",
                    "partId": "prt_owned_detail_A", "field": "input", "offset": 0, "limit": 4096]
                for change in [["offset": String(repeating: "a", count: 65400)], ["offset": ["bad": 1]],
                               ["messageId": String(repeating: "m", count: 50000)], ["field": String(repeating: "f", count: 50000)],
                               ["partId": ["bad": 1]]] as [[String: Any]] {
                    var payload = validPayload; payload.merge(change) { _, new in new }
                    let failure = try await readToolDetailUITestOwner(session: a.sessionID, payload: payload)
                    let failureBytes = try JSONSerialization.data(withJSONObject: failure)
                    require(failure["ok"] as? Bool == false && failureBytes.count < 1024,
                        "host prevalidation echoed malformed binding")
                }
                uiTestSupport.toolDetailPolicyResult = failures.isEmpty ? "PASS \(checks)" : "FAIL " + failures.joined(separator: " | ")
            } else { uiTestSupport.toolDetailPolicyResult = "准备完成" }
            // Mount a fresh unopened row. The actual user's disclosure must be
            // what triggers these reads; policy checks do not warm its cache.
            fixture = try show(a)
            cancelRemoteToolDetails(owner: fixture.2, messageID: fixture.0.id, partID: fixture.1.id)
            resetToolDetailUITestCache()
            if ProcessInfo.processInfo.arguments.contains("--ai-tool-detail-busy-ui-test") {
                _ = try show(b, revision: String(repeating: "0", count: 64), state: "running")
            }
            error = ""
        } catch { uiTestSupport.toolDetailPolicyResult = "FAIL " + error.localizedDescription }
    }

    func runSessionModelRemoteUITestChecks() async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") else { return }
        uiTestSupport.sessionModelPolicyResult = "运行中"
        var checks = 0
        var failures: [String] = []
        func require(_ value: Bool, _ detail: String) { checks += 1; if !value { failures.append(detail) } }
        func owner(_ id: String, online: Bool = true, login: String = "owned-model-login", slot: String = "windows") -> AIRemoteSession {
            AIRemoteSession(sessionID: id, title: "远端模型 " + id, updatedAt: 1, busy: false,
                deviceSlot: slot, deviceName: "Owned desktop", deviceID: "owned-model-device",
                loginSessionID: login, online: online)
        }
        // Persisted preference migration touches only the retired flagship ID.
        var legacy = AIModelSettings()
        legacy.model = "glm-5.3"
        legacy.cloudModel = "glm-5.3"
        legacy.reasoningEffort = "low"
        legacy.migrateLegacyCloudSelection()
        require(legacy.model == "glm-5.4" && legacy.cloudModel == "glm-5.4" && legacy.reasoningEffort == "low",
                "retired flagship preference was not restored as GLM-5.4")
        for unchanged in ["glm-5.3-flash", "deepseek-v4-pro", "local:owned-model", "custom-model"] {
            require(AIModelSettings.restoredCloudModel(unchanged) == unchanged,
                    "flagship migration changed an unrelated model")
        }
        require(!AIModelSettings.cloudModels.contains("glm-5.3") &&
                AIModelSettings.cloudProvider(for: "glm-5.4") == "glm", "flagship catalog/provider mismatch")
        let a = owner("A"), b = owner("B"), local = owner("local")
        var states: [String: [String: Any]] = [
            a.sessionID: ["model": "glm-5.4", "reasoningEffort": "low", "wire": "responses"],
            b.sessionID: ["model": "deepseek-flash", "reasoningEffort": "high", "wire": "responses"],
            local.sessionID: ["model": "local:owned-model", "reasoningEffort": "", "wire": "local"]]
        var commands: [(AIRemoteSession, String, [String: Any])] = []
        var readCount = 0
        func result(_ peer: AIRemoteSession, model: String? = nil, effort: String? = nil) -> [String: Any] {
            var value = states[peer.sessionID] ?? [:]
            if let model { value["model"] = model; value["wire"] = "responses" }
            if let effort { value["reasoningEffort"] = effort }
            value["ok"] = true; value["session"] = peer.sessionID; value["defaultReasoningEffort"] = "high"
            return value
        }
        uiTestSupport.sessionModelHistoryHandler = { peer in
            // The deployed service history contract carries no model/effort/wire.
            try JSONSerialization.data(withJSONObject: ["ok": true, "messages": [[
                "id": "owned-message-" + peer.sessionID, "role": "assistant", "created": 1, "completed": 2,
                "active": false, "parts": [["id": "owned-text-" + peer.sessionID, "kind": "text", "text": "Owned history " + peer.sessionID]]]],
                "busy": false, "permissions": [], "questions": [], "questionMessages": []])
        }
        uiTestSupport.sessionModelCommandHandler = { [weak self] peer, id, payload in
            guard let self else { throw CancellationError() }
            commands.append((peer, id, payload))
            if payload["action"] as? String == "get_session" {
                readCount += 1
                await self.deliverSessionModelUITestReceipt(owner: peer, id: id, result: result(peer))
            }
        }
        applyUITestMutation(.remoteSessions([a, b, local]))
        await selectRemoteConversation(a)
        require(readCount == 1 && selectedRemote?.model == "glm-5.4" && settings.model == "glm-5.4" &&
                settings.effectiveReasoningEffort == "low" && canChangeSessionModel,
                "plain-history open did not request/read owner configuration; reads=\(readCount)")
        guard failures.isEmpty else { uiTestSupport.sessionModelPolicyResult = "FAIL " + failures.joined(separator: " | "); return }
        let draftA = "remote:windows:owned-model-login:A", draftB = "remote:windows:owned-model-login:B"
        drafts[draftA] = "owned draft A"; drafts[draftB] = "owned draft B"
        await selectPrimaryModel("deepseek-v4-pro", reasoningEffort: "max")
        guard let first = commands.last else { uiTestSupport.sessionModelPolicyResult = "FAIL no set command"; return }
        require(first.2["action"] as? String == "set_model" && selectedRemote?.model == "glm-5.4", "optimistic selection before owner ACK")
        let accepted = result(a, model: "deepseek-v4-pro", effort: "max")
        for wrong in [owner("A", login: "other-login"), owner("A", slot: "mac"), owner("other-session")] {
            await deliverSessionModelUITestReceipt(owner: wrong, id: first.1, result: accepted)
        }
        await deliverSessionModelUITestReceipt(owner: a, id: "not-the-command", result: accepted)
        await deliverSessionModelUITestReceipt(owner: a, id: first.1, result: result(a, model: "glm-5.3-flash", effort: "max"))
        await deliverSessionModelUITestReceipt(owner: a, id: first.1, result: result(a, model: "deepseek-v4-pro", effort: "low"))
        require(selectedRemote?.model == "glm-5.4", "mismatched tuple/model/effort consumed the pending request")
        var wrongWire = accepted; wrongWire["wire"] = "unsupported_wire"
        await deliverSessionModelUITestReceipt(owner: a, id: first.1, result: wrongWire)
        require(selectedRemote?.model == "glm-5.4", "unsupported wire ACK was accepted")
        await deliverSessionModelUITestReceipt(owner: a, id: first.1, result: accepted)
        require(selectedRemote?.model == "deepseek-v4-pro" && settings.effectiveReasoningEffort == "max", "valid ACK was lost after malformed receipts")
        await deliverSessionModelUITestReceipt(owner: a, id: first.1, result: result(a))
        require(settings.model == "deepseek-v4-pro", "duplicate old ACK reverted configuration")
        await selectPrimaryModel("glm-5.3-flash")
        guard let rejected = commands.last else { return }
        await selectRemoteConversation(b)
        error = "owned B status"
        let bMessages = messages
        await deliverSessionModelUITestReceipt(owner: a, id: rejected.1, result: ["ok": false, "error": "owned A rejection"])
        require(selectedRemote?.id == b.id && error == "owned B status" && messages == bMessages, "A rejection repainted B")
        require(drafts[draftA] == "owned draft A" && drafts[draftB] == "owned draft B", "ACK changed another room's draft")

        // A retired selection must remain readable without preparing any
        // local weights or silently selecting a paid route.
        if let nativeA = sessions.first?.id {
            for retired in ["local:owned-model", "particle-ai/particle-1:free"] {
                await selectConversation("")
                uiTestSupport.sessionModelSnapshotHandler = { target in
                    guard target == nativeA else { return nil }
                    return try JSONSerialization.data(withJSONObject: ["ok": true, "changed": true,
                        "selectedModel": retired, "selectedReasoningEffort": "high",
                        "selectedWire": "", "configured": false])
                }
                await selectConversation(nativeA)
                require(settings.model == retired && !canChangeSessionReasoningEffort,
                        "retired history was remapped to an active model")
                uiTestSupport.sessionModelSnapshotHandler = nil
            }
        } else { require(false, "native session control missing") }

        // A blank page's explicit model/effort action creates one native session
        // and transfers exactly its composer ownership, without sending a prompt.
        let attachment = AIImportedFile(relativePath: "owned-draft.txt", mimeType: "text/plain", isImage: false)
        for effortOnly in [false, true] {
            await selectConversation("")
            drafts[""] = "owned blank draft"
            applyUITestMutation(.attachments(["": [attachment]], firstMessageSessionID: ""))
            if effortOnly { await selectReasoningEffort("max") }
            else { await selectPrimaryModel("glm-5.3-flash", reasoningEffort: "low") }
            let target = selected
            require(!target.isEmpty && selectedRemote == nil && drafts[target] == "owned blank draft" && drafts[""] == nil,
                    "blank selection did not migrate original draft")
            require(pendingAttachments[target] == [attachment] && pendingAttachments[""] == nil,
                    "blank selection did not migrate original attachment ownership")
            require(settings.model == (effortOnly ? "deepseek-flash" : "glm-5.3-flash") &&
                    settings.effectiveReasoningEffort == (effortOnly ? "max" : "low"), "blank selection persisted the wrong native configuration")
        }

        await selectRemoteConversation(local)
        require(selectedRemote?.wire == "local" && canChangeSessionModel, "local owner get_session ACK was not consumed")
        let beforeEffort = commands.count
        await selectReasoningEffort("max")
        require(commands.count == beforeEffort, "remote local sent vendor reasoning effort")
        await selectPrimaryModel("glm-5.3-flash")
        guard let localSwitch = commands.last else { return }
        require(localSwitch.2["action"] as? String == "set_model" && localSwitch.2["model"] as? String == "glm-5.3-flash", "remote local could not select a cloud model")
        await deliverSessionModelUITestReceipt(owner: local, id: localSwitch.1, result: result(local, model: "glm-5.3-flash", effort: ""))
        require(localSwitch.2["reasoningEffort"] as? String == "" && settings.reasoningEffort == "" &&
                settings.model == "glm-5.3-flash", "cloud switch from local was not committed")
        states[local.sessionID] = ["model": "deepseek-v4-pro", "reasoningEffort": "max", "wire": "responses"]
        let beforeReconnect = readCount
        let writes = commands.filter { $0.2["action"] as? String == "set_model" }.count
        await reconnectSessionModelUITestPeer()
        require(readCount == beforeReconnect + 1 && settings.model == "deepseek-v4-pro", "reconnect did not read fresh owner configuration")
        require(commands.filter { $0.2["action"] as? String == "set_model" }.count == writes, "reconnect replayed a model mutation")
        await deliverSessionModelUITestReceipt(owner: local, id: localSwitch.1, result: result(local, model: "glm-5.3-flash", effort: "high"))
        require(settings.model == "deepseek-v4-pro", "pre-reconnect ACK reverted new owner read")

        // Only an explicitly owned publisher frame is captured; nothing is sent to a real account.
        var frames: [[String: Any]] = []
        uiTestSupport.sessionModelPublishHandler = { _, data in
            frames.append(try JSONSerialization.jsonObject(with: data) as? [String: Any] ?? [:])
        }
        func page(_ model: String, effort: String, wire: String) throws -> Data {
            try JSONSerialization.data(withJSONObject: ["ok": true, "session": "owned-publisher", "model": model,
                "reasoningEffort": effort, "wire": wire, "defaultReasoningEffort": "high",
                "messages": [], "permissions": [], "questions": [], "questionMessages": [], "busy": false, "turnId": ""])
        }
        do {
            try await publishSessionModelUITestState(page("glm-5.4", effort: "low", wire: "responses"))
            let count = frames.count
            require(frames.last?["model"] as? String == "glm-5.4" && frames.last?["reasoningEffort"] as? String == "low", "ordinary publication dropped configuration")
            try await publishSessionModelUITestState(page("glm-5.4", effort: "low", wire: "responses"))
            require(frames.count == count, "unchanged configuration republished")
            try await publishSessionModelUITestState(page("deepseek-v4-pro", effort: "max", wire: "responses"))
            require(frames.count == count + 1 && frames.last?["model"] as? String == "deepseek-v4-pro", "config-only change was dropped by state digest")
        } catch { require(false, "publisher fixture failed: " + error.localizedDescription) }
        uiTestSupport.sessionModelPublishHandler = nil
        await selectRemoteConversation(a)
        let expandedModel = "gpt-6.2-astra"
        await selectPrimaryModel(expandedModel, reasoningEffort: "high")
        if let astra = commands.last {
            require(astra.2["action"] as? String == "set_model" &&
                astra.2["model"] as? String == expandedModel, "Astra did not target the owner model command")
            var invalid = result(a, model: expandedModel, effort: "high")
            invalid["wire"] = "unsupported_wire"
            await deliverSessionModelUITestReceipt(owner: a, id: astra.1, result: invalid)
            require(selectedRemote?.model != expandedModel, "Astra accepted the wrong wire")
            await deliverSessionModelUITestReceipt(owner: a, id: astra.1,
                result: result(a, model: expandedModel, effort: "high"))
            require(settings.model == expandedModel && settings.displayName == "GPT-6.2 Astra" &&
                selectedRemote?.wire == "responses", "Astra owner ACK was not projected")
        } else { require(false, "Astra owner command missing") }
        // This exercises host command/ACK semantics with an owned peer, not a
        // claim that the pre-upgrade local CAPI accepts medium/xhigh.
        func capableResult(model: String, effort: String, fallback: String = "high") -> [String: Any] {
            var value = result(a, model: model, effort: effort)
            value["supportedReasoningEfforts"] = AIModelSettings.reasoningEfforts(for: model)
            value["defaultReasoningEffort"] = fallback
            return value
        }
        require(availableReasoningEfforts == AIModelSettings.extendedReasoningEfforts,
                "legacy owner missing capabilities did not use exact Astra fallback")
        for wanted in ["medium", "xhigh"] {
            let previous = settings.effectiveReasoningEffort
            await selectReasoningEffort(wanted)
            guard let firstAttempt = commands.last else { return }
            require(firstAttempt.2["model"] as? String == expandedModel &&
                    firstAttempt.2["reasoningEffort"] as? String == wanted,
                    "Astra level was silently remapped before owner dispatch")
            require(settings.effectiveReasoningEffort == previous, "selection committed before owner ACK")
            // An older owner can reject a new value; no optimistic success may leak through.
            await deliverSessionModelUITestReceipt(owner: a, id: firstAttempt.1,
                result: ["ok": false, "error": "owned old owner rejects the new effort"])
            require(settings.effectiveReasoningEffort == previous, "old owner rejection changed displayed effort")
            await selectReasoningEffort(wanted)
            guard let acceptedAttempt = commands.last else { return }
            await deliverSessionModelUITestReceipt(owner: a, id: acceptedAttempt.1,
                result: capableResult(model: expandedModel, effort: wanted))
            require(settings.reasoningEffort == wanted && settings.effectiveReasoningEffort == wanted,
                    "valid Astra effort ACK was rejected or normalized")
            await selectPrimaryModel("deepseek-flash")
            guard let switched = commands.last else { return }
            require(switched.2["model"] as? String == "deepseek-flash" &&
                    switched.2["reasoningEffort"] as? String == "high",
                    "model-only switch did not dispatch an atomic normalized pair")
            await deliverSessionModelUITestReceipt(owner: a, id: switched.1,
                result: capableResult(model: "deepseek-flash", effort: wanted))
            require(settings.model == expandedModel && settings.reasoningEffort == wanted,
                    "invalid DeepSeek effort ACK consumed the pending switch")
            var malformed = capableResult(model: "deepseek-flash", effort: "high")
            malformed["supportedReasoningEfforts"] = AIModelSettings.extendedReasoningEfforts
            await deliverSessionModelUITestReceipt(owner: a, id: switched.1, result: malformed)
            require(settings.model == expandedModel, "foreign capability list granted DeepSeek Astra levels")
            var badDefault = capableResult(model: "deepseek-flash", effort: "high")
            badDefault["defaultReasoningEffort"] = "not-a-mode"
            await deliverSessionModelUITestReceipt(owner: a, id: switched.1, result: badDefault)
            require(settings.model == expandedModel, "unknown default metadata was silently accepted as high")
            await deliverSessionModelUITestReceipt(owner: a, id: switched.1,
                result: capableResult(model: "deepseek-flash", effort: "high"))
            require(settings.model == "deepseek-flash" && settings.effectiveReasoningEffort == "high",
                    "valid normalized switch ACK was lost after malformed receipts")
            let beforeInvalid = commands.count
            await selectPrimaryModel("deepseek-flash", reasoningEffort: wanted)
            require(commands.count == beforeInvalid && settings.effectiveReasoningEffort == "high",
                    "explicit invalid DeepSeek effort was coerced or dispatched")
            await selectPrimaryModel(expandedModel)
            guard let back = commands.last else { return }
            await deliverSessionModelUITestReceipt(owner: a, id: back.1,
                result: capableResult(model: expandedModel, effort: "high"))
        }
        await selectReasoningEffort("")
        if let inherited = commands.last {
            await deliverSessionModelUITestReceipt(owner: a, id: inherited.1,
                result: capableResult(model: expandedModel, effort: "", fallback: "medium"))
            require(settings.reasoningEffort == "" && settings.effectiveReasoningEffort == "medium",
                    "empty inheritance was stored as an explicit high override")
            // A historical DS page was captured before the Astra/empty ACK. Its
            // normalized high default must not replace this accepted medium default.
            let delayed: [String: Any] = ["ok": true, "session": a.sessionID,
                "model": "deepseek-flash", "reasoningEffort": "", "wire": "responses",
                "defaultReasoningEffort": "high", "supportedReasoningEfforts": ["low", "high", "max"],
                "messages": [["id": "owned-delayed-old-page", "role": "assistant", "created": 0,
                    "completed": 1, "active": false, "parts": [["id": "owned-delayed-text", "kind": "text", "text": "Owned older page"]]]]]
            if let data = try? JSONSerialization.data(withJSONObject: delayed) {
                deliverSessionModelUITestHistory(data, owner: a, older: true)
                require(settings.model == expandedModel && settings.reasoningEffort == "" &&
                        settings.effectiveReasoningEffort == "medium",
                        "delayed older DS page replaced accepted Astra inherited default")
            } else { require(false, "cannot encode owned older history fixture") }
            await selectPrimaryModel("deepseek-flash")
            if let normalized = commands.last {
                require(normalized.2["reasoningEffort"] as? String == "", "model switch erased empty inheritance")
                await deliverSessionModelUITestReceipt(owner: a, id: normalized.1,
                    result: capableResult(model: "deepseek-flash", effort: "", fallback: "medium"))
                require(settings.reasoningEffort == "" && settings.effectiveReasoningEffort == "high",
                        "inherited default was not normalized for the actual model")
            }
        }
        require(AIModelSettings.normalizedDefaultReasoningEffort("not-a-mode", for: "deepseek-flash") == "not-a-mode",
                "unknown default was normalized to high")
        var malformedSettings = AIModelSettings()
        malformedSettings.reasoningEffort = "not-a-mode"
        malformedSettings.selectModel(expandedModel)
        require(malformedSettings.effectiveReasoningEffort == "not-a-mode" &&
                !AIModelSettings.isValidReasoningEffort(malformedSettings.effectiveReasoningEffort,
                    for: malformedSettings.model), "settings getter silently converted an invalid explicit mode to high")
        // Missing/null old-owner defaults must not inherit another room's
        // already-accepted Astra medium default through shared display state.
        let savedOwnerHandler = uiTestSupport.sessionModelCommandHandler
        for usesNull in [false, true] {
            uiTestSupport.sessionModelCommandHandler = { [weak self] peer, id, payload in
                guard let self else { throw CancellationError() }
                if payload["action"] as? String == "get_session", peer.id == a.id || peer.id == b.id {
                    var value = result(peer, model: expandedModel, effort: "")
                    value["supportedReasoningEfforts"] = AIModelSettings.extendedReasoningEfforts
                    if peer.id == a.id { value["defaultReasoningEffort"] = "medium" }
                    else if usesNull { value["defaultReasoningEffort"] = NSNull() }
                    else { value.removeValue(forKey: "defaultReasoningEffort") }
                    await self.deliverSessionModelUITestReceipt(owner: peer, id: id, result: value)
                } else if let savedOwnerHandler { try await savedOwnerHandler(peer, id, payload) }
            }
            await selectRemoteConversation(a)
            require(settings.model == expandedModel && settings.reasoningEffort == "" &&
                    settings.effectiveReasoningEffort == "medium", "owner A inherited medium setup failed")
            await selectRemoteConversation(b)
            require(selectedRemote?.id == b.id && settings.reasoningEffort == "" &&
                    settings.effectiveReasoningEffort == "high",
                    "missing/null owner B default inherited owner A medium")
        }
        uiTestSupport.sessionModelCommandHandler = savedOwnerHandler
        await selectRemoteConversation(a)
        let beforeRetired = commands.count
        for retired in ["particle-ai/particle-1:free", "local:owned-model"] {
            await selectPrimaryModel(retired)
            require(commands.count == beforeRetired && AIModelSettings.cloudProvider(for: retired) == nil,
                    "retired selection must not start a provider request")
        }
        let offline = owner("offline", online: false)
        applyUITestMutation(.remoteSessions([a, b, local, offline]))
        let beforeOffline = commands.count
        await selectRemoteConversation(offline)
        require(commands.count == beforeOffline && !canChangeSessionModel, "offline owner accepted model mutation")
        await selectRemoteConversation(b)
        uiTestSupport.sessionModelPolicyResult = failures.isEmpty ? "PASS \(checks) owner protocol checks" : "FAIL " + failures.joined(separator: " | ")
    }

    /// An owned image exercises the ordinary import/admission/composer pipeline;
    /// no Photos, camera or user file is opened by this explicit Simulator fixture.
    func importOpenAIOwnedVisionFixture() async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-openai-owned-vision-ui-test"),
              AIPrimaryModelUITestSupport.isSessionConfigurationRequested,
              selectedRemote == nil, !selected.isEmpty else { return }
        // The ordinary attachment picker dismisses the composer before import.
        // Preserve that boundary so changing allowsEmptySubmit does not reload
        // an actively composing keyboard inside this explicit test hook.
        UIApplication.shared.sendAction(#selector(UIResponder.resignFirstResponder),
            to: nil, from: nil, for: nil)
        uiTestSupport.openAIOwnedVisionStatus = "importing"
        let target = importTarget()
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("owned-openai-image-" + UUID().uuidString, isDirectory: true)
        do {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            let url = directory.appendingPathComponent("openai-owned-blue.png")
            let image = UIGraphicsImageRenderer(size: CGSize(width: 24, height: 16)).image { context in
                UIColor.systemBlue.setFill(); context.fill(CGRect(x: 0, y: 0, width: 24, height: 16))
            }
            guard let data = image.pngData() else { throw CancellationError() }
            try data.write(to: url)
            guard let imported = await importFile(url), addAttachments([imported], to: target) == 1 else {
                throw CancellationError()
            }
            uiTestSupport.openAIOwnedVisionStatus = "ready"
        } catch { uiTestSupport.openAIOwnedVisionStatus = "failed: " + error.localizedDescription }
    }

    /// This explicit test control verifies the same public queue entry after
    /// ordinary import; it does not represent keyboard-send acceptance.
    func sendOpenAIOwnedVisionFixture() async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-openai-owned-vision-ui-test"),
              AIPrimaryModelUITestSupport.isSessionConfigurationRequested,
              selectedRemote == nil, settings.model == "gpt-6.3-astra",
              !selected.isEmpty, !(pendingAttachments[selected] ?? []).isEmpty else { return }
        let session = selected
        let accepted = await sendMessage("Owned OpenAI image reply", expectedSession: session)
        uiTestSupport.openAIOwnedVisionStatus = accepted ? "queued" : "refused"
    }

    /// Use the real wire decoder/projection. The remote path is deliberately
    /// unusable on this phone; only its temporary attachment may supply pixels.
    func installRemoteImageUITestFixture() {
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("remote-images-" + ProcessInfo.processInfo.environment[
                "MAICHAT_AI_TEST_ID", default: UUID().uuidString], isDirectory: true)
        try? FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        let renderer = UIGraphicsImageRenderer(size: CGSize(width: 96, height: 64))
        let png = renderer.pngData { context in
            UIColor(red: 45 / 255, green: 99 / 255, blue: 141 / 255, alpha: 1).setFill()
            context.fill(CGRect(x: 0, y: 0, width: 96, height: 64))
        }
        let file = directory.appendingPathComponent("screenshot.png")
        try? png.write(to: file, options: .atomic)
        let attachment = "5f7c1716-9fe4-47f6-9c8d-b60acff14752"
        uiTestSupport.remoteImageSources = [attachment: file]
        uiTestSupport.remoteImageDownloadHandler = { [weak self] request, target in
            guard let source = self?.uiTestSupport.remoteImageSources[request.attachmentID] else {
                throw AIBackendError(message: "Isolated image source is unavailable")
            }
            try await RemoteIMBackgroundWork.file { try FileManager.default.copyItem(at: source, to: target) }
        }
        uiTestSupport.screenFrameAccountID = "remote-image-fixture-" + ProcessInfo.processInfo.environment[
            "MAICHAT_AI_TEST_ID", default: UUID().uuidString]
        let remote = AIRemoteSession(sessionID: "remote-image-session", title: "远端图片测试",
            updatedAt: 1, busy: false, deviceSlot: "mac", deviceName: "图片测试 Mac",
            deviceID: "remote-image-fixture-mac", loginSessionID: "remote-image-fixture-login", online: false)
        let mode = ProcessInfo.processInfo.environment["MAICHAT_REMOTE_IMAGE_MODE", default: "assistant"]
        var image: [String: Any] = [
            "state": "ready", "retention": "temporary", "attachment_id": attachment,
            "owner_login_session_id": remote.loginSessionID,
            "room_key": "mac:remote-image-session", "name": "screenshot.png",
            "media_type": "image", "content_type": "image/png", "size_bytes": png.count,
            "expires_at": Int64(Date().addingTimeInterval(86_400).timeIntervalSince1970 * 1_000)]
        if mode == "pending" { image = ["state": "pending", "retention": "temporary"] }
        if mode == "failed" { image = ["state": "failed", "retention": "temporary", "error_code": "upload_failed"] }
        if mode == "expired" { image["expires_at"] = Int64(Date().timeIntervalSince1970 * 1_000) - 1 }
        if mode == "malformed" { image["room_key"] = "mac:another-session" }
        if mode == "network-failure" {
            uiTestSupport.remoteImageDownloadHandler = { [weak self] request, target in
                guard let self else { throw CancellationError() }
                if self.uiTestSupport.remoteImageDownloadCount == 1 { throw URLError(.cannotConnectToHost) }
                guard let source = self.uiTestSupport.remoteImageSources[request.attachmentID] else {
                    throw AIBackendError(message: "Isolated image source is unavailable")
                }
                try await RemoteIMBackgroundWork.file { try FileManager.default.copyItem(at: source, to: target) }
            }
        }
        let page: [String: Any] = ["ok": true, "messages": [[
            "id": "remote-image-message", "role": mode == "user" ? "user" : "assistant", "created": 1,
            "completed": 2, "active": false, "parts": [
                ["id": "before-image", "kind": "text", "text": "截图前的说明"],
                ["id": "remote-image-part", "kind": "image", "mimeType": "image/png",
                 "path": "images/not-on-this-phone.png", "filename": "screenshot.png",
                 "remotePartId": "remote-image-part", "remoteImage": image],
                ["id": "after-image", "kind": "text", "text": "截图后的说明"]
            ]
        ]]]
        applyUITestMutation(.remoteSessions([remote]))
        if let data = try? JSONSerialization.data(withJSONObject: page) {
            applyUITestMutation(.remoteImagePage(data, remote))
        }
        configured = true
        ready = true
    }

    /// Run before opening the transcript, so only explicit calls exercise the
    /// real loader/cache and no visible tile can race its own request counter.
    func runRemoteImagePolicyUITestChecks() async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-image-ui-test"),
              let original = messages.first, let remote = selectedRemote,
              let source = uiTestSupport.remoteImageSources.values.first else { return }
        uiTestSupport.remoteImagePolicyResult = "运行中"
        let originalAccount = uiTestSupport.screenFrameAccountID
        let originalHandler = uiTestSupport.remoteImageDownloadHandler
        var checks = 0
        func require(_ condition: Bool, _ detail: String) throws {
            guard condition else { throw AIBackendError(message: detail) }
            checks += 1
        }
        func page(attachment: String, expires: Int64, login: String? = nil,
                  room: String? = nil, session: String? = nil, partID: String = "policy-image-part") throws
            -> (AIRemoteImageOwner, AIPart) {
            let sessionID = session ?? remote.sessionID
            let owner = AIRemoteSession(sessionID: sessionID, title: remote.title, updatedAt: 1, busy: false,
                deviceSlot: remote.deviceSlot, deviceName: remote.deviceName, deviceID: remote.deviceID,
                loginSessionID: remote.loginSessionID, online: false)
            let size = try source.resourceValues(forKeys: [.fileSizeKey]).fileSize!
            let object: [String: Any] = ["ok": true, "messages": [[
                "id": "policy-image-message", "role": "assistant", "created": 1, "completed": 2,
                "active": false, "parts": [["id": partID, "kind": "image", "mimeType": "image/png",
                    "remotePartId": partID, "remoteImage": ["state": "ready", "retention": "temporary",
                        "attachment_id": attachment, "owner_login_session_id": login ?? remote.loginSessionID,
                        "room_key": room ?? remote.deviceSlot + ":" + sessionID, "name": "screenshot.png",
                        "media_type": "image", "content_type": "image/png", "size_bytes": size,
                        "expires_at": expires]]]
            ]]]
            applyUITestMutation(.remoteSessions([owner]))
            applyUITestMutation(.remoteImagePage(try JSONSerialization.data(withJSONObject: object), owner))
            guard let identity = remoteImageOwner, let part = messages.first?.parts.first else {
                throw AIBackendError(message: "Wire image projection was lost")
            }
            return (identity, part)
        }
        func load(_ pair: (AIRemoteImageOwner, AIPart)) async throws -> URL {
            try await loadRemoteImage(owner: pair.0, messageID: "policy-image-message", part: pair.1)
        }
        func expectExpired(_ pair: (AIRemoteImageOwner, AIPart)) async throws {
            do { _ = try await load(pair); throw AIBackendError(message: "Expired image unexpectedly succeeded") }
            catch AIRemoteImageError.expired { checks += 1 }
        }
        do {
            let id = UUID().uuidString
            uiTestSupport.remoteImageSources[id] = source
            let expiry = Int64(Date().timeIntervalSince1970 * 1_000) + 2_000
            let first = try page(attachment: id, expires: expiry)
            let count = uiTestSupport.remoteImageDownloadCount
            let cached = try await load(first)
            try require(uiTestSupport.remoteImageDownloadCount == count + 1, "Initial image did not use exactly one download")
            let expected = try Data(contentsOf: source)
            try require(try Data(contentsOf: cached) == expected, "Cached pixels differ from the source fixture")
            let wait = max(0, expiry + 100 - Int64(Date().timeIntervalSince1970 * 1_000))
            try await Task.sleep(for: .milliseconds(wait))
            try require(try await load(first) == cached, "Complete cache was not retained after expiry")
            try require(uiTestSupport.remoteImageDownloadCount == count + 1, "Expired cached image fetched again")
            let uncached = try page(attachment: UUID().uuidString, expires: expiry)
            try await expectExpired(uncached)
            try require(uiTestSupport.remoteImageDownloadCount == count + 1, "Expired uncached image made a request")
            try Data([0]).write(to: cached, options: .atomic)
            let corrupt = try page(attachment: id, expires: expiry)
            try await expectExpired(corrupt)
            try require(uiTestSupport.remoteImageDownloadCount == count + 1, "Incomplete cache was fetched after expiry")

            let future = Int64(Date().addingTimeInterval(86_400).timeIntervalSince1970 * 1_000)
            let other = UUID().uuidString; uiTestSupport.remoteImageSources[other] = source
            let base = try page(attachment: other, expires: future)
            let basePath = try await load(base)
            let beforeNamespaces = uiTestSupport.remoteImageDownloadCount
            let newLogin = try page(attachment: other, expires: future, login: "another-original-login")
            let loginPath = try await load(newLogin)
            try require(loginPath != basePath && uiTestSupport.remoteImageDownloadCount == beforeNamespaces + 1,
                        "Original owner login shared a cache entry")
            uiTestSupport.screenFrameAccountID = "another-" + (originalAccount ?? "fixture")
            let newAccount = try page(attachment: other, expires: future)
            let accountPath = try await load(newAccount)
            try require(accountPath != basePath && uiTestSupport.remoteImageDownloadCount == beforeNamespaces + 2,
                        "Account switch shared image bytes")
            uiTestSupport.screenFrameAccountID = originalAccount
            let anotherPart = try page(attachment: other, expires: future, partID: "another-policy-part")
            try require(try await load(anotherPart) != basePath, "Another part reused the first part's cache")
            let anotherSession = try page(attachment: other, expires: future, session: "another-policy-session")
            try require(try await load(anotherSession) != basePath, "Another Session reused the first Session's cache")
            let invalid = try page(attachment: other, expires: future, room: "mac:wrong-room")
            let beforeInvalid = uiTestSupport.remoteImageDownloadCount
            do { _ = try await load(invalid); throw AIBackendError(message: "Wrong room binding was accepted") }
            catch AIRemoteImageError.unavailable { checks += 1 }
            try require(uiTestSupport.remoteImageDownloadCount == beforeInvalid, "Wrong room reached the downloader")

            // Ignore cancellation at the test boundary, then release the late
            // result after changing account. The production post-await guard and
            // staging cleanup must still prevent publication.
            let delayed = try page(attachment: UUID().uuidString, expires: future)
            var gate: CheckedContinuation<Void, Never>?
            var staging: URL?
            uiTestSupport.remoteImageDownloadHandler = { _, target in
                staging = target
                await withCheckedContinuation { gate = $0 }
                try FileManager.default.copyItem(at: source, to: target)
            }
            let pending = Task { try await load(delayed) }
            let deadline = Date().addingTimeInterval(2)
            while gate == nil && Date() < deadline { try await Task.sleep(for: .milliseconds(10)) }
            guard let release = gate else { pending.cancel(); throw AIBackendError(message: "Delayed downloader did not start") }
            pending.cancel()
            uiTestSupport.screenFrameAccountID = "canceled-" + (originalAccount ?? "fixture")
            release.resume()
            do { _ = try await pending.value; throw AIBackendError(message: "Canceled late image was published") }
            catch is CancellationError { checks += 1 }
            try require(staging.map { !FileManager.default.fileExists(atPath: $0.deletingLastPathComponent().path) } == true,
                        "Canceled image staging directory remained")
            uiTestSupport.screenFrameAccountID = originalAccount
            // Also reject late results without cancellation: neither a new
            // reference at the same part nor another account may inherit them.
            for changeAccount in [false, true] {
                let stale = try page(attachment: UUID().uuidString, expires: future)
                var lateGate: CheckedContinuation<Void, Never>?
                var lateStage: URL?
                uiTestSupport.remoteImageDownloadHandler = { _, target in
                    lateStage = target
                    await withCheckedContinuation { lateGate = $0 }
                    try FileManager.default.copyItem(at: source, to: target)
                }
                let late = Task { try await load(stale) }
                let deadline = Date().addingTimeInterval(2)
                while lateGate == nil && Date() < deadline { try await Task.sleep(for: .milliseconds(10)) }
                guard let release = lateGate else { late.cancel(); throw AIBackendError(message: "Late downloader did not start") }
                if changeAccount { uiTestSupport.screenFrameAccountID = "late-" + (originalAccount ?? "fixture") }
                else { _ = try page(attachment: UUID().uuidString, expires: future) }
                release.resume()
                do { _ = try await late.value; throw AIBackendError(message: "Stale callback was accepted") }
                catch AIRemoteImageError.changed { checks += 1 }
                try require(lateStage.map { !FileManager.default.fileExists(atPath: $0.deletingLastPathComponent().path) } == true,
                            "Late callback left an incomplete cache directory")
                uiTestSupport.screenFrameAccountID = originalAccount
            }
            uiTestSupport.remoteImagePolicyResult = "PASS \(checks)"
        } catch { uiTestSupport.remoteImagePolicyResult = "FAIL \(checks): \(error.localizedDescription)" }
        uiTestSupport.screenFrameAccountID = originalAccount
        uiTestSupport.remoteImageDownloadHandler = originalHandler
        applyUITestMutation(.remoteSessions([remote]))
        let encoder = JSONEncoder()
        if let messageData = try? encoder.encode([original]),
           let object = try? JSONSerialization.jsonObject(with: messageData),
           let data = try? JSONSerialization.data(withJSONObject: ["ok": true, "messages": object]) {
            applyUITestMutation(.remoteImagePage(data, remote))
        }
    }

    /// Load the unmodified C ABI snapshot exported after a real native Agent
    /// turn. Only the isolated workspace changes; message IDs, text, and tool
    /// receipts come from the snapshot and survive the normal Codable round-trip.
    @discardableResult
    func installNativePhotoReplySnapshotForUITesting(_ data: Data, sessionID: String,
                                                     workspacePath: String) -> Bool {
        guard AINativePhotoReplyUITestSupport.isRequested,
              let response = try? JSONDecoder().decode(AIResponse.self, from: data), response.ok,
              let sourceSessions = response.sessions, sourceSessions.contains(where: { $0.id == sessionID }),
              let sourceMessages = response.messages, !sourceMessages.isEmpty,
              let stored = try? JSONEncoder().encode(sourceMessages),
              let restored = try? JSONDecoder().decode([AIMessage].self, from: stored),
              restored == sourceMessages else { return false }
        applyUITestMutation(.workspace(workspacePath))
        applyUITestMutation(.clearRemoteSelection)
        sessions = sourceSessions
        applyUITestMutation(.selectedHistory(sessionID, restored.sorted { $0.id < $1.id }))
        configured = true
        ready = true
        return true
    }

    /// The host receipt comes from the real manual-photo execution. Round-trip
    /// the persisted part representation so a restored result uses the same row.
    @discardableResult
    func installManualPhotoToolReceiptForUITesting(_ output: String, in sessionID: String) -> Bool {
        guard AICameraUITestSupport.isManualToolRequested, selected == sessionID else { return false }
        let part = AIPart(id: "manual-photo-result-part", kind: "tool", tool: "mobile_take_photo",
                          input: "{}", output: output, state: "completed")
        let completed = AIMessage(id: "manual-photo-result-message", role: "assistant", created: 1,
                                  completed: 2, active: false, parts: [part])
        guard let data = try? JSONEncoder().encode(completed),
              let restored = try? JSONDecoder().decode(AIMessage.self, from: data) else { return false }
        applyUITestMutation(.selectedHistory(sessionID, [restored]))
        return restored == completed
    }

    func installSteeringUITestFixture(
        handler: @escaping (AISteeringRequest) async throws -> String
    ) {
        let workspace = FileManager.default.temporaryDirectory
            .appendingPathComponent("steering-outbox-" + ProcessInfo.processInfo.environment[
                "MAICHAT_AI_TEST_ID", default: UUID().uuidString], isDirectory: true)
            .appendingPathComponent("Workspace", isDirectory: true)
        try? FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        applyUITestMutation(.workspace(workspace.path))
        uiTestSupport.sessionSwitchEnabled = true
        uiTestSupport.steeringHandler = handler
        uiTestSupport.screenFrameAccountID = "steering-fixture-owner"
        sessions = [AISession(id: "switch-A", title: "正在整理素材", busy: true,
                              turnId: "msg_fixture_turn_A"),
                    AISession(id: "switch-B", title: "另一个对话", busy: false)]
        selected = "switch-A"
        messages = sessionSwitchUITestMessages("A")
        configured = true
        ready = true
        historyLoaded = true
    }

    /// Exercise the real message projection, composer and durable answer queue.
    /// Only the final native receipt is replaced; no model or user history is used.
    func installQuestionConversationUITestFixture(
        handler: @escaping (AIQuestionAnswerUITestRequest) async throws -> String
    ) {
        installSteeringUITestFixture { _ in
            throw AIBackendError(message: "Question answers must not become steering messages")
        }
        uiTestSupport.questionHandler = handler
        let question = AIQuestion(id: "question-fixture", question: "复现测试问题：选择哪份素材？",
            options: ["第一份本地素材", "第二份本地素材"], sessionId: "switch-A",
            messageId: "question-owner", partId: "question-part", asked: 1000)
        let input = try! JSONSerialization.data(withJSONObject: [
            "question": question.question, "options": question.options])
        questions = [question]
        messages = [AIMessage(id: "question-owner", role: "assistant", created: 900,
            completed: 0, active: true, parts: [
                AIPart(id: "question-intro", kind: "text", text: "请在下方聊天输入框直接回答。"),
                AIPart(id: "question-part", kind: "tool", tool: "question",
                    input: String(decoding: input, as: UTF8.self), state: "running")])]
    }

    /// Keep the normal remote queue, tuple-bound ACK decoder and history projection.
    /// Only the owned peer transport is replaced; no credentials or model task are used.
    func installRemoteQuestionEchoUITestFixture(
        handler: @escaping (AIQuestionAnswerUITestRequest) async throws -> String
    ) {
        installQuestionConversationUITestFixture(handler: handler)
        let peer = AIRemoteSession(sessionID: "switch-A", title: "自有远端问题", updatedAt: 1,
            busy: true, deviceSlot: "mac", deviceName: "Owned peer", deviceID: "owned-question-peer",
            loginSessionID: "owned-question-login", online: true, sessionEpoch: "question-epoch",
            controlsVersion: 1, turnId: "owned-question-turn")
        uiTestSupport.remoteQuestionMessage = messages.first
        applyUITestMutation(.remoteSessions([peer]))
        publishRemoteQuestionEchoUITestHistory(completed: false)
        uiTestSupport.remoteQuestionCommandHandler = { [weak self] remote, id, payload in
            guard let self, let text = payload["text"] as? String,
                  let request = payload["requestId"] as? String, let question = payload["id"] as? String,
                  payload["action"] as? String == "answer" else { throw CancellationError() }
            let answer = try await handler(AIQuestionAnswerUITestRequest(sessionID: remote.sessionID,
                questionID: question, requestID: request, text: text))
            self.uiTestSupport.remoteQuestionAnswer = text
            await self.deliverSessionModelUITestReceipt(owner: remote, id: id,
                result: ["ok": true, "question_id": answer])
        }
    }

    func publishRemoteQuestionEchoUITestHistory(completed: Bool) {
        guard ProcessInfo.processInfo.arguments.contains("--ai-question-remote-echo-ui-test"),
              let peer = remoteSessions.first, let original = uiTestSupport.remoteQuestionMessage else { return }
        var parts = original.parts
        if completed, let index = parts.firstIndex(where: { $0.id == "question-part" }) {
            parts[index].state = "completed"
            parts[index].output = uiTestSupport.remoteQuestionAnswer
        }
        let message = AIMessage(id: original.id, role: original.role, created: original.created,
            completed: original.completed, active: original.active, parts: parts, sessionId: original.sessionId)
        var page = AIResponse(ok: true)
        let pendingOnly = !completed && ProcessInfo.processInfo.arguments.contains("--ai-question-missing-owner-ui-test")
        page.messages = pendingOnly ? [] : [message]; page.questions = completed ? [] : questions
        page.busy = true; page.turnId = "owned-question-turn"; page.session = peer.sessionID
        guard let data = try? JSONEncoder().encode(page) else { return }
        applyUITestMutation(.remoteImagePage(data, peer))
    }

    func installScreenFrameUITestWorkspace(_ path: String, accountID: String) {
        guard ProcessInfo.processInfo.arguments.contains("--ai-screen-frames-ui-test") else { return }
        applyUITestMutation(.workspace(path))
        uiTestSupport.screenFrameAccountID = accountID
    }

    func installImageZoomUITestFixture(_ path: String) {
        let session = "image-zoom-ui-test"
        sessions = [AISession(id: session, title: "图片预览测试", busy: false)]
        selected = session
        let object = ["delivery": "current_ai_session", "path": (path as NSString).lastPathComponent,
                      "type": "image", "mime_type": "image/png", "caption": "图片预览"]
        guard let data = try? JSONSerialization.data(withJSONObject: object),
              let output = String(data: data, encoding: .utf8) else { return }
        let part = AIPart(id: "image-zoom-part", kind: "tool", text: nil,
                          tool: "agent_send_media", input: "{}", output: output,
                          error: nil, state: "completed",
                          path: nil, mimeType: nil)
        messages = [AIMessage(id: "image-zoom-message", role: "assistant", created: 0,
                              completed: 1, active: false, parts: [part])]
        applyUITestMutation(.workspace((path as NSString).deletingLastPathComponent))
        ready = true
    }

    // 固定片段身份逐步追加正文和工具，走正常 Root/消息行而不执行模型或工具。
    func installToolOrderUITestFixture(stage: Int) {
        let session = "tool-order-ui-test"
        func text(_ id: String, _ value: String) -> AIPart {
            AIPart(id: id, kind: "text", text: value)
        }
        func tool(_ id: String, _ name: String, _ result: String, running: Bool = false) -> AIPart {
            AIPart(id: id, kind: "tool", tool: name, input: "{}", output: result,
                   state: running ? "running" : "completed")
        }
        var parts = [text("intro", "先检查文件，再执行处理。"),
                     tool("tool-a1", "file_read", "A1 执行结果"),
                     tool("tool-a2", "file_stat", "A2 执行结果"),
                     text("answer-a", "A 段说明：文件检查已经完成。")]
        if stage > 0 {
            parts.append(tool("tool-b1", "shell", stage == 1 ? "" : "B1 执行结果", running: stage == 1))
        }
        if stage > 1 {
            parts += [text("answer-b", "B 段说明：处理结果已经核对。"),
                      tool("tool-c1", "file_write", "C1 执行结果"),
                      tool("tool-c2", "shell", "C2 执行结果"),
                      text("answer-c", "C 段说明：全部完成。")]
        }
        sessions = [AISession(id: session, title: "工具与正文顺序", busy: stage < 2)]
        selected = session
        messages = [AIMessage(id: "tool-order-message", role: "assistant", created: 1000,
                              completed: stage < 2 ? 0 : 5000, active: stage < 2, parts: parts)]
        configured = true
        ready = true
        historyLoaded = true
    }

    func installDrawerFontUITestFixture() {
        installHistoryUITestFixture(markdown: "偏好设置")
        sessions = [AISession(id: "history-ui-test", title: "偏好设置", busy: false)]
        applyUITestMutation(.remoteSessions([AIRemoteSession(
            sessionID: "drawer-remote", title: "偏好设置", updatedAt: 1793880000000, busy: false,
            deviceSlot: "mac", deviceName: "字体测试 Mac", deviceID: "drawer-font-mac",
            loginSessionID: "drawer-font-login", online: false)]))
    }

    func installMainTabAudioUITestFixture() {
        guard let file = try? ConversationAudioUITestAsset.makeFile(seconds: 60) else { return }
        let workspace = FileManager.default.temporaryDirectory.appendingPathComponent("OwnedAudioTabs/Workspace")
        try? FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        applyUITestMutation(.workspace(workspace.path))
        messages = [AIMessage(id: "owned-main-tab-message", role: "assistant", created: 1000,
            completed: 2000, active: false, parts: [
                AIPart(id: "owned-main-tab-audio", kind: "audio", path: file.path, mimeType: "audio/wav"),
                AIPart(id: "owned-main-tab-code", kind: "text", text: "```text\nOWNED TAB CODE " +
                    String(repeating: "0123456789 ", count: 80) + " END\n```")])]
    }

    func installOwnedRetryProgressUITestFixture() {
        let session = "owned-retry-session", turn = "owned-retry-turn"
        uiTestSupport.screenFrameAccountID = "owned-retry-account"
        sessions = [AISession(id: session, title: "Owned retry", busy: true, turnId: turn)]
        selected = session
        messages = [AIMessage(id: "owned-retry-latest-segment", role: "assistant", created: Int64(Date().timeIntervalSince1970 * 1_000) - 7000, completed: 0, active: true, parts: [])]
        ready = true; configured = true; historyLoaded = true
        applyUITestMutation(.retryProgress(.init(sessionId: session, turnId: turn,
            attempt: 2, limit: 5, delayMs: 400, waitingForConnection: false)))
    }

    func installHistoryUITestFixture(markdown: String? = nil) {
        let session = "history-ui-test"
        sessions = [AISession(id: session, title: "历史会话", busy: false)]
        selected = session
        messages = (0..<80).map { index in
            let part = AIPart(id: "history-part-\(index)", kind: "text",
                              text: index == 79 ? (markdown ?? "历史消息 \(index)\n第二行内容")
                                                : "历史消息 \(index)\n第二行内容", tool: nil,
                              input: nil, output: nil, error: nil, state: nil,
                              path: nil, mimeType: nil)
            return AIMessage(id: "history-message-\(index)", role: "assistant",
                             created: Int64(index), completed: Int64(index + 1),
                             active: false, parts: [part])
        }
        ready = true
    }

    #if targetEnvironment(simulator)
    // 从自有 snapshot 形状经过普通解码和推理剥离，验证真实消息行；不调用模型或读取用户库。
    func installEmptyCompletionUITestFixture() {
        let shape = ProcessInfo.processInfo.environment["MAICHAT_EMPTY_COMPLETION_SHAPE"] ?? "empty"
        var parts: [[String: Any]] = []
        switch shape {
        case "reasoning": parts = [["id": "owned-reasoning", "kind": "reasoning", "text": "OWNED HIDDEN REASONING"]]
        case "whitespace": parts = [["id": "owned-space", "kind": "text", "text": " \n\t\r "]]
        case "text", "source-text": parts = [["id": "owned-text", "kind": "text", "text": "OWNED VISIBLE ANSWER"]]
        case "tool": parts = [["id": "owned-tool", "kind": "tool", "tool": "shell", "input": "{}",
                                "output": "OWNED TOOL OUTPUT", "state": "completed"]]
        case "question": parts = [["id": "owned-question", "kind": "tool", "tool": "question",
                                    "input": "{\"question\":\"OWNED QUESTION\",\"options\":[]}", "state": "completed"]]
        case "media": parts = [["id": "owned-media", "kind": "image", "path": "/owned/missing.png", "mimeType": "image/png"]]
        case "unknown": parts = [["id": "owned-unknown", "kind": "future-content"]]
        case "attachment": parts = [["id": "owned-attachment", "kind": "text", "attachment_id": "owned-file"]]
        case "reasoning-path": parts = [["id": "owned-reasoning", "kind": "reasoning", "path": "/owned/attachment"]]
        default: break
        }
        let snapshot: [String: Any] = ["ok": true, "messages": [
            ["id": "owned-input", "role": "user", "created": 500, "completed": 600,
             "active": false, "parts": [["id": "owned-user-text", "kind": "text", "text": "OWNED INPUT " + shape]]],
            ["id": "owned-empty-answer", "role": "assistant", "created": 1000,
             "completed": shape == "interrupted" || shape == "active" ? 0 : shape == "empty" ? 1000 : 19000,
             "active": shape == "active", "parts": parts]
        ]]
        do {
            let decoded = try JSONDecoder().decode(AIResponse.self, from: JSONSerialization.data(withJSONObject: snapshot))
            messages = (decoded.messages ?? []).map { $0.withoutReasoningText() }
            if shape == "projection" { messages[1].questionProjection = true }
            if shape == "intermediate" { messages[1].isLastDisplayFragment = false }
            if shape == "source-text" {
                messages[1].sourceParts = messages[1].parts
                messages[1] = AIMessage(id: messages[1].id, role: "assistant", created: 1000,
                                        completed: 19000, active: false, parts: [],
                                        sourceParts: messages[1].sourceParts)
            }
            precondition(!messages[1].copyText.contains("本次未生成可显示的回复"))
            sessions = [AISession(id: "owned-empty-session", title: "空回复形状", busy: shape == "active")]
            selected = "owned-empty-session"
            ready = true
            historyLoaded = true
            if shape == "expired-error" { showTransientError("OWNED TRANSIENT ERROR", duration: .seconds(8)) }
        } catch {
            preconditionFailure("Invalid owned empty-completion fixture: \(error)")
        }
    }
    #endif

    func installStreamingTypingUITestFixture() {
        let session = "stream-typing-ui-test"
        sessions = [AISession(id: session, title: "流式输入测试", busy: true)]
        selected = session
        messages = (0..<30).map { index in
            let part = AIPart(id: "stream-old-part-\(index)", kind: "text",
                              text: "先前的消息 \(index)", tool: nil,
                              input: nil, output: nil, error: nil, state: nil,
                              path: nil, mimeType: nil)
            return AIMessage(id: String(format: "stream-message-%02d", index),
                             role: "assistant", created: Int64(index),
                             completed: Int64(index + 1), active: false, parts: [part])
        }
        ready = true
        historyLoaded = true
        Task { @MainActor [weak self] in
            for index in 0..<60 {
                try? await Task.sleep(for: .milliseconds(100))
                guard let self, self.selected == session else { return }
                let part = AIPart(id: "stream-active-part", kind: "text",
                                  text: String(repeating: "正在输出内容。", count: index + 1),
                                  tool: nil, input: nil, output: nil, error: nil, state: nil,
                                  path: nil, mimeType: nil)
                let active = AIMessage(id: "stream-message-30", role: "assistant",
                                       created: 30, completed: 0, active: true, parts: [part])
                if self.messages.count == 30 { self.messages.append(active) }
                else { self.messages[30] = active }
            }
        }
    }

    func installSessionSwitchUITestFixture() {
        uiTestSupport.sessionSwitchEnabled = true
        sessions = ["A", "B", "C"].map {
            AISession(id: "switch-\($0)", title: "对话 \($0)", busy: false)
        }
        applyUITestMutation(.remoteSessions([AIRemoteSession(
            sessionID: "remote-demo", title: "Mac 上的编译任务", updatedAt: nil, busy: false,
            deviceSlot: "mac", deviceName: "工作 Mac", deviceID: "fixturemac",
            loginSessionID: "fixturelogin", online: false)]))
        selected = "switch-A"
        messages = sessionSwitchUITestMessages("A")
        ready = true
        historyLoaded = true
    }

    // 普通消息行展示合同，自有文件元数据与 Core envelope 一致，不触发模型或 IM。
    func installFileArtifactUITestFixture(workspace: URL, files: [URL]) {
        installSessionSwitchUITestFixture()
        applyUITestMutation(.workspace(workspace.path))
        selected = "owned-file-artifact-session"
        sessions = [AISession(id: selected, title: "本轮文件", busy: false)]
        let parts = files.enumerated().compactMap { index, file -> AIPart? in
            let size = (try? file.resourceValues(forKeys: [.fileSizeKey]))?.fileSize ?? 0
            let value: [String: Any] = ["delivery": "current_ai_session", "type": "file",
                "path": file.lastPathComponent, "name": file.lastPathComponent,
                "mime_type": file.pathExtension == "pdf" ? "application/pdf" :
                    file.pathExtension == "md" ? "text/markdown" :
                    file.pathExtension == "html" ? "text/html" : "application/zip", "bytes": size,
                "caption": index == 0 ? "本轮报告，点击可预览或分享。" :
                    file.pathExtension == "md" ? "文档正文首屏，点击查看全文。" : "整理后的资料归档。"]
            guard let data = try? JSONSerialization.data(withJSONObject: value) else { return nil }
            return AIPart(id: "owned-file-" + file.pathExtension + "-part", kind: "tool",
                tool: "agent_send_file", input: "{}", output: String(decoding: data, as: UTF8.self),
                state: "completed")
        }
        messages = [AIMessage(id: "owned-file-artifact-message", role: "assistant", created: 1,
                              completed: 2, active: false, parts: parts)]
        configured = true
        ready = true
        historyLoaded = true
    }

    func installWelcomeUITestFixture() {
        sessions = []
        selected = ""
        applyUITestMutation(.clearRemoteSelection)
        messages = []
        configured = true
        ready = true
        historyLoaded = true
    }

    func installMediaDraftUITestFixture() {
        installSessionSwitchUITestFixture()
        let workspace = FileManager.default.temporaryDirectory
            .appendingPathComponent("ai-media-draft-ui-test", isDirectory: true)
        guard let video = Bundle.main.url(forResource: "ffplay-sample", withExtension: "mp4"),
              (try? FileManager.default.createDirectory(
                at: workspace, withIntermediateDirectories: true
              )) != nil else { return }
        let image = UIGraphicsImageRenderer(size: CGSize(width: 220, height: 160))
            .image { context in
                UIColor.systemBlue.setFill()
                context.fill(CGRect(x: 0, y: 0, width: 220, height: 160))
                UIColor.white.setFill()
                context.fill(CGRect(x: 45, y: 45, width: 130, height: 70))
            }
        let imageFile = workspace.appendingPathComponent("draft-image.png")
        let emptyDraftImageFile = workspace.appendingPathComponent("empty-draft-image.png")
        let videoFile = workspace.appendingPathComponent("draft-video.mp4")
        guard let imageData = image.pngData(),
              (try? imageData.write(to: imageFile, options: .atomic)) != nil,
              (try? imageData.write(to: emptyDraftImageFile, options: .atomic)) != nil else {
            return
        }
        if !FileManager.default.fileExists(atPath: videoFile.path) {
            try? FileManager.default.copyItem(at: video, to: videoFile)
        }
        applyUITestMutation(.workspace(workspace.path))
        var attachments: [String: [AIImportedFile]] = [:]
        attachments[selected] = [
            AIImportedFile(relativePath: imageFile.lastPathComponent,
                           mimeType: "image/png", isImage: true),
            AIImportedFile(relativePath: videoFile.lastPathComponent,
                           mimeType: "video/mp4", isImage: false)
        ]
        attachments[""] = [
            AIImportedFile(relativePath: emptyDraftImageFile.lastPathComponent,
                           mimeType: "image/png", isImage: true)
        ]
        // 模拟过去的首发目标仍存在，检验手动回到空草稿再选 A 不会误迁移文字。
        applyUITestMutation(.attachments(attachments, firstMessageSessionID: "switch-A"))
    }

    private func sessionSwitchUITestMessages(_ title: String) -> [AIMessage] {
        (0..<80).map { index in
            let part = AIPart(id: "switch-part-\(title)-\(index)", kind: "text",
                              text: "\(title) 历史消息 \(index)\n第二行内容", tool: nil,
                              input: nil, output: nil, error: nil, state: nil,
                              path: nil, mimeType: nil)
            return AIMessage(id: "switch-\(title)-message-\(index)", role: "assistant",
                             created: Int64(index), completed: Int64(index + 1),
                             active: false, parts: [part])
        }
    }

    func selectUITestConversationIfNeeded(_ id: String) -> Bool {
        guard uiTestSupport.sessionSwitchEnabled else { return false }
        applyUITestMutation(.selectedHistory(id, sessionSwitchUITestMessages(String(id.suffix(1)))))
        return true
    }
}
#endif

#endif
