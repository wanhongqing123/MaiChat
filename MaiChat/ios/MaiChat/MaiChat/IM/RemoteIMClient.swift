// 文件作用：定义远程 IM 客户端协议及页面与具体 SDK 之间共享的数据契约。
// 定义 IM 登录、消息、媒体和状态事件的客户端接口。
// 具体 SDK 或测试实现经同一协议接入状态层，界面不直接操作供应商对象。
import Foundation
import MaiChatCore

/// 原 SDK metadata 必须先走普通持久化，随后才启动下载/ready。所有字段均 owned。
struct IncomingRemoteIMMetadata: Sendable {
    let accountTag: String
    let fenceTicket: IMIngressPersistenceFence.Ticket
    let message: RemoteIMMessage
}
struct RemoteIMMetadataReceipt: Sendable, Equatable {
    let localID: UUID
    let wasInserted: Bool
    let persisted: Bool
    let createdAt: Date
    let message: RemoteIMMessage
}

// 仅用于普通IM只读工具显示；SDK custom字节仍由共用C++核心校验。
struct IncomingRemoteIMToolFrame: Sendable {
    let accountTag: String
    let fromUserID: String
    let frameJSON: String
    let remoteID: String?
    let createdAt: Date
    let isHistory: Bool
}
struct RemoteIMToolFrameReceipt: Sendable {
    let recognized: Bool
    let persisted: Bool
}
struct RemoteIMToolHistoryPage: Sendable {
    let nextCursor: String?
    let hasMore: Bool
    let scannedCount: Int
}

struct IncomingRemoteIMText: Equatable {
    let fromUserID: String
    let text: String
    let remoteID: String?
    let origin: RemoteIMMessageOrigin?
    let approvalRequest: RemoteIMApprovalRequest?
    let approvalDecision: RemoteIMApprovalDecision?
    var quote: RemoteIMQuote? = nil
    let createdAt: Date
    var metadataReceipt: RemoteIMMetadataReceipt? = nil
}

struct IncomingRemoteIMActivity: Equatable {
    let fromUserID: String
    let signal: RemoteIMActivitySignal
}

struct IncomingRemoteIMVoice: Equatable {
    let fromUserID: String
    let fileURL: URL
    let durationSeconds: Int
    let remoteID: String?
    let origin: RemoteIMMessageOrigin?
    var quote: RemoteIMQuote? = nil
    let createdAt: Date
    var metadataReceipt: RemoteIMMetadataReceipt? = nil
}

struct IncomingRemoteIMImage: Equatable {
    let fromUserID: String
    let fileURL: URL
    let remoteID: String?
    let width: Int?
    let height: Int?
    let sizeBytes: Int?
    let caption: String?
    let captionAbove: Bool
    let origin: RemoteIMMessageOrigin?
    var quote: RemoteIMQuote? = nil
    let createdAt: Date
    var metadataReceipt: RemoteIMMetadataReceipt? = nil
}

struct IncomingRemoteIMFile: Equatable {
    /// SDK 账号在异步下载开始前固定，不到交付时才读取当前账号。
    let accountTag: String
    let fromUserID: String
    let fileURL: URL
    let fileName: String
    let mimeType: String
    let remoteID: String?
    let sizeBytes: Int?
    let caption: String?
    let captionAbove: Bool
    let origin: RemoteIMMessageOrigin?
    var quote: RemoteIMQuote? = nil
    let createdAt: Date
    var metadataReceipt: RemoteIMMetadataReceipt? = nil
}

struct IncomingRemoteIMVideo: Equatable {
    let fromUserID: String
    let videoFileURL: URL
    let coverFileURL: URL?
    let durationSeconds: Int
    let width: Int
    let height: Int
    let sizeBytes: Int64
    let caption: String?
    let captionAbove: Bool
    let remoteID: String?
    let origin: RemoteIMMessageOrigin?
    var quote: RemoteIMQuote? = nil
    let createdAt: Date
    let stage: RemoteIMVideoDownloadStage
    var metadataReceipt: RemoteIMMetadataReceipt? = nil
}

struct RemoteIMVoiceRecording: Equatable, Sendable {
    let fileURL: URL
    let durationSeconds: Int
}

struct RemoteIMImageFile: Equatable, Sendable {
    let fileURL: URL
    let width: Int?
    let height: Int?
    let sizeBytes: Int?
}

struct RemoteIMFile: Equatable, Sendable {
    let fileURL: URL
    let fileName: String
    let mimeType: String
    let sizeBytes: Int?
}

struct RemoteIMVideoFile: Equatable, Sendable {
    let fileURL: URL
    let coverFileURL: URL
    let fileType: String
    let durationSeconds: Int
    let width: Int
    let height: Int
    let sizeBytes: Int64
}

struct RemoteIMSendReceipt: Equatable, Sendable {
    let remoteID: String?
    let createdAt: Date?
}

struct RemoteIMUserProfile: Equatable, Sendable {
    let userID: String
    let displayName: String
    let avatarURL: String?
}

struct RemoteIMGroup: Equatable, Sendable {
    let groupID: String
    let name: String
    let memberCount: Int
}

struct IncomingRemoteIMGroupText: Equatable {
    let groupID: String
    let fromUserID: String
    let text: String
    let remoteID: String?
    let createdAt: Date
}

struct RemoteIMGroupHistoryPage: Equatable {
    /// SDK returns newest first; this array is oldest first for chat rendering.
    let messages: [IncomingRemoteIMGroupText]
    /// Oldest raw SDK message ID scanned, including non-text messages.
    let nextCursor: String?
    let hasMore: Bool
}

struct RemoteIMFriendRequest: Identifiable, Sendable {
    let userID: String
    let displayName: String
    let avatarURL: String?
    let message: String

    var id: String { userID }
}

enum RemoteIMClientError: Error, LocalizedError {
    case sdkNotIntegrated
    case sdkInitializationFailed
    case operationFailed(code: Int32, description: String)
    case groupActivationFailed(groupID: String, code: Int32, description: String)

    var errorDescription: String? {
        switch self {
        case .sdkNotIntegrated:
            return "IM SDK 未集成。请在 ios/MaiChat 下执行 pod install，并打开 MaiChat.xcworkspace。"
        case .sdkInitializationFailed:
            return "IM SDK 初始化失败"
        case let .operationFailed(code, description):
            return "IM 操作失败(\(code)): \(description)"
        case let .groupActivationFailed(groupID, code, description):
            return "群已建立（\(groupID)），但未能通知成员(\(code)): \(description)。请勿重复建群。"
        }
    }
}

typealias IncomingStudioFile = (String, String, StudioFileEnvelope, @escaping StudioInbox.Download) -> Void

@MainActor
protocol RemoteIMClient: AnyObject {
    var onStudioFile: IncomingStudioFile? { get set }
    func sendStudioFile(login: String, to userID: String, data: Data, file: StudioFile) async throws
    var onStudioFrame: ((String, String, StudioSessionFrame) -> Void)? { get set }
    func sendStudio(login: String, to userID: String, data: Data) async throws
    var onIncomingMetadata: ((IncomingRemoteIMMetadata) async -> RemoteIMMetadataReceipt?)? { get set }
    var incomingPersistenceFence: IMIngressPersistenceFence? { get }
    var onIncomingToolFrame: ((IncomingRemoteIMToolFrame) async -> RemoteIMToolFrameReceipt)? { get set }
    var onIncomingText: ((IncomingRemoteIMText) -> Void)? { get set }
    var onIncomingActivity: ((IncomingRemoteIMActivity) -> Void)? { get set }
    var onIncomingVoice: ((IncomingRemoteIMVoice) -> Void)? { get set }
    var onIncomingImage: ((IncomingRemoteIMImage) -> Void)? { get set }
    var onIncomingFile: ((IncomingRemoteIMFile) -> Void)? { get set }
    var onIncomingVideo: ((IncomingRemoteIMVideo) -> Void)? { get set }
    var onIncomingGroupText: ((IncomingRemoteIMGroupText) -> Void)? { get set }
    var onGroupMembershipChanged: (() -> Void)? { get set }
    var onPresenceStatusChanged: (([String: RemoteIMPresenceStatus]) -> Void)? { get set }
    var onSelfProfileChanged: ((RemoteIMUserProfile) -> Void)? { get set }

    func connect(sdkAppID: Int, userID: String, userSig: String) async throws
    func disconnect() async
    func sendText(
        to userID: String,
        text: String,
        origin: RemoteIMMessageOrigin,
        quote: RemoteIMQuote?
    ) async throws -> RemoteIMSendReceipt
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup
    func joinedGroups() async throws -> [RemoteIMGroup]
    func sendGroupText(to groupID: String, text: String) async throws -> RemoteIMSendReceipt
    func toolHistory(peerUserID: String, count: Int, beforeRemoteID: String?) async throws -> RemoteIMToolHistoryPage
    func groupHistory(groupID: String, count: Int, beforeRemoteID: String?) async throws
        -> RemoteIMGroupHistoryPage
    func sendActivity(
        to userID: String,
        signal: RemoteIMActivitySignal
    ) async throws
    func sendApprovalDecision(
        to userID: String,
        token: String,
        action: RemoteIMApprovalAction
    ) async throws -> RemoteIMSendReceipt
    func sendVoice(to userID: String, recording: RemoteIMVoiceRecording, origin: RemoteIMMessageOrigin) async throws
        -> RemoteIMSendReceipt
    func sendImage(to userID: String, image: RemoteIMImageFile, caption: String?,
                   captionAbove: Bool, origin: RemoteIMMessageOrigin) async throws
        -> RemoteIMSendReceipt
    func sendVideo(to userID: String, video: RemoteIMVideoFile, caption: String?,
                   captionAbove: Bool, origin: RemoteIMMessageOrigin) async throws
        -> RemoteIMSendReceipt
    func sendFile(to userID: String, file: RemoteIMFile, caption: String?,
                  captionAbove: Bool, origin: RemoteIMMessageOrigin) async throws
        -> RemoteIMSendReceipt
    func deleteContact(userID: String) async throws
    func blockUser(userID: String) async throws
    func unblockUser(userID: String) async throws
    func blockedUserIDs() async throws -> [String]
    func clearHistory(userID: String) async throws
    func refreshUserProfiles(userIDs: [String]) async throws -> [RemoteIMUserProfile]
    func setSelfAvatar(url: String, expectedUserID: String, request: MaiAvatarMutationRequest) async throws
    func requestFriend(userID: String) async throws
    func friendUserIDs() async throws -> [String]
    func pendingFriendRequests() async throws -> [RemoteIMFriendRequest]
    func acceptFriendRequest(userID: String) async throws
    func refuseFriendRequest(userID: String) async throws
    func refreshPresenceStatuses(userIDs: [String]) async throws -> [String: RemoteIMPresenceStatus]
    func subscribePresenceStatuses(userIDs: [String]) async throws
    func updateApplicationBadgeCount(_ count: Int)
}

extension RemoteIMClient {
    var onStudioFile: IncomingStudioFile? { get { nil } set {} }
    func sendStudioFile(login: String, to userID: String, data: Data, file: StudioFile) async throws {
        throw RemoteIMClientError.operationFailed(code: -1, description: "未连接腾讯 IM")
    }
    var onStudioFrame: ((String, String, StudioSessionFrame) -> Void)? { get { nil } set {} }
    func sendStudio(login: String, to userID: String, data: Data) async throws {
        throw RemoteIMClientError.operationFailed(code: -1, description: "未连接腾讯 IM")
    }
    var onIncomingToolFrame: ((IncomingRemoteIMToolFrame) async -> RemoteIMToolFrameReceipt)? {
        get { nil } set {}
    }
    func toolHistory(peerUserID: String, count: Int, beforeRemoteID: String?) async throws -> RemoteIMToolHistoryPage {
        RemoteIMToolHistoryPage(nextCursor: nil, hasMore: false, scannedCount: 0)
    }

    var onIncomingMetadata: ((IncomingRemoteIMMetadata) async -> RemoteIMMetadataReceipt?)? { get { nil } set {} }
    var incomingPersistenceFence: IMIngressPersistenceFence? { nil }
    var onSelfProfileChanged: ((RemoteIMUserProfile) -> Void)? {
        get { nil }
        set {}
    }
    var onIncomingGroupText: ((IncomingRemoteIMGroupText) -> Void)? {
        get { nil }
        set {}
    }

    var onGroupMembershipChanged: (() -> Void)? {
        get { nil }
        set {}
    }

    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func joinedGroups() async throws -> [RemoteIMGroup] {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func sendGroupText(to groupID: String, text: String) async throws -> RemoteIMSendReceipt {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func groupHistory(groupID: String, count: Int, beforeRemoteID: String?) async throws
        -> RemoteIMGroupHistoryPage {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func groupHistory(groupID: String, count: Int) async throws -> RemoteIMGroupHistoryPage {
        try await groupHistory(groupID: groupID, count: count, beforeRemoteID: nil)
    }

    func blockUser(userID: String) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func unblockUser(userID: String) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func blockedUserIDs() async throws -> [String] { [] }

    func friendUserIDs() async throws -> [String] { [] }
    func requestFriend(userID: String) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func pendingFriendRequests() async throws -> [RemoteIMFriendRequest] {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func acceptFriendRequest(userID: String) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func refuseFriendRequest(userID: String) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    func setSelfAvatar(url: String, expectedUserID: String, request: MaiAvatarMutationRequest) async throws {
        throw RemoteIMClientError.sdkNotIntegrated
    }

    // MaiChat 界面主动发起的消息默认标记为用户来源。
    func sendText(to userID: String, text: String) async throws -> RemoteIMSendReceipt {
        try await sendText(to: userID, text: text, origin: .human, quote: nil)
    }

    func sendText(
        to userID: String,
        text: String,
        origin: RemoteIMMessageOrigin
    ) async throws -> RemoteIMSendReceipt {
        try await sendText(to: userID, text: text, origin: origin, quote: nil)
    }

    func sendVoice(to userID: String, recording: RemoteIMVoiceRecording) async throws -> RemoteIMSendReceipt {
        try await sendVoice(to: userID, recording: recording, origin: .human)
    }

    func sendImage(to userID: String, image: RemoteIMImageFile) async throws -> RemoteIMSendReceipt {
        try await sendImage(to: userID, image: image, caption: nil,
                            captionAbove: false, origin: .human)
    }

    func sendVideo(to userID: String, video: RemoteIMVideoFile) async throws -> RemoteIMSendReceipt {
        try await sendVideo(to: userID, video: video, caption: nil,
                            captionAbove: false, origin: .human)
    }

    func sendFile(to userID: String, file: RemoteIMFile) async throws -> RemoteIMSendReceipt {
        try await sendFile(to: userID, file: file, caption: nil,
                           captionAbove: false, origin: .human)
    }
}

// 业务层先落库一条待发消息，再由这一入口完成一次分派。原生 SDK 的消息对象
// 只在适配器内部创建，发送失败或结果未知时不能尝试另一条通道。
enum ConversationPayload: Sendable {
    case text(String, RemoteIMQuote?)
    case groupText(String)
    case image(RemoteIMImageFile, String?, Bool)
    case file(RemoteIMFile, String?, Bool)
    case video(RemoteIMVideoFile, String?, Bool)
    case voice(RemoteIMVoiceRecording)

    var kind: String {
        switch self {
        case .text, .groupText: return "text"
        case .image: return "image"
        case .file: return "file"
        case .video: return "video"
        case .voice: return "voice"
        }
    }
}

@MainActor
extension RemoteIMClient {
    func sendMessage(to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        let scope: String
        if case .groupText = payload { scope = "group" } else { scope = "direct" }
        guard maiim_resolve_route(scope, "tencent", payload.kind, 0) == MaiIMTencent else {
            throw RemoteIMClientError.operationFailed(code: -1, description: "当前会话不支持此消息")
        }
        switch payload {
        case let .text(text, quote):
            return try await sendText(to: peer, text: text, origin: .human, quote: quote)
        case let .groupText(text):
            return try await sendGroupText(to: peer, text: text)
        case let .image(image, caption, above):
            return try await sendImage(to: peer, image: image, caption: caption, captionAbove: above, origin: .human)
        case let .file(file, caption, above):
            return try await sendFile(to: peer, file: file, caption: caption, captionAbove: above, origin: .human)
        case let .video(video, caption, above):
            return try await sendVideo(to: peer, video: video, caption: caption, captionAbove: above, origin: .human)
        case let .voice(recording):
            return try await sendVoice(to: peer, recording: recording, origin: .human)
        }
    }

    // 名录已按登录和授权代次核验。工作站帧只能发送给这一安装。
    func sendMessage(to device: StudioRoster.Device, login: String, frame: Data, file: StudioFile?,
                     legacyConnected: Bool, account: MaiChatAuthClient) async throws {
        let route = maiim_resolve_route("studio", device.transport ?? "", file == nil ? "custom" : "file", 0)
        if route == MaiIMNative {
            return try await account.studioSend(frame, file: file, expectedGrant: device.grantId)
        }
        guard route == MaiIMTencent, legacyConnected else { throw MaiChatAuthError.sessionExpired }
        if let file {
            try await sendStudioFile(login: login, to: device.imUserId, data: frame, file: file)
        } else {
            try await sendStudio(login: login, to: device.imUserId, data: frame)
        }
    }
}

// Bind once per process for manual trials. Never re-select a provider on a
// transport error. The persisted row supplies the stable operation ID.
@MainActor
struct ConversationMessageManager {
    let client: RemoteIMClient
    let account: MaiChatAuthClient
    let native: Bool

    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        if !native { return try await client.createGroup(name: name, memberUserIDs: memberUserIDs) }
        return try await account.createChatGroup(name: name, members: memberUserIDs)
    }
    func joinedGroups() async throws -> [RemoteIMGroup] {
        if !native { return try await client.joinedGroups() }
        return try await account.joinedChatGroups()
    }

    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        if !native { return try await client.sendMessage(to: peer, payload: payload) }
        return try await account.sendChat(id: id, to: peer, payload: payload)
    }
}
