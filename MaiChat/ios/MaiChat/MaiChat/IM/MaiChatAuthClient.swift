// 文件作用：调用账号服务完成手机号登录、令牌刷新及移动端凭证获取。
// 阅读边界：本文件不保存长期模型密钥；安全存储由账号状态和系统存储层负责。
// 封装手机号验证、账号登录、刷新令牌及服务端 IM 凭据请求。
import Foundation
import CryptoKit
import UIKit
import OSLog
import MaiChatCore

extension Notification.Name {
    static let maiChatAccountSessionReplaced = Notification.Name("MaiChatAccountSessionReplaced")
    static let maiChatAccountDeviceSlotRequired =
        Notification.Name("MaiChatAccountDeviceSlotRequired")
    static let maiChatAccountDeletion = Notification.Name("MaiChatAccountDeletion")
}

struct MaiChatAuthChallenge: Decodable, Sendable {
    let challengeId: String
    let expiresIn: Int
    let resendAfter: Int
}

struct MaiChatAccountDeletionOptions: Decodable, Sendable {
    let hasPassword: Bool
    let phoneMasked: String?
    let processingDays: Int
}

struct MaiChatAccountDeletionReceipt: Codable, Sendable {
    let requestId: String
    let status: String
    let dueAt: Int64
    let supportEmail: String
    let receiptToken: String
    let completedAt: Int64?
}

struct MaiChatAccountDeletionStatus: Decodable, Sendable {
    let requestId: String
    let status: String
    let dueAt: Int64
    let completedAt: Int64?
    let supportEmail: String
}

struct MaiChatSafetyReportReceipt: Decodable, Sendable {
    let reportId: String
    let status: String
}

struct MaiChatSafetyReport: Decodable, Sendable, Identifiable {
    let id: String
    let reason: String
    let status: String
    let createdAt: Int64
    let reviewedAt: Int64?
    let resolution: String?
}

private struct MaiChatSafetyReportList: Decodable, Sendable {
    let reports: [MaiChatSafetyReport]
}

struct MaiChatAuthUser: Decodable, Sendable {
    let id: String
    let imUserId: String
    let nickname: String?
    let phoneMasked: String?
}

struct MaiIMEndpoint: Codable, Sendable {
    let ip: String
    let quic, tls, wss: UInt16
}

struct MaiChatAuthSession: Decodable, Sendable {
    let maiimNodes: [MaiIMEndpoint]?
    let accessToken: String
    let refreshToken: String
    let expiresIn: Int
    let user: MaiChatAuthUser
}

struct MaiChatFriend: Decodable, Sendable {
    let accountId: String
    let nickname: String?
    let imUserId: String
    let createdAt: Int64
}

struct MaiChatFriendRequest: Decodable, Sendable {
    let id: String
    let accountId: String
    let nickname: String?
    let imUserId: String
    let createdAt: Int64
}

private struct MaiChatFriendList: Decodable, Sendable {
    let friends: [MaiChatFriend]
}

private struct MaiChatFriendRequests: Decodable, Sendable {
    let incoming: [MaiChatFriendRequest]
    let outgoing: [MaiChatFriendRequest]
}

private struct MaiChatFriendDecision: Decodable, Sendable {
    let status: String
}

private struct MaiChatFriendRemoval: Decodable, Sendable {
    let deleted: Bool
}

enum MaiChatSocialProvider: String, Sendable {
    case wechat
    case qq

    var displayName: String { self == .wechat ? "微信" : "QQ" }
}

/// 正式 SDK 适配器只把平台颁发的凭据交给账号服务，不在本机信任 openid。
enum MaiChatSocialCredential: Sendable {
    case wechatAuthorizationCode(String)
    case qqSDKAccessToken(String)

    var provider: MaiChatSocialProvider {
        switch self {
        case .wechatAuthorizationCode: return .wechat
        case .qqSDKAccessToken: return .qq
        }
    }
}

struct MaiChatSocialBindingIntent: Sendable {
    let provider: MaiChatSocialProvider
    let bindingToken: String
    let expiresIn: Int
}

enum MaiChatSocialLoginResult: Sendable {
    case signedIn(MaiChatAuthSession)
    case bindingRequired(MaiChatSocialBindingIntent)
}

private struct MaiChatSocialBindingResponse: Decodable, Sendable {
    let bindingToken: String
    let expiresIn: Int
    let phoneBindingRequired: Bool
}

struct MaiChatDesktopLoginRequestInfo: Decodable, Sendable {
    let appId: String?
    let deviceName: String?
    let platform: String
    let displayCode: String
    let status: String
    let expiresIn: Int

    var canDecide: Bool { status == "pending" || status == "scanned" }
}

private struct MaiChatCurrentAccount: Decodable, Sendable {
    let user: MaiChatAuthUser
}

private struct MaiChatDesktopLoginDecision: Decodable, Sendable {
    let status: String
}

struct MaiChatIMCredential: Decodable, Sendable {
    let sdkAppId: Int
    let userId: String
    let userSig: String
    let expiresAt: Int
}

struct MaiChatRemoteDesktopCredential: Decodable, Sendable {
    struct Server: Decodable, Sendable {
        let urls: [String]
        let username: String
        let credential: String
    }
    let ownerUserId: String
    let deviceId: String
    let userId: String
    let iceTransportPolicy: String
    let iceServers: [Server]
    let expiresAt: Int
}

struct MaiChatSeedanceCredential: Decodable, Sendable {
    let apiKey: String
    let expiresAt: Int
}

struct MaiChatBailianCredential: Decodable, Sendable {
    let apiKey: String
    let expiresAt: Int
    let wanWorkspaceId: String
}

struct MaiChatAccountModelKeys: Decodable, Sendable {
    let apiKeys: [String: String]
}

struct MaiChatMediaServiceAccess: Sendable {
    let baseURL: String
    let accountToken: String
}

struct MaiChatVideoCircleAccess: Sendable {
    let authBaseURL: String
    let mediaBaseURL: String
    let accountToken: String
}

struct MaiChatCloudDriveAccess: Sendable {
    let authBaseURL: String
    let accountToken: String
}

private struct MaiChatAuthServerError: Decodable {
    let error: String
    let code: String?
}

enum MaiChatAuthError: LocalizedError {
    case invalidServerResponse
    case requestFailed(String)
    case sessionExpired
    case sessionReplaced
    case deviceSlotRequired
    case accountDeleted
    case identityMismatch
    case desktopCodeMismatch
    case desktopRequestUnavailable

    var errorDescription: String? {
        switch self {
        case .invalidServerResponse: return "登录服务返回的数据无效"
        case let .requestFailed(message):
            let translations = [
                "Invalid phone or purpose": "手机号格式不正确",
                "Please wait before requesting another code": "请求太频繁，请稍后再试",
                "Verification code could not be sent": "验证码发送失败，请稍后再试",
                "Invalid or expired verification code": "验证码错误或已过期",
                "Phone or password is incorrect": "手机号或密码错误",
                "Minimum age confirmation required": "请先确认已年满 14 周岁",
                "Please wait before trying again": "登录尝试过多，请稍后再试",
                // 新旧服务端的长度提示分别映射，滚动升级时以实际响应为准。
                "Password must be 6-32 characters": "密码须为 6–32 个字符",
                "Password must be 15-128 characters": "当前服务要求密码为 15–128 个字符",
                "Sign in again before changing the password": "请重新登录后再修改密码",
                "Desktop login request not found": "未找到这次电脑登录请求",
                "Desktop login request expired": "电脑登录二维码已过期，请刷新后重试",
                "Desktop login request already decided": "这次电脑登录请求已处理",
                "Mobile session required": "请先在手机或平板上登录",
                "Invalid social login request": "第三方登录凭据无效，请重试",
                "Social login is unavailable": "第三方登录暂不可用，请稍后重试",
                "Social credential is invalid": "第三方授权已失效，请重新授权",
                "Invalid social binding request": "手机号绑定请求无效，请重新授权",
                "Social binding expired": "绑定已过期，请重新使用第三方账号登录",
                "Social identity is already bound": "此第三方账号已绑定其他手机号",
                "Account already has this social provider": "此手机号已绑定另一个同类第三方账号",
                "Account unavailable": "账号暂不可用",
                "Invalid friend phone number": "手机号格式不正确",
                "Cannot add your own account": "不能添加自己为好友",
                "MaiChat account not found": "这个手机号尚未注册账号",
                "Friend lookup requests are too frequent": "查找好友过于频繁，请稍后再试",
                "Confirm the current MaiChat account ID": "请确认当前账号 ID",
                "Password or SMS confirmation is required": "请用密码或短信验证码确认",
                "Account confirmation failed": "账号确认失败，请检查密码或验证码",
                "This account uses password confirmation": "请用登录密码确认",
                "Too many reports": "举报过于频繁，请稍后再试",
            ]
            return translations[message] ?? message
        case .sessionExpired: return "登录已过期，请重新用手机号登录"
        case .sessionReplaced: return "账号已在另一台同类设备登录，请重新登录"
        case .deviceSlotRequired: return "请更新 App 后重新登录"
        case .accountDeleted: return "账号注销申请已提交，本机数据将被清理"
        case .identityMismatch: return "当前 IM 账号与手机号账号不一致，请重新登录"
        case .desktopCodeMismatch: return "电脑上的验证码与此请求不一致，请重新扫码"
        case .desktopRequestUnavailable: return "这次电脑登录请求已处理，请刷新二维码后重试"
        }
    }
}

/// 统一账号的网络协议。刷新令牌只放在本机 Keychain；访问令牌只留在内存。
/// 手机号登录的 UserSig 只能由服务端签发，客户端不持有 IM 签名密钥。
actor MaiChatAuthClient {
    static let shared = MaiChatAuthClient()

    // UI 测试显式注入本机账号后才连接模拟服务；普通模拟器运行仍使用正式账号服务。
    #if DEBUG && targetEnvironment(simulator)
    private let baseURL: URL = {
        let environment = ProcessInfo.processInfo.environment
        guard environment["MAICHAT_LOCAL_UI_PHONE"] != nil else {
            return URL(string: "https://ichat.life/api/v1/")!
        }
        let configuredPort = Int(environment["MAICHAT_LOCAL_UI_AUTH_PORT"] ?? "")
        let port = configuredPort.flatMap { (1...65535).contains($0) ? $0 : nil } ?? 18190
        return URL(string: "http://127.0.0.1:\(port)/v1/")!
    }()
    #else
    private let baseURL = URL(string: "https://ichat.life/api/v1/")!
    #endif
    private let refreshStore = KeychainSecretStore(account: "maichat-account-refresh-token")
    #if DEBUG && targetEnvironment(simulator)
    // 仅用于模拟器扫码测试。不接收外部令牌、不写 Keychain，不触发 IM 登录。
    func useStudioFixture() async throws {
        struct LocalPhone: Decodable { let accessToken: String; let mock: Bool }
        guard baseURL.host == "127.0.0.1", ProcessInfo.processInfo.arguments.contains("--studio-loopback-ui-test")
        else { throw MaiChatAuthError.invalidServerResponse }
        let phone: LocalPhone = try await request("test/studio-phone", method: "POST", body: [:])
        guard phone.mock else { throw MaiChatAuthError.invalidServerResponse }
        accessToken = phone.accessToken
        accessExpiresAt = Date().addingTimeInterval(120)
    }

    private var localTestRefreshToken = ""
    private var usesLocalTestServer: Bool {
        ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_PHONE"] != nil
    }
    private var usesEphemeralTestStore: Bool {
        usesLocalTestServer ||
            ProcessInfo.processInfo.environment["MAICHAT_PROD_SYNC_TEST_ACCOUNT"] != nil
    }
    #endif
    private var syncNodes = ""
    private var accessToken: String?
    private var accessExpiresAt = Date.distantPast
    private var refreshTask: Task<String, Error>?
    private var refreshAttempt: String?
    private var sessionVersion: UInt64 = 0
    // STS 凭据与当前账号共用认证代际；不写入 Keychain、配置、诊断或聊天记录。
    private var asrCredentialCache = MaiChatASRCredentialCache()
    private var sentenceCache = MaiChatASRCredentialCache()
    private var asrCredentialTask: (
        sessionVersion: UInt64, id: UUID, task: Task<MaiChatASRCredential, Error>
    )?
    // 阿里云 NLS Token 与腾讯 STS 分开缓存，共用同一账号代际和退出清理。
    private var aliyunASRCredentialCache = MaiChatAliyunASRCredentialCache()
    private var aliyunASRCredentialTask: (
        sessionVersion: UInt64, id: UUID, task: Task<MaiChatAliyunASRCredential, Error>
    )?

    private func mobileDeviceFields() async -> [String: Any] {
        let slot = await MainActor.run {
            UIDevice.current.userInterfaceIdiom == .pad ? "tablet" : "ios_phone"
        }
        return slot == "tablet"
            ? ["device_slot": slot, "device_platform": "ios"]
            : ["device_slot": slot]
    }

    func requestCode(
        phone: String, purpose: String = "login", ageConfirmed: Bool
    ) async throws -> MaiChatAuthChallenge {
        try await request(
            "auth/sms/challenge", method: "POST",
            body: [
                "phone": phone, "purpose": purpose,
                "age_confirmed_14_plus": ageConfirmed
            ]
        )
    }

    func verifyCode(
        phone: String, challengeId: String, code: String, ageConfirmed: Bool
    ) async throws -> MaiChatAuthSession {
        let device = await mobileDeviceFields()
        let session: MaiChatAuthSession = try await request(
            "auth/sms/verify", method: "POST",
            body: [
                "phone": phone, "challenge_id": challengeId, "code": code,
                "age_confirmed_14_plus": ageConfirmed
            ].merging(device) { _, new in new }
        )
        advanceSessionVersion()
        try adopt(session)
        return session
    }

    func loginWithPassword(
        account: String, password: String, ageConfirmed: Bool
    ) async throws -> MaiChatAuthSession {
        let device = await mobileDeviceFields()
        let cleanAccount = account.trimmingCharacters(in: .whitespacesAndNewlines)
        let phoneCandidate = cleanAccount.replacingOccurrences(
            of: "[ -]", with: "", options: .regularExpression
        )
        let isPhone = phoneCandidate.range(
            of: "^(\\+86)?1[3-9][0-9]{9}$", options: .regularExpression
        ) != nil
        let identity: [String: Any] = isPhone ?
            ["phone": phoneCandidate] : ["account_id": cleanAccount]
        let session: MaiChatAuthSession = try await request(
            "auth/password/login", method: "POST",
            body: [
                "password": password,
                "age_confirmed_14_plus": ageConfirmed
            ].merging(identity) { _, new in new }.merging(device) { _, new in new }
        )
        advanceSessionVersion()
        try adopt(session)
        return session
    }

    func resetPassword(
        phone: String, challengeId: String, code: String,
        newPassword: String, ageConfirmed: Bool
    ) async throws -> MaiChatAuthSession {
        let device = await mobileDeviceFields()
        let session: MaiChatAuthSession = try await request(
            "auth/password/reset", method: "POST",
            body: [
                "phone": phone, "challenge_id": challengeId, "code": code,
                "new_password": newPassword, "age_confirmed_14_plus": ageConfirmed
            ].merging(device) { _, new in new }
        )
        advanceSessionVersion()
        try adopt(session)
        return session
    }

    /// 仅接受正式 SDK 适配器交来的微信 code 或 QQ token；服务端校验后决定登录或绑手机。
    func loginSocial(
        credential: MaiChatSocialCredential, ageConfirmed: Bool
    ) async throws -> MaiChatSocialLoginResult {
        let path: String
        let credentialField: String
        let value: String
        switch credential {
        case let .wechatAuthorizationCode(code):
            path = "auth/social/wechat/login"
            credentialField = "code"
            value = code
        case let .qqSDKAccessToken(token):
            path = "auth/social/qq/login"
            credentialField = "access_token"
            value = token
        }
        let device = await mobileDeviceFields()
        let (data, status) = try await requestData(
            path, method: "POST",
            body: [credentialField: value, "age_confirmed_14_plus": ageConfirmed]
                .merging(device) { _, new in new }
        )
        switch status {
        case 200:
            let session: MaiChatAuthSession = try decodeResponse(data)
            advanceSessionVersion()
            try adopt(session)
            return .signedIn(session)
        case 202:
            let response: MaiChatSocialBindingResponse = try decodeResponse(data)
            guard response.phoneBindingRequired, response.expiresIn > 0,
                  response.bindingToken.range(
                    of: "^[A-Za-z0-9_-]{43}$", options: .regularExpression
                  ) != nil else { throw MaiChatAuthError.invalidServerResponse }
            return .bindingRequired(MaiChatSocialBindingIntent(
                provider: credential.provider,
                bindingToken: response.bindingToken,
                expiresIn: response.expiresIn
            ))
        default:
            throw MaiChatAuthError.invalidServerResponse
        }
    }

    /// 绑定 intent 已保存设备槽；短信只证明手机号归属，不由客户端提供 openid。
    func bindSocial(
        intent: MaiChatSocialBindingIntent, phone: String,
        challengeId: String, code: String, ageConfirmed: Bool
    ) async throws -> MaiChatAuthSession {
        let session: MaiChatAuthSession = try await request(
            "auth/social/bind", method: "POST",
            body: [
                "binding_token": intent.bindingToken,
                "phone": phone, "challenge_id": challengeId, "code": code,
                "age_confirmed_14_plus": ageConfirmed
            ]
        )
        advanceSessionVersion()
        try adopt(session)
        return session
    }

    func desktopLoginRequestInfo(id: String, code: String, studio: Bool = false) async throws
        -> MaiChatDesktopLoginRequestInfo {
        let token = try await currentAccessToken()
        guard id.count == 36, let requestID = UUID(uuidString: id)?.uuidString.lowercased() else {
            throw MaiChatAuthError.invalidServerResponse
        }
        let info: MaiChatDesktopLoginRequestInfo = try await request(
            "auth/\(studio ? "studio" : "desktop")/request/\(requestID)", method: "GET", bearer: token
        )
        guard studio ? (info.appId == "maistudio" && info.deviceName?.isEmpty == false) : info.appId == nil
        else { throw MaiChatAuthError.invalidServerResponse }
        if !code.isEmpty && code != info.displayCode {
            throw MaiChatAuthError.desktopCodeMismatch
        }
        return info
    }

    /// 前台检查本机槽位仍归当前账号；网络失败保留本机状态，稍后重试。
    func validateCurrentSession(expectedUserID: String) async throws -> MaiChatAuthUser {
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        let account: MaiChatCurrentAccount
        do {
            account = try await request("auth/me", method: "GET", bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            // 访问令牌提前失效时刷新一次；同槽替换的专用错误会直接向上抛出。
            guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
            if accessToken == token { accessToken = nil }
            let renewedToken = try await currentAccessToken()
            account = try await request("auth/me", method: "GET", bearer: renewedToken)
        }
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        guard account.user.imUserId == expectedUserID else {
            throw MaiChatAuthError.identityMismatch
        }
        guard !account.user.id.isEmpty else {
            throw MaiChatAuthError.invalidServerResponse
        }
        return account.user
    }

    func updateNickname(_ nickname: String) async throws -> MaiChatAuthUser {
        let token = try await currentAccessToken()
        let account: MaiChatCurrentAccount = try await request(
            "auth/profile", method: "POST", body: ["nickname": nickname], bearer: token
        )
        return account.user
    }

    func approveDesktopLoginRequest(id: String, code: String) async throws {
        try await decideDesktopLoginRequest(id: id, code: code, approved: true)
    }

    func denyDesktopLoginRequest(id: String, code: String) async throws {
        try await decideDesktopLoginRequest(id: id, code: code, approved: false)
    }

    // Studio and the account share one authenticated request path. Studio
    // installation tokens are never issued to or stored by this phone.
    struct StudioDelivery: Decodable, Sendable {
        let id: String
        let sender: String
        let frame: StudioSessionFrame
        let attachment: StudioAttachment?
        let fileId: String?
        let projection: Bool?
        let targetGrant: String?
        let sourceGrant: String?
    }
    struct StudioPage: Decodable, Sendable {
        let needsRoster: Bool
        let deliveryVersion: Int?
        let messages: [StudioDelivery]
        let more: Bool
    }
    // The SDK owns protocol validation, deduplication and every next step.
    // Swift only supplies account HTTP and local file I/O for the current login.
    private final class StudioSDK {
        let handle: OpaquePointer
        let peers: [String:String]
        let grants: [String:String]
        let login: String
        init(_ roster: StudioRoster, peers: [String:String], grants: [String:String], port: Int) throws {
            self.grants = grants
            self.peers = peers
            login = roster.human
            let value: [String:Any] = ["device":"owner", "self":login, "human":login, "peers":peers,
                "grants":grants, "sync_inputs":true, "expires": Int64.max, "loopback_port": port]
            let data = try JSONSerialization.data(withJSONObject: value)
            guard let pointer = String(decoding: data, as: UTF8.self).withCString({ maiim_create($0) }) else {
                throw MaiChatAuthError.invalidServerResponse
            }
            handle = pointer
        }
        deinit { maiim_destroy(handle) }
        func call(_ value: [String:Any]) throws -> [String:Any] {
            let data = try JSONSerialization.data(withJSONObject: value)
            guard let result = String(decoding: data, as: UTF8.self).withCString({ maiim_call(handle,$0) })
            else { throw MaiChatAuthError.invalidServerResponse }
            defer { maiim_free(result) }
            guard let output = try JSONSerialization.jsonObject(with: Data(String(cString:result).utf8)) as? [String:Any],
                  output["ok"] as? Bool == true else { throw MaiChatAuthError.invalidServerResponse }
            return output
        }
    }
    private var studioSDK: StudioSDK?

    private func studioRun(_ op: [String:Any], file: StudioFile? = nil) async throws -> Data {
        guard let sdk = studioSDK else { throw MaiChatAuthError.sessionExpired }
        var step = try sdk.call(op)
        let generation = sessionVersion
        while let req = step["request"] as? [String:Any], let ticket = step["ticket"] as? String {
            do {
                try Task.checkCancellation()
                var completed: [String:Any] = ["op":"complete", "ticket":ticket, "status":200]
                if req["method"] as? String == "POST", let path = req["path"] as? String {
                    let token = try await currentAccessToken()
                    guard sdk === studioSDK, generation == sessionVersion else { throw CancellationError() }
                    let (reply, status) = try await requestData("auth/studio/maiim/" + path, method:"POST",
                        body:req["body"] as? [String:Any], bearer:token)
                    completed["body"] = try JSONSerialization.jsonObject(with: reply)
                    completed["status"] = status
                } else {
                    guard let url = req["url"] as? String, let file, req["size"] as? Int == file.info.size
                    else { throw StudioFileError.invalid }
                    try await studioObject(url, file.url, file.info.size, uploading:req["method"] as? String == "PUT")
                    completed["size"] = file.info.size
                }
                guard sdk === studioSDK, generation == sessionVersion else { throw CancellationError() }
                step = try sdk.call(completed)
            } catch {
                _ = try? sdk.call(["op":"complete","ticket":ticket,"status":0])
                throw error
            }
        }
        guard let result = step["result"] as? [String:Any] else { throw MaiChatAuthError.invalidServerResponse }
        return try JSONSerialization.data(withJSONObject: result)
    }

    func studioPoll() async throws -> StudioPage {
        try decodeResponse(await studioRun(["op":"poll"]))
    }

    func postponeStudio(_ ids: [String]) async throws {
        _ = try await studioRun(["op":"defer", "ids":ids, "delay_ms":3000])
    }

    func studioAck(_ ids: [String]) async throws {
        _ = try await studioRun(["op":"ack", "ids":ids])
    }

    func studioSend(_ data: Data, file: StudioFile? = nil, expectedGrant: String? = nil) async throws {
        guard let sdk = studioSDK else { throw MaiChatAuthError.sessionExpired }
        var create: [String:Any] = ["op":"create"]
        if let file {
            let envelope = try StudioFileEnvelope.decode(data)
            guard envelope.origin == "human", envelope.attachment == file.info else { throw StudioFileError.invalid }
            create["frame"] = try JSONSerialization.jsonObject(with: envelope.studio.encoded(attachment:envelope.attachment))
            create["attachment"] = try JSONSerialization.jsonObject(with: JSONEncoder().encode(file.info))
        } else { create["frame"] = try JSONSerialization.jsonObject(with: data) }
        // 目录查询继续使用原帧，文字和附件共用 SDK 的同账号地址校验。
        if let expectedGrant, let frame = create["frame"] as? [String:Any] {
            if frame["kind"] as? String == "input", var target = frame["to"] as? [String:String] {
                target["epoch"] = expectedGrant
                create.removeValue(forKey: "frame")
                create["sessionRoute"] = ["to":target]
                create["id"] = frame["id"]
                create["text"] = frame["text"]
            } else { create["target_grant"] = expectedGrant }
        }
        guard var message = try sdk.call(create)["message"] as? [String:Any] else { throw StudioFileError.invalid }
        // SessionRoute constructs a fresh SDK frame. Add only the public
        // event header; do not overwrite its target, input ID or grant.
        if var bound = message["frame"] as? [String:Any], bound["kind"] as? String == "input",
           let session = (bound["to"] as? [String:String])?["session"], let id = bound["id"] as? String {
            bound["conversation"] = ["ns":"mai.conversation","v":1,"kind":"input","id":id,
                                     "turnId":id,"sessionId":session]
            message["frame"] = bound
        }
        _ = try await studioRun(["op":"send", "message":message], file:file)
    }

    func studioDownload(_ item: StudioDelivery, info: StudioAttachment) async throws -> StudioFile {
        guard let id = item.fileId else { throw StudioFileError.invalid }
        var message: [String:Any] = ["id":item.id, "sender":item.sender, "file_id":id,
            "frame":try JSONSerialization.jsonObject(with: JSONEncoder().encode(item.frame)),
            "attachment":try JSONSerialization.jsonObject(with: JSONEncoder().encode(info))]
        message["projection"] = item.projection
        message["target_grant"] = item.targetGrant
        message["source_grant"] = item.sourceGrant
        let file = try StudioFile(info)
        _ = try await studioRun(["op":"download","message":message],file:file)
        try file.verify()
        return file
    }

    private func studioObject(_ url: String, _ file: URL, _ size: Int, uploading: Bool) async throws {
        let port = baseURL.host == "127.0.0.1" ? UInt16(baseURL.port ?? 0) : 0
        let ca = Bundle.main.path(forResource: "cacert", ofType: "pem", inDirectory: "MaiAgentCertificates") ?? ""
        guard port != 0 || !ca.isEmpty else { throw StudioFileError.download }
        try await RemoteIMBackgroundWork.file {
            let bytes = uploading ? try Data(contentsOf: file, options: .mappedIfSafe) : nil
            guard !uploading || bytes?.count == size else { throw StudioFileError.size }
            var result = MaiDownloadResult()
            let proxy = MaiChatAttachmentProxyContext()
            url.withCString { signed in file.path.withCString { path in ca.withCString { cert in
                var options = MaiDownloadOptions()
                options.url_utf8 = signed
                options.target_path_utf8 = path
                options.max_bytes = UInt64(size)
                options.ca_path_utf8 = cert
                options.proxy_resolver = maiChatAttachmentProxyResolver
                options.proxy_context = Unmanaged.passUnretained(proxy).toOpaque()
                if let bytes {
                    bytes.withUnsafeBytes { mai_studio_transfer(&options, $0.baseAddress, port, &result) }
                } else { mai_studio_transfer(&options, nil, port, &result) }
            } } }
            guard result.status == MAI_DOWNLOAD_OK else { throw StudioFileError.download }
        }
    }

    private struct LegacyStudioEndpoint: Error {}

    func studioHistoryFile(_ id: String, info: StudioAttachment) async throws -> StudioFile {
        struct Link: Decodable { let readUrl: String; let attachment: StudioAttachment }
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        let link: Link = try await request("auth/studio/maiim/download", method:"POST",
            body:["file_id":id,"history":true], bearer:token)
        guard version == sessionVersion, link.attachment == info else { throw CancellationError() }
        let file = try StudioFile(info)
        try await studioObject(link.readUrl,file.url,info.size,uploading:false)
        try file.verify()
        return file
    }

    // A smaller read may help after a timeout, interrupted body or size
    // limit. Never turn an authorization or rate-limit error into a retry.
    struct HistoryTransferInterrupted: Error {}

    func studioHistory(after: Int64, recentDesktop: Bool, batch: Bool) async throws -> StudioHistory {
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        // This hint never substitutes a new cursor. Older relays ignore it.
        var body: [String:Any] = ["after":after, "chat_version":1]
        if recentDesktop { body["recent_desktop"] = true }
        if batch { body["history_batch"] = 1 }
        let result: StudioHistory = try await request("auth/studio/maiim/history", method: "POST",
            body: body, bearer:token)
        guard version == sessionVersion else { throw CancellationError() }
        return result
    }

    func revokeStudio(owner: String, source: StudioHistory.Source) async throws {
        struct Reply: Decodable, Sendable { let ok: Bool }
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        let reply: Reply = try await request("auth/studio/revoke", method:"POST", body:[
            "app_id":"maistudio", "owner_id":owner, "device_id":source.deviceId, "grant_id":source.grantId
        ], bearer:token)
        guard version == sessionVersion, reply.ok else { throw CancellationError() }
    }

    func studioCommandDetail(_ target: StudioCommandTarget) async throws -> StudioCommandDetail {
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        let (data, _) = try await requestData("auth/studio/maiim/detail", method: "POST",
            body: ["device":target.device,"grant":target.grant,"session":target.session,
                   "turn":target.turn,"item":target.item], bearer: token)
        // FC1 can carry source text. The shared adapter keeps the smaller command limit.
        guard version == sessionVersion, data.count <= 1024 * 1024 else { throw CancellationError() }
        return try JSONDecoder().decode(StudioCommandDetail.self, from: data)
    }

    func studioDirectory() async throws -> StudioDirectory {
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        let result: StudioDirectory = try await request("auth/studio/maiim/directory",
            method: "POST", body: [:], bearer: token)
        guard version == sessionVersion else { throw CancellationError() }
        return result
    }

    // 离线投递只能走账号待发箱，不能复用过期授权。
    func queueStudioInput(_ frame: StudioSessionFrame, installation: String, file: StudioFile?) async throws -> Int64 {
        struct Accepted: Decodable, Sendable { let expires: Int64 }
        struct Upload: Decodable, Sendable { let fileId: String; let uploadUrl: String }
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard version == sessionVersion else { throw CancellationError() }
        var body: [String:Any] = ["frame":try JSONSerialization.jsonObject(with: frame.encoded(attachment:file?.info)),
                                  "installation":installation]
        if let file {
            let info = try JSONSerialization.jsonObject(with: JSONEncoder().encode(file.info))
            let grant: Upload = try await request("auth/studio/maiim/upload", method: "POST",
                                                  body: ["attachment":info], bearer: token)
            guard version == sessionVersion else { throw CancellationError() }
            try await studioObject(grant.uploadUrl, file.url, file.info.size, uploading: true)
            guard version == sessionVersion else { throw CancellationError() }
            body["attachment"] = info
            body["file_id"] = grant.fileId
        }
        let result: Accepted = try await request("auth/studio/maiim/enqueue",
            method: "POST", body: body, bearer: token)
        guard version == sessionVersion else { throw CancellationError() }
        return result.expires
    }

    func studioDevices() async throws -> StudioRoster {
        let token = try await currentAccessToken()
        var roster: StudioRoster
        var legacy = false
        do {
            if studioSDK != nil {
                roster = try decodeResponse(await studioRun(["op":"roster"]))
            } else {
                roster = try await request("auth/studio/maiim/roster", method:"POST", body:[:], bearer:token)
            }
        } catch is LegacyStudioEndpoint where studioSDK == nil && !Task.isCancelled {
            legacy = true
            // An older service only advertises the Tencent installation list.
            roster = try await request("auth/studio/devices", method:"GET", bearer:token)
        }
        var peers: [String:String] = [:], grants: [String:String] = [:]
        for index in roster.devices.indices where roster.devices[index].active {
            let device = roster.devices[index]
            // 仅确认过的旧名录允许省略通道，网络错误不允许改投其他通道。
            let route = maiim_resolve_route("studio",device.transport ?? "","custom",legacy ? 1 : 0)
            guard route != MaiIMUnsupported else { throw StudioFileError.invalid }
            if route == MaiIMTencent { roster.devices[index].transport = "tencent"; continue }
            guard peers.updateValue(device.imUserId, forKey:device.id) == nil else { throw StudioFileError.invalid }
            if let grant = device.grantId, StudioSessionFrame.validID(grant) {
                grants[device.id] = grant
            } else if (roster.deliveryVersion ?? 1) >= 2 { throw StudioFileError.invalid }
        }
        if peers.isEmpty { studioSDK = nil }
        else if studioSDK?.peers != peers || studioSDK?.login != roster.human || studioSDK?.grants != grants {
            let port = baseURL.host == "127.0.0.1" ? (baseURL.port ?? 0) : 0
            studioSDK = try StudioSDK(roster, peers:peers, grants:grants, port:Int(port))
        }
        return roster
    }

    func decideDesktopLoginRequest(
        id: String, code: String, approved: Bool, studio: Bool = false
    ) async throws {
        let info = try await desktopLoginRequestInfo(id: id, code: code, studio: studio)
        guard info.canDecide else { throw MaiChatAuthError.desktopRequestUnavailable }
        let token = try await currentAccessToken()
        let path = "auth/" + (studio ? "studio/" : "desktop/") + (approved ? "approve" : "deny")
        guard let requestID = UUID(uuidString: id)?.uuidString.lowercased() else {
            throw MaiChatAuthError.invalidServerResponse
        }
        let decision: MaiChatDesktopLoginDecision = try await request(
            path, method: "POST", body: studio ? ["request_id": requestID, "display_code": code, "maiim_version": 1]
                : ["request_id": requestID], bearer: token
        )
        guard decision.status == (approved ? "approved" : "denied") else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }

    func setPassword(_ password: String) async throws {
        // 令牌刷新可能让 actor 让出执行；账号已切换时不能替另一个账号提交或报告成功。
        let version = sessionVersion
        let token = try await currentAccessToken()
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        let result: [String: Bool] = try await request(
            "auth/password/set", method: "POST",
            body: ["new_password": password], bearer: token
        )
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        // HTTP 受理不是密码已修改；只有服务端明确 password_set=true 才能更新页面/工具状态。
        guard result["password_set"] == true else { throw MaiChatAuthError.invalidServerResponse }
    }

    func credentialIfAvailable(expectedUserID: String) async throws -> MaiChatIMCredential? {
        guard accessToken != nil || !storedRefreshToken().isEmpty else { return nil }
        let token = try await currentAccessToken()
        let credential: MaiChatIMCredential
        do {
            credential = try await request("im/credential", method: "GET", bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            // 访问令牌与服务端时钟不同步时，只刷新一次，不改用本地 IM 签名。
            if accessToken == token { accessToken = nil }
            let renewedToken = try await currentAccessToken()
            credential = try await request(
                "im/credential", method: "GET", bearer: renewedToken
            )
        }
        guard credential.userId == expectedUserID else { throw MaiChatAuthError.identityMismatch }
        return credential
    }

    func remoteDesktopCredential(deviceID: String, expectedUserID: String) async throws -> MaiChatRemoteDesktopCredential {
        let generation = sessionVersion
        let token = try await currentAccessToken()
        let credential: MaiChatRemoteDesktopCredential
        do {
            credential = try await request("remote-desktop/ice", method: "POST",
                body: ["device_id": deviceID], bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            guard sessionVersion == generation else { throw MaiChatAuthError.identityMismatch }
            if accessToken == token { accessToken = nil }
            let fresh = try await currentAccessToken()
            credential = try await request("remote-desktop/ice", method: "POST",
                body: ["device_id": deviceID], bearer: fresh)
        }
        guard sessionVersion == generation, credential.ownerUserId == expectedUserID,
              credential.deviceId == deviceID,
              credential.userId == RemoteDesktopSignal.mediaUserID(ownerUserID: expectedUserID, deviceID: deviceID),
              credential.expiresAt > Int(Date().timeIntervalSince1970),
              credential.iceTransportPolicy == "relay", !credential.iceServers.isEmpty
        else { throw MaiChatAuthError.identityMismatch }
        return credential
    }

    func resolveFriendPhone(_ phone: String) async throws -> String {
        let token = try await currentAccessToken()
        let result: [String: String] = try await request(
            "friend/resolve", method: "POST", body: ["phone": phone], bearer: token
        )
        guard let userID = result["user_id"],
              userID.range(of: "^[A-Za-z0-9_-]{1,128}$", options: .regularExpression) != nil
        else { throw MaiChatAuthError.invalidServerResponse }
        return userID
    }

    func friends() async throws -> [MaiChatFriend] {
        let token = try await currentAccessToken()
        let result: MaiChatFriendList = try await request(
            "friends", method: "GET", bearer: token
        )
        return result.friends
    }

    func friendRequests() async throws -> [MaiChatFriendRequest] {
        let token = try await currentAccessToken()
        let result: MaiChatFriendRequests = try await request(
            "friends/requests", method: "GET", bearer: token
        )
        return result.incoming
    }

    func requestFriend(account: String) async throws {
        let token = try await currentAccessToken()
        let _: [String: String] = try await request(
            "friends/requests", method: "POST", body: ["account": account], bearer: token
        )
    }

    func decideFriendRequest(id: String, accept: Bool) async throws {
        let token = try await currentAccessToken()
        let action = accept ? "accept" : "reject"
        let result: MaiChatFriendDecision = try await request(
            "friends/requests/\(id)/\(action)", method: "POST", body: [:], bearer: token
        )
        guard result.status == (accept ? "accepted" : "rejected") else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }

    func removeFriend(account: String) async throws {
        let token = try await currentAccessToken()
        let result: MaiChatFriendRemoval = try await request(
            "friends/remove", method: "POST", body: ["account": account], bearer: token
        )
        guard result.deleted else { throw MaiChatAuthError.invalidServerResponse }
    }

    func accountDeletionOptions() async throws -> MaiChatAccountDeletionOptions {
        let token = try await currentAccessToken()
        return try await request("auth/account/deletion/options", method: "GET", bearer: token)
    }

    func requestAccountDeletionCode() async throws -> MaiChatAuthChallenge {
        let token = try await currentAccessToken()
        return try await request("auth/account/deletion/challenge", method: "POST",
                                 body: [:], bearer: token)
    }

    func requestAccountDeletion(accountID: String, password: String?,
                                challengeID: String?, code: String?) async throws
        -> MaiChatAccountDeletionReceipt {
        let token = try await currentAccessToken()
        var body: [String: Any] = ["confirm_account_id": accountID]
        if let password, !password.isEmpty { body["password"] = password }
        if let challengeID, let code, !challengeID.isEmpty, !code.isEmpty {
            body["challenge_id"] = challengeID
            body["code"] = code
        }
        return try await request("auth/account/deletion", method: "POST",
                                 body: body, bearer: token)
    }

    func accountDeletionStatus(_ receipt: MaiChatAccountDeletionReceipt) async throws
        -> MaiChatAccountDeletionStatus {
        try await request("auth/account/deletion/status", method: "POST",
                          body: ["request_id": receipt.requestId,
                                 "receipt_token": receipt.receiptToken])
    }

    func submitSafetyReport(targetIMUserID: String, messageID: String?,
                            excerpt: String?, reason: String, details: String) async throws
        -> MaiChatSafetyReportReceipt {
        let token = try await currentAccessToken()
        var body: [String: Any] = ["target_im_user_id": targetIMUserID,
                                   "reason": reason]
        if let messageID, !messageID.isEmpty { body["message_id"] = messageID }
        if let excerpt, !excerpt.isEmpty {
            body["content_excerpt"] = String(excerpt.prefix(500))
                .replacingOccurrences(of: "\n", with: " ")
        }
        if !details.isEmpty { body["details"] = String(details.prefix(300)) }
        return try await request("safety/reports", method: "POST",
                                 body: body, bearer: token)
    }

    func safetyReports() async throws -> [MaiChatSafetyReport] {
        let token = try await currentAccessToken()
        let result: MaiChatSafetyReportList = try await request(
            "safety/reports", method: "GET", bearer: token)
        return result.reports
    }

    func seedanceCredentialIfAvailable() async throws -> MaiChatSeedanceCredential? {
        guard accessToken != nil || !storedRefreshToken().isEmpty else { return nil }
        let token = try await currentAccessToken()
        do {
            return try await request("model/seedance-credential", method: "GET", bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            if accessToken == token { accessToken = nil }
            let renewed = try await currentAccessToken()
            return try await request("model/seedance-credential", method: "GET",
                                     bearer: renewed)
        }
    }

    /// 登录预取、IM 与创作中心共用一个领取入口；并发领取合并请求，失败后允许重试。
    func asrCredential() async throws -> MaiChatASRCredential {
        guard accessToken != nil || !storedRefreshToken().isEmpty else {
            throw MaiChatAuthError.sessionExpired
        }
        let version = sessionVersion
        if let cached = asrCredentialCache.credential(for: version) { return cached }
        let pending: (sessionVersion: UInt64, id: UUID, task: Task<MaiChatASRCredential, Error>)
        if let existing = asrCredentialTask, existing.sessionVersion == version {
            pending = existing
        } else {
            pending = (version, UUID(), Task {
                try await self.requestASRCredential(expectedSessionVersion: version)
            })
            asrCredentialTask = pending
        }
        defer {
            // 退出后旧请求可能迟到；它只能清理自己，不能取消新账号的领取任务。
            if asrCredentialTask?.id == pending.id { asrCredentialTask = nil }
        }
        let credential = try await pending.task.value
        try Task.checkCancellation()
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        guard asrCredentialCache.store(
            credential, for: version, currentSessionVersion: sessionVersion
        ) else { throw MaiChatAuthError.invalidServerResponse }
        return credential
    }

    // A sentence credential never replaces the live microphone credential.
    func sentenceCredential() async throws -> MaiChatASRCredential {
        let version = sessionVersion
        if let existing = sentenceCache.credential(for: version) { return existing }
        let credential = try await requestASRCredential(expectedSessionVersion: version, sentence: true)
        try Task.checkCancellation()
        guard sentenceCache.store(credential, for: version, currentSessionVersion: sessionVersion)
        else { throw MaiChatAuthError.invalidServerResponse }
        return credential
    }

    private func requestASRCredential(
        expectedSessionVersion: UInt64, sentence: Bool = false
    ) async throws -> MaiChatASRCredential {
        let route = sentence ? "asr/sentence-credential" : "asr/credential"
        let token = try await currentAccessToken()
        guard sessionVersion == expectedSessionVersion else {
            throw MaiChatAuthError.identityMismatch
        }
        do {
            return try await request(
                route, method: "POST", body: [:], bearer: token
            )
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            guard sessionVersion == expectedSessionVersion else {
                throw MaiChatAuthError.identityMismatch
            }
            // 与其他账号凭据接口一致，访问令牌提前失效时只刷新一次。
            if accessToken == token { accessToken = nil }
            let renewed = try await currentAccessToken()
            guard sessionVersion == expectedSessionVersion else {
                throw MaiChatAuthError.identityMismatch
            }
            return try await request(
                route, method: "POST", body: [:], bearer: renewed
            )
        }
    }

    /// 登录预取和两处输入栏复用 NLS Token；不把阿里云长期 AccessKey 带到客户端。
    func aliyunASRCredential() async throws -> MaiChatAliyunASRCredential {
        guard accessToken != nil || !storedRefreshToken().isEmpty else {
            throw MaiChatAuthError.sessionExpired
        }
        let version = sessionVersion
        if let cached = aliyunASRCredentialCache.credential(for: version) { return cached }
        let pending: (sessionVersion: UInt64, id: UUID, task: Task<MaiChatAliyunASRCredential, Error>)
        if let existing = aliyunASRCredentialTask, existing.sessionVersion == version {
            pending = existing
        } else {
            pending = (version, UUID(), Task {
                try await self.requestAliyunASRCredential(expectedSessionVersion: version)
            })
            aliyunASRCredentialTask = pending
        }
        defer {
            // 迟到的旧请求只能清理自己的任务，不能覆盖新账号的领取状态。
            if aliyunASRCredentialTask?.id == pending.id { aliyunASRCredentialTask = nil }
        }
        let credential = try await pending.task.value
        try Task.checkCancellation()
        guard sessionVersion == version else { throw MaiChatAuthError.identityMismatch }
        guard aliyunASRCredentialCache.store(
            credential, for: version, currentSessionVersion: sessionVersion
        ) else { throw MaiChatAuthError.invalidServerResponse }
        return credential
    }

    private func requestAliyunASRCredential(
        expectedSessionVersion: UInt64
    ) async throws -> MaiChatAliyunASRCredential {
        let token = try await currentAccessToken()
        guard sessionVersion == expectedSessionVersion else {
            throw MaiChatAuthError.identityMismatch
        }
        do {
            return try await request(
                "asr/aliyun-credential", method: "POST", body: [:], bearer: token
            )
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            guard sessionVersion == expectedSessionVersion else {
                throw MaiChatAuthError.identityMismatch
            }
            if accessToken == token { accessToken = nil }
            let renewed = try await currentAccessToken()
            guard sessionVersion == expectedSessionVersion else {
                throw MaiChatAuthError.identityMismatch
            }
            return try await request(
                "asr/aliyun-credential", method: "POST", body: [:], bearer: renewed
            )
        }
    }

    func bailianCredentialIfAvailable() async throws -> MaiChatBailianCredential? {
        guard accessToken != nil || !storedRefreshToken().isEmpty else { return nil }
        let token = try await currentAccessToken()
        do {
            return try await request("model/bailian-credential", method: "GET", bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            if accessToken == token { accessToken = nil }
            let renewed = try await currentAccessToken()
            return try await request("model/bailian-credential", method: "GET",
                                     bearer: renewed)
        }
    }

    func accountModelKeysIfAvailable() async throws -> MaiChatAccountModelKeys? {
        guard accessToken != nil || !storedRefreshToken().isEmpty else { return nil }
        let expectedSessionVersion = sessionVersion
        let token = try await currentAccessToken()
        let issued: MaiChatAccountModelKeys
        do {
            issued = try await request("model/api-keys", method: "GET", bearer: token)
        } catch MaiChatAuthError.requestFailed("Authentication required") {
            if accessToken == token { accessToken = nil }
            let renewed = try await currentAccessToken()
            issued = try await request("model/api-keys", method: "GET", bearer: renewed)
        }
        guard sessionVersion == expectedSessionVersion else {
            throw MaiChatAuthError.sessionExpired
        }
        return issued
    }

    func mediaServiceAccessIfAvailable() async throws -> MaiChatMediaServiceAccess? {
        guard accessToken != nil || !storedRefreshToken().isEmpty else { return nil }
        let expectedSessionVersion = sessionVersion
        let token = try await currentAccessToken()
        guard sessionVersion == expectedSessionVersion,
              var components = URLComponents(url: baseURL, resolvingAgainstBaseURL: false)
        else { throw MaiChatAuthError.sessionExpired }
        components.path = "/maichat"
        components.query = nil
        components.fragment = nil
        guard let url = components.url else { throw MaiChatAuthError.invalidServerResponse }
        return MaiChatMediaServiceAccess(baseURL: url.absoluteString, accountToken: token)
    }

    func videoCircleAccessIfAvailable() async throws -> MaiChatVideoCircleAccess? {
        guard let media = try await mediaServiceAccessIfAvailable(),
              var components = URLComponents(url: baseURL, resolvingAgainstBaseURL: false)
        else { return nil }
        #if DEBUG && targetEnvironment(simulator)
        if let localURL = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_VIDEO_CIRCLE_URL"],
           let url = URL(string: localURL), url.scheme == "https",
           url.host == "localhost" || url.host == "127.0.0.1" {
            return MaiChatVideoCircleAccess(
                authBaseURL: url.absoluteString, mediaBaseURL: url.absoluteString,
                accountToken: media.accountToken)
        }
        #endif
        components.path = "/api"
        components.query = nil
        components.fragment = nil
        guard let url = components.url else { throw MaiChatAuthError.invalidServerResponse }
        return MaiChatVideoCircleAccess(authBaseURL: url.absoluteString,
                                        mediaBaseURL: media.baseURL,
                                        accountToken: media.accountToken)
    }

    // A tool may suspend while waiting for a page, a file, or refreshed
    // credentials. Never let its next request pick up another login.
    @TaskLocal static var cloudToolLogin: UInt64?
    var cloudLoginVersion: UInt64 { sessionVersion }

    func cloudDriveAccessIfAvailable() async throws -> MaiChatCloudDriveAccess? {
        let version = sessionVersion
        if let owner = Self.cloudToolLogin, owner != version { throw MaiChatAuthError.sessionExpired }
        guard let media = try await mediaServiceAccessIfAvailable(), sessionVersion == version,
              var components = URLComponents(url: baseURL, resolvingAgainstBaseURL: false)
        else { return nil }
        #if DEBUG && targetEnvironment(simulator)
        if let localURL = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"],
           let url = URL(string: localURL), url.scheme == "https",
           url.host == "localhost" || url.host == "127.0.0.1" {
            return MaiChatCloudDriveAccess(authBaseURL: url.absoluteString,
                                           accountToken: media.accountToken)
        }
        #endif
        components.path = "/api"
        components.query = nil
        components.fragment = nil
        guard let url = components.url else { throw MaiChatAuthError.invalidServerResponse }
        return MaiChatCloudDriveAccess(authBaseURL: url.absoluteString,
                                       accountToken: media.accountToken)
    }

    /// 先撤销本机登录，保证 App 在切换过程中被系统结束时不会恢复旧账号。
    func discardLocalSession() -> String? {
        let token = accessToken
        advanceSessionVersion()
        accessToken = nil
        accessExpiresAt = .distantPast
        try? saveRefreshToken("")
        return token
    }

    /// 认证更替时立即丢弃 STS；普通访问令牌刷新不推进账号代际。
    private func advanceSessionVersion() {
        // A new login must never join a rotation from a previous account.
        refreshAttempt = nil
        refreshTask?.cancel()
        refreshTask = nil
        studioSDK = nil
        sessionVersion &+= 1
        asrCredentialCache.clear()
        sentenceCache.clear()
        asrCredentialTask?.task.cancel()
        asrCredentialTask = nil
        aliyunASRCredentialCache.clear()
        aliyunASRCredentialTask?.task.cancel()
        aliyunASRCredentialTask = nil
    }

    func revokeServerSession(_ token: String) async {
        guard !token.isEmpty else { return }
        let _: [String: Bool]? = try? await request(
            "auth/logout", method: "POST", body: [:], bearer: token
        )
    }

    private func storedRefreshToken() -> String {
        #if DEBUG && targetEnvironment(simulator)
        if usesEphemeralTestStore { return localTestRefreshToken }
        #endif
        return refreshStore.readSecretKey()
    }

    private func saveRefreshToken(_ token: String) throws {
        #if DEBUG && targetEnvironment(simulator)
        if usesEphemeralTestStore {
            localTestRefreshToken = token
            return
        }
        #endif
        try refreshStore.saveSecretKey(token)
    }

    private func adopt(_ session: MaiChatAuthSession) throws {
        try saveRefreshToken(session.refreshToken)
        refreshAttempt = nil
        // Keep route data in memory only, scoped to this login.
        syncNodes = (try? JSONEncoder().encode(session.maiimNodes ?? [])).map {
            String(decoding: $0, as: UTF8.self)
        } ?? ""
        accessToken = session.accessToken
        // Active foreground checks and Session requests renew ten minutes
        // early. Keep half the lifetime usable for short-lived credentials.
        let lead = min(10 * 60, session.expiresIn / 2)
        accessExpiresAt = Date().addingTimeInterval(TimeInterval(session.expiresIn - lead))
    }

    private func currentAccessToken() async throws -> String {
        if let accessToken, Date() < accessExpiresAt { return accessToken }
        let version = sessionVersion
        if let refreshTask {
            let token = try await refreshTask.value
            guard sessionVersion == version else { throw MaiChatAuthError.sessionExpired }
            return token
        }
        let refreshToken = storedRefreshToken()
        guard !refreshToken.isEmpty else { throw MaiChatAuthError.sessionExpired }
        // A retry after a lost response must identify the same rotation.
        let attempt = refreshAttempt ?? UUID().uuidString.lowercased()
        refreshAttempt = attempt
        // Waiters share both the request and the secure-store write. A delayed
        // response must not clear the next login's refresh task.
        let task = Task<String, Error> {
            guard sessionVersion == version else { throw MaiChatAuthError.sessionExpired }
            defer { if sessionVersion == version { refreshTask = nil } }
            do {
                let session: MaiChatAuthSession = try await request(
                    "auth/refresh", method: "POST", body: ["refresh_token": refreshToken, "request_id": attempt])
                guard sessionVersion == version else { throw MaiChatAuthError.sessionExpired }
                try adopt(session)
                return session.accessToken
            } catch MaiChatAuthError.requestFailed("Invalid session") {
                guard sessionVersion == version else { throw MaiChatAuthError.sessionExpired }
                accessToken = nil
                try? saveRefreshToken("")
                throw MaiChatAuthError.sessionExpired
            }
            // Network failures preserve the stored refresh token for retry.
        }
        refreshTask = task
        let token = try await task.value
        guard sessionVersion == version else { throw MaiChatAuthError.sessionExpired }
        return token
    }

    func sessionSyncRoutes(_ token: String) -> String {
        token == accessToken ? syncNodes : ""
    }

    func sessionSyncAccessToken() async throws -> String {
        try await currentAccessToken()
    }

    func sessionSyncSocketURL() -> URL {
        #if DEBUG && targetEnvironment(simulator)
        if usesLocalTestServer {
            // 独立 UI fixture 的认证、模型和 WSS 端口必须成套，不能拿新证书连接共享旧端口。
            // 只允许本机端口覆盖，其他旧用例保留默认值；正式设备/生产 URL 不受影响。
            let configured = Int(ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_SOCKET_PORT"] ?? "")
            let port = configured.flatMap { (1...65535).contains($0) ? $0 : nil } ?? 18191
            return URL(string: "wss://localhost:\(port)/v1/session-sync/ws")!
        }
        #endif
        var components = URLComponents(
            url: baseURL.appendingPathComponent("session-sync/ws"),
            resolvingAgainstBaseURL: false
        )!
        components.scheme = baseURL.scheme == "https" ? "wss" : "ws"
        return components.url!
    }

    private func request<T: Decodable & Sendable>(
        _ path: String,
        method: String,
        body: [String: Any]? = nil,
        bearer: String? = nil
    ) async throws -> T {
        let (data, _) = try await requestData(
            path, method: method, body: body, bearer: bearer
        )
        do { return try decodeResponse(data) }
        catch {
            if path == "auth/studio/maiim/history" {
                studioLog.error("history_decode failed bytes=\(data.count)")
            }
            throw error
        }
    }

    private func decodeResponse<T: Decodable & Sendable>(_ data: Data) throws -> T {
        let decoder = JSONDecoder()
        decoder.keyDecodingStrategy = .convertFromSnakeCase
        do { return try decoder.decode(T.self, from: data) }
        catch { throw MaiChatAuthError.invalidServerResponse }
    }

    /// 保留 HTTP 状态码，让社交登录安全地区分已登录(200)和待绑手机(202)。
    /// JSON 与账号状态仍由本层处理；libcurl 只负责在后台线程进行一次有证书校验的传输。
    private func requestData(
        _ path: String,
        method: String,
        body: [String: Any]? = nil,
        bearer: String? = nil
    ) async throws -> (Data, Int) {
        let requestedSessionVersion = sessionVersion
        let url = baseURL.appendingPathComponent(path)
        let requestBody = try body.map { try JSONSerialization.data(withJSONObject: $0) }
        let caBundlePath: String
        if url.scheme == "https" {
            guard let caBundle = Bundle.main.url(
                forResource: "cacert", withExtension: "pem", subdirectory: "MaiAgentCertificates"
            ) else { throw MaiChatAuthError.requestFailed("登录服务证书不可用") }
            caBundlePath = caBundle.path
        } else {
            // 只有 Debug 模拟器的显式本机 UI 测试会使用 HTTP；C++ 桥接也限制为 127.0.0.1。
            caBundlePath = ""
        }
        // Retry only the numbered refresh, never a login, approval or write.
        // A successful first attempt may have lost its response in transit.
        let retryRotation = path == "auth/refresh" && body?["request_id"] != nil
        var reply: (Data, Int)?
        do {
            reply = try await Self.performCurlRequest(
                url: url.absoluteString, method: method, bearer: bearer,
                body: requestBody ?? Data(), caBundlePath: caBundlePath)
        } catch {
            guard retryRotation else { throw error }
        }
        if retryRotation && (reply == nil || [502, 503, 504].contains(reply?.1 ?? 0)) {
            try await Task.sleep(for: .seconds(1))
            guard sessionVersion == requestedSessionVersion else { throw MaiChatAuthError.sessionExpired }
            reply = try await Self.performCurlRequest(
                url: url.absoluteString, method: method, bearer: bearer,
                body: requestBody ?? Data(), caBundlePath: caBundlePath)
        }
        guard let (data, statusCode) = reply else { throw MaiChatAuthError.invalidServerResponse }
        if path == "auth/studio/maiim/roster" && statusCode == 404 { throw LegacyStudioEndpoint() }
        guard (200..<300).contains(statusCode) else {
            if path == "auth/studio/maiim/history" {
                studioLog.error("history_http failed status=\(statusCode)")
            }
            let serverError = try? JSONDecoder().decode(MaiChatAuthServerError.self, from: data)
            if statusCode == 401,
               serverError?.code == "SESSION_REPLACED" ||
               serverError?.code == "DEVICE_SLOT_REQUIRED" ||
               serverError?.code == "ACCOUNT_DELETION" {
                guard sessionVersion == requestedSessionVersion else {
                    throw MaiChatAuthError.sessionExpired
                }
                _ = discardLocalSession()
                let replaced = serverError?.code == "SESSION_REPLACED"
                let deleted = serverError?.code == "ACCOUNT_DELETION"
                await MainActor.run {
                    NotificationCenter.default.post(
                        name: deleted ? .maiChatAccountDeletion :
                            replaced ? .maiChatAccountSessionReplaced :
                                .maiChatAccountDeviceSlotRequired,
                        object: nil
                    )
                }
                throw deleted ? MaiChatAuthError.accountDeleted :
                    replaced ? MaiChatAuthError.sessionReplaced :
                        MaiChatAuthError.deviceSlotRequired
            }
            throw MaiChatAuthError.requestFailed(serverError?.error ??
                "登录服务暂时不可用（\(statusCode)）")
        }
        return (data, statusCode)
    }

    /// libcurl 是同步接口，必须离开 actor 和主线程；每个调用只发送一次请求。
    private nonisolated static func performCurlRequest(
        url: String, method: String, bearer: String?, body: Data, caBundlePath: String
    ) async throws -> (Data, Int) {
        try Task.checkCancellation()
        return try await withCheckedThrowingContinuation { continuation in
            DispatchQueue.global(qos: .userInitiated).async {
                var response = MaiChatAuthHttpResult()
                defer { maiChatAuthHttpFreeResult(&response) }
                url.withCString { urlPointer in
                    method.withCString { methodPointer in
                        (bearer ?? "").withCString { bearerPointer in
                            caBundlePath.withCString { caBundlePointer in
                                body.withUnsafeBytes { bytes in
                                    maiChatAuthHttpPerform(
                                        urlPointer, methodPointer, bearerPointer,
                                        method == "GET" ? nil :
                                            bytes.bindMemory(to: UInt8.self).baseAddress,
                                        body.count, caBundlePointer, &response
                                    )
                                }
                            }
                        }
                    }
                }
                if response.transportCode != 0 {
                    if url.hasSuffix("/auth/studio/maiim/history") {
                        let code = response.transportCode
                        studioLog.error("history_transport failed code=\(code)")
                        if [-2, 18, 28, 56, 61, 63].contains(code) {
                            continuation.resume(throwing: HistoryTransferInterrupted())
                            return
                        }
                    }
                    continuation.resume(throwing: Self.transportError(response.transportCode))
                    return
                }
                guard (100...599).contains(response.statusCode) else {
                    continuation.resume(throwing: MaiChatAuthError.invalidServerResponse)
                    return
                }
                let data = response.responseBody.map {
                    Data(bytes: $0, count: response.responseLength)
                } ?? Data()
                continuation.resume(returning: (data, Int(response.statusCode)))
            }
        }
    }

    /// 给用户保留可操作的中文错误；诊断码用于区分网络、证书、代理和响应上限。
    private nonisolated static func transportError(_ code: Int32) -> MaiChatAuthError {
        let message: String
        switch code {
        case -5: message = "当前网络代理无法用于登录，请切换网络或代理配置"
        case -2, 63: message = "登录服务响应过大，请稍后再试"
        case 28: message = "连接登录服务超时，请检查网络后重试"
        case 60, 77, 58: message = "无法验证登录服务证书，请检查网络设置"
        case -1, -3, -4: message = "账号网络组件配置失败，请更新 App"
        default: message = "连接登录服务失败，请检查网络后重试"
        }
        return .requestFailed("\(message)（curl \(code)）")
    }
}

// Only the account actor adds a bearer. A rotated login cannot acknowledge
// messages from the previous user's inbox or adopt its send receipt.
extension MaiChatAuthClient {
    struct ChatAttachment: Codable, Sendable {
        let name, kind, sha256: String
        let size: Int
        let duration: Int?
    }
    struct ChatDelivery: Codable, Sendable {
        let attachment: ChatAttachment?
        let file_id: String?
        let caption_above: Bool?
        let quote: RemoteIMQuote?
        let id, sender, receiver, group_id, kind, content: String
        let delivery_id: String?
        let recalled, muted: Bool?
        let created: Int64
    }
    struct ChatPage: Decodable, Sendable {
        let messages: [ChatDelivery]
        let more: Bool
        let next_cursor: String?
    }
    private func chatPost(_ method: String, body: [String:Any]) async throws -> Data {
        let generation = sessionVersion
        let token = try await currentAccessToken()
        try Task.checkCancellation()
        guard generation == sessionVersion else { throw CancellationError() }
        let (response, status) = try await requestData("session-sync/im/" + method,
                                                      method: "POST", body: body, bearer: token)
        guard generation == sessionVersion else { throw CancellationError() }
        guard status == 200 else { throw MaiChatAuthError.invalidServerResponse }
        return response
    }
    // The shared C++ stepper builds the wire request, checks the returned
    // object binding and distinguishes a prior acceptance from a new PUT.
    private func chatStep(_ action: String, _ message: [String:Any], _ reply: Data? = nil) throws -> [String:Any] {
        var args: [String:Any] = ["action":action, "message":message]
        #if DEBUG && targetEnvironment(simulator)
        // Keep the SDK plan and byte transfer pinned to the same fixture.
        if usesLocalTestServer, baseURL.host == "127.0.0.1", let port = baseURL.port {
            args["loopback_port"] = port
        }
        #endif
        if let reply { args["reply"] = try JSONSerialization.jsonObject(with: reply) }
        let input = try JSONSerialization.data(withJSONObject: args)
        guard let raw = String(decoding: input, as: UTF8.self).withCString({ maiim_chat_step($0) })
        else { throw MaiChatAuthError.invalidServerResponse }
        defer { maiim_free(raw) }
        guard let step = try JSONSerialization.jsonObject(with: Data(String(cString: raw).utf8)) as? [String:Any],
              step["action"] is String else { throw MaiChatAuthError.invalidServerResponse }
        return step
    }

    private nonisolated static func chatDigest(_ url: URL) throws -> String {
        let data = try Data(contentsOf: url, options: .mappedIfSafe)
        return SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    func sendChat(id: UUID, to peer: String, payload: ConversationPayload, inGroup: Bool = false) async throws -> RemoteIMSendReceipt {
        let generation = sessionVersion
        var request: [String:Any] = ["receiver":peer, "group_id":"", "operation":id.uuidString,
                                    "kind":payload.kind, "content":""]
        var source: URL?
        var name: String?
        var duration: Int?
        switch payload {
        case let .text(text, quote):
            request["content"] = text
            if let quote { request["quote"] = try JSONSerialization.jsonObject(with: JSONEncoder().encode(quote)) }
        case let .groupText(text):
            request["receiver"] = ""
            request["group_id"] = peer
            request["content"] = text
        case let .image(image, caption, above):
            source = image.fileURL
            request["content"] = caption ?? ""
            request["caption_above"] = above
        case let .file(file, caption, above):
            source = file.fileURL
            name = file.fileName
            request["content"] = caption ?? ""
            request["caption_above"] = above
        case let .voice(recording):
            source = recording.fileURL
            duration = recording.durationSeconds
        case let .video(video, caption, above):
            source = video.fileURL
            duration = video.durationSeconds
            request["content"] = caption ?? ""
            request["caption_above"] = above
        }
        if inGroup {
            request["receiver"] = ""
            request["group_id"] = peer
        }
        // Private snapshot prevents an edit between hashing and uploading.
        var snapshot: StudioFile?
        if let source {
            let kind = payload.kind
            let displayName = name ?? source.lastPathComponent
            let file = try await RemoteIMBackgroundWork.file {
                let values = try source.resourceValues(forKeys: [.fileSizeKey,.isRegularFileKey,.isSymbolicLinkKey])
                guard source.isFileURL, values.isRegularFile == true, values.isSymbolicLink != true,
                      let size = values.fileSize else { throw StudioFileError.invalid }
                let copy = try StudioFile(.init(kind: kind == "image" ? "image" : "file", name: displayName, size: size))
                try FileManager.default.copyItem(at: source, to: copy.url)
                try copy.verify()
                return copy
            }
            let hash = try await RemoteIMBackgroundWork.file { try Self.chatDigest(file.url) }
            let info = ChatAttachment(name: displayName, kind: kind, sha256: hash, size: file.info.size, duration: duration)
            request["attachment"] = try JSONSerialization.jsonObject(with: JSONEncoder().encode(info))
            snapshot = file
        }
        var step = try chatStep("start", request)
        // upload -> PUT -> send -> accepted. A duplicate may stop at upload.
        for _ in 0..<4 {
            try Task.checkCancellation()
            guard generation == sessionVersion else { throw CancellationError() }
            guard let action = step["action"] as? String else { break }
            if action == "accepted", let remote = step["id"] as? String, let date = step["created"] as? Int64 {
                return RemoteIMSendReceipt(remoteID: remote, createdAt: Date(timeIntervalSince1970: Double(date)/1000))
            }
            guard let body = step["body"] as? [String:Any] else { break }
            if action == "PUT", let snapshot, let url = step["url"] as? String {
                try await studioObject(url, snapshot.url, snapshot.info.size, uploading: true)
                step = ["action":"send", "body":body]
            } else if action == "send" || action == "upload" {
                let reply = try await chatPost(action, body: body)
                step = try chatStep(action, body, reply)
            } else { break }
        }
        throw MaiChatAuthError.invalidServerResponse
    }

    func downloadChat(_ item: ChatDelivery, owner: String) async throws -> URL {
        guard let info = item.attachment, let id = item.file_id else { throw StudioFileError.invalid }
        let body = try JSONSerialization.jsonObject(with: JSONEncoder().encode(item))
        guard let message = body as? [String:Any] else { throw StudioFileError.invalid }
        let reply = try await chatPost("download", body: ["file_id":id])
        let step = try chatStep("download",message,reply)
        guard step["action"] as? String == "GET", let url = step["url"] as? String else { throw StudioFileError.invalid }
        let tmp = try StudioFile(.init(kind: info.kind == "image" ? "image" : "file", name: info.name, size: info.size))
        try await studioObject(url,tmp.url,info.size,uploading:false)
        return try await RemoteIMBackgroundWork.file {
            try tmp.verify()
            guard try Self.chatDigest(tmp.url) == info.sha256 else { throw StudioFileError.invalid }
            let fm = FileManager.default
            let key = SHA256.hash(data: Data((owner + "/" + item.id).utf8)).map { String(format: "%02x",$0) }.joined()
            let root = try fm.url(for: .applicationSupportDirectory, in: .userDomainMask, appropriateFor:nil, create:true)
                .appendingPathComponent("ChatFiles").appendingPathComponent(key)
            try fm.createDirectory(at:root,withIntermediateDirectories:true)
            let target = root.appendingPathComponent(info.name)
            if fm.fileExists(atPath:target.path) {
                guard try Self.chatDigest(target) == info.sha256 else { throw StudioFileError.invalid }
            } else { try fm.moveItem(at:tmp.url,to:target) }
            return target
        }
    }
    struct ChatSnapshot: Decodable, Sendable {
        let profiles: [String:String]
        let status: [String:RemoteIMPresenceStatus]
        let cursor: String
    }
    struct ChatPreference: Decodable, Sendable {
        let room: String
        let pinned, muted: Bool
    }
    // 仅读取会话页的身份和计数，历史内容仍经过普通投递与落库路径。
    struct ChatSummary: Decodable, Sendable {
        struct Last: Decodable, Sendable { let id: String }
        let room: String
        let last: Last
        let unread: Int
    }
    struct ChatSummaryPage: Decodable, Sendable {
        let conversations: [ChatSummary]
        let more: Bool
        let next_cursor: String?
    }
    func chatSummaries(before: String?) async throws -> ChatSummaryPage {
        var body: [String: Any] = ["count": 50]
        if let before { body["before"] = before }
        let data = try await chatPost("conversations", body: body)
        let page = try JSONDecoder().decode(ChatSummaryPage.self, from: data)
        guard page.conversations.count <= 50 else { throw MaiChatAuthError.invalidServerResponse }
        return page
    }
    func connectChat(owner: String) async throws {
        struct Identity: Decodable { let user_id: String }
        let data = try await chatPost("connect",body:[:])
        guard try JSONDecoder().decode(Identity.self,from:data).user_id == owner else {
            throw MaiChatAuthError.identityMismatch
        }
    }
    func disconnectChat() async { _ = try? await chatPost("disconnect",body:[:]) }
    func watchChat(_ users: [String], cursor: String) async throws -> ChatSnapshot {
        let data = try await chatPost("watch",body:["users":users,"after":cursor,"wait_ms":cursor.isEmpty ? 0:8000])
        return try JSONDecoder().decode(ChatSnapshot.self,from:data)
    }
    func chatPreferences() async throws -> [ChatPreference] {
        struct List: Decodable { let rooms: [ChatPreference] }
        let data = try await chatPost("preferences",body:[:])
        return try JSONDecoder().decode(List.self,from:data).rooms
    }
    func changeChat(_ action: String, fields: [String:String], flags: [String:Bool] = [:], seconds: Int? = nil) async throws {
        guard ["invite-members","dismiss-group","leave-group","mute-member","remove-member","recall",
               "set-avatar","set-preferences"].contains(action) else { throw MaiChatAuthError.invalidServerResponse }
        var body: [String:Any] = fields
        for (key,value) in flags { body[key] = value }
        if let seconds { body["seconds"] = seconds }
        if action == "invite-members",let member=fields["member"] {
            body["member"]=nil
            body["members"]=[member]
        }
        let response = try await chatPost(action,body:body)
        guard try JSONDecoder().decode(ChatMutation.self,from:response).ok else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }
    func chatMembers(_ group: String) async throws -> [String] {
        struct Members: Decodable { let members:[String] }
        let data = try await chatPost("group-members",body:["group_id":group])
        return try JSONDecoder().decode(Members.self,from:data).members
    }
    func groupPage(_ group: String,before: String?) async throws -> ChatPage {
        var query: [String:Any]=["group_id":group,"count":20]
        if let before { query["before"]=before }
        let data=try await chatPost("history",body:query)
        let page=try JSONDecoder().decode(ChatPage.self,from:data)
        guard page.messages.count<=20, page.messages.allSatisfy({$0.group_id==group && $0.receiver.isEmpty}) else {
            throw MaiChatAuthError.invalidServerResponse
        }
        return page
    }

    // Both live and historical group rows use the same verified download.
    func groupRecord(_ item: ChatDelivery, owner: String) async throws -> RemoteIMMessage {
        guard item.id.hasPrefix("mi_"), !item.group_id.isEmpty, item.receiver.isEmpty,
              item.created>0, !item.sender.isEmpty else { throw MaiChatAuthError.invalidServerResponse }
        let outgoing = item.sender==owner
        var voice: RemoteIMVoiceAttachment?, image: RemoteIMImageAttachment?
        var file: RemoteIMFileAttachment?, video: RemoteIMVideoAttachment?
        var text=item.content
        if let info=item.attachment {
            guard info.kind==item.kind else { throw StudioFileError.invalid }
            let url=try await downloadChat(item, owner:owner)
            switch info.kind {
            case "voice": voice = .init(localFilePath:url.path,durationSeconds:info.duration ?? 1,remoteID:item.id)
            case "image": image = .init(localFilePath:url.path,remoteID:item.id,sizeBytes:info.size)
            case "file": file = .init(localFilePath:url.path,fileName:info.name,mimeType:"application/octet-stream",remoteID:item.id,sizeBytes:info.size)
            case "video": video = .init(localPath:url.path,durationSeconds:info.duration ?? 0,width:0,height:0,sizeBytes:Int64(info.size))
            default: throw StudioFileError.invalid
            }
            if text.isEmpty { text = info.kind == "file" ? info.name : (info.kind == "image" ? "[图片]" : info.kind == "voice" ? "[语音]" : "[视频]") }
        } else if item.kind != "text" || text.isEmpty { throw MaiChatAuthError.invalidServerResponse }
        return RemoteIMMessage(remoteID:item.id,fromUserID:item.sender,toUserID:item.group_id,groupID:item.group_id,
            text:text,mediaCaption:item.attachment != nil && !item.content.isEmpty ? item.content : nil,
            captionAbove:item.caption_above ?? false,quote:item.quote,voiceAttachment:voice,imageAttachment:image,
            fileAttachment:file,videoAttachment:video,direction:outgoing ? .outgoing:.incoming,status:outgoing ? .sent:.received,
            createdAt:Date(timeIntervalSince1970:Double(item.created)/1000))
    }

    func chatPage(after: String?) async throws -> ChatPage {
        let response = try await chatPost("poll", body: after.map { ["after": $0] } ?? [:])
        let page = try JSONDecoder().decode(ChatPage.self, from: response)
        guard page.messages.count <= 32 else { throw MaiChatAuthError.invalidServerResponse }
        return page
    }
    private struct GroupRecord: Decodable {
        let group_id, name: String
        let member_count: Int
        func model() throws -> RemoteIMGroup {
            guard !group_id.isEmpty, !name.isEmpty, (1...256).contains(member_count)
            else { throw MaiChatAuthError.invalidServerResponse }
            return RemoteIMGroup(groupID: group_id, name: name, memberCount: member_count)
        }
    }
    func joinedChatGroups() async throws -> [RemoteIMGroup] {
        struct Joined: Decodable { let groups: [GroupRecord] }
        let response = try await chatPost("groups", body: [:])
        return try JSONDecoder().decode(Joined.self, from: response).groups.map { try $0.model() }
    }
    func createChatGroup(name: String, members: [String]) async throws -> RemoteIMGroup {
        let response = try await chatPost("create-group", body: [
            "operation": UUID().uuidString, "name": name, "members": members])
        return try JSONDecoder().decode(GroupRecord.self, from: response).model()
    }
    // Never erase the local copy on an ambiguous network response.
    private struct ChatMutation: Decodable { let ok: Bool }
    private struct ChatBlocks: Decodable { let users: [String] }
    private struct ChatStatus: Decodable { let status: [String: RemoteIMPresenceStatus] }
    func chatPresence(_ ids: [String]) async throws -> [String: RemoteIMPresenceStatus] {
        let generation = sessionVersion
        var result = [String: RemoteIMPresenceStatus]()
        for start in stride(from: 0, to: ids.count, by: 100) {
            let batch = Array(ids[start..<min(start + 100, ids.count)])
            let data = try await chatPost("user-status", body: ["users":batch])
            guard generation == sessionVersion else { throw CancellationError() }
            let states = try JSONDecoder().decode(ChatStatus.self, from: data).status
            for id in batch { result[id] = states[id] ?? .unknown }
        }
        return result
    }
    func chatBlockedUsers() async throws -> [String] {
        let response = try await chatPost("blocked", body: [:])
        return try JSONDecoder().decode(ChatBlocks.self, from: response).users
    }
    func setChatBlocked(_ blocked: Bool, userID: String) async throws {
        let response = try await chatPost(blocked ? "block" : "unblock", body: ["peer": userID])
        guard try JSONDecoder().decode(ChatMutation.self, from: response).ok else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }
    func clearChatHistory(userID: String) async throws {
        let response = try await chatPost("clear-history", body: ["receiver": userID, "operation": UUID().uuidString])
        guard try JSONDecoder().decode(ChatMutation.self, from: response).ok else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }
    func markChatRead(receiver: String, group: String, through: String) async throws {
        _ = try await chatPost("mark-read", body: ["receiver":receiver, "group_id":group, "through":through])
    }
    func settleChat(_ delivery: String, stored: Bool) async throws {
        _ = try await chatPost(stored ? "ack" : "defer", body: ["ids": [delivery]])
    }
}

// The ordinary IM transport carries only the bounded custom packet. The
// account API independently checks grants and the original operation.
extension MaiChatAuthClient {
    func sendChatCustom(id: String, peer: String, data: Data) async throws {
        guard data.count <= 10000, let content = String(data: data, encoding: .utf8),
              let raw = maiim_chat_create(id, peer, "", "custom", content) else {
            throw MaiChatAuthError.invalidServerResponse
        }
        defer { maiim_free(raw) }
        guard let body = try JSONSerialization.jsonObject(with: Data(String(cString: raw).utf8)) as? [String:Any]
        else { throw MaiChatAuthError.invalidServerResponse }
        let response = try await chatPost("send", body: body)
        guard let receipt = try JSONSerialization.jsonObject(with: response) as? [String:Any],
              receipt["ok"] as? Bool == true, receipt["id"] is String else {
            throw MaiChatAuthError.invalidServerResponse
        }
    }
    func sessionRelay(_ action: String, _ input: RelayRequest, transport: String) async throws -> RelayResponse {
        let encoded = try JSONEncoder().encode(input)
        guard var body = try JSONSerialization.jsonObject(with: encoded) as? [String:Any] else {
            throw MaiChatAuthError.invalidServerResponse
        }
        body["transport"] = transport
        let reply = try await chatPost("relay/" + action, body: body)
        return try JSONDecoder().decode(RelayResponse.self, from: reply)
    }
    func relayTargets() async throws -> [AIRemoteSession] {
        struct Page: Decodable { let sessions: [AIRemoteSession] }
        let generation = sessionVersion
        let token = try await currentAccessToken()
        guard generation == sessionVersion else { throw CancellationError() }
        let (reply, status) = try await requestData("session-sync/sessions", method: "GET", bearer: token)
        guard generation == sessionVersion, status == 200 else { throw MaiChatAuthError.invalidServerResponse }
        return try JSONDecoder().decode(Page.self, from: reply).sessions.filter {
            $0.online && ($0.sessionID.hasPrefix("hcx_") ? $0.invokeEpoch : $0.sessionEpoch) != nil
        }
    }
}
