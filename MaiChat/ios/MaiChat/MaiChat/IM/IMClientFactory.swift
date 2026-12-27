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
    let deliversPresenceWithInbox = false
    func presence(userIDs: [String]) async throws -> [String: RemoteIMPresenceStatus] {
        try await client.refreshPresenceStatuses(userIDs: userIDs)
    }
    func profiles(userIDs: [String]) async throws -> [RemoteIMUserProfile] {
        try await client.refreshUserProfiles(userIDs: userIDs)
    }
    func blockedUserIDs() async throws -> [String] { try await client.blockedUserIDs() }
    func setBlocked(_ blocked: Bool, userID: String) async throws {
        if blocked { try await client.blockUser(userID: userID) }
        else { try await client.unblockUser(userID: userID) }
    }
    func clearHistory(userID: String) async throws { try await client.clearHistory(userID: userID) }
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        try await client.createGroup(name: name, memberUserIDs: memberUserIDs)
    }
    func joinedGroups() async throws -> [RemoteIMGroup] { try await client.joinedGroups() }
    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        try await client.sendMessage(to: peer, payload: payload)
    }
    func sendCustomMessage(id: String, login: String, peer: String, data: Data) async throws {
        try await client.sendRelayPacket(login: login, peer: peer, data: data)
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
    let deliversPresenceWithInbox = true
    func presence(userIDs: [String]) async throws -> [String: RemoteIMPresenceStatus] {
        try await account.chatPresence(userIDs)
    }
    func profiles(userIDs: [String]) async throws -> [RemoteIMUserProfile] {
        let requested = Set(userIDs)
        let friends = try await account.friends()
        return friends.filter { requested.contains($0.imUserId) }.map {
            RemoteIMUserProfile(userID: $0.imUserId, displayName: $0.nickname ?? $0.accountId, avatarURL: nil)
        }
    }
    func blockedUserIDs() async throws -> [String] { try await account.chatBlockedUsers() }
    func setBlocked(_ blocked: Bool, userID: String) async throws {
        try await account.setChatBlocked(blocked, userID: userID)
    }
    func clearHistory(userID: String) async throws { try await account.clearChatHistory(userID: userID) }
    func createGroup(name: String, memberUserIDs: [String]) async throws -> RemoteIMGroup {
        try await account.createChatGroup(name: name, members: memberUserIDs)
    }
    func joinedGroups() async throws -> [RemoteIMGroup] { try await account.joinedChatGroups() }
    func sendMessage(id: UUID, to peer: String, payload: ConversationPayload) async throws -> RemoteIMSendReceipt {
        try await account.sendChat(id: id, to: peer, payload: payload)
    }
    func sendCustomMessage(id: String, login: String, peer: String, data: Data) async throws {
        try await account.sendChatCustom(id: id, peer: peer, data: data)
    }
    func supportsReadReceipt(for id: String) -> Bool { id.hasPrefix("mi_") }
    func markRead(peer: String, group: String, through id: String) async throws {
        try await account.markChatRead(receiver: peer, group: group, through: id)
    }

    func subscribe(_ sink: IMInboxSink) -> Task<Void, Never>? {
        Task { @MainActor in
            // A slow status refresh never holds the delivery cursor. Tie the
            // worker to the same account generation as the inbox.
            let updates = Task { @MainActor in
                var cursor = ""
                var nextUnreadCheck = ContinuousClock.now
                while !Task.isCancelled {
                    guard let owner = sink.owner() else {
                        cursor = ""
                        try? await Task.sleep(for: .seconds(2))
                        continue
                    }
                    do {
                        let users = [owner] + sink.contacts().filter { $0 != owner }
                        for start in stride(from: 0, to: users.count, by: 100) {
                            let ids = Array(users[start..<min(start+100,users.count)])
                            let snapshot = try await account.watchChat(ids, cursor: start == 0 ? cursor : "")
                            guard !Task.isCancelled, sink.owner() == owner else { break }
                            if start == 0 { cursor = snapshot.cursor }
                            sink.snapshot(snapshot)
                        }
                        guard !Task.isCancelled, sink.owner() == owner else { continue }
                        let prefs = try await account.chatPreferences()
                        if !Task.isCancelled, sink.owner() == owner { sink.preferences(prefs) }
                        if !Task.isCancelled, sink.owner() == owner, sink.hasUnread(),
                           ContinuousClock.now >= nextUnreadCheck {
                            nextUnreadCheck = .now + .seconds(2)
                            await refreshUnread(owner: owner, sink: sink)
                        }
                        try await Task.sleep(for:.milliseconds(250))
                    } catch {
                        cursor = ""
                        try? await Task.sleep(for:.seconds(5))
                    }
                }
            }
            defer { updates.cancel() }
            var cursor: String?
            while !Task.isCancelled {
                do {
                    if let owner = sink.owner() {
                        let page = try await account.chatPage(after: cursor)
                        for item in page.messages {
                            try Task.checkCancellation()
                            guard sink.owner() == owner else { break }
                            guard let ticket = item.delivery_id, !ticket.isEmpty else { continue }
                            let stored = (try? await deliver(item, owner: owner, sink: sink)) ?? false
                            guard !Task.isCancelled, sink.owner() == owner else { break }
                            try? await account.settleChat(ticket, stored: stored)
                        }
                        cursor = page.more ? page.next_cursor : nil
                    }
                } catch { cursor = nil }
                try? await Task.sleep(for: .milliseconds(cursor == nil ? 2000 : 200))
            }
        }
    }

    // 订阅更新只对齐已读进度。分页短暂失败不阻塞收件，也不清空本地计数。
    private func refreshUnread(owner: String, sink: IMInboxSink) async {
        var before: String?
        var seen = Set<String>()
        while !Task.isCancelled, sink.owner() == owner, sink.hasUnread() {
            guard let page = try? await account.chatSummaries(before: before),
                  !Task.isCancelled, sink.owner() == owner else { return }
            sink.reconcileUnread(page.conversations)
            guard page.more, let next = page.next_cursor, !next.isEmpty,
                  seen.insert(next).inserted else { return }
            before = next
        }
    }

    private func deliver(_ item: MaiChatAuthClient.ChatDelivery, owner: String, sink: IMInboxSink) async throws -> Bool {
        guard item.id.hasPrefix("mi_"), item.created > 0,
              !item.sender.isEmpty, (item.sender != owner || item.recalled == true), !RemoteDesktopSignal.isSignalText(item.content)
        else { return false }
        if item.kind == "custom" && item.recalled != true {
            guard item.group_id.isEmpty, item.receiver == owner, item.content.utf8.count <= 10000 else { return false }
            return await sink.custom(item.sender, Data(item.content.utf8))
        }
        if item.recalled == true {
            guard item.kind == "text", item.attachment == nil,
                  item.group_id.isEmpty ? (item.receiver == owner || item.sender == owner) : item.receiver.isEmpty else { return false }
            return try await sink.commit(item.id,item.sender,item.group_id,.recall)
        }
        if try await sink.contains(item.id) { return true }
        guard !Task.isCancelled, sink.owner() == owner else { return false }
        let created = Date(timeIntervalSince1970: Double(item.created)/1000)
        let event: IMReceivedContent
        if !item.group_id.isEmpty && item.attachment != nil {
            let record = try await account.groupRecord(item,owner:owner)
            guard !Task.isCancelled, sink.owner()==owner else { return false }
            event = .groupMedia(record)
        } else if !item.group_id.isEmpty {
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

struct RelayGrant: Codable, Identifiable, Sendable {
    var id: String { share }
    let share, label: String
    let expires: Int64
}

struct RelayPacket: Codable, Sendable {
    let ns, kind, share, id, text: String
    let v: Int
    let replyTo: String?
}

struct RelayRequest: Encodable, Sendable {
    struct Target: Encodable, Sendable { let slot, login, session, epoch: String }
    var peer: String?
    var share: String?
    var id: String?
    var text: String?
    var label: String?
    var target: Target?
    var allow_text_result: Bool?
    var frame: RelayPacket?
    var source_session: String?
}

struct RelayResponse: Decodable, Sendable {
    struct Reply: Decodable, Sendable { let peer: String; let frame: RelayPacket }
    var grants: [RelayGrant]?
    var mine: [RelayGrant]?
    var pending: [Reply]?
    var frame: RelayPacket?
    var accepted: Bool?
    var display: Bool?
    var replyTo: String?
}

@MainActor
final class SessionSharing {
    private let messages: any IIMClient
    private let transport: String
    private let account = MaiChatAuthClient.shared
    private var task: Task<Void, Never>?
    private var identity: ((String) -> String?)?
    private var commit: ((String, String, String) async throws -> Bool)?
    private var generation = 0

    init?(messages: any IIMClient, platform: RemoteIMClient) {
        guard ProcessInfo.processInfo.environment["MAICHAT_SESSION_RELAY"] == "1" else { return nil }
        self.messages = messages
        transport = maiim_chat_startup_route(nil) == MaiIMNative ? "maiim" : "tencent"
        if transport == "tencent" {
            platform.onRelayPacket = { [weak self] peer, data in
                Task { @MainActor in _ = try? await self?.receive(peer, data) }
            }
        }
    }

    func start(identity: @escaping (String) -> String?,
               commit: @escaping (String,String,String) async throws -> Bool) {
        guard task == nil else { return }
        self.identity = identity
        self.commit = commit
        task = Task { @MainActor [weak self] in
            while !Task.isCancelled {
                guard self != nil else { return }
                try? await self?.flush()
                try? await Task.sleep(for: .milliseconds(2500))
            }
        }
    }

    func stop() {
        generation &+= 1
        task?.cancel()
        task = nil
        identity = nil
        commit = nil
    }

    private func call(_ action: String, _ input: RelayRequest) async throws -> RelayResponse {
        let current = generation
        let peer = input.peer ?? ""
        guard let login = identity?(peer) else { throw CancellationError() }
        let result = try await account.sessionRelay(action, input, transport: transport)
        guard generation == current, login == identity?(peer) else { throw CancellationError() }
        return result
    }
    func grants(peer: String) async throws -> RelayResponse { try await call("list", .init(peer:peer)) }
    func targets() async throws -> [AIRemoteSession] { try await account.relayTargets() }
    func grant(peer: String, target: AIRemoteSession, label: String) async throws {
        guard let epoch = target.sessionID.hasPrefix("hcx_") ? target.invokeEpoch : target.sessionEpoch
        else { throw MaiChatAuthError.invalidServerResponse }
        _ = try await call("grant", .init(peer:peer,label:label,
            target:.init(slot:target.deviceSlot,login:target.loginSessionID,session:target.sessionID,epoch:epoch),
            allow_text_result:true))
    }
    func revoke(peer: String, grant: RelayGrant) async throws {
        _ = try await call("revoke", .init(peer:peer,share:grant.share))
    }
    func send(peer: String, grant: RelayGrant, text: String, from source: String? = nil) async throws {
        let id = UUID().uuidString
        let response = try await call("prepare",.init(peer:peer,share:grant.share,id:id,text:text,source_session:source))
        guard let frame = response.frame, frame.kind=="input", frame.id==id, frame.share==grant.share,
              let login = identity?(peer) else { throw MaiChatAuthError.invalidServerResponse }
        try await messages.sendCustomMessage(id:id,login:login,peer:peer,data:JSONEncoder().encode(frame))
    }
    func receive(_ peer: String, _ data: Data) async throws -> Bool {
        let frame = try JSONDecoder().decode(RelayPacket.self,from:data)
        guard frame.ns=="maichat.session.relay", frame.v==1, data.count <= 10000 else { return false }
        let response = try await call("receive",.init(peer:peer,share:frame.share,frame:frame))
        if frame.kind=="input" { return response.accepted == true }
        guard response.display == true, let reply = frame.replyTo, reply == response.replyTo,
              let commit else { return false }
        let text: String
        switch frame.kind {
        case "receipt": text = "对方会话已接收"
        case "result": text = "会话回复\n" + frame.text
        case "error": text = "会话未返回结果，请核对原请求"
        default: return false
        }
        return try await commit("relay-" + frame.id,peer,text)
    }
    private func flush() async throws {
        let current = generation
        let page = try await call("pending",.init())
        for row in page.pending ?? [] {
            guard current == generation, !Task.isCancelled else { return }
            guard let login = identity?(row.peer), row.frame.kind != "input" else { continue }
            do {
                try await messages.sendCustomMessage(id:row.frame.id,login:login,peer:row.peer,
                                                     data:JSONEncoder().encode(row.frame))
                guard current == generation else { return }
                _ = try await call("confirm",.init(peer:row.peer,share:row.frame.share,id:row.frame.id))
            } catch { continue }
        }
    }
}
