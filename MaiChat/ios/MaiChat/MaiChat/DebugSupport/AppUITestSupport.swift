// 测试宿主与素材仅供 Debug 使用，正式页面不在本文件实现。
#if DEBUG
import MaiChatCore
import SwiftUI
import UserNotifications
import UIKit
import PDFKit

#if DEBUG && targetEnvironment(simulator)
// 仅模拟器使用回环服务的临时手机会话，跳过自动登录与腾讯 SDK 初始化。
private struct StudioLoopbackScanner: View {
    @StateObject private var app = RemoteIMAppState(loadedSettings: .empty)
    @StateObject private var inbox = StudioInbox(storageRoot: FileManager.default.temporaryDirectory
        .appendingPathComponent("studio-simulator", isDirectory: true))
    @State private var scan = !ProcessInfo.processInfo.arguments.contains("--studio-resume")
    @State private var ready = false
    @State private var failed = false

    var body: some View {
        Group {
            if ready {
                NavigationStack {
                    List { StudioFriendRows(nickname: "小麦", inbox: ProcessInfo.processInfo.arguments.contains("--studio-maiim-test") ? app.studioInbox : inbox) }
                        .navigationTitle("好友列表")
                        .task(id: scan) {
                            guard !scan else { return }
                            do { try await loadMockDevices() } catch { failed = true }
                        }
                }
                .environmentObject(app)
                .fullScreenCover(isPresented: $scan) {
                    MaiChatQRScanSheet { _ in }.environmentObject(app)
                }
            } else if failed {
                Text("回环服务不可用")
            } else {
                ProgressView().task {
                    do {
                        try await MaiChatAuthClient.shared.useStudioFixture()
                        ready = true
                    } catch { failed = true }
                }
            }
        }
    }

    // 此收件箱没有 SDK 发送器。只接受隔离服务设备，按桌面协议合成回复。
    private func loadMockDevices() async throws {
        let r = try await MaiChatAuthClient.shared.studioDevices()
        guard r.mock == true else { throw StudioSessionFrame.InvalidFrame() }
        if ProcessInfo.processInfo.arguments.contains("--studio-maiim-test") {
            try await app.prepareStudioMailFixture(r)
            return
        }
        inbox.sendFile = { [weak inbox] login, peer, data, file in
            let e = try StudioFileEnvelope.decode(data)
            let f = e.studio
            let response = StudioSessionFrame(ns: f.ns, v: 1, id: UUID().uuidString, kind: "attachment",
                from: f.to, to: f.from, text: "电脑返回附件", replyTo: f.id)
            let reply = StudioFileEnvelope(namespace: e.namespace, version: 2, origin: "machine",
                                           attachment: e.attachment, studio: response)
            inbox?.receiveFile(login: login, sender: peer, envelope: try StudioFileEnvelope.decode(reply.encoded())) {
                target, done in
                do { try FileManager.default.copyItem(at: file.url, to: target); done(true) }
                catch { done(false) }
            }
            inbox?.receive(login: login, sender: peer, frame: .init(ns: f.ns, v: 1, id: UUID().uuidString,
                kind: "result", from: f.to, to: f.from, text: "附件已处理", replyTo: f.id))
        }
        inbox.send = { [weak inbox] login, peer, data in
            let f = try StudioSessionFrame.decode(data)
            @MainActor func receive(_ kind: String, _ session: String, _ text: String) throws {
                let response = StudioSessionFrame(ns: StudioSessionFrame.namespace, v: 1,
                    id: UUID().uuidString, kind: kind, from: .init(device: f.to.device, session: session),
                    to: .init(device: "owner", session: "inbox"), text: text, replyTo: f.id)
                inbox?.receive(login: login, sender: peer, frame: try StudioSessionFrame.decode(response.encoded()))
            }
            if f.kind == "list" {
                try receive("session", "fixture", f.to.device == "second-pc" ? "另一台的设计" : "产品设计")
                try receive("session", "other", "周报汇总")
                // Exercise the six Studio avatar hues with fixed wire identities.
                if f.to.device != "second-pc" {
                    try receive("session", "daily", "每日代码巡检")
                    try receive("session", "design", "视频分镜")
                    try receive("session", "launch", "版本发布")
                    try receive("session", "mobile", "客户端开发")
                }
                try receive("end", "catalog", "sessions")
            } else if f.kind == "input" {
                try receive("receipt", f.to.session, "已接收")
                try receive("result", f.to.session, "已收到\n" + f.text)
            }
        }
        // Deliberately reuse both session IDs on another synthetic computer.
        let second = StudioRoster.Device(deviceId: "second-pc", deviceName: "Windows 工作站",
            platform: "windows", imUserId: "ms_test_win", expires: 4_000_000_000_000)
        // Two installations per platform exercise the per-platform avatar counters.
        let mac = StudioRoster.Device(deviceId: "test-mac", deviceName: "Mac mini",
            platform: "mac", imUserId: "ms_test_mac2", expires: second.expires)
        let pc = StudioRoster.Device(deviceId: "test-win", deviceName: "Windows 笔记本",
            platform: "windows", imUserId: "ms_test_win2", expires: second.expires)
        try inbox.install(.init(appId: r.appId, ownerId: r.ownerId, human: r.human,
                                devices: r.devices + [mac, second, pc], mock: nil), owner: r.ownerId, login: r.human)
    }
}

/// 只持有请求 UUID 和宿主的安全状态；测试密码仍由 XCTest 输入正常 SecureField，
/// 探针不知道密码，也不向工具 JSON、诊断日志或模型请求写入密码。
private struct PasswordToolUITestProbe: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var requestID: String?
    @State private var output = "idle"
    @State private var busy = false

    var body: some View {
        VStack(spacing: 6) {
            HStack {
                Button("打开密码工具") { Task { await run(action: "open") } }
                    .accessibilityIdentifier("password-tool-open")
                Button("查询状态") { Task { await run(action: "status") } }
                    .disabled(requestID == nil)
                    .accessibilityIdentifier("password-tool-status")
            }
            .disabled(busy || !appState.hasUnifiedAccount)
            Text("密码工具状态")
                .font(.caption2)
                .accessibilityIdentifier("password-tool-output")
                .accessibilityValue(output)
        }
        .padding(8)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
        .padding(.trailing, 8)
    }

    private func run(action: String) async {
        guard !busy else { return }
        busy = true
        defer { busy = false }
        var arguments: [String: String] = ["action": action]
        if action == "status", let requestID { arguments["request_id"] = requestID }
        guard let data = try? JSONSerialization.data(withJSONObject: arguments),
              let encoded = String(data: data, encoding: .utf8) else { return }
        let result = await AIMobileHostToolProvider.shared.execute(
            name: "maichat_change_password", argumentsJSON: encoded)
        guard let raw = result.output, let bytes = raw.data(using: .utf8),
              let value = try? JSONSerialization.jsonObject(with: bytes) as? [String: Any],
              Set(value.keys).isSubset(of: ["request_id", "opened", "status", "changed", "error_code", "message"]),
              let id = value["request_id"] as? String, UUID(uuidString: id) != nil else {
            // 未知字段不能进入探针状态；固定失败标记也让 UI 契约测试直接失败而非吞掉泄漏。
            output = "invalid-password-tool-response"
            return
        }
        requestID = id
        output = raw
    }
}

/// 实际 UIKit 排版→同一个安全输入页→普通 C ABI 加密→PDFKit 独立打开验证。
/// 密码只在异步函数局部变量中使用；探针状态仅保存布尔结果和测试输出路径。
private struct PdfSecurityUITestProbe: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @ObservedObject private var model = AIAssistantModel.shared
    @State private var busy = false
    @State private var result = "idle"

    var body: some View {
        VStack {
            Button("测试 PDF 保护") { Task { await run() } }
                .disabled(busy || !appState.hasUnifiedAccount || model.workspacePath.isEmpty)
                .accessibilityIdentifier("pdf-security-run")
            Text("PDF 保护结果").font(.caption2)
                .accessibilityIdentifier("pdf-security-output")
                .accessibilityValue(result)
        }
        .padding(8)
        .background(.regularMaterial, in: RoundedRectangle(cornerRadius: 10))
        .padding(.trailing, 8)
    }

    private func run() async {
        guard !busy else { return }
        busy = true
        result = "running"
        defer { busy = false }
        let directory = URL(fileURLWithPath: model.workspacePath, isDirectory: true)
            .appendingPathComponent("pdf-protection-ui-\(UUID().uuidString)", isDirectory: true)
        let source = directory.appendingPathComponent("source.pdf")
        let output = directory.appendingPathComponent("protected.pdf")
        let alias = directory.deletingLastPathComponent()
            .appendingPathComponent("pdf-output-alias-\(UUID().uuidString)", isDirectory: true)
        defer {
            try? FileManager.default.removeItem(at: source)
            try? FileManager.default.removeItem(at: alias)
        }
        func publish(_ fields: [String: Any]) {
            guard let data = try? JSONSerialization.data(withJSONObject: fields),
                  let text = String(data: data, encoding: .utf8) else { return }
            result = text
        }
        do {
            try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
            // 模拟真机 /var 等父目录别名；核心回传规范路径后，普通宿主不能把成功误报成失败。
            try FileManager.default.createSymbolicLink(at: alias, withDestinationURL: directory)
            let metadata = try MaiPdfRenderer.render(html:
                "<html><body><h1>MaiChat PDF</h1><p>private fixture content</p></body></html>", output: source)
            guard let sourceDocument = PDFDocument(url: source), sourceDocument.pageCount > 0 else {
                publish(["status": "failed", "stage": "native-render"]); return
            }
            let sourcePages = sourceDocument.pageCount
            let password = try await AIPdfPasswordRequests.shared.requestPassword(appState: appState)
            let delivered = try await MaiPdfSecurity.encrypt(source: source,
                output: alias.appendingPathComponent("protected.pdf"), password: password)
            guard delivered.standardizedFileURL == output.resolvingSymlinksInPath().standardizedFileURL else {
                publish(["status": "failed", "stage": "canonical-output"]); return
            }
            guard let document = PDFDocument(url: output), document.isLocked else {
                publish(["status": "failed", "stage": "not-locked"]); return
            }
            let wrongPassword = password == "deliberately-wrong" ? "another-wrong" : "deliberately-wrong"
            guard !document.unlock(withPassword: wrongPassword), document.isLocked,
                  document.unlock(withPassword: password),
                  document.string?.contains("private fixture content") == true else {
                publish(["status": "failed", "stage": "independent-reader"]); return
            }
            publish(["status": "passed", "locked_without_password": true,
                     "wrong_password_rejected": true, "content_readable": true,
                     "path": output.path, "source_pages": sourcePages,
                     "encrypted_pages": document.pageCount, "renderer_pages": metadata["pages"] ?? 0])
        } catch is CancellationError {
            publish(["status": "canceled", "output_exists": FileManager.default.fileExists(atPath: output.path)])
        } catch {
            // 不保存底层异常或密码；任何阶段失败都只输出固定无凭据分类。
            publish(["status": "failed", "stage": "pdf-operation"])
        }
    }
}
#endif

#if targetEnvironment(simulator)
/// 只在自有模拟器运行；所有 gate 都由确定性 continuation 释放，不依赖 sleep 或真实通知权限。
@MainActor
private final class RemoteIMDNDProbeGate {
    private var entered = false
    private var released = false
    private var entryWaiters: [CheckedContinuation<Void, Never>] = []
    private var releaseWaiters: [CheckedContinuation<Void, Never>] = []
    func enter() async {
        entered = true
        let waiters = entryWaiters; entryWaiters.removeAll()
        waiters.forEach { $0.resume() }
        if !released { await withCheckedContinuation { releaseWaiters.append($0) } }
    }
    func waitUntilEntered() async {
        if !entered { await withCheckedContinuation { entryWaiters.append($0) } }
    }
    func release() {
        released = true
        let waiters = releaseWaiters; releaseWaiters.removeAll()
        waiters.forEach { $0.resume() }
    }
}

@MainActor
private final class RemoteIMDNDProbeDelivery: RemoteIMNotificationDelivery {
    var authorizationGate: RemoteIMDNDProbeGate?
    var addGate: RemoteIMDNDProbeGate?
    var pendingGate: RemoteIMDNDProbeGate?
    var pending: Set<String> = []
    var delivered: Set<String> = []
    var requests: [String: UNNotificationRequest] = [:]
    var addCalls = 0
    var authorizationCalls = 0
    var authorization: UNAuthorizationStatus = .authorized
    var badge = -1
    var failNextAdd = false
    func authorizationStatus() async -> UNAuthorizationStatus {
        authorizationCalls += 1
        let status = authorization
        let gate = authorizationGate; authorizationGate = nil
        if let gate { await gate.enter() }
        return status
    }
    func add(_ request: UNNotificationRequest) async throws {
        addCalls += 1
        let gate = addGate; addGate = nil
        if let gate { await gate.enter() }
        if failNextAdd { failNextAdd = false; throw RemoteIMDNDProbeFailure(message: "owned-add-error") }
        requests[request.identifier] = request
    }
    func pendingIdentifiers() async -> [String] {
        let snapshot = Array(pending)
        let gate = pendingGate; pendingGate = nil
        if let gate { await gate.enter() }
        return snapshot
    }
    func deliveredIdentifiers() async -> [String] { Array(delivered.union(requests.keys)) }
    func removePending(_ identifiers: [String]) { pending.subtract(identifiers) }
    func removeDelivered(_ identifiers: [String]) {
        delivered.subtract(identifiers)
        for identifier in identifiers { requests.removeValue(forKey: identifier) }
    }
    func setBadgeCount(_ count: Int) { badge = count }
}

private struct RemoteIMDNDProbeFailure: Error { let message: String }

@MainActor
private struct RemoteIMDNDContractProbe: View {
    @State private var output = "idle"
    @State private var busy = false
    var body: some View {
        VStack(spacing: 4) {
            Button("核验消息通知策略") { Task { await run() } }
                .disabled(busy)
                .accessibilityIdentifier("notification-dnd-contract-run")
            Text("通知策略结果")
                .accessibilityIdentifier("notification-dnd-contract-result")
                .accessibilityValue(output)
        }
        .font(.caption)
        .padding(6)
    }

    private func require(_ value: Bool, _ message: String) throws {
        if !value { throw RemoteIMDNDProbeFailure(message: message) }
    }

    private func run() async {
        guard !busy else { return }
        busy = true; output = "running"
        defer { busy = false }
        let suite = "MaiChat.DND.ControllerProbe.\(UUID().uuidString)"
        guard let defaults = UserDefaults(suiteName: suite) else { output = "failed:defaults"; return }
        defer { defaults.removePersistentDomain(forName: suite) }
        let delivery = RemoteIMDNDProbeDelivery()
        let notifications = RemoteIMSystemNotificationCenter(defaults: defaults, delivery: delivery)
        let scenario = ProcessInfo.processInfo.environment["MAICHAT_DND_SCENARIO"] ?? "interleavings"
        func post(_ body: String, _ count: Int,
                  _ permit: RemoteIMNotificationPreferences.Permit? = nil,
                  peer: String = "owned-peer") async -> RemoteIMNotificationPostResult {
            await notifications.post(peerUserID: peer, title: "Owned fixture", body: body,
                                     badgeCount: count, permit: permit)
        }
        do {
            switch scenario {
            case "push-registration":
                // 先连接后授权、令牌轮换、免打扰期间回调，以及旧查询迟到。
                var updates = 0
                notifications.sessionPushRegistrationDidChange = { updates += 1 }
                let first = Data(repeating: 1, count: 32)
                let next = Data(repeating: 2, count: 32)
                notifications.acceptSessionToken(first)
                try require(updates == 0 && notifications.sessionPushRegistration == .pending, "early-unregister")
                await notifications.refreshAuthorizationStatus()
                notifications.acceptSessionToken(first)
                try require(updates == 1 && notifications.sessionPushRegistration == .enabled(String(repeating: "01", count: 32)),
                            "initial-registration")
                if let cleanup = notifications.setDoNotDisturb(true) { await cleanup.value }
                notifications.acceptSessionToken(next)
                try require(updates == 2 && notifications.sessionPushRegistration == .disabled, "muted-registration")
                notifications.setDoNotDisturb(false)
                try require(updates == 3 && notifications.sessionPushRegistration == .enabled(String(repeating: "02", count: 32)),
                            "token-replacement")
                let query = RemoteIMDNDProbeGate()
                delivery.authorizationGate = query
                let old = Task { @MainActor in await notifications.refreshAuthorizationStatus() }
                await query.waitUntilEntered()
                delivery.authorization = .denied
                await notifications.refreshAuthorizationStatus()
                query.release()
                await old.value
                try require(updates == 4 && notifications.sessionPushRegistration == .disabled, "stale-authorization")
                delivery.authorization = .authorized
                await notifications.refreshAuthorizationStatus()
                notifications.acceptSessionToken(first)
                try require(updates == 6, "new-authorization-or-token")
            case "stale-permit":
                notifications.updateBadgeCount(1)
                let oldPermit = notifications.prepareNotification()
                if let cleanup = notifications.setDoNotDisturb(true) { await cleanup.value }
                notifications.setDoNotDisturb(false)
                notifications.updateBadgeCount(2)
                let result = await post("stale-preview", 1, oldPermit)
                try require(result == .suppressed, "stale-permit-was-not-suppressed")
                try require(delivery.badge == 2, "stale-permit-regressed-authoritative-badge")
                try require(delivery.addCalls == 0, "stale-permit-reached-add")
            case "reordered-previews":
                notifications.updateBadgeCount(1)
                let oldPermit = notifications.prepareNotification()
                notifications.updateBadgeCount(2)
                let currentPermit = notifications.prepareNotification()
                let current = await post("current-preview", 2, currentPermit)
                let late = await post("late-old-preview", 1, oldPermit)
                try require(current == .posted && late == .posted, "valid-previews-were-not-posted")
                try require(delivery.badge == 2, "late-preview-regressed-authoritative-badge")
                try require(delivery.requests["remote-im-message-owned-peer"]?.content.badge?.intValue == 2,
                            "late-preview-content-badge-was-not-current")
            case "read-decrease":
                notifications.updateBadgeCount(2)
                let gate = RemoteIMDNDProbeGate(); delivery.addGate = gate
                let task = Task { @MainActor in await post("before-read", 2) }
                await gate.waitUntilEntered()
                notifications.updateBadgeCount(0)
                gate.release()
                let result = await task.value
                try require(result == .posted, "read-decrease-post-result")
                try require(delivery.badge == 0, "read-decrease-was-lost")
                let afterRead = await post("late-after-read", 2)
                try require(afterRead == .posted, "after-read-post-result")
                try require(delivery.badge == 0, "after-read-old-preview-regressed-badge")
                try require(delivery.requests["remote-im-message-owned-peer"]?.content.badge?.intValue == 0,
                            "after-read-content-badge-was-not-zero")
            case "interleavings":
                delivery.pending = ["remote-im-message-legacy", "call-owned"]
                delivery.delivered = ["remote-im-message-delivered", "capture-ongoing-owned"]
                notifications.updateBadgeCount(12)
                if let cleanup = notifications.setDoNotDisturb(true) { await cleanup.value }
                try require(delivery.pending == ["call-owned"] && delivery.delivered == ["capture-ongoing-owned"],
                            "cleanup-crossed-message-prefix")
                let muted = await post("muted", 12)
                try require(muted == .suppressed && delivery.addCalls == 0 && delivery.badge == 12,
                            "muted-post-or-badge")
                notifications.setDoNotDisturb(false)
                try require(delivery.addCalls == 0, "unmute-replayed-muted-history")

                // add 已在系统后端挂起，on/off 后同 peer 的新 add 必须排在旧撤销之后。
                let oldAdd = RemoteIMDNDProbeGate(); delivery.addGate = oldAdd
                let oldTask = Task { @MainActor in await post("old-add", 12) }
                await oldAdd.waitUntilEntered()
                let cleanup = notifications.setDoNotDisturb(true)
                notifications.setDoNotDisturb(false)
                let newTask = Task { @MainActor in await post("new-add", 12) }
                oldAdd.release()
                let oldResult = await oldTask.value
                let newResult = await newTask.value
                if let cleanup { await cleanup.value }
                try require(oldResult == .suppressed && newResult == .posted, "old-add-result-or-new-add-lost")
                try require(delivery.requests["remote-im-message-owned-peer"]?.content.body == "new-add",
                            "old-completion-deleted-new-same-peer")

                // on 的 prefix 枚举尚未回调，off 后另一个 peer 的新提醒不能被旧批量清理删除。
                let enumeration = RemoteIMDNDProbeGate(); delivery.pendingGate = enumeration
                delivery.pending.insert("remote-im-message-legacy-pending")
                let lateCleanup = notifications.setDoNotDisturb(true)
                await enumeration.waitUntilEntered()
                notifications.setDoNotDisturb(false)
                let another = await post("other-peer-new", 12, peer: "owned-other")
                enumeration.release()
                if let lateCleanup { await lateCleanup.value }
                try require(another == .posted && delivery.requests["remote-im-message-owned-other"]?.content.body == "other-peer-new",
                            "late-prefix-cleanup-deleted-new-peer")
                try require(delivery.pending.contains("call-owned") && delivery.delivered.contains("capture-ongoing-owned") && delivery.badge == 12,
                            "nonmessage-or-badge-was-altered")

                // 权限查询也属于旧工作；即便开关又关闭，也不得把旧 permit 重新放行。
                let authorization = RemoteIMDNDProbeGate(); delivery.authorizationGate = authorization
                let staleTask = Task { @MainActor in await post("old-settings-query", 12) }
                await authorization.waitUntilEntered()
                if let cleanup = notifications.setDoNotDisturb(true) { await cleanup.value }
                notifications.setDoNotDisturb(false)
                authorization.release()
                let staleResult = await staleTask.value
                try require(staleResult == .suppressed, "old-authorization-query-revived")
                delivery.failNextAdd = true
                let failure = await post("owned-error", 12)
                try require(failure == .failed, "posting-error-was-hidden")
            default: throw RemoteIMDNDProbeFailure(message: "unknown-scenario")
            }
            output = "passed"
        } catch let error as RemoteIMDNDProbeFailure { output = "failed:" + error.message }
        catch { output = "failed:unexpected" }
    }
}

/// 自有工具卡只进入模拟器内存消息，不经过 SDK、SQLite 或模型执行路径。
/// 字段与 C++ canonical card 一致；固定消息 UUID 让交互测试始终定位原记录。
private enum IMToolTimelineUITestFixture {
    static let peer = "bars-peer-34"
    static let secondPeer = "bars-peer-33"

    static var isEnabled: Bool {
        ProcessInfo.processInfo.arguments.contains("--ai-ui-test") &&
            ProcessInfo.processInfo.arguments.contains("--im-tool-timeline-ui-test") &&
            ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"].flatMap(UUID.init(uuidString:)) != nil
    }

    static var usesLargeRun: Bool {
        isEnabled && ProcessInfo.processInfo.environment["MAICHAT_IM_TOOL_LARGE_RUN"] == "1"
    }

    static func messages(owner: String) -> [RemoteIMMessage] {
        guard isEnabled else { return [] }
        // 40 条工具跨越普通分页窗口，折叠后不足一屏会自动补页，详情由用户展开。
        let runNumbers = usesLargeRun ? Array(101...140) : [1, 2, 3]
        var result = runNumbers.enumerated().compactMap { index, number in
            card(number: number, owner: owner, peer: peer, second: Double(1000 + index))
        }
        result += [
            // 同一 turn 的单卡被普通正文隔开，不能合并进前面的摘要。
            card(number: 10, owner: owner, peer: peer, second: 2001),
            card(number: 31, owner: owner, peer: secondPeer, second: 3000),
            card(number: 32, owner: owner, peer: secondPeer, second: 3001),
        ].compactMap { $0 }
        result.append(RemoteIMMessage(
            id: messageID(20), remoteID: "owned-tool-body-boundary",
            fromUserID: peer, toUserID: owner, text: "OWNED TOOL BODY BOUNDARY",
            direction: .incoming, status: .received,
            createdAt: Date(timeIntervalSince1970: 2000)))
        result.append(RemoteIMMessage(
            id: messageID(21), remoteID: "owned-tool-quote-message",
            fromUserID: peer, toUserID: owner, text: "OWNED TOOL QUOTE MESSAGE",
            quote: RemoteIMQuote(messageID: usesLargeRun ? "owned-tool-card-105" : "owned-tool-card-2", senderID: peer,
                                 digest: "OWNED TOOL QUOTE TARGET", kind: "text"),
            direction: .incoming, status: .received,
            createdAt: Date(timeIntervalSince1970: 2002)))
        return result
    }

    static func fourthMessage(owner: String) -> RemoteIMMessage? {
        guard isEnabled, !usesLargeRun else { return nil }
        // 仍排在正文边界之前；追加只改变消息集合，不重建已有行或重置 UI 详情状态。
        return card(number: 4, owner: owner, peer: peer, second: 1003)
    }

    private static func messageID(_ number: Int) -> UUID {
        UUID(uuidString: String(format: "6D672901-0000-4000-8000-%012d", number))!
    }

    // Replicate a long shell/Python title without executing it or reading user data.
    private static var longCommand: String {
        (["/bin/zsh -lc \"python3 - <<'PY'", "# OWNED_LONG_COMMAND_START"] +
         (1...18).map { "print('OWNED_LONG_LINE_\($0) — preserved script text')" } +
         ["print('OWNED_LONG_COMMAND_END')", "PY\""]).joined(separator: "\n")
    }

    private static func card(number: Int, owner: String, peer: String,
                             second: TimeInterval) -> RemoteIMMessage? {
        let scope = "owned-im-tool-" + (ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"] ?? "")
        let source = "owned-session", thread = "owned-thread", turn = "owned-turn"
        let itemID = "owned-item-\(number)"
        let command = number == 1 && ProcessInfo.processInfo.environment["MAICHAT_IM_TOOL_LONG_COMMAND"] == "1"
            ? longCommand : "printf 'owned command \(number)\\n'"
        let running = number == 3
        let failed = number == 2
        let phase = running ? "running" : (failed ? "failed" : "completed")
        let output = number == 1
            ? (1...180).map { String(format: "OWNED OUTPUT %03d — preserved command output", $0) }.joined(separator: "\n")
            : "OWNED TOOL OUTPUT \(number)"
        guard let keyData = try? JSONSerialization.data(withJSONObject: [scope, peer, source, thread, turn, itemID]),
              let key = String(data: keyData, encoding: .utf8) else { return nil }
        var value: [String: Any] = [
            "schema": "multi-ai-code-tool-card", "version": 1,
            "scopeKey": scope, "peerId": peer, "sourceSessionId": source,
            "threadId": thread, "turnId": turn, "itemId": itemID,
            "cardKey": "tool-card:" + key, "toolType": "commandExecution",
            "title": String(command.replacingOccurrences(of: "\n", with: " ").prefix(512)), "phase": phase, "output": output,
            "running": running, "failed": failed, "completed": !running,
            "incomplete": number == 2 || running, "truncated": number == 2,
            "outputTruncated": number == 2, "originalBytes": output.utf8.count,
            "sequence": running ? 1 : 2, "createdAtMs": Int(second * 1000),
            "updatedAtMs": Int(second * 1000), "messageId": "owned-frame-\(number)",
            "item": ["id": itemID, "type": "commandExecution", "command": command,
                     "status": phase, "aggregatedOutput": output, "cwd": "/owned/workspace",
                     "durationMs": 120, "exitCode": failed ? 1 : 0],
        ]
        if number == 1 && ProcessInfo.processInfo.environment["MAICHAT_IM_FILE_CHANGE"] == "1" {
            value["toolType"] = "fileChange"
            value["output"] = ""
            value["item"] = ["id":itemID, "type":"fileChange", "status":"completed",
                "changes":[["path":"src/Owned.cpp","kind":["type":"update"],"diff":"@@ -1 +1 @@\n-old\n+new"],
                           ["path":"notes.txt","kind":["type":"add"],"diff":"owned"]]]
        }
        if number == 1 && ProcessInfo.processInfo.environment["MAICHAT_IM_TOOL_ARGUMENTS"] == "1" {
            value["toolType"] = "dynamicToolCall"
            value["item"] = ["id": itemID, "type": "dynamicToolCall", "tool": "file_read",
                "arguments": ["path": "/owned/input.txt", "offset": 0, "enabled": false,
                              "nested": ["values": ["owned-a", "owned-b"]]],
                "cwd": "/owned/workspace", "durationMs": 120, "exitCode": 0]
        }
        guard let data = try? JSONSerialization.data(withJSONObject: value, options: [.sortedKeys]),
              let json = String(data: data, encoding: .utf8),
              let toolCard = RemoteIMToolCard(canonicalJSON: json) else { return nil }
        return RemoteIMMessage(id: messageID(number), remoteID: "owned-tool-card-\(number)",
            fromUserID: peer, toUserID: owner, text: command, toolCard: toolCard,
            direction: .incoming, status: .received,
            createdAt: Date(timeIntervalSince1970: second))
    }
}

#if targetEnvironment(simulator)
// 只在自有UI夹具显式请求时用公开scene API切换方向；不依赖模拟器重力传感器。
struct OwnedSceneOrientationFixture: UIViewRepresentable {
    final class Marker: UIView {
        private var requested = false
        override func didMoveToWindow() {
            super.didMoveToWindow()
            guard !requested, let scene = window?.windowScene,
                  let target = ProcessInfo.processInfo.environment["MAICHAT_FIXTURE_ORIENTATION"] else { return }
            requested = true
            let mask: UIInterfaceOrientationMask = target == "left" ? .landscapeLeft : target == "right" ? .landscapeRight : .portrait
            DispatchQueue.main.async {
                self.window?.rootViewController?.setNeedsUpdateOfSupportedInterfaceOrientations()
                scene.requestGeometryUpdate(.iOS(interfaceOrientations: mask))
            }
        }
    }
    func makeUIView(context: Context) -> Marker { let view = Marker(); view.isUserInteractionEnabled = false; return view }
    func updateUIView(_ uiView: Marker, context: Context) {}
}
#endif

/// Exercise the production RootView and its real tab bar with content that
/// reaches both system edges, rather than a short list or a placeholder bar.
private struct AppBarsLayoutUITestRoot: View {
    @ObservedObject private var nativeAudio = ConversationVoicePlayback.shared
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @State private var prepared = false
    @State private var toolOrderStage = 0
    @State private var imToolHasFourth = false
    @State private var sessionTaskFixtureStatus = "正在准备任务样本"
    @State private var inspectedLink = "尚未打开链接"

    var body: some View {
        RootView()
            .environmentObject(appState)
            .environment(\.openURL, OpenURLAction { url in
                if ProcessInfo.processInfo.arguments.contains("--markdown-links-ui-test") {
                    inspectedLink = url.absoluteString
                    return .handled
                }
                return .systemAction
            })
            #if targetEnvironment(simulator)
            .background(OwnedSceneOrientationFixture())
            #endif
            .safeAreaInset(edge: .top, spacing: 0) {
                #if targetEnvironment(simulator)
                if ProcessInfo.processInfo.arguments.contains("--creator-pending-tab-test") {
                    Button("完成首屏加载") {
                        AIAssistantModel.shared.ready = true
                        AIAssistantModel.shared.historyLoaded = true
                    }.accessibilityIdentifier("creator-test-finish-load")
                }
                #endif
                if ProcessInfo.processInfo.arguments.contains("--common-message-audio-tabs-ui-test") {
                    Text("Native tab audio").font(.caption2).accessibilityIdentifier("owned-main-tab-audio-state")
                        .accessibilityValue("\(nativeAudio.isPlaying)|\(nativeAudio.position)|\(AIAssistantModel.shared.messagePresentationPageIsActive)")
                }
                if ProcessInfo.processInfo.arguments.contains("--markdown-links-ui-test") {
                    Text(inspectedLink).font(AppTypography.metadata)
                        .accessibilityIdentifier("markdown-link-open-result")
                }
                if ProcessInfo.processInfo.arguments.contains("--notification-dnd-contract-ui-test") {
                    RemoteIMDNDContractProbe()
                }
                if ProcessInfo.processInfo.arguments.contains("--im-group-navigation-ui-test") {
                    // 隔离群聊阅读/追加验收只更新内存样本，不发送消息或读取用户历史。
                    Button("追加群消息样本") {
                        appState.chatState.receiveGroupText("群追加消息样本", groupID: "font-group",
                            fromUserID: "bars-peer-34", now: Date(timeIntervalSince1970: 2000))
                    }
                    .accessibilityIdentifier("fixture-append-group-message")
                }
                if ProcessInfo.processInfo.arguments.contains("--tool-order-ui-test"),
                   ProcessInfo.processInfo.environment["MAICHAT_SESSION_TASK_UI_FIXTURE"] == "1" {
                    Text(sessionTaskFixtureStatus).font(AppTypography.metadata)
                        .accessibilityIdentifier("ai-session-tasks-fixture-status")
                }
                if ProcessInfo.processInfo.arguments.contains("--tool-order-ui-test") {
                    Button("追加下一段工具") {
                        toolOrderStage += 1
                        AIAssistantModel.shared.installToolOrderUITestFixture(stage: toolOrderStage)
                    }
                    .accessibilityIdentifier("tool-order-advance")
                    .disabled(toolOrderStage >= 2)
                }
                if IMToolTimelineUITestFixture.isEnabled, !IMToolTimelineUITestFixture.usesLargeRun {
                    Button("追加第四条工具") {
                        guard let message = IMToolTimelineUITestFixture.fourthMessage(
                            owner: appState.chatState.ownerUserID) else { return }
                        appState.chatState.mergeMessages([message])
                        imToolHasFourth = true
                    }
                    .frame(minHeight: 44)
                    .accessibilityIdentifier("fixture-im-tool-append")
                    .disabled(imToolHasFourth)
                }
            }
            .onAppear {
                guard !prepared else { return }
                prepared = true
                let owner = IMToolTimelineUITestFixture.isEnabled
                    ? "owned-im-tools-" + (ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"] ?? "")
                    : "app-bars-ui-test"
                var contacts = (0..<35).map { index in
                    RemoteIMContact(userID: "bars-peer-\(index)",
                                    displayName: "边缘测试联系人 \(index)")
                }
                if ProcessInfo.processInfo.arguments.contains("--contacts-profile-ui-test") {
                    contacts[1] = RemoteIMContact(userID: "bars-peer-1",
                        displayName: "测试-Nickname-中英混合的很长昵称-LongContactName-完整资料")
                }
                // 同文样本走真实 IM 列表，便于跨页面核对字体而不读取线上会话。
                if ProcessInfo.processInfo.arguments.contains("--im-list-font-ui-test") {
                    contacts = [RemoteIMContact(userID: "bars-peer-34", displayName: "偏好设置"),
                        RemoteIMContact(userID: "bars-peer-33",
                            displayName: "测试-Nickname-中英混合的很长昵称-LongContactName-完整资料")]
                }
                var messages = contacts.enumerated().map { index, contact in
                    RemoteIMMessage(fromUserID: contact.userID, toUserID: owner,
                        text: "列表滚动样本 \(index)", direction: .incoming, status: .sent,
                        createdAt: Date(timeIntervalSince1970: Double(index)))
                }
                messages += (0..<80).map { index in
                    RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                        text: "边缘聊天消息 \(index)\n第二行内容", direction: .incoming,
                        status: .sent, createdAt: Date(timeIntervalSince1970: Double(index + 100)))
                }
                // 同一条表格走正常 IM 与创作中心，避免只验孤立的文本控件。
                var markdown: String? = ProcessInfo.processInfo.arguments.contains("--markdown-breaks-ui-test")
                    ? "| Case | Result |\n| --- | --- |\n| **Expected**:<br>320x180<br><br>details | Actual:<br/>320x240<br />next<BR>last |\n\n`literal <br>`"
                    : nil
                if ProcessInfo.processInfo.arguments.contains("--typography-ui-test"), markdown != nil {
                    markdown! += "\n\n# 标题 Heading\n\n你好 Hello，正文与 **加粗 Bold**、*斜体 Italic*。\n\n- 列表正文 List body\n- 保留 `inline code`\n\n> [!NOTE]\n> 引用 Quote\n\n```swift\nlet greeting = \"Hello 你好\"\n```"
                }
                if ProcessInfo.processInfo.arguments.contains("--markdown-report-table-ui-test") {
                    messages.removeAll()
                    markdown = """
                    首帧统计
                    | 场景 | 结果 |
                    | --- | --- |
                    | MP4 | 140 ms |
                    | MSE | 130 ms |

                    格式：平台 | 版本 | 分类
                    1. Mac | 7.1 | 低
                    2. Win | 7.2 | 中
                    """
                }
                if ProcessInfo.processInfo.arguments.contains("--markdown-cjk-ui-test") {
                    messages.removeAll()
                    markdown = #"""
                    已合并，**明早只用这一个包**：

                    ```text
                    D:\Apollo\交付\明早NT与软解测试\06_软解关NV12_NT补RT.zip
                    ```

                    - **软解：**强制关闭 NV12 上传优化。
                    - **硬解 NT：**保留补 `RENDER_TARGET` 标志的候选改动。

                    同一视频分别测硬解、软解，记录各自是否花屏，再取回 `%TEMP%\apollo_nt_copy_diag_*.log`。

                    基线 `039eda1c`，编译、包校验及日志落盘检查通过，客户效果待实测。
                    """#
                }
                if ProcessInfo.processInfo.arguments.contains("--markdown-links-ui-test") {
                    messages.removeAll()
                    markdown = "查到 [Wine 公开实现](https://example.invalid/owned-link)，普通正文。\n\n**链接保留**，`code_literal` 与复制内容不变。"
                }
                if ProcessInfo.processInfo.arguments.contains("--markdown-code-width-ui-test"),
                   markdown != nil, ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"].flatMap(UUID.init(uuidString:)) != nil {
                    // A long, nine-line terminal code block with a date, as in a received IM.
                    messages.removeAll()
                    let rows = (1...9).map { "Line \($0)  long code block with a sample value and trailing content" }
                    markdown = "Layout sample\n\n```text\n" + rows.joined(separator: "\n") + "\n```"
                }
                let ownsCopyStatusFixture = ProcessInfo.processInfo.arguments.contains("--markdown-copy-status-ui-test")
                    && markdown != nil
                    && ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"].flatMap(UUID.init(uuidString:)) != nil
                if ownsCopyStatusFixture {
                    // 独立模拟器中的自有正文同时覆盖命名/无语言代码块、制表符、空行及尾换行。
                    messages.removeAll()
                    markdown = "```swift\nfunc greeting() {\n\tprint(\"Hello 你好\")\n\n    return\n}\n\n```\n\n```\n  second block only\n```"
                }
                if ProcessInfo.processInfo.arguments.contains("--menu-font-ui-test") ||
                   ProcessInfo.processInfo.arguments.contains("--im-list-font-ui-test") {
                    markdown = "偏好设置"
                }
                if let markdown {
                    messages.append(RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                        text: markdown, direction: .incoming, status: .sent,
                        createdAt: Date(timeIntervalSince1970: 1000)))
                }
                if ownsCopyStatusFixture {
                    // 只注入内存状态，不发送消息；仅失败显示异常图标，发送中/成功均不占位。
                    for (index, status) in [RemoteIMMessageStatus.pending, .failed, .sent, .received].enumerated() {
                        messages.append(RemoteIMMessage(fromUserID: owner, toUserID: "bars-peer-34",
                            text: "OWNED STATUS " + status.rawValue, direction: .outgoing, status: status,
                            createdAt: Date(timeIntervalSince1970: Double(1001 + index))))
                    }
                }
                if ProcessInfo.processInfo.arguments.contains("--im-media-alignment-ui-test"),
                   ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"].flatMap(UUID.init(uuidString:)) != nil {
                    let image = UIGraphicsImageRenderer(size: CGSize(width: 320, height: 160)).image { context in
                        UIColor.systemIndigo.setFill()
                        context.fill(CGRect(x: 0, y: 0, width: 320, height: 160))
                    }
                    let url = FileManager.default.temporaryDirectory.appendingPathComponent("owned-im-alignment.png")
                    if let bytes = image.pngData(), (try? bytes.write(to: url)) != nil {
                        contacts = [RemoteIMContact(userID: "bars-peer-34", displayName: "自有图片对齐会话")]
                        let attachment = RemoteIMImageAttachment(localFilePath: url.path, width: 320, height: 160)
                        messages = [
                            RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                                text: "图片对齐基准 MEDIA ALIGN BODY", direction: .incoming, status: .received,
                                createdAt: Date(timeIntervalSince1970: 1000)),
                            RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                                text: "自有图片说明", imageAttachment: attachment,
                                direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 1001)),
                            RemoteIMMessage(fromUserID: owner, toUserID: "bars-peer-34", text: "",
                                imageAttachment: attachment, direction: .outgoing, status: .sent,
                                createdAt: Date(timeIntervalSince1970: 1002)),
                        ]
                        markdown = nil
                    }
                }
                // Only this isolated Simulator scenario adds owned image/history
                // samples; production message loading and actions stay unchanged.
                if ProcessInfo.processInfo.arguments.contains("--im-message-menu-position-ui-test"),
                   ProcessInfo.processInfo.arguments.contains("--my-settings-ui-test"),
                   ProcessInfo.processInfo.arguments.contains("--app-bars-layout-ui-test"),
                   let testID = ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"],
                   UUID(uuidString: testID) != nil {
                    let image = UIGraphicsImageRenderer(size: CGSize(width: 240, height: 320)).image { context in
                        UIColor.systemBlue.setFill()
                        context.fill(CGRect(x: 0, y: 0, width: 240, height: 320))
                    }
                    let imageURL = FileManager.default.temporaryDirectory
                        .appendingPathComponent("owned-message-menu-\(testID).png")
                    if let bytes = image.pngData(), (try? bytes.write(to: imageURL)) != nil {
                        messages.append(RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                            text: Array(repeating: "Owned long message before the image.", count: 30).joined(separator: "\n"),
                            direction: .incoming, status: .sent,
                            createdAt: Date(timeIntervalSince1970: 1001)))
                        messages.append(RemoteIMMessage(fromUserID: owner, toUserID: "bars-peer-34",
                            text: "", imageAttachment: RemoteIMImageAttachment(localFilePath: imageURL.path,
                                width: 240, height: 320, sizeBytes: bytes.count),
                            direction: .outgoing, status: .sent,
                            createdAt: Date(timeIntervalSince1970: 1002)))
                        messages.append(RemoteIMMessage(fromUserID: "bars-peer-34", toUserID: owner,
                            text: "Owned message after the image.", direction: .incoming, status: .sent,
                            createdAt: Date(timeIntervalSince1970: 1003)))
                    }
                }
                if IMToolTimelineUITestFixture.isEnabled {
                    contacts = [
                        RemoteIMContact(userID: IMToolTimelineUITestFixture.peer, displayName: "自有工具会话"),
                        RemoteIMContact(userID: IMToolTimelineUITestFixture.secondPeer, displayName: "另一个自有工具会话"),
                    ]
                    messages = IMToolTimelineUITestFixture.messages(owner: owner)
                    markdown = nil
                }
                if ProcessInfo.processInfo.arguments.contains("--im-list-date-ui-test") {
                    let calendar = Calendar.current
                    let today = calendar.date(bySettingHour: 12, minute: 34, second: 56, of: Date())!
                    let dates = [today, calendar.date(byAdding: .day, value: -1, to: today)!,
                                 calendar.date(byAdding: .day, value: -3, to: today)!,
                                 calendar.date(byAdding: .year, value: -1, to: today)!]
                    contacts = dates.indices.map { RemoteIMContact(userID: "date-peer-\($0)", displayName: "日期样本 \($0)") }
                    messages = dates.enumerated().map { index, date in
                        RemoteIMMessage(fromUserID: contacts[index].userID, toUserID: owner,
                            text: "自有日期展示样本", direction: .incoming, status: .received, createdAt: date)
                    }
                    markdown = nil
                }
                appState.masterUserID = owner
                appState.chatState = MasterChatState(ownerUserID: owner,
                                                     contacts: contacts, messages: messages)
                appState.hasCompletedInitialLogin = true
                // Older installations can retain populated and empty contact groups.
                if ProcessInfo.processInfo.arguments.contains("--legacy-contact-groups-ui-test") {
                    _ = appState.chatState.createContactGroup(name: "历史分组")
                    _ = appState.chatState.createContactGroup(name: "空分组")
                    _ = appState.chatState.setContactGroup(userID: "bars-peer-1", groupName: "历史分组")
                }
                appState.configureTypographyUITestFriends()
                if ProcessInfo.processInfo.arguments.contains("--im-group-navigation-ui-test") {
                    for index in 0..<60 {
                        appState.chatState.receiveGroupText("群历史样本 \(index)", groupID: "font-group",
                            fromUserID: "bars-peer-34", now: Date(timeIntervalSince1970: Double(1000 + index)))
                    }
                }
                AIAssistantModel.shared.installHistoryUITestFixture(markdown: markdown)
                if ProcessInfo.processInfo.arguments.contains("--common-message-audio-tabs-ui-test") {
                    AIAssistantModel.shared.installMainTabAudioUITestFixture()
                }
                if ProcessInfo.processInfo.arguments.contains("--tool-order-ui-test") {
                    AIAssistantModel.shared.installToolOrderUITestFixture(stage: 0)
                    if ProcessInfo.processInfo.environment["MAICHAT_SESSION_TASK_UI_FIXTURE"] == "1",
                       let id = ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"],
                       UUID(uuidString: id) != nil {
                        Task { @MainActor in
                            sessionTaskFixtureStatus = await AIAssistantModel.shared.installOwnedSessionTaskFixture(testID: id)
                        }
                    }
                }
                if ProcessInfo.processInfo.arguments.contains("--drawer-font-ui-test") {
                    AIAssistantModel.shared.installDrawerFontUITestFixture()
                }
                AIAssistantModel.shared.historyLoaded = true
                #if targetEnvironment(simulator)
                if ProcessInfo.processInfo.arguments.contains("--creator-pending-tab-test") {
                    AIAssistantModel.shared.holdCreatorFirstPageForUITest()
                }
                #endif
            }
    }
}

private struct AIAssistantUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)

    var body: some View {
        AIAssistantView().environmentObject(appState)
            #if targetEnvironment(simulator)
            .onAppear {
                // The isolated root bypasses normal account bootstrap. Exercise a pending prefetch.
                if ProcessInfo.processInfo.arguments.contains("--hold-model-keys") {
                    _ = AICloudCredentialSync.accountModelKeysTask()
                }
            }
            #endif
    }
}

/// Local TLS integration route for the production iOS downloader and C bridge.
/// It is reachable only from a simulator launch carrying an explicit test flag.
private struct IMCurlDownloadUITestRoot: View {
    @State private var result = "running"

    var body: some View {
        Text(result)
            .accessibilityIdentifier(result == "passed" ? "im-media-all-ok" : "im-media-result")
            .task { await run() }
    }

    private func run() async {
        guard let encoded = ProcessInfo.processInfo.environment["MAICHAT_MEDIA_TEST_CA_BASE64"],
              let certificate = Data(base64Encoded: encoded) else {
            result = "missing-local-certificate"
            return
        }
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("im-media-\(UUID().uuidString)", isDirectory: true)
        do { try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true) }
        catch { result = "create-directory-failed"; return }
        defer { try? FileManager.default.removeItem(at: directory) }
        let downloader = MaiChatAttachmentDownloader()
        let image = directory.appendingPathComponent("image.png")
        let imageResult = await transfer(
            downloader, "https://127.0.0.1:18442/image", image, 1024 * 1024, certificate
        )
        guard imageResult.succeeded,
              let imageData = try? Data(contentsOf: image),
              imageData.starts(with: [137, 80, 78, 71]) else {
            result = "image-failed-\(imageResult.status)-\(imageResult.curlCode)"
            return
        }
        let file = directory.appendingPathComponent("file.bin")
        let fileResult = await transfer(
            downloader, "https://127.0.0.1:18442/file", file, 1024 * 1024, certificate
        )
        guard fileResult.succeeded,
              let fileData = try? Data(contentsOf: file),
              String(data: fileData, encoding: .utf8) == "MaiChat local TLS attachment fixture\n" else {
            result = "file-failed-\(fileResult.status)-\(fileResult.curlCode)"
            return
        }
        let held = directory.appendingPathComponent("held.bin")
        let oldAccountGeneration = downloader.generation
        let canceled = await withCheckedContinuation {
            (continuation: CheckedContinuation<MaiChatAttachmentDownloadResult, Never>) in
            downloader.download(
                signedURL: "https://127.0.0.1:18442/held", targetURL: held,
                maximumBytes: 1024 * 1024, certificatePEM: certificate
            ) { response in continuation.resume(returning: response) }
            Task {
                try? await Task.sleep(for: .milliseconds(200))
                downloader.cancelAll()
            }
        }
        guard canceled.status == Int32(MAI_DOWNLOAD_CANCELED.rawValue),
              !FileManager.default.fileExists(atPath: held.path) else {
            result = "cancel-failed-\(canceled.status)-\(canceled.curlCode)"
            return
        }
        let staleTarget = directory.appendingPathComponent("stale.bin")
        let staleResult = await withCheckedContinuation {
            (continuation: CheckedContinuation<MaiChatAttachmentDownloadResult, Never>) in
            downloader.download(
                signedURL: "https://127.0.0.1:18442/file", targetURL: staleTarget,
                maximumBytes: 1024 * 1024, generation: oldAccountGeneration,
                certificatePEM: certificate
            ) { response in continuation.resume(returning: response) }
        }
        guard staleResult.status == Int32(MAI_DOWNLOAD_CANCELED.rawValue),
              !FileManager.default.fileExists(atPath: staleTarget.path) else {
            result = "stale-account-failed-\(staleResult.status)"
            return
        }
        result = "passed"
    }

    private func transfer(
        _ downloader: MaiChatAttachmentDownloader,
        _ signedURL: String, _ target: URL, _ maximumBytes: UInt64, _ certificate: Data
    ) async -> MaiChatAttachmentDownloadResult {
        await withCheckedContinuation { continuation in
            downloader.download(
                signedURL: signedURL, targetURL: target,
                maximumBytes: maximumBytes, certificatePEM: certificate
            ) { response in continuation.resume(returning: response) }
        }
    }
}
#endif

#if DEBUG && targetEnvironment(simulator)
private struct AICalendarUITestRoot: View {
    @State private var result = "尚未创建日程"

    var body: some View {
        VStack(spacing: 20) {
            Button("创建系统日历测试事件") {
                Task {
                    let start = Int64(Date().timeIntervalSince1970 * 1_000) + 3_600_000
                    let response = await AIMobileHostToolProvider.shared.createCalendarEvent([
                        "title": "MaiChat 日历隔离测试",
                        "notes": "仅在隔离模拟器中创建",
                        "session_id": "ses_calendar_fixture",
                        "starts_at_utc_ms": start,
                        "ends_at_utc_ms": start + 1_800_000
                    ])
                    result = response.errorMessage ?? response.output ?? "日历没有返回结果"
                }
            }
            .accessibilityIdentifier("ai-calendar-create-sample")
            Text(result).accessibilityIdentifier("ai-calendar-result")
        }
    }
}
#endif

/// 仅 Debug 宿主识别测试旗标；Release Scene 始终进入普通 App。
@MainActor
enum MaiChatUITestSupport {
    static var bypassesBootstrap: Bool {
        #if targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--studio-loopback-ui-test") { return true }
        if ProcessInfo.processInfo.arguments.contains("--ai-ui-test") { return true }
        #endif
        return ProcessInfo.processInfo.arguments.contains("--ffplay-agent-dock-ui-test") ||
            ProcessInfo.processInfo.arguments.contains("--ffplay-agent-real-video-test")
    }

    static func entryView() -> AnyView? {
        #if targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--studio-loopback-ui-test") {
            return AnyView(StudioLoopbackScanner())
        }
        guard ProcessInfo.processInfo.arguments.contains("--ai-ui-test") else { return nil }
        return AnyView(MaiChatSimulatorUITestEntry())
        #else
        if bypassesBootstrap { return AnyView(MaiFfplayAgentDockUITestRoot()) }
        return nil
        #endif
    }

    #if targetEnvironment(simulator)
    static func configureAfterBootstrap(_ appState: RemoteIMAppState?) async {
        if ProcessInfo.processInfo.arguments.contains(
            "--cloud-drive-production-canary-normal"),
           let appState = appState {
            do {
                let account = try MaiCloudDriveProductionCanaryCredential.consume()
                try await appState.loginWithAccountPassword(
                    account: account.account,
                    password: account.password,
                    ageConfirmed: true)
            } catch {
                AppDiagnosticLog.shared.record(
                    level: .error, category: "cloud-drive-canary",
                    event: "account-login-failed")
            }
            return
        }
        // 仅本机正常 App 的交互验收使用；测试账号由本地模拟短信服务创建，
        // 不进入真机和发布包，也不触发任何付费模型请求。
        let environment = ProcessInfo.processInfo.environment
        if let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
           let password = environment["MAICHAT_LOCAL_UI_PASSWORD"],
           !password.isEmpty,
           let appState = appState {
            // Keep the pair test off public avatar storage. The list still
            // needs the real watch event to select either cached image.
            if phone == "sync-ui-test", environment["MAICHAT_TEST_CHAT_PAIR"] == "1" {
                let rect = CGRect(x: 0, y: 0, width: 48, height: 48)
                for (index, color) in [UIColor.red, UIColor.green].enumerated() {
                    let bytes = UIGraphicsImageRenderer(bounds: rect).pngData { canvas in
                        color.setFill()
                        canvas.fill(rect)
                    }
                    let url = "https://ichat.life/maichat/avatars/sync-ui-viewer/2026-12-28/505656aa-5c68-4c6c-9cf2-236cf3a0030\(index + 1).png"
                    RemoteIMAvatarImageStore.shared.store(bytes, for: url)
                }
            }
            do {
                try await appState.loginWithAccountPassword(
                    account: phone, password: password, ageConfirmed: true)
            } catch {
                AppDiagnosticLog.shared.record(
                    level: .error, category: "local-ui",
                    event: "local-account-login-failed",
                    fields: ["error": error.localizedDescription])
            }
        }
    }
    #endif

    @ViewBuilder static func overlayProbes(appState: RemoteIMAppState) -> some View {
        #if targetEnvironment(simulator)
        // 仅显式模拟器验收旗标添加控制探针；仍走普通 bootstrap、账号登录和真实 Root，
        // 不创建替代页面、不注入密码，也不进入真机或 Release 路径。
        if ProcessInfo.processInfo.arguments.contains("--password-tool-ui-test") {
            PasswordToolUITestProbe().environmentObject(appState)
        }
        if ProcessInfo.processInfo.arguments.contains("--pdf-security-ui-test") {
            PdfSecurityUITestProbe().environmentObject(appState)
        }
        #endif
    }
}

#if targetEnvironment(simulator)
private struct MaiChatSimulatorUITestEntry: View {
    var body: some View {
        if ProcessInfo.processInfo.arguments.contains("--ai-ui-test") {
            if ProcessInfo.processInfo.arguments.contains("--owned-group-cache-reentry-ui-test") {
                OwnedGroupCacheReentryUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--owned-prepend-gesture-ui-test") {
                OwnedHistoryPrependUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--owned-creator-retry-ui-test") ||
                ProcessInfo.processInfo.arguments.contains("--owned-creator-delivery-ui-test") {
                OwnedCreatorStatusUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--owned-local-history-navigation-ui-test") {
                OwnedLocalHistoryNavigationUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-approval-layout-ui-test") {
                ApprovalLayoutUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-voice-hold-ui-test") {
                VoiceHoldUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--common-message-audio-ui-test") {
                ConversationAudioUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-message-retry-ui-test") {
                IMMessageRetryUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--friend-refresh-ui-test") {
                FriendRefreshUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-file-artifact-ui-test") ||
                ProcessInfo.processInfo.arguments.contains("--im-document-cards-ui-test") {
                AgentFileArtifactUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-session-binding-host-ui-test") {
                IMSessionBindingUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-account-tools-ui-test") {
                AccountToolsUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-local-inference-ui-test") {
                AILocalInferenceUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--app-bars-layout-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--my-settings-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--markdown-breaks-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--im-tool-timeline-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--im-media-alignment-ui-test") {
                AppBarsLayoutUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-screen-frames-ui-test") {
                #if DEBUG
                AIScreenFramesUITestRoot()
                #else
                EmptyView()
                #endif
            } else if ProcessInfo.processInfo.arguments.contains("--current-app-screen-capture-test") {
                AICurrentAppScreenshotUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-curl-download-ui-test") {
                IMCurlDownloadUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-group-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains(
                            "--im-group-activation-fail-ui-test") {
                GroupChatUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--video-circle-ui-test") {
                AIVideoCircleUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--cloud-drive-mixed-media-test") {
                MaiCloudMixedMediaUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--cloud-drive-image-pager-test") {
                MaiCloudImagePagerUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--cloud-drive-ui-test") {
                MaiCloudDriveUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-calendar-ui-test") {
                AICalendarUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-add-friend-menu-ui-test") {
                ChatAddFriendMenuUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--permission-card-ui-test") {
                AIPermissionUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-image-fullscreen-ui-test") {
                AIImageFullscreenUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-image-mixed-ui-test") {
                AIImageMixedUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-image-fullscreen-ui-test") {
                RemoteIMImageFullscreenUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--text-media-ui-test") {
                AITextMediaUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--video-bubble-ui-test") {
                AIVideoBubbleUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--transcript-ui-test") {
                AITranscriptUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-history-ui-test") {
                AIHistoryUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-welcome-ui-test") {
                AIWelcomeUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") {
                #if targetEnvironment(simulator)
                AIRemoteToolDetailsUITestRoot()
                #else
                AIAssistantView()
                #endif
            } else if ProcessInfo.processInfo.arguments.contains("--ai-steering-ui-test") {
                AISteeringUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-session-switch-ui-test") {
                AISessionSwitchUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-session-reveal-ui-test") {
                AISessionRevealUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-portrait-ui-test") {
                AIPortraitUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-browser-ui-test") {
                #if DEBUG
                AIBrowserUITestRoot()
                #else
                AIAssistantView()
                #endif
            } else if ProcessInfo.processInfo.arguments.contains("--ai-media-draft-ui-test") {
                AIMediaDraftUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-local-music-ui-test") {
                AILocalMusicUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ai-stream-typing-ui-test") {
                AIStreamTypingUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--voice-conversation-preview") {
                VoiceTranscriptionConversationPreviewRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ffplay-ui-test") {
                MaiFfplayUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ffplay-swipe-ui-test") {
                MaiFfplaySwipeUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--mixed-gallery-ui-test") {
                MaiMixedGalleryUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--ffplay-seek-ui-test") {
                MaiFfplaySeekUITestRoot(startSeconds: 0)
            } else if ProcessInfo.processInfo.arguments.contains("--ffplay-start-ui-test") {
                MaiFfplaySeekUITestRoot(startSeconds: 6)
            } else if ProcessInfo.processInfo.arguments.contains("--ffplay-agent-dock-ui-test") {
                #if DEBUG
                MaiFfplayAgentDockUITestRoot()
                #else
                AIAssistantView()
                #endif
            } else if ProcessInfo.processInfo.arguments.contains("--voice-docked-ui-test") {
                VoiceTranscriptionDockUITestRoot()
            } else if ProcessInfo.processInfo.arguments.contains("--im-landscape-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--im-large-history-ui-test") ||
                        ProcessInfo.processInfo.arguments.contains("--im-search-focus-ui-test") {
                ChatLandscapeUITestRoot()
#if targetEnvironment(simulator)
                    // Use the same scene request as the header tests. Simulated gravity alone
                    // does not reliably rotate an already running iOS 26 scene.
                    .background(OwnedSceneOrientationFixture())
#endif
            } else {
                AIAssistantUITestRoot()
            }
        } else {
            EmptyView()
        }

    }
}
#endif
#endif
