import Foundation

// Platform-facing contract. The host owns the existing conversations and
// publishes only committed rows. No delivery tickets or provider identifiers.
enum IMReceivedContent {
    case text(IncomingRemoteIMText)
    case group(IncomingRemoteIMGroupText)
    case image(IncomingRemoteIMImage)
    case file(IncomingRemoteIMFile)
    case voice(IncomingRemoteIMVoice)
    case video(IncomingRemoteIMVideo)
}

@MainActor
struct IMInboxSink {
    let owner: () -> String?
    let accountTag: () -> String
    let contains: (String) async throws -> Bool
    let commit: (String, String, String, IMReceivedContent) async throws -> Bool
    let custom: (String, Data) async -> Bool
}

@MainActor
protocol IIMClient {
    var usesHostGroupCache: Bool { get }
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup
    func joinedGroups() async throws -> [RemoteIMGroup]
    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt
    func sendCustomMessage(id: String, login: String, peer: String, data: Data) async throws
    func subscribe(_ sink: IMInboxSink) -> Task<Void, Never>?
    func supportsReadReceipt(for id: String) -> Bool
    func markRead(peer: String, group: String, through id: String) async throws
}
