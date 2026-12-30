// 文件作用：连接 SwiftUI 创作中心与共享 C++ MaiAgent，维护会话、消息、任务及工作区状态。
// 会话切换先读取目标最近一页，成功后一次性替换可见状态；失败时保留原会话和消息。
// 轮询只合并已持久化的新消息，旧页按需从数据库取回，避免刷新时清空当前画面。
// 云端密钥仅驻留内存；消息持久化和工具调用由 MaiMobileAgent 适配器及核心库完成。
import Foundation
import Darwin
import CoreImage
import CryptoKit
import SQLite3
import ImageIO
import MaiChatCore
import Photos
import SwiftUI
import UIKit
import UniformTypeIdentifiers
import Vision

func logAIHistoryEvent(_ message: @autoclosure () -> String) {
    #if DEBUG
    NSLog("[AIHistory] %@", message())
    #endif
}

private func aiMobileAgentSessionChanged(_ sessionID: UnsafePointer<CChar>?) {
    guard let sessionID else { return }
    let id = String(cString: sessionID)
    Task { @MainActor in AIAssistantModel.shared.localSessionChanged(id) }
}

@MainActor private func aiSyncDeviceDisplayName() -> String {
    var system = utsname()
    _ = uname(&system)
    let identifier = withUnsafeBytes(of: &system.machine) { bytes in
        String(decoding: bytes.prefix { $0 != 0 }, as: UTF8.self)
    }
    let model: String
    switch identifier {
    case "iPhone15,2": model = "iPhone 14 Pro"
    case "iPhone15,3": model = "iPhone 14 Pro Max"
    default:
        model = identifier.hasPrefix("iPhone") || identifier.hasPrefix("iPad") ?
            "\(UIDevice.current.model)（\(identifier)）" : UIDevice.current.model
    }
    let name = UIDevice.current.name.trimmingCharacters(in: .whitespacesAndNewlines)
    if name.isEmpty || name == UIDevice.current.model || name == model { return model }
    return String("\(model) · \(name)".prefix(40))
}

struct AIModelSettings: Codable, Sendable, Equatable {
    // All supported cloud models use Responses; provider keys remain distinct.
    static let glmResponsesUrl = "https://open.bigmodel.cn/api/v1"
    static let openAiUrl = "https://api.openai.com/v1"
    // Match the exact primary model IDs in maiOpenAiChatModels. The wire,
    // credential route and allowed effort set are shared across this group.
    static let openAIModels: [(id: String, title: String)] = [
        ("gpt-6.3-astra", "GPT-6.3 Astra"),
        ("gpt-6.2-astra", "GPT-6.2 Astra"),
        ("gpt-6.2-sol", "GPT-6.2 Sol"),
        ("gpt-6.1-sol", "GPT-6.1 Sol"),
        ("gpt-6.1-terra", "GPT-6.1 Terra"),
        ("gpt-6-luna", "GPT-6 Luna")
    ]
    static let openRouterUrl = "https://openrouter.ai/api/v1"
    // Decode retired choices for existing transcripts only. Changing one to
    // a billable route requires a new, explicit selection from the user.
    static func isRetired(_ id: String) -> Bool {
        let normalized = id.lowercased()
        return id.hasPrefix("local:") || id == "particle-ai/particle-1:free" ||
            normalized.contains("claude") || normalized.contains("anthropic")
    }
    struct ModelProvider: Identifiable, Equatable, Sendable {
        let id: String
        let title: String
        let models: [String]
        let route: String
    }

    static let cloudProviders: [ModelProvider] = [
        .init(id: "deepseek", title: "DeepSeek", models: ["deepseek-flash", "deepseek-v4-pro"], route: "deepseek"),
        .init(id: "glm", title: "智谱 GLM", models: ["glm-5.4", "glm-5.3-flash"], route: "glm"),
        .init(id: "openai", title: "OpenAI", models: openAIModels.map(\.id), route: "openai")
    ]
    static let cloudModels = cloudProviders.flatMap(\.models)

    static func provider(for model: String) -> ModelProvider? {
        return cloudProviders.first { $0.models.contains(model) }
    }

    static let deepSeekUrl = "https://api.deepseek.com"
    static let ordinaryReasoningEfforts = ["low", "high", "max"]
    static let extendedReasoningEfforts = ["low", "medium", "high", "xhigh", "max"]

    // Exact read migration: Flash/custom IDs and stored history retain their identity.
    static func restoredCloudModel(_ model: String) -> String {
        model == "glm-5.3" ? "glm-5.4" : model
    }

    mutating func migrateLegacyCloudSelection() {
        model = Self.restoredCloudModel(model)
        cloudModel = cloudModel.map(Self.restoredCloudModel)
    }

    private static func usesFiveEfforts(_ model: String) -> Bool {
        cloudProvider(for: model) == "openai"
    }

    static func reasoningEfforts(for model: String, advertised: [String]? = nil) -> [String] {
        let known = usesFiveEfforts(model) ? extendedReasoningEfforts : ordinaryReasoningEfforts
        guard let advertised else { return known }
        // Choice metadata may narrow capability, but cannot grant an unknown model extra values.
        return !advertised.isEmpty && Set(advertised).count == advertised.count &&
            advertised.allSatisfy(known.contains) ? advertised : known
    }

    static func validReasoningMetadata(_ advertised: [String]?, for model: String) -> Bool {
        guard let advertised else { return true } // old owner/CAPI: exact-model fallback
        let known = reasoningEfforts(for: model)
        return !advertised.isEmpty && Set(advertised).count == advertised.count && advertised.allSatisfy(known.contains)
    }

    static func isValidReasoningEffort(_ value: String, for model: String, advertised: [String]? = nil) -> Bool {
        value.isEmpty || (reasoningEfforts(for: model).contains(value) &&
            reasoningEfforts(for: model, advertised: advertised).contains(value))
    }

    static func normalizedDefaultReasoningEffort(_ value: String?, for model: String,
                                                 advertised: [String]? = nil) -> String {
        let supported = reasoningEfforts(for: model, advertised: advertised)
        guard let value, !value.isEmpty else {
            return supported.contains("high") ? "high" : (supported.first ?? "high")
        }
        if supported.contains(value) { return value }
        // Only a known five-level model default crosses to a three-level model
        // as high. Unknown strings (or inconsistent capability metadata) remain
        // invalid so callers reject them instead of reporting a made-up default.
        if extendedReasoningEfforts.contains(value) && !reasoningEfforts(for: model).contains(value) {
            return "high"
        }
        return value
    }

    static func reasoningEffortTitle(_ value: String, for model: String) -> String {
        if Self.usesFiveEfforts(model) {
            switch value {
            case "low": return "低"
            case "medium": return "中"
            case "high": return "高"
            case "xhigh": return "超高"
            case "max": return "最高"
            default: return "不可用"
            }
        }
        switch value {
        case "low": return "低"
        case "high": return "高"
        case "max": return "最高"
        default: return "不可用"
        }
    }

    // Exact catalog membership prevents unknown/remote IDs from taking a GLM key.
    static func cloudProvider(for model: String) -> String? {
        provider(for: model)?.route
    }

    var baseUrl = AIModelSettings.deepSeekUrl
    var model = "deepseek-flash"
    // 可选字段兼容已有账号设置；本地只持久化目录 ID，沙盒路径在配置时重新解析。
    var modelProvider: String? = nil
    var cloudModel: String? = nil
    var localModelID: String? = nil
    var localProjectorID: String? = nil
    var localContextSize: Int? = nil
    var localMaximumTokens: Int? = nil
    var localThreads: Int? = nil
    var isLocalModel: Bool { modelProvider == "llama" }
    var displayName: String {
        if Self.isRetired(model) { return "已停用，请重选" }
        if let entry = Self.openAIModels.first(where: { $0.id == model }) { return entry.title }
        switch model {
        case "glm-5.4": return "GLM-5.4"
        case "glm-5.3-flash": return "GLM-5.3-Flash"
        case "deepseek-v4-pro": return "DeepSeek V4 Pro"
        default: return "DeepSeek Flash"
        }
    }

    // Empty/nil is inheritance, not an explicit high override. Invalid explicit
    // values remain visible to validation instead of silently changing user intent.
    var reasoningEffort: String? = nil
    var inheritedReasoningEffort = "high"
    var advertisedReasoningEfforts: [String]? = nil
    var availableReasoningEfforts: [String] {
        Self.reasoningEfforts(for: model, advertised: advertisedReasoningEfforts)
    }
    var effectiveReasoningEffort: String {
        if let value = reasoningEffort, !value.isEmpty { return value }
        return Self.normalizedDefaultReasoningEffort(inheritedReasoningEffort, for: model,
                                                     advertised: advertisedReasoningEfforts)
    }
    // Owner capability/default projection is runtime state, never persisted as a
    // preference or reused as another account/session's authoritative choice.
    enum CodingKeys: String, CodingKey {
        case baseUrl, model, modelProvider, cloudModel, localModelID, localProjectorID
        case localContextSize, localMaximumTokens, localThreads, reasoningEffort, policy
    }
    var policy = "on-request"
    var effectiveWire: String {
        isLocalModel ? "local" : "responses"
    }

    mutating func selectModel(_ selected: String) {
        if selected != model {
            // Only a valid previous model-only selection may normalize across a
            // capability boundary. Malformed explicit state is left for rejection.
            if let stored = reasoningEffort, !stored.isEmpty,
               Self.isValidReasoningEffort(stored, for: model),
               !Self.isValidReasoningEffort(stored, for: selected) {
                reasoningEffort = Self.normalizedDefaultReasoningEffort(nil, for: selected)
            }
            advertisedReasoningEfforts = nil
            inheritedReasoningEffort = Self.normalizedDefaultReasoningEffort(inheritedReasoningEffort, for: selected)
        }
        model = selected
        // The picker and the model-key resolver use the same exact catalog.
        switch Self.cloudProvider(for: selected) {
        case "deepseek": baseUrl = Self.deepSeekUrl
        case "glm": baseUrl = Self.glmResponsesUrl
        case "openai": baseUrl = Self.openAiUrl
        case "openrouter": baseUrl = Self.openRouterUrl
        default: return
        }
        cloudModel = selected
        modelProvider = "remote"
    }

}

enum AIAssistantWorkspaceLocator {
    private static func baseDirectory() throws -> URL {
        let support = try FileManager.default.url(
            for: .applicationSupportDirectory, in: .userDomainMask,
            appropriateFor: nil, create: true
        )
        let base = support.appendingPathComponent("AIAssistant", isDirectory: true)
        try FileManager.default.createDirectory(at: base, withIntermediateDirectories: true)
        return base
    }

    static func claimLegacyWorkspace(for userID: String) throws {
        guard !userID.isEmpty else { return }
        let base = try baseDirectory()
        let marker = base.appendingPathComponent("legacy-owner-user-id.txt")
        guard !FileManager.default.fileExists(atPath: marker.path),
              FileManager.default.fileExists(
                atPath: base.appendingPathComponent("sessions.sqlite").path
              ) else { return }
        // 旧版本的 AI 数据库没有账号目录；切换前把它归属给当前账号，不移动付费任务文件。
        try Data(userID.utf8).write(to: marker, options: .atomic)
    }

    static func directory(for userID: String) throws -> URL {
        let base = try baseDirectory()
        if userID.isEmpty {
            let guest = base.appendingPathComponent("Guest", isDirectory: true)
            try FileManager.default.createDirectory(at: guest, withIntermediateDirectories: true)
            return guest
        }
        let marker = base.appendingPathComponent("legacy-owner-user-id.txt")
        if let owner = try? String(contentsOf: marker, encoding: .utf8), owner == userID {
            return base
        }
        let digest = SHA256.hash(data: Data(userID.utf8))
            .map { String(format: "%02x", $0) }.joined()
        let account = base.appendingPathComponent("Accounts", isDirectory: true)
            .appendingPathComponent(digest, isDirectory: true)
        try FileManager.default.createDirectory(at: account, withIntermediateDirectories: true)
        return account
    }

    static func removeWorkspace(for userID: String) throws {
        guard !userID.isEmpty else { return }
        let base = try baseDirectory()
        let marker = base.appendingPathComponent("legacy-owner-user-id.txt")
        if let owner = try? String(contentsOf: marker, encoding: .utf8), owner == userID {
            for item in try FileManager.default.contentsOfDirectory(
                at: base, includingPropertiesForKeys: nil
            ) where item.lastPathComponent != "Accounts" && item.lastPathComponent != "Guest" {
                try FileManager.default.removeItem(at: item)
            }
            return
        }
        let digest = SHA256.hash(data: Data(userID.utf8))
            .map { String(format: "%02x", $0) }.joined()
        let account = base.appendingPathComponent("Accounts", isDirectory: true)
            .appendingPathComponent(digest, isDirectory: true)
        if FileManager.default.fileExists(atPath: account.path) {
            try FileManager.default.removeItem(at: account)
        }
    }
}

final class AICloudCredentialStore: @unchecked Sendable {
    static let shared = AICloudCredentialStore()
    private let lock = NSLock()
    private var values: [String: String] = [:]
    private var arkExpiresAt = Date.distantPast
    private var bailianExpiresAt = Date.distantPast
    private var bailianWorkspaceId = ""

    func replaceAccountModelKeys(_ next: [String: String]) {
        lock.lock()
        for provider in ["glm", "deepseek", "minimax", "openrouter", "openai"] {
            if let key = next[provider], !key.isEmpty { values[provider] = key }
            else { values.removeValue(forKey: provider) }
        }
        lock.unlock()
    }

    func clearAll() {
        lock.lock()
        values.removeAll()
        arkExpiresAt = .distantPast
        bailianExpiresAt = .distantPast
        bailianWorkspaceId = ""
        lock.unlock()
    }

    func setTemporaryArk(_ key: String, expiresAt: Date) {
        lock.lock()
        values["ark"] = key
        arkExpiresAt = expiresAt
        lock.unlock()
    }

    func clearTemporaryArk() {
        lock.lock()
        values.removeValue(forKey: "ark")
        arkExpiresAt = .distantPast
        lock.unlock()
    }

    func setTemporaryBailian(_ key: String, workspaceId: String, expiresAt: Date) {
        lock.lock()
        values["wan"] = key
        bailianWorkspaceId = workspaceId
        bailianExpiresAt = expiresAt
        lock.unlock()
    }

    func clearTemporaryBailian() {
        lock.lock()
        values.removeValue(forKey: "wan")
        bailianWorkspaceId = ""
        bailianExpiresAt = .distantPast
        lock.unlock()
    }

    func bailianNeedsRefresh() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return Date().addingTimeInterval(90) >= bailianExpiresAt
    }

    func workspaceId() -> String {
        lock.lock()
        defer { lock.unlock() }
        return Date() < bailianExpiresAt ? bailianWorkspaceId : ""
    }

    func arkNeedsRefresh() -> Bool {
        lock.lock()
        defer { lock.unlock() }
        return Date().addingTimeInterval(90) >= arkExpiresAt
    }

    func apiKey(_ provider: String) -> String {
        lock.lock()
        defer { lock.unlock() }
        if provider == "ark", Date() >= arkExpiresAt { return "" }
        if provider == "wan", Date() >= bailianExpiresAt { return "" }
        return values[provider] ?? ""
    }
}

@MainActor
enum AICloudCredentialSync {
    private static var accountRefreshTask: Task<Bool, Error>?
    private static var arkRefreshTask: Task<Void, Error>?
    private static var arkRetryAfter = Date.distantPast
    private static var bailianRefreshTask: Task<Void, Error>?
    private static var bailianRetryAfter = Date.distantPast

    static func invalidateAccountModelCredentials() {
        AIMobileSharedToolEnvironmentRegistry.shared.revoke()
        accountRefreshTask?.cancel()
        accountRefreshTask = nil
        arkRefreshTask?.cancel()
        arkRefreshTask = nil
        arkRetryAfter = .distantPast
        bailianRefreshTask?.cancel()
        bailianRefreshTask = nil
        bailianRetryAfter = .distantPast
        AICloudCredentialStore.shared.clearAll()
    }

    // 登录和恢复账号共用一次预取。只有真正需要密钥的操作才等待结果。
    @discardableResult
    static func accountModelKeysTask() -> Task<Bool, Error> {
        if let accountRefreshTask { return accountRefreshTask }
        let task = Task {
            // 换号会取消并清除旧任务，迟到的旧任务不能清除新任务或回填旧凭据。
            defer { if !Task.isCancelled { accountRefreshTask = nil } }
            try Task.checkCancellation()
            return try await fetchAccountModelKeys()
        }
        accountRefreshTask = task
        return task
    }

    static func prepareModelKeys(owner: String) async throws {
        // 恢复队列的旧账号不能借用切换后的凭据。切号时取消的任务不能继续派发。
        guard !owner.isEmpty, AIMobileHostToolProvider.shared.appState?.masterUserID == owner else {
            throw CancellationError()
        }
        let task = accountModelKeysTask()
        _ = try? await task.value
        guard !task.isCancelled, AIMobileHostToolProvider.shared.appState?.masterUserID == owner else {
            throw CancellationError()
        }
    }

    private static func fetchAccountModelKeys() async throws -> Bool {
        #if DEBUG && targetEnvironment(simulator)
        // Simulate a stalled account service without using an actual login.
        if ProcessInfo.processInfo.arguments.contains("--ai-ui-test"),
           ProcessInfo.processInfo.arguments.contains("--hold-model-keys") {
            try await Task.sleep(for: .seconds(60))
            return false
        }
        #endif
        guard let issued = try await MaiChatAuthClient.shared.accountModelKeysIfAvailable()
        else { return false }
        var valid: [String: String] = [:]
        for provider in ["glm", "deepseek", "minimax", "openrouter", "openai"] {
            // Missing optional credentials are unavailable; malformed issued values
            // reject the complete response before replacing this account's cache.
            guard let key = issued.apiKeys[provider], !key.isEmpty else { continue }
            guard key.utf8.count <= 4_096,
                  key.unicodeScalars.allSatisfy({
                      !CharacterSet.controlCharacters.contains($0)
                  }) else { throw MaiChatAuthError.invalidServerResponse }
            valid[provider] = key
        }
        guard !valid.isEmpty else {
            throw AIBackendError(message: "当前账号没有可用的主聊天模型")
        }
        try Task.checkCancellation()
        AICloudCredentialStore.shared.replaceAccountModelKeys(valid)
        return true
    }

    static func refreshBailianIfNeeded() async throws {
        // 后台恢复或进程重启后，先凭手机号会话续领；短期 Key 只写进内存。
        guard AICloudCredentialStore.shared.bailianNeedsRefresh() else { return }
        if let bailianRefreshTask { try await bailianRefreshTask.value; return }
        guard Date() >= bailianRetryAfter else { return }
        bailianRetryAfter = Date().addingTimeInterval(30)
        let task = Task {
            defer { if !Task.isCancelled { bailianRefreshTask = nil } }
            try Task.checkCancellation()
            guard let issued = try await MaiChatAuthClient.shared.bailianCredentialIfAvailable()
            else { return }
            let expiry = Date(timeIntervalSince1970: TimeInterval(issued.expiresAt))
            guard issued.apiKey.hasPrefix("st-"), issued.apiKey.count >= 11,
                  expiry > Date().addingTimeInterval(30),
                  expiry <= Date().addingTimeInterval(360),
                  issued.wanWorkspaceId.range(
                    of: "^(ws|llm)-[A-Za-z0-9_-]{1,120}$", options: .regularExpression
                  ) != nil else {
                throw AIBackendError(message: "百炼临时凭据无效")
            }
            guard !Task.isCancelled else { return }
            AICloudCredentialStore.shared.setTemporaryBailian(
                issued.apiKey, workspaceId: issued.wanWorkspaceId, expiresAt: expiry
            )
        }
        bailianRefreshTask = task
        try await task.value
    }

    static func refreshSeedanceIfNeeded() async throws {
        guard AICloudCredentialStore.shared.arkNeedsRefresh() else { return }
        if let arkRefreshTask { try await arkRefreshTask.value; return }
        guard Date() >= arkRetryAfter else { return }
        arkRetryAfter = Date().addingTimeInterval(30)
        let task = Task {
            defer { if !Task.isCancelled { arkRefreshTask = nil } }
            try Task.checkCancellation()
            guard let issued = try await MaiChatAuthClient.shared.seedanceCredentialIfAvailable()
            else { return }
            let expiry = Date(timeIntervalSince1970: TimeInterval(issued.expiresAt))
            guard issued.apiKey.count >= 16,
                  expiry > Date().addingTimeInterval(30),
                  expiry <= Date().addingTimeInterval(360) else {
                throw AIBackendError(message: "Seedance 临时凭据无效")
            }
            guard !Task.isCancelled else { return }
            AICloudCredentialStore.shared.setTemporaryArk(issued.apiKey, expiresAt: expiry)
        }
        arkRefreshTask = task
        try await task.value
    }

}
struct AISession: Codable, Identifiable, Sendable, Equatable {
    let id: String
    let title: String
    let busy: Bool
    var turnId: String? = nil
    var model: String? = nil
    var reasoningEffort: String? = nil
    var supportedReasoningEfforts: [String]? = nil
    var wire: String? = nil
    var displayTitle: String { title == "New session" ? "新对话" : title }
}

struct AIRemoteSession: Decodable, Identifiable, Sendable, Equatable {
    let sessionID: String
    let title: String
    let updatedAt: Int64?
    var busy: Bool
    let deviceSlot: String
    let deviceName: String
    let deviceID: String
    let loginSessionID: String
    let online: Bool
    var invokeEpoch: String? = nil
    var sessionEpoch: String? = nil
    var inputParts: Int? = nil
    var controlsVersion: Int? = nil
    var turnId: String? = nil
    var model: String? = nil
    var reasoningEffort: String? = nil
    var supportedReasoningEfforts: [String]? = nil
    var defaultReasoningEffort: String? = nil
    var wire: String? = nil
    var unreadCount: Int? = nil
    var notificationRoute: String? = nil

    var id: String { "\(deviceSlot):\(deviceID):\(sessionID)" }
    var displayTitle: String { title == "New session" ? "新对话" : title }

    // 目录和本机未读回执拥有未读数。历史与配置请求的旧副本不能回写它。
    func sameRoom(as other: Self) -> Bool {
        id == other.id && loginSessionID == other.loginSessionID &&
            sessionEpoch == other.sessionEpoch && invokeEpoch == other.invokeEpoch
    }

    // The room ID identifies the backend. Strip the owner's prefix only
    // inside the grouped drawer, preserving the full title for other clients.
    var isConnector: Bool { sessionID.hasPrefix("hcx_") }
    var drawerTitle: String {
        let prefix = "Codex · "
        guard isConnector, title.hasPrefix(prefix) else { return displayTitle }
        let name = String(title.dropFirst(prefix.count))
        return name.isEmpty || name == "New session" ? "新对话" : name
    }

    enum CodingKeys: String, CodingKey {
        case sessionID = "id"
        case invokeEpoch = "invoke_epoch"
        case sessionEpoch = "session_epoch"
        case unreadCount = "unread_count"
        case notificationRoute = "notification_route"
        case inputParts = "maiim_parts"
        case controlsVersion = "maiim_controls"
        case title, busy, online, turnId
        // Discovery never supplies model settings. Owner history/command ACKs do.
        case updatedAt = "updated_at"
        case deviceSlot = "device_slot"
        case deviceName = "device_name"
        case deviceID = "device_id"
        case loginSessionID = "login_session_id"
    }
}

struct AISessionAttachmentReference: Decodable, Sendable {
    let attachmentID: String

    enum CodingKeys: String, CodingKey {
        case attachmentID = "attachment_id"
    }
}

struct AIRemoteDevice: Decodable, Identifiable, Sendable, Equatable {
    var invokeEpoch: String? = nil
    let deviceSlot: String
    let deviceName: String
    let deviceID: String
    let loginSessionID: String
    let online: Bool

    var id: String { "\(deviceSlot):\(deviceID)" }

    enum CodingKeys: String, CodingKey {
        case online
        case invokeEpoch = "invoke_epoch"
        case deviceSlot = "device_slot"
        case deviceName = "device_name"
        case deviceID = "device_id"
        case loginSessionID = "login_session_id"
    }
}

private actor AIRemoteSessionTransport {
    private struct Catalog: Decodable {
        let sessions: [AIRemoteSession]
        let devices: [AIRemoteDevice]?
    }
    // A typed MaiIM receipt never enters the history chunk assembler.
    struct InputReceipt: Decodable, Sendable {
        struct Result: Decodable, Sendable {
            let ok: Bool
            let user_message_id: String?
            let action: String?
            let target_id: String?
            let question_id: String?
        }
        let request_id: String
        let session_epoch: String?
        let state: String
        let result: Result?
    }
    private struct Inbox: Decodable { let messages: [Envelope] }
    struct Envelope: Decodable, Sendable {
        let id: Int
        let kind: String
        let sessionID: String
        let clientMessageID: String
        let fromSlot: String
        let fromLoginSessionID: String
        let ownerLogin: String?
        let invokeEpoch: String?
        var inlineResult: Data? = nil
        let sessionEpoch: String?
        let payload: Payload

        enum CodingKeys: String, CodingKey {
            case id, kind, payload
            case sessionID = "session_id"
            case clientMessageID = "client_message_id"
            case fromSlot = "from_slot"
            case fromLoginSessionID = "from_login_session_id"
            case ownerLogin = "to_login_session_id"
            case invokeEpoch = "invoke_epoch"
            case sessionEpoch = "session_epoch"
        }
    }
    struct Payload: Decodable, Sendable {
        struct LifecycleResult: Decodable, Sendable {
            let ok: Bool
            let sessionID: String?
            let error: String?

            enum CodingKeys: String, CodingKey {
                case ok, error
                case sessionID = "session_id"
            }
        }

        let transferID: String?
        let chunkIndex: Int?
        let chunkCount: Int?
        let sha256: String?
        let dataBase64: String?
        let before: String?
        let limit: Int?
        let action: String?
        let model: String?
        let reasoningEffort: String?
        let text: String?
        let attachments: [AISessionAttachmentReference]?
        let requestID: String?
        let turnId: String?
        let steeringRequestId: String?
        // requestId 沿用既有控制消息字段；工具详情不复用用户输入的 id。
        let messageId: String?
        let partId: String?
        let field: String?
        let offset: UInt64?
        let detailRevision: String?
        let quoteMessageId: String?
        let decision: String?
        let title: String?
        let workspacePath: String?
        let targetSessionID: String?
        let type: String?
        let commandID: String?
        let result: LifecycleResult?
        let inputRequestID: String?
        let inputReceipt: InputReceipt?
        let toolDetailInputsAreTyped: Bool
        let sessionTaskRequest: AISessionTaskRequest?
        let sessionTaskResponse: AISessionTaskResponse?

        // Detail failures still need a small legal binding when an untrusted peer
        // sends an object/string instead of a byte cursor. Other command decoders
        // retain their original strict behavior.
        init(from decoder: Decoder) throws {
            let c = try decoder.container(keyedBy: CodingKeys.self)
            inputRequestID = try? c.decode(String.self, forKey: .inputRequestID)
            inputReceipt = try? InputReceipt(from: decoder)
            let actionName = try? c.decode(String.self, forKey: .action)
            let taskAction = actionName.flatMap(AISessionTaskAction.init(rawValue:))
            let detail = actionName == "get_tool_detail" || taskAction != nil
            sessionTaskRequest = taskAction == nil ? nil : try? AISessionTaskRequest.decodePayload(from: decoder)
            sessionTaskResponse = try? c.decodeIfPresent(AISessionTaskResponse.self, forKey: .result)
            func read<T: Decodable>(_ type: T.Type, _ key: CodingKeys) throws -> T? {
                if detail { return try? c.decodeIfPresent(type, forKey: key) }
                return try c.decodeIfPresent(type, forKey: key)
            }
            transferID = try read(String.self, .transferID)
            chunkIndex = try read(Int.self, .chunkIndex); chunkCount = try read(Int.self, .chunkCount)
            sha256 = try read(String.self, .sha256); dataBase64 = try read(String.self, .dataBase64)
            before = try read(String.self, .before); limit = try read(Int.self, .limit)
            action = try read(String.self, .action); model = try read(String.self, .model)
            reasoningEffort = try read(String.self, .reasoningEffort); text = try read(String.self, .text)
            attachments = try read([AISessionAttachmentReference].self, .attachments)
            requestID = try read(String.self, .requestID); turnId = try read(String.self, .turnId)
            steeringRequestId = try read(String.self, .steeringRequestId)
            messageId = try read(String.self, .messageId); partId = try read(String.self, .partId)
            field = try read(String.self, .field); offset = try read(UInt64.self, .offset)
            detailRevision = try read(String.self, .detailRevision)
            quoteMessageId = try read(String.self, .quoteMessageId); decision = try read(String.self, .decision)
            title = try read(String.self, .title); workspacePath = try read(String.self, .workspacePath)
            targetSessionID = try read(String.self, .targetSessionID)
            type = try read(String.self, .type); commandID = try read(String.self, .commandID)
            result = try read(LifecycleResult.self, .result)
            toolDetailInputsAreTyped = (!c.contains(.offset) || offset != nil) &&
                (!c.contains(.limit) || limit != nil) && (!c.contains(.detailRevision) || detailRevision != nil)
        }

        enum CodingKeys: String, CodingKey {
            case transferID = "transfer_id"
            case chunkIndex = "chunk_index"
            case chunkCount = "chunk_count"
            case sha256
            case dataBase64 = "data_base64"
            case before, limit, action, model, reasoningEffort, text, attachments, decision, title
            case requestID = "id"
            case turnId, quoteMessageId
            case inputRequestID = "request_id"
            case steeringRequestId = "requestId"
            case messageId, partId, field, offset, detailRevision
            case workspacePath = "workspace_path"
            case targetSessionID = "target_session_id"
            case type
            case commandID = "command_id"
            case result
        }
    }

    private var socket: (any IMSessionProvider)?
    // Queued events from a destroyed connection must never reach a new login.
    private var providerGeneration: UInt64 = 0
    private var connected = false
    private var connectionGeneration = 0
    private var announcedGeneration: Int?
    private var presenceOrder: [String] = []
    private var presenceTimestamp: Int64 = 0
    private var lastPresenceBody: [String: Any]?
    // 唤醒已有的收件轮询，沿用登录、目录和登记顺序。离线时由重连读取最新状态。
    private var pushRegistrationChanged = false
    func refreshPushRegistration() {
        pushRegistrationChanged = true
        finishIdlePoll()
    }
    private var authorizedBearer: String?
    private var reauthTask: Task<Void, Error>?
    private var connectionWaiters: [CheckedContinuation<Void, any Error>] = []
    private var responses: [String: CheckedContinuation<Data, any Error>] = [:]
    private var waitingInbox: CheckedContinuation<[Envelope], any Error>?
    private var inbox: [Envelope] = []
    private var cachedCatalog: [AIRemoteSession] = []
    private var unreadHandler: (@Sendable (AIRemoteSession, Bool) -> Void)?

    func setUnreadHandler(_ handler: @escaping @Sendable (AIRemoteSession, Bool) -> Void) {
        unreadHandler = handler
    }
    // Only the result can cross a reconnect. Never retain the input text,
    // credentials or a copy of the command in this transport retry queue.
    private struct OwnerCommit {
        let login: String
        let expires: ContinuousClock.Instant
        let body: [String: Any]
    }
    private var receiptLogin: String?
    private var ownerCommits: [Int: OwnerCommit] = [:]
    private var committing = Set<Int>()
    private var localLoginSessionID: String?
    private var cachedDevices: [AIRemoteDevice] = []
    private var roomHandler: (@Sendable (AIRemoteSession, Data) -> Void)?
    private var catalogHandler: (@Sendable ([AIRemoteSession], [AIRemoteDevice]) -> Void)?
    private var connectionEventSequence = 0
    private var connectionHandler: (@Sendable (Bool, Int) -> Void)?

    private var desktopHandler: (@Sendable (String, String) -> Void)?

    func setDesktopHandler(_ handler: @escaping @Sendable (String, String) -> Void) {
        desktopHandler = handler
    }

    func sendDesktopSignal(_ signal: RemoteDesktopSignal, to peer: String) async throws {
        let json = try signal.encodedText().dropFirst(RemoteDesktopSignal.prefix.count)
        let packet = try JSONSerialization.jsonObject(with: Data(json.utf8))
        _ = try await request("desktop.signal", body: ["peer": peer, "signal": packet])
    }

    func setConnectionHandler(_ handler: @escaping @Sendable (Bool, Int) -> Void) {
        connectionHandler = handler
        if connected { handler(true, connectionEventSequence) }
    }

    func setRoomHandler(_ handler: @escaping @Sendable (AIRemoteSession, Data) -> Void) {
        roomHandler = handler
    }

    func setCatalogHandler(_ handler: @escaping @Sendable ([AIRemoteSession], [AIRemoteDevice]) -> Void) {
        catalogHandler = handler
        if !cachedCatalog.isEmpty || !cachedDevices.isEmpty {
            handler(cachedCatalog, cachedDevices)
        }
    }

    private func receive(event: IMSessionEvent, data: Data, generation: UInt64) {
        guard socket != nil, providerGeneration == generation else { return }
        if event == .connected {
            connected = true
            connectionGeneration += 1
            connectionEventSequence += 1
            connectionHandler?(true, connectionEventSequence)
            announcedGeneration = nil
            localLoginSessionID = nil
            let waiters = connectionWaiters
            connectionWaiters.removeAll()
            waiters.forEach { $0.resume() }
            return
        }
        if event == .disconnected || event == .error {
            connected = false
            connectionEventSequence += 1
            connectionHandler?(false, connectionEventSequence)
            announcedGeneration = nil
            localLoginSessionID = nil
            authorizedBearer = nil
            let failure = AIBackendError(message: "设备同步连接中断")
            let waiters = connectionWaiters
            connectionWaiters.removeAll()
            waiters.forEach { $0.resume(throwing: failure) }
            let pending = responses
            responses.removeAll()
            pending.values.forEach { $0.resume(throwing: failure) }
            waitingInbox?.resume(throwing: failure)
            waitingInbox = nil
            return
        }
        guard event == .message,
              let frame = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let type = frame["type"] as? String else { return }
        if type == "desktop.signal", let from = frame["from"] as? String,
           let packet = frame["signal"] as? [String: Any],
           let encoded = try? JSONSerialization.data(withJSONObject: packet) {
            desktopHandler?(from, RemoteDesktopSignal.prefix + String(decoding: encoded, as: UTF8.self))
            return
        }
        if type == "response", let id = frame["id"] as? String,
           let continuation = responses.removeValue(forKey: id) {
            let body = frame["body"] as? [String: Any] ?? [:]
            let status = frame["status"] as? Int ?? 0
            if status != 200 {
                continuation.resume(throwing: AIBackendError(
                    message: body["error"] as? String ?? "设备同步请求失败",
                    code: body["errorCode"] as? String, statusCode: status))
            } else {
                do { continuation.resume(returning: try JSONSerialization.data(withJSONObject: body)) }
                catch { continuation.resume(throwing: error) }
            }
        } else if type == "room.unread", let identity = frame["owner"] as? [String: Any],
                  let bytes = try? JSONSerialization.data(withJSONObject: identity),
                  let owner = try? JSONDecoder().decode(AIRemoteSession.self, from: bytes),
                  let count = frame["count"] as? Int,
                  let index = cachedCatalog.firstIndex(where: { $0.id == owner.id &&
                      $0.loginSessionID == owner.loginSessionID && $0.sessionEpoch == owner.sessionEpoch &&
                      $0.invokeEpoch == owner.invokeEpoch }) {
            cachedCatalog[index].unreadCount = count
            unreadHandler?(cachedCatalog[index], frame["notify"] as? Bool == true)
        } else if type == "room.update", let identity = frame["owner"] as? [String: Any],
                  let bytes = try? JSONSerialization.data(withJSONObject: identity),
                  let owner = try? JSONDecoder().decode(AIRemoteSession.self, from: bytes),
                  let body = frame["body"] as? [String: Any],
                  let page = try? JSONSerialization.data(withJSONObject: body) {
            roomHandler?(owner, page)
        } else if type == "studio.catalog",
                  let update = try? JSONDecoder().decode(StudioDirectory.Update.self, from: data) {
            // The same negotiated session stream carries workstation metadata, never agent commands.
            Task { @MainActor in
                guard let app = AIMobileHostToolProvider.shared.appState, app.hasUnifiedAccount,
                      app.maiChatAccountID == update.ownerId else { return }
                app.studioInbox.applyDirectory(update.entry, owner: update.ownerId)
            }
        } else if type == "catalog", let catalog = try? JSONDecoder().decode(Catalog.self, from: data) {
            cachedCatalog = catalog.sessions
            cachedDevices = catalog.devices ?? []
            catalogHandler?(catalog.sessions, cachedDevices)
        } else if type == "inbox", let batch = try? JSONDecoder().decode(Inbox.self, from: data) {
            // The worker already verified the result's sender, room and
            // incarnation. Preserve arbitrary typed detail/task fields.
            var messages = batch.messages
            if let raw = frame["messages"] as? [[String: Any]], raw.count == messages.count {
                for index in messages.indices where messages[index].invokeEpoch != nil && messages[index].kind == "event" {
                    if let packet = raw[index]["payload"] as? [String: Any] {
                        messages[index].inlineResult = try? JSONSerialization.data(withJSONObject: packet)
                    }
                }
            }
            if let continuation = waitingInbox {
                waitingInbox = nil
                continuation.resume(returning: messages)
            } else { inbox.append(contentsOf: messages) }
        }
    }

    private func connect() async throws {
        let token = try await MaiChatAuthClient.shared.sessionSyncAccessToken()
        let nodes = await MaiChatAuthClient.shared.sessionSyncRoutes(token)
        if let socket {
            guard socket.renew(token: token, nodes: nodes) else {
                throw AIBackendError(message: "设备同步凭据更新失败")
            }
        } else {
            let url = await MaiChatAuthClient.shared.sessionSyncSocketURL().absoluteString
            let certificate: String
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_PHONE"] != nil,
               let encoded = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_CA_BASE64"],
               let data = Data(base64Encoded: encoded),
               let localCertificate = String(data: data, encoding: .utf8) {
                certificate = localCertificate
            } else {
                guard let certificateURL = Bundle.main.url(
                    forResource: "cacert", withExtension: "pem", subdirectory: "MaiAgentCertificates"
                ), let bundled = try? String(contentsOf: certificateURL, encoding: .utf8) else {
                    throw AIBackendError(message: "设备同步证书不可用")
                }
                certificate = bundled
            }
            #else
            guard let certificateURL = Bundle.main.url(
                forResource: "cacert", withExtension: "pem", subdirectory: "MaiAgentCertificates"
            ), let bundled = try? String(contentsOf: certificateURL, encoding: .utf8) else {
                throw AIBackendError(message: "设备同步证书不可用")
            }
            certificate = bundled
            #endif
            let lookup = url.replacingOccurrences(of: "wss://", with: "https://")
                .replacingOccurrences(of: "ws://", with: "http://")
            var proxyBytes = [CChar](repeating: 0, count: 512)
            let capacity = proxyBytes.count
            let proxyFound: Bool
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_PHONE"] != nil {
                proxyFound = true
            } else {
                proxyFound = lookup.withCString {
                    maiChatHttpProxyForURL($0, &proxyBytes, capacity)
                } == 1
            }
            #else
            proxyFound = lookup.withCString {
                maiChatHttpProxyForURL($0, &proxyBytes, capacity)
            } == 1
            #endif
            guard proxyFound || URL(string: url)?.host == "ichat.life" else {
                throw AIBackendError(message: "当前网络代理不支持设备同步")
            }
            // 账号域名在系统代理无法使用时允许直连；共享 WSS 核心继续校验原域名证书。
            let proxy = proxyFound ? String(cString: proxyBytes) : ""
            // The viewer owns its history. Keep it outside purgeable caches
            // and exclude it from device backups.
            let support = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor: nil, create: true)
            var folder = support.appendingPathComponent("SessionLocal", isDirectory: true)
            try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
            var values = URLResourceValues()
            values.isExcludedFromBackup = true
            try folder.setResourceValues(values)
            providerGeneration &+= 1
            let generation = providerGeneration
            guard let created = IMSessionProviderFactory.make(listener: { [weak self] event, data in
                Task { await self?.receive(event: event, data: data, generation: generation) }
            }) else { throw AIBackendError(message: "设备同步连接初始化失败") }
            let configuration = IMSessionConfiguration(
                url: url, token: token, nodes: nodes, certificate: certificate, proxy: proxy,
                cachePath: folder.appendingPathComponent("messages.sqlite").path)
            guard created.start(configuration) else {
                created.stop()
                throw AIBackendError(message: "设备同步连接启动失败")
            }
            socket = created
            authorizedBearer = token
        }
        if !connected {
            try await withCheckedThrowingContinuation { continuation in
                connectionWaiters.append(continuation)
                Task {
                    try? await Task.sleep(for: .seconds(10))
                    self.expireConnectionWaiters()
                }
            }
        }
        try await reauthorizeIfNeeded(token)
    }

    private func reauthorizeIfNeeded(_ token: String) async throws {
        guard authorizedBearer != token else { return }
        if let reauthTask {
            try await reauthTask.value
            return
        }
        let task = Task { [self] in
            _ = try await requestConnected("reauth", body: ["access_token": token])
        }
        reauthTask = task
        defer { reauthTask = nil }
        try await task.value
        authorizedBearer = token
    }

    private func expireConnectionWaiters() {
        guard !connected, !connectionWaiters.isEmpty else { return }
        let waiters = connectionWaiters
        connectionWaiters.removeAll()
        let failure = AIBackendError(message: "设备同步连接超时")
        waiters.forEach { $0.resume(throwing: failure) }
    }

    private func expireResponse(_ id: String) {
        responses.removeValue(forKey: id)?.resume(
            throwing: AIBackendError(message: "设备同步操作状态未知，请先查看会话记录"))
    }

    private func request(_ operation: String, body: [String: Any] = [:]) async throws -> Data {
        try await connect()
        if operation != "presence" { try await ensurePresence() }
        return try await requestConnected(operation, body: body)
    }

    private func announcePresence(_ body: [String: Any]) async throws {
        let generation = connectionGeneration
        var announcement = body
        #if MAICHAT_SESSION_APNS
        pushRegistrationChanged = false
        let registration = await MainActor.run {
            RemoteIMSystemNotificationCenter.shared.sessionPushRegistration
        }
        guard generation == connectionGeneration else { throw CancellationError() }
        switch registration {
        case .pending:
            break
        case .disabled:
            announcement["session_push"] = ["enabled": false]
        case .enabled(let token):
            #if MAICHAT_APNS_PRODUCTION
            let mode = "production"
            #else
            let mode = "sandbox"
            #endif
            // Studio registration is independent of the ordinary IM selection.
            announcement["session_push"] = ["enabled": true, "token": token, "mode": mode, "studio": true,
                "chat": ProcessInfo.processInfo.environment["MAICHAT_IM_TRANSPORT"] == "maiim"] as [String: Any]
        }
        #endif
        let response = try await requestConnected("presence", body: announcement)
        guard connected, generation == connectionGeneration,
              let value = try JSONSerialization.jsonObject(with: response) as? [String: Any],
              let login = value["login_session_id"] as? String, !login.isEmpty else {
            throw AIBackendError(message: "设备同步连接已更新，请重试")
        }
        localLoginSessionID = login
        announcedGeneration = generation
        receiptLogin = value["maiim_version"] as? Int == 1 ? login : nil
        ownerCommits = ownerCommits.filter { $0.value.login == receiptLogin && $0.value.expires > .now }
        for id in ownerCommits.keys { flushCommit(id) }
    }

    // The first inbox may precede our directory push. If a newer catalog
    // already replaced this binding, the queued input must not cross rooms.
    func acceptsInput(_ input: Envelope) -> Bool {
        guard let login = input.ownerLogin, login == localLoginSessionID, login == receiptLogin,
              let epoch = input.sessionEpoch, !epoch.isEmpty else { return false }
        if let room = cachedCatalog.first(where: {
            $0.loginSessionID == login && $0.sessionID == input.sessionID
        }) {
            return room.sessionEpoch == epoch
        }
        return true
    }

    enum InputOutcome: Sendable {
        case received(String)
        case applied
        case rejected
        case unknown
    }

    func commitInput(_ input: Envelope, outcome: InputOutcome) {
        guard let login = input.ownerLogin, login == receiptLogin,
              let epoch = input.sessionEpoch, let request = input.payload.inputRequestID else { return }
        var result: [String: Any]
        switch outcome {
        case .applied: result = ["ok": true]
        case .received(let messageID): result = ["ok": true, "user_message_id": messageID]
        case .rejected: result = ["ok": false]
        case .unknown: result = ["ok": false, "delivery_unknown": true]
        }
        if input.kind == "session.control", let action = input.payload.action {
            result["action"] = action
            result["target_id"] = action == "stop" ? input.payload.turnId : input.payload.requestID
            if action == "answer", result["ok"] as? Bool == true {
                result["question_id"] = input.payload.requestID
            }
        }
        ownerCommits[input.id] = OwnerCommit(login: login, expires: .now.advanced(by: .seconds(600)), body: [
            "input_id": input.id, "request_id": request, "session_id": input.sessionID, "session_epoch": epoch,
            "from_slot": input.fromSlot, "from_login_session_id": input.fromLoginSessionID, "result": result
        ])
        flushCommit(input.id)
    }

    // Keep the next input independent of the receipt round trip. A fresh
    // presence is the retry boundary, including when the socket was replaced.
    private func flushCommit(_ id: Int) {
        guard connected, announcedGeneration == connectionGeneration, committing.insert(id).inserted else { return }
        Task {
            defer { committing.remove(id) }
            guard let item = ownerCommits[id], item.login == localLoginSessionID,
                  item.expires > .now, connected, announcedGeneration == connectionGeneration else { return }
            do {
                _ = try await requestConnected("session.commit", body: item.body)
                ownerCommits.removeValue(forKey: id)
            } catch let error as AIBackendError where error.code == "SESSION_REPLACED" || error.code == "REQUEST_CONFLICT" {
                ownerCommits.removeValue(forKey: id)
            } catch {
                // Missing response is ambiguous. The relay accepts the same result idempotently.
            }
        }
    }

    private func ensurePresence() async throws {
        guard announcedGeneration != connectionGeneration else { return }
        guard let lastPresenceBody else {
            throw AIBackendError(message: "设备同步正在登记本机，请稍后重试")
        }
        try await announcePresence(lastPresenceBody)
    }

    private func requestConnected(_ operation: String,
                                  body: [String: Any] = [:]) async throws -> Data {
        let id = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        // 所有平台共用 MaiIM 的封包、目录分页和确认语义。
        let data = try JSONSerialization.data(withJSONObject: body, options: .sortedKeys)
        guard let socket else { throw AIBackendError(message: "设备同步连接已关闭") }
        return try await withCheckedThrowingContinuation { continuation in
            responses[id] = continuation
            if !socket.request(id: id, operation: operation, body: data) {
                responses.removeValue(forKey: id)?.resume(
                    throwing: AIBackendError(message: "设备同步连接中断"))
                return
            }
            Task {
                try? await Task.sleep(for: .seconds(15))
                self.expireResponse(id)
            }
        }
    }

    func catalog() async throws -> [AIRemoteSession] {
        try await connect()
        try await ensurePresence()
        return cachedCatalog
    }

    func history(ownerSlot: String, sessionID: String, before: String,
                 limit: Int) async throws -> Data {
        try await request("history", body: ["owner_slot": ownerSlot,
                                            "session_id": sessionID,
                                            "before": before, "limit": limit])
    }

    func publish(sessionID: String, data: Data) async throws {
        guard var body = try JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            throw AIBackendError(message: "会话消息格式错误")
        }
        body["session_id"] = sessionID
        _ = try await request("publish", body: body)
    }

    func deleteRoom(sessionID: String) async throws {
        _ = try await request("room-delete", body: ["session_id": sessionID])
    }

    func presence(deviceID: String, name: String, sessions: [AISession]) async throws {
        let order = sessions.map(\.id)
        if order != presenceOrder {
            presenceOrder = order
            presenceTimestamp = Int64(Date().timeIntervalSince1970 * 1_000)
        }
        let updated = presenceTimestamp
        let entries: [[String: Any]] = sessions.enumerated().map { index, item in
            let safeTitle = String(String(item.title.prefix(120)).unicodeScalars.filter {
                !CharacterSet.controlCharacters.contains($0)
            })
            return ["id": item.id, "title": safeTitle, "turnId": item.turnId ?? "",
                    "busy": item.busy, "updated_at": updated - Int64(index)]
        }
        let body: [String: Any] = [
            "studio_catalog": 1, "remote_desktop": 1, "device_id": deviceID, "name": name, "sessions": entries, "maiim_version": 1, "maiim_parts": 1, "maiim_controls": 1, "maiim_actions": 1
        ]
        lastPresenceBody = body
        try await connect()
        try await announcePresence(body)
    }

    // Local-only worker control. It must never initiate a connection.
    func watch(_ room: AIRemoteSession, visible: Bool) async {
        guard let epoch = room.sessionEpoch ?? room.invokeEpoch, connected, announcedGeneration == connectionGeneration else { return }
        _ = try? await requestConnected("local.watch",body:["id":room.sessionID,"device_slot":room.deviceSlot,
            "session_epoch":epoch,"visible":visible])
    }

    func currentLoginSessionID() -> String? { localLoginSessionID }

    func poll() async throws -> [Envelope] {
        try await connect()
        try await ensurePresence()
        if pushRegistrationChanged, let lastPresenceBody {
            try await announcePresence(lastPresenceBody)
        }
        if !inbox.isEmpty {
            let messages = inbox
            inbox.removeAll()
            return messages
        }
        // 登记变化及收件均可提前结束等待，旧超时不得唤醒下一轮。
        if pushRegistrationChanged { return [] }
        let timeout = Task {
            try? await Task.sleep(for: .seconds(10))
            if !Task.isCancelled { self.finishIdlePoll() }
        }
        defer { timeout.cancel() }
        return try await withCheckedThrowingContinuation { waitingInbox = $0 }
    }

    private func finishIdlePoll() {
        waitingInbox?.resume(returning: [])
        waitingInbox = nil
    }

    func send(to session: AIRemoteSession, kind: String,
              payload: [String: Any], messageID: String? = nil) async throws -> String {
        try await send(toSlot: session.deviceSlot, toLogin: session.loginSessionID,
                       sessionID: session.sessionID, kind: kind, payload: payload,
                       messageID: messageID)
    }

    func sessionInput(_ owner: AIRemoteSession, requestID: String, input: Data?) async throws -> InputReceipt? {
        guard let epoch = owner.sessionEpoch, !epoch.isEmpty else { return nil }
        var body: [String: Any] = ["to_slot": owner.deviceSlot, "to_login_session_id": owner.loginSessionID,
                                   "session_id": owner.sessionID, "session_epoch": epoch]
        if let input {
            // Only immutable references cross the relay. The uploader has already
            // persisted their order and room binding in the outgoing queue.
            guard let payload = try JSONSerialization.jsonObject(with: input) as? [String: Any] else { return nil }
            body["request_id"] = requestID
            if let action = payload["action"] as? String, ["stop", "permission", "answer"].contains(action) {
                body["action"] = action
                body["target_id"] = payload[action == "stop" ? "turnId" : "id"]
                if action == "permission" { body["decision"] = payload["decision"] }
                if action == "answer" { body["text"] = payload["text"] }
                let data = try await request("session.control", body: body)
                return try JSONDecoder().decode(InputReceipt.self, from: data)
            }
            body["text"] = payload["text"]
            body["attachments"] = payload["attachments"]
            if let quote = payload["quoteMessageId"] as? String, !quote.isEmpty { body["quoteMessageId"] = quote }
            let data = try await request("session.submit", body: body)
            return try JSONDecoder().decode(InputReceipt.self, from: data)
        }
        struct Lookup: Decodable { let receipts: [InputReceipt] }
        body["request_ids"] = [requestID]
        let data = try await request("session.query", body: body)
        return try JSONDecoder().decode(Lookup.self, from: data).receipts.first
    }

    func sendCommand(to session: AIRemoteSession, encodedPayload: Data,
                     messageID: String) async throws {
        guard let payload = try JSONSerialization.jsonObject(with: encodedPayload) as? [String: Any] else {
            throw AIBackendError(message: "跨设备命令格式错误")
        }
        if let epoch = session.invokeEpoch {
            try await invoke(slot: session.deviceSlot, login: session.loginSessionID, room: session.sessionID,
                             epoch: epoch, operation: payload, callback: messageID)
        } else {
            _ = try await send(to: session, kind: "command", payload: payload, messageID: messageID)
        }
    }

    private func invoke(slot: String, login: String, room: String, epoch: String,
                        operation: [String: Any], callback: String) async throws {
        let requestID = operation["requestId"] as? String ?? callback
        _ = try await request("session.invoke", body: ["to_slot": slot, "to_login_session_id": login,
            "session_id": room, "invoke_epoch": epoch, "request_id": requestID,
            "callback_id": callback, "operation": operation])
    }

    func sendEncoded(toSlot: String, toLogin: String, sessionID: String,
                     kind: String, encodedPayload: Data,
                     messageID: String? = nil, invokeEpoch: String? = nil) async throws -> String {
        guard let payload = try JSONSerialization.jsonObject(with: encodedPayload) as? [String: Any] else {
            throw AIBackendError(message: "跨设备操作格式错误")
        }
        if kind == "command", let epoch = invokeEpoch, let id = messageID {
            try await invoke(slot: toSlot, login: toLogin, room: sessionID, epoch: epoch,
                             operation: payload, callback: id)
            return id
        }
        return try await send(toSlot: toSlot, toLogin: toLogin,
                              sessionID: sessionID, kind: kind,
                              payload: payload, messageID: messageID)
    }

    func send(toSlot: String, toLogin: String, sessionID: String,
              kind: String, payload: [String: Any], messageID: String? = nil) async throws -> String {
        let id = messageID ?? UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        _ = try await request("send", body: [
            "to_slot": toSlot,
            "to_login_session_id": toLogin,
            "client_message_id": id,
            "session_id": sessionID,
            "kind": kind,
            "payload": payload
        ])
        return id
    }

    func sendPayload(to envelope: Envelope, kind: String,
                     value: [String: Any]) async throws {
        if let epoch = envelope.invokeEpoch, let result = value["result"] as? [String: Any] {
            guard let login = envelope.ownerLogin, login == localLoginSessionID else { return }
            _ = try await request("session.resolve", body: ["input_id": envelope.id,
                "request_id": envelope.clientMessageID, "invoke_epoch": epoch, "result": result])
            return
        }
        let data = try JSONSerialization.data(withJSONObject: value)
        try await sendPayloadData(to: envelope, kind: kind, data: data)
    }

    func sendPayloadData(to envelope: Envelope, kind: String,
                         data: Data) async throws {
        let chunkSize = 24 * 1024
        let count = max(1, (data.count + chunkSize - 1) / chunkSize)
        guard count <= 128 else { throw AIBackendError(message: "跨设备会话内容过大") }
        let transferID = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        let digest = SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        for index in 0..<count {
            let start = index * chunkSize
            let end = min(start + chunkSize, data.count)
            _ = try await send(toSlot: envelope.fromSlot,
                               toLogin: envelope.fromLoginSessionID,
                               sessionID: envelope.sessionID, kind: kind,
                               payload: ["transfer_id": transferID,
                                         "chunk_index": index,
                                         "chunk_count": count,
                                         "sha256": digest,
                                         "data_base64": data[start..<end].base64EncodedString()])
        }
    }

    func acknowledge(_ id: Int) async throws {
        _ = try await request("ack", body: ["ids": [id]])
    }

    func stop() {
        providerGeneration &+= 1
        socket?.stop()
        socket = nil
        connected = false
        authorizedBearer = nil
        let failure = AIBackendError(message: "设备同步连接已关闭")
        let waiters = connectionWaiters
        connectionWaiters.removeAll()
        waiters.forEach { $0.resume(throwing: failure) }
        let pending = responses
        responses.removeAll()
        pending.values.forEach { $0.resume(throwing: failure) }
        waitingInbox?.resume(throwing: failure)
        waitingInbox = nil
        inbox.removeAll()
        ownerCommits.removeAll()
        receiptLogin = nil
        localLoginSessionID = nil
        lastPresenceBody = nil
        cachedCatalog.removeAll()
    }
}

private struct AIRemoteTransfer {
    let sessionID: String
    let fromSlot: String
    let fromLoginSessionID: String
    let kind: String
    let count: Int
    let sha256: String
    var chunks: [Int: Data] = [:]
    var started = Date()
}
/// Temporary object metadata is a display receipt, never a local path or a
/// request to re-upload. Malformed optional fields disable this image without
/// making the rest of a remote history page unreadable.
struct AIRemoteImageMetadata: Codable, Sendable, Equatable {
    let state: String?
    let retention: String?
    let attachmentID: String?
    let ownerLoginSessionID: String?
    let roomKey: String?
    let name: String?
    let mediaType: String?
    let contentType: String?
    let sizeBytes: UInt64?
    let expiresAt: Int64?
    let errorCode: String?

    enum CodingKeys: String, CodingKey {
        case state, retention, name
        case attachmentID = "attachment_id", ownerLoginSessionID = "owner_login_session_id"
        case roomKey = "room_key", mediaType = "media_type", contentType = "content_type"
        case sizeBytes = "size_bytes", expiresAt = "expires_at", errorCode = "error_code"
    }

    init(from decoder: Decoder) throws {
        let values = try? decoder.container(keyedBy: CodingKeys.self)
        state = try? values?.decode(String.self, forKey: .state)
        retention = try? values?.decode(String.self, forKey: .retention)
        attachmentID = try? values?.decode(String.self, forKey: .attachmentID)
        ownerLoginSessionID = try? values?.decode(String.self, forKey: .ownerLoginSessionID)
        roomKey = try? values?.decode(String.self, forKey: .roomKey)
        name = try? values?.decode(String.self, forKey: .name)
        mediaType = try? values?.decode(String.self, forKey: .mediaType)
        contentType = try? values?.decode(String.self, forKey: .contentType)
        sizeBytes = try? values?.decode(UInt64.self, forKey: .sizeBytes)
        expiresAt = try? values?.decode(Int64.self, forKey: .expiresAt)
        errorCode = try? values?.decode(String.self, forKey: .errorCode)
    }

    var isExpired: Bool {
        expiresAt.map { $0 > 0 && $0 <= Int64(Date().timeIntervalSince1970 * 1_000) } ?? false
    }
}

struct AIRemoteImageOwner: Hashable, Sendable {
    let accountID: String
    let slot: String
    let loginSessionID: String
    let sessionID: String
    let selectionGeneration: Int
}

/// The immutable original-owner tuple is also the cache namespace. The current
/// catalog login is kept separately by AIRemoteImageOwner for stale UI checks.
struct AIRemoteImageRequest: Codable, Hashable, Sendable {
    let accountID: String
    let ownerSlot: String
    let ownerLoginSessionID: String
    let sessionID: String
    let messageID: String
    let partID: String
    let attachmentID: String
    let name: String
    let contentType: String
    let sizeBytes: UInt64
    let expiresAt: Int64

    private static func digest(_ bytes: Data) -> String {
        SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
    }
    var accountKey: String { Self.digest(Data(accountID.utf8)) }
    var cacheKey: String {
        Self.digest(try! JSONEncoder().encode([accountID, ownerSlot, ownerLoginSessionID,
            sessionID, messageID, partID, attachmentID]))
    }
    var signature: String {
        let encoder = JSONEncoder(); encoder.outputFormatting = .sortedKeys
        return Self.digest(try! encoder.encode(self))
    }
    var isExpired: Bool { expiresAt <= Int64(Date().timeIntervalSince1970 * 1_000) }

    init?(owner: AIRemoteImageOwner, messageID: String, part: AIPart) {
        guard let image = part.remoteImage, image.retention == "temporary",
              image.state == "ready" || image.state == "expired",
              !owner.accountID.isEmpty, ["mac", "windows", "ios_phone", "android_phone", "tablet"].contains(owner.slot),
              !owner.sessionID.isEmpty, !messageID.isEmpty, !part.id.isEmpty,
              part.kind == "image", part.remotePartID == nil || part.remotePartID == part.id,
              let id = image.attachmentID, UUID(uuidString: id) != nil,
              let login = image.ownerLoginSessionID, !login.isEmpty, login.utf8.count <= 128,
              image.roomKey == owner.slot + ":" + owner.sessionID,
              let name = image.name, let mime = image.contentType, image.mediaType == "image",
              let size = image.sizeBytes, size > 0,
              let expiry = image.expiresAt, expiry > 0 else { return nil }
        var info = MaiCloudDriveMediaInfo()
        guard name.withCString({ mai_session_attachment_media_info($0, &info) != 0 }),
              String(cString: info.media_type_utf8) == "image",
              String(cString: info.content_type_utf8) == mime, size <= info.max_size_bytes else { return nil }
        accountID = owner.accountID; ownerSlot = owner.slot; ownerLoginSessionID = login
        sessionID = owner.sessionID; self.messageID = messageID; partID = part.id
        attachmentID = id; self.name = name; contentType = mime; sizeBytes = size; expiresAt = expiry
    }
}

enum AIRemoteImageError: LocalizedError {
    case unavailable, pending, uploadFailed, expired, changed
    var errorDescription: String? {
        switch self {
        case .unavailable: "图片暂不可用"
        case .pending: "图片正在同步"
        case .uploadFailed: "图片同步失败"
        case .expired: "图片已过期"
        case .changed: "会话已切换"
        }
    }
}

/// Only completed, exact-size files with a matching receipt are reusable. This
/// actor does filesystem work off MainActor; HTTP/OSS stays in the shared C++ core.
private actor AIRemoteImageCache {
    private struct Receipt: Codable {
        let signature: String
        let sha256: String
    }
    private let root = FileManager.default.urls(for: .cachesDirectory, in: .userDomainMask)[0]
        .appendingPathComponent("MaiSessionTemporaryImages", isDirectory: true)
        .resolvingSymlinksInPath().standardizedFileURL
    private var invalidated = false

    private func directory(_ request: AIRemoteImageRequest) -> URL {
        root.appendingPathComponent(request.accountKey, isDirectory: true)
            .appendingPathComponent(request.cacheKey, isDirectory: true)
    }
    private func image(_ directory: URL, _ request: AIRemoteImageRequest) -> URL {
        directory.appendingPathComponent(request.name)
    }
    private func completeBytes(_ url: URL, _ request: AIRemoteImageRequest) -> Data? {
        guard url.resolvingSymlinksInPath().standardizedFileURL == url.standardizedFileURL,
              let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
              values.isRegularFile == true, let size = values.fileSize, UInt64(size) == request.sizeBytes,
              let bytes = try? Data(contentsOf: url), UInt64(bytes.count) == request.sizeBytes else { return nil }
        return bytes
    }
    func cached(_ request: AIRemoteImageRequest) -> URL? {
        guard !invalidated else { return nil }
        let directory = directory(request)
        let receiptURL = directory.appendingPathComponent("complete.json")
        guard receiptURL.resolvingSymlinksInPath().standardizedFileURL == receiptURL.standardizedFileURL,
              let length = try? receiptURL.resourceValues(forKeys: [.fileSizeKey]).fileSize,
              length > 0, length <= 4_096,
              let raw = try? Data(contentsOf: receiptURL),
              let receipt = try? JSONDecoder().decode(Receipt.self, from: raw),
              receipt.signature == request.signature,
              let bytes = completeBytes(image(directory, request), request),
              SHA256.hash(data: bytes).map({ String(format: "%02x", $0) }).joined() == receipt.sha256
        else { return nil }
        return image(directory, request)
    }
    func staging(_ request: AIRemoteImageRequest) throws -> URL {
        guard !invalidated else { throw CancellationError() }
        let folder = root.appendingPathComponent(request.accountKey, isDirectory: true)
            .appendingPathComponent("staging-" + UUID().uuidString, isDirectory: true)
        try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)
        return image(folder, request)
    }
    func commit(_ source: URL, request: AIRemoteImageRequest) throws -> URL {
        guard !invalidated, let bytes = completeBytes(source, request) else {
            throw AIRemoteImageError.unavailable
        }
        if let existing = cached(request) { discard(source); return existing }
        let receipt = Receipt(signature: request.signature,
            sha256: SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined())
        let stage = source.deletingLastPathComponent()
        try JSONEncoder().encode(receipt).write(to: stage.appendingPathComponent("complete.json"), options: .atomic)
        let destination = directory(request)
        if FileManager.default.fileExists(atPath: destination.path) {
            try FileManager.default.removeItem(at: destination)
        }
        try FileManager.default.moveItem(at: stage, to: destination)
        return image(destination, request)
    }
    func discard(_ source: URL) {
        let folder = source.deletingLastPathComponent()
        guard folder.lastPathComponent.hasPrefix("staging-"),
              folder.path.hasPrefix(root.path + "/") else { return }
        try? FileManager.default.removeItem(at: folder)
    }
    func invalidate(accountID: String) {
        invalidated = true
        let account = SHA256.hash(data: Data(accountID.utf8)).map { String(format: "%02x", $0) }.joined()
        try? FileManager.default.removeItem(at: root.appendingPathComponent(account, isDirectory: true))
    }
}

struct AIPart: Codable, Identifiable, Sendable, Equatable {
    let id: String
    let kind: String
    var text: String?
    var tool: String?
    var input: String?
    var output: String?
    var error: String?
    var state: String?
    var path: String?
    var mimeType: String?
    var messageId: String? = nil
    var preview: String? = nil
    var attachmentID: String? = nil
    var name: String? = nil
    var created: Int64? = nil
    var filename: String? = nil
    var remotePartID: String? = nil
    var remoteImage: AIRemoteImageMetadata? = nil
    // 同步行可以直接包含详情。仅有摘要时，按所属端的版本读取并缓存字段页。
    var callID: String? = nil
    var detailRevision: String? = nil
    var detailsAvailable: Bool? = nil
    var exitCode: Int? = nil

    // A short inline failure is a snapshot summary, not all three detail fields.
    // Old peers may still supply complete inline data without capability metadata.
    var toolDetailIdentity: String {
        [detailRevision ?? "", callID ?? "", tool ?? "", state ?? "",
         detailsAvailable.map { $0 ? "yes" : "no" } ?? "unknown"].joined(separator: "|")
    }

    var usesRemoteToolDetails: Bool {
        guard kind == "tool", tool != "question" else { return false }
        // 完整内联结果优先；不能因为仍携带版本或读取能力就用空缓存覆盖它。
        if input != nil && output != nil && (error != nil || state == "completed") { return false }
        return detailsAvailable == true || (input == nil && output == nil && error?.isEmpty != false)
    }

    enum CodingKeys: String, CodingKey {
        case id, kind, text, tool, input, output, error, state, path
        case mimeType, messageId, preview, name, created, filename, remoteImage
        case remotePartID = "remotePartId"
        case attachmentID = "attachment_id"
        case callID = "callId"
        case detailRevision, detailsAvailable, exitCode
    }

    // 问题沿用已持久化的工具片段位置；不再创建临时选项卡和第二个回答输入框。
    // 即使等待已经结束，历史仍能还原问题与真实成功的回答；取消/失败不伪装成用户回答。
    var questionText: String? {
        guard kind == "tool", tool == "question", let data = input?.data(using: .utf8),
              let value = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let question = value["question"] as? String, !question.isEmpty else { return nil }
        let options = value["options"] as? [String] ?? []
        guard !options.isEmpty else { return question }
        return question + "\n\n" + options.enumerated().map { "\($0.offset + 1). \($0.element)" }
            .joined(separator: "\n")
    }

    var questionAnswer: String? {
        guard questionText != nil, state == "completed", let output, !output.isEmpty else { return nil }
        return output
    }
}

enum AIRemoteToolDetailField: String, CaseIterable, Codable, Sendable {
    case input, output, error

    var title: String {
        switch self {
        case .input: "参数"
        case .output: "输出"
        case .error: "错误"
        }
    }
}

struct AIRemoteToolDetailQuery: Codable, Sendable {
    let requestID: String
    let messageID: String
    let partID: String
    let field: AIRemoteToolDetailField
    let offset: UInt64
    let limit: Int
    let detailRevision: String?

    enum CodingKeys: String, CodingKey {
        case requestID = "requestId", messageID = "messageId", partID = "partId"
        case field, offset, limit, detailRevision
    }
}

/// 只解释一次所属端只读回执，不把详情写回会话正文或当成本地媒体路径。
struct AIRemoteToolDetailPage: Decodable, Sendable {
    let ok: Bool
    let requestID: String
    let sessionID: String
    let messageID: String
    let partID: String
    let field: AIRemoteToolDetailField
    let offset: UInt64
    let callID: String?
    let tool: String?
    let state: String?
    let detailRevision: String?
    let sourceBytesRead: UInt64?
    let totalBytes: UInt64?
    let nextOffset: UInt64?
    let hasMore: Bool?
    let text: String?
    let textIsValidUtf8: Bool?
    let rawBase64: String?
    let error: String?
    let errorCode: String?

    enum CodingKeys: String, CodingKey {
        case ok, field, offset, tool, state, detailRevision, sourceBytesRead, totalBytes
        case nextOffset, hasMore, text, textIsValidUtf8, rawBase64, error, errorCode
        case requestID = "requestId", sessionID = "sessionId", messageID = "messageId"
        case partID = "partId", callID = "callId"
    }

    func isBound(to query: AIRemoteToolDetailQuery, session: String) -> Bool {
        requestID == query.requestID && sessionID == session && messageID == query.messageID &&
            partID == query.partID && field == query.field && offset == query.offset
    }

    func isValidPage(for query: AIRemoteToolDetailQuery, tool expectedTool: String?,
                     callID expectedCall: String?, state expectedState: String?) -> Bool {
        guard ok, (1...4096).contains(query.limit), let revision = detailRevision, revision.utf8.count == 64,
              revision.utf8.allSatisfy({ (48...57).contains($0) || (97...102).contains($0) }),
              query.detailRevision == nil || query.detailRevision == revision,
              let tool, !tool.isEmpty, expectedTool == nil || expectedTool == tool,
              let state, ["pending", "running", "completed", "error", "canceled", "declined"].contains(state),
              expectedState == nil || state == expectedState,
              expectedCall?.isEmpty != false || callID == expectedCall,
              let read = sourceBytesRead, read <= UInt64(query.limit),
              let total = totalBytes, let next = nextOffset, let more = hasMore,
              let text, let valid = textIsValidUtf8 else { return false }
        let (end, overflow) = offset.addingReportingOverflow(read)
        guard !overflow, end <= total else { return false }
        if more {
            guard read > 0, next == end, next > offset, end < total else { return false }
        } else if next != 0 || end != total { return false }
        if read == 0 && (!text.isEmpty || more) { return false }
        if UInt64(text.utf8.count) > read * 3 { return false }
        if valid && UInt64(text.utf8.count) != read { return false }
        if let rawBase64 {
            guard let raw = Data(base64Encoded: rawBase64), UInt64(raw.count) == read else { return false }
            if valid && raw != Data(text.utf8) { return false }
        }
        return true
    }
}

struct AIRemoteToolDetailFieldState: Equatable, Sendable {
    struct Chunk: Equatable, Sendable {
        let offset: UInt64
        let sourceBytes: UInt64
        let text: String
        let rawBase64: String?
    }
    // Keep at most 16 source pages per field. Older text remains on the owner
    // and the visible restart action actually requests offset zero again.
    var chunks: [Chunk] = []
    var retainedFromOffset: UInt64 = 0
    var text = ""
    var rawBase64Pages: [String] = []
    var loaded = false
    var loading = false
    var hasMore = false
    var nextOffset: UInt64 = 0
    var totalBytes: UInt64 = 0
    var sourceBytesRead: UInt64 = 0
    var containsInvalidUtf8 = false
    var error: String?
}

struct AIRemoteToolDetailsState: Equatable, Sendable {
    let epoch: UUID
    let createdOrder: UInt64
    let metadataRevision: String?
    let metadataIdentity: String
    var revision: String?
    var state: String?
    var fields: [AIRemoteToolDetailField: AIRemoteToolDetailFieldState] = [:]
}

// No UI selection generation or secret goes on disk. The stable owner
// login, invoke epoch and exact revision remain mandatory across restarts.
private struct ReceivedCommand: Sendable {
    struct Page: Codable {
        let text: String
        let total, next: UInt64
    }
    let database, identity: String
    init?(owner: AIRemoteImageOwner, epoch: String?, message: String, part: AIPart) {
        guard let epoch, !epoch.isEmpty, let revision = part.detailRevision, revision.utf8.count == 64,
              part.detailsAvailable == true, let tool = part.tool,
              ["commandExecution","exec_command","shell","shell_input","write_stdin"].contains(tool),
              let state = part.state, !["running","pending"].contains(state),
              let folder = FileManager.default.urls(for:.applicationSupportDirectory,in:.userDomainMask).first,
              let encoded = try? JSONEncoder().encode([owner.accountID,owner.slot,owner.loginSessionID,
                owner.sessionID,epoch,message,part.id,revision,tool,part.callID ?? "",state]) else { return nil }
        database = folder.appendingPathComponent("received-commands.sqlite").path
        identity = String(decoding:encoded,as:UTF8.self)
    }
    func load(_ field: AIRemoteToolDetailField) -> AIRemoteToolDetailFieldState? {
        guard let raw = mai_received_command_read(database,identity,field.rawValue) else { return nil }
        defer { mai_received_command_free(raw) }
        guard let page = try? JSONDecoder().decode(Page.self,from:Data(String(cString:raw).utf8)) else { return nil }
        var value = AIRemoteToolDetailFieldState()
        value.text = page.text
        value.loaded = true
        value.nextOffset = page.next
        value.totalBytes = page.total
        value.hasMore = page.next != 0
        value.sourceBytesRead = UInt64(page.text.utf8.count)
        value.chunks = [.init(offset:0,sourceBytes:value.sourceBytesRead,text:page.text,rawBase64:nil)]
        return value
    }
    func save(_ field: AIRemoteToolDetailField, _ value: AIRemoteToolDetailFieldState) {
        guard value.loaded, value.retainedFromOffset == 0, !value.containsInvalidUtf8,
              let data = try? JSONEncoder().encode(Page(text:value.text,total:value.totalBytes,next:value.nextOffset)) else { return }
        _ = mai_received_command_save(database,identity,field.rawValue,String(decoding:data,as:UTF8.self))
    }
}

private struct AIRemoteToolDetailChanged: Error {}

struct AIMessage: Codable, Identifiable, Sendable, Equatable {
    let id: String
    let role: String
    let created: Int64
    let completed: Int64
    let active: Bool
    let parts: [AIPart]
    // 子任务的问题只投影到父会话阅读；原消息仍属于真实子会话，不能作为父会话引用提交。
    var sessionId: String? = nil
    var questionProjection: Bool? = nil
    var turnId: String? = nil
    // Desktop Core emits atomic tool items with identical message/part IDs.
    // A combined display row must still address each original receipt.
    var isAtomicToolRun = false
    // Pagination and presentation must agree on where a standalone tool run ends.
    var historyGroup: [String?]? {
        guard role == "assistant", questionProjection != true, let turnId, !turnId.isEmpty,
              parts.count == 1, let part = parts.first, part.id == id, part.kind == "tool",
              part.questionText == nil else { return nil }
        return [sessionId, turnId]
    }
    func sourceMessageID(for part: AIPart) -> String { isAtomicToolRun ? part.id : id }
    // 只影响显示身份与媒体去重；原 id 仍用于 Core 查询/引用，不进入同步协议。
    // A later fragment of a streamed reply retains its original message
    // timestamp for the clock but has a distinct place in the transcript.
    var displayTime: Int64? = nil
    var displayId: String? = nil
    var isLastDisplayFragment = true
    var sourceParts: [AIPart]? = nil
    var displayIdentity: String { displayId ?? id }
    enum CodingKeys: String, CodingKey {
        case id, role, created, completed, active, parts, sessionId, questionProjection, turnId
    }
    // 思考正文仍由核心持久化；界面快照只保留片段身份。流式思考每个增量因此
    // 不会改变可见消息，也不会触发整行 Markdown 重排或打断键盘输入。
    func withoutReasoningText() -> AIMessage {
        guard parts.contains(where: { $0.kind == "reasoning" }) else { return self }
        return AIMessage(id: id, role: role, created: created, completed: completed,
                         active: active, parts: parts.map { original in
            var part = original
            if part.kind == "reasoning" { part.text = nil }
            return part
        }, sessionId: sessionId, questionProjection: questionProjection, turnId: turnId)
    }
    var text: String {
        parts.compactMap { part in
            if part.kind == "text" { return part.text }
            guard let question = part.questionText else { return nil }
            return question + (part.questionAnswer.map { "\n\n" + $0 } ?? "")
        }.joined(separator: "\n")
    }
    var copyText: String {
        (sourceParts ?? parts).compactMap { part in
            if part.kind == "text" { return part.text }
            guard let question = part.questionText else { return nil }
            return question + (part.questionAnswer.map { "\n\n" + $0 } ?? "")
        }.joined(separator: "\n")
    }
    var quotePreview: String {
        var media: [String] = []
        for part in parts {
            if part.kind == "image" { media.append("图片") }
            if part.kind == "video" { media.append("视频") }
            if part.kind == "tool", part.tool == "agent_send_media",
               let output = part.output?.data(using: .utf8),
               let payload = (try? JSONSerialization.jsonObject(with: output)) as? [String: Any],
               let type = payload["type"] as? String {
                media.append(type == "video" ? "视频" : type == "image" ? "图片" : "音频")
            }
        }
        let summary = media.isEmpty ? "" : "[\(media.joined(separator: "、"))] "
        let excerpt = text.trimmingCharacters(in: .whitespacesAndNewlines)
        return summary + (excerpt.isEmpty ? "消息" : String(excerpt.prefix(80)))
    }
}
struct AIPermission: Codable, Identifiable, Sendable, Equatable {
    let id: String
    let tool: String
    let input: String
    var allowForSession: Bool?
    var rememberOnApproval: Bool?
    var fileCount: Int?
}
struct AIQuestion: Codable, Identifiable, Sendable, Equatable {
    let id: String
    let question: String
    let options: [String]
    var sessionId: String? = nil
    var messageId: String? = nil
    var partId: String? = nil
    var asked: Int64? = nil
}
struct AIImportedFile: Sendable, Equatable {
    let relativePath: String
    let mimeType: String
    let isImage: Bool
    let archiveReference: AIMobileScreenArchiveReference?
    // Voice holds know the duration before the local file is enqueued.
    var voiceSeconds: Int?
    var attachmentIdentity: String { archiveReference?.referenceID ?? relativePath }

    init(relativePath: String, mimeType: String, isImage: Bool,
         archiveReference: AIMobileScreenArchiveReference? = nil) {
        self.relativePath = relativePath
        self.mimeType = mimeType
        self.isImage = isImage
        self.archiveReference = archiveReference
    }
}
struct AIAttachmentImportTarget: Sendable, Hashable {
    let sessionID: String
    let emptyDraftToken: UUID?
    let remoteRoomKey: String?
}

struct AIScreenFrameImportSnapshot: Sendable, Hashable {
    let accountID: String
    let workspace: URL
    let ownerSessionID: String
    let importTarget: AIAttachmentImportTarget
    let isCamera: Bool

    init(accountID: String, workspace: URL, ownerSessionID: String,
         importTarget: AIAttachmentImportTarget, isCamera: Bool = false) {
        self.accountID = accountID
        self.workspace = workspace
        self.ownerSessionID = ownerSessionID
        self.importTarget = importTarget
        self.isCamera = isCamera
    }
}

struct AIScreenFrameImportBinding: Identifiable, Sendable, Equatable {
    let context: AIMobileScreenArchiveContext
    let snapshot: AIScreenFrameImportSnapshot
    var id: String { context.batchID }
}
struct AIImagePreview: Identifiable, Equatable {
    let id: UUID
    let filePath: String
    let imageSize: CGSize
    let sourceFrame: CGRect?
    // 每个缩略图视图的稳定标识；同一文件可能出现在多条消息中，不能仅按路径返回。
    let sourceID: UUID?
    let sequence: MaiMediaSequence?
    // 持有用户已看到的缩略图，让原生预览在冷解码原图期间也能连续放大显示。
    // 生命周期仅限当前预览；不能依赖全图缓存一定命中，也不在点击时同步重读文件。
    let thumbnail: UIImage?

    init(filePath: String, imageSize: CGSize = .zero, sourceFrame: CGRect? = nil,
         sourceID: UUID? = nil,
         sequence: MaiMediaSequence? = nil, thumbnail: UIImage? = nil, id: UUID = UUID()) {
        self.id = id
        self.filePath = filePath
        self.imageSize = imageSize
        self.sourceFrame = sourceFrame
        self.sourceID = sourceID
        self.sequence = sequence
        self.thumbnail = thumbnail
    }
}
struct AIAssistantOpenResult: Sendable {
    let settings: AIModelSettings
    let workspacePath: String
    var configurationError: String? = nil
}
// The session activity flag is independent of the exact completed turn.
struct AIStoredTurnOutcome: Codable, Sendable {
    let id: String
    let state: String
}

struct AIResponse: Codable, Sendable {
    let ok: Bool
    var nextBefore: String?
    var id: String?
    var userMessageID: String?
    var questionID: String?
    var path: String?
    var error: String?
    var errorCode: String?
    var changed: Bool?
    var sessions: [AISession]?
    var messages: [AIMessage]?
    var messageUpdates: [AIMessage]?
    var hasMessageUpdates: Bool?
    var questionMessages: [AIMessage]?
    var rootSessionId: String?
    var permissions: [AIPermission]?
    var questions: [AIQuestion]?
    var busy: Bool?
    var turnId: String?
    var outcome: AIStoredTurnOutcome?
    var modelRetry: ConversationRetryStatus?
    var configured: Bool?
    var model: String?
    var reasoningEffort: String?
    var defaultReasoningEffort: String?
    var supportedReasoningEfforts: [String]?
    var session: String?
    var selectedModel: String?
    var selectedReasoningEffort: String?
    var selectedWire: String?
    var wire: String?
    var localGpuSelected: Bool?
    var localGpuModelBytes: UInt64?
    var localGpuBackend: String?

    enum CodingKeys: String, CodingKey {
        case nextBefore = "next_before"
        case ok, id, path, error, errorCode, changed, sessions, messages, messageUpdates, hasMessageUpdates, questionMessages, rootSessionId, permissions, questions
        case busy, turnId, outcome, modelRetry, configured, model, reasoningEffort, defaultReasoningEffort, supportedReasoningEfforts, session, selectedModel, selectedReasoningEffort, selectedWire, wire, localGpuSelected, localGpuModelBytes, localGpuBackend
        case userMessageID = "user_message_id"
        case questionID = "question_id"
    }

}
struct AIBackendError: LocalizedError {
    let message: String
    // Unknown delivery may be retried with the original steering request ID.
    var definitive = true
    var code: String? = nil
    // Use the response status to distinguish access denial from a successful empty discovery.
    var statusCode: Int? = nil
    var errorDescription: String? { message }
}

/// One supplemental message stays bound to the original task across retries.
/// No model key or account credentials are included in this value.
struct AISteeringRequest: Sendable {
    let session: String
    let turnId: String
    let requestId: String
    let text: String
    let images: [AIImportedFile]
    let videos: [AIImportedFile]
    let quoteMessageId: String
}

struct AISteeringImportCacheIdentity {
    let key: String
    let session: String
    let turnId: String
    let order: UInt64
    var acceptedOrder: UInt64? = nil
}

struct AISteeringImportRuntimeState {
    let busy: Bool
    let turnId: String
}

enum AISteeringImportCachePolicy {
    static let activeCapacity = 128
    static let receiptCapacity = 128
    static let capacity = activeCapacity + receiptCapacity

    static func protectedReceiptKeys(_ entries: [AISteeringImportCacheIdentity]) -> Set<String> {
        Set(entries.filter { $0.acceptedOrder != nil }
            .sorted { $0.acceptedOrder! > $1.acceptedOrder! }
            .prefix(receiptCapacity).map(\.key))
    }

    static func activeCount(_ entries: [AISteeringImportCacheIdentity],
                            states: [String: AISteeringImportRuntimeState]) -> Int {
        entries.filter { entry in
            guard let state = states[entry.session] else { return true }
            return state.busy && (state.turnId.isEmpty || state.turnId == entry.turnId)
        }.count
    }

    /// An unknown owner state protects the entry. Only an ended/replaced turn
    /// can lose its host import receipt; an active turn keeps stable media paths.
    static func evictableKey(_ entries: [AISteeringImportCacheIdentity],
                             states: [String: AISteeringImportRuntimeState]) -> String? {
        let recent = protectedReceiptKeys(entries)
        return entries.filter { entry in
            guard entry.acceptedOrder != nil else { return false }
            guard !recent.contains(entry.key) else { return false }
            guard let state = states[entry.session] else { return false }
            return !state.busy || (!state.turnId.isEmpty && state.turnId != entry.turnId)
        }.min { $0.order < $1.order }?.key
    }
}

// 普通 actor 使用后台执行器。数据库、原生核心、Keychain 和文件都不在 MainActor。
struct AITextCapsuleRow: Identifiable, Sendable {
    let id: Int
    let speaker: String
    let body: String
    let created: Int64
    var label: String { speaker == "user" ? "我" : "助手" }
}

actor AIAssistantBackend {
    private let address: UInt
    private var settings = AIModelSettings()
    private var agentEpoch = UUID().uuidString
    func runtimeEpoch() -> String { agentEpoch }
    private var root: URL?
    private var initialized = false
    private var sharedToolEnvironment: AIMobileSharedToolEnvironment?
    private var configurationInProgress = false
    // 多个入口可能同时打开同一账号；共享一次准备，等待者不重复 configure 或误报 busy。
    private var openingTask: Task<AIAssistantOpenResult, Error>?
    private var openingAccountID: String?
    private var permanentlyInvalidated = false

    // 账号删除只影响此实例；普通换号不调用它，旧账号已接受的发送收据仍可正常落盘。
    func invalidatePermanently() {
        permanentlyInvalidated = true
        openingTask?.cancel()
    }

    private func checkLifecycle() throws {
        guard !permanentlyInvalidated else {
            throw AIBackendError(message: "原账号已删除，创作中心已关闭", code: "account_deleted")
        }
        try Task.checkCancellation()
    }
    #if DEBUG && targetEnvironment(simulator)
    /// 合成手动快门仍走 importDocument；只给文件导入准备隔离目录，不初始化 Agent 或凭证。
    func prepareManualCameraImportForUITesting(_ workspace: URL) throws {
        let arguments = ProcessInfo.processInfo.arguments
        let resolved = workspace.standardizedFileURL.resolvingSymlinksInPath()
        let temporary = FileManager.default.temporaryDirectory.standardizedFileURL.resolvingSymlinksInPath()
        guard arguments.contains("--ai-ui-test"),
              arguments.contains("--ai-manual-camera-ui-test") || arguments.contains("--ai-manual-camera-tool-ui-test"),
              !initialized, workspace.isFileURL, resolved.lastPathComponent == "Workspace",
              resolved.path.hasPrefix(temporary.path + "/"),
              FileManager.default.fileExists(atPath: resolved.path) else { throw CancellationError() }
        root = resolved.deletingLastPathComponent()
    }
    #endif
    private func storedKey(for model: String) -> String {
        guard let provider = AIModelSettings.cloudProvider(for: model) else { return "" }
        return AICloudCredentialStore.shared.apiKey(provider)
    }

    init() {
        let pointer = maiMobileAgentCreate()
        address = UInt(bitPattern: pointer)
        guard let pointer else { return }
        if let apiBase = OrtGetApiBase() {
            _ = maiMobileAgentSetOrtApiBase(pointer, UnsafeRawPointer(apiBase))
            // 共用照片处理器延迟加载模型；这里仅登记宿主运行库和固定资源目录。
            if let models = Bundle.main.resourceURL?.appendingPathComponent("MaiPortraitModels") {
                models.path.withCString { maiPortraitConfigure($0, nil, UnsafeRawPointer(apiBase)) }
            }
        }
        _ = maiMobileAgentSetChangeHandler(pointer, aiMobileAgentSessionChanged)
        let context = Unmanaged.passRetained(AIMaiChatHostToolCallbackContext()).toOpaque()
        let registered = maiMobileAgentSetHostToolHandler(
            pointer,
            context,
            aiMaiChatHostToolHandler,
            aiMaiChatHostToolResponseFree,
            aiMaiChatHostToolContextRelease
        )
        if registered == 0 {
            Unmanaged<AIMaiChatHostToolCallbackContext>.fromOpaque(context).release()
        }
    }
    deinit {
        let address = address
        DispatchQueue.global(qos: .utility).async {
            maiMobileAgentDestroy(UnsafeMutableRawPointer(bitPattern: address))
        }
    }

    // 由本地后端 actor 串行写入，既不读取好友记录，也不跟随 Codex 的 clear 删除。
    private var capsuleOwner = ""
    private var capsuleFailures = Set<String>()

    private func openCapsule() throws -> OpaquePointer {
        try checkLifecycle()
        guard let root, !capsuleOwner.isEmpty,
              let db = maiCapsuleOpen(root.appendingPathComponent("MaiChatTextCapsule.sqlite").path)
        else { throw AIBackendError(message: "无法打开本机时光胶囊") }
        return db
    }

    private func archiveText(_ page: [AIMessage], session: String, history: Bool) {
        guard !session.isEmpty, !capsuleOwner.isEmpty, !page.isEmpty else { return }
        do {
            let db = try openCapsule()
            defer { sqlite3_close(db) }
            guard sqlite3_exec(db, "BEGIN IMMEDIATE", nil, nil, nil) == SQLITE_OK else {
                throw AIBackendError(message: "时光胶囊暂时不可用")
            }
            for message in page.reversed() {
                guard ["user", "assistant"].contains(message.role), !message.id.isEmpty,
                      message.questionProjection != true,
                      message.sessionId == nil || message.sessionId == session else { continue }
                let body = message.parts.compactMap { $0.kind == "text" ? $0.text : nil }.joined(separator: "\n")
                guard !body.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { continue }
                guard maiCapsuleWrite(db, capsuleOwner, "creator", session, message.id, message.created,
                    message.role, body, Int32(body.utf8.count), history ? 1 : 0) != 0 else {
                    throw AIBackendError(message: "文字未能写入时光胶囊")
                }
            }
            guard sqlite3_exec(db, "COMMIT", nil, nil, nil) == SQLITE_OK else {
                throw AIBackendError(message: "文字未能写入时光胶囊")
            }
        } catch { capsuleFailures.insert(session) }
    }

    func capsuleRows(session: String) throws -> [AITextCapsuleRow] {
        let db = try openCapsule()
        defer { sqlite3_close(db) }
        guard let stmt = maiCapsuleRead(db, capsuleOwner, "creator", session) else {
            throw AIBackendError(message: "无法读取时光胶囊")
        }
        defer { sqlite3_finalize(stmt) }
        var rows: [AITextCapsuleRow] = []
        while true {
            let result = sqlite3_step(stmt)
            if result == SQLITE_DONE { return rows }
            guard result == SQLITE_ROW else { throw AIBackendError(message: "无法读取时光胶囊") }
            rows.append(.init(id: rows.count, speaker: String(cString: sqlite3_column_text(stmt, 0)),
                body: String(cString: sqlite3_column_text(stmt, 1)), created: sqlite3_column_int64(stmt, 2)))
        }
    }

    private func requestAgentOperation(_ operation: String, values: [String: Any] = [:], force: Bool = false) throws
        -> AIResponse
    {
        if operation == "clear", let id = values["session"] as? String, capsuleFailures.contains(id) {
            throw AIBackendError(message: "本机时光胶囊有文字未保存，已保留当前对话。请检查可用空间。")
        }
        let data = try requestAgentData(operation, values: values, force: force)
        let decoded = try JSONDecoder().decode(AIResponse.self, from: data)
        guard decoded.ok else { throw AIBackendError(message: decoded.error ?? "操作失败",
            definitive: AIOutgoingInputAcceptance.rejectionIsDefinitive(operation: operation, errorCode: decoded.errorCode),
            code: decoded.errorCode) }
        if let session = values["session"] as? String, !session.isEmpty {
            if operation == "delete", let db = try? openCapsule() {
                _ = maiCapsuleErase(db, capsuleOwner, "creator", session)
                sqlite3_close(db)
                capsuleFailures.remove(session)
            } else if operation != "clear" {
                archiveText((decoded.messages ?? []) + (decoded.messageUpdates ?? []),
                            session: session, history: operation == "messages_page")
            }
        }
        return decoded
    }

    // 普通 JSON ABI 的只读详情保留失败回执的完整绑定；其它操作仍走原 AIResponse 检查。
    private func requestAgentData(_ operation: String, values: [String: Any] = [:], force: Bool = false) throws -> Data {
        try checkLifecycle()
        var request: [String: Any] = values
        request["op"] = operation
        // tool_detail has a strict read-only allowlist; snapshot's force flag
        // is not part of that operation and must not leak through the common ABI.
        if operation != "tool_detail" &&
            AISessionTaskAction(rawValue: operation) == nil { request["force"] = force }
        let data = try JSONSerialization.data(withJSONObject: request)
        guard let text = String(data: data, encoding: .utf8),
            let response = text.withCString({ maiMobileAgentRequest(UnsafeMutableRawPointer(bitPattern: address), $0) })
        else { throw AIBackendError(
            message: ["steer", "send", "answer"].contains(operation) ? "内容送达状态未知，已保留原操作编号" :
                "创作中心初始化失败", definitive: !["steer", "send", "answer"].contains(operation))
        }
        defer { maiMobileAgentFree(response) }
        return Data(String(cString: response).utf8)
    }

    // 普通任务数据保留类型和完整 Base64 页，避免 AIResponse/String-only 适配丢失字段。
    func manageSessionTasks(_ request: AISessionTaskRequest, session: String) throws -> Data {
        try checkLifecycle()
        guard initialized else {
            throw AIBackendError(message: "本机会话尚未准备好，请重新打开创作中心", code: "not_configured")
        }
        let encoded = try request.nativeData(sessionID: session)
        guard var fields = try JSONSerialization.jsonObject(with: encoded) as? [String: Any] else {
            throw AIBackendError(message: "任务参数无效")
        }
        fields.removeValue(forKey: "op")
        return try requestAgentData(request.action.rawValue, values: fields)
    }

    #if DEBUG && targetEnvironment(simulator)
    // 复用既有 tool-order 宿主；只配置自有 tmp 数据库，任务到期两小时后，绝不发起模型请求。
    func prepareOwnedSessionTaskFixture(testID: String) throws -> [String] {
        let args = ProcessInfo.processInfo.arguments
        guard args.contains("--ai-ui-test"), args.contains("--tool-order-ui-test"),
              args.contains("--app-bars-layout-ui-test"), UUID(uuidString: testID) != nil,
              ProcessInfo.processInfo.environment["MAICHAT_SESSION_TASK_UI_FIXTURE"] == "1", !initialized else {
            throw AIBackendError(message: "自有任务夹具未授权")
        }
        let directory = FileManager.default.temporaryDirectory
            .appendingPathComponent("OwnedSessionTasks-" + testID, isDirectory: true)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        // This owned fixture exercises ordinary local tasks, not account publication.
        // Register before configure, as required by the existing callback ABI.
        guard maiMobileAgentSetChangeHandler(UnsafeMutableRawPointer(bitPattern: address), nil) == 1 else {
            throw AIBackendError(message: "自有任务夹具的通知隔离失败")
        }
        _ = try requestAgentOperation("configure", values: ["model": "test", "apiKey": "unused-owned-fixture",
            "baseUrl": "http://127.0.0.1:9", "workspace": directory.path,
            "appRoot": directory.path, "database": directory.appendingPathComponent("sessions.db").path])
        initialized = true; root = directory
        guard let first = try requestAgentOperation("create").id,
              let other = try requestAgentOperation("create").id else {
            throw AIBackendError(message: "自有任务会话创建失败")
        }
        let body = String(repeating: "a", count: 4095) + "中🙂\r\n" + String(repeating: "tail\r\n", count: 800)
        let fields: [String: AISessionTaskValue] = ["title": .string("自有周期任务"),
            "instruction": .string(body), "repeat_interval_seconds": .integer(3600),
            "execute_at_utc_ms": .integer(Int64(Date().addingTimeInterval(7200).timeIntervalSince1970 * 1000))]
        let request = try AISessionTaskRequest(action: .create, requestID: "owned_seed", fields: fields)
        let bytes = try manageSessionTasks(request, session: first)
        _ = try AISessionTaskResponse.decode(bytes, request: request, sessionID: first)
        return [first, other]
    }
    #endif

    /// 准备当前账号的工作区和 C++ Agent，返回界面可使用的设置与路径。
    /// 已初始化时复用同一后端，避免页面反复进入时重建数据库连接和任务状态。
    /// 任一必需目录或配置失败时抛错，由页面保留原画面并显示可恢复的错误。
    func open(accountUserID: String) async throws -> AIAssistantOpenResult {
        try checkLifecycle()
        guard openingAccountID == nil || openingAccountID == accountUserID else {
            throw AIBackendError(message: "账号已变更，请重新打开创作中心", code: "stale_scope")
        }
        if let task = openingTask {
            let result = try await task.value
            try checkLifecycle()
            return result
        }
        if initialized { return try await performOpen(accountUserID: accountUserID) }
        openingAccountID = accountUserID
        let task = Task { try await self.performOpen(accountUserID: accountUserID) }
        openingTask = task
        do {
            let result = try await task.value
            openingTask = nil
            if !initialized { openingAccountID = nil }
            try checkLifecycle()
            return result
        } catch {
            openingTask = nil
            if !initialized { openingAccountID = nil }
            throw error
        }
    }

    #if DEBUG && targetEnvironment(simulator)
    // The full app fixture and standalone UI tests use the same isolated workspace.
    // Keep the loopback model usable when a permission edit reconfigures the backend.
    private var usesIsolatedUIWorkspace: Bool {
        ProcessInfo.processInfo.arguments.contains("--ai-ui-test") ||
            ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_MODEL"] == "1"
    }
    #endif

    private func performOpen(accountUserID: String) async throws -> AIAssistantOpenResult {
        try checkLifecycle()
        if initialized {
            return AIAssistantOpenResult(
                settings: settings,
                workspacePath: root!.appendingPathComponent("Workspace", isDirectory: true).path
            )
        }
        guard !configurationInProgress else { throw AIBackendError(message: "模型配置正在准备，请稍后重试") }
        configurationInProgress = true
        defer { configurationInProgress = false }
        if sharedToolEnvironment == nil {
            let environment = try await MainActor.run {
                guard let owner = AIMobileHostToolProvider.shared.appState?.maiChatAccountID, !owner.isEmpty else { return nil as AIMobileSharedToolEnvironment? }
                return try AIMobileSharedToolEnvironmentRegistry.shared.environment(owner: owner)
            }
            if let environment {
                guard maiMobileAgentAttachToolHost(UnsafeMutableRawPointer(bitPattern: address),
                    UnsafeMutableRawPointer(bitPattern: environment.handle)) == 1 else {
                    throw AIBackendError(message: "账号工具环境绑定失败")
                }
                sharedToolEnvironment = environment
            }
        }
        var directory = try AIAssistantWorkspaceLocator.directory(for: accountUserID)
        #if DEBUG && targetEnvironment(simulator)
        let uiTest = usesIsolatedUIWorkspace
        if uiTest {
            directory = FileManager.default.temporaryDirectory.appendingPathComponent(
                "AIAssistantUITest-" + ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID", default: "manual"])
            // The first attempt fails before any database is opened. Retry uses the same isolated root.
            if root == nil && ProcessInfo.processInfo.arguments.contains("--creator-open-fail-once") {
                root = directory
                throw AIBackendError(message: "测试工作区暂不可用")
            }
        }
        #endif
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        root = directory
        capsuleOwner = accountUserID.isEmpty ? "guest" : accountUserID
        let file = directory.appendingPathComponent("settings.json")
        if FileManager.default.fileExists(atPath: file.path) {
            settings = try JSONDecoder().decode(AIModelSettings.self, from: Data(contentsOf: file))
            settings.migrateLegacyCloudSelection()
        }
        // 旧全局 model 不再覆盖任何 session；新/未设置会话统一使用固定默认。
        // 读取旧会话时保留其原型号，只有新建会话使用默认值。
        settings.selectModel("deepseek-flash")
        var key = ""
        #if DEBUG && targetEnvironment(simulator)
        let primaryModelUITest = AIPrimaryModelUITestSupport.isRequested || AIPrimaryModelUITestSupport.isSessionConfigurationRequested
        #else
        let primaryModelUITest = false
        #endif
        if !settings.isLocalModel && !primaryModelUITest {
            // 打开本地 SQLite 不依赖网络。正式云模型按请求从宿主回调读取当前账号的密钥。
            key = storedKey(for: settings.model)
        }
        #if DEBUG && targetEnvironment(simulator)
        if uiTest && !settings.isLocalModel && !AIPrimaryModelUITestSupport.isSessionConfigurationRequested &&
            !ProcessInfo.processInfo.arguments.contains("--hold-model-keys") {
            // 独立验收账号使用配套的本机模型端口，避免把测试调用发送到其他正在运行的 fixture。
            let modelPort = Int(ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_MODEL_PORT"] ?? "18189")
                .flatMap { (1...65535).contains($0) ? $0 : nil } ?? 18189
            settings.baseUrl = "http://127.0.0.1:\(modelPort)"
            settings.model = "test-model"
            settings.policy = "on-request"
            key = "test-key"
        }
        #endif
        try checkLifecycle()
        try configure(settings, key: key)
        #if DEBUG && targetEnvironment(simulator)
        if uiTest && !settings.isLocalModel {
            let state = try requestAgentOperation("snapshot", values: ["session": "", "messageLimit": 0], force: true)
            if state.sessions?.isEmpty != false { _ = try requestAgentOperation("create") }
        }
        #endif
        initialized = true
        return AIAssistantOpenResult(
            settings: settings,
            workspacePath: directory.appendingPathComponent("Workspace", isDirectory: true).path
        )
    }

    private func configure(_ config: AIModelSettings, key: String) throws {
        try checkLifecycle()
        // Swift 只负责应用目录、云端密钥和线协议选择；工具调用规则在共享 C++ 层。
        guard let root else { throw AIBackendError(message: "创作中心尚未准备好") }
        guard AIModelSettings.isValidReasoningEffort(config.effectiveReasoningEffort, for: config.model,
            advertised: config.advertisedReasoningEfforts) else {
            throw AIBackendError(message: "该模型不支持所选思考强度", code: "invalid_input")
        }
        let caBundle = Bundle.main.url(forResource: "cacert", withExtension: "pem",
                                      subdirectory: "MaiAgentCertificates")
        guard caBundle != nil else {
            throw AIBackendError(message: "HTTPS 根证书文件缺失")
        }
        let workspace = root.appendingPathComponent("Workspace", isDirectory: true)
        try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        let appRootPath = AIAssistantPathPolicy.appRoot(workspacePath: workspace.path)
        var routeURLs: [String: Any] = ["glmBaseUrl": AIModelSettings.glmResponsesUrl,
                                        "deepseekBaseUrl": AIModelSettings.deepSeekUrl,
                                        "openrouterBaseUrl": AIModelSettings.openRouterUrl,
                                        "openaiBaseUrl": AIModelSettings.openAiUrl]
        #if DEBUG && targetEnvironment(simulator)
        if AIPrimaryModelUITestSupport.isSessionConfigurationRequested {
            let environment = ProcessInfo.processInfo.environment
            // Never let a simulator model fixture reach a production OpenAI URL.
            let openAIPort = Int(environment["MAICHAT_SESSION_MODELS_OPENAI_PORT"] ?? "") ?? 0
            routeURLs["openaiBaseUrl"] = "http://127.0.0.1:\((1...65535).contains(openAIPort) ? openAIPort : 1)"
            for (provider, field) in [("GLM", "glmBaseUrl"), ("DEEPSEEK", "deepseekBaseUrl"),
                                      ("OPENROUTER", "openrouterBaseUrl")] {
                guard let port = Int(environment["MAICHAT_SESSION_MODELS_" + provider + "_PORT"] ?? ""),
                      (1...65535).contains(port) else { throw AIBackendError(message: "缺少隔离测试端口") }
                routeURLs[field] = "http://127.0.0.1:\(port)"
            }
        }
        #endif
        var nativeConfiguration: [String: Any] = [

                "database": root.appendingPathComponent("sessions.sqlite").path,
                "workspace": workspace.path, "baseUrl": config.baseUrl, "apiKey": key,
            // 仅注册上传能力。首次使用资产时才请求账号授权，打开本机历史不续领令牌。
            "deferAssetServiceAccess": true,
            "scheduleDeviceName": UIDevice.current.userInterfaceIdiom == .pad ? "iPad" : "iPhone",
            "wire": config.effectiveWire,
            "model": config.model, "policy": config.policy, "appRoot": appRootPath,
            "modelProvider": "remote",
            "supportsScreenCapture": aiSupportsWholeDeviceScreenCapture(),
            "reasoningEffort": config.effectiveReasoningEffort,
            "caBundle": caBundle?.path ?? "",
            "temporaryDirectory": FileManager.default.temporaryDirectory.path,
            "cacheDirectory": try FileManager.default.url(for: .cachesDirectory,
                in: .userDomainMask, appropriateFor: nil, create: true).path,
            "rvmModelPath": Bundle.main.url(
                forResource: "rvm_mobilenetv3_fp32", withExtension: "onnx",
                subdirectory: "MaiAgentModels")?.path ?? "",
            "lamaModelPath": Bundle.main.url(
                forResource: "lama_fp32", withExtension: "onnx",
                subdirectory: "MaiAgentModels")?.path ?? ""]
        nativeConfiguration.merge(routeURLs) { _, supplied in supplied }
        _ = try requestAgentOperation("configure", values: nativeConfiguration)
        agentEpoch = UUID().uuidString
    }

    func save(_ config: AIModelSettings) async throws -> AIModelSettings {
        try checkLifecycle()
        guard !configurationInProgress else { throw AIBackendError(message: "模型配置正在准备，请稍后重试") }
        guard ["on-request", "unless-trusted", "never"].contains(config.policy) else {
            throw AIBackendError(message: "请选择受支持的权限模式")
        }
        configurationInProgress = true
        defer { configurationInProgress = false }
        var normalized = settings
        normalized.policy = config.policy
        let previous = settings
        #if DEBUG && targetEnvironment(simulator)
        let testKey = usesIsolatedUIWorkspace && normalized.model == "test-model" &&
            URL(string: normalized.baseUrl)?.host == "127.0.0.1"
        #else
        let testKey = false
        #endif
        let key = testKey ? "test-key" : storedKey(for: normalized.model)
        try configure(normalized, key: key)
        do {
            try checkLifecycle()
            try JSONEncoder().encode(normalized).write(to: root!.appendingPathComponent("settings.json"), options: .atomic)
            settings = normalized
            return normalized
        } catch {
            try? configure(previous, key: testKey ? "test-key" : storedKey(for: previous.model))
            throw error
        }
    }

    func request(_ operation: String, values: [String: String] = [:], force: Bool = false) throws -> AIResponse {
        try requestAgentOperation(operation, values: values.mapValues { $0 as Any }, force: force)
    }

    func snapshot(session: String, limit: Int, force: Bool) throws -> AIResponse {
        try requestAgentOperation("snapshot", values: ["session": session, "messageLimit": limit,
            "includeMessageUpdates": true], force: force)
    }

    func messagesPage(session: String, beforeId: String, limit: Int) throws -> [AIMessage] {
        try requestAgentOperation("messages_page", values: ["session": session, "before": beforeId,
                                            "limit": limit]).messages ?? []
    }

    /// Use the persisted receipt ID, rather than a moving latest-message window.
    func userMessage(session: String, id: String) throws -> AIMessage? {
        guard !id.isEmpty else { return nil }
        return try requestAgentOperation("message", values: ["session": session, "id": id])
            .messages?.first { $0.id == id && $0.role == "user" }
    }

    func remoteSnapshot(session: String, beforeId: String = "", limit: Int,
                        includeMessageUpdates: Bool = false) throws -> AIResponse {
        try requestAgentOperation("remote_snapshot", values: ["session": session,
            "before": beforeId, "limit": limit, "includeMessageUpdates": includeMessageUpdates])
    }

    #if DEBUG && targetEnvironment(simulator)
    func prepareToolDetailUITestBackend() throws -> Data {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test"),
              let sourcePath = ProcessInfo.processInfo.environment["MAICHAT_TOOL_DETAIL_FIXTURE_DIR"],
              sourcePath.hasPrefix("/private/tmp/maichat-remote-tool-details-"),
              let testID = ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"], UUID(uuidString: testID) != nil
        else { throw AIBackendError(message: "缺少自有详情测试目录") }
        let source = URL(fileURLWithPath: sourcePath, isDirectory: true)
        let manifest = try Data(contentsOf: source.appendingPathComponent("fixture.json"))
        guard let metadata = try JSONSerialization.jsonObject(with: manifest) as? [String: Any],
              metadata["marker"] as? String == "owned-tool-detail-fixture-v2",
              let files = metadata["files"] as? [String: String], !files.isEmpty, files.count <= 128,
              files["sessions.sqlite.v16"] != nil else { throw CancellationError() }
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("AIAssistantUITest-" + testID)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        // Normal Core deliberately does not import a legacy SQLite fixture.
        // Copy the bounded owned current-format index AND authoritative journal;
        // verify every byte before publishing the backend root. Never loosen the
        // ordinary store policy or read any host account/history directory.
        var total = 0
        for (relative, expected) in files {
            guard !relative.isEmpty, !(relative as NSString).isAbsolutePath,
                  !relative.split(separator: "/", omittingEmptySubsequences: false).contains(where: { $0.isEmpty || $0 == "." || $0 == ".." })
            else { throw CancellationError() }
            let input = source.appendingPathComponent(relative).standardizedFileURL
            let output = directory.appendingPathComponent(relative).standardizedFileURL
            guard input.path.hasPrefix(source.standardizedFileURL.path + "/"),
                  input.resolvingSymlinksInPath() == input,
                  let info = try? input.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]),
                  info.isRegularFile == true, let size = info.fileSize, size >= 0, size <= 4 * 1024 * 1024,
                  total + size <= 16 * 1024 * 1024 else { throw CancellationError() }
            let data = try Data(contentsOf: input)
            guard data.count == size,
                  SHA256.hash(data: data).map({ String(format: "%02x", $0) }).joined() == expected else { throw CancellationError() }
            total += size
            try FileManager.default.createDirectory(at: output.deletingLastPathComponent(), withIntermediateDirectories: true)
            try data.write(to: output, options: .atomic)
        }
        root = directory
        _ = try requestAgentOperation("configure", values: ["model": "test", "apiKey": "unused-owned-fixture",
            "baseUrl": "http://127.0.0.1:9", "database": directory.appendingPathComponent("sessions.sqlite").path,
            "workspace": directory.appendingPathComponent("Workspace").path])
        initialized = true
        return manifest
    }
    #endif

    func toolDetail(session: String, query: AIRemoteToolDetailQuery) throws -> Data {
        var values = try JSONSerialization.jsonObject(with: JSONEncoder().encode(query)) as? [String: Any] ?? [:]
        // session 来自已鉴权的 envelope，不接受详情参数改写所属会话。
        values["session"] = session
        return try requestAgentData("tool_detail", values: values)
    }

    private func prepareTargetSessionModel(_ session: String) async throws {
        let choice = try requestAgentOperation("get_session", values: ["session": session])
        if AIModelSettings.isRetired(choice.model ?? "") || choice.wire == "local" {
            throw AIBackendError(message: "原模型已停用，请在“更多”中重新选择主模型。")
        }
        // 刚登录时发送可复用进行中的预取。等待后再次验证后端所属账号。
        let model = choice.model ?? settings.model
        #if DEBUG && targetEnvironment(simulator)
        if AIPrimaryModelUITestSupport.isRequested || AIPrimaryModelUITestSupport.isSessionConfigurationRequested {
            try checkLifecycle()
            return
        }
        #endif
        if AIModelSettings.cloudProvider(for: model) != nil && storedKey(for: model).isEmpty {
            try await AICloudCredentialSync.prepareModelKeys(owner: openingAccountID ?? "")
        }
        try checkLifecycle()
    }

    func send(session: String, text: String, images: [AIImportedFile],
              videos: [AIImportedFile], quoteMessageId: String) async throws -> AIResponse {
        try await prepareTargetSessionModel(session)
        return try requestAgentOperation("send", values: [
            "session": session,
            "text": text,
            "quoteMessageId": quoteMessageId,
            "images": images.map { ["path": $0.relativePath, "mimeType": $0.mimeType] },
            "videos": videos.map { ["path": $0.relativePath, "mimeType": $0.mimeType] }
        ])
    }

    func steer(_ request: AISteeringRequest) async throws -> AIResponse {
        try await prepareTargetSessionModel(request.session)
        return try requestAgentOperation("steer", values: [
            "session": request.session, "turnId": request.turnId,
            "requestId": request.requestId, "text": request.text,
            "quoteMessageId": request.quoteMessageId,
            "images": request.images.map { ["path": $0.relativePath, "mimeType": $0.mimeType] },
            "videos": request.videos.map { ["path": $0.relativePath, "mimeType": $0.mimeType] }
        ])
    }

    func enqueue(session: String, requestID: String, text: String, images: [AIImportedFile],
                 videos: [AIImportedFile], quoteMessageId: String) async throws -> AIResponse {
        try await prepareTargetSessionModel(session)
        return try requestAgentOperation("enqueue", values: [
            "session": session, "requestId": requestID, "text": text, "quoteMessageId": quoteMessageId,
            "images": images.map { ["path": $0.relativePath, "mimeType": $0.mimeType] },
            "videos": videos.map { ["path": $0.relativePath, "mimeType": $0.mimeType] }])
    }

    func pinInputFile(_ file: AIImportedFile, requestID: String, attachmentID: String) throws -> AIImportedFile {
        let result = try requestAgentOperation("pin_input_file", values: [
            "path": file.relativePath, "requestId": requestID, "attachmentId": attachmentID])
        guard let path = result.path else { throw AIBackendError(message: "无法保存会话附件") }
        return AIImportedFile(relativePath: path, mimeType: file.mimeType, isImage: file.isImage)
    }

    func importDocument(_ source: URL) throws -> AIImportedFile {
        guard let root else { throw AIBackendError(message: "创作中心尚未准备好") }
        return try Self.importDocument(source, into: root.appendingPathComponent("Workspace"))
    }

    // Import into the captured account workspace, independent of a later selection.
    nonisolated static func importDocument(_ source: URL, into workspace: URL) throws -> AIImportedFile {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let values = try source.resourceValues(forKeys: [.fileSizeKey, .contentTypeKey])
        let contentType = values.contentType
            ?? UTType(filenameExtension: source.pathExtension)
        let isImage = contentType?.conforms(to: .image) == true
        let size = values.fileSize ?? 0
        let maximumSize = isImage ? 20 * 1024 * 1024 : 5 * 1024 * 1024
        guard size <= maximumSize else {
            throw AIBackendError(
                message: isImage ? "请选择不超过 20 MB 的图片" : "请选择不超过 5 MB 的文本文件"
            )
        }
        var data = try Data(contentsOf: source)
        guard isImage || String(data: data, encoding: .utf8) != nil else {
            throw AIBackendError(message: "目前支持 UTF-8 文本、代码文件和图片")
        }
        var storedName = source.lastPathComponent
        var mimeType = contentType?.preferredMIMEType ?? (isImage ? "image/jpeg" : "text/plain")
        let supportedImageTypes = ["image/jpeg", "image/png", "image/webp", "image/gif"]
        if isImage, !supportedImageTypes.contains(mimeType) {
            guard let image = UIImage(data: data),
                  let jpeg = image.jpegData(compressionQuality: 0.92)
            else { throw AIBackendError(message: "图片格式无法转换") }
            data = jpeg
            storedName = source.deletingPathExtension().lastPathComponent + ".jpg"
            mimeType = "image/jpeg"
        }
        guard data.count <= maximumSize else {
            throw AIBackendError(message: "转换后的图片超过 20 MB")
        }
        let name = UUID().uuidString.prefix(8) + "-" + storedName
        let target = workspace.appendingPathComponent(String(name))
        try data.write(to: target, options: .atomic)
        return AIImportedFile(
            relativePath: String(name),
            mimeType: mimeType,
            isImage: isImage
        )
    }

    func importVideo(_ source: URL) throws -> AIImportedFile {
        guard let root else { throw AIBackendError(message: "创作中心尚未准备好") }
        return try Self.importVideo(source, into: root.appendingPathComponent("Workspace"))
    }

    // Import into the captured account workspace, independent of a later selection.
    nonisolated static func importVideo(_ source: URL, into workspace: URL) throws -> AIImportedFile {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let values = try source.resourceValues(forKeys: [.fileSizeKey, .contentTypeKey])
        let type = values.contentType ?? UTType(filenameExtension: source.pathExtension)
        guard type?.conforms(to: .movie) == true else {
            throw AIBackendError(message: "所选文件不是可用的视频")
        }
        let size = values.fileSize ?? 0
        guard size > 0, size <= 1024 * 1024 * 1024 else {
            throw AIBackendError(message: "请选择不超过 1 GB 的视频")
        }
        let name = UUID().uuidString.prefix(8) + "-" + source.lastPathComponent
        let target = workspace.appendingPathComponent(String(name))
        do {
            try FileManager.default.copyItem(at: source, to: target)
        } catch {
            try? FileManager.default.removeItem(at: target)
            throw error
        }
        return AIImportedFile(
            relativePath: String(name),
            mimeType: type?.preferredMIMEType ?? "video/quicktime",
            isImage: false
        )
    }

    func importSessionFile(_ source: URL, displayName: String? = nil)
        async throws -> AIImportedFile {
        guard let root else { throw AIBackendError(message: "创作中心尚未准备好") }
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let name = displayName ?? source.lastPathComponent
        var info = MaiCloudDriveMediaInfo()
        guard name.withCString({ mai_session_attachment_media_info($0, &info) != 0 }),
              let size = try source.resourceValues(forKeys: [.fileSizeKey]).fileSize,
              size > 0, UInt64(size) <= info.max_size_bytes else {
            throw AIBackendError(message: "会话附件格式或大小无效")
        }
        let relative = String(UUID().uuidString.prefix(8)) + "-" + name
        let target = root.appendingPathComponent("Workspace", isDirectory: true)
            .appendingPathComponent(relative)
        try await RemoteIMBackgroundWork.file {
            do { try FileManager.default.copyItem(at: source, to: target) }
            catch {
                try? FileManager.default.removeItem(at: target)
                throw error
            }
        }
        let mime = String(cString: info.content_type_utf8)
        return AIImportedFile(relativePath: relative, mimeType: mime,
                              isImage: mime.hasPrefix("image/"))
    }
}

@MainActor
final class AIAssistantModel: ObservableObject {
    static var shared = AIAssistantModel()
    // MaiIM resolves "history" in the viewer's SQLite replica. Network
    // publication limits do not constrain this local page or its cursor.
    private static let recentMessageCount = ConversationHistoryWindow.pageSize
    private static let lifecycleSessionID = "session_lifecycle"

    static func resetForAccountSwitch() {
        shared.submissionGeneration &+= 1
        shared.outgoingPump?.stop()
        let pending = Array(shared.pendingAttachments.values).flatMap { $0 } +
            shared.remoteFilesByCommandID.values.flatMap { $0.files }
        shared.discardImportedFiles(pending)
        Task { @MainActor in await AIMobileScreenCapture.shared.stop() }
        AIMobileLocalMediaRequests.shared.deactivate()
        shared.disappear()
        shared.stopRemoteSync()
        shared.initialPreparation?.cancel()
        shared.appearingTask?.cancel()
        shared.hostStartup?.cancel()
        shared.transientErrorTask?.cancel()
        shared.clearQuestionConversationState()
        shared = AIAssistantModel()
    }

    /// 删除账号专用屏障；普通换号只 stop，不撤销旧账号已经接受的持久收据。
    /// 必须 await 此方法后才移除工作区，防迟到 ACK/附件准备重建已删除账号目录。
    static func invalidateOutgoingForDeletedAccount() async {
        let model = shared
        model.outgoingPermanentlyInvalidated = true
        model.remoteImageFiles.removeAll()
        model.clearSentAttachmentURLs()
        await model.remoteImageCache.invalidate(accountID: model.screenFrameCurrentAccountID)
        model.clearQuestionConversationState()
        model.outgoingPump?.stop()
        // actor 屏障覆盖正在等待模型文件/凭据的 open/save；删除目录后不能迟到重建。
        await model.backend.invalidatePermanently()
        for pending in model.remoteSteeringConfirmations.values {
            pending.continuation.resume(throwing: AIBackendError(message: "账号已删除", definitive: false))
        }
        model.remoteSteeringConfirmations.removeAll()
        await model.outgoingQueue?.invalidatePermanently()
        await model.outgoingPump?.invalidateAndWait()
        await model.outgoingIntakeTask?.value
        for cleanup in Array(model.outgoingCleanupTasks.values) { await cleanup.value }
    }
    @Published var sessions: [AISession] = []
    @Published private(set) var remoteSessions: [AIRemoteSession] = []
    @Published private(set) var remoteDevices: [AIRemoteDevice] = []
    @Published private(set) var remoteSessionMutationInProgress = false
    @Published private(set) var selectedRemote: AIRemoteSession? {
        didSet {
            if let previous = oldValue, selectedRemote == nil {
                Task { await remoteTransport.watch(previous, visible: false) }
            }
            if oldValue?.id != selectedRemote?.id || oldValue?.loginSessionID != selectedRemote?.loginSessionID {
                pendingConnectorCommands.removeAll()
                if !connectorRows.isEmpty { connectorRows.removeAll() }
                modelRetry = nil
            } else if oldValue?.turnId != selectedRemote?.turnId { modelRetry = nil }
        }
    }
    @Published var messages: [AIMessage] = []
    @Published private(set) var questionMessages: [AIMessage] = []
    // Native 点取窗口外仍在更新的旧 assistant；它们不改变根页的 oldest/before。
    @Published private var updatedRootMessages: [AIMessage] = []
    @Published var permissions: [AIPermission] = []
    @Published var questions: [AIQuestion] = []
    @Published var selected = "" {
        didSet { if oldValue != selected { modelRetry = nil } }
    }
    @Published private(set) var modelRetry: ConversationRetryStatus?
    @Published var settings = AIModelSettings()
    private var sessionDefaultReasoningEffort = "high"
    @Published private(set) var changingModelSource = false
    @Published private(set) var actualModelID = ""
    @Published private(set) var actualWire = ""
    @Published private(set) var actualGPUSelected = false
    @Published private(set) var actualGPUModelBytes: UInt64 = 0
    @Published private(set) var actualGPUBackend = ""
    @Published private(set) var actualBackendHasError = false
    @Published var configured = false
    @Published var error = ""
    @Published private(set) var remoteRestoreText = ""
    @Published private(set) var remoteRestoreGeneration = 0
    @Published var ready = false
    @Published var historyLoaded = false
    @Published private(set) var firstPageError = ""
    @Published private(set) var hasOlderMessages = false
    @Published private var historyWindow = ConversationHistoryWindow()
    private var visibleMessageLimit: Int {
        if messages.count <= historyWindow.limit { return messages.count }
        return historyWindow.measure(messages, grouping: { $0.historyGroup }).records
    }
    @Published var isSubmitting = false
    @Published private(set) var remoteUploadStatus = ""
    @Published private(set) var isCreatingConversation = false
    @Published var scrollRequest = 0
    @Published private(set) var workspacePath = ""
    @Published var previewImage: AIImagePreview?
    @Published var quotedMessage: AIMessage?
    var drafts: [String: String] = [:]
    @Published private(set) var pendingAttachments: [String: [AIImportedFile]] = [:]
    @Published private(set) var outgoingEntries: [AIOutgoingMessageQueueEntry] = []
    @Published private var outgoingRetryAttempts: [UUID: Int] = [:]
    // 只保留工作区文件的引用。上传后的回显使用账号、房间和服务端附件 ID 匹配，
    // 避免把远端的同名文件误当本机文件，或在换成正式消息时重新下载。
    private var outgoingFileURLs: [String: URL] = [:]
    private struct SentAttachment: Hashable {
        let account: String
        let slot: String
        let login: String
        let session: String
        let id: String
    }
    private var sentAttachmentURLs: [SentAttachment: URL] = [:]
    private var sentAttachmentOrder: [SentAttachment] = []
    private var outgoingQueue: AIOutgoingMessageQueue?
    private(set) var outgoingPump: AIOutgoingMessagePump?
    private var outgoingPermanentlyInvalidated = false
    private var outgoingCleanupTasks: [UUID: Task<Void, Never>] = [:]
    private var outgoingCurrentEpoch = ""
    private var outgoingQueueIdentity = ""
    private var outgoingDeliveryCount = 0
    private var outgoingProtectedPaths: Set<String> = []
    private var outgoingProtectedReferenceIDs: Set<String> = []
    private var outgoingPreparedPins: [UUID: [AIMobileScreenArchiveReference]] = [:]
    private var outgoingIntakeProtection: [String: Int] = [:]
    private struct OutgoingIntake {
        let id: UUID
        let account: String
        let workspace: String
        let session: String
        let remote: AIRemoteSession?
        let emptyToken: UUID
        let text: String
        let quote: String
        let files: [AIImportedFile]
        let questionID: String?
        let question: AIQuestion?
        let result: AsyncStream<Bool>.Continuation
    }
    private var outgoingIntakes: [OutgoingIntake] = []
    // MainActor 上同步保留首次回答的归属，连续点击不会把两条草稿抢投同一个问题。
    private var questionAnswerReservations: [String: UUID] = [:]
    private var questionAnswerReservationOrder: [String] = []
    private struct AcceptedQuestionAnswer {
        let owner: AIOutgoingMessageQueueOwner
        let question: AIQuestion
        let text: String
    }
    // Owner ACK 可能早于工具结果的下一次快照；只保留显示回声，不写入 Core 消息历史。
    @Published private var acceptedQuestionAnswers: [UUID: AcceptedQuestionAnswer] = [:]
    private var acceptedQuestionAnswerOrder: [UUID] = []
    private var outgoingIntakeTask: Task<Void, Never>?
    // Once submitted to the native sender, the token can also protect a
    // persisted user message. A draft cleanup must not release that history.
    private var screenFrameHistoryPins: [String: String] = [:]
    private var screenFrameSubmissionPins: Set<String> = []
    @Published private(set) var screenFrameImportRevision = 0
    private var screenFrameImports: [AIScreenFrameImportBinding] = []
    // A warning must survive even when no readable batch can create a binding.
    // The full snapshot keeps account, workspace, source and original draft separate.
    private var unavailableFrameBatches: [AIScreenFrameImportSnapshot: Int] = [:]
    private(set) var firstMessageSessionID = ""
    private var emptyDraftToken = UUID()
    private var createdEmptyDraftSessions: [UUID: String] = [:]
    private var deletedDraftSessions: Set<String> = []
    private let backend = AIAssistantBackend()
    private let remoteTransport = AIRemoteSessionTransport()
    private let remoteImageCache = AIRemoteImageCache()
    @Published private var remoteImageFiles: [String: URL] = [:]
    private var poll: Task<Void, Never>?
    private var remotePoll: Task<Void, Never>?
    private var initiallyPublishedSessions: Set<String> = []
    private var publishedRemoteMessageDigests: [String: String] = [:]
    private var publishedRemoteStateDigests: [String: String] = [:]
    private var pendingRemotePushSessions: Set<String> = []
    private var remotePublishRoots: [String: String] = [:]
    private var remotePushTask: Task<Void, Never>?
    private var remoteCommandsInProgress: Set<String> = []
    @Published private(set) var pendingRemoteSelection: AIRemoteSession?
    @Published private(set) var pendingNotificationRoom: String?
    private var notificationTimeout: Task<Void, Never>?
    private var pendingRemoteSelectionStarted = Date.distantPast
    private var remoteTransfers: [String: AIRemoteTransfer] = [:]
    private var pendingRemoteCommands: [String: Date] = [:]
    // 同步端不会把命令写入模型历史。只在当前会话呈现有界的命令及回执。
    @Published private var connectorRows: [AIMessage] = []
    private var pendingConnectorCommands: [String: AIConnectorCommand] = [:]
    private var ownerCommandQueues: [String: [AIRemoteSessionTransport.Envelope]] = [:]
    private var ownerCommandIDs: Set<String> = []
    private var ownerCommandTasks: [String: Task<Void, Never>] = [:]
    private var attachmentRemoteCommands: Set<String> = []
    private var remoteRetryIDByFingerprint: [String: String] = [:]
    private var remoteFingerprintByCommandID: [String: String] = [:]
    private var remoteDraftByCommandID: [String: String] = [:]
    private var remoteOptimisticByCommandID: [String: String] = [:]
    private var remoteResultByCommandID: [String: Bool] = [:]
    private var latestModelCommandByRemote: [String: String] = [:]
    private var remoteConfigurationConnectionSequence = 0
    private struct PendingModelChoice {
        let owner: AIRemoteSession
        let action: String
        let model: String?
        let reasoningEffort: String?
        let generation: Int
        let account: String
    }
    private var pendingRenameOwners: [String: AIRemoteSession] = [:]
    private var pendingModelOwners: [String: PendingModelChoice] = [:]
    @Published private(set) var remoteToolDetails: [String: AIRemoteToolDetailsState] = [:]
    private struct PendingToolDetail {
        let owner: AIRemoteImageOwner
        let generation: Int
        let cacheKey: String
        let epoch: UUID
        let query: AIRemoteToolDetailQuery
        let tool: String?
        let callID: String?
        let state: String?
        let continuation: CheckedContinuation<AIRemoteToolDetailPage, Error>
        var timeout: Task<Void, Never>?
    }
    private var pendingToolDetails: [String: PendingToolDetail] = [:]
    // 只排队当前设备会话的原始消息/片段 ID，不复制长输出。展开、刷新和同步共用详情缓存。
    private struct ToolPreviewRead: Equatable {
        let owner: AIRemoteImageOwner
        let generation: Int
        let messageID: String
        let partID: String
        let identity: String
    }
    private var toolPreviewQueue: [ToolPreviewRead] = []
    private var toolPreviewReads: [UUID: (read: ToolPreviewRead, task: Task<Void, Never>)] = [:]
    private struct PendingSessionTaskOperation {
        let fence: AISessionTaskAttemptFence
        let request: AISessionTaskRequest
        let requesterLogin: String
        let continuation: CheckedContinuation<AISessionTaskResponse, Error>
        var timeout: Task<Void, Never>?
    }
    private var pendingSessionTaskOperations: [String: PendingSessionTaskOperation] = [:]
    private var sessionTaskPayloadByID: [String: Data] = [:]
    private var sessionTaskPayloadOrder: [String] = []

    private var nextToolDetailCacheOrder: UInt64 = 0
    private var remoteFilesByCommandID: [String: (key: String, files: [AIImportedFile])] = [:]
    private var remoteDeliveryPendingIDs: Set<String> = []
    private struct PendingLifecycle {
        let deviceSlot: String
        let loginSessionID: String
        let continuation: CheckedContinuation<String, Error>
    }
    private var pendingLifecycle: [String: PendingLifecycle] = [:]
    private var lifecycleRetryIDs: [String: String] = [:]
    private var lastRemotePresence = Date.distantPast
    private var transientErrorTask: Task<Void, Never>?
    private var lastBackendError = ""
    @Published private var initialPreparation: Task<Void, Never>?
    private var hostStartup: Task<Void, Never>?
    private var appearingTask: Task<Void, Never>?
    private var pendingInitialPage: (session: String, newestID: String)?
    private var loadingOlderOwner: String?
    private var selectionGeneration = 0 {
        didSet {
            cancelSessionTaskOperations()
            discardHistoryPreparation()
        }
    }
    private var submissionGeneration = 0 { didSet { cancelSessionTaskOperations() } }
    private struct RemoteSteeringConfirmation {
        // Retries share a message identity. A timer belongs to just one attempt.
        let attempt: UUID
        let remote: AIRemoteSession
        let questionID: String?
        let control: String?
        let target: String?
        let continuation: CheckedContinuation<String, Error>
    }
    private var remoteSteeringConfirmations: [String: RemoteSteeringConfirmation] = [:]
    // Re-delivery must resolve to the same local paths, not newly imported copies.
    private struct RemoteSteeringImport {
        var identity: AISteeringImportCacheIdentity
        let references: [String]
        let files: [AIImportedFile]
        let names: [String]
        let kinds: [String]
        let mimeTypes: [String]
    }
    private var remoteSteeringImports: [String: RemoteSteeringImport] = [:]
    private var remoteSteeringImportRevision: UInt64 = 0
    private var remoteSteeringImportOrder: UInt64 = 0
    private var remoteSteeringAcceptedOrder: UInt64 = 0
    var composerSubmissionIdentity: String {
        [screenFrameCurrentAccountID, String(submissionGeneration), String(selectionGeneration),
         workspacePath].joined(separator: "\u{1f}")
    }
    private var visible = false
    private var pageActive = true
    @Published private(set) var messagePresentationPageGeneration: UInt64 = 0
    var messagePresentationPageIsActive: Bool { pageActive }
    private var composerTyping = false
    var busy: Bool {
        if let selectedRemote {
            return remoteSessions.first {
                $0.id == selectedRemote.id &&
                $0.loginSessionID == selectedRemote.loginSessionID
            }?.busy == true
        }
        return sessions.first { $0.id == selected }?.busy == true
    }
    var hasEmptyDraft: Bool {
        !attachments(for: "").isEmpty ||
            !(drafts[""] ?? "").trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }
    var visibleMessages: [AIMessage] { visibleMessages(separatingAt: []) }

    func visibleMessages(separatingAt pendingTimes: [Int64]) -> [AIMessage] {
        // 投影只进入显示层；分页、oldest/before 与历史数量继续只使用根会话 messages。
        var root = historyWindow.page(messages, grouping: { $0.historyGroup })
        let rootIDs = Set(root.map(\.id))
        let cutoff = root.first?.created ?? 0
        for updated in updatedRootMessages where !rootIDs.contains(updated.id) {
            let recent = updated.parts.filter {
                ($0.created.flatMap { $0 > 0 ? $0 : nil } ?? Self.coreIdTime($0.id) ?? updated.created) >= cutoff ||
                    $0.questionText != nil
            }
            guard !recent.isEmpty else { continue }
            root.append(AIMessage(id: updated.id, role: updated.role, created: updated.created,
                completed: updated.completed, active: updated.active, parts: recent,
                sessionId: updated.sessionId, questionProjection: updated.questionProjection, turnId: updated.turnId, sourceParts: updated.parts))
        }
        let echoQuestions = currentAcceptedQuestionAnswers.map(\.question)
        let displayQuestions = questions + echoQuestions.filter { echo in !questions.contains { $0.id == echo.id } }
        let pendingPartIDs = Set(displayQuestions.compactMap(\.partId))
        let rootParts = Set(root.flatMap { $0.parts.map(\.id) })
        let oldest = root.first?.created
        var result = root
        for projection in questionMessages {
            guard !result.contains(where: { $0.id == projection.id }) else { continue }
            let parts = projection.parts.filter { part in
                guard part.questionText != nil && !rootParts.contains(part.id) else { return false }
                let created = part.created.flatMap { $0 > 0 ? $0 : nil } ?? Self.coreIdTime(part.id) ?? projection.created
                return (oldest.map { created >= $0 } ?? true) || pendingPartIDs.contains(part.id)
            }
            guard !parts.isEmpty else { continue }
            result.append(AIMessage(id: projection.id, role: "assistant", created: projection.created,
                completed: projection.completed, active: projection.active, parts: parts,
                sessionId: projection.sessionId, questionProjection: true))
        }
        let shownParts = Set(result.flatMap { $0.parts.map(\.id) })
        for question in displayQuestions {
            // 旧远端或窗口之外的等待问题仍显示为普通文本；完整投影到达后由原 part ID 去重。
            if let part = question.partId, shownParts.contains(part) { continue }
            guard let input = try? JSONSerialization.data(withJSONObject: [
                "question": question.question, "options": question.options]),
                  let text = String(data: input, encoding: .utf8) else { continue }
            let part = AIPart(id: question.partId ?? "question-part-" + question.id, kind: "tool",
                tool: "question", input: text, state: "running")
            if question.partId == nil, result.contains(where: { $0.parts.contains { $0.questionText == part.questionText } }) {
                continue
            }
            result.append(AIMessage(id: "question-pending-" + question.id, role: "assistant",
                created: question.asked ?? result.last?.created ?? 0, completed: 0, active: true,
                parts: [part], sessionId: question.sessionId, questionProjection: true))
        }
        if !connectorRows.isEmpty { result.append(contentsOf: connectorRows) }
        return Self.questionDisplayTimeline(result, separatingAt: pendingTimes)
    }

    /// Assistant 消息会跨多个工具周期继续追加片段；按真实片段时刻合流，不能用它最初的消息时刻
    /// 把后续进展排到子任务提问之前。问题与其 answer 仍由同一个原片段渲染，始终相邻。
    nonisolated private static func coreIdTime(_ id: String) -> Int64? {
        guard id.hasPrefix("prt_") || id.hasPrefix("msg_"), id.utf8.count >= 14 else { return nil }
        let alphabet = Array("0123456789ABCDEFGHJKMNPQRSTVWXYZ".utf8)
        var time: Int64 = 0
        for character in id.utf8.dropFirst(4).prefix(10) {
            guard let index = alphabet.firstIndex(of: character) else { return nil }
            time = time * 32 + Int64(index)
        }
        return time
    }

    nonisolated static func questionDisplayTimeline(_ source: [AIMessage], separatingAt pendingTimes: [Int64] = []) -> [AIMessage] {
        struct Unit {
            let message: AIMessage
            let parts: [AIPart]
            let time: Int64
            let order: String
        }
        var units: [Unit] = []
        for message in source {
            let parts = message.parts.filter { $0.kind != "reasoning" }
            if message.role == "user" || parts.isEmpty {
                units.append(Unit(message: message, parts: parts, time: message.created,
                    order: coreIdTime(message.id) == nil ? message.id : String(message.id.dropFirst(4))))
                continue
            }
            var previous = message.created
            for (index, part) in parts.enumerated() {
                let idTime = coreIdTime(part.id)
                let actual = part.created.flatMap { $0 > 0 ? $0 : nil } ?? idTime ?? message.created
                previous = max(previous, actual)
                units.append(Unit(message: message, parts: [part], time: previous,
                    order: idTime == nil ? message.id + String(format: ":%06d", index)
                                                  : String(part.id.dropFirst(4))))
            }
        }
        units.sort { $0.time == $1.time ? $0.order < $1.order : $0.time < $1.time }
        var displayed: [AIMessage] = []
        var counts: [String: Int] = [:]
        // 先排好所有片段，再一次性收集相邻的同源片段。长回复若每步都用
        // last.parts + unit.parts，会在翻页重算整条时间线时反复复制整个前缀。
        var cursor = 0
        // Merge boundaries use original send times, never retry times. Do
        // not merge a tool run or a streaming answer across an outbox row.
        var boundary = 0
        while cursor < units.count {
            let firstTime = units[cursor].time
            while boundary < pendingTimes.count && pendingTimes[boundary] < firstTime { boundary += 1 }
            let first = units[cursor].message
            var parts = units[cursor].parts
            var completed = first.completed
            var active = first.active
            var atomic = false
            var sourceParts = first.sourceParts
            cursor += 1
            while first.role != "user", cursor < units.count {
                let next = units[cursor]
                if boundary < pendingTimes.count && pendingTimes[boundary] < next.time { break }
                // Only adjacent standalone tools from the same turn may share
                // a row. Keep their own IDs for receipts and detail requests.
                if let key = first.historyGroup, key == next.message.historyGroup {
                    completed = next.message.completed
                    active = active || next.message.active
                    atomic = true
                    sourceParts = nil
                } else if next.message.id == first.id {
                    sourceParts = sourceParts ?? next.message.sourceParts
                } else {
                    break
                }
                parts.append(contentsOf: next.parts)
                cursor += 1
            }
            displayed.append(AIMessage(id: first.id, role: first.role, created: first.created,
                completed: completed, active: active, parts: parts, sessionId: first.sessionId,
                questionProjection: atomic ? nil : first.questionProjection, turnId: first.turnId,
                isAtomicToolRun: atomic, displayTime: firstTime == first.created ? nil : firstTime,
                sourceParts: sourceParts))
            counts[first.id, default: 0] += 1
        }
        var remaining = counts
        var seen = Set<String>()
        let originals = Dictionary(source.map { ($0.id, $0) }, uniquingKeysWith: { first, _ in first })
        for index in displayed.indices {
            let id = displayed[index].id
            remaining[id, default: 1] -= 1
            displayed[index].isLastDisplayFragment = remaining[id] == 0
            if !seen.insert(id).inserted {
                displayed[index].displayId = id + ":segment:" + (displayed[index].parts.first?.id ?? "empty")
            }
            if (counts[id] ?? 0) > 1, let original = originals[id] {
                // Earlier fragments depend only on media ownership, not on text still streaming later.
                let fullSource = original.sourceParts ?? original.parts
                displayed[index].sourceParts = displayed[index].isLastDisplayFragment ? fullSource
                    : fullSource.filter { $0.kind == "image" || $0.kind == "video" || $0.kind == "tool" }
            }
        }
        return displayed
    }

    private var currentAcceptedQuestionAnswers: [AcceptedQuestionAnswer] {
        let conversation = outgoingConversationID(session: selected, remote: selectedRemote)
        return acceptedQuestionAnswers.values.filter {
            $0.owner.accountID == screenFrameCurrentAccountID && $0.owner.conversationID == conversation
        }
    }

    func questionAnswerEchoes(for message: AIMessage) -> [String: String] {
        let parts = Set(message.parts.map(\.id))
        return Dictionary(currentAcceptedQuestionAnswers.compactMap { echo in
            let part = echo.question.partId ?? "question-part-" + echo.question.id
            // A pending-only question uses a synthetic display row until its
            // source message arrives. This exception is display-only: canonical
            // retirement still requires the captured real message/part identity.
            let pendingProjection = message.questionProjection == true &&
                message.id == "question-pending-" + echo.question.id &&
                message.sessionId == echo.question.sessionId
            let sameMessage = pendingProjection || (echo.question.messageId.map { $0 == message.id } ?? true)
            let sameSession = echo.question.sessionId.flatMap { expected in
                message.sessionId.map { $0 == expected }
            } ?? true
            return sameMessage && sameSession && parts.contains(part) ? (part, echo.text) : nil
        }, uniquingKeysWith: { _, newest in newest })
    }

    private func reconcileQuestionAnswerEchoes() {
        guard !acceptedQuestionAnswers.isEmpty else { return }
        let conversation = outgoingConversationID(session: selected, remote: selectedRemote)
        let retained = acceptedQuestionAnswers.filter { _, echo in
            echo.owner.accountID != screenFrameCurrentAccountID || echo.owner.conversationID != conversation ||
                !hasCanonicalQuestionAnswer(echo.question)
        }
        if retained.count != acceptedQuestionAnswers.count { acceptedQuestionAnswers = retained }
    }

    private func clearQuestionConversationState() {
        questionAnswerReservations.removeAll()
        questionAnswerReservationOrder.removeAll()
        acceptedQuestionAnswers.removeAll()
        acceptedQuestionAnswerOrder.removeAll()
        updatedRootMessages.removeAll()
    }
    var hasOlderVisibleMessages: Bool {
        messages.count > visibleMessageLimit || hasOlderMessages
    }

    #if DEBUG
    // DebugSupport 通过这一小型边界设置隔离状态，正式状态的 setter 继续保持私有。
    let uiTestSupport = AIAssistantModelUITestSupport()
    #if targetEnvironment(simulator)
    // Hold the same preparation task that account startup normally starts.
    // The isolated simulator supplies its own history, without account I/O.
    func holdCreatorFirstPageForUITest() {
        ready = false
        historyLoaded = false
        initialPreparation = Task { @MainActor [weak self] in
            for _ in 0..<300 {
                guard !Task.isCancelled, self?.historyLoaded == false else { return }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
    }

    func publishSessionModelUITestState(_ data: Data) async throws {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") else { return }
        let state = try JSONDecoder().decode(AIResponse.self, from: data)
        try await publishLocalPage(state, sessionID: state.session ?? "")
    }

    func reconnectSessionModelUITestPeer() async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") else { return }
        await remoteConfigurationConnectionChanged(connected: false)
        await remoteConfigurationConnectionChanged(connected: true)
    }

    func deliverSessionModelUITestHistory(_ data: Data, owner: AIRemoteSession, older: Bool) {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") else { return }
        applyRemoteHistory(data, source: owner, older: older)
    }

    /// Feeds an owned fake peer's receipt through the exact production tuple/ACK decoder.
    func deliverSessionModelUITestReceipt(owner: AIRemoteSession, id: String, result: [String: Any]) async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") ||
              ProcessInfo.processInfo.arguments.contains("--ai-question-remote-echo-ui-test") else { return }
        if owner.controlsVersion == 1, let question = result["question_id"] as? String {
            let row: [String: Any] = ["request_id": id, "state": "applied",
                "result": ["ok": true, "action": "answer", "question_id": question, "target_id": question]]
            if let bytes = try? JSONSerialization.data(withJSONObject: row),
               let receipt = try? JSONDecoder().decode(AIRemoteSessionTransport.InputReceipt.self, from: bytes) {
                acceptInputReceipt(receipt, for: id, owner: owner)
            }
            return
        }
        let payload: [String: Any] = ["type": "command_result", "command_id": id, "result": result]
        let value: [String: Any] = ["id": 1, "kind": "event", "session_id": owner.sessionID,
            "client_message_id": id, "from_slot": owner.deviceSlot,
            "from_login_session_id": owner.loginSessionID, "payload": payload]
        guard let data = try? JSONSerialization.data(withJSONObject: value),
              let envelope = try? JSONDecoder().decode(AIRemoteSessionTransport.Envelope.self, from: data),
              let content = try? JSONSerialization.data(withJSONObject: payload) else { return }
        await applyRemotePayload(content, envelope: envelope)
    }

    func deliverToolDetailUITestReceipt(owner: AIRemoteSession, id: String, result: [String: Any],
                                       outerRequestID: String? = nil) async {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { return }
        var payload: [String: Any] = ["type": "command_result", "command_id": id, "result": result]
        // 回放 MaiSessionActions::result 发往 iOS 的事件。详情请求 ID 和回调 ID 独立。
        var value: [String: Any] = ["id": 0, "kind": "event", "session_id": owner.sessionID,
            "client_message_id": id, "from_slot": owner.deviceSlot,
            "from_login_session_id": owner.loginSessionID]
        if let epoch = owner.invokeEpoch {
            value["invoke_epoch"] = epoch
            payload["request_id"] = result["requestId"]
        }
        if let outerRequestID { payload["request_id"] = outerRequestID }
        value["payload"] = payload
        guard let data = try? JSONSerialization.data(withJSONObject: value),
              var envelope = try? JSONDecoder().decode(AIRemoteSessionTransport.Envelope.self, from: data),
              let content = try? JSONSerialization.data(withJSONObject: payload) else { return }
        if owner.invokeEpoch != nil {
            envelope.inlineResult = content
            await handleRemoteEnvelope(envelope)
        } else {
            await applyRemotePayload(content, envelope: envelope)
        }
    }

    func readToolDetailUITestOwner(session: String, payload: [String: Any]) async throws -> [String: Any] {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { throw CancellationError() }
        var value = payload; value["action"] = "get_tool_detail"
        let decoded = try JSONDecoder().decode(AIRemoteSessionTransport.Payload.self,
            from: JSONSerialization.data(withJSONObject: value))
        return await toolDetailReadResult(decoded, session: session)
    }

    func checkToolDetailUITestCapacity(_ peer: AIRemoteSession) async throws -> Bool {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { return false }
        resetToolDetailUITestCache()
        let parts: [[String: Any]] = (0..<65).map { ["id": "prt_capacity_" + String($0), "kind": "tool",
            "tool": "owned_recorded_tool", "state": "running", "detailsAvailable": true,
            "detailRevision": String(repeating: "0", count: 64)] }
        let data = try JSONSerialization.data(withJSONObject: ["ok": true, "messages": [["id": "msg_capacity",
            "role": "assistant", "created": 1, "completed": 0, "active": true, "parts": parts]]])
        applyUITestMutation(.remoteImagePage(data, peer))
        guard let owner = remoteImageOwner, let message = messages.first else { return false }
        let before = uiTestSupport.toolDetailCommandCount
        var tasks: [Task<Void, Never>] = []
        for (index, part) in message.parts.enumerated() {
            tasks.append(Task { await self.loadRemoteToolDetails(owner: owner, messageID: message.id, part: part) })
            for _ in 0..<50 {
                if uiTestSupport.toolDetailCommandCount > before + index { break }
                try await Task.sleep(for: .milliseconds(2))
            }
        }
        let count = remoteToolDetails.count
        let dispatched = uiTestSupport.toolDetailCommandCount - before
        uiTestSupport.toolDetailCapacityObservation = "cache=\(count),requests=\(dispatched)"
        for task in tasks { task.cancel() }
        cancelAllToolDetailRequests()
        for task in tasks { await task.value }
        resetToolDetailUITestCache()
        return count <= 64 && dispatched == 65
    }

    func toolDetailUITestDiagnostic(owner: AIRemoteImageOwner, messageID: String, part: AIPart) -> String {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { return "" }
        let fields = remoteToolDetails[toolDetailKey(owner, messageID: messageID, partID: part.id)]?.fields
        let errors = fields?.map { $0.key.rawValue + ":" + ($0.value.error ?? ($0.value.loading ? "loading" : "idle")) }.sorted().joined(separator: ",") ?? "no-cache"
        return "scope=\(isCurrentToolDetailOwner(owner)),part=\(isCurrentToolDetailPart(messageID: messageID, part: part)),requests=\(uiTestSupport.toolDetailCommandCount),fields=\(errors)"
    }

    func resetToolDetailUITestCache() {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { return }
        cancelAllToolDetailRequests(); remoteToolDetails.removeAll()
    }

    func prepareToolDetailUITestBackend() async throws -> Data {
        guard ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test") else { throw CancellationError() }
        return try await backend.prepareToolDetailUITestBackend()
    }

    // Real durable outbox and real timeline, but no login, mic, network
    // or model. The fixture reproduces two failed recordings before a reply.
    func installFailedTimelineFixture(workspace: URL) async throws {
        let owner = AIOutgoingMessageQueueOwner(accountID: screenFrameCurrentAccountID, workspaceID: "assistant",
            conversationID: outgoingConversationID(session: selected, remote: selectedRemote))
        let queue = try AIOutgoingMessageQueue(fileURL: workspace.appendingPathComponent("fixture-outbox.json"),
            accountID: owner.accountID, workspaceID: owner.workspaceID, hostEpoch: "fixture")
        let base = Calendar.current.startOfDay(for: Date()).addingTimeInterval(23 * 3600 + 13 * 60)
        let voice = try VoiceHoldFixture.recording(seconds: 2)
        let image = workspace.appendingPathComponent("test.png")
        let pic = UIGraphicsImageRenderer(size: CGSize(width: 120, height: 48)).image { ctx in
            UIColor.systemBlue.setFill()
            ctx.fill(CGRect(x: 0, y: 0, width: 120, height: 48))
        }
        try pic.pngData()?.write(to: image)
        var entries = [AIOutgoingMessageQueueEntry]()
        for seconds in [0, 20, 120] {
            let photo = seconds == 120
            let url = photo ? image : voice.fileURL
            var file = AIImportedFile(relativePath: url.lastPathComponent, mimeType: photo ? "image/png" : "audio/mp4",
                                      isImage: photo)
            if seconds == 20 { file.voiceSeconds = 2 } // The first row exercises old snapshots.
            let payload = AIOutgoingMessagePayload(text: photo ? "图片说明" : "", quotedMessageID:"", files:[.init(file)],
                                                   localSession:selected, emptyDraftToken:nil, remote:nil)
            let entry = try await queue.enqueue(owner:owner, payloadData:JSONEncoder().encode(payload),
                                                createdAt:base.addingTimeInterval(Double(seconds)))
            entries.append(try await queue.transition(id:entry.id,expectedRevision:entry.revision,to:.failed))
            outgoingFileURLs[file.relativePath] = url
        }
        messages = [60, 180].map { seconds in
            let time = Int64(base.addingTimeInterval(Double(seconds)).timeIntervalSince1970 * 1000)
            return AIMessage(id:"answer-\(seconds)",role:"assistant",created:time,completed:time,active:false,
                parts:[AIPart(id:"text-\(seconds)",kind:"text",text:seconds == 60 ? "第一条回复" : "最新回复")])
        }
        outgoingEntries = entries
        historyLoaded = true
        scrollRequest += 1
    }

    func prepareManualCameraImportForUITesting(_ workspace: URL) async throws {
        try await backend.prepareManualCameraImportForUITesting(workspace)
    }
    #endif
    func applyUITestMutation(_ mutation: AIAssistantUITestMutation) {
        switch mutation {
        case .retryProgress(let progress):
            modelRetry = progress.flatMap { value in
                value.matches(sessionId: selected, turnId: sessions.first(where: { $0.id == selected })?.turnId ?? "",
                              busy: sessions.first(where: { $0.id == selected })?.busy == true) ? value : nil
            }
        case .workspace(let path): workspacePath = path
        case .remoteSessions(let values): remoteSessions = values
        case .clearRemoteSelection: selectedRemote = nil
        case .remoteImagePage(let data, let remote):
            pendingRemoteSelection = remote
            applyRemoteHistory(data, source: remote, older: false)
        case .attachments(let files, let firstSession):
            pendingAttachments.merge(files) { _, replacement in replacement }
            firstMessageSessionID = firstSession
        case .selectedHistory(let id, let page):
            selectionGeneration &+= 1
            selected = id
            messages = page
            historyWindow = ConversationHistoryWindow()
            historyLoaded = true
            scrollRequest += 1
        }
    }
    #endif

    func setComposerTyping(_ active: Bool) { composerTyping = active }


    func showTransientError(_ message: String, duration: Duration = .seconds(3)) {
        transientErrorTask?.cancel()
        error = message
        transientErrorTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: duration)
            guard !Task.isCancelled, let self, self.error == message else { return }
            self.error = ""
            self.transientErrorTask = nil
        }
    }

    // Opening the backend can finish before the session and draft are
    // restored. Keep the composer disabled until its target is known.
    var preparingFirstPage: Bool {
        !ready || (!historyLoaded && initialPreparation != nil && messages.isEmpty && selectedRemote == nil)
    }

    func prepareFirstPage() async {
        if ready && pendingInitialPage != nil { return }
        if historyLoaded {
            logAIHistoryEvent("prepare skip selected=\(selected) count=\(messages.count)")
            return
        }
        if let initialPreparation {
            await initialPreparation.value
            return
        }
        firstPageError = ""
        let task = Task { @MainActor in
            do {
                let opening = ProcessInfo.processInfo.systemUptime
                let owner = AIMobileHostToolProvider.shared.appState?.masterUserID ?? ""
                let opened = try await backend.open(accountUserID: owner)
                try Task.checkCancellation()
                let reading = ProcessInfo.processInfo.systemUptime
                AppDiagnosticLog.shared.recordDuration(.creatorLocalOpen, since: opening, until: reading)
                defer { AppDiagnosticLog.shared.recordDuration(.creatorLocalRestore, since: reading) }
                settings = opened.settings
                workspacePath = opened.workspacePath
                ready = true
                if let configurationError = opened.configurationError {
                    configured = false
                    historyLoaded = true
                    error = configurationError
                    return
                }
                if selected.isEmpty {
                    let summary = try await backend.snapshot(session: "", limit: 0,
                                                             force: true)
                    sessions = summary.sessions ?? []
                    configured = summary.configured ?? false
                    actualModelID = summary.model ?? ""
                    actualWire = summary.wire ?? ""
                    actualGPUSelected = summary.localGpuSelected ?? false
                    actualGPUModelBytes = summary.localGpuModelBytes ?? 0
                    actualGPUBackend = summary.localGpuBackend ?? ""
                    actualBackendHasError = !(summary.error ?? "").isEmpty
                    selected = sessions.first?.id ?? ""
                }
                await restoreOutgoingMessages()
                logAIHistoryEvent("prepare selected=\(selected) sessions=\(sessions.count)")
                guard !selected.isEmpty else { historyLoaded = true; return }
                let session = selected
                if let newestID = try await showNewestMessage(for: session) {
                    pendingInitialPage = (session, newestID)
                }
            } catch {
                logAIHistoryEvent("prepare error=\(error.localizedDescription)")
                guard !Task.isCancelled else { return }
                firstPageError = error.localizedDescription
            }
        }
        initialPreparation = task
        await task.value
        initialPreparation = nil
    }

    func appear() {
        visible = true
        guard appearingTask == nil else { return }
        appearingTask = Task { @MainActor in
            defer {
                appearingTask = nil
                openPendingNotificationIfReady()
            }
            await prepareFirstPage()
            guard firstPageError.isEmpty, !Task.isCancelled else { return }
            if let pending = pendingInitialPage {
                pendingInitialPage = nil
                await completeInitialPage(for: pending.session, newestID: pending.newestID)
            } else if historyLoaded {
                await refresh(force: true)
            }
            startPolling()
            startRemotePolling()
        }
    }

    func startSessionSyncForAccount() {
        startRemotePolling()
        guard hostStartup == nil else { return }
        hostStartup = Task { @MainActor [weak self] in
            guard let self else { return }
            await self.prepareFirstPage()
            if self.ready { self.lastRemotePresence = .distantPast }
            self.hostStartup = nil
        }
    }
    func disappear() {
        discardHistoryPreparation()
        visible = false
        composerTyping = false
        poll?.cancel()
        poll = nil
    }

    private func stopRemoteSync() {
        cancelNotificationSelection()
        cancelAllToolDetailRequests()
        remoteToolDetails.removeAll()
        latestModelCommandByRemote.removeAll()
        pendingRenameOwners.removeAll()
        pendingModelOwners.removeAll()
        remoteImageFiles.removeAll()
        clearSentAttachmentURLs()
        remotePoll?.cancel()
        remotePoll = nil
        remotePushTask?.cancel()
        remotePushTask = nil
        pendingRemotePushSessions.removeAll()
        remotePublishRoots.removeAll()
        initiallyPublishedSessions.removeAll()
        publishedRemoteMessageDigests.removeAll()
        publishedRemoteStateDigests.removeAll()
        remoteCommandsInProgress.removeAll()
        remoteOptimisticByCommandID.removeAll()
        for request in pendingLifecycle.values {
            request.continuation.resume(throwing:
                AIBackendError(message: "设备同步连接已关闭"))
        }
        pendingLifecycle.removeAll()
        for request in remoteSteeringConfirmations.values {
            request.continuation.resume(throwing: AIBackendError(
                message: "设备同步连接已关闭，补充内容仍保留在草稿中", definitive: false))
        }
        remoteSteeringConfirmations.removeAll()
        remoteSteeringImports.removeAll()
        remoteSteeringImportRevision &+= 1
        lifecycleRetryIDs.removeAll()
        remoteSessionMutationInProgress = false
        remoteDevices = []
        RemoteIMSystemNotificationCenter.shared.setSessionUnread(0)
        Task { await remoteTransport.stop() }
    }

    fileprivate func localSessionChanged(_ sessionID: String) {
        guard ready else { return }
        pendingRemotePushSessions.insert(sessionID)
        guard remotePushTask == nil else { return }
        remotePushTask = Task { [weak self] in
            guard let self else { return }
            while !Task.isCancelled {
                try? await Task.sleep(for: .milliseconds(150))
                guard !Task.isCancelled else { break }
                let changed = self.pendingRemotePushSessions
                self.pendingRemotePushSessions.removeAll()
                if changed.isEmpty { break }
                // 后台本机会话没有可见页面，也要接收存储变更。读取走同一后端，不切换选中项。
                for id in changed where !id.isEmpty && (id != self.selected || self.selectedRemote != nil) {
                    _ = try? await self.backend.snapshot(session: id, limit: Self.recentMessageCount, force: true)
                }
                await self.pushLocalSessions(changed)
                if self.pendingRemotePushSessions.isEmpty { break }
            }
            self.remotePushTask = nil
        }
    }

    private func pushLocalSessions(_ changed: Set<String>) async {
        for sessionID in changed {
            if remoteCommandsInProgress.contains(sessionID) {
                pendingRemotePushSessions.insert(sessionID)
                continue
            }
            var publishSessionID = sessionID
            do {
                var rootOwner = remotePublishRoots[sessionID]
                if rootOwner == nil {
                    // 归属查询不消费 producer 的窗口外更新队列。
                    let owner = try await backend.remoteSnapshot(session: sessionID, limit: 1)
                    rootOwner = owner.rootSessionId ?? sessionID
                    if remotePublishRoots.count >= 256 { remotePublishRoots.removeAll() }
                    remotePublishRoots[sessionID] = rootOwner
                }
                let root = rootOwner ?? sessionID
                if root.isEmpty { continue }
                publishSessionID = root
                if root != sessionID {
                    if remoteCommandsInProgress.contains(root) {
                        pendingRemotePushSessions.insert(root)
                        continue
                    }
                }
                // 仅真正的根房间 publisher 注册并消费独立的 remote 更新队列。
                let state = try await backend.remoteSnapshot(session: root, limit: 1, includeMessageUpdates: true)
                try await publishLocalPage(state, sessionID: root)
            } catch {
                initiallyPublishedSessions.remove(publishSessionID)
                logAIHistoryEvent("remote-push snapshot failed: \(error.localizedDescription)")
            }
        }
    }

    private func publishSessionConfigurationFrame(sessionID: String, data: Data) async throws {
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test"),
           let handler = uiTestSupport.sessionModelPublishHandler { try await handler(sessionID, data); return }
        #endif
        try await remoteTransport.publish(sessionID: sessionID, data: data)
    }

    private func publishLocalPage(_ state: AIResponse, sessionID: String) async throws {
        let value = try remoteHistoryPayload(state)
        // The snapshot also contains a local page. Only IDs from events
        // belong on the live link, even on the very first registration.
        let changed = Set((state.messageUpdates ?? []).map { $0.id })
        let messages = value["messages"] as? [[String: Any]] ?? []
        for message in messages where changed.contains(message["id"] as? String ?? "") {
            guard let messageID = message["id"] as? String else { continue }
            let messageBytes = try JSONSerialization.data(
                withJSONObject: message, options: .sortedKeys)
            let messageDigest = SHA256.hash(data: messageBytes)
                .map { String(format: "%02x", $0) }.joined()
            let key = sessionID + ":" + messageID
            guard publishedRemoteMessageDigests[key] != messageDigest else { continue }
            var frame = value
            frame["session_id"] = sessionID
            frame["messages"] = [message]
            let published = try boundedQuestionHistoryPayload(frame)
            let encoded = try JSONSerialization.data(withJSONObject: published, options: .sortedKeys)
            try await publishSessionConfigurationFrame(sessionID: sessionID, data: encoded)
            publishedRemoteMessageDigests[key] = messageDigest
            publishedRemoteStateDigests[sessionID] = try remotePublishedStateDigest(published)
        }
        // 大根消息可能暂时裁掉投影；紧接着用无正文的小状态帧恢复，历史和当前问题不被截断。
        var frame = value
        frame["session_id"] = sessionID
        frame["messages"] = []
        let published = try boundedQuestionHistoryPayload(frame)
        let stateDigest = try remotePublishedStateDigest(published)
        if publishedRemoteStateDigests[sessionID] != stateDigest {
            let encoded = try JSONSerialization.data(withJSONObject: published, options: .sortedKeys)
            try await publishSessionConfigurationFrame(sessionID: sessionID, data: encoded)
            publishedRemoteStateDigests[sessionID] = stateDigest
        }
        if state.hasMessageUpdates == true { localSessionChanged(sessionID) }
    }

    private func boundedQuestionHistoryPayload(_ source: [String: Any]) throws -> [String: Any] {
        var payload = source
        var projections = payload["questionMessages"] as? [[String: Any]] ?? []
        // 只裁显示副本，完整根正文与 pending question metadata 保留。留出 framing/session ID 的余量。
        while !projections.isEmpty,
              try JSONSerialization.data(withJSONObject: payload).count > 95 * 1024 {
            projections.removeFirst()
            payload["questionMessages"] = projections
        }
        return payload
    }

    private func remotePublishedStateDigest(_ payload: [String: Any]) throws -> String {
        let state: [String: Any] = ["permissions": payload["permissions"] ?? [], "questions": payload["questions"] ?? [],
            "questionMessages": payload["questionMessages"] ?? [], "busy": payload["busy"] ?? false,
            "turnId": payload["turnId"] ?? "", "outcome": payload["outcome"] ?? NSNull(),
            "session": payload["session"] ?? "",
            "model": payload["model"] ?? "", "reasoningEffort": payload["reasoningEffort"] ?? "",
            "wire": payload["wire"] ?? "", "defaultReasoningEffort": payload["defaultReasoningEffort"] ?? "",
            "supportedReasoningEfforts": payload["supportedReasoningEfforts"] ?? []]
        let bytes = try JSONSerialization.data(withJSONObject: state, options: .sortedKeys)
        return SHA256.hash(data: bytes).map { String(format: "%02x", $0) }.joined()
    }

    // Pure presentation lifecycle: standalone fixtures and the normal page use
    // the same activation state without forcing an isolated fixture to poll I/O.
    func setMessagePresentationPageActive(_ active: Bool) {
        guard pageActive != active else { return }
        if !active { discardHistoryPreparation() }
        pageActive = active
        messagePresentationPageGeneration &+= 1
        if active { prepareRecentToolPreviews() }
        else { cancelToolPreviews() }
    }
    func setPageActive(_ active: Bool) {
        if let room = selectedRemote, pageActive != active {
            Task { await remoteTransport.watch(room, visible: active) }
        }
        setMessagePresentationPageActive(active)
        if active && poll == nil && ready { appear() }
        if active { openPendingNotificationIfReady() }
    }
    private func startPolling() {
        poll?.cancel()
        guard visible else { return }
        poll = Task { [weak self] in
            while !Task.isCancelled {
                let busy = self?.sessions.contains(where: \.busy) == true
                // 用户正在输入时把流式界面刷新降到每 250 毫秒一次，优先留出键盘事件时间。
                // 模型和工具继续后台工作；仅合并显示增量，不丢失任何输出。
                let typing = self?.composerTyping == true
                let interval: Duration = self?.pageActive == true
                    ? .milliseconds(busy ? (typing ? 250 : 100) : 500)
                    : .milliseconds(busy ? 500 : 2_000)
                try? await Task.sleep(for: interval)
                guard !Task.isCancelled, let self else { return }
                await self.refresh(force: false)
            }
        }
    }

    private var syncDeviceSlot: String {
        UIDevice.current.userInterfaceIdiom == .pad ? "tablet" : "ios_phone"
    }

    // One installation identity and one authenticated MaiIM connection for both features.
    weak var remoteDesktopViewer: RemoteDesktopSession?
    func sendDesktopSignal(_ signal: RemoteDesktopSignal, to peer: String) async throws {
        try await remoteTransport.sendDesktopSignal(signal, to: peer)
    }

    var syncDeviceID: String {
        let key = "maichat-session-sync-device-id"
        if let saved = UserDefaults.standard.string(forKey: key),
           saved.count == 32, saved.allSatisfy({ $0.isHexDigit }) { return saved }
        let created = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        UserDefaults.standard.set(created, forKey: key)
        return created
    }

    private func applyRemoteCatalog(_ catalog: [AIRemoteSession],
                                    devices: [AIRemoteDevice]) {
        defer { openPendingNotificationIfReady() }
        let previous = remoteSessions
        remoteSessions = catalog.filter { $0.deviceSlot != syncDeviceSlot }.map { discovered in
            var current = discovered
            // catalog 只更新发现/在线状态，不能冲掉同一 owner login 已回读的会话配置。
            if let known = previous.first(where: { $0.id == discovered.id && $0.loginSessionID == discovered.loginSessionID }) {
                current.model = known.model
                current.reasoningEffort = known.reasoningEffort
                current.supportedReasoningEfforts = known.supportedReasoningEfforts
                current.defaultReasoningEffort = known.defaultReasoningEffort
                current.wire = known.wire
            }
            return current
        }
        remoteDevices = devices.filter { $0.deviceSlot != syncDeviceSlot }
        if self === Self.shared {
            RemoteIMSystemNotificationCenter.shared.setSessionUnread(remoteSessions.reduce(0) { $0 + ($1.unreadCount ?? 0) })
        }
        if let selected = selectedRemote,
           let updated = remoteSessions.first(where: {
               $0.id == selected.id && $0.loginSessionID == selected.loginSessionID
           }) {
            selectedRemote = updated
            if updated.online && (!selected.online || updated.invokeEpoch != selected.invokeEpoch) {
                prepareRecentToolPreviews()
            }
            // The socket may reconnect before the fresh catalog marks this owner online.
            // Retry only the idempotent config read; never replay a model mutation.
            if updated.online && updated.model == nil {
                Task { @MainActor [weak self] in await self?.requestRemoteConfiguration(updated) }
            }
        } else if let selected = selectedRemote,
                  remoteDevices.contains(where: {
                      $0.deviceSlot == selected.deviceSlot && $0.online
                  }) {
            selectedRemote = nil
            pendingRemoteSelection = nil
            self.selected = ""
            messages = []
            permissions = []
            questions = []
            questionMessages = []
            updatedRootMessages = []
            historyLoaded = true
            scrollRequest += 1
        }
    }

    private func remoteConfigurationConnectionChanged(connected: Bool, sequence: Int? = nil) async {
        guard self === Self.shared, !outgoingPermanentlyInvalidated else { return }
        if let sequence {
            guard sequence > remoteConfigurationConnectionSequence else { return }
            remoteConfigurationConnectionSequence = sequence
        }
        // A previous transport's delayed receipt cannot commit settings after reconnect.
        // Writes are never replayed automatically; get_session resolves the owner's actual state.
        cancelAllToolDetailRequests()
        for (id, _) in pendingModelOwners {
            pendingRemoteCommands.removeValue(forKey: id)
            if let fingerprint = remoteFingerprintByCommandID.removeValue(forKey: id) {
                remoteRetryIDByFingerprint.removeValue(forKey: fingerprint)
            }
        }
        pendingRenameOwners.removeAll()
        pendingModelOwners.removeAll()
        latestModelCommandByRemote.removeAll()
        for index in remoteSessions.indices {
            remoteSessions[index].model = nil
            remoteSessions[index].reasoningEffort = nil
            remoteSessions[index].supportedReasoningEfforts = nil
            remoteSessions[index].defaultReasoningEffort = nil
            remoteSessions[index].wire = nil
        }
        if var remote = selectedRemote {
            remote.model = nil; remote.reasoningEffort = nil; remote.supportedReasoningEfforts = nil; remote.defaultReasoningEffort = nil; remote.wire = nil
            selectedRemote = remote
            if connected {
                prepareRecentToolPreviews()
                await requestRemoteConfiguration(remote)
            }
        }
    }

    private func requestRemoteConfiguration(_ remote: AIRemoteSession) async {
        guard remoteIsOnline(remote), !pendingModelOwners.values.contains(where: {
            $0.owner.id == remote.id && $0.owner.loginSessionID == remote.loginSessionID
        }) else { return }
        let generation = submissionGeneration
        let account = screenFrameCurrentAccountID
        do { _ = try await enqueueRemoteCommand(to: remote, payload: ["action": "get_session"]) }
        catch {
            guard generation == submissionGeneration, account == screenFrameCurrentAccountID,
                  selectedRemote?.id == remote.id, selectedRemote?.loginSessionID == remote.loginSessionID else { return }
            showTransientError(error.localizedDescription, duration: .seconds(8))
        }
    }

    private func startRemotePolling() {
        guard remotePoll == nil else { return }
        #if MAICHAT_SESSION_APNS
        if self === Self.shared {
            RemoteIMSystemNotificationCenter.shared.sessionPushRegistrationDidChange = { [weak self] in
                guard let self, self === Self.shared, self.remotePoll != nil else { return }
                Task { await self.remoteTransport.refreshPushRegistration() }
            }
        }
        #endif
        remotePoll = Task { [weak self] in
            guard let self else { return }
            await self.remoteTransport.setDesktopHandler { [weak self] from, text in
                Task { @MainActor [weak self] in
                    guard let self, self === AIAssistantModel.shared, let viewer = self.remoteDesktopViewer else { return }
                    _ = await viewer.handleIncomingText(from: from, text: text) { [weak self] in
                        self === AIAssistantModel.shared && self?.remoteDesktopViewer === viewer
                    }
                }
            }
            await self.remoteTransport.setConnectionHandler { [weak self] connected, sequence in
                Task { @MainActor [weak self] in
                    await self?.remoteConfigurationConnectionChanged(connected: connected, sequence: sequence)
                }
            }
            await self.remoteTransport.setRoomHandler { [weak self] owner, page in
                Task { @MainActor [weak self] in
                    guard let self, let current = self.selectedRemote, current.id == owner.id,
                          current.loginSessionID == owner.loginSessionID, current.sessionEpoch == owner.sessionEpoch else { return }
                    self.applyRemoteHistory(page, source: current, older: false)
                }
            }
            await self.remoteTransport.setUnreadHandler { [weak self] room, notify in
                Task { @MainActor [weak self] in
                    guard let self, self === Self.shared,
                          let index = self.remoteSessions.firstIndex(where: { $0.id == room.id &&
                              $0.loginSessionID == room.loginSessionID && $0.sessionEpoch == room.sessionEpoch &&
                              $0.invokeEpoch == room.invokeEpoch }) else { return }
                    if self.remoteSessions[index].unreadCount != room.unreadCount {
                        self.remoteSessions[index].unreadCount = room.unreadCount
                    }
                    if self.selectedRemote?.sameRoom(as: room) == true,
                       self.selectedRemote?.unreadCount != room.unreadCount {
                        self.selectedRemote?.unreadCount = room.unreadCount
                    }
                    let total = self.remoteSessions.reduce(0) { $0 + ($1.unreadCount ?? 0) }
                    RemoteIMSystemNotificationCenter.shared.setSessionUnread(
                        total, room: room.notificationRoute, roomUnread: room.unreadCount ?? 0, notify: notify)
                }
            }
            await self.remoteTransport.setCatalogHandler { [weak self] catalog, devices in
                Task { @MainActor [weak self] in
                    self?.applyRemoteCatalog(catalog, devices: devices)
                }
            }
            while !Task.isCancelled {
                guard AIMobileHostToolProvider.shared.appState?.hasUnifiedAccount == true else {
                    try? await Task.sleep(for: .seconds(2))
                    continue
                }
                do {
                    if Date().timeIntervalSince(self.lastRemotePresence) >= 15 {
                        if self.ready, (!self.visible || self.selectedRemote != nil),
                           let summary = try? await self.backend.snapshot(
                               session: "", limit: 0, force: true),
                           let localSessions = summary.sessions {
                            self.sessions = localSessions
                        }
                        let name = String(String(aiSyncDeviceDisplayName().prefix(40))
                            .unicodeScalars.filter {
                                !CharacterSet.controlCharacters.contains($0)
                            })
                        try await self.remoteTransport.presence(
                            deviceID: self.syncDeviceID,
                            name: name.isEmpty ? "iPhone" : name,
                            sessions: self.ready ? self.sessions : []
                        )
                        self.lastRemotePresence = Date()
                        let currentIDs = Set(self.sessions.map(\.id))
                        let removedSessions = self.ready
                            ? self.initiallyPublishedSessions.subtracting(currentIDs) : Set<String>()
                        for removed in removedSessions {
                            try await self.remoteTransport.deleteRoom(sessionID: removed)
                            do { try await self.cleanupLocalSessionAttachments(removed) }
                            catch {
                                logAIHistoryEvent("session attachment cleanup retry: \(error.localizedDescription)")
                                continue
                            }
                            self.initiallyPublishedSessions.remove(removed)
                            self.publishedRemoteStateDigests.removeValue(forKey: removed)
                            self.publishedRemoteMessageDigests =
                                self.publishedRemoteMessageDigests.filter {
                                    !$0.key.hasPrefix(removed + ":")
                                }
                        }
                        for session in self.sessions where
                            !self.initiallyPublishedSessions.contains(session.id) {
                            self.initiallyPublishedSessions.insert(session.id)
                            self.localSessionChanged(session.id)
                        }
                    }
                    let envelopes = try await self.remoteTransport.poll()
                    for envelope in envelopes {
                        await self.handleRemoteEnvelope(envelope)
                    }
                    self.expireRemoteRequests()
                } catch {
                    logAIHistoryEvent("session-sync failed: \(error.localizedDescription)")
                    self.initiallyPublishedSessions.removeAll()
                    self.publishedRemoteMessageDigests.removeAll()
                    self.publishedRemoteStateDigests.removeAll()
                    self.expireRemoteRequests()
                    try? await Task.sleep(for: .seconds(2))
                }
            }
        }
    }

    private func expireRemoteRequests() {
        let timedOut = pendingRemoteCommands.filter {
            Date().timeIntervalSince($0.value) >
                (attachmentRemoteCommands.contains($0.key) ? 2 * 60 * 60 : 30)
        }
        if !timedOut.isEmpty {
            var notifyCurrentRoom = false
            for id in timedOut.keys {
                pendingRemoteCommands.removeValue(forKey: id)
                pendingRenameOwners.removeValue(forKey: id)
                if let pending = pendingModelOwners.removeValue(forKey: id) {
                    if latestModelCommandByRemote[pending.owner.id] == id {
                        latestModelCommandByRemote.removeValue(forKey: pending.owner.id)
                    }
                    notifyCurrentRoom = notifyCurrentRoom ||
                        (selectedRemote?.id == pending.owner.id && selectedRemote?.loginSessionID == pending.owner.loginSessionID)
                } else { notifyCurrentRoom = true }
                attachmentRemoteCommands.remove(id)
                if let pending = remoteFilesByCommandID.removeValue(forKey: id) {
                    pendingAttachments[pending.key, default: []].append(contentsOf: pending.files)
                }
                if let temporaryID = remoteOptimisticByCommandID.removeValue(forKey: id) {
                    messages.removeAll { $0.id == temporaryID }
                }
                if let draft = remoteDraftByCommandID.removeValue(forKey: id), !draft.isEmpty {
                    remoteRestoreText = draft
                    remoteRestoreGeneration += 1
                }
            }
            if notifyCurrentRoom {
                showTransientError(
                    "所属设备是否执行了操作尚未确定，请先查看会话记录，不要直接重复发送",
                    duration: .seconds(12))
            }
        }
        if pendingRemoteSelection != nil,
           Date().timeIntervalSince(pendingRemoteSelectionStarted) > 20 {
            pendingRemoteSelection = nil
            showTransientError("读取所属设备会话超时，请重新选择")
        }
    }

    private func remoteIsOnline(_ remote: AIRemoteSession) -> Bool {
        remoteSessions.contains {
            $0.id == remote.id && $0.loginSessionID == remote.loginSessionID && $0.online
        }
    }

    // 点击只携带不透明的目录标识。冷启动可能先收到点击，再接入账号、目录和本地页。
    // 只允许当前账号目录中的唯一匹配项，绝不按标题、列表位置或最近未读猜测。
    func openNotificationSession(_ room: String) {
        guard RemoteIMSystemNotificationCenter.validRoom(room) else { return }
        cancelNotificationSelection()
        pendingNotificationRoom = room
        notificationTimeout = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(20))
            guard !Task.isCancelled, let self, self.pendingNotificationRoom == room else { return }
            self.pendingNotificationRoom = nil
            self.showTransientError("暂时无法打开通知中的会话，请检查设备连接或会话列表")
        }
        openPendingNotificationIfReady()
    }

    private func cancelNotificationSelection() {
        notificationTimeout?.cancel()
        notificationTimeout = nil
        pendingNotificationRoom = nil
    }

    private func openPendingNotificationIfReady() {
        guard let key = pendingNotificationRoom, self === Self.shared, visible, pageActive,
              ready, appearingTask == nil, remoteSessions.contains(where: { $0.notificationRoute == key }) else { return }
        Task { @MainActor [weak self] in
            guard let self, self === Self.shared, self.visible, self.pageActive,
                  self.pendingNotificationRoom == key else { return }
            let matches = self.remoteSessions.filter { $0.notificationRoute == key }
            guard matches.count == 1, let target = matches.first else { return }
            await self.selectRemoteConversation(target)
        }
    }

    func selectRemoteConversation(_ remote: AIRemoteSession) async {
        cancelNotificationSelection()
        logAIHistoryEvent("remote-select-request slot=\(remote.deviceSlot) online=\(remoteIsOnline(remote))")
        guard remoteSessions.contains(where: { $0.sameRoom(as: remote) }) else {
            showTransientError("这段会话已不在设备目录中")
            return
        }
        if selectedRemote?.sameRoom(as: remote) == true {
            // 从目录重新进入已保留的会话也要通知本地同步层已阅读。
            scrollRequest += 1
            if pageActive { await remoteTransport.watch(remote, visible: true) }
            guard selectedRemote?.sameRoom(as: remote) == true else { return }
            await requestRemoteConfiguration(remote)
            return
        }
        let generation = submissionGeneration
        let account = screenFrameCurrentAccountID
        selectionGeneration &+= 1
        let selection = selectionGeneration
        pendingRemoteSelection = remote
        pendingRemoteSelectionStarted = Date()
        do {
            let data: Data
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test"),
               let handler = uiTestSupport.sessionModelHistoryHandler { data = try await handler(remote) }
            else { data = try await remoteTransport.history(ownerSlot: remote.deviceSlot,
                sessionID: remote.sessionID, before: "", limit: Self.recentMessageCount) }
            #else
            data = try await remoteTransport.history(ownerSlot: remote.deviceSlot,
                sessionID: remote.sessionID, before: "", limit: Self.recentMessageCount)
            #endif
            guard generation == submissionGeneration, account == screenFrameCurrentAccountID,
                  selection == selectionGeneration, pendingRemoteSelection?.id == remote.id,
                  pendingRemoteSelection?.loginSessionID == remote.loginSessionID else { return }
            guard remoteSessions.contains(where: { $0.sameRoom(as: remote) }) else {
                pendingRemoteSelection = nil
                showTransientError("这段会话已不在设备目录中")
                return
            }
            applyRemoteHistory(data, source: remote, older: false)
            if selectedRemote?.id == remote.id, selectedRemote?.loginSessionID == remote.loginSessionID {
                await requestRemoteConfiguration(remote)
            }
        } catch {
            guard generation == submissionGeneration, account == screenFrameCurrentAccountID,
                  selection == selectionGeneration, pendingRemoteSelection?.id == remote.id,
                  pendingRemoteSelection?.loginSessionID == remote.loginSessionID else { return }
            pendingRemoteSelection = nil
            logAIHistoryEvent("remote-select-error \(error.localizedDescription)")
            showTransientError(error.localizedDescription, duration: .seconds(8))
        }
    }

    private func handleRemoteEnvelope(_ envelope: AIRemoteSessionTransport.Envelope) async {
        logAIHistoryEvent("remote-envelope kind=\(envelope.kind) slot=\(envelope.fromSlot)")
        // Only session.commit settles a native input. Never send a generic
        // mailbox ACK or interpret input text as a control command.
        if envelope.kind == "session.control" {
            // Stop and decisions must not wait behind a pending attachment
            // download. The host revalidates the exact target on execution.
            await performRemoteCommand(envelope)
            return
        }
        if envelope.kind == "session.input" {
            await applyRemoteCommand(envelope)
            return
        }
        defer {
            if envelope.kind != "command" && envelope.id > 0 { Task { try? await remoteTransport.acknowledge(envelope.id) } }
        }
        if envelope.kind == "session.receipt" {
            guard let receipt = envelope.payload.inputReceipt,
                  let owner = remoteSteeringConfirmations[receipt.request_id]?.remote,
                  owner.sessionID == envelope.sessionID, owner.deviceSlot == envelope.fromSlot,
                  owner.loginSessionID == envelope.fromLoginSessionID,
                  receipt.session_epoch != nil, receipt.session_epoch == owner.sessionEpoch else { return }
            acceptInputReceipt(receipt, for: receipt.request_id, owner: owner)
            return
        }
        if envelope.sessionID == Self.lifecycleSessionID {
            if envelope.kind == "command" {
                await applyRemoteCommand(envelope)
            } else if envelope.kind == "event",
                      envelope.payload.type == "command_result",
                      let commandID = envelope.payload.commandID,
                      let result = envelope.payload.result,
                      let pending = pendingLifecycle[commandID],
                      pending.deviceSlot == envelope.fromSlot,
                      pending.loginSessionID == envelope.fromLoginSessionID {
                finishLifecycle(commandID, sessionID: result.ok ? result.sessionID : nil,
                    error: result.ok ? nil : AIBackendError(
                        message: result.error ?? "所属设备未完成操作"),
                    definitive: true)
            }
            return
        }
        if envelope.kind == "command" {
            await applyRemoteCommand(envelope)
            return
        }
        if let data = envelope.inlineResult {
            guard remoteSessions.contains(where: { $0.deviceSlot == envelope.fromSlot &&
                $0.loginSessionID == envelope.fromLoginSessionID && $0.sessionID == envelope.sessionID &&
                $0.invokeEpoch == envelope.invokeEpoch }) else { return }
            await applyRemotePayload(data, envelope: envelope)
            return
        }
        if envelope.kind == "event", envelope.payload.type == "command_result",
           let id = envelope.payload.commandID, (id.hasPrefix("ios-task-") || pendingSessionTaskOperations[id] != nil) {
            if let response = envelope.payload.sessionTaskResponse {
                await applySessionTaskReceipt(response, commandID: id, envelope: envelope)
            }
            return
        }
        guard envelope.kind == "event",
              let transferID = envelope.payload.transferID,
              let index = envelope.payload.chunkIndex,
              let count = envelope.payload.chunkCount,
              let digest = envelope.payload.sha256,
              let encoded = envelope.payload.dataBase64,
              (1...128).contains(count), (0..<count).contains(index),
              let chunk = Data(base64Encoded: encoded), chunk.count <= 24 * 1024 else { return }
        remoteTransfers = remoteTransfers.filter {
            Date().timeIntervalSince($0.value.started) < 120
        }
        var transfer = remoteTransfers[transferID] ?? AIRemoteTransfer(
            sessionID: envelope.sessionID, fromSlot: envelope.fromSlot,
            fromLoginSessionID: envelope.fromLoginSessionID,
            kind: envelope.kind, count: count, sha256: digest)
        guard transfer.sessionID == envelope.sessionID,
              transfer.fromSlot == envelope.fromSlot,
              transfer.fromLoginSessionID == envelope.fromLoginSessionID,
              transfer.kind == envelope.kind, transfer.count == count,
              transfer.sha256 == digest else { return }
        transfer.chunks[index] = chunk
        if transfer.chunks.count < count {
            remoteTransfers[transferID] = transfer
            return
        }
        remoteTransfers.removeValue(forKey: transferID)
        let data = (0..<count).reduce(into: Data()) { result, part in
            if let bytes = transfer.chunks[part] { result.append(bytes) }
        }
        guard data.count <= 3 * 1024 * 1024,
              SHA256.hash(data: data).map({ String(format: "%02x", $0) }).joined() == digest
        else { return }
        await applyRemotePayload(data, envelope: envelope)
    }

    private func applyRemotePayload(_ data: Data,
                                    envelope: AIRemoteSessionTransport.Envelope) async {
        let decoded = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
        if let object = decoded, object["type"] as? String == "connector_history_cleared" ||
            (object["command_id"] as? String)?.hasPrefix("ios-command-") == true {
            // 迟到、重复或其他设备的命令回执不能进入普通输入、历史或工具详情分支。
            guard envelope.kind == "event", let owner = selectedRemote, owner.isConnector,
                  owner.sessionID == envelope.sessionID, owner.deviceSlot == envelope.fromSlot,
                  owner.loginSessionID == envelope.fromLoginSessionID else { return }
            if object["type"] as? String == "connector_history_cleared" {
                clearConnectorHistory()
            } else if object["type"] as? String == "command_result",
                      let id = object["command_id"] as? String, object["request_id"] as? String == id,
                      let result = object["result"] as? [String: Any] {
                finishConnectorCommand(id, result: result)
            }
            return
        }
        if let object = decoded,
           object["type"] as? String == "command_result", let id = object["command_id"] as? String,
           (id.hasPrefix("ios-task-") || pendingSessionTaskOperations[id] != nil) {
            if let raw = object["result"], let bytes = try? JSONSerialization.data(withJSONObject: raw),
               let response = try? JSONDecoder().decode(AISessionTaskResponse.self, from: bytes) {
                await applySessionTaskReceipt(response, commandID: id, envelope: envelope)
            }
            return
        }
        if let object = decoded,
           object["type"] as? String == "command_result",
           let id = object["command_id"] as? String,
           let result = object["result"] as? [String: Any],
           pendingToolDetails[id] != nil || (result["requestId"] != nil && result["field"] != nil) {
            // Unknown/late detail receipts are read-only side data, never a
            // history page or a business-command error for the current room.
            // MaiSessionActions 将 command_id 还原为本次回调 ID，request_id 仍是
            // 详情查询的原请求 ID。旧分片事件可以没有外层 request_id，或回显回调 ID。
            guard let pending = pendingToolDetails[id] else { return }
            if envelope.invokeEpoch != nil {
                guard object["request_id"] as? String == pending.query.requestID else { return }
            } else if let outer = object["request_id"] {
                guard outer as? String == id else { return }
            }
            if let bytes = try? JSONSerialization.data(withJSONObject: result) {
                applyToolDetailReceipt(bytes, commandID: id, envelope: envelope)
            }
            return
        }
        // A receipt belongs to the captured room even when the user has switched
        // conversations. Only the caller decides whether its draft may be cleared.
        if let object = decoded,
           object["type"] as? String == "command_result",
           let id = object["command_id"] as? String,
           let pending = remoteSteeringConfirmations[id], pending.control == nil,
           pending.remote.sessionID == envelope.sessionID,
           pending.remote.deviceSlot == envelope.fromSlot,
           pending.remote.loginSessionID == envelope.fromLoginSessionID {
            let result = object["result"] as? [String: Any]
            let unknownDelivery = result?["unknown"] as? Bool == true ||
                result?["delivery_unknown"] as? Bool == true
            if !unknownDelivery, result?["ok"] as? Bool == true,
               let questionID = pending.questionID,
               result?["question_id"] as? String == questionID {
                // 问题回答确认的是原问题，不伪造普通用户消息 ID。
                finishRemoteSteering(id, result: .success(questionID))
            } else if pending.questionID == nil, !unknownDelivery, result?["ok"] as? Bool == true,
               let messageID = result?["user_message_id"] as? String, !messageID.isEmpty {
                finishRemoteSteering(id, result: .success(messageID))
            } else {
                finishRemoteSteering(id, result: .failure(AIBackendError(
                    message: result?["error"] as? String ??
                        "所属设备未确认补充内容；请更新所属设备后重试",
                    definitive: result?["ok"] as? Bool == false && !unknownDelivery)))
            }
            return
        }
        // Drawer actions can target a different room than the one on screen.
        if let object = decoded,
           object["type"] as? String == "command_result",
           let id = object["command_id"] as? String, let owner = pendingRenameOwners[id] {
            guard owner.sessionID == envelope.sessionID, owner.deviceSlot == envelope.fromSlot,
                  owner.loginSessionID == envelope.fromLoginSessionID,
                  let result = object["result"] as? [String: Any], let ok = result["ok"] as? Bool else { return }
            pendingRenameOwners.removeValue(forKey: id)
            pendingRemoteCommands.removeValue(forKey: id)
            if remoteDeliveryPendingIDs.contains(id) { remoteResultByCommandID[id] = ok }
            if let fingerprint = remoteFingerprintByCommandID.removeValue(forKey: id) {
                remoteRetryIDByFingerprint.removeValue(forKey: fingerprint)
            }
            if !ok { showTransientError(result["error"] as? String ?? "所属电脑未能重命名对话") }
            return
        }
        if let object = decoded,
           object["type"] as? String == "command_result",
           let id = object["command_id"] as? String, let pending = pendingModelOwners[id] {
            let owner = pending.owner
            guard pending.generation == submissionGeneration, pending.account == screenFrameCurrentAccountID,
                  owner.sessionID == envelope.sessionID, owner.deviceSlot == envelope.fromSlot,
                  owner.loginSessionID == envelope.fromLoginSessionID else { return }
            guard pendingRemoteCommands[id] != nil,
                  let result = object["result"] as? [String: Any], let success = result["ok"] as? Bool else { return }
            // 先验证完整回执，再消费请求。错误 owner、错误型号/等级或旧回执不能吞掉正确确认。
            if success {
                guard result["session"] as? String == owner.sessionID,
                      let model = result["model"] as? String,
                      let effort = result["reasoningEffort"] as? String,
                      let wire = result["wire"] as? String,
                      (result["supportedReasoningEfforts"] == nil || result["supportedReasoningEfforts"] is NSNull ||
                       result["supportedReasoningEfforts"] is [String]),
                      (result["defaultReasoningEffort"] == nil || result["defaultReasoningEffort"] is NSNull ||
                       result["defaultReasoningEffort"] is String),
                      validRemoteModelConfiguration(model: model, effort: effort, wire: wire,
                          supported: result["supportedReasoningEfforts"] as? [String],
                          inherited: result["defaultReasoningEffort"] as? String),
                      pending.model == nil || (pending.model == model && !AIModelSettings.isRetired(model)),
                      pending.reasoningEffort == nil || effort == pending.reasoningEffort else { return }
            }
            pendingRemoteCommands.removeValue(forKey: id)
            pendingModelOwners.removeValue(forKey: id)
            if remoteDeliveryPendingIDs.contains(id) { remoteResultByCommandID[id] = success }
            if let fingerprint = remoteFingerprintByCommandID.removeValue(forKey: id) {
                remoteRetryIDByFingerprint.removeValue(forKey: fingerprint)
            }
            guard latestModelCommandByRemote[owner.id] == id else { return }
            latestModelCommandByRemote.removeValue(forKey: owner.id)
            guard success else {
                if selectedRemote?.id == owner.id && selectedRemote?.loginSessionID == owner.loginSessionID {
                    showTransientError(result["error"] as? String ?? "所属设备未保存模型配置", duration: .seconds(8))
                }
                return
            }
            let model = result["model"] as? String ?? ""
            let effort = result["reasoningEffort"] as? String ?? ""
            let wire = result["wire"] as? String ?? ""
            // 请求发出后用户可能已读完消息，或收到新的未读消息。
            var current = remoteSessions.first(where: { $0.sameRoom(as: owner) }) ?? owner
            current.model = model; current.reasoningEffort = effort; current.wire = wire
            current.supportedReasoningEfforts = result["supportedReasoningEfforts"] as? [String]
            current.defaultReasoningEffort = AIModelSettings.normalizedDefaultReasoningEffort(
                result["defaultReasoningEffort"] as? String, for: model,
                advertised: current.supportedReasoningEfforts)
            if let index = remoteSessions.firstIndex(where: { $0.sameRoom(as: owner) }) {
                remoteSessions[index] = current
            }
            if selectedRemote?.sameRoom(as: owner) == true {
                selectedRemote = current
                projectSessionConfiguration(model: model, effort: effort, wire: wire,
                    supported: current.supportedReasoningEfforts,
                    inherited: current.defaultReasoningEffort)
            }
            return
        }
        let source = pendingRemoteSelection ?? selectedRemote
        guard let source, source.sessionID == envelope.sessionID,
              source.deviceSlot == envelope.fromSlot,
              source.loginSessionID == envelope.fromLoginSessionID else { return }
        if let object = decoded,
           object["type"] as? String == "command_result" {
            if let id = object["command_id"] as? String,
               pendingRemoteCommands.removeValue(forKey: id) != nil {
                attachmentRemoteCommands.remove(id)
                let pendingDraft = remoteDraftByCommandID.removeValue(forKey: id)
                let result = object["result"] as? [String: Any]
                if let pending = remoteFilesByCommandID.removeValue(forKey: id) {
                    if result?["ok"] as? Bool == true {
                        discardImportedFiles(pending.files)
                    } else {
                        pendingAttachments[pending.key, default: []]
                            .append(contentsOf: pending.files)
                    }
                }
                if let temporaryID = remoteOptimisticByCommandID.removeValue(forKey: id),
                   let position = messages.firstIndex(where: { $0.id == temporaryID }) {
                    if result?["ok"] as? Bool == true,
                       let canonicalID = result?["user_message_id"] as? String,
                       !canonicalID.isEmpty,
                       !messages.contains(where: { $0.id == canonicalID }) {
                        let previous = messages[position]
                        messages[position] = AIMessage(id: canonicalID, role: previous.role,
                            created: previous.created, completed: previous.completed,
                            active: false, parts: previous.parts)
                        messages.sort { $0.id < $1.id }
                    } else {
                        messages.remove(at: position)
                    }
                }
                if remoteDeliveryPendingIDs.contains(id) {
                    remoteResultByCommandID[id] = result?["ok"] as? Bool == true
                }
                if let fingerprint = remoteFingerprintByCommandID.removeValue(forKey: id) {
                    remoteRetryIDByFingerprint.removeValue(forKey: fingerprint)
                }
                if let result, result["ok"] as? Bool != true {
                    if let pendingDraft, !pendingDraft.isEmpty {
                        remoteRestoreText = pendingDraft
                        remoteRestoreGeneration += 1
                    }
                    showTransientError(result["error"] as? String ?? "所属设备未执行操作",
                                       duration: .seconds(8))
                }
                if let warning = result?["warning"] as? String, !warning.isEmpty {
                    showTransientError(warning, duration: .seconds(8))
                }
            }
            return
        }
        guard let page = try? JSONDecoder().decode(AIResponse.self, from: data),
              page.ok else { return }
        applyRemotePage(page, source: source, older: false)
    }

    private func validRemoteModelConfiguration(model: String, effort: String, wire: String,
                                               supported: [String]? = nil, inherited: String? = nil) -> Bool {
        // 老设备可能仍返回五档数据。只允许读取历史，不把档位授予当前可选模型。
        if !model.hasPrefix("local:"), AIModelSettings.isRetired(model) {
            return (wire.isEmpty || wire == "responses") &&
                (effort.isEmpty || AIModelSettings.extendedReasoningEfforts.contains(effort))
        }
        guard AIModelSettings.validReasoningMetadata(supported, for: model),
              AIModelSettings.isValidReasoningEffort(effort, for: model, advertised: supported),
              AIModelSettings.isValidReasoningEffort(AIModelSettings.normalizedDefaultReasoningEffort(
                  inherited, for: model, advertised: supported), for: model, advertised: supported)
        else { return false }
        if model.hasPrefix("local:") { return model.count > "local:".count && (wire == "local" || wire.isEmpty) }
        guard AIModelSettings.cloudModels.contains(model) else { return false }
        return wire == "responses"
    }

    private func applyRemoteHistory(_ data: Data, source: AIRemoteSession,
                                    older: Bool, decoded: AIResponse? = nil) {
        guard let page = decoded ?? (try? JSONDecoder().decode(AIResponse.self, from: data)),
              page.ok else { return }
        if selectedRemote?.id == source.id, selectedRemote?.sessionEpoch == source.sessionEpoch,
           let raw = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            if raw["mode"] as? String == "reset" {
                hasOlderMessages = page.nextBefore?.isEmpty == false
                messages.removeAll { !$0.id.hasPrefix("msg_z_pending_") }
            }
            if let deleted = raw["deleted"] as? [String] {
                messages.removeAll { deleted.contains($0.id) }
            }
        }
        applyRemotePage(page, source: source, older: older)
    }

    private func applyRemotePage(_ page: AIResponse, source: AIRemoteSession,
                                 older: Bool) {
        if pendingRemoteSelection?.id == source.id, let current = selectedRemote,
           current.sessionID != source.sessionID || current.deviceSlot != source.deviceSlot ||
            current.loginSessionID != source.loginSessionID {
            cancelAllToolDetailRequests()
        }
        // 首屏读取可能在 room.unread 清零之后返回，必须保留目录最新计数和配置。
        var source = remoteSessions.first(where: { $0.sameRoom(as: source) }) ?? source
        if let busy = page.busy { source.busy = busy }
        if let turnId = page.turnId { source.turnId = turnId }
        if !older, page.session == source.sessionID,
           let model = page.model, let effort = page.reasoningEffort, let wire = page.wire,
           validRemoteModelConfiguration(model: model, effort: effort, wire: wire,
               supported: page.supportedReasoningEfforts, inherited: page.defaultReasoningEffort),
           !pendingModelOwners.values.contains(where: {
               $0.owner.id == source.id && $0.owner.loginSessionID == source.loginSessionID
           }) {
            source.model = model; source.reasoningEffort = effort; source.wire = wire
            source.supportedReasoningEfforts = page.supportedReasoningEfforts
            // Adopt default/capabilities only with this same validated choice.
            // An older/pending page must not replace an ACK's inherited default.
            source.defaultReasoningEffort = AIModelSettings.normalizedDefaultReasoningEffort(
                page.defaultReasoningEffort, for: model, advertised: page.supportedReasoningEfforts)
        }
        if let index = remoteSessions.firstIndex(where: { $0.sameRoom(as: source) }),
           remoteSessions[index] != source { remoteSessions[index] = source }
        if selectedRemote?.sameRoom(as: source) == true || pendingRemoteSelection?.sameRoom(as: source) == true {
            if selectedRemote?.sameRoom(as: source) == true, selectedRemote != source { selectedRemote = source }
            if let model = source.model {
                projectSessionConfiguration(model: model, effort: source.reasoningEffort, wire: source.wire,
                    supported: source.supportedReasoningEfforts, inherited: source.defaultReasoningEffort)
            }
        }
        guard let received = page.messages else { return }
        let displayMessages = received.map(remoteDisplayMessage)
        if pendingRemoteSelection?.sameRoom(as: source) == true {
            var transaction = Transaction(animation: nil)
            transaction.disablesAnimations = true
            withTransaction(transaction) {
                selectedRemote = source
                pendingRemoteSelection = nil
                selected = source.sessionID
                messages = Array(displayMessages.reversed())
                updatedRootMessages = []
                questionMessages = (page.questionMessages ?? []).map(remoteDisplayMessage)
                permissions = page.permissions ?? []
                questions = page.questions ?? []
                quotedMessage = nil
                historyWindow = ConversationHistoryWindow()
                historyLoaded = true
                hasOlderMessages = page.nextBefore.map { !$0.isEmpty } ?? (received.count == Self.recentMessageCount)
                scrollRequest += 1
            }
        } else if selectedRemote?.sameRoom(as: source) == true {
            mergeMessages(displayMessages)
            if let permissions = page.permissions { self.permissions = permissions }
            if let questions = page.questions { self.questions = questions }
            if let projections = page.questionMessages { questionMessages = projections.map(remoteDisplayMessage) }
            if older {
                hasOlderMessages = page.nextBefore.map { !$0.isEmpty } ?? (received.count == Self.recentMessageCount)
            }
        }
        if !older, selectedRemote?.id == source.id, selectedRemote?.loginSessionID == source.loginSessionID {
            let retry = page.modelRetry.flatMap { value in
                value.matches(sessionId: source.sessionID, turnId: source.turnId ?? "", busy: source.busy) ? value : nil
            }
            if modelRetry != retry { modelRetry = retry }
        }
        reconcileQuestionAnswerEchoes()
        reconcileRemoteToolDetailRevisions()
        if selectedRemote?.sameRoom(as: source) == true {
            // 对新消息和翻入的历史页均在接收阶段准备，折叠时也不依赖视图点击。
            prepareToolPreviews(displayMessages)
        }
        Task { @MainActor [weak self] in await self?.outgoingPump?.publish() }
    }

    #if DEBUG && targetEnvironment(simulator)
    private var taskTestRequesterLogin: String?
    private var taskTestSend: ((AIRemoteSession, String, Data) async throws -> Void)?
    private var taskTestReply: ((AIRemoteSessionTransport.Envelope, [String: Any]) -> Void)?
    private var sessionTaskFixtureEnabled: Bool {
        let args = ProcessInfo.processInfo.arguments
        return args.contains("--ai-ui-test") && args.contains("--tool-order-ui-test") &&
            args.contains("--app-bars-layout-ui-test") &&
            ProcessInfo.processInfo.environment["MAICHAT_SESSION_TASK_UI_FIXTURE"] == "1"
    }
    func installOwnedSessionTaskFixture(testID: String) async -> String {
        guard sessionTaskFixtureEnabled else { return "未启用任务样本" }
        do {
            let ids = try await backend.prepareOwnedSessionTaskFixture(testID: testID)
            sessions = [AISession(id: ids[0], title: "自有任务会话", busy: false),
                        AISession(id: ids[1], title: "另一自有会话", busy: false)]
            selectedRemote = nil; selected = ids[0]; selectionGeneration &+= 1
            configured = true; ready = true; historyLoaded = true
            if ProcessInfo.processInfo.environment["MAICHAT_SESSION_TASK_RPC_CHECKS"] == "1" {
                try await runOwnedSessionTaskReceiptChecks()
            }
            return "任务样本已准备"
        } catch { return "任务样本失败：" + error.localizedDescription }
    }
    // 测真实 production pending/receipt 分支；只替换既有认证传输边界，不连接服务端。
    private func runOwnedSessionTaskReceiptChecks() async throws {
        func require(_ value: Bool, _ text: String) throws {
            if !value { throw AISessionTaskError.invalid("任务路由校验失败：" + text) }
        }
        let priorRemote = selectedRemote, priorCatalog = remoteSessions
        let remote = AIRemoteSession(sessionID: "owned_remote_session", title: "Owned remote", updatedAt: 0,
            busy: false, deviceSlot: "mac", deviceName: "Owned Mac", deviceID: "owned_device",
            loginSessionID: "owner_login", online: true)
        taskTestRequesterLogin = "owned_requester_login"
        taskTestSend = { _, _, _ in } // transport ACK alone deliberately emits no business receipt
        defer {
            cancelSessionTaskOperations()
            taskTestSend = nil; taskTestReply = nil; taskTestRequesterLogin = nil
            selectedRemote = priorRemote; remoteSessions = priorCatalog; selectionGeneration &+= 1
        }
        selectedRemote = remote; remoteSessions = [remote]; selectionGeneration &+= 1
        let owner = try { () throws -> AISessionTaskOwner in
            guard let value = sessionTaskOwner else { throw AISessionTaskError.invalid("owner missing") }
            return value
        }()
        let request = try AISessionTaskRequest(action: .list, requestID: "ios-task-owned-retry")
        func waitPending(_ id: String) async throws -> UUID {
            for _ in 0..<200 {
                if let value = pendingSessionTaskOperations[id] { return value.fence.attempt }
                await Task.yield()
            }
            throw AISessionTaskError.invalid("pending missing")
        }
        var ownedEnvelopeID = 1
        func event(_ requestID: String, slot: String = "mac", login: String = "owner_login",
                   session: String = "owned_remote_session", resultRequest: String? = nil)
            throws -> AIRemoteSessionTransport.Envelope {
            let result: [String: Any] = ["ok": true, "session_id": session,
                "requestId": resultRequest ?? requestID, "tasks": [], "has_more": false, "next_offset": 0]
            defer { ownedEnvelopeID += 1 }
            let raw: [String: Any] = ["id": ownedEnvelopeID, "kind": "event", "session_id": session,
                "client_message_id": requestID, "from_slot": slot, "from_login_session_id": login,
                "payload": ["type": "command_result", "command_id": requestID, "result": result]]
            return try JSONDecoder().decode(AIRemoteSessionTransport.Envelope.self,
                from: JSONSerialization.data(withJSONObject: raw))
        }
        func deliver(_ envelope: AIRemoteSessionTransport.Envelope) async throws {
            guard let response = envelope.payload.sessionTaskResponse else {
                throw AISessionTaskError.invalid("owned typed receipt missing")
            }
            let result = try JSONSerialization.jsonObject(with: JSONEncoder().encode(response))
            let data = try JSONSerialization.data(withJSONObject: ["type": "command_result",
                "command_id": envelope.clientMessageID, "result": result])
            // Test the decoded business-payload path. The authenticated inbox/ACK boundary is mocked.
            await applyRemotePayload(data, envelope: envelope)
        }
        let first = Task { @MainActor in
            do { _ = try await manageSessionTasks(owner: owner, request: request); return false }
            catch { return true }
        }
        let oldAttempt = try await waitPending(request.requestID)
        finishSessionTaskOperation(request.requestID, attempt: oldAttempt,
            result: .failure(AISessionTaskError.invalid("owned timeout")))
        let timedOut = await first.value
        try require(timedOut, "first timeout")
        let latest = Task { @MainActor in try await manageSessionTasks(owner: owner, request: request) }
        let newAttempt = try await waitPending(request.requestID)
        try require(newAttempt != oldAttempt, "attempt identity")
        finishSessionTaskOperation(request.requestID, attempt: oldAttempt,
            result: .failure(AISessionTaskError.invalid("late old send error")))
        try require(pendingSessionTaskOperations[request.requestID]?.fence.attempt == newAttempt,
                    "old error consumed retry")
        try await deliver(event(request.requestID, slot: "other_device"))
        try await deliver(event(request.requestID, login: "stale_login"))
        try await deliver(event(request.requestID, session: "wrong_room"))
        try await deliver(event(request.requestID, resultRequest: "wrong_request"))
        try require(pendingSessionTaskOperations[request.requestID]?.fence.attempt == newAttempt,
                    "mismatched business receipt")
        try await deliver(event(request.requestID))
        let accepted = try await latest.value
        try require(accepted.ok && accepted.tasks?.isEmpty == true, "same-ID business receipt")
        let canceledRequest = try AISessionTaskRequest(action: .list, requestID: "ios-task-owned-selection")
        let canceled = Task { @MainActor in
            do { _ = try await manageSessionTasks(owner: owner, request: canceledRequest); return false }
            catch is CancellationError { return true }
            catch { return false }
        }
        _ = try await waitPending(canceledRequest.requestID)
        selectionGeneration &+= 1
        let selectionCanceled = await canceled.value
        try require(selectionCanceled, "selection did not cancel")

        // Owner side uses actual ordinary native store; unknown force must be rejected, not silently dropped.
        selectedRemote = nil; remoteSessions = priorCatalog; selectionGeneration &+= 1
        var reply: [String: Any]?
        taskTestReply = { _, value in reply = value }
        func command(_ fields: [String: Any]) throws -> AIRemoteSessionTransport.Envelope {
            defer { ownedEnvelopeID += 1 }
            let raw: [String: Any] = ["id": ownedEnvelopeID, "kind": "command", "session_id": selected,
                "client_message_id": "owned_command", "from_slot": "mac", "from_login_session_id": "peer_login",
                "payload": fields]
            return try JSONDecoder().decode(AIRemoteSessionTransport.Envelope.self,
                from: JSONSerialization.data(withJSONObject: raw))
        }
        await performSessionTaskCommand(try command(["action": "session_task_list", "requestId": "owner_read"]))
        try require(reply?["ok"] as? Bool == true && reply?["session_id"] as? String == selected,
                    "owner native ordinary read")
        await performSessionTaskCommand(try command([
            "action": "session_task_list", "requestId": "owner_bad_force", "force": false]))
        try require(reply?["ok"] as? Bool == false && reply?["errorCode"] as? String == "invalid_input",
                    "owner force allowlist")
        await performSessionTaskCommand(try command([
            "action": "session_task_list", "requestId": "owner_bad_session", "session": "other_session"]))
        try require(reply?["ok"] as? Bool == false && reply?["session_id"] as? String == selected,
                    "owner session override")
    }
    #endif

    private func currentSessionTaskRequesterLogin() async -> String? {
        #if DEBUG && targetEnvironment(simulator)
        if sessionTaskFixtureEnabled, let login = taskTestRequesterLogin { return login }
        #endif
        return await remoteTransport.currentLoginSessionID()
    }

    private func sendSessionTaskRequest(to remote: AIRemoteSession, payload: Data, id: String) async throws {
        #if DEBUG && targetEnvironment(simulator)
        if sessionTaskFixtureEnabled, let handler = taskTestSend { try await handler(remote, id, payload); return }
        #endif
        try await remoteTransport.sendCommand(to: remote, encodedPayload: payload, messageID: id)
    }

    // Display actions use the actual owner generations even in an offline/local
    // transcript. This is not an SDK identity and grants no send capability.
    var messagePresentationBindingID: String {
        [screenFrameCurrentAccountID, selected, selectedRemote?.deviceSlot ?? "",
         selectedRemote?.loginSessionID ?? "", String(selectionGeneration), String(submissionGeneration),
         String(messagePresentationPageGeneration)].joined(separator: "|")
    }

    // Playback identity survives a retained A→B→A page activation. Action leases
    // above still change each time; keeping position never resumes automatically.
    var messagePresentationMediaOwnerID: String {
        [screenFrameCurrentAccountID, selected, selectedRemote?.deviceSlot ?? "",
         selectedRemote?.loginSessionID ?? ""].joined(separator: "|")
    }

    func toolDetailSnapshotsForPresentation(_ message: AIMessage) -> [String: AIRemoteToolDetailsState] {
        guard let owner = remoteImageOwner else { return [:] }
        var result: [String: AIRemoteToolDetailsState] = [:]
        for part in message.parts where part.usesRemoteToolDetails {
            if let value = remoteToolDetailState(owner: owner, messageID: message.sourceMessageID(for: part), partID: part.id) { result[part.id] = value }
        }
        return result
    }

    func isCurrentMessagePresentation(owner: String, messageID: String, part: AIPart?, media: Bool) -> Bool {
        guard pageActive, messagePresentationBindingID == owner,
              let message = (updatedRootMessages + messages + connectorRows).first(where: { $0.id == messageID }) else { return false }
        guard let part else { return true }
        guard let current = (message.sourceParts ?? message.parts).first(where: { $0.id == part.id }) else { return false }
        if media {
            return current.path == part.path && current.attachmentID == part.attachmentID &&
                current.remoteImage == part.remoteImage && current.output == part.output
        }
        return true
    }

    // 页面只持有一次点击时的不可变归属；远端房间绝不回退到本机任务数据库。
    var sessionTaskOwner: AISessionTaskOwner? {
        guard pendingRemoteSelection == nil else { return nil }
        if let remote = selectedRemote {
            guard remoteSessions.contains(where: { $0.id == remote.id &&
                $0.loginSessionID == remote.loginSessionID }) else { return nil }
            return AISessionTaskOwner(accountID: screenFrameCurrentAccountID, sessionID: remote.sessionID,
                slot: remote.deviceSlot, loginSessionID: remote.loginSessionID,
                selectionGeneration: selectionGeneration, submissionGeneration: submissionGeneration,
                displayName: remote.deviceName)
        }
        guard !selected.isEmpty, sessions.contains(where: { $0.id == selected }) else { return nil }
        return AISessionTaskOwner(accountID: screenFrameCurrentAccountID, sessionID: selected, slot: "",
            loginSessionID: "", selectionGeneration: selectionGeneration,
            submissionGeneration: submissionGeneration, displayName: UIDevice.current.model)
    }

    func isCurrentSessionTaskOwner(_ owner: AISessionTaskOwner) -> Bool { sessionTaskOwner?.id == owner.id }

    private func finishSessionTaskOperation(_ id: String, attempt: UUID? = nil,
                                            result: Result<AISessionTaskResponse, Error>) {
        guard let value = pendingSessionTaskOperations[id] else { return }
        if let attempt, !value.fence.acceptsFailure(attempt: attempt) { return }
        pendingSessionTaskOperations.removeValue(forKey: id)
        value.timeout?.cancel(); value.continuation.resume(with: result)
    }

    private func cancelSessionTaskOperations() {
        for id in Array(pendingSessionTaskOperations.keys) {
            finishSessionTaskOperation(id, result: .failure(CancellationError()))
        }
    }

    func manageSessionTasks(owner: AISessionTaskOwner,
                            request: AISessionTaskRequest) async throws -> AISessionTaskResponse {
        try Task.checkCancellation()
        guard isCurrentSessionTaskOwner(owner) else { throw CancellationError() }
        let payload = try request.payloadData()
        let key = owner.id + "|" + request.requestID
        if let previous = sessionTaskPayloadByID[key], previous != payload {
            throw AISessionTaskError.invalid("原请求编号不能用于不同任务参数")
        }
        if sessionTaskPayloadByID[key] == nil {
            sessionTaskPayloadOrder.append(key)
            if sessionTaskPayloadOrder.count > 256 {
                sessionTaskPayloadByID.removeValue(forKey: sessionTaskPayloadOrder.removeFirst())
            }
            sessionTaskPayloadByID[key] = payload
        }
        if !owner.isRemote {
            let bytes = try await backend.manageSessionTasks(request, session: owner.sessionID)
            try Task.checkCancellation()
            guard isCurrentSessionTaskOwner(owner) else { throw CancellationError() }
            return try AISessionTaskResponse.decode(bytes, request: request, sessionID: owner.sessionID)
        }
        guard let remote = selectedRemote, remoteIsOnline(remote),
              let login = await currentSessionTaskRequesterLogin(), !login.isEmpty else {
            throw AISessionTaskError.invalid("所属设备离线或设备同步未准备好，请上线后重试")
        }
        guard isCurrentSessionTaskOwner(owner), pendingSessionTaskOperations.count < 32 else {
            throw CancellationError()
        }
        let id = request.requestID
        let fence = AISessionTaskAttemptFence(owner: owner, requestID: id)
        return try await withTaskCancellationHandler {
            try Task.checkCancellation()
            return try await withCheckedThrowingContinuation { continuation in
                // 同 ID 复用时，旧 timeout/send error 只能作用于自己的 attempt。
                finishSessionTaskOperation(id, result: .failure(CancellationError()))
                pendingSessionTaskOperations[id] = PendingSessionTaskOperation(fence: fence,
                    request: request, requesterLogin: login, continuation: continuation)
                pendingSessionTaskOperations[id]?.timeout = Task { @MainActor [weak self] in
                    do { try await Task.sleep(for: .seconds(20)) } catch { return }
                    self?.finishSessionTaskOperation(id, attempt: fence.attempt,
                        result: .failure(AISessionTaskError.invalid("所属设备任务回执超时，草稿与请求编号已保留，请重试")))
                }
                Task { @MainActor [weak self] in
                    guard let self, self.isCurrentSessionTaskOwner(owner) else { return }
                    do {
                        try await self.sendSessionTaskRequest(to: remote, payload: payload, id: id)
                        // 这里只是 transport ACK；成功必须由绑定的 command_result 结算。
                    } catch {
                        self.finishSessionTaskOperation(id, attempt: fence.attempt, result: .failure(error))
                    }
                }
            }
        } onCancel: {
            Task { @MainActor [weak self] in
                self?.finishSessionTaskOperation(id, attempt: fence.attempt, result: .failure(CancellationError()))
            }
        }
    }

    private func applySessionTaskReceipt(_ response: AISessionTaskResponse, commandID: String,
                                         envelope: AIRemoteSessionTransport.Envelope) async {
        let login = await currentSessionTaskRequesterLogin()
        guard let pending = pendingSessionTaskOperations[commandID], login == pending.requesterLogin,
              pending.fence.acceptsReceipt(currentOwner: sessionTaskOwner,
                slot: envelope.fromSlot, login: envelope.fromLoginSessionID,
                session: envelope.sessionID, requestID: response.requestID),
              response.sessionID == envelope.sessionID else { return }
        do {
            let value = try response.validated(request: pending.request, sessionID: envelope.sessionID)
            finishSessionTaskOperation(commandID, result: .success(value))
        } catch { finishSessionTaskOperation(commandID, result: .failure(error)) }
    }

    private func performSessionTaskCommand(_ envelope: AIRemoteSessionTransport.Envelope) async {
        let generation = submissionGeneration, account = screenFrameCurrentAccountID
        let ownerLogin = await currentSessionTaskRequesterLogin()
        let rawID = envelope.payload.steeringRequestId ?? ""
        let id = AISessionTaskRequest.validIdentity(rawID) ? rawID : ""
        var result: [String: Any] = ["ok": false, "requestId": id, "session_id": envelope.sessionID,
            "errorCode": "invalid_input", "error": "任务参数或会话无效"]
        if let request = envelope.payload.sessionTaskRequest, ownerLogin?.isEmpty == false,
           sessions.contains(where: { $0.id == envelope.sessionID }) {
            do {
                let bytes = try await backend.manageSessionTasks(request, session: envelope.sessionID)
                guard bytes.count < 48 * 1024,
                      let value = try JSONSerialization.jsonObject(with: bytes) as? [String: Any],
                      value["requestId"] as? String == request.requestID,
                      value["session_id"] as? String == envelope.sessionID else {
                    throw AISessionTaskError.invalid("任务回执归属无效")
                }
                result = value
            } catch {
                result["errorCode"] = (error as? AIBackendError)?.code ?? "internal"
                result["error"] = String(error.localizedDescription.prefix(256))
            }
        }
        let currentLogin = await currentSessionTaskRequesterLogin()
        guard generation == submissionGeneration, account == screenFrameCurrentAccountID,
              ownerLogin == currentLogin else { return }
        #if DEBUG && targetEnvironment(simulator)
        if sessionTaskFixtureEnabled, let handler = taskTestReply { handler(envelope, result); return }
        #endif
        try? await remoteTransport.sendPayload(to: envelope, kind: "event",
            value: ["type": "command_result", "command_id": envelope.clientMessageID, "result": result])
    }

    private func toolDetailKey(_ owner: AIRemoteImageOwner, messageID: String, partID: String) -> String {
        [owner.accountID, String(submissionGeneration), owner.slot, owner.loginSessionID,
         owner.sessionID, messageID, partID].joined(separator: "|")
    }

    private func isCurrentToolDetailOwner(_ owner: AIRemoteImageOwner) -> Bool {
        owner.accountID == screenFrameCurrentAccountID && owner.selectionGeneration == selectionGeneration &&
            selectedRemote?.deviceSlot == owner.slot && selectedRemote?.loginSessionID == owner.loginSessionID &&
            selectedRemote?.sessionID == owner.sessionID
    }

    private func toolDetailPart(messageID: String, partID: String) -> AIPart? {
        for message in updatedRootMessages + messages where message.id == messageID {
            if let part = (message.sourceParts ?? message.parts).first(where: { $0.id == partID }) { return part }
        }
        return nil
    }

    private func isCurrentToolDetailPart(messageID: String, part: AIPart) -> Bool {
        guard let current = toolDetailPart(messageID: messageID, partID: part.id) else { return false }
        return current.tool == part.tool && current.state == part.state &&
            current.detailRevision == part.detailRevision && current.callID == part.callID &&
            current.detailsAvailable == part.detailsAvailable
    }

    func remoteToolDetailState(owner: AIRemoteImageOwner, messageID: String, partID: String) -> AIRemoteToolDetailsState? {
        guard isCurrentToolDetailOwner(owner) else { return nil }
        return remoteToolDetails[toolDetailKey(owner, messageID: messageID, partID: partID)]
    }

    func remoteToolDetailStates(for message: AIMessage) -> [String: String] {
        guard let owner = remoteImageOwner else { return [:] }
        return Dictionary((message.sourceParts ?? message.parts).compactMap { part -> (String, String)? in
            guard part.usesRemoteToolDetails,
                  let cached = remoteToolDetailState(owner: owner, messageID: message.sourceMessageID(for: part), partID: part.id),
                  cached.metadataIdentity == part.toolDetailIdentity, let state = cached.state else { return nil }
            return (part.id, state)
        }, uniquingKeysWith: { _, newest in newest })
    }

    private func finishToolDetail(_ id: String, result: Result<AIRemoteToolDetailPage, Error>) {
        guard let pending = pendingToolDetails.removeValue(forKey: id) else { return }
        pending.timeout?.cancel()
        pending.continuation.resume(with: result)
    }

    private func cancelAllToolDetailRequests() {
        cancelToolPreviews()
        for id in Array(pendingToolDetails.keys) { finishToolDetail(id, result: .failure(CancellationError())) }
    }

    func cancelRemoteToolDetails(owner: AIRemoteImageOwner, messageID: String, partID: String,
                                 rowDisappeared: Bool = false) {
        // 折叠分组或滚出屏幕只取消该行发起的读取。首批同步由会话持有，切换会话时统一取消。
        if rowDisappeared, toolPreviewReads.values.contains(where: {
            $0.read.owner == owner && $0.read.messageID == messageID && $0.read.partID == partID
        }) { return }
        let key = toolDetailKey(owner, messageID: messageID, partID: partID)
        let ids = pendingToolDetails.filter { $0.value.cacheKey == key }.map(\.key)
        for id in ids {
            finishToolDetail(id, result: .failure(CancellationError()))
        }
    }

    private func prepareToolDetails(owner: AIRemoteImageOwner, messageID: String, part: AIPart,
                                    refresh: Bool = false) -> String {
        let key = toolDetailKey(owner, messageID: messageID, partID: part.id)
        let identity = part.toolDetailIdentity
        if !refresh, let state = remoteToolDetails[key], state.metadataIdentity == identity { return key }
        cancelRemoteToolDetails(owner: owner, messageID: messageID, partID: part.id)
        // Reading many tools must not accumulate every historical output in RAM.
        if remoteToolDetails[key] == nil, remoteToolDetails.count >= 64,
           let evicted = remoteToolDetails.min(by: { $0.value.createdOrder < $1.value.createdOrder })?.key {
            let ids = pendingToolDetails.filter { $0.value.cacheKey == evicted }.map(\.key)
            for id in ids { finishToolDetail(id, result: .failure(CancellationError())) }
            remoteToolDetails.removeValue(forKey: evicted)
        }
        nextToolDetailCacheOrder &+= 1
        var prepared = AIRemoteToolDetailsState(epoch: UUID(), createdOrder: nextToolDetailCacheOrder,
            metadataRevision: part.detailRevision,
            metadataIdentity: identity, revision: refresh ? nil : part.detailRevision, state: refresh ? nil : part.state)
        if !refresh, let store = ReceivedCommand(owner:owner,epoch:selectedRemote?.invokeEpoch,message:messageID,part:part) {
            for field in AIRemoteToolDetailField.allCases { prepared.fields[field] = store.load(field) }
        }
        remoteToolDetails[key] = prepared
        return key
    }

    private func reconcileRemoteToolDetailRevisions() {
        guard let owner = remoteImageOwner else { return }
        // The getter uses the same original part identity as the expanded row.
        // A new revision invalidates all three fields, including in-flight pages.
        for message in messages {
            for part in message.sourceParts ?? message.parts where part.kind == "tool" {
                let key = toolDetailKey(owner, messageID: message.id, partID: part.id)
                let identity = part.toolDetailIdentity
                if let state = remoteToolDetails[key], state.metadataIdentity != identity {
                    _ = prepareToolDetails(owner: owner, messageID: message.id, part: part)
                }
            }
        }
    }

    private func cancelToolPreviews() {
        toolPreviewQueue.removeAll()
        for entry in toolPreviewReads.values { entry.task.cancel() }
        toolPreviewReads.removeAll()
    }

    private func prepareRecentToolPreviews() {
        prepareToolPreviews(Array(messages.suffix(Self.recentMessageCount)), retryFailures: true)
    }

    private func prepareToolPreviews(_ rows: [AIMessage], retryFailures: Bool = false) {
        guard pageActive, pendingRemoteSelection == nil, let remote = selectedRemote,
              remote.invokeEpoch != nil, let owner = remoteImageOwner else { return }
        // 仅对支持版本化详情的同账号设备做首屏同步。旧通道和剩余大页仍可手动读取。
        for message in rows where message.role == "assistant" {
            for part in message.parts where part.detailsAvailable == true && part.usesRemoteToolDetails {
                guard part.detailRevision?.isEmpty == false else { continue }
                let messageID = message.sourceMessageID(for: part)
                if ReceivedCommand(owner:owner,epoch:remote.invokeEpoch,message:messageID,part:part) != nil {
                    _ = prepareToolDetails(owner:owner,messageID:messageID,part:part)
                }
                guard remoteIsOnline(remote) else { continue }
                if let existing = remoteToolDetailState(owner: owner, messageID: messageID, partID: part.id),
                   existing.metadataIdentity == part.toolDetailIdentity {
                    if existing.fields.values.contains(where: { $0.loading || (!retryFailures && $0.error != nil) }) { continue }
                    if AIRemoteToolDetailField.allCases.allSatisfy({ existing.fields[$0]?.loaded == true }) { continue }
                }
                let read = ToolPreviewRead(owner: owner, generation: submissionGeneration,
                                           messageID: messageID, partID: part.id, identity: part.toolDetailIdentity)
                guard !toolPreviewQueue.contains(read), !toolPreviewReads.values.contains(where: { $0.read == read }) else { continue }
                toolPreviewQueue.append(read)
            }
        }
        // 与 64 条详情缓存相同的上界，避免恢复长历史时挤占输入和发送。
        if toolPreviewQueue.count > 64 { toolPreviewQueue.removeFirst(toolPreviewQueue.count - 64) }
        startToolPreviews()
    }

    private func startToolPreviews() {
        while toolPreviewReads.count < 3, !toolPreviewQueue.isEmpty {
            let read = toolPreviewQueue.removeFirst()
            let token = UUID()
            let task = Task { @MainActor [weak self] in
                guard let self else { return }
                defer {
                    self.toolPreviewReads[token] = nil
                    self.startToolPreviews()
                }
                guard !Task.isCancelled, self.pageActive, self.pendingRemoteSelection == nil,
                      self.submissionGeneration == read.generation, self.isCurrentToolDetailOwner(read.owner),
                      let remote = self.selectedRemote, remote.invokeEpoch != nil, self.remoteIsOnline(remote),
                      let part = self.toolDetailPart(messageID: read.messageID, partID: read.partID),
                      part.toolDetailIdentity == read.identity, part.usesRemoteToolDetails else { return }
                await self.loadRemoteToolDetails(owner: read.owner, messageID: read.messageID, part: part)
            }
            toolPreviewReads[token] = (read, task)
        }
    }

    private func sendToolDetailCommand(to remote: AIRemoteSession, id: String,
                                       query: AIRemoteToolDetailQuery) async throws {
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--ai-remote-tool-details-ui-test"),
           let handler = uiTestSupport.toolDetailCommandHandler {
            try await handler(remote, id, query)
            return
        }
        #endif
        var payload = try JSONSerialization.jsonObject(with: JSONEncoder().encode(query)) as? [String: Any] ?? [:]
        payload["action"] = "get_tool_detail"
        let data = try JSONSerialization.data(withJSONObject: payload)
        // Read requests have independent IDs and never enter the business outbox.
        try await remoteTransport.sendCommand(to: remote, encodedPayload: data, messageID: id)
    }

    private func fetchToolDetail(owner: AIRemoteImageOwner, messageID: String, part: AIPart,
                                 field: AIRemoteToolDetailField, offset: UInt64,
                                 key: String, epoch: UUID, revision: String?, state: String?) async throws -> AIRemoteToolDetailPage {
        guard isCurrentToolDetailOwner(owner), let remote = selectedRemote else { throw CancellationError() }
        guard remoteIsOnline(remote) else { throw AIBackendError(message: "所属设备当前离线，可在上线后重试") }
        let id = UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        let query = AIRemoteToolDetailQuery(requestID: UUID().uuidString, messageID: messageID, partID: part.id,
            field: field, offset: offset, limit: 4096, detailRevision: revision)
        return try await withTaskCancellationHandler {
            try Task.checkCancellation()
            return try await withCheckedThrowingContinuation { continuation in
                pendingToolDetails[id] = PendingToolDetail(owner: owner, generation: submissionGeneration,
                    cacheKey: key, epoch: epoch, query: query, tool: part.tool, callID: part.callID, state: state,
                    continuation: continuation)
                pendingToolDetails[id]?.timeout = Task { @MainActor [weak self] in
                    try? await Task.sleep(for: .seconds(20))
                    guard !Task.isCancelled else { return }
                    self?.finishToolDetail(id, result: .failure(AIBackendError(message: "读取详情超时，请重试")))
                }
                Task { @MainActor [weak self] in
                    guard let self, self.pendingToolDetails[id] != nil,
                          self.isCurrentToolDetailOwner(owner) else { return }
                    do { try await self.sendToolDetailCommand(to: remote, id: id, query: query) }
                    catch { self.finishToolDetail(id, result: .failure(error)) }
                }
            }
        } onCancel: {
            Task { @MainActor [weak self] in self?.finishToolDetail(id, result: .failure(CancellationError())) }
        }
    }

    private func readToolDetailField(owner: AIRemoteImageOwner, messageID: String, part: AIPart,
                                     field: AIRemoteToolDetailField, append: Bool) async throws {
        guard isCurrentToolDetailOwner(owner), isCurrentToolDetailPart(messageID: messageID, part: part)
        else { throw CancellationError() }
        let key = prepareToolDetails(owner: owner, messageID: messageID, part: part)
        guard var item = remoteToolDetails[key] else { return }
        var state = item.fields[field] ?? AIRemoteToolDetailFieldState()
        guard !state.loading, append ? state.hasMore : !state.loaded else { return }
        let offset = append ? state.nextOffset : 0
        let epoch = item.epoch
        state.loading = true; state.error = nil
        item.fields[field] = state; remoteToolDetails[key] = item
        do {
            let page = try await fetchToolDetail(owner: owner, messageID: messageID, part: part,
                field: field, offset: offset, key: key, epoch: epoch, revision: item.revision, state: item.state)
            try Task.checkCancellation()
            guard isCurrentToolDetailOwner(owner), var current = remoteToolDetails[key], current.epoch == epoch,
                  current.revision == nil || current.revision == page.detailRevision,
                  var value = current.fields[field] else { throw CancellationError() }
            if append, (value.nextOffset != offset || value.totalBytes != page.totalBytes) {
                throw AIRemoteToolDetailChanged()
            }
            current.revision = page.detailRevision
            current.state = page.state
            if !append { value.chunks.removeAll() }
            value.chunks.append(.init(offset: offset, sourceBytes: page.sourceBytesRead ?? 0,
                                      text: page.text ?? "", rawBase64: page.rawBase64))
            if value.chunks.count > 16 { value.chunks.removeFirst(value.chunks.count - 16) }
            value.retainedFromOffset = value.chunks.first?.offset ?? 0
            value.text = value.chunks.map(\.text).joined()
            value.rawBase64Pages = value.chunks.compactMap(\.rawBase64)
            value.loaded = true; value.loading = false; value.error = nil
            value.containsInvalidUtf8 = value.containsInvalidUtf8 || page.textIsValidUtf8 == false
            value.totalBytes = page.totalBytes ?? 0; value.nextOffset = page.nextOffset ?? 0
            value.hasMore = page.hasMore ?? false; value.sourceBytesRead = offset + (page.sourceBytesRead ?? 0)
            current.fields[field] = value; remoteToolDetails[key] = current
            if current.revision == part.detailRevision, current.state == part.state,
               let store = ReceivedCommand(owner:owner,epoch:selectedRemote?.invokeEpoch,message:messageID,part:part) {
                let snapshot = value
                Task.detached(priority:.utility) { store.save(field,snapshot) }
            }
        } catch {
            if var current = remoteToolDetails[key], current.epoch == epoch, var value = current.fields[field] {
                value.loading = false
                if !(error is CancellationError) && !(error is AIRemoteToolDetailChanged) {
                    value.error = error.localizedDescription
                }
                current.fields[field] = value; remoteToolDetails[key] = current
            }
            throw error
        }
    }

    func loadRemoteToolDetails(owner: AIRemoteImageOwner, messageID: String, part: AIPart,
                               refresh: Bool = false) async {
        guard !Task.isCancelled, isCurrentToolDetailOwner(owner), isCurrentToolDetailPart(messageID: messageID, part: part) else { return }
        let key = prepareToolDetails(owner: owner, messageID: messageID, part: part)
        // 用户在首批读取到达前展开时只订阅同一份状态，避免重复发送字段请求。
        if !refresh, remoteToolDetails[key]?.fields.values.contains(where: { $0.loading }) == true { return }
        if refresh, let remote = selectedRemote, !remoteIsOnline(remote),
           var cached = remoteToolDetails[key], cached.fields.values.contains(where: \.loaded) {
            // An offline refresh cannot replace readable warm pages with an
            // empty error card. It leaves the retained text selectable.
            for field in Array(cached.fields.keys) {
                cached.fields[field]?.error = "所属设备当前离线，正在显示已读取内容"
            }
            remoteToolDetails[key] = cached
            return
        }
        if refresh { _ = prepareToolDetails(owner: owner, messageID: messageID, part: part, refresh: true) }
        if part.detailsAvailable == false {
            _ = prepareToolDetails(owner: owner, messageID: messageID, part: part)
            setToolDetailError(owner, messageID: messageID, part: part, text: "所属设备暂未提供该工具的详情")
            return
        }
        // A changing tool may invalidate one read. Retry the first page once,
        // rather than automatically downloading a continuously growing output.
        for attempt in 0..<2 {
            do {
                for field in AIRemoteToolDetailField.allCases {
                    try Task.checkCancellation()
                    try await readToolDetailField(owner: owner, messageID: messageID, part: part, field: field, append: false)
                }
                return
            } catch is AIRemoteToolDetailChanged {
                guard isCurrentToolDetailOwner(owner), isCurrentToolDetailPart(messageID: messageID, part: part) else { return }
                _ = prepareToolDetails(owner: owner, messageID: messageID, part: part, refresh: true)
                if attempt == 1 { setToolDetailError(owner, messageID: messageID, part: part, text: "详情仍在变化，请重新加载") }
            } catch is CancellationError { return }
            catch {
                setToolDetailError(owner, messageID: messageID, part: part, text: error.localizedDescription)
                return
            }
        }
    }

    func loadMoreRemoteToolDetail(owner: AIRemoteImageOwner, messageID: String, part: AIPart,
                                  field: AIRemoteToolDetailField) async {
        do { try await readToolDetailField(owner: owner, messageID: messageID, part: part, field: field, append: true) }
        catch is AIRemoteToolDetailChanged { await loadRemoteToolDetails(owner: owner, messageID: messageID, part: part, refresh: true) }
        catch { /* 原请求的字段状态保留错误；不改别的会话或输入草稿。 */ }
    }

    private func setToolDetailError(_ owner: AIRemoteImageOwner, messageID: String, part: AIPart, text: String) {
        guard isCurrentToolDetailOwner(owner) else { return }
        let key = toolDetailKey(owner, messageID: messageID, partID: part.id)
        guard var item = remoteToolDetails[key] else { return }
        for field in AIRemoteToolDetailField.allCases where item.fields[field]?.loaded != true {
            var value = item.fields[field] ?? AIRemoteToolDetailFieldState()
            value.loading = false; value.error = text; item.fields[field] = value
        }
        remoteToolDetails[key] = item
    }

    private func applyToolDetailReceipt(_ result: Data, commandID: String,
                                        envelope: AIRemoteSessionTransport.Envelope) {
        guard result.count < 64 * 1024, let pending = pendingToolDetails[commandID], pending.generation == submissionGeneration,
              isCurrentToolDetailOwner(pending.owner),
              envelope.sessionID == pending.owner.sessionID, envelope.fromSlot == pending.owner.slot,
              envelope.fromLoginSessionID == pending.owner.loginSessionID,
              remoteToolDetails[pending.cacheKey]?.epoch == pending.epoch,
              let page = try? JSONDecoder().decode(AIRemoteToolDetailPage.self, from: result),
              page.isBound(to: pending.query, session: pending.owner.sessionID) else { return }
        if page.ok {
            guard page.isValidPage(for: pending.query, tool: pending.tool, callID: pending.callID,
                                   state: pending.state) else { return }
            finishToolDetail(commandID, result: .success(page))
        } else if page.errorCode == "busy" {
            finishToolDetail(commandID, result: .failure(AIRemoteToolDetailChanged()))
        } else {
            finishToolDetail(commandID, result: .failure(AIBackendError(
                message: page.error ?? "无法读取所属设备工具详情，请重试", code: page.errorCode)))
        }
    }

    private func remoteDisplayMessage(_ message: AIMessage) -> AIMessage {
        var parts: [AIPart] = []
        for original in message.parts {
            var part = original
            if part.kind == "image" || part.kind == "video" {
                // 所属设备的相对路径不能在本机工作区解析，否则可能显示同名的其他文件。
                part.path = nil
                parts.append(part)
                if part.attachmentID == nil && part.remoteImage == nil { parts.append(AIPart(
                    id: part.id + "-remote-placeholder", kind: "text",
                    text: part.kind == "image" ? "[图片在所属设备，暂不可跨设备预览]" :
                        "[视频在所属设备，暂不可跨设备预览]",
                    tool: nil, input: nil, output: nil, error: nil, state: nil,
                    path: nil, mimeType: nil)) }
            } else {
                parts.append(part)
            }
        }
        return AIMessage(id: message.id, role: message.role,
                         created: message.created, completed: message.completed,
                         active: message.active, parts: parts, sessionId: message.sessionId,
                         questionProjection: message.questionProjection, turnId: message.turnId).withoutReasoningText()
    }

    private func remoteHistoryMessage(_ message: AIMessage) -> AIMessage {
        let parts = message.parts.compactMap { original -> AIPart? in
            var part = original
            switch part.kind {
            case "text":
                break
            case "tool":
                // 问题和回答是会话正文；其他工具仍不跨设备发布原始参数和输出。
                if part.tool != "question" { part.input = nil; part.output = nil }
                part.error = nil
                if let callID = part.callID, callID.utf8.count > 128 { part.callID = nil }
            case "image", "video":
                part.path = nil
            default:
                return nil
            }
            return part
        }
        return AIMessage(id: message.id, role: message.role,
                         created: message.created, completed: message.completed,
                         active: message.active, parts: parts, sessionId: message.sessionId,
                         questionProjection: message.questionProjection, turnId: message.turnId)
    }

    private func remoteHistoryPayload(_ state: AIResponse) throws -> [String: Any] {
        var page = state.messages ?? []
        // 旁路更新覆盖相同 actual ID，跨设备仍发送原 messages 协议；原 state.messages 页游标不变。
        for updated in state.messageUpdates ?? [] {
            if let index = page.firstIndex(where: { $0.id == updated.id }) { page[index] = updated }
            else { page.append(updated) }
        }
        let safePage = page.map(remoteHistoryMessage)
        let encoded = try JSONEncoder().encode(safePage)
        let actualModel = state.selectedModel ?? state.model ?? ""
        let actualEffort = state.selectedReasoningEffort ?? state.reasoningEffort ?? ""
        let actualWire = state.selectedWire ?? state.wire ?? ""
        var payload: [String: Any] = ["ok": true, "session": state.session ?? "", "model": actualModel,
                "reasoningEffort": actualEffort, "wire": actualWire,
                "defaultReasoningEffort": AIModelSettings.normalizedDefaultReasoningEffort(
                    state.defaultReasoningEffort, for: actualModel,
                    advertised: state.supportedReasoningEfforts),
                "busy": state.busy ?? false, "turnId": state.turnId ?? "",
                "messages": try JSONSerialization.jsonObject(with: encoded),
                "questionMessages": try JSONSerialization.jsonObject(
                    with: JSONEncoder().encode((state.questionMessages ?? []).map(remoteHistoryMessage))),
                "permissions": try JSONSerialization.jsonObject(
                    with: JSONEncoder().encode(state.permissions ?? [])),
                "questions": try JSONSerialization.jsonObject(
                    with: JSONEncoder().encode(state.questions ?? []))]
        if state.busy == false, let terminal = state.outcome, !terminal.id.isEmpty,
           ["completed", "canceled", "error"].contains(terminal.state) {
            payload["outcome"] = ["id": terminal.id, "state": terminal.state]
        }
        // Missing metadata remains missing when relaying an older native owner;
        // the receiver may use its exact-model display fallback without us
        // claiming that an older CAPI already implements the new levels.
        if let supported = state.supportedReasoningEfforts { payload["supportedReasoningEfforts"] = supported }
        return payload
    }

    private func forgetRemoteSteeringImports(session: String) {
        let previous = remoteSteeringImports.count
        remoteSteeringImports = remoteSteeringImports.filter { $0.value.identity.session != session }
        if previous != remoteSteeringImports.count { remoteSteeringImportRevision &+= 1 }
    }

    /// Admission is bounded and conservative. Snapshot reads are native owner
    /// state, not the periodically refreshed UI session list. No file is deleted.
    private func makeRoomForRemoteSteeringImport(ownerGeneration: Int,
                                                 ownerAccount: String,
                                                 ownerLogin: String) async throws {
        for _ in 0..<3 {
            guard submissionGeneration == ownerGeneration, screenFrameCurrentAccountID == ownerAccount else {
                throw AIBackendError(message: "账号已变化，未导入补充附件")
            }
            // Only one not-yet-confirmed import may occupy space. Its existing
            // request can retry; a different request cannot displace old receipts.
            guard !remoteSteeringImports.values.contains(where: { $0.identity.acceptedOrder == nil }) else {
                throw AIBackendError(message: "上一次附件补充尚未确认，请先重试原补充内容")
            }
            guard remoteSteeringImports.count >= AISteeringImportCachePolicy.activeCapacity else { return }
            let revision = remoteSteeringImportRevision
            let entries = remoteSteeringImports.values.map(\.identity)
            var states: [String: AISteeringImportRuntimeState] = [:]
            for session in Set(entries.map(\.session)).sorted() {
                // Failed/missing snapshots cannot establish that a turn ended.
                if let snapshot = try? await backend.remoteSnapshot(session: session, limit: 1),
                   let busy = snapshot.busy, let turnId = snapshot.turnId {
                    states[session] = AISteeringImportRuntimeState(busy: busy, turnId: turnId)
                }
                guard submissionGeneration == ownerGeneration, screenFrameCurrentAccountID == ownerAccount else {
                    throw AIBackendError(message: "账号已变化，未导入补充附件")
                }
                if revision != remoteSteeringImportRevision { break }
            }
            guard revision == remoteSteeringImportRevision else { continue }
            let currentLogin = await remoteTransport.currentLoginSessionID()
            guard submissionGeneration == ownerGeneration, screenFrameCurrentAccountID == ownerAccount,
                  currentLogin == ownerLogin else {
                throw AIBackendError(message: "账号或所属设备登录状态已变化，未导入补充附件")
            }
            guard revision == remoteSteeringImportRevision else { continue }
            guard AISteeringImportCachePolicy.activeCount(entries, states: states) <
                    AISteeringImportCachePolicy.activeCapacity else {
                throw AIBackendError(message: "当前仍有较多未结束的附件任务，请等待部分任务完成后重试")
            }
            if let key = AISteeringImportCachePolicy.evictableKey(entries, states: states) {
                remoteSteeringImports.removeValue(forKey: key)
                remoteSteeringImportRevision &+= 1
            }
            guard remoteSteeringImports.count < AISteeringImportCachePolicy.capacity else {
                throw AIBackendError(message: "附件补充的确认状态尚未释放，请稍后重试")
            }
            return
        }
        throw AIBackendError(message: "所属设备任务状态正在变化，补充附件未发送，请稍后重试")
    }

    private func applyRemoteCommand(_ envelope: AIRemoteSessionTransport.Envelope) async {
        let generation = submissionGeneration
        let account = screenFrameCurrentAccountID
        let key = "\(account):\(generation):\(envelope.sessionID)"
        let receipt = key + ":\(envelope.id)"
        guard ownerCommandIDs.insert(receipt).inserted else { return }
        ownerCommandQueues[key, default: []].append(envelope)
        guard ownerCommandTasks[key] == nil else { return }
        ownerCommandTasks[key] = Task { @MainActor [weak self] in
            guard let self else { return }
            defer {
                self.ownerCommandTasks.removeValue(forKey: key)
                let abandoned = self.ownerCommandQueues.removeValue(forKey: key) ?? []
                for item in abandoned { self.ownerCommandIDs.remove(key + ":\(item.id)") }
            }
            while !Task.isCancelled, self.submissionGeneration == generation,
                  self.screenFrameCurrentAccountID == account,
                  let next = self.ownerCommandQueues[key]?.first {
                await self.performRemoteCommand(next)
                self.ownerCommandQueues[key]?.removeFirst()
                self.ownerCommandIDs.remove(key + ":\(next.id)")
            }
        }
    }

    // Both input formats use the same attachment importer and durable Agent queue.
    // Only the typed commit may settle MaiIM input, never a transport ACK.
    private func performRemoteCommand(_ envelope: AIRemoteSessionTransport.Envelope) async {
        let control = envelope.kind == "session.control"
        let native = envelope.kind == "session.input" || control
        let ownerGeneration = submissionGeneration
        let ownerAccount = screenFrameCurrentAccountID
        if native {
            guard await remoteTransport.acceptsInput(envelope),
                  ownerGeneration == submissionGeneration, ownerAccount == screenFrameCurrentAccountID,
                  let id = envelope.payload.inputRequestID, !id.isEmpty, id.utf8.count <= 96,
                  envelope.sessionID != Self.lifecycleSessionID else { return }
            if control {
                guard let action = envelope.payload.action, ["stop", "permission", "answer"].contains(action),
                      let target = action == "stop" ? envelope.payload.turnId : envelope.payload.requestID,
                      !target.isEmpty else { return }
            } else if envelope.payload.action != nil { return }
        }
        if envelope.invokeEpoch != nil {
            guard let login = envelope.ownerLogin, await remoteTransport.currentLoginSessionID() == login,
                  ownerGeneration == submissionGeneration, ownerAccount == screenFrameCurrentAccountID else { return }
        }
        defer { if !native && envelope.invokeEpoch == nil { Task { try? await remoteTransport.acknowledge(envelope.id) } } }
        if envelope.sessionID == Self.lifecycleSessionID {
            await applyRemoteLifecycleCommand(envelope)
            return
        }
        if envelope.payload.action == "get_tool_detail" {
            await performToolDetailRead(envelope)
            return
        }
        if let action = envelope.payload.action, AISessionTaskAction(rawValue: action) != nil {
            await performSessionTaskCommand(envelope)
            return
        }
        guard sessions.contains(where: { $0.id == envelope.sessionID }) else {
            if native { await remoteTransport.commitInput(envelope, outcome: .rejected) }
            return
        }
        let action = envelope.kind == "session.input" ? "prompt" : envelope.payload.action
        let isPrompt = action == "prompt" || action == "steer"
        var committed = false
        if isPrompt { remoteCommandsInProgress.insert(envelope.sessionID) }
        defer {
            if isPrompt {
                remoteCommandsInProgress.remove(envelope.sessionID)
                localSessionChanged(envelope.sessionID)
            }
        }
        var result: [String: Any] = ["ok": true]
        var steeringImportKey: String?
        var steeringDispatched = false
        var questionAnswerDispatched = false
        do {
            switch action {
            case "prompt", "steer":
                let isSteering = envelope.payload.action == "steer"
                guard let text = envelope.payload.text,
                      !text.isEmpty || !(envelope.payload.attachments ?? []).isEmpty,
                      text.utf8.count <= 16 * 1024 else {
                    throw AIBackendError(message: "消息为空或过长")
                }
                let references = envelope.payload.attachments ?? []
                guard references.count <= 10 else {
                    throw AIBackendError(message: "附件数量过多")
                }
                guard let ownLogin = await remoteTransport.currentLoginSessionID() else {
                    throw AIBackendError(message: "会话同步登录状态不可用")
                }
                let turnID = isSteering ? envelope.payload.turnId ?? "" : "input"
                let requestID = (native ? envelope.payload.inputRequestID : envelope.payload.steeringRequestId) ?? envelope.clientMessageID
                if isSteering && (turnID.isEmpty || requestID.isEmpty) {
                    throw AIBackendError(message: "补充内容缺少原任务编号，请更新发起设备")
                }
                let room = MaiCloudDriveClient.SessionRoom(
                    ownerSlot: syncDeviceSlot,
                    ownerLoginSessionID: ownLogin,
                    sessionID: envelope.sessionID)
                var images: [AIImportedFile] = []
                var videos: [AIImportedFile] = []
                var documents: [AIImportedFile] = []
                var synced: [(id: String, name: String, kind: String,
                              mimeType: String, path: String)] = []
                let importKey = [ownLogin, envelope.sessionID, turnID, requestID].joined(separator: ":")
                let referenceIDs = references.map(\.attachmentID)
                let cached = remoteSteeringImports[importKey]
                if let cached, cached.references != referenceIDs {
                    throw AIBackendError(message: "补充操作编号不能用于不同附件")
                }
                if !references.isEmpty { steeringImportKey = importKey }
                if cached == nil && !references.isEmpty {
                    try await makeRoomForRemoteSteeringImport(ownerGeneration: ownerGeneration,
                        ownerAccount: ownerAccount, ownerLogin: ownLogin)
                }
                for (index, reference) in references.enumerated() {
                    if let cached {
                        let imported = cached.files[index]
                        synced.append((reference.attachmentID, cached.names[index],
                            cached.kinds[index], cached.mimeTypes[index], imported.relativePath))
                        if imported.isImage { images.append(imported) }
                        else if imported.mimeType.hasPrefix("video/") { videos.append(imported) }
                        else { documents.append(imported) }
                        continue
                    }
                    let downloaded = try await MaiCloudDriveClient.shared
                        .downloadSessionAttachment(id: reference.attachmentID, room: room)
                    defer { try? FileManager.default.removeItem(at: downloaded.fileURL) }
                    var imported = downloaded.mediaType == "image"
                        ? try await backend.importDocument(downloaded.fileURL)
                        : try await backend.importSessionFile(
                            downloaded.fileURL, displayName: downloaded.name)
                    if !isSteering {
                        imported = try await backend.pinInputFile(imported, requestID: requestID,
                                                                 attachmentID: reference.attachmentID)
                    }
                    synced.append((reference.attachmentID, downloaded.name,
                                   downloaded.mediaType, downloaded.contentType,
                                   imported.relativePath))
                    if imported.isImage { images.append(imported) }
                    else if imported.mimeType.hasPrefix("video/") { videos.append(imported) }
                    else { documents.append(imported) }
                }
                if cached == nil && !references.isEmpty {
                    // An import awaited network/file work; recheck capacity and
                    // owner identity before the single synchronous insertion.
                    try await makeRoomForRemoteSteeringImport(ownerGeneration: ownerGeneration,
                        ownerAccount: ownerAccount, ownerLogin: ownLogin)
                    let allFiles = images + videos + documents
                    remoteSteeringImportOrder &+= 1
                    let identity = AISteeringImportCacheIdentity(key: importKey,
                        session: envelope.sessionID, turnId: turnID, order: remoteSteeringImportOrder)
                    remoteSteeringImports[importKey] = RemoteSteeringImport(identity: identity,
                        references: referenceIDs,
                        files: synced.compactMap { item in allFiles.first { $0.relativePath == item.path } },
                        names: synced.map(\.name), kinds: synced.map(\.kind),
                        mimeTypes: synced.map(\.mimeType))
                    remoteSteeringImportRevision &+= 1
                }
                let currentOwnerLogin = await remoteTransport.currentLoginSessionID()
                guard submissionGeneration == ownerGeneration,
                      screenFrameCurrentAccountID == ownerAccount,
                      currentOwnerLogin == ownLogin, !native || envelope.ownerLogin == ownLogin else {
                    throw AIBackendError(message: "账号或所属设备登录状态已变化，未发送内容")
                }
                var prompt = text
                if !documents.isEmpty {
                    prompt += "\n\n会话附件已保存到本机工作目录：\n" +
                        documents.map { "- \($0.relativePath)" }.joined(separator: "\n")
                }
                let sent: AIResponse
                if isSteering {
                    steeringDispatched = true
                    sent = try await backend.steer(AISteeringRequest(
                        session: envelope.sessionID, turnId: turnID, requestId: requestID,
                        text: prompt, images: images, videos: videos,
                        quoteMessageId: envelope.payload.quoteMessageId ?? ""))
                    if let key = steeringImportKey,
                       remoteSteeringImports[key]?.identity.acceptedOrder == nil {
                        remoteSteeringAcceptedOrder &+= 1
                        remoteSteeringImports[key]?.identity.acceptedOrder = remoteSteeringAcceptedOrder
                        remoteSteeringImportRevision &+= 1
                    }
                } else {
                    steeringDispatched = true
                    sent = try await backend.enqueue(session: envelope.sessionID, requestID: requestID, text: prompt,
                        images: images, videos: videos, quoteMessageId: envelope.payload.quoteMessageId ?? "")
                    guard let id = sent.id, !id.isEmpty else { throw AIBackendError(message: "所属设备未确认接收", definitive: false) }
                    result["user_message_id"] = id
                }
                // Queue receipts identify the persisted user row, independently of
                // whichever model turn is active when the snapshot is read.
                let acceptedID = isSteering ? sent.userMessageID : sent.id
                guard let acceptedID, !acceptedID.isEmpty else {
                    throw AIBackendError(message: "所属设备未返回消息接收编号")
                }
                result["user_message_id"] = acceptedID
                if isSteering { result["turnId"] = turnID }
                if native {
                    guard ownerGeneration == submissionGeneration, ownerAccount == screenFrameCurrentAccountID else { return }
                    await remoteTransport.commitInput(envelope, outcome: .received(acceptedID))
                    committed = true
                }
                guard !synced.isEmpty else { break }
                let latest = try? await backend.remoteSnapshot(session: envelope.sessionID, limit: 1)
                let receiptUser = try? await backend.userMessage(session: envelope.sessionID, id: acceptedID)
                if let userMessage = receiptUser {
                    if !synced.isEmpty, let latest {
                        var parts = remoteHistoryMessage(userMessage).parts
                        for item in synced {
                            if let original = userMessage.parts.first(where: {
                                $0.path == item.path && $0.kind == item.kind
                            }), let index = parts.firstIndex(where: { $0.id == original.id }) {
                                parts[index].attachmentID = item.id
                                parts[index].name = item.name
                            } else {
                                parts.append(AIPart(id: "session_attachment_" + item.id,
                                    kind: item.kind, text: item.name, tool: nil,
                                    input: nil, output: nil, error: nil, state: nil,
                                    path: nil, mimeType: item.mimeType,
                                    attachmentID: item.id, name: item.name))
                            }
                        }
                        let decorated = AIMessage(id: userMessage.id, role: userMessage.role,
                            created: userMessage.created, completed: userMessage.completed,
                            active: userMessage.active, parts: parts)
                        var payload = try remoteHistoryPayload(latest)
                        payload["messages"] = try JSONSerialization.jsonObject(
                            with: JSONEncoder().encode([decorated]))
                        payload["session_id"] = envelope.sessionID
                        let encoded = try JSONSerialization.data(withJSONObject: boundedQuestionHistoryPayload(payload))
                        do {
                            try await remoteTransport.publish(sessionID: envelope.sessionID,
                                data: encoded)
                        } catch {
                            result["warning"] = "附件已送达，正在重试发送附件信息"
                            Task {
                                for _ in 0..<5 {
                                    try? await Task.sleep(for: .seconds(2))
                                    if (try? await remoteTransport.publish(
                                        sessionID: envelope.sessionID, data: encoded)) != nil {
                                        return
                                    }
                                }
                            }
                        }
                    }
                }
            case "get_session", "set_model":
                var values = ["session": envelope.sessionID]
                if envelope.payload.action == "set_model" {
                    guard let model = envelope.payload.model, !model.isEmpty else {
                        throw AIBackendError(message: "缺少主模型编号", code: "invalid_input")
                    }
                    values["model"] = model
                    if let effort = envelope.payload.reasoningEffort {
                        guard AIModelSettings.isValidReasoningEffort(effort, for: model) else {
                            throw AIBackendError(message: "该模型不支持所选思考强度", code: "invalid_input")
                        }
                        values["reasoningEffort"] = effort
                    }
                }
                let choice = try await backend.request(envelope.payload.action ?? "", values: values)
                result = ["ok": true, "session": choice.session ?? envelope.sessionID,
                          "model": choice.model ?? "", "reasoningEffort": choice.reasoningEffort ?? "",
                          "defaultReasoningEffort": AIModelSettings.normalizedDefaultReasoningEffort(
                              choice.defaultReasoningEffort, for: choice.model ?? "",
                              advertised: choice.supportedReasoningEfforts),
                          "wire": choice.wire ?? ""]
                if let supported = choice.supportedReasoningEfforts { result["supportedReasoningEfforts"] = supported }
                localSessionChanged(envelope.sessionID)
            case "stop":
                // An expired operation must not close the current turn's camera.
                guard let turn = envelope.payload.turnId, !turn.isEmpty else {
                    throw AIBackendError(message: "停止请求缺少原任务编号")
                }
                _ = try await backend.request("stop", values: ["session": envelope.sessionID, "turnId": turn])
                if AIMobileLocalMediaRequests.shared.cameraSessionID == envelope.sessionID {
                    AIMobileLocalMediaRequests.shared.closeCamera(in: envelope.sessionID)
                }
            case "answer":
                guard let questionID = envelope.payload.requestID, !questionID.isEmpty else {
                    throw AIBackendError(message: "回答缺少原问题编号")
                }
                guard envelope.payload.attachments?.isEmpty != false else {
                    throw AIBackendError(message: "问题回答仅发送文字，附件已保留")
                }
                questionAnswerDispatched = true
                let receipt = try await backend.request("answer", values: ["session": envelope.sessionID,
                    "id": questionID, "text": envelope.payload.text ?? "",
                    "requestId": envelope.payload.inputRequestID ?? envelope.payload.steeringRequestId ?? ""])
                guard receipt.questionID == questionID else {
                    throw AIBackendError(message: "所属设备未确认原问题的回答", definitive: false)
                }
                result["question_id"] = questionID
            case "permission", "rename":
                var values = ["session": envelope.sessionID]
                if action == "permission" { values["remoteControl"] = "1" }
                if let id = envelope.payload.requestID { values["id"] = id }
                if let decision = envelope.payload.decision { values["decision"] = decision }
                if let text = envelope.payload.text { values["text"] = text }
                if let title = envelope.payload.title { values["title"] = title }
                _ = try await backend.request(envelope.payload.action ?? "", values: values)
            default:
                throw AIBackendError(message: "不支持的远端操作")
            }
        } catch {
            let unknown = (control || steeringDispatched || questionAnswerDispatched) &&
                (error as? AIBackendError)?.definitive != true
            if let key = steeringImportKey,
               remoteSteeringImports[key]?.identity.acceptedOrder == nil, !unknown {
                remoteSteeringImports.removeValue(forKey: key)
                remoteSteeringImportRevision &+= 1
            }
            result = ["ok": false, "error": error.localizedDescription]
            if let code = (error as? AIBackendError)?.code { result["errorCode"] = code }
            if unknown { result["delivery_unknown"] = true }
        }
        if control {
            guard ownerGeneration == submissionGeneration, ownerAccount == screenFrameCurrentAccountID else { return }
            let unknown = result["delivery_unknown"] as? Bool == true
            await remoteTransport.commitInput(envelope, outcome: result["ok"] as? Bool == true
                ? .applied : (unknown ? .unknown : .rejected))
            localSessionChanged(envelope.sessionID)
            return
        }
        if native {
            // Decorating history can fail after durable acceptance. Never replace
            // the canonical receipt with a later media publication error.
            if !committed, ownerGeneration == submissionGeneration, ownerAccount == screenFrameCurrentAccountID {
                let unknown = result["delivery_unknown"] as? Bool == true
                await remoteTransport.commitInput(envelope, outcome: unknown ? .unknown : .rejected)
            }
            return
        }
        try? await remoteTransport.sendPayload(
            to: envelope, kind: "event",
            value: ["type": "command_result", "command_id": envelope.clientMessageID,
                    "result": result])
    }

    private func toolDetailReadResult(_ payload: AIRemoteSessionTransport.Payload,
                                       session: String) async -> [String: Any] {
        func identifier(_ value: String?) -> String {
            guard let value, !value.isEmpty, value.utf8.count <= 128,
                  value.utf8.allSatisfy({ (48...57).contains($0) || (65...90).contains($0) ||
                      (97...122).contains($0) || $0 == 45 || $0 == 95 }) else { return "" }
            return value
        }
        let requestID = identifier(payload.steeringRequestId)
        let messageID = identifier(payload.messageId), partID = identifier(payload.partId)
        let sessionID = identifier(session)
        let field = AIRemoteToolDetailField(rawValue: payload.field ?? "")
        let offset = payload.offset ?? 0
        // Invalid values, including malformed cursors, never get echoed into an
        // oversized failure. Session identity comes from the authenticated route.
        var result: [String: Any] = ["ok": false, "requestId": requestID,
            "sessionId": sessionID, "messageId": messageID, "partId": partID,
            "field": field?.rawValue ?? "", "offset": offset,
            "errorCode": "invalid_input", "error": "工具详情请求无效"]
        if payload.toolDetailInputsAreTyped, !sessionID.isEmpty, !requestID.isEmpty,
           !messageID.isEmpty, !partID.isEmpty, let field,
           (1...4096).contains(payload.limit ?? 4096),
           payload.detailRevision == nil || payload.detailRevision?.utf8.count == 64 {
            let query = AIRemoteToolDetailQuery(requestID: requestID, messageID: messageID, partID: partID,
                field: field, offset: offset, limit: payload.limit ?? 4096, detailRevision: payload.detailRevision)
            do {
                let bytes = try await backend.toolDetail(session: sessionID, query: query)
                let page = try JSONDecoder().decode(AIRemoteToolDetailPage.self, from: bytes)
                guard bytes.count < 64 * 1024, page.isBound(to: query, session: sessionID),
                      let value = try JSONSerialization.jsonObject(with: bytes) as? [String: Any] else {
                    throw AIBackendError(message: "工具详情回执归属无效", code: "internal")
                }
                result = value
            } catch {
                result["errorCode"] = (error as? AIBackendError)?.code ?? "internal"
                result["error"] = "所属设备暂时无法读取该工具详情"
            }
        }
        return result
    }

    private func performToolDetailRead(_ envelope: AIRemoteSessionTransport.Envelope) async {
        let generation = submissionGeneration, account = screenFrameCurrentAccountID
        let result = await toolDetailReadResult(envelope.payload, session: envelope.sessionID)
        guard generation == submissionGeneration, account == screenFrameCurrentAccountID else { return }
        try? await remoteTransport.sendPayload(to: envelope, kind: "event",
            value: ["type": "command_result", "command_id": envelope.clientMessageID, "result": result])
    }

    private func applyRemoteLifecycleCommand(
        _ envelope: AIRemoteSessionTransport.Envelope) async {
        var result: [String: Any]
        do {
            switch envelope.payload.action {
            case "session_create":
                guard envelope.payload.workspacePath == nil else {
                    throw AIBackendError(message: "iPhone 只能使用本机默认工作目录")
                }
                let created = try await backend.request("create")
                guard let sessionID = created.id, !sessionID.isEmpty else {
                    throw AIBackendError(message: "新对话没有返回编号")
                }
                result = ["ok": true, "session_id": sessionID]
            case "session_delete":
                guard let target = envelope.payload.targetSessionID,
                      sessions.contains(where: { $0.id == target }) else {
                    throw AIBackendError(message: "对话已不存在")
                }
                let archiveWorkspace = URL(fileURLWithPath: workspacePath, isDirectory: true)
                _ = try await backend.request("delete", values: ["session": target])
                // Native deletion invalidates the session's core receipts too.
                forgetRemoteSteeringImports(session: target)
                await releaseScreenFrameHistory(sessionID: target, workspace: archiveWorkspace)
                deletedDraftSessions.insert(target)
                discardImportedFiles(pendingAttachments.removeValue(forKey: target) ?? [])
                drafts.removeValue(forKey: target)
                if selectedRemote == nil, selected == target {
                    selected = ""
                    messages = []
                    permissions = []
                    questions = []
                    questionMessages = []
                    updatedRootMessages = []
                    quotedMessage = nil
                    historyLoaded = true
                    scrollRequest += 1
                }
                try? await remoteTransport.deleteRoom(sessionID: target)
                if (try? await cleanupLocalSessionAttachments(target)) != nil {
                    initiallyPublishedSessions.remove(target)
                }
                result = ["ok": true, "session_id": target]
            case "session_set_workspace":
                throw AIBackendError(message: "iPhone 的对话只能使用本机应用工作目录")
            default:
                throw AIBackendError(message: "不支持的对话操作")
            }
        } catch {
            result = ["ok": false,
                      "error": String(error.localizedDescription.prefix(120))]
        }
        if envelope.invokeEpoch != nil {
            try? await remoteTransport.sendPayload(to: envelope, kind: "event", value: ["result": result])
        } else if let encoded = try? JSONSerialization.data(withJSONObject: [
            "type": "command_result", "command_id": envelope.clientMessageID,
            "result": result
        ]) {
            _ = try? await remoteTransport.sendEncoded(
                toSlot: envelope.fromSlot, toLogin: envelope.fromLoginSessionID,
                sessionID: Self.lifecycleSessionID, kind: "event",
                encodedPayload: encoded)
        }
        if result["ok"] as? Bool == true {
            if let summary = try? await backend.snapshot(session: "", limit: 0, force: true),
               let localSessions = summary.sessions {
                sessions = localSessions
            }
            let name = String(String(aiSyncDeviceDisplayName().prefix(40))
                .unicodeScalars.filter { !CharacterSet.controlCharacters.contains($0) })
            do {
                try await remoteTransport.presence(
                    deviceID: syncDeviceID, name: name.isEmpty ? "iPhone" : name,
                    sessions: sessions)
                lastRemotePresence = Date()
            } catch {
                lastRemotePresence = .distantPast
            }
        }
    }
    private func displaySessionSnapshot(_ session: String, force: Bool) async throws -> AIResponse {
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test"),
           let data = try uiTestSupport.sessionModelSnapshotHandler?(session) {
            return try JSONDecoder().decode(AIResponse.self, from: data)
        }
        #endif
        return try await backend.snapshot(session: session, limit: Self.recentMessageCount, force: force)
    }

    private func createModelChoiceSession(_ values: [String: String]) async throws -> AIResponse {
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") {
            uiTestSupport.sessionModelCreateObserver?(values)
        }
        #endif
        return try await backend.request("create", values: values)
    }

    private func refresh(force: Bool) async {
        if selectedRemote != nil { return }
        let target = selected
        let selection = selectionGeneration
        let generation = submissionGeneration
        let account = screenFrameCurrentAccountID
        func isCurrentPage() -> Bool {
            self === Self.shared && !outgoingPermanentlyInvalidated && !Task.isCancelled &&
                selectedRemote == nil && selected == target && selectionGeneration == selection &&
                submissionGeneration == generation && screenFrameCurrentAccountID == account
        }
        guard isCurrentPage() else { return }
        do {
            // 轮询只同步最近几条；旧消息由用户上滑时单独分页读取，避免又把首屏扩成 30 条。
            let result = try await displaySessionSnapshot(target, force: force)
            guard isCurrentPage() else { return }
            let choiceModel = result.selectedModel ?? result.model ?? settings.model
            let choiceSupported = result.supportedReasoningEfforts ??
                result.sessions?.first(where: { $0.id == target })?.supportedReasoningEfforts
            if let effort = result.defaultReasoningEffort {
                let resolved = AIModelSettings.normalizedDefaultReasoningEffort(
                    effort, for: choiceModel, advertised: choiceSupported)
                guard AIModelSettings.isValidReasoningEffort(resolved, for: choiceModel,
                    advertised: choiceSupported) else {
                    throw AIBackendError(message: "模型默认思考强度无效", code: "invalid_input")
                }
                sessionDefaultReasoningEffort = resolved
            }
            if let model = result.selectedModel ?? result.model { actualModelID = model }
            if let wire = result.selectedWire ?? result.wire { actualWire = wire }
            if let model = result.selectedModel {
                projectSessionConfiguration(model: model, effort: result.selectedReasoningEffort,
                    wire: result.selectedWire, supported: choiceSupported, inherited: result.defaultReasoningEffort)
            }
            if let selected = result.localGpuSelected { actualGPUSelected = selected }
            if let bytes = result.localGpuModelBytes { actualGPUModelBytes = bytes }
            if let backend = result.localGpuBackend { actualGPUBackend = backend }
            if let error = result.error { actualBackendHasError = !error.isEmpty }
            else if result.changed == true { actualBackendHasError = false }
            guard result.changed == true else { return }
            let sessionState = result.sessions?.first { $0.id == target }
            let retry = result.modelRetry.flatMap { value in
                value.matches(sessionId: target, turnId: result.turnId ?? sessionState?.turnId ?? "",
                              busy: sessionState?.busy == true) ? value : nil
            }
            if modelRetry != retry { modelRetry = retry }
            if let value = result.sessions, value != sessions { sessions = value }
            if let value = result.messages {
                let knownIDs = Set(messages.map(\.id))
                let newFailure = value.contains { message in
                    !knownIDs.contains(message.id) && message.parts.contains { part in
                        part.kind == "text" &&
                        ((part.text?.hasPrefix("Video task failed. ") == true) ||
                         (part.text?.hasPrefix("Image task failed. ") == true) ||
                         (part.text?.hasPrefix("Video task status unavailable. ") == true) ||
                         (part.text?.hasPrefix("Image task status unavailable. ") == true) ||
                         (part.text?.hasPrefix("Video output unavailable. ") == true) ||
                         (part.text?.hasPrefix("Image output unavailable. ") == true))
                    }
                }
                mergeMessages(value)
                if newFailure {
                    showTransientError("生成任务出现异常，详情见对话。", duration: .seconds(8))
                }
            }
            if let value = result.permissions, value != permissions { permissions = value }
            if let value = result.questions, value != questions { questions = value }
            if let updates = result.messageUpdates, !updates.isEmpty {
                let known = Set(messages.map(\.id))
                // 未加载过的旧 ID 仅进显示旁路，不能让下一次历史查询跳过未读取的中间页。
                mergeMessages(updates.filter { known.contains($0.id) })
                var latest = updatedRootMessages
                for message in updates {
                    latest.removeAll { $0.id == message.id }
                    latest.append(message.withoutReasoningText())
                }
                latest = Array(latest.suffix(20))
                if latest != updatedRootMessages { updatedRootMessages = latest }
            }
            if let value = result.questionMessages, value != questionMessages { questionMessages = value }
            reconcileQuestionAnswerEchoes()
            configured = result.configured ?? false
            if let detail = result.error, !detail.isEmpty {
                if detail != lastBackendError {
                    lastBackendError = detail
                    let display = detail.hasPrefix("model stream inactive")
                        ? "模型暂时没有响应，本次等待已结束。稍后可继续对话。"
                        : detail
                    showTransientError(display, duration: .seconds(8))
                }
            } else {
                lastBackendError = ""
            }
        } catch is CancellationError { }
        catch {
            guard isCurrentPage() else { return }
            showTransientError(error.localizedDescription, duration: .seconds(8))
        }
    }

    private func showNewestMessage(for session: String) async throws -> String? {
        let latest = try await backend.messagesPage(session: session, beforeId: "", limit: 1)
        guard selected == session else { return nil }
        messages = Array(latest.reversed()).map { $0.withoutReasoningText() }
        historyLoaded = true
        logAIHistoryEvent(
            """
            first-page session=\(session) count=\(latest.count) newest=\(latest.first?.id ?? "none") \
            role=\(latest.first?.role ?? "none") parts=\(latest.first?.parts.count ?? 0)
            """
        )
        return latest.first?.id
    }

    private func completeInitialPage(for session: String, newestID: String) async {
        do {
            let earlier = try await backend.messagesPage(session: session,
                                                         beforeId: newestID,
                                                         limit: Self.recentMessageCount - 1)
            guard selected == session else { return }
            mergeMessages(earlier)
            hasOlderMessages = earlier.count == Self.recentMessageCount - 1
            logAIHistoryEvent(
                """
                older-page session=\(session) added=\(earlier.count) first=\(messages.first?.id ?? "none") \
                last=\(messages.last?.id ?? "none")
                """
            )
            await refresh(force: true)
        } catch {
            logAIHistoryEvent("older-page error=\(error.localizedDescription)")
            self.error = error.localizedDescription
        }
    }

    private func mergeMessages(_ page: [AIMessage]) {
        // 快照只更新最近的有界消息页；用户已经展开的旧页必须保留。
        // 新旧页有相同稳定 ID 时替换旧行，避免重复显示。
        guard !page.isEmpty else { return }
        var merged = messages
        let previousNewestID = messages.last?.id
        var newlyAppendedCount = 0
        var changed = false
        for rawMessage in page {
            let message = rawMessage.withoutReasoningText()
            var lower = 0
            var upper = merged.count
            while lower < upper {
                let middle = (lower + upper) / 2
                if merged[middle].id < message.id { lower = middle + 1 }
                else { upper = middle }
            }
            if lower < merged.count, merged[lower].id == message.id {
                if merged[lower] != message {
                    merged[lower] = message
                    changed = true
                }
            } else {
                merged.insert(message, at: lower)
                changed = true
                if let previousNewestID, message.id > previousNewestID {
                    newlyAppendedCount += 1
                }
            }
        }
        if changed {
            // 已展开旧页时保持其起点；新消息进入末尾不能把正在阅读的旧行挤出可见窗。
            if historyWindow.limit > Self.recentMessageCount && newlyAppendedCount > 0 {
                historyWindow.extend(by: newlyAppendedCount)
            }
            messages = merged
        }
    }

    // A speculative read never advances the cursor or publishes UI state.
    // Buffer one local or in-memory page per gesture. Network reads stay on demand.
    private struct OlderRead {
        let owner: String
        let before: String
        let buffered: Bool
        let workspace: String
        let task: Task<([AIMessage], AICreatorHistoryRows), Error>
    }
    private var olderRead: OlderRead?
    private(set) var preparedHistoryRows: AICreatorHistoryRows?

    func cancelOlderRead() {
        olderRead?.task.cancel()
        olderRead = nil
    }

    private func discardHistoryPreparation() {
        cancelOlderRead()
        preparedHistoryRows = nil
    }

    func prepareOlderMessages() {
        let buffered = messages.count > visibleMessageLimit
        guard !selected.isEmpty, hasOlderVisibleMessages, buffered || selectedRemote == nil,
              let before = messages.suffix(visibleMessageLimit).first?.id else { return }
        let owner = messagePresentationBindingID
        let workspace = selectedRemote == nil ? workspacePath : ""
        if let read = olderRead, read.owner == owner, read.before == before,
           read.buffered == buffered, read.workspace == workspace { return }
        cancelOlderRead()
        let session = selected
        let count = ConversationHistoryWindow.pageSize
        // Use the same newest-first order as messagesPage. Capture only the
        // newly exposed slice, never the whole history, across the await.
        let slice = buffered ? Array(ConversationHistoryWindow().page(
            messages.dropLast(visibleMessageLimit), grouping: { $0.historyGroup }).reversed()) : nil
        olderRead = OlderRead(owner: owner, before: before, buffered: buffered, workspace: workspace,
                              task: Task { [backend] in
            try Task.checkCancellation()
            let page: [AIMessage]
            if let slice { page = slice }
            else { page = try await backend.messagesPage(session: session, beforeId: before, limit: count) }
            try Task.checkCancellation()
            let rows = try await AICreatorHistoryRows.prepare(page.reversed(), owner: owner, workspace: workspace)
            return (page, rows)
        })
    }

    private func olderRemoteHistory(_ remote: AIRemoteSession, before: String) async throws -> Data {
        #if DEBUG && targetEnvironment(simulator)
        if let page = uiTestSupport.olderRemotePage { return try page(before, Self.recentMessageCount) }
        #endif
        return try await remoteTransport.history(ownerSlot: remote.deviceSlot,
            sessionID: remote.sessionID, before: before, limit: Self.recentMessageCount)
    }

    // A page of records can collapse into a few tool rows. Both local and
    // replicated history fill the same window under the gesture load lock.
    func fillInitialHistoryWindow() async {
        guard historyWindow.limit == ConversationHistoryWindow.pageSize,
              hasOlderMessages, historyWindow.measure(messages, grouping: { $0.historyGroup }).lines < historyWindow.limit
        else { return }
        await loadOlderMessages()
    }

    func loadOlderMessages() async {
        let owner = messagePresentationBindingID
        guard loadingOlderOwner != owner, hasOlderVisibleMessages, !selected.isEmpty, !messages.isEmpty else { return }
        loadingOlderOwner = owner
        defer { if loadingOlderOwner == owner { loadingOlderOwner = nil } }
        let workspace = selectedRemote == nil ? workspacePath : ""
        let epoch = selectedRemote?.sessionEpoch
        func current() -> Bool {
            !Task.isCancelled && owner == messagePresentationBindingID &&
                epoch == selectedRemote?.sessionEpoch && workspace == (selectedRemote == nil ? workspacePath : "")
        }
        do {
            var target = historyWindow
            if historyWindow.measure(messages, grouping: { $0.historyGroup }).lines >= historyWindow.limit {
                target.extend()
            }
            // Consume a buffered prefix first. Cap work per gesture when a
            // single tool run spans many pages. A repeated cursor stops early.
            for _ in 0..<4 {
                guard current(), hasOlderVisibleMessages,
                      let before = messages.suffix(visibleMessageLimit).first?.id else { return }
                func sameHead() -> Bool {
                    current() && messages.suffix(visibleMessageLimit).first?.id == before
                }
                if messages.count <= visibleMessageLimit, let remote = selectedRemote {
                    let data = try await olderRemoteHistory(remote, before: before)
                    guard sameHead() else { return }
                    let page = try await RemoteIMBackgroundWork.parse { try JSONDecoder().decode(AIResponse.self, from: data) }
                    guard sameHead(), page.ok else { return }
                    let display = (page.messages ?? []).reversed().map(remoteDisplayMessage)
                    let rows = try await AICreatorHistoryRows.prepare(display, owner: owner, workspace: "")
                    guard sameHead() else { return }
                    preparedHistoryRows = rows
                    applyRemoteHistory(data, source: remote, older: true, decoded: page)
                } else {
                    prepareOlderMessages()
                    guard let read = olderRead else { return }
                    olderRead = nil
                    let (page, rows) = try await read.task.value
                    guard sameHead() else { return }
                    preparedHistoryRows = rows
                    if !read.buffered {
                        mergeMessages(page)
                        hasOlderMessages = page.count == ConversationHistoryWindow.pageSize
                    }
                }
                if target.limit > historyWindow.limit { historyWindow = target }
                let visible = historyWindow.measure(messages, grouping: { $0.historyGroup })
                guard visible.lines < historyWindow.limit, messages.suffix(visible.records).first?.id != before else { return }
            }
        } catch {
            guard current(), !(error is CancellationError) else { return }
            if selectedRemote != nil { showTransientError(error.localizedDescription, duration: .seconds(8)) }
            else { self.error = error.localizedDescription }
        }
    }

    func messagesForMediaPlaylist(in session: String) async -> [AIMessage] {
        guard !session.isEmpty, selected == session else { return [] }
        // A remote ID must never query an unrelated local Session with the same
        // ID. Its preview only includes already received/cached remote images.
        if selectedRemote != nil { return messages }
        var collected: [AIMessage] = []
        var before = ""
        do {
            while !Task.isCancelled {
                // 只读本地会话存储，不把旧消息装进界面；预览仍可遍历全部历史媒体。
                let page = try await backend.messagesPage(session: session,
                                                          beforeId: before, limit: 100)
                guard selected == session else { return [] }
                collected.append(contentsOf: page)
                guard page.count == 100, let oldest = page.last?.id, oldest != before else { break }
                before = oldest
            }
        } catch {
            return messages
        }
        return collected.sorted { $0.id < $1.id }
    }

    /// 打开指定会话：先读取目标最近一页，再在无动画事务中替换可见消息。
    /// 读取期间保留原会话；并发切换通过代次丢弃过时结果，失败时不清空旧画面。
    func selectConversation(_ id: String) async {
        cancelNotificationSelection()
        pendingRemoteSelection = nil
        if id.isEmpty {
            selectionGeneration &+= 1
            selectedRemote = nil
            pendingRemoteSelection = nil
            selected = ""
            projectSessionConfiguration(model: "deepseek-flash", effort: nil, wire: "responses")
            messages = []
            permissions = []
            questions = []
            questionMessages = []
            updatedRootMessages = []
            quotedMessage = nil
            historyLoaded = true
            hasOlderMessages = false
            scrollRequest += 1
            return
        }
        #if DEBUG && targetEnvironment(simulator)
        if selectUITestConversationIfNeeded(id) { return }
        #endif
        if id == selected && selectedRemote == nil {
            scrollRequest += 1
            return
        }
        selectionGeneration &+= 1
        let generation = selectionGeneration
        do {
            // 先在后台读取新会话最近一页；读取完成前保留当前消息，避免切换时闪白。
            // 一次性替换消息列表，避免“先一条、再整页”造成两次滚动和空白帧。
            let page = try await backend.messagesPage(session: id, beforeId: "",
                                                     limit: Self.recentMessageCount)
            guard generation == selectionGeneration else { return }
            var transaction = Transaction(animation: nil)
            transaction.disablesAnimations = true
            withTransaction(transaction) {
                selectedRemote = nil
                pendingRemoteSelection = nil
                selected = id
                messages = Array(page.reversed()).map { $0.withoutReasoningText() }
                historyWindow = ConversationHistoryWindow()
                permissions = []
                questions = []
                questionMessages = []
                updatedRootMessages = []
                error = ""
                quotedMessage = nil
                historyLoaded = true
                hasOlderMessages = page.count == Self.recentMessageCount
                pendingInitialPage = nil
                scrollRequest += 1
            }
            await refresh(force: true)
        } catch {
            guard generation == selectionGeneration else { return }
            // 查询失败时继续显示原会话，用户可重试；不能把可见历史清空。
            showTransientError(error.localizedDescription, duration: .seconds(8))
        }
    }
    func create() async {
        cancelNotificationSelection()
        guard !isSubmitting, !isCreatingConversation else { return }
        isCreatingConversation = true
        defer { isCreatingConversation = false }
        do {
            let result = try await backend.request("create")
            await selectConversation(result.id ?? "")
        } catch { self.error = error.localizedDescription }
    }

    private func migrateEmptyDraft(to session: String) {
        firstMessageSessionID = session
        createdEmptyDraftSessions[emptyDraftToken] = session
        emptyDraftToken = UUID()
        let files = pendingAttachments.removeValue(forKey: "") ?? []
        pendingAttachments[session, default: []].append(contentsOf: files)
        if let textDraft = drafts.removeValue(forKey: "") {
            drafts[session] = textDraft
        }
    }

    private func remoteDeviceIsOnline(_ device: AIRemoteDevice) -> Bool {
        remoteDevices.contains {
            $0.id == device.id && $0.loginSessionID == device.loginSessionID && $0.online
        }
    }

    private func finishLifecycle(_ id: String, sessionID: String?, error: Error?,
                                 definitive: Bool) {
        guard let pending = pendingLifecycle.removeValue(forKey: id) else { return }
        if definitive {
            lifecycleRetryIDs = lifecycleRetryIDs.filter { $0.value != id }
        }
        if let error {
            pending.continuation.resume(throwing: error)
        } else if let sessionID {
            pending.continuation.resume(returning: sessionID)
        } else {
            pending.continuation.resume(throwing:
                AIBackendError(message: "所属设备没有返回对话编号"))
        }
    }

    private func sendLifecycle(to slot: String, login: String, epoch: String?,
                               payload: [String: Any], fingerprint rawFingerprint: String) async throws -> String {
        let fingerprint = rawFingerprint + ":" + (epoch ?? "")
        let encodedPayload = try JSONSerialization.data(withJSONObject: payload)
        let id = lifecycleRetryIDs[fingerprint] ??
            UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        lifecycleRetryIDs[fingerprint] = id
        return try await withCheckedThrowingContinuation { continuation in
            pendingLifecycle[id] = PendingLifecycle(
                deviceSlot: slot, loginSessionID: login, continuation: continuation)
            Task { [weak self] in
                guard let self else { return }
                do {
                    _ = try await self.remoteTransport.sendEncoded(
                        toSlot: slot, toLogin: login,
                        sessionID: Self.lifecycleSessionID, kind: "command",
                        encodedPayload: encodedPayload, messageID: id, invokeEpoch: epoch)
                } catch {
                    self.finishLifecycle(id, sessionID: nil, error: error, definitive: false)
                }
                try? await Task.sleep(for: .seconds(30))
                self.finishLifecycle(id, sessionID: nil,
                    error: AIBackendError(message: "所属设备是否已执行操作尚未确定，请查看对话目录"),
                    definitive: false)
            }
        }
    }

    func createRemoteSession(on device: AIRemoteDevice,
                             workspacePath: String? = nil,
                             selectOnSuccess: Bool = true,
                             connector: Bool = false,
                             onFailure: ((String) -> Void)? = nil) async -> String? {
        // A modal creator owns its failure until the user edits or retries.
        // Publishing that error above the composer would outlive the sheet.
        func fail(_ message: String, duration: Duration = .seconds(3)) -> String? {
            if let onFailure { onFailure(message) }
            else { showTransientError(message, duration: duration) }
            return nil
        }
        if connector && !["mac", "windows"].contains(device.deviceSlot) {
            return fail("此设备不支持 Codex 连接器")
        }
        guard !remoteSessionMutationInProgress, remoteDeviceIsOnline(device) else {
            return fail("所属设备离线，无法新建对话")
        }
        remoteSessionMutationInProgress = true
        defer { remoteSessionMutationInProgress = false }
        var payload: [String: Any] = ["action": "session_create"]
        if connector { payload["backend"] = "host-codex" }
        if let workspacePath, !workspacePath.isEmpty {
            payload["workspace_path"] = workspacePath
        }
        // An uncertain native creation cannot consume a connector retry.
        let kind = connector ? "host-codex" : "native"
        let fingerprint = "create:\(kind):\(device.deviceSlot):\(device.loginSessionID):\(workspacePath ?? "")"
        do {
            let createdID = try await sendLifecycle(to: device.deviceSlot,
                login: device.loginSessionID, epoch: device.invokeEpoch, payload: payload, fingerprint: fingerprint)
            if connector && !createdID.hasPrefix("hcx_") {
                return fail("所属电脑没有返回 Codex 连接器会话，请更新桌面端")
            }
            guard selectOnSuccess else { return createdID }
            for _ in 0..<20 {
                if let session = remoteSessions.first(where: {
                    $0.deviceSlot == device.deviceSlot &&
                    $0.loginSessionID == device.loginSessionID &&
                    $0.sessionID == createdID
                }) {
                    await selectRemoteConversation(session)
                    return createdID
                }
                try? await Task.sleep(for: .milliseconds(200))
            }
            showTransientError("对话已建立，正在同步设备目录")
            return createdID
        } catch {
            return fail(error.localizedDescription, duration: .seconds(8))
        }
    }

    func deleteRemoteSession(_ session: AIRemoteSession) async -> Bool {
        guard !remoteSessionMutationInProgress, remoteIsOnline(session), !session.busy else {
            showTransientError("所属设备离线或对话仍在执行，无法删除")
            return false
        }
        remoteSessionMutationInProgress = true
        defer { remoteSessionMutationInProgress = false }
        let payload: [String: Any] = ["action": "session_delete",
                                       "target_session_id": session.sessionID]
        let fingerprint = "delete:\(session.deviceSlot):\(session.loginSessionID):\(session.sessionID)"
        do {
            _ = try await sendLifecycle(to: session.deviceSlot,
                login: session.loginSessionID, epoch: session.invokeEpoch, payload: payload, fingerprint: fingerprint)
            if selectedRemote?.id == session.id {
                selectedRemote = nil
                pendingRemoteSelection = nil
                selected = ""
                messages = []
                permissions = []
                questions = []
                questionMessages = []
                updatedRootMessages = []
                historyLoaded = true
                scrollRequest += 1
            }
            remoteSessions.removeAll { $0.id == session.id }
            return true
        } catch {
            showTransientError(error.localizedDescription, duration: .seconds(8))
            return false
        }
    }

    func renameRemoteSession(_ session: AIRemoteSession, title: String) async {
        let clean = title.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !clean.isEmpty, clean.utf16.count <= (session.isConnector ? 96 : 120),
              remoteSessions.contains(where: { $0.sameRoom(as: session) && $0.online }) else {
            showTransientError("请检查对话名称和设备连接")
            return
        }
        do {
            // The remote owner resolves the opaque connector room to a native Codex thread.
            let payload = session.isConnector
                ? ["action": "connector_command", "name": "rename", "argument": clean]
                : ["action": "rename", "title": clean]
            let id = try await enqueueRemoteCommand(to: session, payload: payload)
            remoteResultByCommandID.removeValue(forKey: id)
        } catch {
            showTransientError("未确认重命名，请检查设备目录后重试")
        }
    }

    func setRemoteSessionWorkspace(_ session: AIRemoteSession,
                                   workspacePath: String) async -> Bool {
        guard !workspacePath.isEmpty, !remoteSessionMutationInProgress,
              remoteIsOnline(session), !session.busy else {
            showTransientError("所属设备离线、对话正在执行，或工作目录为空")
            return false
        }
        remoteSessionMutationInProgress = true
        defer { remoteSessionMutationInProgress = false }
        let payload: [String: Any] = ["action": "session_set_workspace",
                                       "target_session_id": session.sessionID,
                                       "workspace_path": workspacePath]
        let fingerprint = "workspace:\(session.deviceSlot):\(session.loginSessionID):\(session.sessionID):\(workspacePath)"
        do {
            _ = try await sendLifecycle(to: session.deviceSlot,
                login: session.loginSessionID, epoch: session.invokeEpoch, payload: payload, fingerprint: fingerprint)
            return true
        } catch {
            showTransientError(error.localizedDescription, duration: .seconds(8))
            return false
        }
    }

    // 连接器控制操作走已认证的桌面命令通道，无论成功或失败均不转成 prompt。
    func submitConnectorCommand(_ command: AIConnectorCommand) -> Bool {
        guard self === Self.shared, !outgoingPermanentlyInvalidated, pendingRemoteSelection == nil,
              let owner = selectedRemote, selected == owner.sessionID,
              owner.isConnector || (command.name == "goal" && ["mac","windows"].contains(owner.deviceSlot)),
              questions.isEmpty, quotedMessage == nil, attachments(for: selected).isEmpty,
              command.validationError == nil else { return false }
        let id = "ios-command-" + UUID().uuidString.lowercased()
        if command.name == "help" {
            let help = remoteIMSlashCommands.map { "/" + $0.name + "　" + $0.label }.joined(separator: "\n\n")
            displayConnectorCommand(id, command: command, output: help)
            return true
        }
        guard remoteIsOnline(owner) else { showTransientError("所属电脑离线，命令未发送"); return false }
        guard pendingConnectorCommands.count < 8 else { showTransientError("请等待已有命令完成"); return false }
        let payload = ["action": owner.isConnector ? "connector_command" : "agent_command", "requestId": id,
                       "name": command.name, "argument": command.argument]
        pendingConnectorCommands[id] = command
        Task { @MainActor [weak self] in
            guard let self, self.pendingConnectorCommands[id] != nil, self === Self.shared else { return }
            do {
                let bytes = try JSONEncoder().encode(payload)
                try await self.remoteTransport.sendCommand(to: owner, encodedPayload: bytes, messageID: id)
            } catch {
                self.finishConnectorCommand(id, result: ["error": error.localizedDescription])
            }
        }
        // 传输层确认只代表入箱。切换房间后丢弃回执，失败与超时均不自动重放。
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .seconds(32))
            self?.finishConnectorCommand(id, result: ["error": "所属电脑未确认命令，请先检查会话状态"])
        }
        return true
    }

    private func finishConnectorCommand(_ id: String, result: [String: Any]) {
        guard let command = pendingConnectorCommands.removeValue(forKey: id), self === Self.shared else { return }
        let ok = result["ok"] as? Bool == true
        if ok && command.name == "clear" && result["cleared"] as? Bool == true { clearConnectorHistory() }
        let output = result[ok ? "text" : "error"] as? String ?? "未收到有效的命令结果"
        displayConnectorCommand(id, command: command, output: output)
    }

    private func displayConnectorCommand(_ id: String, command: AIConnectorCommand, output: String) {
        let stamp = max(Int64(Date().timeIntervalSince1970 * 1000), (connectorRows.last?.created ?? 0) + 1)
        func row(_ suffix: String, _ role: String, _ text: String) -> AIMessage {
            let key = id + suffix
            return AIMessage(id: key, role: role, created: stamp, completed: stamp, active: false,
                parts: [AIPart(id: key, kind: "text", text: text)])
        }
        connectorRows = Array(connectorRows.suffix(22)) + [row("-0", "user", command.input), row("-1", "assistant", output)]
        scrollRequest += 1
    }

    private func clearConnectorHistory() {
        cancelAllToolDetailRequests()
        messages = []
        updatedRootMessages = []
        questionMessages = []
        permissions = []
        questions = []
        quotedMessage = nil
        connectorRows = []
        hasOlderMessages = false
        pendingConnectorCommands = pendingConnectorCommands.filter { $0.value.name == "clear" }
        scrollRequest += 1
    }

    private func enqueueRemoteCommand(to remote: AIRemoteSession,
                                      payload: [String: Any],
                                      optimisticID: String? = nil) async throws -> String {
        let encoded = try JSONSerialization.data(withJSONObject: payload, options: .sortedKeys)
        let digest = SHA256.hash(data: encoded).map { String(format: "%02x", $0) }.joined()
        let fingerprint = [remote.deviceSlot, remote.loginSessionID,
                           remote.sessionID, digest].joined(separator: ":")
        // A read must get a fresh receipt ID after timeout/reconnect. Mutating
        // commands retain their explicit retry ID for owner-side deduplication.
        let id = (payload["action"] as? String == "get_session" ? nil : remoteRetryIDByFingerprint[fingerprint]) ??
            UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        remoteRetryIDByFingerprint[fingerprint] = id
        pendingRemoteCommands[id] = Date()
        // Hash the user operation before adding the retry-specific wire identity.
        var wire = payload
        let connectorRename = payload["action"] as? String == "connector_command" && payload["name"] as? String == "rename"
        if connectorRename {
            wire["requestId"] = id
            pendingRenameOwners[id] = remote
        } else if payload["action"] as? String == "rename" {
            pendingRenameOwners[id] = remote
        }
        if let action = payload["action"] as? String, ["set_model", "get_session"].contains(action) {
            latestModelCommandByRemote[remote.id] = id
            pendingModelOwners[id] = PendingModelChoice(owner: remote, action: action, model: payload["model"] as? String,
                reasoningEffort: payload["reasoningEffort"] as? String,
                generation: submissionGeneration, account: screenFrameCurrentAccountID)
        }
        if let attachments = payload["attachments"] as? [[String: String]],
           !attachments.isEmpty { attachmentRemoteCommands.insert(id) }
        remoteFingerprintByCommandID[id] = fingerprint
        remoteDeliveryPendingIDs.insert(id)
        defer { remoteDeliveryPendingIDs.remove(id) }
        if payload["action"] as? String == "prompt",
           let text = payload["text"] as? String {
            remoteDraftByCommandID[id] = text
            if let optimisticID { remoteOptimisticByCommandID[id] = optimisticID }
        }
        do {
            let data = connectorRename ? try JSONSerialization.data(withJSONObject: wire) : encoded
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test"),
               let handler = uiTestSupport.sessionModelCommandHandler { try await handler(remote, id, wire) }
            else { try await remoteTransport.sendCommand(to: remote, encodedPayload: data, messageID: id) }
            #else
            try await remoteTransport.sendCommand(to: remote, encodedPayload: data, messageID: id)
            #endif
        } catch {
            if remoteResultByCommandID[id] == nil { throw error }
        }
        guard pendingRemoteCommands[id] != nil || remoteResultByCommandID[id] != nil else {
            throw AIBackendError(message: "操作状态未知，请先查看所属设备的会话记录")
        }
        return id
    }
    private func finishRemoteSteering(_ id: String, result: Result<String, Error>) {
        remoteSteeringConfirmations.removeValue(forKey: id)?.continuation.resume(with: result)
    }

    private func acceptInputReceipt(_ receipt: AIRemoteSessionTransport.InputReceipt, for id: String,
                                    owner: AIRemoteSession) {
        guard receipt.request_id == id, let pending = remoteSteeringConfirmations[id],
              pending.remote.id == owner.id, pending.remote.sessionEpoch == owner.sessionEpoch,
              pending.remote.loginSessionID == owner.loginSessionID, let result = receipt.result else { return }
        guard result.action == pending.control, result.target_id == pending.target else { return }
        if let action = pending.control, receipt.state == "applied", result.ok, let target = pending.target {
            guard action != "answer" || result.question_id == target else { return }
            finishRemoteSteering(id, result: .success(target))
        } else if pending.control == nil, receipt.state == "received", result.ok,
                  let message = result.user_message_id, !message.isEmpty {
            finishRemoteSteering(id, result: .success(message))
        } else if !result.ok {
            finishRemoteSteering(id, result: .failure(AIBackendError(
                message: receipt.state == "rejected" ? "所属设备拒绝了操作" : "接收状态未知，请先核对原会话",
                definitive: receipt.state == "rejected")))
        }
    }

    /// Keep the stable input ID through both push and lookup. Control operations
    /// still require their own scoped command parameters.
    private func sendRemoteSteering(to remote: AIRemoteSession,
                                    payload: [String: Any], questionID: String? = nil,
                                    onForwarded: (@MainActor () async -> Void)? = nil) async throws -> String {
        let encoded = try JSONSerialization.data(withJSONObject: payload, options: .sortedKeys)
        let text = payload["text"] as? String ?? ""
        let action = payload["action"] as? String ?? ""
        let control = !remote.isConnector && ["stop", "permission", "answer"].contains(action) ? action : nil
        let target = control.flatMap { payload[$0 == "stop" ? "turnId" : "id"] as? String }
        if control != nil {
            guard remote.controlsVersion == 1, remote.sessionEpoch?.isEmpty == false,
                  target?.isEmpty == false, payload["attachments"] == nil else {
                throw AIBackendError(message: "请更新所属设备并重新打开会话后操作")
            }
        }
        let useMaiIM = control != nil || (remote.sessionEpoch?.isEmpty == false && action == "prompt" &&
            (remote.inputParts == 1 || ((payload["quoteMessageId"] as? String ?? "").isEmpty && payload["attachments"] == nil)) &&
            text.utf8.count <= 16384)
        let id = (useMaiIM ? payload["requestId"] as? String : nil) ??
            UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
        let requestID = useMaiIM ? id : nil
        guard remoteSteeringConfirmations[id] == nil else {
            throw AIBackendError(message: "原消息仍在等待确认", definitive: false)
        }
        let attempt = UUID()
        return try await withCheckedThrowingContinuation { continuation in
            remoteSteeringConfirmations[id] = RemoteSteeringConfirmation(
                attempt: attempt, remote: remote, questionID: questionID, control: control, target: target, continuation: continuation)
            Task { @MainActor [weak self] in
                guard let self, remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                #if DEBUG && targetEnvironment(simulator)
                // Substitute the owned peer only. Decode its typed answer receipt normally.
                if control == "answer", ProcessInfo.processInfo.arguments.contains("--ai-question-remote-echo-ui-test"),
                   let handler = self.uiTestSupport.remoteQuestionCommandHandler {
                    do {
                        try await handler(remote, id, payload)
                        guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                        await onForwarded?()
                    } catch {
                        guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                        finishRemoteSteering(id, result: .failure(error))
                    }
                    return
                }
                #endif
                if requestID != nil {
                    // A lost submit response may follow a successful host commit.
                    // Look up that request only. Never resubmit the prompt here.
                    do {
                        if let receipt = try await remoteTransport.sessionInput(remote, requestID: id, input: encoded) {
                            guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                            await onForwarded?()
                            acceptInputReceipt(receipt, for: id, owner: remote)
                        }
                    } catch let rejection as AIBackendError where rejection.code != nil {
                        guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                        // An explicit admission rejection can release the queue immediately.
                        finishRemoteSteering(id, result: .failure(AIBackendError(
                            message: rejection.code == "QUEUE_FULL" ? "设备收件箱已满，请稍后重试" : "会话已变化，请核对原消息",
                            definitive: rejection.code == "QUEUE_FULL")))
                        return
                    } catch {
                        // Transport failure is ambiguous. Only lookup can resolve it.
                    }
                    for delay in [3, 12] {
                        try? await Task.sleep(for: .seconds(delay))
                        guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                        if let receipt = try? await remoteTransport.sessionInput(remote, requestID: id, input: nil) {
                            acceptInputReceipt(receipt, for: id, owner: remote)
                        }
                    }
                    return
                }
                do {
                    try await remoteTransport.sendCommand(to: remote, encodedPayload: encoded, messageID: id)
                    guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                    await onForwarded?()
                } catch {
                    guard remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                    finishRemoteSteering(id, result: .failure(AIBackendError(
                        message: error.localizedDescription, definitive: false)))
                }
            }
            Task { @MainActor [weak self] in
                try? await Task.sleep(for: .seconds(30))
                guard let self, remoteSteeringConfirmations[id]?.attempt == attempt else { return }
                finishRemoteSteering(id, result: .failure(AIBackendError(
                    message: control != nil ? "所属设备尚未确认操作，请先核对原会话" :
                        "所属设备尚未确认接收，消息已保留",
                    definitive: false)))
            }
        }
    }

    private func outgoingConversationID(session: String, remote: AIRemoteSession?) -> String {
        if let remote {
            let data = (try? JSONEncoder().encode([remote.deviceSlot, remote.loginSessionID, remote.sessionID])) ?? Data()
            return "remote:" + SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        }
        return "local:" + session
    }

    /// Question receipts name the original question, while ordinary sends name a
    /// new message. Match captured owner/message/part identity, never answer text;
    /// two deliberate sends with identical text must remain independent.
    private func hasCanonicalQuestionAnswer(_ question: AIQuestion) -> Bool {
        guard let partID = question.partId, !partID.isEmpty else { return false }
        return (messages + questionMessages + updatedRootMessages).contains { message in
            if let messageID = question.messageId, !messageID.isEmpty, message.id != messageID { return false }
            // Child-task questions keep their source session when projected into a parent.
            if let session = question.sessionId, let actual = message.sessionId, session != actual { return false }
            return message.parts.contains { $0.id == partID && $0.questionAnswer != nil }
        }
    }

    private func outgoingEntryHasCanonicalHistory(_ entry: AIOutgoingMessageQueueEntry) -> Bool {
        guard entry.state == .accepted, entry.owner.accountID == screenFrameCurrentAccountID,
              entry.owner.workspaceID == "assistant",
              entry.owner.conversationID == outgoingConversationID(session: selected, remote: selectedRemote),
              let receiptID = entry.acceptedMessageID,
              let payload = try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData)
        else { return false }
        if let questionID = payload.questionID {
            guard entry.binding?.mode == .answer, entry.binding?.questionID == questionID,
                  receiptID == questionID, let question = payload.question, question.id == questionID
            else { return false }
            return hasCanonicalQuestionAnswer(question)
        }
        return messages.contains { $0.id == receiptID }
    }

    var visibleOutgoingRows: [AIOutgoingMessageRow] {
        let conversation = outgoingConversationID(session: selected, remote: selectedRemote)
        return outgoingEntries.compactMap { entry in
            let retryAttempt = outgoingRetryAttempts[entry.id, default: 0]
            guard entry.owner.accountID == screenFrameCurrentAccountID,
                  entry.owner.conversationID == conversation,
                  !outgoingEntryHasCanonicalHistory(entry),
                  let payload = try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData)
            else { return nil }
            // Keep unresolved messages in their original conversation. The shared
            // bubble owns the only retry control and disappears on canonical echo.
            if payload.questionID != nil, entry.state == .accepted, acceptedQuestionAnswers[entry.id] != nil { return nil }
            return AIOutgoingMessageRow(entry: entry, payload: payload,
                allowsRetry: retryAttempt == 0 && entry.allowsExplicitRetry(hostEpoch: outgoingCurrentEpoch),
                automaticRetryAttempt: retryAttempt, localURLs: outgoingFileURLs)
        }
    }

    // Quick screenshots and original voice are standalone messages. The
    // presentation lease, including login and selection generation, must
    // survive the asynchronous import before either can enter the outbox.
    private func sendStandaloneMedia(owner: String, importing: () async -> AIImportedFile?) async -> Bool {
        guard pageActive, messagePresentationBindingID == owner, ready,
              pendingRemoteSelection == nil, questions.isEmpty else { return false }
        let target = importTarget()
        guard let file = await importing() else { return false }
        guard pageActive, ready, messagePresentationBindingID == owner, importTarget() == target,
              pendingRemoteSelection == nil, questions.isEmpty, !Task.isCancelled else {
            discardImportedFile(file)
            return false
        }
        let accepted = await enqueueMessage("", expectedSession: selected, standaloneAttachment: file).value
        if !accepted { discardImportedFile(file) }
        return accepted
    }

    func sendScreenshot(_ screenshot: RemoteIMImageFile, owner: String) async -> Bool {
        await sendStandaloneMedia(owner: owner) {
            selectedRemote == nil ? await importFile(screenshot.fileURL) : await importSessionFile(screenshot.fileURL)
        }
    }

    func sendConnectorVoice(_ recording: RemoteIMVoiceRecording, owner: String) async -> Bool {
        guard selectedRemote?.isConnector == true else { return false }
        return await sendStandaloneMedia(owner: owner) {
            // The desktop can distinguish a voice hold from an ordinary M4A document
            // without trusting a phone path or putting audio in the command text.
            var file = try? await backend.importSessionFile(recording.fileURL,
                displayName: "codex-voice-\(UUID().uuidString).m4a")
            file?.voiceSeconds = max(1, recording.durationSeconds)
            return file
        }
    }

    /// 在点击的 MainActor 调用栈中捕获目标和顺序；收据只确认本地已持久入队，不冒充模型接收。
    func enqueueMessage(_ text: String, expectedSession: String? = nil,
                        standaloneAttachment: AIImportedFile? = nil) -> Task<Bool, Never> {
        let session = selected
        let draftFiles = standaloneAttachment.map { [$0] } ?? pendingAttachments[selectedRemote.map(remoteDraftKey) ?? session] ?? []
        guard !outgoingPermanentlyInvalidated, ready, expectedSession == nil || expectedSession == session,
              !screenFrameCurrentAccountID.isEmpty, !workspacePath.isEmpty,
              !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !draftFiles.isEmpty else {
            return Task { false }
        }
        let intakeID = UUID()
        let conversation = outgoingConversationID(session: session, remote: selectedRemote)
        let queuedQuestionIDs = Set(outgoingEntries.filter {
            $0.owner.accountID == screenFrameCurrentAccountID && $0.owner.conversationID == conversation
        }.compactMap { (try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: $0.payloadData))?.questionID })
        let question = questions.sorted {
            ($0.asked ?? 0) == ($1.asked ?? 0) ? $0.id < $1.id : ($0.asked ?? 0) < ($1.asked ?? 0)
        }.first { !queuedQuestionIDs.contains($0.id) && questionAnswerReservations[questionReservationKey(session: session,
            remote: selectedRemote, questionID: $0.id)] == nil }
        if question != nil, text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            showTransientError("请输入回答文字，附件仍保留在输入栏")
            return Task { false }
        }
        if let question {
            let key = questionReservationKey(session: session, remote: selectedRemote, questionID: question.id)
            questionAnswerReservations[key] = intakeID
            questionAnswerReservationOrder.removeAll { $0 == key }
            questionAnswerReservationOrder.append(key)
            while questionAnswerReservationOrder.count > 128 {
                questionAnswerReservations.removeValue(forKey: questionAnswerReservationOrder.removeFirst())
            }
        }
        // question 工具只接受文字；引用和媒体留在原草稿，不能随回答被悄悄消费或删除。
        let files = question == nil ? draftFiles : []
        var answer: AsyncStream<Bool>.Continuation!
        let stream = AsyncStream<Bool>(bufferingPolicy: .bufferingNewest(1)) { answer = $0 }
        for file in files { outgoingIntakeProtection[file.relativePath, default: 0] += 1 }
        outgoingIntakes.append(OutgoingIntake(id: intakeID, account: screenFrameCurrentAccountID,
            workspace: workspacePath, session: session, remote: selectedRemote, emptyToken: emptyDraftToken,
            text: text, quote: question == nil && standaloneAttachment == nil ? quotedMessage?.id ?? "" : "", files: files,
            questionID: question?.id, question: question, result: answer))
        if outgoingIntakeTask == nil {
            outgoingIntakeTask = Task { @MainActor [weak self] in await self?.receiveOutgoingIntakes() }
        }
        return Task { for await value in stream { return value }; return false }
    }

    private func questionReservationKey(session: String, remote: AIRemoteSession?, questionID: String) -> String {
        screenFrameCurrentAccountID + ":" + outgoingConversationID(session: session, remote: remote) + ":" + questionID
    }

    /// 普通调用复用同一个队列；UI 直接用同步 enqueueMessage 保持点击顺序。
    func sendMessage(_ text: String, expectedSession: String? = nil) async -> Bool {
        await enqueueMessage(text, expectedSession: expectedSession).value
    }

    private func receiveOutgoingIntakes() async {
        defer { outgoingIntakeTask = nil }
        while !outgoingIntakes.isEmpty {
            let intake = outgoingIntakes.removeFirst()
            var accepted = false
            do {
                guard !outgoingPermanentlyInvalidated, self === Self.shared, intake.account == screenFrameCurrentAccountID,
                      intake.workspace == workspacePath else { throw AIBackendError(message: "原账号已切换，内容未发送") }
                var session = intake.session
                if intake.remote == nil && session.isEmpty {
                    if let created = createdEmptyDraftSessions[intake.emptyToken] { session = created }
                    else {
                        let created = try await backend.request("create")
                        guard let id = created.id, !id.isEmpty else { throw AIBackendError(message: "会话尚未建立") }
                        session = id
                        createdEmptyDraftSessions[intake.emptyToken] = id
                        if selected.isEmpty && emptyDraftToken == intake.emptyToken {
                            migrateEmptyDraft(to: id)
                            selected = id
                            historyLoaded = true
                        }
                    }
                }
                guard !deletedDraftSessions.contains(session), self === Self.shared,
                      intake.account == screenFrameCurrentAccountID else { throw AIBackendError(message: "原会话已关闭") }
                let pump = try await ensureOutgoingPump()
                let owner = AIOutgoingMessageQueueOwner(accountID: intake.account, workspaceID: "assistant",
                    conversationID: outgoingConversationID(session: session, remote: intake.remote))
                let remote = intake.remote.map { AIOutgoingMessagePayload.RemoteOwner(
                    slot: $0.deviceSlot, login: $0.loginSessionID, session: $0.sessionID, sessionEpoch: $0.sessionEpoch) }
                var payload = AIOutgoingMessagePayload(text: intake.text, quotedMessageID: intake.quote,
                    files: intake.files.map(AIOutgoingMessagePayload.File.init), localSession: session,
                    emptyDraftToken: nil, remote: remote)
                payload.questionID = intake.questionID
                payload.question = intake.question
                let prior = try await pump.queue.entries(for: owner)
                let failedIDs = Set(prior.filter { entry in
                    guard entry.state == .failed, !entry.everUnknown, entry.binding?.mode != .answer,
                          outgoingRetryAttempts[entry.id, default: 0] == 0,
                          let old = try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData)
                    else { return false }
                    return old.questionID == nil
                }.map(\.id))
                _ = try await pump.queue.enqueue(owner: owner,
                    payloadData: JSONEncoder().encode(payload), id: intake.id, retryFailedIDs: failedIDs)
                pump.resetAutomaticRetryBudget(for: failedIDs)
                // 拥有原文件/截图引用的队列先落盘，才从该次草稿分离附件；不删除实际像素。
                await pump.publish()
                let draftKey = intake.remote.map(remoteDraftKey) ?? session
                let identities = Set(intake.files.map(\.attachmentIdentity))
                pendingAttachments[draftKey]?.removeAll { identities.contains($0.attachmentIdentity) }
                if pendingAttachments[draftKey]?.isEmpty == true { pendingAttachments.removeValue(forKey: draftKey) }
                if quotedMessage?.id == intake.quote && selected == session { quotedMessage = nil }
                accepted = true
                scrollRequest += 1
                pump.wake(owner)
            } catch {
                if let questionID = intake.questionID {
                    let key = questionReservationKey(session: intake.session, remote: intake.remote, questionID: questionID)
                    if questionAnswerReservations[key] == intake.id { questionAnswerReservations.removeValue(forKey: key) }
                }
                if self === Self.shared, intake.account == screenFrameCurrentAccountID {
                    showTransientError("内容尚未保存到发送队列，请保留草稿后重试", duration: .seconds(8))
                }
            }
            for file in intake.files {
                let remaining = (outgoingIntakeProtection[file.relativePath] ?? 1) - 1
                if remaining > 0 { outgoingIntakeProtection[file.relativePath] = remaining }
                else { outgoingIntakeProtection.removeValue(forKey: file.relativePath) }
            }
            intake.result.yield(accepted)
            intake.result.finish()
        }
    }

    private func ensureOutgoingPump() async throws -> AIOutgoingMessagePump {
        let account = screenFrameCurrentAccountID
        let workspace = workspacePath
        guard !outgoingPermanentlyInvalidated, self === Self.shared, !account.isEmpty, !workspace.isEmpty else {
            throw AIBackendError(message: "原账号或工作区不可用")
        }
        let epoch = await backend.runtimeEpoch()
        let identity = account + "\u{1f}" + workspace
        guard !outgoingPermanentlyInvalidated, self === Self.shared, account == screenFrameCurrentAccountID, workspace == workspacePath else {
            throw AIBackendError(message: "原账号已切换")
        }
        if let pump = outgoingPump, outgoingQueueIdentity == identity {
            outgoingCurrentEpoch = epoch
            try await pump.queue.updateHostEpoch(epoch)
            return pump
        }
        let url = URL(fileURLWithPath: workspace, isDirectory: true)
            .deletingLastPathComponent().appendingPathComponent("outgoing-messages.json")
        let queue = try AIOutgoingMessageQueue(fileURL: url, accountID: account, workspaceID: "assistant", hostEpoch: epoch)
        let pump = AIOutgoingMessagePump(queue: queue,
            prepare: { [weak self] entry in
                guard let self else { throw CancellationError() }
                return try await self.prepareOutgoing(entry)
            }, bind: { [weak self] entry in
                guard let self else { throw CancellationError() }
                return try await self.bindOutgoing(entry)
            }, deliver: { [weak self] entry in
                guard let self else { throw CancellationError() }
                return try await self.deliverOutgoing(entry)
            }, failure: { [weak self] entry, error in
                guard let self else { return .unknown }
                return await self.outgoingFailure(entry, error: error)
            }, changed: { [weak self] entries in
                guard let self, !self.outgoingPermanentlyInvalidated, self === Self.shared, self.screenFrameCurrentAccountID == account,
                      self.workspacePath == workspace else { return }
                self.publishOutgoingEntries(entries)
            }, accepted: { [weak self] entry in
                guard let self, !self.outgoingPermanentlyInvalidated, self === Self.shared, self.screenFrameCurrentAccountID == account,
                      self.workspacePath == workspace else { return }
                if let payload = try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData),
                   let questionID = payload.questionID {
                    if let question = payload.question {
                        self.acceptedQuestionAnswers[entry.id] = AcceptedQuestionAnswer(owner: entry.owner,
                            question: question, text: payload.text)
                        self.acceptedQuestionAnswerOrder.removeAll { $0 == entry.id }
                        self.acceptedQuestionAnswerOrder.append(entry.id)
                        while self.acceptedQuestionAnswerOrder.count > 64 {
                            self.acceptedQuestionAnswers.removeValue(forKey: self.acceptedQuestionAnswerOrder.removeFirst())
                        }
                    }
                    if entry.owner.conversationID == self.outgoingConversationID(session: self.selected, remote: self.selectedRemote) {
                        self.questions.removeAll { $0.id == questionID }
                    }
                }
                if self === Self.shared, self.screenFrameCurrentAccountID == account {
                    #if DEBUG && targetEnvironment(simulator)
                    if self.uiTestSupport.steeringHandler == nil { await self.refresh(force: true) }
                    #else
                    await self.refresh(force: true)
                    #endif
                    self.scrollRequest += 1
                }
                // History may arrive before or after its ACK. Use the same identity
                // rule for rendering and durable retirement in either order.
                self.reconcileQuestionAnswerEchoes()
                if self.outgoingEntryHasCanonicalHistory(entry) {
                    _ = try? await queue.removeAccepted(id: entry.id, expectedRevision: entry.revision)
                }
                if let current = self.outgoingPump { await current.publish() }
            }, forwardsWithoutWaiting: { $0.conversationID.hasPrefix("remote:") },
            retryChanged: { [weak self] id, attempt in
                guard let self, self === Self.shared, self.screenFrameCurrentAccountID == account,
                      self.workspacePath == workspace, !self.outgoingPermanentlyInvalidated else { return }
                if attempt == 0 { self.outgoingRetryAttempts.removeValue(forKey: id) }
                else { self.outgoingRetryAttempts[id] = attempt }
            })
        outgoingQueueIdentity = identity
        outgoingCurrentEpoch = epoch
        outgoingQueue = queue
        outgoingPump = pump
        _ = try await queue.load()
        await pump.publish()
        return pump
    }

    private func checkedOutgoingPayload(_ entry: AIOutgoingMessageQueueEntry) throws -> AIOutgoingMessagePayload {
        guard !outgoingPermanentlyInvalidated, self === Self.shared, entry.owner.accountID == screenFrameCurrentAccountID,
              entry.owner.workspaceID == "assistant", !workspacePath.isEmpty else { throw CancellationError() }
        let payload = try JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData)
        if let remote = payload.remote {
            guard let target = remoteSessions.first(where: { $0.deviceSlot == remote.slot && $0.loginSessionID == remote.login &&
                $0.sessionID == remote.session }),
                  entry.owner.conversationID == outgoingConversationID(session: target.sessionID, remote: target)
            else { throw AIBackendError(message: "原设备或登录状态已变化") }
            // Check before preparation as well as delivery, so stale drafts
            // cannot import attachments into a replacement room either.
            guard remote.sessionEpoch == nil || remote.sessionEpoch == target.sessionEpoch else {
                throw AIBackendError(message: "原会话已更换，请先核对消息", definitive: false)
            }
        } else if deletedDraftSessions.contains(payload.localSession) {
            throw AIBackendError(message: "原会话已关闭", code: "not_found")
        } else if entry.owner.conversationID != outgoingConversationID(session: payload.localSession, remote: nil) {
            throw AIBackendError(message: "发送队列与原会话不匹配")
        }
        return payload
    }

    private func publishOutgoingEntries(_ entries: [AIOutgoingMessageQueueEntry]) {
        let old = outgoingEntries.flatMap {
            (try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: $0.payloadData)
                .importedFiles(workspace: workspacePath)) ?? []
        }
        var files: [AIImportedFile] = []
        var localURLs: [String: URL] = [:]
        for entry in entries where entry.owner.accountID == screenFrameCurrentAccountID {
            guard let payload = try? JSONDecoder().decode(AIOutgoingMessagePayload.self, from: entry.payloadData),
                  let imported = try? payload.importedFiles(workspace: workspacePath) else { continue }
            files.append(contentsOf: imported)
            for (index, file) in imported.enumerated() {
                let url = URL(fileURLWithPath: workspacePath, isDirectory: true).appendingPathComponent(file.relativePath)
                localURLs[file.relativePath] = url
                guard let remote = payload.remote, payload.remoteAttachmentIDs.indices.contains(index) else { continue }
                let key = SentAttachment(account: entry.owner.accountID, slot: remote.slot, login: remote.login,
                                         session: remote.session, id: payload.remoteAttachmentIDs[index])
                if sentAttachmentURLs.updateValue(url, forKey: key) == nil {
                    sentAttachmentOrder.append(key)
                    if sentAttachmentOrder.count > 128 {
                        sentAttachmentURLs.removeValue(forKey: sentAttachmentOrder.removeFirst())
                    }
                }
            }
        }
        outgoingFileURLs = localURLs
        outgoingEntries = entries
        let confirmed = entries.filter(outgoingEntryHasCanonicalHistory)
        if !confirmed.isEmpty, let pump = outgoingPump {
            Task { @MainActor in
                for entry in confirmed { _ = try? await pump.queue.removeAccepted(id: entry.id, expectedRevision: entry.revision) }
                await pump.publish()
            }
        }
        outgoingProtectedPaths = Set(files.map(\.relativePath))
        outgoingProtectedReferenceIDs = Set(files.compactMap { $0.archiveReference?.referenceID })
        for (id, pins) in outgoingPreparedPins where
            Set(pins.map(\.referenceID)).isSubset(of: outgoingProtectedReferenceIDs) {
            outgoingPreparedPins.removeValue(forKey: id)
        }
        let stillDraft = Set(pendingAttachments.values.flatMap { $0 }.compactMap { $0.archiveReference?.referenceID })
        let released = old.compactMap(\.archiveReference).filter {
            !outgoingProtectedReferenceIDs.contains($0.referenceID) && !stillDraft.contains($0.referenceID) &&
                screenFrameHistoryPins[$0.referenceID] == nil
        }
        if !released.isEmpty {
            let id = UUID()
            outgoingCleanupTasks[id] = Task { @MainActor [weak self] in
                try? await AIMobileScreenFrameArchive.shared.release(references: released)
                self?.outgoingCleanupTasks.removeValue(forKey: id)
            }
        }
    }

    private func persistPreparedOutgoing(_ entry: AIOutgoingMessageQueueEntry,
                                          payload: AIOutgoingMessagePayload) async throws {
        guard let pump = outgoingPump,
              let latest = try await pump.queue.allEntries().first(where: { $0.id == entry.id }) else {
            throw AIBackendError(message: "原发送队列不可用")
        }
        _ = try await pump.queue.transition(id: entry.id, expectedRevision: latest.revision,
                                           to: .updatePayload(JSONEncoder().encode(payload)))
        await pump.publish()
    }

    private func prepareOutgoing(_ entry: AIOutgoingMessageQueueEntry) async throws -> Data {
        var payload = try checkedOutgoingPayload(entry)
        if payload.questionID != nil {
            guard payload.files.isEmpty, payload.quotedMessageID.isEmpty else {
                throw AIBackendError(message: "问题回答仅发送文字，附件和引用请保留在输入栏")
            }
            return try JSONEncoder().encode(payload)
        }
        var files = try payload.importedFiles(workspace: workspacePath)
        if !payload.archivePinsPrepared {
            var owned: [AIMobileScreenArchiveReference] = []
            do {
                for (index, file) in files.enumerated() {
                    guard let reference = file.archiveReference else { continue }
                    guard let retained = try await AIMobileScreenFrameArchive.shared.retainSelected(
                        frameIDs: [reference.frame.id], context: reference.context,
                        usageSessionID: "outbox:" + entry.requestID).first else {
                        throw AIBackendError(message: "截图引用不可读取")
                    }
                    owned.append(retained)
                    files[index] = AIImportedFile(relativePath: file.relativePath, mimeType: file.mimeType,
                                                  isImage: file.isImage, archiveReference: retained)
                }
            } catch {
                try? await AIMobileScreenFrameArchive.shared.release(references: owned)
                throw error
            }
            payload.files = files.map(AIOutgoingMessagePayload.File.init)
            payload.archivePinsPrepared = true
            outgoingPreparedPins[entry.id] = owned
            try await persistPreparedOutgoing(entry, payload: payload)
        }
        if let remote = payload.remote {
            guard let owner = remoteSessions.first(where: { $0.deviceSlot == remote.slot &&
                $0.loginSessionID == remote.login && $0.sessionID == remote.session }), remoteIsOnline(owner) else {
                throw AIBackendError(message: "原设备离线，内容已在本地排队", code: "owner_offline")
            }
            let room = MaiCloudDriveClient.SessionRoom(ownerSlot: remote.slot,
                ownerLoginSessionID: remote.login, sessionID: remote.session)
            while payload.remoteAttachmentIDs.count < files.count {
                let file = files[payload.remoteAttachmentIDs.count]
                guard let url = AIAssistantPathPolicy.resolve(file.relativePath, workspacePath: workspacePath),
                      FileManager.default.fileExists(atPath: url.path) else {
                    throw AIBackendError(message: "排队附件已丢失")
                }
                #if DEBUG && targetEnvironment(simulator)
                if AICameraUITestSupport.ownedMediaRoom == remote.session {
                    // Keep the local bubble visible while the synthetic upload is outstanding.
                    try await Task.sleep(for: .seconds(6))
                    payload.remoteAttachmentIDs.append(UUID().uuidString)
                    try await persistPreparedOutgoing(entry, payload: payload)
                    continue
                }
                #endif
                let uploaded = try await MaiCloudDriveClient.shared.uploadSessionAttachment(
                    fileURL: url, displayName: url.lastPathComponent, room: room)
                payload.remoteAttachmentIDs.append(uploaded.attachmentId)
                try await persistPreparedOutgoing(entry, payload: payload)
            }
        }
        return try JSONEncoder().encode(payload)
    }

    private func bindOutgoing(_ entry: AIOutgoingMessageQueueEntry) async throws -> AIOutgoingMessageQueueBinding {
        let payload = try checkedOutgoingPayload(entry)
        let epoch = await backend.runtimeEpoch()
        if let questionID = payload.questionID {
            return AIOutgoingMessageQueueBinding(mode: .answer, questionID: questionID, hostEpoch: epoch)
        }
        var running: Bool
        var turn: String
        if let remote = payload.remote {
            guard let owner = remoteSessions.first(where: { $0.deviceSlot == remote.slot &&
                $0.loginSessionID == remote.login && $0.sessionID == remote.session }), remoteIsOnline(owner) else {
                throw AIBackendError(message: "原设备离线", code: "owner_offline")
            }
            _ = owner
            return AIOutgoingMessageQueueBinding(mode: .enqueue, hostEpoch: epoch)
        } else {
            #if DEBUG && targetEnvironment(simulator)
            if uiTestSupport.steeringHandler != nil {
                guard let state = sessions.first(where: { $0.id == payload.localSession }) else {
                    throw AIBackendError(message: "原会话已关闭", code: "not_found")
                }
                running = state.busy; turn = state.turnId ?? ""
            } else {
                let snapshot = try await backend.snapshot(session: payload.localSession, limit: 0, force: true)
                guard let state = snapshot.sessions?.first(where: { $0.id == payload.localSession }) else {
                    throw AIBackendError(message: "原会话已关闭", code: "not_found")
                }
                running = state.busy; turn = state.turnId ?? ""
            }
            #else
            let snapshot = try await backend.snapshot(session: payload.localSession, limit: 0, force: true)
            guard let state = snapshot.sessions?.first(where: { $0.id == payload.localSession }) else {
                throw AIBackendError(message: "原会话已关闭", code: "not_found")
            }
            running = state.busy; turn = state.turnId ?? ""
            #endif
        }
        if running && turn.isEmpty { throw AIBackendError(message: "所属设备需更新后才能接收补充") }
        _ = try checkedOutgoingPayload(entry)
        return AIOutgoingMessageQueueBinding(mode: running ? .steer : .send, turnID: running ? turn : "", hostEpoch: epoch)
    }

    private func deliverOutgoing(_ entry: AIOutgoingMessageQueueEntry) async throws -> String {
        let payload = try checkedOutgoingPayload(entry)
        guard let binding = entry.binding else { throw AIBackendError(message: "排队请求尚未绑定任务") }
        let files = try payload.importedFiles(workspace: workspacePath)
        outgoingDeliveryCount += 1; isSubmitting = true
        var counting = true
        defer { if counting { counting = false; outgoingDeliveryCount -= 1; isSubmitting = outgoingDeliveryCount > 0 } }
        if binding.mode == .answer {
            guard let questionID = binding.questionID, questionID == payload.questionID,
                  files.isEmpty, payload.quotedMessageID.isEmpty else {
                throw AIBackendError(message: "回答与原问题不匹配，内容已保留")
            }
            if let remote = payload.remote {
                guard let owner = remoteSessions.first(where: { $0.deviceSlot == remote.slot &&
                    $0.loginSessionID == remote.login && $0.sessionID == remote.session }), remoteIsOnline(owner) else {
                    throw AIBackendError(message: "原设备未确认回答", definitive: false)
                }
                return try await sendRemoteSteering(to: owner, payload: ["action": "answer", "id": questionID,
                    "text": payload.text, "requestId": entry.requestID], questionID: questionID)
            }
            #if DEBUG && targetEnvironment(simulator)
            // Isolated UI tests retain the production queue/binding validation;
            // only the final native receipt is supplied without contacting a model.
            if let handler = uiTestSupport.questionHandler {
                let receivedID = try await handler(AIQuestionAnswerUITestRequest(
                    sessionID: payload.localSession, questionID: questionID,
                    requestID: entry.requestID, text: payload.text))
                guard receivedID == questionID else {
                    throw AIBackendError(message: "回答送达状态待确认，内容已保留", definitive: false)
                }
                return questionID
            }
            #endif
            let receipt = try await backend.request("answer", values: ["session": payload.localSession,
                "id": questionID, "text": payload.text, "requestId": entry.requestID])
            guard receipt.questionID == questionID else {
                throw AIBackendError(message: "回答送达状态待确认，内容已保留", definitive: false)
            }
            return questionID
        }
        if let remote = payload.remote {
            guard let owner = remoteSessions.first(where: { $0.deviceSlot == remote.slot &&
                $0.loginSessionID == remote.login && $0.sessionID == remote.session }), remoteIsOnline(owner) else {
                throw AIBackendError(message: "原设备未确认接收", definitive: false)
            }
            var command: [String: Any] = ["action": binding.mode == .steer ? "steer" : "prompt",
                "text": payload.text, "requestId": entry.requestID, "quoteMessageId": payload.quotedMessageID]
            if binding.mode == .steer { command["turnId"] = binding.turnID }
            if !payload.remoteAttachmentIDs.isEmpty {
                command["attachments"] = payload.remoteAttachmentIDs.map { ["attachment_id": $0] }
            }
            #if DEBUG && targetEnvironment(simulator)
            if AICameraUITestSupport.ownedMediaRoom == owner.sessionID {
                return try await AICameraUITestSupport.echo(payload, model: self, remote: owner)
            }
            #endif
            return try await sendRemoteSteering(to: owner, payload: command, onForwarded: { [weak self] in
                guard let self else { return }
                if counting { counting = false; self.outgoingDeliveryCount -= 1; self.isSubmitting = self.outgoingDeliveryCount > 0 }
                await self.outgoingPump?.forwarded(entry)
            })
        }
        try await prepareScreenFrameHistory(files.compactMap(\.archiveReference).filter {
            screenFrameHistoryPins[$0.referenceID] != payload.localSession
        }, sessionID: payload.localSession)
        _ = try checkedOutgoingPayload(entry)
        let response: AIResponse
        if binding.mode == .steer {
            let request = AISteeringRequest(session: payload.localSession, turnId: binding.turnID,
                requestId: entry.requestID, text: payload.text, images: files.filter(\.isImage),
                videos: files.filter { $0.mimeType.hasPrefix("video/") }, quoteMessageId: payload.quotedMessageID)
            #if DEBUG && targetEnvironment(simulator)
            if let handler = uiTestSupport.steeringHandler { return try await handler(request) }
            #endif
            response = try await backend.steer(request)
        } else {
            response = try await backend.send(session: payload.localSession, text: payload.text,
                images: files.filter(\.isImage), videos: files.filter { $0.mimeType.hasPrefix("video/") },
                quoteMessageId: payload.quotedMessageID)
        }
        guard let id = response.id, !id.isEmpty else { throw AIBackendError(message: "接收状态待确认", definitive: false) }
        return id
    }

    private func outgoingFailure(_ entry: AIOutgoingMessageQueueEntry, error: Error) async -> AIOutgoingMessagePump.FailureDecision {
        if let unused = outgoingPreparedPins.removeValue(forKey: entry.id) {
            try? await AIMobileScreenFrameArchive.shared.release(references: unused)
        }
        if entry.state == .queued {
            return self !== Self.shared || (error as? AIBackendError)?.code == "owner_offline" ? .wait : .failed
        }
        if entry.everUnknown || (error as? AIBackendError)?.definitive != true { return .unknown }
        // 失效回答只能留在原 outbox 恢复，不能重新绑定为下一轮 send/steer。
        if entry.binding?.mode == .answer { return .failed }
        if let payload = try? checkedOutgoingPayload(entry), payload.remote == nil,
           let files = try? payload.importedFiles(workspace: workspacePath) {
            let pins = files.compactMap(\.archiveReference).filter {
                screenFrameHistoryPins[$0.referenceID] == payload.localSession
            }
            do {
                try await AIMobileScreenFrameArchive.shared.assignSession(references: pins,
                    usageSessionID: "outbox:" + entry.requestID)
                for pin in pins { screenFrameHistoryPins.removeValue(forKey: pin.referenceID) }
            } catch { /* 无法确认回退则保守持有，不删除可能已在历史中的像素。 */ }
        }
        if (error as? AIBackendError)?.code == "busy" { return .requeueRejected }
        if let code = (error as? AIBackendError)?.code, code == "not_found",
           let fresh = try? await bindOutgoing(entry), fresh != entry.binding {
            return .requeueRejected
        }
        return .failed
    }

    func retryOutgoingMessage(_ id: UUID) {
        let account = screenFrameCurrentAccountID
        Task { @MainActor [weak self] in
            guard let self, self === Self.shared, self.screenFrameCurrentAccountID == account else { return }
            do {
                let pump = try await self.ensureOutgoingPump()
                guard self === Self.shared, self.screenFrameCurrentAccountID == account else { return }
                switch await pump.retry(id) {
                case .queued: break
                case .busy: self.showTransientError("当前会话正在发送，请稍后重试。")
                case .unavailable: self.showTransientError("原请求暂不可重试，内容仍保留在原会话。")
                case .persistenceFailed: self.showTransientError("重试状态尚未保存，请稍后再试。")
                }
            } catch { self.showTransientError("发送队列暂不可用，内容仍已保留。") }
        }
    }

    /// 普通会话清理入口复用队列 actor；先让该 owner 的迟到准备结果失效，再移除本地记录。
    func discardOutgoingMessages(for session: String) async throws {
        guard let pump = outgoingPump else { return }
        let owner = AIOutgoingMessageQueueOwner(accountID: screenFrameCurrentAccountID,
            workspaceID: "assistant", conversationID: outgoingConversationID(session: session, remote: nil))
        pump.pause(owner)
        _ = try await pump.queue.removeAll(for: owner)
        await pump.publish()
    }

    private func restoreOutgoingMessages() async {
        guard let pump = try? await ensureOutgoingPump() else { return }
        if let entries = try? await pump.queue.allEntries() {
            for accepted in entries where accepted.state == .accepted {
                _ = try? await pump.queue.removeAccepted(id: accepted.id, expectedRevision: accepted.revision)
            }
            await pump.publish()
            for owner in Set(entries.filter { $0.state == .queued }.map(\.owner)) { pump.wake(owner) }
        }
    }

    // Capture both the original login and active turn. A delayed tap cannot
    // follow a later selection or turn on the same machine.
    var stoppableRemote: AIRemoteSession? {
        guard let selectedRemote else { return nil }
        return remoteSessions.first {
            $0.id == selectedRemote.id && $0.loginSessionID == selectedRemote.loginSessionID &&
            $0.online && $0.busy && !($0.turnId ?? "").isEmpty
        }
    }

    func stopRemoteTurn(_ target: AIRemoteSession) async {
        guard let current = stoppableRemote, current.id == target.id,
              current.loginSessionID == target.loginSessionID,
              let turn = current.turnId, turn == target.turnId else { return }
        await action("stop", values: ["turnId": turn])
    }

    @Published private(set) var capsuleDraftGeneration = 0
    private(set) var capsuleDraftText = ""
    func capsuleRows(for id: String) async throws -> [AITextCapsuleRow] {
        guard selectedRemote == nil, selected == id, !id.isEmpty else { throw CancellationError() }
        let rows = try await backend.capsuleRows(session: id)
        guard self === Self.shared, selectedRemote == nil, selected == id else { throw CancellationError() }
        return rows
    }

    func importCapsule(_ rows: [AITextCapsuleRow], into id: String) {
        guard self === Self.shared, selectedRemote == nil, selected == id, !id.isEmpty, !rows.isEmpty else { return }
        capsuleDraftText = "以下是此前对话的文字记录，供恢复上下文参考。\n\n" +
            rows.reversed().map { "【" + $0.label + "】\n" + $0.body }.joined(separator: "\n\n")
        capsuleDraftGeneration += 1
    }

    func action(_ op: String, values: [String: String] = [:]) async {
        if selectedRemote == nil && ["stop", "delete", "clear"].contains(op) {
        }
        if let remote = selectedRemote {
            guard remoteIsOnline(remote) else {
                showTransientError("所属设备离线，无法执行操作")
                return
            }
            guard ["stop", "permission", "answer", "rename"].contains(op) else {
                showTransientError("此操作暂不支持跨设备执行")
                return
            }
            var payload: [String: Any] = values
            payload["action"] = op
            if !remote.isConnector && ["permission", "stop", "answer"].contains(op) {
                do { _ = try await sendRemoteSteering(to: remote, payload: payload) }
                catch { showTransientError(error.localizedDescription, duration: .seconds(8)) }
                return
            }
            do {
                let id = try await enqueueRemoteCommand(to: remote, payload: payload)
                _ = remoteResultByCommandID.removeValue(forKey: id)
            } catch {
                showTransientError("送达状态未知；重试会复用操作编号。\n" +
                    error.localizedDescription, duration: .seconds(8))
            }
            return
        }
        if (op == "delete" || op == "clear") && (isSubmitting || isCreatingConversation) {
            return
        }
        let target = selected
        let closeCamera = op == "stop" && AIMobileLocalMediaRequests.shared.cameraSessionID == target
        let archiveWorkspace = URL(fileURLWithPath: workspacePath, isDirectory: true)
        let clearingOwner = AIOutgoingMessageQueueOwner(accountID: screenFrameCurrentAccountID,
            workspaceID: "assistant", conversationID: outgoingConversationID(session: target, remote: nil))
        if op == "delete" || op == "clear" { outgoingPump?.pause(clearingOwner) }
        var nativeCleared = false
        do {
            var values = values; values["session"] = target
            _ = try await backend.request(op, values: values)
            nativeCleared = op == "delete" || op == "clear"
            if op == "delete" { forgetRemoteSteeringImports(session: target) }
            if op == "delete" || op == "clear" {
                try await discardOutgoingMessages(for: target)
                await releaseScreenFrameHistory(sessionID: target, workspace: archiveWorkspace)
            }
            if closeCamera { AIMobileLocalMediaRequests.shared.closeCamera(in: target) }
            if op == "delete" {
                deletedDraftSessions.insert(target)
                discardImportedFiles(pendingAttachments.removeValue(forKey: target) ?? [])
                drafts.removeValue(forKey: target)
                createdEmptyDraftSessions = createdEmptyDraftSessions.filter { $0.value != target }
                try? await cleanupLocalSessionAttachments(target)
            }
            if op == "delete", selected == target {
                selected = ""; messages = []; historyLoaded = true
                quotedMessage = nil
                firstMessageSessionID = ""
                emptyDraftToken = UUID()
            }
            if op == "clear", selectedRemote == nil, selected == target {
                // 清空时会话 ID 不变，旧的增量投影和分页不能再把文字插回空列表。
                selectionGeneration &+= 1
                discardHistoryPreparation()
                clearQuestionConversationState()
                questionMessages = []
                hasOlderMessages = false
                messages = []
                historyLoaded = true
                quotedMessage = nil
            }
            await refresh(force: true)
        } catch {
            if (op == "delete" || op == "clear") && !nativeCleared { outgoingPump?.wake(clearingOwner) }
            if closeCamera { AIMobileLocalMediaRequests.shared.closeCamera(in: target) }
            self.error = error.localizedDescription
        }
    }

    private func cleanupLocalSessionAttachments(_ session: String) async throws {
        guard let login = await remoteTransport.currentLoginSessionID() else {
            throw AIBackendError(message: "会话同步登录状态不可用")
        }
        let room = MaiCloudDriveClient.SessionRoom(ownerSlot: syncDeviceSlot,
            ownerLoginSessionID: login, sessionID: session)
        try await MaiCloudDriveClient.shared.cleanupSessionRoom(room)
    }
    /// 显示层投影 owner 的会话配置；不写设置文件，不配置/重建 Native Agent。
    var availableReasoningEfforts: [String] { settings.availableReasoningEfforts }

    private func projectSessionConfiguration(model: String, effort: String?, wire: String?,
                                             supported: [String]? = nil, inherited: String? = nil) {
        let resolvedDefault = AIModelSettings.normalizedDefaultReasoningEffort(
            inherited ?? sessionDefaultReasoningEffort, for: model, advertised: supported)
        // 历史模型可能存有已下线的思考档位，仍需显示停用状态并允许重选。
        if AIModelSettings.isRetired(model) {
            settings.modelProvider = model.hasPrefix("local:") ? "llama" : "remote"
            settings.model = model
            settings.advertisedReasoningEfforts = nil
            settings.reasoningEffort = nil
            sessionDefaultReasoningEffort = "high"
            settings.inheritedReasoningEffort = sessionDefaultReasoningEffort
            actualModelID = model
            if let wire { actualWire = wire }
            return
        }
        guard AIModelSettings.validReasoningMetadata(supported, for: model),
              AIModelSettings.isValidReasoningEffort(effort ?? "", for: model, advertised: supported),
              AIModelSettings.isValidReasoningEffort(resolvedDefault, for: model, advertised: supported)
        else { return }
        if AIModelSettings.cloudModels.contains(model) {
            settings.selectModel(model)
        } else {
            #if DEBUG && targetEnvironment(simulator)
            if model == "test-model" { settings.modelProvider = "remote"; settings.model = model }
            #endif
        }
        settings.advertisedReasoningEfforts = supported
        sessionDefaultReasoningEffort = resolvedDefault
        settings.inheritedReasoningEffort = sessionDefaultReasoningEffort
        settings.reasoningEffort = effort // retain the raw empty inheritance sentinel
        actualModelID = model
        if let wire { actualWire = wire }
    }

    var canChangeSessionModel: Bool {
        !busy && !isSubmitting && !isCreatingConversation && !changingModelSource &&
            (selectedRemote.map { $0.online && $0.model != nil } ?? ready)
    }

    var canChangeSessionReasoningEffort: Bool {
        canChangeSessionModel && !AIModelSettings.isRetired(settings.model) && (selectedRemote.map {
            AIModelSettings.cloudModels.contains($0.model ?? "")
        } ?? true)
    }

    func selectPrimaryModel(_ model: String, reasoningEffort: String? = nil) async {
        guard canChangeSessionModel else { return }
        guard AIModelSettings.cloudModels.contains(model) else { return }
        let advertised = model == settings.model ? settings.advertisedReasoningEfforts : nil
        let requestedEffort: String
        if let reasoningEffort {
            guard AIModelSettings.isValidReasoningEffort(reasoningEffort, for: model, advertised: advertised) else {
                showTransientError("该模型不支持所选思考强度", duration: .seconds(8)); return
            }
            requestedEffort = reasoningEffort
        } else {
            let stored = settings.reasoningEffort ?? ""
            guard AIModelSettings.isValidReasoningEffort(stored, for: settings.model,
                advertised: settings.advertisedReasoningEfforts) else {
                showTransientError("当前思考强度无效，请重新选择", duration: .seconds(8)); return
            }
            requestedEffort = AIModelSettings.isValidReasoningEffort(stored, for: model, advertised: advertised)
                ? stored : AIModelSettings.normalizedDefaultReasoningEffort(nil, for: model, advertised: advertised)
        }
        let target = selected
        let remote = selectedRemote
        let generation = submissionGeneration
        let draftToken = emptyDraftToken
        let selection = selectionGeneration
        let account = screenFrameCurrentAccountID
        changingModelSource = true
        defer { changingModelSource = false }
        do {
            if let remote {
                guard AIModelSettings.cloudModels.contains(model) else { return }
                var payload: [String: Any] = ["action": "set_model", "model": model]
                payload["reasoningEffort"] = requestedEffort
                _ = try await enqueueRemoteCommand(to: remote, payload: payload)
                return // 只有 owner ACK/history 可以提交显示选择，传输成功不冒充保存成功。
            }
            guard generation == submissionGeneration else { throw CancellationError() }
            if target.isEmpty {
                // Leaving a blank page while its local model prepares cancels that
                // choice. Check before creating anything, including leave-and-return.
                guard account == screenFrameCurrentAccountID, selectedRemote == nil, selected.isEmpty,
                      emptyDraftToken == draftToken, selectionGeneration == selection else { return }
                let created = try await createModelChoiceSession(["model": model,
                    "reasoningEffort": requestedEffort])
                guard let id = created.id, !id.isEmpty else { throw AIBackendError(message: "没有返回会话编号") }
                guard generation == submissionGeneration, account == screenFrameCurrentAccountID,
                      selectedRemote == nil, selected.isEmpty, emptyDraftToken == draftToken,
                      selectionGeneration == selection else { return }
                migrateEmptyDraft(to: id)
                await selectConversation(id)
            } else {
                var values = ["session": target, "model": model]
                values["reasoningEffort"] = requestedEffort
                _ = try await backend.request("set_model", values: values)
                guard generation == submissionGeneration else { return }
                await refresh(force: true)
            }
        } catch is CancellationError { }
        catch {
            guard generation == submissionGeneration, account == screenFrameCurrentAccountID else { return }
            if let remote {
                guard selectedRemote?.id == remote.id, selectedRemote?.loginSessionID == remote.loginSessionID else { return }
            } else {
                guard selectedRemote == nil, selected == target,
                      !target.isEmpty || (emptyDraftToken == draftToken && selectionGeneration == selection) else { return }
            }
            showTransientError(error.localizedDescription, duration: .seconds(8))
        }
    }

    func selectReasoningEffort(_ effort: String) async {
        guard canChangeSessionReasoningEffort else { return }
        await selectPrimaryModel(settings.model, reasoningEffort: effort)
    }

    func save(_ config: AIModelSettings) async -> Bool {
        guard self === Self.shared, !outgoingPermanentlyInvalidated else { return false }
        do {
            var normalized = config
            normalized.selectModel(config.model)
            let savedDefaults = try await backend.save(normalized)
            settings.policy = savedDefaults.policy
            guard self === Self.shared, !outgoingPermanentlyInvalidated else { return false }
            ready = true
            error = ""
            // configure 换了 native epoch；更新重试门禁，unknown 保留原绑定且不自动重放。
            await restoreOutgoingMessages()
            await refresh(force: true)
            return true
        } catch { self.error = error.localizedDescription; return false }
    }
    func attachments(for session: String) -> [AIImportedFile] {
        pendingAttachments[attachmentKey(for: session)] ?? []
    }

    var remoteImageOwner: AIRemoteImageOwner? {
        guard let remote = selectedRemote, !screenFrameCurrentAccountID.isEmpty else { return nil }
        return AIRemoteImageOwner(accountID: screenFrameCurrentAccountID, slot: remote.deviceSlot,
            loginSessionID: remote.loginSessionID, sessionID: remote.sessionID,
            selectionGeneration: selectionGeneration)
    }

    private func clearSentAttachmentURLs() {
        outgoingFileURLs.removeAll()
        sentAttachmentURLs.removeAll()
        sentAttachmentOrder.removeAll()
    }

    // Immutable cache references only; the source preparation worker validates
    // regular-file metadata before these become shared-row Ready values.
    func remoteImageURLsForPresentation(owner: AIRemoteImageOwner, message: AIMessage) -> [String: URL] {
        guard remoteImageOwner == owner else { return [:] }
        var result: [String: URL] = [:]
        for part in message.parts {
            if message.role == "user", part.remoteImage == nil, let id = part.attachmentID {
                result[part.id] = sentAttachmentURLs[SentAttachment(account: owner.accountID, slot: owner.slot,
                    login: owner.loginSessionID, session: owner.sessionID, id: id)]
                continue
            }
            guard let request = AIRemoteImageRequest(owner: owner, messageID: message.id, part: part),
                  let file = remoteImageFiles[request.signature] else { continue }
            result[part.id] = file
        }
        return result
    }

    func cachedRemoteImagePath(owner: AIRemoteImageOwner, messageID: String, part: AIPart) -> String? {
        guard remoteImageOwner == owner,
              let request = AIRemoteImageRequest(owner: owner, messageID: messageID, part: part),
              let file = remoteImageFiles[request.signature], FileManager.default.fileExists(atPath: file.path)
        else { return nil }
        return file.path
    }

    private func isCurrentRemoteImage(owner: AIRemoteImageOwner, messageID: String, part: AIPart) -> Bool {
        self === Self.shared && !outgoingPermanentlyInvalidated && remoteImageOwner == owner &&
            messages.contains { $0.id == messageID && $0.parts.contains {
                $0.id == part.id && $0.remoteImage == part.remoteImage
            } }
    }

    func loadRemoteImage(owner: AIRemoteImageOwner, messageID: String, part: AIPart) async throws -> URL {
        try Task.checkCancellation()
        guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part),
              let metadata = part.remoteImage, metadata.retention == "temporary" else {
            throw AIRemoteImageError.unavailable
        }
        if metadata.state == "pending" { throw AIRemoteImageError.pending }
        if metadata.state == "failed" {
            throw metadata.isExpired ? AIRemoteImageError.expired : AIRemoteImageError.uploadFailed
        }
        guard let request = AIRemoteImageRequest(owner: owner, messageID: messageID, part: part) else {
            throw AIRemoteImageError.unavailable
        }
        // The completed local copy outlives the temporary OSS object. Expiry is
        // checked only after this exact identity/integrity lookup, before HTTP.
        if let file = await remoteImageCache.cached(request) {
            try Task.checkCancellation()
            guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) else {
                throw AIRemoteImageError.changed
            }
            remoteImageFiles[request.signature] = file
            return file
        }
        remoteImageFiles.removeValue(forKey: request.signature)
        try Task.checkCancellation()
        guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) else {
            throw AIRemoteImageError.changed
        }
        guard !request.isExpired else { throw AIRemoteImageError.expired }
        let staged = try await remoteImageCache.staging(request)
        do {
            try Task.checkCancellation()
            guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) else {
                throw AIRemoteImageError.changed
            }
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.arguments.contains("--ai-remote-image-ui-test") {
                guard let handler = uiTestSupport.remoteImageDownloadHandler else {
                    throw AIBackendError(message: "Isolated image download fixture is missing")
                }
                uiTestSupport.remoteImageDownloadCount += 1
                uiTestSupport.remoteImageRequestedIDs.append(request.attachmentID)
                try await handler(request, staged)
            } else {
                _ = try await MaiCloudDriveClient.shared.downloadTemporarySessionImage(request, to: staged) { [weak self] in
                    self?.isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) == true
                }
            }
            #else
            _ = try await MaiCloudDriveClient.shared.downloadTemporarySessionImage(request, to: staged) { [weak self] in
                self?.isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) == true
            }
            #endif
            try Task.checkCancellation()
            guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) else {
                throw AIRemoteImageError.changed
            }
            guard !request.isExpired else { throw AIRemoteImageError.expired }
            let file = try await remoteImageCache.commit(staged, request: request)
            try Task.checkCancellation()
            guard isCurrentRemoteImage(owner: owner, messageID: messageID, part: part) else {
                throw AIRemoteImageError.changed
            }
            remoteImageFiles[request.signature] = file
            return file
        } catch {
            await remoteImageCache.discard(staged)
            if let failure = error as? MaiCloudDriveError,
               failure.httpStatus == 410, failure.errorCode == "image_expired" {
                throw AIRemoteImageError.expired
            }
            throw error
        }
    }

    func downloadRemoteAttachment(_ part: AIPart)
        async throws -> MaiCloudDriveClient.DownloadedSessionAttachment {
        guard let remote = selectedRemote, let id = part.attachmentID else {
            throw AIBackendError(message: "会话附件已不可用")
        }
        let room = MaiCloudDriveClient.SessionRoom(ownerSlot: remote.deviceSlot,
            ownerLoginSessionID: remote.loginSessionID,
            sessionID: remote.sessionID)
        let downloaded = try await MaiCloudDriveClient.shared
            .downloadSessionAttachment(id: id, room: room)
        guard selectedRemote?.id == remote.id else {
            try? FileManager.default.removeItem(at: downloaded.fileURL)
            throw AIBackendError(message: "会话已切换")
        }
        return downloaded
    }

    func openLocalSessionAttachmentForAgent(id: String, sessionID: String)
        async throws -> AIImportedFile {
        guard sessions.contains(where: { $0.id == sessionID }),
              let login = await remoteTransport.currentLoginSessionID() else {
            throw AIBackendError(message: "本机会话或同步登录状态不可用")
        }
        let room = MaiCloudDriveClient.SessionRoom(ownerSlot: syncDeviceSlot,
            ownerLoginSessionID: login, sessionID: sessionID)
        let downloaded = try await MaiCloudDriveClient.shared
            .downloadSessionAttachment(id: id, room: room)
        defer { try? FileManager.default.removeItem(at: downloaded.fileURL) }
        return downloaded.mediaType == "image"
            ? try await backend.importDocument(downloaded.fileURL)
            : try await backend.importSessionFile(
                downloaded.fileURL, displayName: downloaded.name)
    }

    private func remoteDraftKey(_ remote: AIRemoteSession) -> String {
        "remote:\(remote.deviceSlot):\(remote.loginSessionID):\(remote.sessionID)"
    }

    private func attachmentKey(for session: String) -> String {
        if let remote = selectedRemote, remote.sessionID == session {
            return remoteDraftKey(remote)
        }
        return session
    }

    func importTarget() -> AIAttachmentImportTarget {
        AIAttachmentImportTarget(
            sessionID: selected,
            emptyDraftToken: selected.isEmpty ? emptyDraftToken : nil,
            remoteRoomKey: selectedRemote.map(remoteDraftKey)
        )
    }

    func isDeletedDraftSession(_ session: String) -> Bool {
        deletedDraftSessions.contains(session)
    }

    func attachmentSession(for target: AIAttachmentImportTarget) -> String? {
        if !target.sessionID.isEmpty {
            return deletedDraftSessions.contains(target.sessionID) ? nil : target.sessionID
        }
        guard let token = target.emptyDraftToken else { return nil }
        if let created = createdEmptyDraftSessions[token] { return created }
        return token == emptyDraftToken ? "" : nil
    }

    var screenFrameCurrentAccountID: String {
        #if DEBUG && targetEnvironment(simulator)
        if let accountID = uiTestSupport.screenFrameAccountID { return accountID }
        // 本机模拟模型测试也走正常发件箱，隔离账号与临时工作区同寿命。
        if ProcessInfo.processInfo.arguments.contains("--ai-ui-test"),
           ProcessInfo.processInfo.arguments.contains("--capsule-ui-test"),
           let id = ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"], UUID(uuidString: id) != nil {
            return "capsule-" + id
        }
        #endif
        guard let appState = AIMobileHostToolProvider.shared.appState else { return "" }
        return appState.maiChatAccountID.isEmpty ? appState.masterUserID : appState.maiChatAccountID
    }

    func makeScreenFrameImportSnapshot() throws -> AIScreenFrameImportSnapshot {
        let account = screenFrameCurrentAccountID
        guard !account.isEmpty, !workspacePath.isEmpty, self === Self.shared else {
            throw AIBackendError(message: "账号或创作中心尚未准备好")
        }
        let target = importTarget()
        let owner = target.remoteRoomKey ?? (!target.sessionID.isEmpty ? target.sessionID :
            "draft:" + (target.emptyDraftToken ?? UUID()).uuidString.lowercased())
        return AIScreenFrameImportSnapshot(accountID: account,
            workspace: URL(fileURLWithPath: workspacePath, isDirectory: true)
                .standardizedFileURL.resolvingSymlinksInPath(),
            ownerSessionID: owner, importTarget: target)
    }

    // A camera owner is separate from the screen owner, even when both were
    // started in the same Session. Length framing avoids ambiguous identities.
    func makeCameraFrameImportSnapshot() throws -> AIScreenFrameImportSnapshot {
        let screen = try makeScreenFrameImportSnapshot()
        let identity = "\(screen.accountID.utf8.count):\(screen.accountID)\(screen.ownerSessionID.utf8.count):\(screen.ownerSessionID)"
        let digest = SHA256.hash(data: Data(identity.utf8)).map { String(format: "%02x", $0) }.joined()
        return AIScreenFrameImportSnapshot(accountID: screen.accountID, workspace: screen.workspace,
            ownerSessionID: "camera:" + digest, importTarget: screen.importTarget, isCamera: true)
    }

    @discardableResult
    func registerCameraFrameArchive(context: AIMobileScreenArchiveContext,
                                    snapshot: AIScreenFrameImportSnapshot) throws -> AIScreenFrameImportBinding {
        guard snapshot.isCamera, snapshot.ownerSessionID.hasPrefix("camera:") else {
            throw AIBackendError(message: "相机图片的会话身份无效")
        }
        return try registerScreenFrameArchive(context: context, snapshot: snapshot)
    }

    @discardableResult
    func registerScreenFrameArchive(context: AIMobileScreenArchiveContext,
                                    snapshot supplied: AIScreenFrameImportSnapshot? = nil) throws
        -> AIScreenFrameImportBinding {
        if let existing = screenFrameImports.first(where: { $0.id == context.batchID }) {
            try validateScreenFrameImport(existing)
            return existing
        }
        let snapshot: AIScreenFrameImportSnapshot
        if let supplied { snapshot = supplied }
        else {
            let current = try makeScreenFrameImportSnapshot()
            if context.ownerSessionID == current.ownerSessionID { snapshot = current }
            else {
                guard sessions.contains(where: { $0.id == context.ownerSessionID }),
                      !context.ownerSessionID.isEmpty else {
                    throw AIBackendError(message: "请返回开始共享的原会话查看截图")
                }
                snapshot = AIScreenFrameImportSnapshot(accountID: current.accountID,
                    workspace: current.workspace, ownerSessionID: context.ownerSessionID,
                    importTarget: AIAttachmentImportTarget(sessionID: context.ownerSessionID,
                        emptyDraftToken: nil, remoteRoomKey: nil))
            }
        }
        let binding = AIScreenFrameImportBinding(context: context, snapshot: snapshot)
        try validateScreenFrameImport(binding)
        screenFrameImports.append(binding)
        screenFrameImportRevision &+= 1
        return binding
    }

    private func validateScreenFrameSnapshot(_ snapshot: AIScreenFrameImportSnapshot) throws {
        guard self === Self.shared, !snapshot.accountID.isEmpty,
              snapshot.accountID == screenFrameCurrentAccountID,
              snapshot.workspace.standardizedFileURL.resolvingSymlinksInPath().path ==
                URL(fileURLWithPath: workspacePath, isDirectory: true)
                    .standardizedFileURL.resolvingSymlinksInPath().path,
              attachmentSession(for: snapshot.importTarget) != nil else {
            throw AIBackendError(message: "账号、工作区或原会话已变化，截图已保留但未加入草稿")
        }
    }

    private func validateScreenFrameImport(_ binding: AIScreenFrameImportBinding) throws {
        try validateScreenFrameSnapshot(binding.snapshot)
        guard
              binding.context.workspace.standardizedFileURL.resolvingSymlinksInPath().path ==
                binding.snapshot.workspace.path,
              binding.context.ownerSessionID == binding.snapshot.ownerSessionID else {
            throw AIBackendError(message: "账号、工作区或原会话已变化，截图已保留但未加入草稿")
        }
    }

    private func recordUnavailableFrameBatches(_ listing: AIMobileScreenArchiveListing,
                                                snapshot: AIScreenFrameImportSnapshot) throws {
        try validateScreenFrameSnapshot(snapshot)
        let count = listing.unavailableBatches?.count ?? 0
        guard unavailableFrameBatches[snapshot, default: 0] != count else { return }
        if count == 0 { unavailableFrameBatches.removeValue(forKey: snapshot) }
        else { unavailableFrameBatches[snapshot] = count }
        screenFrameImportRevision &+= 1
    }

    func screenFrameArchiveUnavailableCountForCurrentDraft() -> Int {
        guard let snapshot = try? makeScreenFrameImportSnapshot() else { return 0 }
        return unavailableFrameBatches[snapshot, default: 0]
    }

    func cameraFrameArchiveUnavailableCountForCurrentDraft() -> Int {
        guard let snapshot = try? makeCameraFrameImportSnapshot() else { return 0 }
        return unavailableFrameBatches[snapshot, default: 0]
    }

    func screenFrameBindingsForCurrentDraft() -> [AIScreenFrameImportBinding] {
        let current = importTarget()
        return screenFrameImports.filter { binding in
            guard !binding.snapshot.isCamera,
                  (try? validateScreenFrameImport(binding)) != nil,
                  let session = attachmentSession(for: binding.snapshot.importTarget) else { return false }
            return binding.snapshot.importTarget.remoteRoomKey == current.remoteRoomKey &&
                session == attachmentSession(for: current)
        }
    }

    func cameraFrameBindingsForCurrentDraft() -> [AIScreenFrameImportBinding] {
        let current = importTarget()
        return screenFrameImports.filter { binding in
            guard binding.snapshot.isCamera,
                  (try? validateScreenFrameImport(binding)) != nil,
                  let session = attachmentSession(for: binding.snapshot.importTarget) else { return false }
            return binding.snapshot.importTarget.remoteRoomKey == current.remoteRoomKey &&
                session == attachmentSession(for: current)
        }
    }

    func restoreCameraFrameArchivesForCurrentDraft() async {
        do {
            let snapshot = try makeCameraFrameImportSnapshot()
            let listing = try await AIMobileScreenFrameArchive.shared.list(
                workspace: snapshot.workspace, sessionID: snapshot.ownerSessionID)
            guard !Task.isCancelled else { return }
            try recordUnavailableFrameBatches(listing, snapshot: snapshot)
            for batch in listing.batches.sorted(by: { $0.startedAtMS < $1.startedAtMS }) {
                let context = AIMobileScreenArchiveContext(workspace: snapshot.workspace,
                    ownerSessionID: snapshot.ownerSessionID, batchID: batch.id)
                let binding = AIScreenFrameImportBinding(context: context, snapshot: snapshot)
                try validateScreenFrameImport(binding)
                // A live or starting capture owns its batch; only recover orphaned recordings.
                if batch.status == "recording", AIMobileCameraCapture.shared.archiveContext != context,
                   AIMobileLocalMediaRequests.shared.cameraState != "opening" {
                    _ = try await AIMobileScreenFrameArchive.shared.finish(context: context, reason: "interrupted")
                    try validateScreenFrameImport(binding)
                }
                _ = try registerCameraFrameArchive(context: context, snapshot: snapshot)
            }
        } catch { /* No archive exists before the first camera capture. */ }
    }

    func screenFrameBinding(id: String) -> AIScreenFrameImportBinding? {
        guard let binding = screenFrameImports.first(where: { $0.id == id }),
              (try? validateScreenFrameImport(binding)) != nil else { return nil }
        return binding
    }

    func restoreScreenFrameArchivesForCurrentDraft() async {
        do {
            let snapshot = try makeScreenFrameImportSnapshot()
            let listing = try await AIMobileScreenFrameArchive.shared.list(
                workspace: snapshot.workspace, sessionID: snapshot.ownerSessionID)
            guard !Task.isCancelled else { return }
            try recordUnavailableFrameBatches(listing, snapshot: snapshot)
            for batch in listing.batches.sorted(by: { $0.startedAtMS < $1.startedAtMS }) {
                let context = AIMobileScreenArchiveContext(workspace: snapshot.workspace,
                    ownerSessionID: snapshot.ownerSessionID, batchID: batch.id)
                let binding = AIScreenFrameImportBinding(context: context, snapshot: snapshot)
                try validateScreenFrameImport(binding)
                let capture = AIMobileScreenCapture.shared
                let isLive = (capture.isSharing || capture.isStarting) &&
                    capture.archiveContext == context
                if batch.status == "recording", !isLive, !capture.isStarting {
                    _ = try await AIMobileScreenFrameArchive.shared.finish(
                        context: context, reason: "interrupted")
                    try validateScreenFrameImport(binding)
                }
                _ = try registerScreenFrameArchive(context: context, snapshot: snapshot)
            }
        } catch { /* A missing archive is normal before the first capture. */ }
    }

    func screenFrameAttachmentCapacity(_ binding: AIScreenFrameImportBinding) -> Int {
        guard (try? validateScreenFrameImport(binding)) != nil,
              let session = attachmentSession(for: binding.snapshot.importTarget) else { return 0 }
        let key = binding.snapshot.importTarget.remoteRoomKey ?? session
        return max(0, 10 - pendingAttachments[key, default: []].count)
    }

    @discardableResult
    func addScreenFrames(_ frameIDs: [String], binding: AIScreenFrameImportBinding) async throws -> Int {
        try validateScreenFrameImport(binding)
        let capacity = screenFrameAttachmentCapacity(binding)
        guard !frameIDs.isEmpty, frameIDs.count <= capacity else {
            throw AIBackendError(message: capacity == 0 ? "原会话草稿已有 10 项附件，请先移除部分附件" :
                "原会话草稿还可添加 \(capacity) 张图片")
        }
        let references = try await AIMobileScreenFrameArchive.shared.retainSelected(
            frameIDs: frameIDs, context: binding.context,
            usageSessionID: "draft:" + UUID().uuidString.lowercased())
        do {
            try Task.checkCancellation()
            try validateScreenFrameImport(binding)
            guard references.count <= screenFrameAttachmentCapacity(binding) else {
                throw AIBackendError(message: "原会话草稿的附件数量已变化，请减少选择后重试")
            }
        }
        catch {
            try? await AIMobileScreenFrameArchive.shared.release(references: references)
            throw error
        }
        let imported = references.map { AIImportedFile(relativePath: $0.relativePath,
            mimeType: "image/png", isImage: true, archiveReference: $0) }
        return addAttachments(imported, to: binding.snapshot.importTarget)
    }

    func discardScreenFrameArchive(_ binding: AIScreenFrameImportBinding) async throws {
        try validateScreenFrameImport(binding)
        try await AIMobileScreenFrameArchive.shared.discard(context: binding.context)
        try validateScreenFrameImport(binding)
        AIMobileScreenCapture.shared.forgetFinishedArchive(batchID: binding.id)
        screenFrameImports.removeAll { $0.id == binding.id }
        screenFrameImportRevision &+= 1
    }

    @discardableResult
    func addAttachments(_ files: [AIImportedFile], to target: AIAttachmentImportTarget) -> Int {
        guard !files.isEmpty else { return 0 }
        guard let session = attachmentSession(for: target) else {
            discardImportedFiles(files)
            showTransientError("原会话已关闭，请重新选择媒体")
            return 0
        }
        let key = target.remoteRoomKey ?? session
        let remaining = max(0, 10 - pendingAttachments[key, default: []].count)
        var seen = Set(pendingAttachments[key, default: []].map(\.relativePath))
        let existingTokens = Set(pendingAttachments[key, default: []]
            .compactMap { $0.archiveReference?.referenceID })
        var accepted: [AIImportedFile] = []
        var extra: [AIImportedFile] = []
        for file in files {
            let duplicateFrame = file.archiveReference != nil && seen.contains(file.relativePath)
            if accepted.count < remaining && !duplicateFrame {
                accepted.append(file)
                seen.insert(file.relativePath)
            } else { extra.append(file) }
        }
        pendingAttachments[key, default: []].append(contentsOf: accepted)
        if !extra.isEmpty {
            discardImportedFiles(extra.filter {
                guard let reference = $0.archiveReference else { return true }
                return !existingTokens.contains(reference.referenceID)
            })
            if accepted.count == remaining {
                showTransientError("每条消息最多添加 10 项附件，超出的文件未加入草稿")
            }
        }
        return accepted.count
    }

    func discardImportedFile(_ file: AIImportedFile) {
        discardImportedFiles([file])
    }

    private func discardImportedFiles(_ files: [AIImportedFile]) {
        let references = files.compactMap(\.archiveReference).filter {
            screenFrameHistoryPins[$0.referenceID] == nil &&
                !screenFrameSubmissionPins.contains($0.referenceID) &&
                !outgoingProtectedReferenceIDs.contains($0.referenceID) &&
                outgoingIntakeProtection[$0.relativePath] == nil
        }
        let archiveRoot = URL(fileURLWithPath: workspacePath, isDirectory: true)
            .appendingPathComponent(".maichat/screen-frame-archive", isDirectory: true)
            .standardizedFileURL.resolvingSymlinksInPath().path + "/"
        let urls = files.filter { $0.archiveReference == nil &&
            !outgoingProtectedPaths.contains($0.relativePath) && outgoingIntakeProtection[$0.relativePath] == nil }.compactMap {
            AIAssistantPathPolicy.resolve($0.relativePath, workspacePath: workspacePath)
        }.filter { !$0.path.hasPrefix(archiveRoot) }
        Task.detached(priority: .utility) {
            try? await AIMobileScreenFrameArchive.shared.release(references: references)
            for url in urls { try? FileManager.default.removeItem(at: url) }
        }
    }

    private func prepareScreenFrameHistory(_ references: [AIMobileScreenArchiveReference],
                                           sessionID: String) async throws {
        guard !references.isEmpty else { return }
        let expectedAccount = screenFrameCurrentAccountID
        let expectedWorkspace = workspacePath
        let pending = references.filter { screenFrameHistoryPins[$0.referenceID] == nil }
        screenFrameSubmissionPins.formUnion(pending.map(\.referenceID))
        do {
            try await AIMobileScreenFrameArchive.shared.assignSession(
                references: references, usageSessionID: sessionID)
            guard self === Self.shared, screenFrameCurrentAccountID == expectedAccount,
                  workspacePath == expectedWorkspace, !deletedDraftSessions.contains(sessionID) else {
                throw AIBackendError(message: "账号或工作区已变化，未发送截图")
            }
            for reference in references { screenFrameHistoryPins[reference.referenceID] = sessionID }
            screenFrameSubmissionPins.subtract(pending.map(\.referenceID))
        } catch {
            screenFrameSubmissionPins.subtract(pending.map(\.referenceID))
            let stillPending = Set(pendingAttachments.values.flatMap { $0 }
                .compactMap { $0.archiveReference?.referenceID })
            let abandoned = pending.filter { !outgoingProtectedReferenceIDs.contains($0.referenceID) &&
                (self !== Self.shared || !stillPending.contains($0.referenceID)) }
            try? await AIMobileScreenFrameArchive.shared.release(references: abandoned)
            throw error
        }
    }

    /// Only a confirmed rejection may move newly prepared pins back to the draft.
    /// An unknown native receipt could already be in history and must remain held.
    private func restoreScreenFrameDraftAfterRejectedSteering(
        _ references: [AIMobileScreenArchiveReference], sessionID: String
    ) async {
        let prepared = references.filter { screenFrameHistoryPins[$0.referenceID] == sessionID }
        guard !prepared.isEmpty else { return }
        do {
            try await AIMobileScreenFrameArchive.shared.assignSession(references: prepared,
                usageSessionID: "draft:" + UUID().uuidString.lowercased())
            for reference in prepared { screenFrameHistoryPins.removeValue(forKey: reference.referenceID) }
            let pending = Set(pendingAttachments.values.flatMap { $0 }
                .compactMap { $0.archiveReference?.referenceID })
            let abandoned = prepared.filter { self !== Self.shared || !pending.contains($0.referenceID) }
            try? await AIMobileScreenFrameArchive.shared.release(references: abandoned)
        } catch {
            // Keep the history pin if rollback cannot be confirmed; never delete
            // pixels which may still belong to an accepted or retained message.
        }
    }

    private func releaseScreenFrameHistory(sessionID: String, workspace: URL) async {
        do {
            let unavailable = try await AIMobileScreenFrameArchive.shared.releaseSession(
                workspace: workspace, sessionID: sessionID)
            let released = Set(screenFrameHistoryPins.filter { $0.value == sessionID }.keys)
            screenFrameHistoryPins = screenFrameHistoryPins.filter { $0.value != sessionID }
            // An uncertain native send can leave its already-pinned item in
            // the draft. Explicit history cleanup also removes that stale
            // draft item; newer selections have different tokens and remain.
            for key in Array(pendingAttachments.keys) {
                pendingAttachments[key]?.removeAll {
                    $0.archiveReference.map { released.contains($0.referenceID) } ?? false
                }
                if pendingAttachments[key]?.isEmpty == true { pendingAttachments.removeValue(forKey: key) }
            }
            if unavailable > 0 {
                showTransientError("对话已清理，部分旧图片批次不可读取，原文件仍保留。")
            }
        } catch {
            showTransientError("对话已清理，但截图引用清理失败：" + error.localizedDescription)
        }
    }

    func removeAttachment(_ file: AIImportedFile, from session: String) {
        let key = attachmentKey(for: session)
        let removed = pendingAttachments[key]?.filter {
            $0.attachmentIdentity == file.attachmentIdentity
        } ?? []
        pendingAttachments[key]?.removeAll { $0.attachmentIdentity == file.attachmentIdentity }
        if pendingAttachments[key]?.isEmpty == true {
            pendingAttachments.removeValue(forKey: key)
        }
        discardImportedFiles(removed)
    }
    func importFile(_ url: URL) async -> AIImportedFile? {
        do { return try await backend.importDocument(url) }
        catch { self.error = error.localizedDescription; return nil }
    }

    func importVideoFile(_ url: URL) async -> AIImportedFile? {
        do { return try await backend.importVideo(url) }
        catch { self.error = error.localizedDescription; return nil }
    }

    func importSessionFile(_ url: URL) async -> AIImportedFile? {
        do { return try await backend.importSessionFile(url) }
        catch { self.error = error.localizedDescription; return nil }
    }
}
