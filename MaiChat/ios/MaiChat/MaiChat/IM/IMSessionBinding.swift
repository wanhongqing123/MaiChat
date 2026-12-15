// Retain the legacy wire decoding fixtures only in simulator tests.
// Ordinary IM and Session Sync do not restore friend bindings.
#if DEBUG && targetEnvironment(simulator)
// 文件作用：为共享 Session/IM 路由适配 iOS UI、原 SDK 边界和附件导入。
// 队列、因果归属、去重与交付授权只由 Native kernel 实现；本文件不另建 Agent 执行器。
import Foundation
import SwiftUI
import MaiChatCore

indirect enum IMSessionJSON: Codable, Equatable, Sendable {
    case object([String: IMSessionJSON]), array([IMSessionJSON]), string(String)
    case integer(Int64), decimal(Double), bool(Bool), null
    init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if c.decodeNil() { self = .null }
        else if let v = try? c.decode(Bool.self) { self = .bool(v) }
        else if let v = try? c.decode(String.self) { self = .string(v) }
        else if let v = try? c.decode(Int64.self) { self = .integer(v) }
        else if let v = try? c.decode(Double.self) { self = .decimal(v) }
        else if let v = try? c.decode([String: IMSessionJSON].self) { self = .object(v) }
        else { self = .array(try c.decode([IMSessionJSON].self)) }
    }
    func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        switch self {
        case .object(let v): try c.encode(v)
        case .array(let v): try c.encode(v)
        case .string(let v): try c.encode(v)
        case .integer(let v): try c.encode(v)
        case .decimal(let v): try c.encode(v)
        case .bool(let v): try c.encode(v)
        case .null: try c.encodeNil()
        }
    }
    var string: String? { if case .string(let v) = self { return v }; return nil }
    static func value<T: Encodable>(_ value: T) throws -> Self {
        try JSONDecoder().decode(Self.self, from: JSONEncoder().encode(value))
    }
}

struct IMSessionBindingScope: Codable, Equatable, Sendable {
    let sdkAppID: String
    let ownerID: String
    let authGeneration: String
    let controllerGeneration: String
    enum CodingKeys: String, CodingKey {
        case sdkAppID = "sdk_app_id", ownerID = "owner_id"
        case authGeneration = "auth_generation", controllerGeneration = "controller_generation"
    }
}
struct IMSessionBindingSession: Decodable, Identifiable, Equatable, Sendable {
    let id: String
    let title: String
    let busy: Bool
    let workspaceKey: String
    enum CodingKeys: String, CodingKey { case id, title, busy; case workspaceKey = "workspace_key" }
    var displayTitle: String { title.isEmpty || title == "New session" ? "新对话" : title }
}
struct IMSessionBindingItem: Codable, Equatable, Sendable {
    let peerID: String
    let sessionID: String
    let sessionTitle: String
    var displayTitle: String { sessionTitle.isEmpty || sessionTitle == "New session" ? "新对话" : sessionTitle }
    let epoch: String
    var historyState: String? = nil
    var importedCount: IMSessionJSON? = nil
    var isHistoryReady: Bool { historyState == "ready" }
    enum CodingKeys: String, CodingKey {
        case peerID = "peer_id", sessionID = "session_id", sessionTitle = "session_title", epoch
        case historyState = "history_state", importedCount = "imported_count"
    }
}

/// 整份 owned delivery 保持未知扩展字段，不从显示窗口/最后消息猜测回复归属。
struct IMSessionDelivery: Codable, Equatable, Sendable {
    let fields: [String: IMSessionJSON]
    init(from decoder: Decoder) throws { fields = try decoder.singleValueContainer().decode([String: IMSessionJSON].self) }
    func encode(to encoder: Encoder) throws { var c = encoder.singleValueContainer(); try c.encode(fields) }
    func string(_ key: String) -> String { fields[key]?.string ?? "" }
    var bridgeID: String { string("bridge_id") }
    var peerID: String { string("peer_id") }
    var sessionID: String { string("session_id") }
    var identity: String { bridgeID + ":" + string("token") + ":" + string("dispatch_index") }
    var scope: IMSessionBindingScope? {
        guard let value = fields["scope"], let data = try? JSONEncoder().encode(value) else { return nil }
        return try? JSONDecoder().decode(IMSessionBindingScope.self, from: data)
    }
    var interaction: RemoteIMTextInteraction? {
        guard let raw = fields["interaction"], string("kind") == "text" else { return nil }
        let metadata: IMSessionJSON = .object([
            "namespace": .string(RemoteIMCloudMetadataCodec.namespace),
            "version": .integer(Int64(RemoteIMCloudMetadataCodec.version)),
            "origin": .string("machine"), "interaction": raw,
        ])
        return RemoteIMCloudMetadataCodec.decode(try? JSONEncoder().encode(metadata))?.interaction
    }
    var isApprovalResolution: Bool {
        guard case .approvalDecision(_, let action) = interaction else { return false }
        return action == .resolved || action == .autoDeclined
    }
}

/// Activity 走独立 claim/ack，不占用普通 delivery FIFO；原始 ownership 字段完整往返。
struct IMSessionActivity: Codable, Sendable {
    let fields: [String: IMSessionJSON]
    init(from decoder: Decoder) throws { fields = try decoder.singleValueContainer().decode([String: IMSessionJSON].self) }
    func encode(to encoder: Encoder) throws { var c = encoder.singleValueContainer(); try c.encode(fields) }
    var peerID: String { fields["peer_id"]?.string ?? "" }
    var scope: IMSessionBindingScope? {
        guard let value = fields["scope"], let data = try? JSONEncoder().encode(value) else { return nil }
        return try? JSONDecoder().decode(IMSessionBindingScope.self, from: data)
    }
    var signal: RemoteIMActivitySignal? {
        guard let value = fields["signal"], let data = try? JSONEncoder().encode(value),
              let signal = RemoteIMActivityCodec.decode(data), signal.kind != .humanTyping else { return nil }
        return signal
    }
    var identity: String {
        (fields["bridge_id"]?.string ?? "") + ":" + (fields["token"]?.string ?? "") + ":" +
            (signal.map { $0.activityID + ":" + String($0.sequence) } ?? "invalid")
    }
}

/// Native 单次发出的原始 task 全程不改写，import_id 的新值只来自 progress。
struct IMSessionHistoryTask: Codable, Sendable {
    let fields: [String: IMSessionJSON]
    init(from decoder: Decoder) throws { fields = try decoder.singleValueContainer().decode([String: IMSessionJSON].self) }
    func encode(to encoder: Encoder) throws { var c = encoder.singleValueContainer(); try c.encode(fields) }
    func string(_ key: String) -> String { fields[key]?.string ?? "" }
    var identity: String { string("bridge_id") + ":" + string("task_id") }
    var scope: IMSessionBindingScope? {
        guard let value = fields["scope"], let data = try? JSONEncoder().encode(value) else { return nil }
        return try? JSONDecoder().decode(IMSessionBindingScope.self, from: data)
    }
}
struct IMSessionBindingLease: Equatable, Sendable {
    let bridgeID: String
    let scope: IMSessionBindingScope
}

enum IMSessionHistoryIO {
    static func request(_ fields: [String: IMSessionJSON]) async throws -> [String: IMSessionJSON] {
        let data = try JSONEncoder().encode(fields)
        let text = String(decoding: data, as: UTF8.self)
        // Caller 取消不能吞掉 open 刚分配的 snapshot_id。I/O 仍由原 prep worker 执行，
        // 先交付 owned 结果给 finally，再由 Native scope 取消/显式 close 释放读连接。
        return try await Task.detached(priority: .userInitiated) {
            try await RemoteIMBackgroundWork.metadata {
                guard let pointer = text.withCString({ maiMobileIMHistorySnapshot($0) }) else { throw LocalChatMessageQueryError.unavailable }
                defer { maiMobileAgentFree(pointer) }
                let result = try JSONDecoder().decode([String: IMSessionJSON].self, from: Data(String(cString: pointer).utf8))
                guard result["ok"] == .bool(true) else {
                    throw AIBackendError(message: result["error"]?.string ?? "读取本地聊天历史失败",
                                         code: result["errorCode"]?.string)
                }
                return result
            }
        }.value
    }
}

struct IMSessionBindingProjection: Decodable, Sendable {
    let ok: Bool
    let bridgeID: String?
    let scope: IMSessionBindingScope?
    let sessions: [IMSessionBindingSession]
    let bindings: [IMSessionBindingItem]
    let hasBindings: Bool
    let historyCleanupPending: Bool
    let pendingCount: Int
    let deliveries: [IMSessionDelivery]
    let activities: [IMSessionActivity]
    let error: String?
    let errorCode: String?
    let warnings: [[String: IMSessionJSON]]
    let accepted: Bool?
    let historyTasks: [IMSessionHistoryTask]
    let historyProgress: IMSessionJSON?
    let pageAccepted: Bool?
    let reason: String?
    // 仅 Swift worker→Main 的本地发布序号，不增加 Native JSON 字段。
    var hostPublication: UInt64 = 0
    enum CodingKeys: String, CodingKey {
        case ok, scope, sessions, bindings, deliveries, activities, error, errorCode, warnings, accepted, reason
        case historyTasks = "history_tasks", historyProgress = "history_progress", pageAccepted = "page_accepted"
        case bridgeID = "bridge_id", hasBindings = "has_bindings", pendingCount = "pending_count"
        case historyCleanupPending = "history_cleanup_pending"
    }
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        ok = try c.decode(Bool.self, forKey: .ok)
        bridgeID = try c.decodeIfPresent(String.self, forKey: .bridgeID)
        scope = try c.decodeIfPresent(IMSessionBindingScope.self, forKey: .scope)
        sessions = try c.decodeIfPresent([IMSessionBindingSession].self, forKey: .sessions) ?? []
        bindings = try c.decodeIfPresent([IMSessionBindingItem].self, forKey: .bindings) ?? []
        hasBindings = try c.decodeIfPresent(Bool.self, forKey: .hasBindings) ?? false
        historyCleanupPending = try c.decodeIfPresent(Bool.self, forKey: .historyCleanupPending) ?? false
        pendingCount = try c.decodeIfPresent(Int.self, forKey: .pendingCount) ?? 0
        deliveries = try c.decodeIfPresent([IMSessionDelivery].self, forKey: .deliveries) ?? []
        activities = try c.decodeIfPresent([IMSessionActivity].self, forKey: .activities) ?? []
        error = try c.decodeIfPresent(String.self, forKey: .error)
        errorCode = try c.decodeIfPresent(String.self, forKey: .errorCode)
        warnings = try c.decodeIfPresent([[String: IMSessionJSON]].self, forKey: .warnings) ?? []
        accepted = try c.decodeIfPresent(Bool.self, forKey: .accepted)
        historyTasks = try c.decodeIfPresent([IMSessionHistoryTask].self, forKey: .historyTasks) ?? []
        historyProgress = try c.decodeIfPresent(IMSessionJSON.self, forKey: .historyProgress)
        pageAccepted = try c.decodeIfPresent(Bool.self, forKey: .pageAccepted)
        reason = try c.decodeIfPresent(String.self, forKey: .reason)
    }
}
struct IMSessionBindingRequest: Sendable {
    var fields: [String: IMSessionJSON]
    init(_ action: String, bridgeID: String? = nil, scope: IMSessionBindingScope? = nil) {
        fields = ["action": .string(action)]
        if let bridgeID { fields["bridge_id"] = .string(bridgeID) }
        if let scope { fields["scope"] = try? IMSessionJSON.value(scope) }
    }
    mutating func set(_ key: String, _ value: String) { fields[key] = .string(value) }
    mutating func set(_ key: String, _ value: Bool) { fields[key] = .bool(value) }
    mutating func setStrings(_ key: String, _ values: [String]) { fields[key] = .array(values.map(IMSessionJSON.string)) }
}

struct IMSessionBindingHostIdentity: Equatable, Sendable {
    let sdkAppID: String
    let ownerID: String
    let generation: String
    let epoch: UInt64
}
struct IMSessionIngressCapture: Sendable {
    let bridgeID: String
    let scope: IMSessionBindingScope
    let peerID: String
    let messageID: String
    let expectedSessionID: String
    let expectedBindingEpoch: String
}
struct IMSessionIngressTicket: Equatable, Sendable {
    let bridgeID: String
    let scope: IMSessionBindingScope
    let peerID: String
    let messageID: String
    let expectedSessionID: String
    let expectedBindingEpoch: String
    let inputID: String
}

/// Main 发布只读 projection，SDK 原 live 回调在排队、下载之前同步捕获。
/// 捕获缺失不补发；旧 ticket 即使在重绑后完成导入，也只能由 Native 拒绝，不能改投新会话。
final class IMSessionBindingCaptureRegistry: @unchecked Sendable {
    static let shared = IMSessionBindingCaptureRegistry()
    private let lock = NSLock()
    private var host: IMSessionBindingHostIdentity?
    private var controllerHighWater: UInt64 = 0
    private var publication: UInt64 = 0
    private var restoredScope: IMSessionBindingScope?
    private var bridgeID: String?
    private var scope: IMSessionBindingScope?
    private var bindings: [String: IMSessionBindingItem] = [:]
    private var authoritativeBindings: [String: IMSessionBindingItem] = [:]
    private var acceptedFriends = Set<String>()
    private var suppressedPeers = Set<String>()
    func authorizeHost(_ identity: IMSessionBindingHostIdentity?) {
        lock.lock(); let changed = host != identity; lock.unlock()
        if changed { revoke("logout") }
        lock.lock(); host = identity
        if changed { suppressedPeers = []; acceptedFriends = [] }
        lock.unlock()
    }
    func isHostCurrent(_ identity: IMSessionBindingHostIdentity) -> Bool {
        lock.lock(); defer { lock.unlock() }; return host == identity
    }
    @discardableResult
    func publish(bridgeID: String, scope: IMSessionBindingScope, bindings: [IMSessionBindingItem],
                 hostIdentity: IMSessionBindingHostIdentity) -> UInt64? {
        lock.lock()
        guard let host, host == hostIdentity, host.sdkAppID == scope.sdkAppID, host.ownerID == scope.ownerID,
              host.generation == scope.authGeneration,
              let generation = UInt64(scope.controllerGeneration), generation > 0,
              generation >= controllerHighWater,
              generation != controllerHighWater || self.bridgeID == nil || self.bridgeID == bridgeID
        else { lock.unlock(); return nil }
        controllerHighWater = generation
        if self.scope != scope || self.bridgeID != bridgeID { restoredScope = nil }
        self.bridgeID = bridgeID; self.scope = scope
        self.authoritativeBindings = Dictionary(bindings.map { ($0.peerID, $0) }, uniquingKeysWith: { _, last in last })
        self.bindings = Dictionary(bindings.filter {
            acceptedFriends.contains($0.peerID) && !suppressedPeers.contains($0.peerID)
        }.map { ($0.peerID, $0) }, uniquingKeysWith: { _, last in last })
        publication &+= 1
        let revision = publication
        lock.unlock()
        return revision
    }
    func markRestored(scope: IMSessionBindingScope, hostIdentity: IMSessionBindingHostIdentity) {
        lock.lock(); defer { lock.unlock() }
        if host == hostIdentity && self.scope == scope { restoredScope = scope }
    }
    func canPersist(_ value: IMSessionBindingProjection, hostIdentity: IMSessionBindingHostIdentity) -> Bool {
        lock.lock(); defer { lock.unlock() }
        return host == hostIdentity && restoredScope == value.scope && publication == value.hostPublication &&
            self.bridgeID == value.bridgeID && value.hostPublication > 0
    }
    func isPublished(_ revision: UInt64, bridgeID: String) -> Bool {
        lock.lock(); defer { lock.unlock() }
        return revision > 0 && publication == revision && self.bridgeID == bridgeID
    }
    func clear(bridgeID: String, scope: IMSessionBindingScope) {
        lock.lock()
        if self.bridgeID == bridgeID && self.scope == scope {
            self.bridgeID = nil; self.scope = nil; bindings = [:]; authoritativeBindings = [:]
        }
        lock.unlock()
        IMSessionApprovalRequests.shared.clear(scope: scope)
        // 清理的是所属旧 bridge，不能顺便清掉新 configure 发布的 authority。
        IMSessionBindingControl.revoke("logout", bridgeID: bridgeID, scope: scope)
    }
    func captureIngress(accountTag: String?, peerID: String, messageID: String, recipientID: String) -> IMSessionIngressCapture? {
        lock.lock(); defer { lock.unlock() }
        guard let bridgeID, let scope, let sdk = Int(scope.sdkAppID),
              accountTag == RemoteDiagnosticsProtocol.accountTag(sdkAppID: sdk, ownerUserID: scope.ownerID),
              recipientID == scope.ownerID, !messageID.isEmpty, let item = bindings[peerID], !item.epoch.isEmpty else { return nil }
        return IMSessionIngressCapture(bridgeID: bridgeID, scope: scope, peerID: peerID,
            messageID: messageID, expectedSessionID: item.sessionID, expectedBindingEpoch: item.epoch)
    }
    func admit(_ captured: IMSessionIngressCapture?, origin: RemoteIMMessageOrigin?, group: Bool,
               controlFrame: Bool, hasContent: Bool) -> IMSessionIngressTicket? {
        guard let captured else { return nil }
        var fields = IMSessionBindingRequest("admit", bridgeID: captured.bridgeID, scope: captured.scope).fields
        fields["peer_id"] = .string(captured.peerID); fields["message_id"] = .string(captured.messageID)
        fields["sender_id"] = .string(captured.peerID); fields["recipient_id"] = .string(captured.scope.ownerID)
        fields["origin"] = .string(origin?.rawValue ?? "unknown")
        fields["live"] = .bool(true); fields["group"] = .bool(group)
        fields["control_frame"] = .bool(controlFrame); fields["has_content"] = .bool(hasContent)
        fields["expected_binding_epoch"] = .string(captured.expectedBindingEpoch)
        fields["expected_session_id"] = .string(captured.expectedSessionID)
        guard let result = IMSessionBindingControl.response(fields), result["ok"] == .bool(true),
              result["accepted"] == .bool(true), let input = result["input_id"]?.string, !input.isEmpty else { return nil }
        return IMSessionIngressTicket(bridgeID: captured.bridgeID, scope: captured.scope, peerID: captured.peerID,
            messageID: captured.messageID, expectedSessionID: captured.expectedSessionID,
            expectedBindingEpoch: captured.expectedBindingEpoch, inputID: input)
    }
    func admit(accountTag: String?, peerID: String, messageID: String, origin: RemoteIMMessageOrigin?,
               recipientID: String, group: Bool, controlFrame: Bool, hasContent: Bool) -> IMSessionIngressTicket? {
        admit(captureIngress(accountTag: accountTag, peerID: peerID, messageID: messageID, recipientID: recipientID),
              origin: origin, group: group, controlFrame: controlFrame, hasContent: hasContent)
    }
    func isCurrent(_ task: IMSessionHistoryTask) -> Bool {
        lock.lock(); defer { lock.unlock() }
        guard bridgeID == task.string("bridge_id"), scope == task.scope,
              let binding = bindings[task.string("peer_id")] else { return false }
        return binding.sessionID == task.string("session_id") && binding.epoch == task.string("binding_epoch")
    }
    func isCurrent(_ ticket: IMSessionIngressTicket) -> Bool {
        lock.lock(); defer { lock.unlock() }
        return bridgeID == ticket.bridgeID && scope == ticket.scope &&
            bindings[ticket.peerID]?.sessionID == ticket.expectedSessionID &&
            bindings[ticket.peerID]?.epoch == ticket.expectedBindingEpoch
    }
    func revoke(_ action: String, sessionID: String? = nil) {
        lock.lock()
        let currentBridge = bridgeID, currentScope = scope
        if action == "logout" { bridgeID = nil; scope = nil; bindings = [:]; authoritativeBindings = [:] }
        lock.unlock()
        if let currentBridge, let currentScope {
            IMSessionBindingControl.revoke(action, bridgeID: currentBridge, scope: currentScope, sessionID: sessionID)
        }
    }
    func setAcceptedFriends(_ friends: Set<String>) {
        lock.lock(); acceptedFriends = friends
        let removed = bindings.values.filter { !friends.contains($0.peerID) }
        lock.unlock()
        for binding in removed { withdraw(peerID: binding.peerID) }
    }
    func allowPeer(_ peer: String) {
        lock.lock(); suppressedPeers.remove(peer)
        if acceptedFriends.contains(peer) { bindings[peer] = authoritativeBindings[peer] }
        lock.unlock()
    }
    func withdraw(peerID: String) {
        lock.lock()
        let item = bindings.removeValue(forKey: peerID), bridge = bridgeID, currentScope = scope
        suppressedPeers.insert(peerID)
        lock.unlock()
        if let item, let bridge, let currentScope {
            IMSessionBindingControl.revoke("takeover", bridgeID: bridge, scope: currentScope, sessionID: item.sessionID)
        }
    }
    func allows(_ delivery: IMSessionDelivery) -> Bool {
        lock.lock(); defer { lock.unlock() }
        guard let scope, self.bridgeID == delivery.bridgeID, scope == delivery.scope else { return false }
        // 解绑后只允许同账号好友的旧审批终态进入 Native 精确 claim；不会恢复普通交付权。
        if delivery.isApprovalResolution { return acceptedFriends.contains(delivery.peerID) }
        guard let binding = bindings[delivery.peerID] else { return false }
        return binding.sessionID == delivery.sessionID
    }
}

enum IMSessionBindingControl {
    /// 无 raw handle/worker 递归；仅在 SDK 派发边界和本地接管入口操作共享权威。
    static func response(_ request: [String: IMSessionJSON]) -> [String: IMSessionJSON]? {
        guard let data = try? JSONEncoder().encode(request), let text = String(data: data, encoding: .utf8),
              let response = text.withCString({ maiMobileSessionIMControl($0) }) else { return nil }
        defer { maiMobileAgentFree(response) }
        return try? JSONDecoder().decode([String: IMSessionJSON].self,
            from: Data(String(cString: response).utf8))
    }
    static func accepts(action: String?, response: [String: IMSessionJSON]) -> Bool {
        guard response["ok"] == .bool(true) else { return false }
        switch action {
        case "claim", "claim_activity": return response["allowed"] == .bool(true)
        case "ack", "ack_activity": return response["acknowledged"] == .bool(true)
        case "approval_decision": return response["accepted"] == .bool(true)
        default: return true
        }
    }
    static func call(_ request: [String: IMSessionJSON]) -> Bool {
        guard let value = response(request) else { return false }
        return accepts(action: request["action"]?.string, response: value)
    }
    static func persistedInput(_ ticket: IMSessionIngressTicket, receipt: RemoteIMMetadataReceipt, remoteID: String?) -> Bool {
        var request = IMSessionBindingRequest("persisted_input", bridgeID: ticket.bridgeID, scope: ticket.scope)
        request.set("input_id", ticket.inputID); request.set("inserted", receipt.wasInserted)
        request.set("source_row_id", receipt.localID.uuidString)
        if let remoteID, !remoteID.isEmpty { request.set("remote_id", remoteID) }
        return call(request.fields)
    }
    static func abandon(_ ticket: IMSessionIngressTicket?, reason: String = "canceled") {
        guard let ticket else { return }
        var request = IMSessionBindingRequest("abandon_input", bridgeID: ticket.bridgeID, scope: ticket.scope)
        request.set("input_id", ticket.inputID)
        request.set("reason", reason)
        _ = call(request.fields)
    }
    static func delivery(_ action: String, _ delivery: IMSessionDelivery) -> Bool {
        call(["action": .string(action), "delivery": .object(delivery.fields)])
    }
    static func activity(_ action: String, _ activity: IMSessionActivity) -> Bool {
        call(["action": .string(action), "activity": .object(activity.fields)])
    }
    static func revoke(_ action: String, bridgeID: String, scope: IMSessionBindingScope, sessionID: String? = nil) {
        var value: [String: IMSessionJSON] = ["action": .string(action), "bridge_id": .string(bridgeID)]
        value["scope"] = try? IMSessionJSON.value(scope)
        if let sessionID { value["session_id"] = .string(sessionID) }
        _ = call(value)
    }
}

final class IMSessionDispatchPermit: @unchecked Sendable {
    let delivery: IMSessionDelivery
    private let lock = NSLock()
    private var acknowledged = false
    init(delivery: IMSessionDelivery) { self.delivery = delivery }
    func claim(accountTag: String?) -> Bool {
        guard let scope = delivery.scope, let sdk = Int(scope.sdkAppID),
              accountTag == RemoteDiagnosticsProtocol.accountTag(sdkAppID: sdk, ownerUserID: scope.ownerID),
              IMSessionBindingCaptureRegistry.shared.allows(delivery) else { return false }
        guard IMSessionBindingControl.delivery("claim", delivery) else { return false }
        IMSessionApprovalRequests.shared.recordClaimed(delivery)
        return true
    }
    /// ack 仅确认 SDK 调用已发起或已放弃，不代表网络送达。多层清理仍只确认一次。
    func acknowledge() {
        lock.lock()
        guard !acknowledged else { lock.unlock(); return }
        acknowledged = true; lock.unlock()
        _ = IMSessionBindingControl.delivery("ack", delivery)
    }
}

final class IMSessionActivityPermit: @unchecked Sendable {
    let activity: IMSessionActivity
    private let lock = NSLock()
    private var acknowledged = false
    init(activity: IMSessionActivity) { self.activity = activity }
    func claim(accountTag: String?) -> Bool {
        guard let scope = activity.scope, let sdk = Int(scope.sdkAppID),
              accountTag == RemoteDiagnosticsProtocol.accountTag(sdkAppID: sdk, ownerUserID: scope.ownerID)
        else { return false }
        // Native 同时核对 active authority，或仅允许旧 random ID 的终态清理。
        return IMSessionBindingControl.activity("claim_activity", activity)
    }
    func acknowledge() {
        lock.lock()
        guard !acknowledged else { lock.unlock(); return }
        acknowledged = true; lock.unlock()
        _ = IMSessionBindingControl.activity("ack_activity", activity)
    }
}

/// 只缓存已在 SDK 边界成功 claim 的原审批请求；公开 token 不代替 Native 私有权限。
final class IMSessionApprovalRequests: @unchecked Sendable {
    static let shared = IMSessionApprovalRequests()
    private let lock = NSLock()
    private var requests: [String: IMSessionDelivery] = [:]
    func clear(scope: IMSessionBindingScope) {
        lock.lock(); defer { lock.unlock() }
        requests = requests.filter { $0.value.scope != scope }
    }
    func recordClaimed(_ delivery: IMSessionDelivery) {
        lock.lock(); defer { lock.unlock() }
        switch delivery.interaction {
        case .approvalRequest(let request): requests[request.token] = delivery
        case .approvalDecision(let token, _): requests.removeValue(forKey: token)
        case nil: break
        }
    }
    @discardableResult
    func receive(_ decision: RemoteIMApprovalDecision, accountTag: String?, peerID: String,
                 messageID: String, recipientID: String, origin: RemoteIMMessageOrigin?, group: Bool) -> Bool {
        guard origin == .human, !group, !messageID.isEmpty,
              [.approveOnce, .approvePrefix, .reject].contains(decision.action) else { return false }
        lock.lock(); let original = requests[decision.token]; lock.unlock()
        guard let original, original.peerID == peerID, let scope = original.scope,
              scope.ownerID == recipientID, let sdk = Int(scope.sdkAppID),
              accountTag == RemoteDiagnosticsProtocol.accountTag(sdkAppID: sdk, ownerUserID: scope.ownerID)
        else { return false }
        return IMSessionBindingControl.call([
            "action": .string("approval_decision"), "approval": .object(original.fields),
            "decision": .string(decision.action.rawValue), "message_id": .string(messageID),
            "peer_id": .string(peerID), "sender_id": .string(peerID), "recipient_id": .string(recipientID),
            "origin": .string("human"), "live": .bool(true), "group": .bool(false),
        ])
    }
}

/// 仅搬运原 SDK owned payload；此处没有重排、重试或历史补发队列。
#endif
