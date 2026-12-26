import Foundation
import MaiChatCore

// Composition is frozen for this process. Refreshing a login only replaces
// subscriptions and authorization, never the selected transport.
@MainActor
enum IMClientFactory {
    static func platform() -> RemoteIMClient { TencentIMClient() }

    static func messages(client: RemoteIMClient) -> any IIMClient {
        let preference = ProcessInfo.processInfo.environment["MAICHAT_IM_TRANSPORT"] ?? "tencent"
        if maiim_chat_startup_route(preference) == MaiIMNative {
            return AccountMessages(account: .shared)
        }
        return PlatformMessages(client: client)
    }
}

@MainActor
private struct PlatformMessages: IIMClient {
    let client: RemoteIMClient
    let usesHostGroupCache = true
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        try await client.createGroup(name: name, memberUserIDs: memberUserIDs)
    }
    func joinedGroups() async throws -> [RemoteIMGroup] { try await client.joinedGroups() }
    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        try await client.sendMessage(to: peer, payload: payload)
    }
    // The platform already publishes typed push callbacks and manages reads.
    func subscribe(_ sink: IMInboxSink) -> Task<Void, Never>? { nil }
    func supportsReadReceipt(for id: String) -> Bool { false }
    func markRead(peer: String, group: String, through id: String) async throws {
        throw RemoteIMClientError.operationFailed(code: -1, description: "当前会话不支持单独提交已读")
    }
}

@MainActor
private struct AccountMessages: IIMClient {
    let account: MaiChatAuthClient
    let usesHostGroupCache = false
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        try await account.createChatGroup(name: name, members: memberUserIDs)
    }
    func joinedGroups() async throws -> [RemoteIMGroup] { try await account.joinedChatGroups() }
    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        try await account.sendChat(id: id, to: peer, payload: payload)
    }
    func supportsReadReceipt(for id: String) -> Bool { id.hasPrefix("mi_") }
    func markRead(peer: String, group: String, through id: String) async throws {
        try await account.markChatRead(receiver: peer, group: group, through: id)
    }

    func subscribe(_ sink: IMInboxSink) -> Task<Void, Never>? {
        Task { @MainActor in
            var cursor: String?
            while !Task.isCancelled {
                do {
                    if let owner = sink.owner() {
                        let page = try await account.chatPage(after: cursor)
                        for item in page.messages {
                            try Task.checkCancellation()
                            guard sink.owner() == owner else { break }
                            let stored = (try? await deliver(item, owner: owner, sink: sink)) ?? false
                            guard !Task.isCancelled, sink.owner() == owner else { break }
                            try? await account.settleChat(item.delivery_id, stored: stored)
                        }
                        cursor = page.more ? page.next_cursor : nil
                    }
                } catch { cursor = nil }
                try? await Task.sleep(for: .milliseconds(cursor == nil ? 2000 : 200))
            }
        }
    }

    private func deliver(_ item: MaiChatAuthClient.ChatDelivery, owner: String, sink: IMInboxSink) async throws -> Bool {
        guard item.id.hasPrefix("mi_"), item.created > 0,
              !item.sender.isEmpty, item.sender != owner, !RemoteDesktopSignal.isSignalText(item.content)
        else { return false }
        if try await sink.contains(item.id) { return true }
        guard !Task.isCancelled, sink.owner() == owner else { return false }
        let created = Date(timeIntervalSince1970: Double(item.created)/1000)
        let event: IMReceivedContent
        if !item.group_id.isEmpty {
            guard item.kind == "text", !item.content.isEmpty, item.receiver.isEmpty else { return false }
            event = .group(.init(groupID: item.group_id, fromUserID: item.sender,
                                text: item.content, remoteID: item.id, createdAt: created))
        } else if item.receiver != owner {
            return false
        } else if item.kind == "text" && !item.content.isEmpty {
            event = .text(.init(fromUserID: item.sender, text: item.content, remoteID: item.id,
                origin: .human, approvalRequest: nil, approvalDecision: nil, quote: item.quote, createdAt: created))
        } else if let info = item.attachment, info.kind == item.kind {
            let url = try await account.downloadChat(item, owner: owner)
            guard !Task.isCancelled, sink.owner() == owner else { return false }
            let caption = item.content.isEmpty ? nil : item.content
            let above = item.caption_above ?? false
            switch info.kind {
            case "image":
                event = .image(.init(fromUserID: item.sender, fileURL: url, remoteID: item.id,
                    width: nil, height: nil, sizeBytes: info.size, caption: caption, captionAbove: above,
                    origin: .human, createdAt: created))
            case "file":
                event = .file(.init(accountTag: sink.accountTag(), fromUserID: item.sender,
                    fileURL: url, fileName: info.name, mimeType: "application/octet-stream", remoteID: item.id,
                    sizeBytes: info.size, caption: caption, captionAbove: above, origin: .human, createdAt: created))
            case "voice":
                event = .voice(.init(fromUserID: item.sender, fileURL: url, durationSeconds: info.duration ?? 0,
                                    remoteID: item.id, origin: .human, createdAt: created))
            case "video":
                event = .video(.init(fromUserID: item.sender, videoFileURL: url, coverFileURL: nil,
                    durationSeconds: info.duration ?? 0, width: 0, height: 0, sizeBytes: Int64(info.size),
                    caption: caption, captionAbove: above, remoteID: item.id, origin: .human,
                    createdAt: created, stage: .videoReady))
            default: return false
            }
        } else { return false }
        return try await sink.commit(item.id, item.sender, item.group_id, event)
    }
}
