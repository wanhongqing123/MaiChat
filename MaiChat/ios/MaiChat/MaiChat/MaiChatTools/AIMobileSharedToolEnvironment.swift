import Foundation

// Trusted native metadata is kept separate from the model's JSON arguments.
// A copied ID cannot prolong the original callback or revive a canceled call.
final class AIMobileInvocationLease: @unchecked Sendable {
    let id: String
    let workspace: String
    let sessionID: String
    let owner: String
    init(id: String, workspace: String, sessionID: String, owner: String) {
        self.id = id; self.workspace = workspace; self.sessionID = sessionID; self.owner = owner
    }
    var isCurrent: Bool { id.withCString { maiMobileToolInvocationCurrent($0) == 1 } }
    @MainActor var canUseCurrentAccount: Bool {
        isCurrent && AIMobileHostToolProvider.shared.appState?.maiChatAccountID == owner
    }
}

enum AIMobileInvocationContext {
    @TaskLocal static var current: AIMobileInvocationLease?
}

final class AIMobileSharedCallbackContext: @unchecked Sendable {
    let owner: String
    let generation: UInt64
    private let lock = NSLock()
    private var active = true
    init(owner: String, generation: UInt64) { self.owner = owner; self.generation = generation }
    func revoke() { lock.lock(); active = false; lock.unlock() }
    var isCurrent: Bool { lock.lock(); defer { lock.unlock() }; return active }
}

private final class AIMobileSharedResponse: @unchecked Sendable {
    private let lock = NSLock()
    private var result: String?
    private var abandoned = false
    func put(_ value: String) -> Bool {
        lock.lock(); defer { lock.unlock() }
        guard !abandoned else { return false }; result = value; return true
    }
    func take() -> String? { lock.lock(); defer { lock.unlock() }; return result }
    func abandon() { lock.lock(); abandoned = true; result = nil; lock.unlock() }
}

private func aiSharedOwnedResponse(_ object: [String: Any]) -> UnsafePointer<CChar>? {
    guard let data = try? JSONSerialization.data(withJSONObject: object),
          let text = String(data: data, encoding: .utf8) else { return nil }
    return text.withCString { strdup($0).map { UnsafePointer($0) } }
}

let aiMobileSharedToolHandler: @convention(c) (
    UnsafeMutableRawPointer?, UnsafePointer<CChar>?, UnsafePointer<CChar>?, UnsafePointer<CChar>?
) -> UnsafePointer<CChar>? = { rawContext, rawName, rawArguments, rawInvocation in
    guard let rawContext, let rawName, let rawArguments, let rawInvocation, !Thread.isMainThread else {
        return aiSharedOwnedResponse(["ok": false, "errorCode": "invalid_input", "error": "Invalid native tool invocation."])
    }
    let context = Unmanaged<AIMobileSharedCallbackContext>.fromOpaque(rawContext).takeUnretainedValue()
    let name = String(cString: rawName), arguments = String(cString: rawArguments)
    guard context.isCurrent,
          let metadata = try? JSONSerialization.jsonObject(with: Data(String(cString: rawInvocation).utf8)) as? [String: Any],
          let id = metadata["id"] as? String else {
        return aiSharedOwnedResponse(["ok": false, "errorCode": "canceled", "error": "The original account or call was revoked."])
    }
    let lease = AIMobileInvocationLease(id: id, workspace: metadata["workspace"] as? String ?? "",
        sessionID: metadata["sessionId"] as? String ?? "", owner: context.owner)
    guard lease.isCurrent else {
        return aiSharedOwnedResponse(["ok": false, "errorCode": "canceled", "error": "The original call is no longer live."])
    }
    let box = AIMobileSharedResponse(), finished = DispatchSemaphore(value: 0)
    let query = name == "maichat_get_messages" || name == "maichat_search_messages"
    let deadline = DispatchTime.now() + .seconds(query ? 5 : 90)
    let admission: LocalChatMessageQueryAdmission.Lease?
    if query {
        admission = try? AIMobileHostToolProvider.imQueryAdmission.captureCurrent()
        guard admission != nil else {
            return aiSharedOwnedResponse(["ok": false, "errorCode": "canceled", "error": "The IM account is no longer current."])
        }
    } else { admission = nil }
    let task = Task.detached(priority: .userInitiated) {
        await AIMobileInvocationContext.$current.withValue(lease) {
            let result = await AIMobileHostToolProvider.shared.execute(name: name, argumentsJSON: arguments,
                messageQueryDeadline: query ? deadline.uptimeNanoseconds : nil, messageQueryAdmission: admission)
            let object: [String: Any]
            if !context.isCurrent || !lease.isCurrent || Task.isCancelled {
                object = ["ok": false, "errorCode": "canceled", "error": "The account or tool call ended while executing."]
            } else if let output = result.output { object = ["ok": true, "output": output] }
            else { object = ["ok": false, "errorCode": result.errorCode ?? "internal", "error": result.errorMessage ?? "Host tool failed."] }
            if let data = try? JSONSerialization.data(withJSONObject: object),
               let text = String(data: data, encoding: .utf8), box.put(text) { finished.signal() }
        }
    }
    while finished.wait(timeout: min(deadline, .now() + .milliseconds(50))) != .success {
        if !context.isCurrent || !lease.isCurrent || DispatchTime.now() >= deadline {
            box.abandon(); task.cancel()
            return aiSharedOwnedResponse(["ok": false, "errorCode": lease.isCurrent ? "busy" : "canceled",
                "error": "The call ended or exceeded its deadline; inspect execution state before retrying a write."])
        }
    }
    guard let text = box.take() else { return nil }
    return text.withCString { strdup($0).map { UnsafePointer($0) } }
}

let aiMobileSharedToolContextRelease: @convention(c) (UnsafeMutableRawPointer?) -> Void = { context in
    if let context { Unmanaged<AIMobileSharedCallbackContext>.fromOpaque(context).release() }
}

final class AIMobileSharedToolEnvironment: @unchecked Sendable {
    let owner: String
    let generation: UInt64
    let handle: UInt
    let callback: AIMobileSharedCallbackContext
    let callbackPointer: UInt
    init(owner: String) throws {
        self.owner = owner
        generation = UInt64.random(in: 1..<UInt64.max)
        callback = AIMobileSharedCallbackContext(owner: owner, generation: generation)
        let raw = Unmanaged.passRetained(callback).toOpaque()
        guard let host = maiMobileToolHostCreateV2(raw, aiMobileSharedToolHandler,
            aiMaiChatHostToolResponseFree, aiMobileSharedToolContextRelease) else {
            Unmanaged<AIMobileSharedCallbackContext>.fromOpaque(raw).release()
            throw AIBackendError(message: "账号工具环境初始化失败")
        }
        handle = UInt(bitPattern: host); callbackPointer = UInt(bitPattern: raw)
    }
    func revoke() { callback.revoke(); maiMobileToolHostRevoke(UnsafeMutableRawPointer(bitPattern: handle)) }
    deinit {
        callback.revoke()
        maiMobileToolHostDestroy(UnsafeMutableRawPointer(bitPattern: handle))
    }
}

@MainActor final class AIMobileSharedToolEnvironmentRegistry {
    static let shared = AIMobileSharedToolEnvironmentRegistry()
    private var current: AIMobileSharedToolEnvironment?
    func environment(owner: String) throws -> AIMobileSharedToolEnvironment {
        guard !owner.isEmpty else { throw AIBackendError(message: "请先登录 MaiChat 账号") }
        if let current, current.owner == owner, current.callback.isCurrent { return current }
        revoke()
        let environment = try AIMobileSharedToolEnvironment(owner: owner)
        current = environment; return environment
    }
    func revoke() { current?.revoke(); current = nil }
}

// Supplier credentials use the installed MaiChat account cache/service. No
// login token, Codex auth.json or environment-variable fallback is consulted.
let aiMobileCodexCredentialResolver: maichat_codex_routed_credential_callback = {
    generation, bindingBytes, bindingCount, refresh, output, capacity, written, rawContext in
    written?.pointee = 0
    guard let rawContext, let bindingBytes, let output, let written,
          bindingCount > 0, bindingCount <= 128, refresh <= 1, !Thread.isMainThread else { return 2 }
    let context = Unmanaged<AIMobileSharedCallbackContext>.fromOpaque(rawContext).takeUnretainedValue()
    guard context.isCurrent, generation == context.generation else { return 2 }
    let provider = String(decoding: UnsafeBufferPointer(start: bindingBytes, count: bindingCount), as: UTF8.self)
    guard ["glm", "deepseek", "openrouter", "openai"].contains(provider) else { return 2 }
    if refresh == 1 || AICloudCredentialStore.shared.apiKey(provider).isEmpty {
        let result = AIMobileSharedResponse(), finished = DispatchSemaphore(value: 0)
        let task = Task.detached {
            let refreshed = (try? await AICloudCredentialSync.refreshAccountModelKeysIfAvailable()) == true
            if result.put(refreshed ? "yes" : "no") { finished.signal() }
        }
        guard finished.wait(timeout: .now() + .seconds(20)) == .success,
              result.take() == "yes" else { result.abandon(); task.cancel(); return 1 }
    }
    let key = AICloudCredentialStore.shared.apiKey(provider)
    let data = Array(key.utf8)
    guard context.isCurrent, generation == context.generation else { return 2 }
    guard !data.isEmpty, data.count <= capacity, data.count <= 4096,
          !data.contains(where: { $0 < 32 || $0 == 127 }) else { return 1 }
    data.withUnsafeBufferPointer { if let base = $0.baseAddress { output.update(from: base, count: $0.count) } }
    written.pointee = data.count
    return 0
}
