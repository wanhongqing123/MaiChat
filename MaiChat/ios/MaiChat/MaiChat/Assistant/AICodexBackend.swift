// Platform scheduling/ownership only. Native Codex owns its real threads,
// history and permission identities; shared C++ projects all display events.
import CryptoKit
import Foundation

actor AICodexBackend {
    private var handle: UInt = 0
    private var environment: AIMobileSharedToolEnvironment?
    private(set) var workspace = ""

    func open(environment: AIMobileSharedToolEnvironment, routes: Data) throws {
        guard handle == 0, environment.callback.isCurrent else { throw AIBackendError(message: "账号不可用") }
        let digest = SHA256.hash(data: Data(environment.owner.utf8)).map { String(format: "%02x", $0) }.joined()
        var root = try FileManager.default.url(for: .applicationSupportDirectory, in: .userDomainMask,
            appropriateFor: nil, create: true).appendingPathComponent("CodexAccounts/" + digest, isDirectory: true)
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--owned-codex-mobile-ui-test"),
           let run = ProcessInfo.processInfo.environment["MAICHAT_CODEX_TEST_RUN"], UUID(uuidString: run) != nil {
            root = root.appendingPathComponent("OwnedUITests/" + run, isDirectory: true)
        }
        #endif
        let store = root.appendingPathComponent("store", isDirectory: true)
        let work = root.appendingPathComponent("workspace", isDirectory: true)
        try FileManager.default.createDirectory(at: store, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: work, withIntermediateDirectories: true)
        // iOS does not have a command-line helper. Never select a local process
        // environment or borrow a desktop login/configuration as a fallback.
        let environments = store.appendingPathComponent("environments.toml")
        if !FileManager.default.fileExists(atPath: environments.path) {
            try Data("default = \"none\"\ninclude_local = false\n".utf8).write(to: environments, options: .atomic)
        }
        guard let path = Bundle.main.privateFrameworksURL?.appendingPathComponent("libcodex_maichat_agent.dylib").path,
              let raw = path.withCString({ maiMobileCodexCreate(UnsafeMutableRawPointer(bitPattern: environment.handle),
                    $0, UnsafeMutableRawPointer(bitPattern: environment.callbackPointer), aiMobileCodexCredentialResolver) }) else {
            throw AIBackendError(message: "Codex 核心未能加载")
        }
        self.environment = environment; handle = UInt(bitPattern: raw); workspace = work.path
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--owned-codex-mobile-ui-test") {
            try Data("Owned mobile attachment".utf8).write(to: work.appendingPathComponent("owned-codex-file.txt"), options: .atomic)
            if let png = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/iZk9HQAAAABJRU5ErkJggg==") {
                try png.write(to: work.appendingPathComponent("owned-codex.png"), options: .atomic)
            }
        }
        #endif
        do {
            let models = try JSONSerialization.jsonObject(with: routes) as? [[String: Any]] ?? []
            guard let first = models.first, let model = first["model"], let binding = first["credential_binding"] else {
                throw AIBackendError(message: "没有可用的账号模型")
            }
            let options: [String: Any] = ["storage_directory": store.path, "workspace": work.path,
                "account_generation": environment.generation, "credential_binding": binding,
                "model": model, "model_routes": Array(models.dropFirst())]
            _ = try request(JSONSerialization.data(withJSONObject: ["command": "configure",
                "account_id": environment.owner, "options": options]))
        } catch { close(); throw error }
    }

    func request(_ data: Data) throws -> Data {
        guard handle != 0, environment?.callback.isCurrent == true,
              let text = String(data: data, encoding: .utf8),
              let response = text.withCString({ maiMobileCodexRequest(UnsafeMutableRawPointer(bitPattern: handle), $0) }) else {
            throw AIBackendError(message: "Codex 会话环境已失效")
        }
        defer { maiMobileCodexFree(response) }
        let bytes = Data(String(cString: response).utf8)
        let value = try JSONSerialization.jsonObject(with: bytes) as? [String: Any] ?? [:]
        guard value["ok"] as? Bool == true else {
            throw AIBackendError(message: "Codex 请求未受理：" + (value["errorCode"] as? String ?? "unknown"))
        }
        return bytes
    }

    func poll() throws -> Data {
        guard environment?.callback.isCurrent == true else {
            close(); throw AIBackendError(message: "MaiChat 账号已退出或切换")
        }
        guard handle != 0, let response = maiMobileCodexPoll(UnsafeMutableRawPointer(bitPattern: handle)) else {
            throw AIBackendError(message: "Codex 未启动")
        }
        defer { maiMobileCodexFree(response) }
        return Data(String(cString: response).utf8)
    }

    func close() {
        guard handle != 0 else { return }
        let retired = handle, retained = environment
        handle = 0; environment = nil
        maiMobileCodexRevoke(UnsafeMutableRawPointer(bitPattern: retired))
        // Native shutdown can await canceled work. Never block MainActor or
        // release the credential callback while the original engine is busy.
        Task.detached(priority: .utility) {
            while maiMobileCodexDestroy(UnsafeMutableRawPointer(bitPattern: retired), 1000) == 2 {
                try? await Task.sleep(for: .milliseconds(100))
            }
            withExtendedLifetime(retained) {}
        }
    }
    deinit {
        if handle != 0 {
            let retired = handle, retained = environment
            maiMobileCodexRevoke(UnsafeMutableRawPointer(bitPattern: retired))
            Task.detached(priority: .utility) {
                while maiMobileCodexDestroy(UnsafeMutableRawPointer(bitPattern: retired), 1000) == 2 {
                    try? await Task.sleep(for: .milliseconds(100))
                }
                withExtendedLifetime(retained) {}
            }
        }
    }
}
