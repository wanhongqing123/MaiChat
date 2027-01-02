// 按手机账号、Studio 设备与会话隔离。目录只在对应 end 到达后整体替换，
// 多行正文不经过普通聊天、好友历史或工具执行通道。
import Foundation
import OSLog
import CryptoKit
import Combine

// Keep the shared diagnostics in the Foundation-only inbox so the
// standalone inbox checks use the same code without the UIKit channel.
// Match the SDK/server tags for opaque receipts and reply groups. Never pass
// an error description, a conversation identity or payload to unified logging.
let studioLog = Logger(subsystem: "life.ichat.maiim", category: "workstation")
func studioTag(_ id: String) -> String {
    guard id.utf8.count <= 96 else { return "invalid" }
    let value = id.utf8.reduce(UInt64(14695981039346656037)) { ($0 ^ UInt64($1)) &* 1099511628211 }
    return String(format: "%016llx", value)
}

struct StudioRoster: Decodable, Sendable {
    struct Device: Codable, Identifiable, Equatable, Sendable {
        let deviceId: String
        let deviceName: String
        let platform: String
        let imUserId: String
        let expires: Int64
        var transport: String? = nil
        var grantId: String? = nil
        var id: String { deviceId }
        func sameInstallation(_ other: Device) -> Bool {
            id == other.id && imUserId == other.imUserId
        }
        // 展示名称和到期时间可更新，授权身份不可更换。
        func sameAuthorization(_ other: Device) -> Bool {
            sameInstallation(other) && grantId == other.grantId && transport == other.transport
        }
        // 本地目录永远不授予收发能力，连未过期的授权也要等服务器确认。
        var offline: Self {
            Self(deviceId: deviceId, deviceName: deviceName, platform: platform, imUserId: imUserId, expires: 0)
        }
        var avatarPlatform: String {
            let value = platform.lowercased()
            return value == "macos" ? "mac" : value
        }
        var active: Bool { expires > Int64(Date().timeIntervalSince1970 * 1000) }
    }
    let appId: String
    let ownerId: String
    let human: String
    var devices: [Device]
    let mock: Bool?
    var deliveryVersion: Int? = nil
}

// 这是最后发布的会话目录，没有登录凭据，不能据此直接向工作站发送命令。
struct StudioDirectory: Decodable, Sendable {
    struct Entry: Decodable, Sendable {
        let deviceId, imUserId, deviceName, platform: String
        let revision: Int64
        let titles: [String:String]
        var agents: [String:String]? = nil
    }
    struct Update: Decodable, Sendable {
        let ownerId: String
        let entry: Entry
    }
    let ownerId: String
    let studios: [Entry]
}

// Account-only history. These projections never enter Saved, the task index,
// or the live roster. Only published tools can bind a read under a current grant.
struct StudioHistory: Decodable, Sendable {
    struct Source: Decodable, Equatable, Sendable {
        let deviceId, imUserId, grantId, deviceName, platform: String
        let persistent: Bool
    }
    struct Row: Decodable, Sendable {
        let deviceId, imUserId, grantId, session, turnId, itemId, text: String
        let position, seq, created, expires: Int64
        var kind: String?
        var attachment: StudioAttachment?
        var fileId: String?
        var detail: StudioCommandDetail?
        // A standalone share can be a file or image. Its authenticated
        // attachment identity is independent of any earlier fileChange.
        var standaloneAttachment: Bool {
            kind == "attachment" && turnId == itemId && attachment != nil && fileId != nil
        }
    }
    let ownerId, human: String
    let sources: [Source]
    let rows: [Row]
    let next, now: Int64
    let more: Bool
}

// Private command snapshots are keyed by the original grant and input.
// A late reply must not be written into a replacement login or turn.
struct StudioCommandTarget: Hashable, Sendable {
    let device, grant, session, turn, item: String
}
struct StudioCommandDetail: Codable, Sendable {
    let ok: Bool
    let device, grant, session, turn, item: String
    // The adapter enforces mutually exclusive file and command payloads.
    var command: String?
    var output: String?
    var content: String?
    let truncated: Bool
    func card(_ summary: String, for key: StudioCommandTarget) -> String? {
        let encoder = JSONEncoder()
        encoder.outputFormatting = .withoutEscapingSlashes
        guard ok, target == key, let data = try? encoder.encode(self),
              let raw = mai_studio_command_card(summary,key.device,key.grant,key.session,key.turn,key.item,
                                                String(decoding:data,as:UTF8.self)) else { return nil }
        defer { mai_studio_merge_free(raw) }
        return String(cString:raw)
    }
    var target: StudioCommandTarget {
        .init(device: device, grant: grant, session: session, turn: turn, item: item)
    }
}

@MainActor
final class StudioInbox: ObservableObject {
    typealias Address = StudioSessionFrame.Address
    // The workstation adapter owns fragment validation, ordering and deduplication. The
    // inbox persists that state with its authenticated input, including
    // parts which have arrived before a connection or process restart.
    struct Commentary: Codable, Sendable {
        let itemId: String
        let seq: Int
        let pieces: [String?]?
        let text: String?
        // Optional for old archives. Only validated display summaries.
        let toolCard: String?
    }
    struct CommentaryChange: Decodable {
        let entries: [Commentary]
        let completed: String
    }
    struct Stamp: Codable {
        var id = UUID()
        var date = Date()
    }
    struct Turn: Identifiable, Codable {
        var localID = UUID()
        var date = Date()
        var replyID = UUID()
        var replyDate: Date?
        let id: String
        let input: String
        var status = "发送中"
        // Server acceptance finishes submission. Workstation events only advance
        // execution and may arrive before the original HTTP request completes.
        static let sent = "已发送"
        var needsAcceptance: Bool { status == "发送中" || canRetry }

        mutating func restoreSubmission() {
            switch status {
            case "已发送，等待回执", "已排队，等待 MaiStudio 登录": status = Self.sent
            case "发送中": status = queuedUntil == nil ? "未确认送达" : Self.sent
            default: break
            }
        }

        // A failed task is a delivered input. Only a local, unconfirmed
        // submission with no evidence of remote execution may be retried.
        var canRetry: Bool {
            status == "未确认送达" && queuedUntil == nil && !standalone && archived != true && response == nil &&
                commentary?.isEmpty != false && attachments.isEmpty && phaseStarted == nil
        }
        var response: String?
        var longResultID: String?
        // Restore the success status from older journals as well. A failure
        // or a user's own message with these words must remain visible.
        static let joinedReceipt = String(cString: mai_studio_joined_receipt())
        var visibleResponse: String? {
            if status == "已完成", response == Self.joinedReceipt { return nil }
            guard let longResultID else { return response }
            return stamps?[longResultID] == nil ? "正在接收长答复…" : nil
        }
        // Optional fields allow pre-commentary inbox archives to load.
        var commentary: [Commentary]?
        var stamps: [String:Stamp]?
        var publicReplies: [(UUID,String,Date)] {
            let items = (commentary ?? []).compactMap { item -> (UUID,String,Date)? in
                guard let text = item.text, let stamp = stamps?[item.itemId] else { return nil }
                return (stamp.id,text,stamp.date)
            }
            // Reorder late fragments only within their own request. The
            // final answer stays last even when its frame arrived first.
            let dates = items.map { min($0.2, replyDate ?? $0.2) }.sorted()
            return zip(items,dates).map { ($0.0.0,$0.0.1,$0.1) }
        }
        // Only this projection carries private fields. Keep the wire step
        // unchanged for replay detection and never put output in the preview.
        var receivedCards: [String:String]?
        var toolCards: [UUID:String] {
            var cards: [UUID:String] = [:]
            for item in commentary ?? [] {
                if let card = item.toolCard, let stamp = stamps?[item.itemId] { cards[stamp.id] = receivedCards?[item.itemId] ?? card }
            }
            return cards
        }
        mutating func mergeCommentary(_ event: String, from address: Address) -> Bool? {
            guard let saved = try? JSONEncoder().encode(commentary ?? []),
                  let raw = String(decoding:saved,as:UTF8.self).withCString({ mai_studio_merge(address.device + "/" + address.session,address.session,id,$0,event) })
            else { return nil }
            defer { mai_studio_merge_free(raw) }
            guard let update = try? JSONDecoder().decode(CommentaryChange.self,from:Data(String(cString:raw).utf8))
            else { return nil }
            commentary = update.entries
            if update.completed.isEmpty { return false }
            if stamps == nil { stamps = [:] }
            stamps?[update.completed] = Stamp()
            return true
        }
        var upload: StudioFile?
        var attachments: [SharedFile] = []
        var standalone = false
        // 旧授权的正文可读，但新授权的回执、附件不能关联旧输入。
        var archived: Bool?
        // 只有明确由服务端接收的离线输入可以等待下一次授权。
        var queuedUntil: Int64?
        var phaseStarted: Date?
        var usingTool: Bool?
        // replyTo identifies an input. The progress payload's turnId identifies
        // a single execution, including the inputs that steered it.
        var executionID: String?
        mutating func activity(_ status: String, tool: Bool = false, execution: String? = nil) {
            if let execution, StudioSessionFrame.validID(execution) { executionID = execution }
            if phaseStarted == nil || self.status != status || (usingTool ?? false) != tool { phaseStarted = Date() }
            self.status = status
            usingTool = tool
        }
    }
    // Use one room's merged view. A final for any member ends that run's
    // animation, even when the other per-input receipts arrive much later.
    // Never synthesize replies, change delivery status or retire an unrelated job.
    static func pendingTurns(in turns: [Turn]) -> [Turn] {
        let live = turns.filter { !$0.standalone && $0.archived != true }
        let finished = Set(live.compactMap { $0.response == nil ? nil : $0.executionID })
        return live.filter { turn in
            guard turn.response == nil else { return false }
            if let id = turn.executionID, finished.contains(id) { return false }
            return turn.phaseStarted != nil
        }
    }

    typealias Download = @Sendable (URL, @escaping @Sendable (Bool) -> Void) -> Void
    struct SharedFile: Identifiable, Codable {
        // Signed URLs and the SDK callback are scoped to this login, never serialized.
        enum CodingKeys: CodingKey { case localID, date, id, text, info, file, error }
        var localID = UUID()
        var date = Date()
        let id: String
        let text: String
        let info: StudioAttachment
        var file: StudioFile?
        var retry: Download?
        var error: String?
    }
    // This cache belongs to the login's read-only projection, never the
    // live inbox. StudioFile deletes its temporary folder on release.
    @Published private var historyFiles: [String:StudioFile] = [:] {
        didSet { invalidateProjection() }
    }
    // Validate once at receipt. Rebuilding a SwiftUI timeline must not
    // repeatedly encode and parse every archived source file on the main actor.
    fileprivate struct HistoryEntry: Sendable {
        let row: StudioHistory.Row
        let uuid = UUID()
        let tool: Commentary?
        var card: String?
    }
    private var historyRows: [String:HistoryEntry] = [:]
    // Empty polls and a live progress tick must not rescan every archived room.
    private var historyKeys: [Address: [String]] = [:]
    private var fileKeys = Set<String>()
    private var earliestExpiry = Int64.max

    private func indexHistory(_ key: String, _ row: StudioHistory.Row) {
        historyKeys[Address(device: row.deviceId, session: row.session), default: []].append(key)
        if row.fileId != nil { fileKeys.insert(key) }
        earliestExpiry = min(earliestExpiry, row.expires)
    }

    private func rebuildHistoryIndex() {
        historyKeys.removeAll()
        fileKeys.removeAll()
        earliestExpiry = .max
        for (key, entry) in historyRows { indexHistory(key, entry.row) }
    }
    // Store only the hashed item identity and its original expiry. Receipts
    // may arrive out of order, so a global read cursor would lose late replies.
    private var readHistory: [String:Int64] = [:]
    private var readHistoryURL: URL? {
        guard !owner.isEmpty, !human.isEmpty else { return nil }
        return storageRoot?.appendingPathComponent("read-" + key([owner,human]) + ".json")
    }
    private func saveReadHistory() {
        guard let file = readHistoryURL else { return }
        let snapshot = readHistory
        schedule(file, failure: "工作站已读状态未保存。") {
            try FileManager.default.createDirectory(at:file.deletingLastPathComponent(),withIntermediateDirectories:true)
            try JSONEncoder().encode(snapshot).write(to:file,options:.atomic)
        }
    }

    // The live journal, unread reconciliation and attachment lookup use the
    // same identity. Older standalone shares only have a stable attachment ID.
    private struct TurnIndex {
        var turns = [Address:[String:Int]]()
        var shares = [Address:[String:Int]]()

        mutating func add(_ turn: Turn, at address: Address, offset: Int) {
            turns[address,default:[:]][turn.id] = offset
            if turn.standalone {
                for file in turn.attachments { shares[address,default:[:]][file.id] = offset }
            }
        }

        func offset(_ row: StudioHistory.Row, at address: Address) -> Int? {
            row.standaloneAttachment ? shares[address]?[row.itemId] : turns[address]?[row.turnId]
        }
    }

    private var liveIndex: TurnIndex?
    private func indexedTurns() -> TurnIndex {
        if let liveIndex { return liveIndex }
        var index = TurnIndex()
        for (address, rows) in turns {
            for (offset, turn) in rows.enumerated() { index.add(turn, at:address, offset:offset) }
        }
        liveIndex = index
        return index
    }

    // Keep item IDs grouped by turn. A desktop reply may arrive in several
    // paragraphs and the same turn can later appear in the live journal.
    // Only a grant change or expiry needs to revisit every history item.
    private var pendingHistory: [Address:[String:[String]]] = [:]
    private var mailUnread: [Address:Int] = [:]

    private func updateHistoryUnread(now: Int64? = nil, inserted: [String]? = nil) {
        var changed = false
        if inserted == nil {
            pendingHistory.removeAll(keepingCapacity: true)
            if let now {
                let count = readHistory.count
                readHistory = readHistory.filter { $0.value > now }
                changed = count != readHistory.count
            }
        }
        for id in inserted ?? Array(historyRows.keys) where readHistory[id] == nil {
            guard let row = historyRows[id]?.row, row.kind != "input" else { continue }
            if row.kind == "result", row.text == Turn.joinedReceipt { continue }
            if let peer = devices.first(where: { $0.id == row.deviceId }),
               peer.imUserId != row.imUserId || (peer.active && peer.grantId != row.grantId) { continue }
            let address = Address(device:row.deviceId,session:row.session)
            if address == visible || (row.kind != nil && indexedTurns().offset(row, at:address) != nil) {
                readHistory[id] = row.expires
                changed = true
            } else {
                pendingHistory[address,default:[:]][row.turnId,default:[]].append(id)
            }
        }
        if changed { saveReadHistory() }
        publishUnread()
    }

    // Reconcile just this live input (or standalone share). Desktop-only
    // messages never share a live identity, even if their IDs happen to match.
    private func reconcileHistory(_ address: Address, turn: String, share: Bool = false) {
        guard let ids = pendingHistory[address]?[turn] else { return }
        let remaining = ids.filter { id in
            guard let row = historyRows[id]?.row, row.kind != nil,
                  row.standaloneAttachment == share else { return true }
            readHistory[id] = row.expires
            return false
        }
        guard remaining.count != ids.count else { return }
        pendingHistory[address]?[turn] = remaining.isEmpty ? nil : remaining
        if pendingHistory[address]?.isEmpty == true { pendingHistory[address] = nil }
        saveReadHistory()
    }

    private func receivedUnread(_ address: Address, turn: String, share: Bool = false) {
        reconcileHistory(address, turn: turn, share: share)
        mailUnread[address, default: 0] += 1
        publishUnread()
    }

    private func publishUnread() {
        let merged = mailUnread.merging(pendingHistory.mapValues(\.count),uniquingKeysWith:+)
        if merged != unread { unread = merged }
    }

    @Published private(set) var sources: [String:StudioHistory.Source] = [:]
    // A cold start always rebuilds from zero. After the first ordinary page,
    // alternate with pages near the previous end so a large backlog in other
    // rooms cannot hide today's desktop replies. This hint is never an ACK.
    private(set) var historyCursor: Int64 = 0
    private var recentCursor: Int64?
    private var preferRecent = false
    var nextHistoryCursor: Int64 {
        if preferRecent, let recentCursor { return recentCursor }
        return historyCursor
    }

    private var historyHintURL: URL? {
        guard !owner.isEmpty, !human.isEmpty else { return nil }
        return storageRoot?.appendingPathComponent("recent-" + key([owner,human]) + ".json")
    }

    // Keep only a server-issued page boundary. Re-fetch the last page too,
    // even if the newest desktop answer arrived before the previous exit.
    private func rememberHistoryPage(_ after: Int64) {
        guard after > 0, let file = historyHintURL else { return }
        Self.disk.async {
            // A missing hint just means normal forward paging on next login.
            try? FileManager.default.createDirectory(at:file.deletingLastPathComponent(),withIntermediateDirectories:true)
            try? Data(String(after).utf8).write(to:file, options:.atomic)
        }
    }

    func abandonRecentPage() {
        recentCursor = nil
        preferRecent = false
    }
    var revokeLogin: (@MainActor (StudioHistory.Source) async throws -> Void)?

    func clearPublicHistory() {
        historyRows = [:]
        rebuildHistoryIndex()
        historyFiles = [:]
        pendingHistory = [:]
        publishUnread()
        historyCursor = 0
        abandonRecentPage()
        sources = [:]
    }

    // History and live receipts share the native step validator. A desktop
    // UUID without an input can only publish a file, never an arbitrary tool.
    private nonisolated static func publishedTool(_ row: StudioHistory.Row) -> Commentary? {
        var tool = Turn(id:row.turnId,input:"")
        guard row.kind == "tool", row.attachment == nil, row.fileId == nil,
              tool.mergeCommentary(row.text,from:.init(device:row.deviceId,session:row.session)) == true,
              let entry = tool.commentary?.first, entry.itemId == row.itemId,
              entry.seq == row.seq, entry.toolCard != nil else { return nil }
        return entry
    }

    // Parse and validate immutable records on the polling worker. No UI,
    // mutable journal or credentials are captured by this stage.
    struct PreparedHistory: Sendable {
        let page: StudioHistory
        let sources: [String:StudioHistory.Source]
        fileprivate let entries: [(String,HistoryEntry)]
    }

    nonisolated static func prepareHistory(_ page: StudioHistory) throws -> PreparedHistory {
        guard Set(page.sources.map(\.deviceId)).count == page.sources.count,
              Set(page.sources.map(\.imUserId)).count == page.sources.count
        else { throw StudioSessionFrame.InvalidFrame() }
        var fresh = [String:StudioHistory.Source]()
        for source in page.sources {
            guard [source.deviceId, source.imUserId, source.grantId].allSatisfy(StudioSessionFrame.validID),
                  source.imUserId != page.human else { throw StudioSessionFrame.InvalidFrame() }
            fresh[source.deviceId] = source
        }
        var entries = [(String,HistoryEntry)]()
        for row in page.rows where row.expires > page.now && StudioSessionFrame.validID(row.turnId) &&
            StudioSessionFrame.validID(row.itemId) && (row.kind == nil ? row.turnId.hasPrefix("desktop-") :
                (row.kind == "tool" || (!row.turnId.hasPrefix("desktop-") && ["input","message","result","error","attachment"].contains(row.kind ?? "")))) &&
            StudioSessionFrame.validID(row.session) && row.session != "catalog" && (!row.text.isEmpty || (row.kind == "input" && row.attachment != nil && row.fileId != nil)) &&
            fresh[row.deviceId]?.grantId == row.grantId && fresh[row.deviceId]?.imUserId == row.imUserId {
            try Task.checkCancellation()
            if let attachment = row.attachment {
                guard let file = row.fileId, StudioSessionFrame.validID(file),
                      (try? attachment.validate()) != nil else { continue }
            }
            let tool = publishedTool(row)
            if row.kind == "tool" && tool == nil { continue }
            let id = historyKey([row.deviceId,row.grantId,row.session,row.turnId,row.itemId])
            let target = StudioCommandTarget(device:row.deviceId,grant:row.grantId,session:row.session,
                                             turn:row.turnId,item:row.itemId)
            let card = tool?.toolCard.flatMap { row.detail?.card($0,for:target) }
            var summary = row
            summary.detail = nil
            entries.append((id,HistoryEntry(row:summary,tool:tool,card:card)))
        }
        return PreparedHistory(page: page, sources: fresh, entries: entries)
    }

    // Fixtures exercise the same preparation and commit as network delivery.
    func acceptHistory(_ page: StudioHistory, after: Int64) throws {
        try applyHistory(Self.prepareHistory(page), after: after)
    }

    // Account, generation and cursor can change while parsing a page.
    func applyHistory(_ prepared: PreparedHistory, after: Int64) throws {
        let page = prepared.page
        let fresh = prepared.sources
        let recent = after != historyCursor
        guard !owner.isEmpty, page.ownerId == owner, page.human == human,
              (!recent || after == nextHistoryCursor), page.next >= after, !page.more || page.next > after
        else { throw StudioSessionFrame.InvalidFrame() }
        let before = historyRows.count
        var changed = Set<Address>()
        let pruning = sources != fresh || earliestExpiry <= page.now
        if pruning {
            historyRows = historyRows.filter { _, pair in
                let r = pair.row
                return r.expires > page.now && fresh[r.deviceId]?.grantId == r.grantId &&
                    fresh[r.deviceId]?.imUserId == r.imUserId
            }
            rebuildHistoryIndex()
        }
        // Count rows excluded by validation separately from idempotent replays.
        var inserted = [String]()
        let accepted = prepared.entries.count
        var confirmed = [Address:Set<Int>]()
        for (id,entry) in prepared.entries {
            let row = entry.row
            // Persist only submission evidence, never public history contents.
            // Stage offsets until the page is validated to keep the index reusable.
            if row.kind == "input" {
                let room = Address(device:row.deviceId, session:row.session)
                if let offset = indexedTurns().offset(row, at:room), let turn = turns[room]?[offset],
                   turn.archived != true, !turn.standalone, turn.needsAcceptance,
                   devices.contains(where: { $0.id == row.deviceId && $0.imUserId == row.imUserId }),
                   authorizations[row.deviceId] == key(["maiim", row.grantId]) {
                    confirmed[room, default:[]].insert(offset)
                }
            }
            if let old = historyRows[id] {
                // A later page may fill a missing detail without replacing
                // the published summary or changing its disclosure identity.
                if let card = entry.card, old.card == nil, old.tool?.toolCard == entry.tool?.toolCard {
                    historyRows[id]?.card = card
                    changed.insert(Address(device: row.deviceId, session: row.session))
                }
            } else {
                historyRows[id] = entry
                indexHistory(id, row)
                inserted.append(id)
                changed.insert(Address(device: row.deviceId, session: row.session))
                // Keep detailed traces on ordinary pages without logging
                // thousands of per-row events during one foreground update.
                if page.rows.count <= 32 {
                    studioLog.notice("history_insert group=\(studioTag(row.turnId), privacy: .public) seq=\(row.seq)")
                }
            }
        }
        for (room, offsets) in confirmed {
            guard var rows = turns[room] else { continue }
            for offset in offsets { rows[offset].status = Turn.sent }
            turns[room] = rows
        }
        for device in Set(confirmed.keys.map(\.device)) { save(device) }
        if pruning && !historyFiles.isEmpty {
            let retained = Set(fileKeys.compactMap { historyRows[$0]?.row.fileId })
            if !historyFiles.keys.allSatisfy(retained.contains) {
                historyFiles = historyFiles.filter { retained.contains($0.key) }
            }
        }
        if accepted < page.rows.count {
            studioLog.notice("history_filtered count=\(page.rows.count - accepted)")
        }
        if recent {
            // The next ordinary request must still start at the unvisited gap.
            recentCursor = page.more ? page.next : nil
            preferRecent = false
        } else {
            historyCursor = page.next
            if !page.more || (recentCursor ?? 0) <= page.next { abandonRecentPage() }
            else { preferRecent = true }
            if !page.more && page.next > after { rememberHistoryPage(after) }
        }
        // A preview page can repeat already received rows. Do not make the
        // timeline rebuild when neither the records nor authorization changed.
        if before != historyRows.count || sources != fresh || !changed.isEmpty || after == 0 {
            if pruning {
                invalidateProjection()
            } else {
                for room in changed {
                    invalidateRoom(room)
                    projectedSessions[room.device] = nil
                }
            }
            sources = fresh
            updateHistoryUnread(now:page.now, inserted: pruning || after == 0 ? nil : inserted)
        }
        // Older servers omit snapshots. Limit fallback reads to recent
        // arrivals instead of queuing the entire backlog during catch-up.
        if !page.more && readCommand != nil {
            for id in inserted.suffix(20) {
                guard let entry = historyRows[id], entry.card == nil, let tool = entry.tool else { continue }
                let row = entry.row
                receiveTool(tool,turn:row.turnId,address:Address(device:row.deviceId,session:row.session),
                            historyGrant:row.grantId)
            }
        }
    }

    // Offline directory entries are display-only, including when the
    // workstation never published a catalog before disconnecting.
    var displayDevices: [StudioRoster.Device] {
        devices + sources.values.compactMap { source in
            guard !devices.contains(where: { $0.id == source.deviceId || $0.imUserId == source.imUserId }),
                  source.persistent || historyRows.values.contains(where: { $0.row.deviceId == source.deviceId })
            else { return nil }
            return StudioRoster.Device(deviceId: source.deviceId, deviceName: source.deviceName,
                platform: source.platform, imUserId: source.imUserId, expires: 0)
        }
    }

    // A failed object must not block text, later pages or source revocation.
    func missingHistoryFiles() -> [(String,StudioAttachment)] {
        fileKeys.compactMap { key in
            guard let row = historyRows[key]?.row else { return nil }
            guard let id = row.fileId, let info = row.attachment, historyFiles[id] == nil else { return nil }
            let address = Address(device:row.deviceId, session:row.session)
            if let offset = indexedTurns().offset(row, at:address), let turn = turns[address]?[offset] {
                if row.kind == "input" && turn.upload != nil { return nil }
                if turn.attachments.contains(where: { $0.id == row.itemId && $0.file != nil }) { return nil }
            }
            return (id,info)
        }
    }

    func acceptHistoryFile(_ file: StudioFile, id: String) {
        guard historyRows.values.contains(where: { $0.row.fileId == id && $0.row.attachment == file.info }) else { return }
        historyFiles[id] = file
    }

    // One immutable presentation for each inbox revision. Draft edits,
    // scrolling and badge updates never need to merge the journal again.
    // Check time-based grant expiry even if no roster notification arrives.
    private var projectedTurns: [Address:[Turn]]?
    private var changedRooms = Set<Address>()
    // Tokenize only rooms opened by a detail view. Use the projection's
    // existing invalidations, including activity-only edits and grant changes.
    // Never compare or retain a second copy of the message arrays for SwiftUI.
    private var roomTokens: [Address: UInt64] = [:]
    private var nextRoomToken: UInt64 = 0

    struct RoomRevision: Equatable {
        let token: UInt64
        let device: StudioRoster.Device?
        let online: Bool
        let source: StudioHistory.Source?
        let title: String?
        let serverDirectory: Bool
        let storageError: String?
    }

    func roomRevision(at address: Address) -> RoomRevision {
        checkExpiry()
        let token: UInt64
        if let cached = roomTokens[address] {
            token = cached
        } else {
            nextRoomToken &+= 1
            token = nextRoomToken
            roomTokens[address] = token
        }
        let device = devices.first { $0.id == address.device }
        return RoomRevision(token: token, device: device, online: device?.active == true,
                            source: sources[address.device], title: sessions[address.device]?[address.session],
                            serverDirectory: hasServerDirectory(address.device), storageError: storageError)
    }

    private func invalidateRoom(_ room: Address) {
        roomTokens[room] = nil
        changedRooms.insert(room)
        projectedLines[room] = nil
        projectedPending[room] = nil
    }
    private var projectedSessions: [String:[String:String]] = [:]
    private var projectedLines: [Address:[Line]] = [:]
    private var projectedPending: [Address:[Turn]] = [:]
    private var activeDevices = Set<String>()
    private func invalidateProjection() {
        roomTokens.removeAll()
        projectedTurns = nil
        changedRooms.removeAll()
        projectedSessions.removeAll()
        projectedLines.removeAll()
        projectedPending.removeAll()
    }
    private func checkExpiry() {
        let active = Set(devices.lazy.filter(\.active).map(\.id))
        if active != activeDevices {
            activeDevices = active
            invalidateProjection()
        }
    }

    var displayTurns: [Address:[Turn]] {
        checkExpiry()
        if changedRooms.isEmpty, let projectedTurns { return projectedTurns }
        let rooms = projectedTurns == nil ? Set(turns.keys).union(historyKeys.keys) : changedRooms
        changedRooms.removeAll()
        var result = turns.filter { rooms.contains($0.key) }
        // Keep archived additions out of the live index; unchanged rooms retain
        // their sorted arrays and row IDs through progress in other sessions.
        var indexByTurn = indexedTurns()
        let records = rooms.flatMap { historyKeys[$0] ?? [] }.compactMap { historyRows[$0] }
        let sorted = records.sorted { left, right in
            (left.row.position,left.row.seq) < (right.row.position,right.row.seq)
        }
        for record in sorted {
            let (row,uuid) = (record.row,record.uuid)
            let device = devices.first { $0.id == row.deviceId }
            if let device, device.imUserId != row.imUserId || (device.active && device.grantId != row.grantId) { continue }
            let address = Address(device: row.deviceId, session: row.session)
            let date = Date(timeIntervalSince1970: Double(row.created)/1000)
            let file = row.fileId.flatMap { historyFiles[$0] }
            let index = indexByTurn.offset(row, at:address)
            if let index {
                merge(&result[address]![index], record, device, date, file)
                continue
            }
            var turn: Turn
            if row.standaloneAttachment {
                turn = Turn(localID:uuid, date:date, id:row.turnId, input:"", status:"电脑分享",
                            standalone:true, archived:true)
            } else if row.kind == "tool" && row.turnId.hasPrefix("desktop-") {
                turn = Turn(localID:uuid,date:date,id:row.turnId,input:"",status:"",standalone:true,archived:true)
            } else if row.kind == nil || row.kind == "input" {
                let input: String
                if row.kind == nil { input = "" }
                else if let info = row.attachment, file == nil { input = "[附件] " + info.name }
                else { input = row.text }
                turn = Turn(localID:uuid, date:date, id:row.turnId, input:input, status:"",
                            upload:file, standalone:row.kind == nil, archived:true)
            } else { continue }
            merge(&turn, record, device, date, file)
            let offset = result[address]?.count ?? 0
            indexByTurn.add(turn, at:address, offset:offset)
            result[address,default:[]].append(turn)
        }

        // A long tool run can span hundreds of pages. Mutate the displayed
        // copy in place and order its steps once, never the live inbox.
        func merge(_ turn: inout Turn, _ record: HistoryEntry,
                   _ device: StudioRoster.Device?, _ date: Date, _ file: StudioFile?) {
            let (row,uuid) = (record.row,record.uuid)
            switch row.kind {
            case "input":
                // A server-side history entry settles a lost transport acknowledgement.
                if turn.needsAcceptance { turn.status = Turn.sent }
                if turn.upload == nil { turn.upload = file }
            case "attachment":
                if let index = turn.attachments.firstIndex(where: { $0.id == row.itemId }) {
                    if turn.attachments[index].file == nil, let file, turn.attachments[index].info == file.info {
                        turn.attachments[index].file = file
                        turn.attachments[index].error = nil
                    }
                } else if let info = row.attachment {
                    turn.attachments.append(SharedFile(localID:uuid, date:date, id:row.itemId, text:row.text, info:info, file:file))
                }
            case "result", "error":
                if turn.response == nil {
                    turn.replyID = uuid
                    turn.response = row.text
                    if row.kind == "result", row.text == Turn.joinedReceipt { turn.status = "已完成" }
                    turn.replyDate = max(turn.date,date)
                }
            default:
                let stamped = turn.stamps?[row.itemId] != nil
                if row.kind == "tool" {
                    guard let entry = record.tool, let summary = entry.toolCard else { return }
                    if stamped {
                        guard turn.commentary?.contains(where: { $0.itemId == row.itemId && $0.toolCard == summary }) == true,
                              turn.receivedCards?[row.itemId] == nil else { return }
                    } else {
                        if turn.commentary == nil { turn.commentary = [] }
                        turn.commentary?.append(entry)
                    }
                    if device?.active == true, device?.grantId == row.grantId, let card = record.card {
                        if turn.receivedCards == nil { turn.receivedCards = [:] }
                        turn.receivedCards?[row.itemId] = card
                    }
                    if stamped { return }
                } else {
                    if stamped { return }
                    if turn.commentary == nil { turn.commentary = [] }
                    // Archived steps already have unique item IDs. Only the
                    // live journal can have an unfinished fragment to replace.
                    if turn.archived != true && turn.commentary?.contains(where: { $0.itemId == row.itemId }) == true {
                        turn.commentary?.removeAll { $0.itemId == row.itemId }
                    }
                    turn.commentary?.append(Commentary(itemId:row.itemId,seq:Int(row.seq),pieces:nil,text:row.text,toolCard:nil))
                }
                if turn.stamps == nil { turn.stamps = [:] }
                turn.stamps?[row.itemId] = Stamp(id:uuid,date:max(date,turn.date))
            }
        }
        let projection = result.mapValues { rows in
            // History dates have millisecond precision while local taps are
            // submillisecond. A final cannot precede an input it resolved.
            // Apply the bound only to this projection, never to stored dates.
            var ordered = rows.sorted { $0.date < $1.date }
            var lastInput: [String: Date] = [:]
            for index in ordered.indices.reversed() {
                ordered[index].commentary?.sort { $0.seq < $1.seq }
                let turn = ordered[index]
                guard !turn.standalone, turn.archived != true, let job = turn.executionID else { continue }
                if let last = lastInput[job], let date = turn.replyDate, date < last {
                    ordered[index].replyDate = last
                } else if lastInput[job] == nil {
                    lastInput[job] = turn.date
                }
            }
            return ordered
        }
        if projectedTurns == nil { projectedTurns = projection }
        else { for room in rooms { projectedTurns?[room] = projection[room] } }
        return projectedTurns ?? [:]
    }

    // Keep file references and canonical tool JSON lazy. The list needs
    // only the last label; only a visible page decodes actual tool cards.
    struct Line {
        let id: UUID
        let date: Date
        let text: String
        var outgoing = false
        var deliveryFailed = false
        var file: StudioFile?
        var pending: StudioAttachment?
        var card: String?
        var preview: String {
            guard let info = file?.info ?? pending else { return text }
            if file?.voiceDuration != nil { return "[语音]" }
            return info.kind == "image" ? "[图片]" : "[文件] " + info.name
        }
    }

    // Draft changes can redraw the composer many times during one turn.
    // Reconcile its progress against recovered replies once per revision.
    func pending(at address: Address) -> [Turn] {
        checkExpiry()
        if let cached = projectedPending[address] { return cached }
        let pending = Self.pendingTurns(in: displayTurns[address] ?? [])
        projectedPending[address] = pending
        return pending
    }

    func lines(at address: Address) -> [Line] {
        checkExpiry()
        if let cached = projectedLines[address] { return cached }
        var lines = [Line]()
        for turn in displayTurns[address] ?? [] {
            if !turn.standalone {
                lines.append(Line(id: turn.localID, date: turn.date, text: turn.input, outgoing: true,
                                  deliveryFailed: turn.canRetry, file: turn.upload))
            }
            for item in turn.attachments {
                let suffix = item.file == nil ? "\n" + (item.error ?? "正在下载 " + item.info.name) : ""
                lines.append(Line(id:item.localID,date:item.date,text:item.text + suffix,file:item.file,pending:item.info))
            }
            let cards = turn.toolCards
            for (id,text,date) in turn.publicReplies {
                lines.append(Line(id:id,date:date,text:text,card:cards[id]))
            }
            if let reply = turn.visibleResponse {
                lines.append(Line(id:turn.replyID,date:turn.replyDate ?? turn.date,text:reply))
            }
        }
        lines.sort { $0.date != $1.date ? $0.date < $1.date : $0.outgoing && !$1.outgoing }
        projectedLines[address] = lines
        return lines
    }

    func displaySessions(_ device: String) -> [String:String] {
        checkExpiry()
        if let cached = projectedSessions[device] { return cached }
        var titles = sessions[device] ?? [:]
        let peer = devices.first { $0.id == device }
        for row in historyRows.values.lazy.map(\.row) where row.deviceId == device && titles[row.session] == nil {
            if let peer, peer.imUserId != row.imUserId || (peer.active && peer.grantId != row.grantId) { continue }
            titles[row.session] = ""
        }
        projectedSessions[device] = titles
        return titles
    }

    private struct Catalog {
        let id: String
        var entries: [String: String] = [:]
        var agents: [String: String] = [:]
    }
    private(set) var devices: [StudioRoster.Device] = []

    // Renewals arrive even when editing an unrelated IM or Creator draft.
    // Keep the authoritative expiry but do not republish an unchanged roster
    // or rescan every unread turn. Grant and online transitions still refresh.
    @discardableResult
    private func replaceDevices(_ updated: [StudioRoster.Device]) -> Bool {
        guard devices != updated else { return false }
        let unchanged = devices.elementsEqual(updated) { old, next in
            old.sameAuthorization(next) && old.deviceName == next.deviceName &&
                old.platform == next.platform && old.active == next.active
        }
        if !unchanged {
            objectWillChange.send()
            if !devices.elementsEqual(updated, by: { $0.sameAuthorization($1) }) {
                invalidateProjection()
            }
        }
        devices = updated
        return !unchanged
    }

    // Display-only, replaced with each complete catalog. Session IDs are local
    // to a device. Never guess a provider from the name or from another room.
    enum Agent: String { case codex, antigravity }
    private var sessionAgents: [String:[String:String]] = [:]
    func agent(at address: Address) -> Agent? {
        sessionAgents[address.device]?[address.session].flatMap { Agent(rawValue: $0) }
    }

    @Published private(set) var sessions: [String: [String: String]] = [:] {
        didSet { projectedSessions.removeAll() }
    }
    @Published private(set) var turns: [Address: [Turn]] = [:] {
        didSet {
            liveIndex = nil
            // A shared array buffer proves that no turn in this room changed.
            // A different buffer is a conservative cache miss, never a deep comparison.
            for (room, rows) in turns where oldValue[room]?.isTriviallyIdentical(to: rows) != true {
                invalidateRoom(room)
            }
            for room in oldValue.keys where turns[room] == nil { invalidateRoom(room) }
        }
    }
    @Published private(set) var unread: [Address: Int] = [:]
    @Published private(set) var errors: [String: String] = [:]
    @Published private var catalogs: [String: Catalog] = [:]
    private var visible: Address?
    private var seen: [Address: Set<String>] = [:]
    private var generation = UUID()
    private var human = ""
    var send: (@MainActor (String, String, Data) async throws -> Void)?

    // prepareRoom may create provisional titles before the next full snapshot.
    // Only a committed directory (including empty rooms) changes the avatar.
    private var directoryCounts: [String:Int] = [:]
    private var directoryVersions: [String:Int64] = [:]
    private var titleRefresh: Task<Void,Never>?
    var enqueue: (@MainActor (String, String, StudioSessionFrame, StudioFile?) async throws -> Int64)?
    var refreshDirectory: (@MainActor () async throws -> Void)?
    var sendFile: (@MainActor (String, String, Data, StudioFile) async throws -> Void)?

    struct Draft: Codable {
        var text = ""
        var file: StudioFile?
    }
    private struct Saved: Codable, Sendable {
        var authorization: String?
        var titles: [String:String]
        var agents: [String:String]? = nil
        var directoryCount: Int?
        var turns: [Address:[Turn]]
        var unread: [Address:Int]
        var seen: [Address:Set<String>]
        var drafts: [Address:Draft]
    }
    private var drafts: [Address:Draft] = [:]
    private let storageRoot: URL?
    private var owner = ""
    @Published private(set) var storageError: String?

    init(storageRoot: URL? = nil) { self.storageRoot = storageRoot }

    static var localStorage: URL? {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first?
            .appendingPathComponent("Studio", isDirectory: true)
    }

    private var authorizations: [String:String] = [:]

    private func key(_ fields: [String]) -> String { Self.historyKey(fields) }

    private nonisolated static func historyKey(_ fields: [String]) -> String {
        SHA256.hash(data: Data(fields.joined(separator: "\u{0}").utf8))
            .map { String(format: "%02x", $0) }.joined()
    }

    private var indexURL: URL? {
        storageRoot?.appendingPathComponent("devices-" + key([owner, human]) + ".json")
    }

    // 会话归属由账号、安装 ID 和 IM 身份决定。授权轮换只隔离在途请求。
    private func directory(_ device: StudioRoster.Device) -> URL? {
        guard let storageRoot, !owner.isEmpty, !human.isEmpty else { return nil }
        return storageRoot.appendingPathComponent(key([owner,human,device.id,device.imUserId]), isDirectory: true)
    }

    private func authorization(_ peer: StudioRoster.Device) -> String {
        key([peer.transport ?? "", peer.grantId ?? ""])
    }

    // 先读已登录账号的本地目录。网络失败或空名录不能当成删除会话。
    func openHistory(owner: String, login: String) {
        guard !owner.isEmpty, !login.isEmpty else { reset(); return }
        guard self.owner != owner || human != login else { return }
        reset()
        self.owner = owner
        human = login
        // Only account restoration needs to observe all previously queued writes.
        if storageRoot != nil { Self.disk.sync {} }
        if let file = historyHintURL, let text = try? String(contentsOf:file,encoding:.utf8),
           let cursor = Int64(text), cursor > 0, cursor <= 9_007_199_254_740_991 {
            recentCursor = cursor
        }
        if let file = readHistoryURL, let data = try? Data(contentsOf:file) {
            readHistory = (try? JSONDecoder().decode([String:Int64].self,from:data)) ?? [:]
        }
        guard let url = indexURL, FileManager.default.fileExists(atPath: url.path) else { return }
        do {
            let cached = try JSONDecoder().decode([StudioRoster.Device].self, from: Data(contentsOf: url))
            for peer in cached where !devices.contains(where: { $0.id == peer.id }) {
                try restore(peer.offline)
                replaceDevices(devices + [peer.offline])
            }
        } catch { storageError = "本机会话读取失败。" }
    }

    private func restore(_ peer: StudioRoster.Device) throws {
        guard let root = directory(peer) else { return }
        let url = root.appendingPathComponent("inbox.json")
        // 旧目录没有账号明文，只迁移能由已验证的完整身份精确定位的存档。
        if !FileManager.default.fileExists(atPath: url.path), let grant = peer.grantId {
            let legacy = root.deletingLastPathComponent().appendingPathComponent(
                key([owner,human,peer.id,peer.imUserId,grant]), isDirectory: true)
            if FileManager.default.fileExists(atPath: legacy.appendingPathComponent("inbox.json").path) {
                try FileManager.default.copyItem(at: legacy, to: root)
                authorizations[peer.id] = authorization(peer)
            }
        }
        guard FileManager.default.fileExists(atPath: url.path) else { return }
        let decoder = JSONDecoder()
        decoder.userInfo[StudioFile.storageKey] = root
        let saved = try decoder.decode(Saved.self, from: Data(contentsOf: url))
        authorizations[peer.id] = saved.authorization ?? authorizations[peer.id]
        directoryCounts[peer.id] = saved.directoryCount
        sessionAgents[peer.id] = saved.agents
        sessions[peer.id] = saved.titles
        for (addr, rows) in saved.turns where addr.device == peer.id {
            turns[addr] = rows.map { original in
                var row = original
                // A saved phase has no live lease. A subsequent progress event
                // can restart the clock, but reopening an archive cannot.
                row.phaseStarted = nil
                row.usingTool = nil
                row.restoreSubmission()
                for index in row.attachments.indices where row.attachments[index].file == nil {
                    row.attachments[index].error = "下载中断，请在电脑上重发"
                }
                return row
            }
        }
        for (addr, value) in saved.unread where addr.device == peer.id { mailUnread[addr] = value }
        publishUnread()
        for (addr, value) in saved.drafts where addr.device == peer.id { drafts[addr] = value }
        for (addr, value) in saved.seen where addr.device == peer.id { seen[addr] = value }
    }

    // File encoding can also copy attachments. Serialize snapshots in submission
    // order across login changes, including the final write before a server ACK.
    private static let disk = DispatchQueue(label: "MaiChat.Studio.archive", qos: .utility)
    private var queued: [URL: DispatchWorkItem] = [:]
    private var latestWrite: [URL: UUID] = [:]
    private var writeErrors: [URL: String] = [:]
    private var stagingDelivery = false
    private var draftWrites: [String: Task<Void, Never>] = [:]

    private func schedule(_ url: URL, failure: String,
                          completion: (@MainActor @Sendable (Bool) -> Void)? = nil,
                          write: @escaping @Sendable () throws -> Void) {
        let epoch = generation, revision = UUID()
        latestWrite[url] = revision
        // Only replace an unstarted, unacknowledged snapshot. Required commits
        // and their continuations must always run, even during logout.
        queued.removeValue(forKey: url)?.cancel()
        let job = DispatchWorkItem { @Sendable [weak self] in
            let success = (try? write()) != nil
            Task { @MainActor [weak self] in
                guard let self, generation == epoch else { completion?(false); return }
                if latestWrite[url] == revision {
                    queued[url] = nil
                    latestWrite[url] = nil
                    let prior = writeErrors[url]
                    writeErrors[url] = success ? nil : failure
                    if let error = writeErrors.values.first {
                        if storageError != error { storageError = error }
                    } else if let prior, storageError == prior {
                        storageError = nil
                    }
                }
                completion?(success)
            }
        }
        if completion == nil { queued[url] = job }
        Self.disk.async(execute: job)
    }

    private func save(_ id: String, completion: (@MainActor @Sendable (Bool) -> Void)? = nil) {
        if stagingDelivery && completion == nil { return }
        draftWrites.removeValue(forKey: id)?.cancel()
        guard let peer = devices.first(where: { $0.id == id }), let directory = directory(peer) else {
            completion?(storageRoot == nil)
            return
        }
        let state = Saved(authorization: authorizations[id], titles: sessions[id] ?? [:],
                          agents: sessionAgents[id], directoryCount: directoryCounts[id], turns: turns.filter { $0.key.device == id },
                          unread: mailUnread.filter { $0.key.device == id }, seen: seen.filter { $0.key.device == id },
                          drafts: drafts.filter { $0.key.device == id })
        let url = directory.appendingPathComponent("inbox.json", isDirectory: false)
        schedule(url, failure: "本地会话未保存，请检查可用空间。", completion: completion) {
            var root = directory
            try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
            var values = URLResourceValues()
            values.isExcludedFromBackup = true
            try root.setResourceValues(values)
            let encoder = JSONEncoder()
            encoder.userInfo[StudioFile.storageKey] = root
            try encoder.encode(state).write(to: url, options: .atomic)
        }
    }

    // Apply one validated mail item synchronously. A replay also needs a disk
    // commit if the previous attempt failed after updating the in-memory set.
    func storeDelivery(for peer: StudioRoster.Device, apply: () -> Bool) async -> Bool {
        stagingDelivery = true
        let accepted = apply()
        stagingDelivery = false
        guard accepted else { return false }
        return await commit(peer)
    }

    private func commit(_ peer: StudioRoster.Device) async -> Bool {
        let stored: Bool = await withCheckedContinuation { continuation in
            save(peer.id) { continuation.resume(returning: $0) }
        }
        return stored && devices.contains(where: { $0.sameAuthorization(peer) })
    }

    func draft(_ address: Address) -> Draft { drafts[address] ?? Draft() }
    func setDraft(_ text: String, file: StudioFile?, at address: Address, editing: Bool = false) {
        let id = address.device
        guard devices.contains(where: { $0.id == id }) else { return }
        let current = draft(address)
        if current.text == text && current.file?.id == file?.id {
            if !editing && draftWrites[id] != nil { save(id) }
            return
        }
        if text.isEmpty && file == nil { drafts[address] = nil }
        else { drafts[address] = Draft(text: text, file: file) }
        // Keep the editor's state immediately. Coalesce rapid typing, but flush
        // on navigation, backgrounding, attachment changes or any other save.
        guard editing, current.file?.id == file?.id else { save(id); return }
        draftWrites[id]?.cancel()
        draftWrites[id] = Task { [weak self] in
            do { try await Task.sleep(for: .milliseconds(350)) } catch { return }
            guard !Task.isCancelled else { return }
            self?.save(id)
        }
    }

    func reset() {
        reviews.removeAll()
        submittedReviews.removeAll()
        retiredReviews.removeAll()
        for id in Array(draftWrites.keys) { save(id) }
        generation = UUID()
        // Old writes still drain to their account-specific URLs.
        queued.removeAll()
        latestWrite.removeAll()
        writeErrors.removeAll()
        for task in commandReads.values { task.cancel() }
        commandReads.removeAll()
        clearPublicHistory()
        readHistory = [:]
        human = ""
        owner = ""
        storageError = nil
        titleRefresh?.cancel()
        titleRefresh = nil
        directoryVersions = [:]
        directoryCounts = [:]
        authorizations = [:]
        drafts = [:]
        replaceDevices([])
        sessionAgents = [:]
        sessions = [:]
        turns = [:]
        mailUnread = [:]
        publishUnread()
        errors = [:]
        catalogs = [:]
        seen = [:]
        visible = nil
    }

    func install(_ roster: StudioRoster, owner: String, login: String) throws {
        let current = roster.devices.filter(\.active)
        guard roster.appId == "maistudio", !owner.isEmpty, roster.ownerId == owner,
              !login.isEmpty, roster.human == login, roster.mock != true,
              Set(current.map(\.deviceId)).count == current.count,
              Set(current.map(\.imUserId)).count == current.count,
              current.allSatisfy({ StudioSessionFrame.validID($0.deviceId) &&
                  StudioSessionFrame.validID($0.imUserId) && $0.imUserId != login })
        else { reset(); throw StudioSessionFrame.InvalidFrame() }
        openHistory(owner: owner, login: login)
        let previous = devices
        var refresh: [String] = []
        for old in previous where !current.contains(where: { $0.sameAuthorization(old) }) {
            for address in reviews.keys.filter({ $0.device == old.id }) {
                for item in reviews.removeValue(forKey:address) ?? [] { submittedReviews.remove(item.id) }
            }
            catalogs[old.id] = nil
            errors[old.id] = nil
            if !current.contains(where: { $0.id == old.id && $0.imUserId != old.imUserId }) { continue }
            // 同名或复用设备编号不能跨 IM 身份展示、接续或保存。
            sessionAgents[old.id] = nil
            sessions[old.id] = nil
            authorizations[old.id] = nil
            directoryVersions[old.id] = nil
            directoryCounts[old.id] = nil
            turns = turns.filter { $0.key.device != old.id }
            drafts = drafts.filter { $0.key.device != old.id }
            seen = seen.filter { $0.key.device != old.id }
            mailUnread = mailUnread.filter { $0.key.device != old.id }
            publishUnread()
        }
        for peer in current {
            let old = previous.first { $0.id == peer.id && $0.imUserId == peer.imUserId }
            if old == nil { try restore(peer) }
            let scope = authorization(peer)
            if authorizations[peer.id] != scope {
                // 保留已收到的历史，禁止把旧请求、下载回调和去重状态交给新授权。
                for address in turns.keys where address.device == peer.id {
                    turns[address] = turns[address]?.map { item in
                        var row = item
                        row.receivedCards = nil
                        if let expires = row.queuedUntil, row.response == nil {
                            row.queuedUntil = nil
                            if expires > Int64(Date().timeIntervalSince1970 * 1000) {
                                row.status = Turn.sent
                                return row
                            }
                            row.status = "待发消息已过期"
                            row.archived = true
                            return row
                        }
                        row.archived = true
                        if !row.standalone && row.response == nil { row.status = "上次连接已结束" }
                        for i in row.attachments.indices { row.attachments[i].retry = nil }
                        return row
                    }
                }
                seen = seen.filter { $0.key.device != peer.id }
                authorizations[peer.id] = scope
            }
            if sessions[peer.id] != nil && (old?.active != true || old?.sameAuthorization(peer) != true) {
                refresh.append(peer.id)
            }
        }
        let offline = previous.filter { old in
            !current.contains { $0.id == old.id || $0.imUserId == old.imUserId } && sessions[old.id] != nil
        }.map(\.offline)
        let updated = current + offline
        if replaceDevices(updated) {
            updateHistoryUnread()
            saveDeviceIndex()
        }
        for id in refresh {
            save(id)
            if send != nil { list(id) }
        }
    }

    private func saveDeviceIndex() {
        guard let indexURL, let storageRoot else { return }
        // A roster renewal can arrive while any editor is focused. Serialize
        // it on the same queue as the inbox so restoration sees ordered writes.
        let snapshot = devices.map(\.offline)
        schedule(indexURL, failure: "本机会话目录未保存。") {
            try FileManager.default.createDirectory(at: storageRoot, withIntermediateDirectories: true)
            try JSONEncoder().encode(snapshot).write(to: indexURL, options: .atomic)
        }
    }

    // Older archives used the session UUID for both identity and title.
    // It remains a routing key only, including while the catalog is in flight.
    func displayTitle(_ address: Address) -> String {
        let title = sessions[address.device]?[address.session]?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        if title.isEmpty || (title == address.session && UUID(uuidString: title) != nil) { return "工作站会话" }
        return title
    }

    private func prepareRoom(_ address: Address) {
        guard sessions[address.device]?[address.session] == nil else { return }
        sessions[address.device, default: [:]][address.session] = ""
        guard titleRefresh == nil, let refreshDirectory else { return }
        // Coalesce mirrored messages and attachments. Give the push a chance
        // to arrive before requesting the same owner's directory over HTTP.
        let epoch = generation
        titleRefresh = Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(250))
            guard let self, generation == epoch, !Task.isCancelled else { return }
            titleRefresh = nil
            if sessions.values.contains(where: { $0.values.contains("") }) { try? await refreshDirectory() }
        }
    }

    var receivedDirectory: Bool { !directoryVersions.isEmpty }

    func hasServerDirectory(_ device: String) -> Bool { directoryVersions[device] != nil }

    // 接收已认证会话通道的完整设备快照。旧 HTTP 响应不能覆盖更新的推送。
    func applyDirectory(_ entry: StudioDirectory.Entry, owner: String) {
        let id = entry.deviceId
        guard self.owner == owner, !owner.isEmpty, !human.isEmpty,
              entry.revision > (directoryVersions[id] ?? 0),
              StudioSessionFrame.validID(id), StudioSessionFrame.validID(entry.imUserId),
              human != entry.imUserId, entry.titles.keys.allSatisfy(StudioSessionFrame.validID),
              !devices.contains(where: { ($0.id == id) != ($0.imUserId == entry.imUserId) }) else { return }
        if let current = devices.first(where: { $0.id == id }) {
            guard !current.active || current.transport == "maiim" else { return }
        } else {
            let offline = StudioRoster.Device(deviceId: id, deviceName: entry.deviceName,
                platform: entry.platform, imUserId: entry.imUserId, expires: 0)
            do { try restore(offline) } catch { storageError = "本机会话读取失败。"; return }
            replaceDevices(devices + [offline])
            saveDeviceIndex()
        }
        // A complete authenticated snapshot supersedes the older request.
        // Its timeout and any late "end" must not mutate this directory.
        if catalogs[id] != nil { catalogs[id] = nil }
        let known = directoryVersions[id] != nil
        directoryVersions[id] = entry.revision
        let agents = (entry.agents ?? [:]).filter { entry.titles[$0.key] != nil && Agent(rawValue: $0.value) != nil }
        if known, sessionAgents[id] == agents, sessions[id] == entry.titles, directoryCounts[id] == entry.titles.count, errors[id] == nil,
           !mailUnread.keys.contains(where: { $0.device == id && entry.titles[$0.session] == nil }) { return }
        mailUnread = mailUnread.filter { $0.key.device != id || entry.titles[$0.key.session] != nil }
        publishUnread()
        directoryCounts[id] = entry.titles.count
        sessionAgents[id] = agents
        sessions[id] = entry.titles
        errors[id] = nil
        save(id)
    }

    // A cold tap may target a history-only session after natural expiry.
    // Use the server-attested original source, never a replacement grant.
    // The opaque push key is never parsed as a device, session or command.
    func notificationAddress(_ route: String) -> Address? {
        guard !owner.isEmpty else { return nil }
        for peer in devices where peer.active && peer.transport == "maiim" {
            guard let grant = peer.grantId, let titles = sessions[peer.id] else { continue }
            for session in titles.keys where key(["studio-v1", owner, peer.id, grant, session]) == route {
                return Address(device: peer.id, session: session)
            }
        }
        for row in historyRows.values.lazy.map(\.row) {
            if let live = devices.first(where: { $0.id == row.deviceId && $0.active }),
               live.imUserId != row.imUserId || live.grantId != row.grantId { continue }
            if key(["studio-v1",owner,row.deviceId,row.grantId,row.session]) == route {
                return Address(device:row.deviceId,session:row.session)
            }
        }
        return nil
    }

    var readCommand: (@MainActor (StudioCommandTarget) async throws -> StudioCommandDetail)?

    private enum DetailBinding { case live(Int), history(String) }

    // Bind to the authenticated published summary, never to a display path.
    // The same check runs before and after awaiting the account client.
    private func detailBinding(_ target: StudioCommandTarget, summary: String, message: UUID? = nil) -> DetailBinding? {
        let address = Address(device:target.device,session:target.session)
        guard let peer = devices.first(where: { $0.id == target.device && $0.active &&
            $0.transport == "maiim" && $0.grantId == target.grant }) else { return nil }
        if let index = indexOf(target.turn,address), let row = turns[address]?[index],
           row.commentary?.contains(where: { $0.itemId == target.item && $0.toolCard == summary }) == true,
           message == nil || row.stamps?[target.item]?.id == message { return .live(index) }
        let id = key([target.device,target.grant,target.session,target.turn,target.item])
        guard let record = historyRows[id], record.row.imUserId == peer.imUserId,
              message == nil || message == record.uuid, record.tool?.toolCard == summary else { return nil }
        return .history(id)
    }

    func commandTarget(message: UUID, turn: String, card: String) -> StudioCommandTarget? {
        guard let address = visible, let grant = devices.first(where: { $0.id == address.device })?.grantId,
              let body = try? JSONSerialization.jsonObject(with:Data(card.utf8)) as? [String:Any],
              let item = body["itemId"] as? String, item.utf8.count == 64 else { return nil }
        let target = StudioCommandTarget(device:address.device,grant:grant,session:address.session,turn:turn,item:item)
        return detailBinding(target,summary:card,message:message) == nil ? nil : target
    }

    private var commandReads: [StudioCommandTarget:Task<StudioCommandDetail,Error>] = [:]
    private var activeReads = 0

    // Both early receipt and a manual retry await one authenticated read.
    // Closing a view does not cancel the durable delivery of an accepted item.
    private func fetchCommand(_ target: StudioCommandTarget, summary: String) async throws -> StudioCommandDetail {
        if let task = commandReads[target] { return try await task.value }
        let epoch = generation
        let task = Task { @MainActor [weak self] () throws -> StudioCommandDetail in
            guard let self, let read = self.readCommand else { throw CancellationError() }
            while self.activeReads >= 2 { try await Task.sleep(for:.milliseconds(100)) }
            try Task.checkCancellation()
            let address = Address(device:target.device,session:target.session)
            @MainActor func bound() -> DetailBinding? {
                self.generation == epoch ? self.detailBinding(target,summary:summary) : nil
            }
            guard bound() != nil else { throw CancellationError() }
            self.activeReads += 1
            defer { self.activeReads -= 1 }
            let result = try await read(target)
            try Task.checkCancellation()
            guard let binding = bound(), let card = result.card(summary,for:target) else { throw CancellationError() }
            switch binding {
            case .live(let index):
                var turn = self.turns[address]![index]
                if turn.receivedCards == nil { turn.receivedCards = [:] }
                turn.receivedCards?[target.item] = card
                self.turns[address]?[index] = turn
                self.save(target.device)
            case .history(let id):
                self.objectWillChange.send()
                self.historyRows[id]?.card = card
                self.invalidateRoom(address)
            }
            return result
        }
        commandReads[target] = task
        defer { if generation == epoch { commandReads[target] = nil } }
        return try await task.value
    }

    // A live progress frame carries only the summary. Fetch the published
    // snapshot on receipt, sharing the same scoped read with disclosure.
    private func receiveTool(_ step: Commentary, turn: String, address: Address, historyGrant: String? = nil) {
        guard readCommand != nil, let summary = step.toolCard, step.itemId.utf8.count == 64,
              let body = try? JSONSerialization.jsonObject(with:Data(summary.utf8)) as? [String:Any],
              let device = devices.first(where: { $0.id == address.device && $0.active && $0.transport == "maiim" }),
              let grant = device.grantId, historyGrant == nil || grant == historyGrant else { return }
        let type = body["toolType"] as? String
        let file = type == "fileChange" && body["phase"] as? String == "completed" &&
            body["failed"] as? Bool != true && (body["item"] as? [String:Any])?["file"] is [String:Any]
        guard file || (historyGrant == nil && type == "commandExecution") else { return }
        let target = StudioCommandTarget(device:address.device,grant:grant,session:address.session,turn:turn,item:step.itemId)
        let epoch = generation
        Task { [weak self] in
            guard let self, self.generation == epoch, self.commandReads[target] == nil else { return }
            // History may have supplied the snapshot before this task ran.
            if let index = self.indexOf(turn,address),
               self.turns[address]?[index].receivedCards?[target.item] != nil { return }
            let id = self.key([address.device,grant,address.session,turn,target.item])
            guard self.historyRows[id]?.card == nil else { return }
            _ = try? await self.fetchCommand(target,summary:summary)
        }
    }

    func commandDetail(message: UUID, turn: String, card: String) async throws -> StudioCommandDetail {
        guard let target = commandTarget(message:message,turn:turn,card:card) else { throw CancellationError() }
        let result = try await fetchCommand(target,summary:card)
        guard commandTarget(message:message,turn:turn,card:card) == target else { throw CancellationError() }
        return result
    }

    func reading(_ address: Address?) {
        visible = address
        if let address {
            if mailUnread[address] != nil {
                mailUnread[address] = nil
                save(address.device)
            }
            if let pending = pendingHistory.removeValue(forKey: address) {
                for id in pending.values.joined() { readHistory[id] = historyRows[id]?.row.expires }
                saveReadHistory()
            }
            publishUnread()
        }
    }

    struct Friend: Identifiable {
        let device: StudioRoster.Device
        let sessionCount: Int
        var id: String { device.id }
    }

    // Match desktop ordering without deriving a badge from an installation's rank.
    var friends: [Friend] {
        displayDevices.sorted { ($0.avatarPlatform, $0.id) < ($1.avatarPlatform, $1.id) }
            .map { Friend(device: $0, sessionCount: directoryCounts[$0.id] ?? 0) }
    }

    // One authorized installation represents one managed friend. Names are
    // presentation only; routing and persistence always keep the device ID.
    // Match MaiStudio's owner profile. The public account ID is the fallback,
    // never the installation's opaque IM identity.
    func friendName(_ device: StudioRoster.Device, nickname: String) -> String {
        let display = nickname.trimmingCharacters(in: .whitespacesAndNewlines)
        let name = device.deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
        let title = (display.isEmpty ? owner : display) + " · " + (name.isEmpty ? device.platform : name)
        let matches = devices.filter { $0.deviceName == device.deviceName }.map(\.id).sorted()
        guard matches.count > 1, let index = matches.firstIndex(of: device.id) else { return title }
        return title + " (\(index + 1))"
    }

    func loading(_ device: String) -> Bool { catalogs[device] != nil }

    func list(_ device: String) {
        // Pushed snapshots include empty directories. Opening one must not
        // issue a second list request or disturb the cached row positions.
        if hasServerDirectory(device) { return }
        guard !loading(device), let peer = devices.first(where: { $0.id == device }) else { return }
        if !peer.active {
            guard let refreshDirectory else { return }
            let epoch = generation
            Task {
                do { try await refreshDirectory() }
                catch {
                    guard generation == epoch, !hasServerDirectory(device),
                          devices.contains(where: { $0.sameAuthorization(peer) && !$0.active }) else { return }
                    errors[device] = "暂时无法更新，已保留本机历史。"
                }
            }
            return
        }
        let frame = StudioSessionFrame.list(device: device)
        catalogs[device] = Catalog(id: frame.id)
        errors[device] = nil
        Task {
            do {
                try await transmit(frame, to: peer)
                try await Task.sleep(nanoseconds: 12_000_000_000)
            } catch { /* 发送异常与超时都允许重新请求。 */ }
            guard catalogs[device]?.id == frame.id else { return }
            catalogs[device] = nil
            // A cached or history-only room is still usable after refresh fails.
            if displaySessions(device).isEmpty {
                errors[device] = "未收到会话列表，请确认电脑在线后重新进入。"
            }
        }
    }

    func input(_ address: Address, text: String, file: StudioFile? = nil) async throws {
        try await submit(address, text: text, file: file, retrying: nil)
    }

    // Resolve the original row in this room, including any late history.
    // Never recreate a voice file from a draft or route it to the selected IM peer.
    func retry(_ localID: UUID, at address: Address) async throws {
        guard let turn = displayTurns[address]?.first(where: { $0.localID == localID }),
              turn.canRetry else { return }
        try await submit(address, text: turn.input, file: turn.upload, retrying: turn.id)
    }

    private func submit(_ address: Address, text: String, file: StudioFile?, retrying id: String?) async throws {
        guard let peer = devices.first(where: { $0.id == address.device }),
              peer.active || (enqueue != nil && hasServerDirectory(peer.id)),
              sessions[address.device]?[address.session] != nil else { throw StudioSessionFrame.InvalidFrame() }
        let deferDelivery = !peer.active
        let envelope = file.map { StudioFileEnvelope.input(device: address.device, session: address.session,
                                                           text: text, attachment: $0.info, id: id) }
        let frame = envelope?.studio ?? StudioSessionFrame.input(device: address.device, session: address.session,
                                                                 text: text, id: id)
        let bytes = try envelope?.encoded() ?? frame.encoded()
        // Claim the row before the first suspension. A second tap must not enqueue another copy.
        if let id {
            guard let index = indexOf(id, address), turns[address]?[index].canRetry == true else { return }
            turns[address]?[index].status = "发送中"
        } else {
            turns[address, default: []].append(Turn(id: frame.id, input: frame.text, upload: file))
        }
        let epoch = generation
        guard await commit(peer) else {
            if epoch == generation, let index = indexOf(frame.id, address), turns[address]?[index].status == "发送中" {
                if id != nil { turns[address]?[index].status = "未确认送达" }
                else { turns[address]?.remove(at: index) }
                save(address.device)
            }
            throw CocoaError(.fileWriteUnknown)
        }
        guard epoch == generation else { throw CancellationError() }
        defer { if generation == epoch { save(address.device) } }
        guard let current = indexOf(frame.id, address), turns[address]?[current].status == "发送中" else { return }
        do {
            guard sessions[address.device]?[address.session] != nil,
                  devices.contains(where: { $0.sameAuthorization(peer) && (deferDelivery || $0.active) })
            else { throw CancellationError() }
            if deferDelivery {
                guard let enqueue else { throw StudioSessionFrame.InvalidFrame() }
                let expires = try await enqueue(human, peer.imUserId, frame, file)
                guard generation == epoch, let index = indexOf(frame.id, address) else { throw CancellationError() }
                if turns[address]?[index].status == "发送中" {
                    turns[address]?[index].queuedUntil = expires
                    turns[address]?[index].status = Turn.sent
                }
                return
            }
            if let file {
                guard let sendFile else { throw StudioFileError.invalid }
                try await sendFile(human, peer.imUserId, bytes, file)
            } else {
                try await transmit(frame, to: peer)
            }
            if generation == epoch, let index = indexOf(frame.id, address), turns[address]?[index].status == "发送中" {
                turns[address]?[index].status = Turn.sent
            }
        } catch {
            // Once committed, the row owns its retry. Only preflight/storage
            // failures belong to the composer. Never undo a concurrent receipt.
            guard generation == epoch else { throw CancellationError() }
            if let index = indexOf(frame.id, address), turns[address]?[index].status == "发送中" {
                turns[address]?[index].status = "未确认送达"
            }
        }
    }

    // 先核对 SDK 身份与任务，再请求下载地址。独立分享用单独的行，
    // 同一任务的多份附件各自去重，不改变任务终态或阻止迟到的结果。
    func receiveFile(login: String, sender: String, envelope: StudioFileEnvelope, cached: StudioFile? = nil, download: Download? = nil) {
        let f = envelope.studio, a = f.from
        guard login == human, envelope.origin == "machine", f.kind == "attachment", f.to == .init(device: "owner", session: "inbox"),
              devices.contains(where: { $0.id == a.device && $0.imUserId == sender && $0.active }),
              seen[a]?.contains(f.id) != true else { return }
        let index: Int
        if let key = f.replyTo {
            guard let row = indexOf(key, a) else { return }
            index = row
        } else {
            index = turns[a]?.count ?? 0
            turns[a, default: []].append(Turn(id: UUID().uuidString, input: "", status: "电脑分享", standalone: true))
            prepareRoom(a)
        }
        seen[a, default: []].insert(f.id)
        // MaiIM has already verified the object. Persist it in the first
        // transaction, before acknowledging, instead of staging a second copy.
        turns[a]?[index].attachments.append(SharedFile(id: f.id, text: f.text, info: envelope.attachment,
                                                       file: cached, retry: download))
        if visible != a { receivedUnread(a, turn: f.replyTo ?? f.id, share: f.replyTo == nil) }
        save(a.device)
        if cached == nil { fetch(a, id: f.id) }
    }

    // 同账号其他设备发出的输入只用于展示和关联回复，绝不再次调用发送或任务执行入口。
    func mirror(_ frame: StudioSessionFrame, file: StudioFile?) -> Bool {
        let address = frame.to
        guard frame.kind == "input", frame.from == StudioSessionFrame.phone,
              devices.contains(where: { $0.id == address.device && $0.active })
        else { return false }
        if let index = indexOf(frame.id, address) {
            if turns[address]?[index].needsAcceptance == true { turns[address]?[index].status = Turn.sent }
        } else {
            prepareRoom(address)
            turns[address, default: []].append(Turn(id: frame.id, input: frame.text,
                status: Turn.sent, upload: file))
            reconcileHistory(address, turn: frame.id)
            publishUnread()
        }
        save(address.device)
        return true
    }

    func canAssociate(_ frame: StudioSessionFrame) -> Bool {
        guard let request = frame.replyTo, !["session","end"].contains(frame.kind) else { return true }
        return indexOf(request,frame.from) != nil
    }

    func acceptedProgress(_ frame: StudioSessionFrame) -> Bool {
        guard frame.kind == "progress", let data = try? JSONSerialization.jsonObject(with: Data(frame.text.utf8)) as? [String:Any],
              data["messageVersion"] != nil else { return true }
        // Durability is checked once by storeDelivery, including duplicate frames.
        return seen[frame.from]?.contains(frame.id) == true
    }

    func fetch(_ a: Address, id: String) {
        guard let row = turns[a]?.firstIndex(where: { $0.attachments.contains { $0.id == id } }),
              let item = turns[a]?[row].attachments.firstIndex(where: { $0.id == id }),
              let entry = turns[a]?[row].attachments[item], let download = entry.retry else { return }
        // 下载过程中可能撤权或重新扫码，不能把旧授权的文件放入新会话。
        guard let authorization = devices.first(where: { $0.id == a.device && $0.active }) else {
            turns[a]?[row].attachments[item].error = "授权已过期，请重新扫码。"
            return
        }
        let epoch = generation
        do {
            let target = try StudioFile(entry.info)
            turns[a]?[row].attachments[item].retry = nil
            turns[a]?[row].attachments[item].error = nil
            download(target.url) { [weak self] ok in
                let valid = ok && (try? target.verify()) != nil
                Task { @MainActor in
                    guard let self, self.generation == epoch, authorization.active,
                          self.devices.contains(where: { $0.active && $0.sameAuthorization(authorization) }),
                          let rows = self.turns[a],
                          rows.indices.contains(row), rows[row].attachments.indices.contains(item),
                          rows[row].attachments[item].id == id else { return }
                    defer { self.save(a.device) }
                    if valid {
                        self.turns[a]?[row].attachments[item].file = target
                    } else {
                        self.turns[a]?[row].attachments[item].error = StudioFileError.download.localizedDescription
                        self.turns[a]?[row].attachments[item].retry = download
                    }
                }
            }
        } catch {
            turns[a]?[row].attachments[item].error = error.localizedDescription
        }
    }

    // A live command can be answered from this device only while the same
    // installation and grant are current. Never serialize it in Saved, queue
    // it for an offline workstation or turn a decision into a chat message.
    struct CommandReview: Identifiable, Equatable {
        struct Card: Decodable, Equatable {
            let id, command: String
            let reason, cwd: String?
            let expiresAt: Int64
        }
        let card: Card
        let address: Address
        let input, execution, grant, sender: String
        var id: String { card.id }
        var expires: Date { Date(timeIntervalSince1970: Double(card.expiresAt) / 1000) }
    }
    @Published private var reviews: [Address:[CommandReview]] = [:]
    @Published private(set) var submittedReviews = Set<String>()
    private var retiredReviews: [String:Date] = [:]

    func review(at address: Address) -> CommandReview? {
        guard let cards = reviews[address], !cards.isEmpty,
              let peer = devices.first(where: { $0.id == address.device && $0.active && $0.transport == "maiim" })
        else { return nil }
        let live = pending(at:address)
        return cards.first { review in
            review.expires > Date() && peer.grantId == review.grant && peer.imUserId == review.sender &&
            live.contains { $0.id == review.input && $0.executionID == review.execution }
        }
    }

    private func closeReview(_ id: String, address: Address, input: String) {
        // A close may overtake the original progress frame. Remember only the
        // opaque ID through the maximum lifetime, even if no card arrived yet.
        retiredReviews[id] = Date().addingTimeInterval(660)
        guard let list = reviews[address], list.contains(where: { $0.id == id && $0.input == input }) else { return }
        let kept = list.filter { $0.id != id }
        roomTokens[address] = nil
        reviews[address] = kept.isEmpty ? nil : kept
        submittedReviews.remove(id)
    }

    private func receiveReview(_ data: Data, at address: Address, input: String, execution: String?, state: String) -> Bool {
        struct Update: Decodable { let approval: CommandReview.Card?; let approvalClosed: String? }
        guard let change = try? JSONDecoder().decode(Update.self, from: data),
              let peer = devices.first(where: { $0.id == address.device && $0.active && $0.transport == "maiim" }),
              let grant = peer.grantId, !grant.isEmpty else { return true }
        if change.approvalClosed == nil && change.approval == nil { return true }
        let now = Date()
        retiredReviews = retiredReviews.filter { $0.value > now }
        if let closed = change.approvalClosed, UUID(uuidString:closed) != nil {
            closeReview(closed,address:address,input:input)
        }
        guard let card = change.approval, let execution, StudioSessionFrame.validID(execution),
              state == "approval", UUID(uuidString:card.id)?.uuidString.lowercased() == card.id,
              !card.command.trimmingCharacters(in:.whitespacesAndNewlines).isEmpty else { return true }
        guard retiredReviews[card.id] == nil else { return false }
        let review = CommandReview(card:card,address:address,input:input,execution:execution,
                                   grant:grant,sender:peer.imUserId)
        guard review.expires > now, review.expires.timeIntervalSince(now) <= 660 else { return true }
        if let existing = reviews[address]?.first(where: { $0.id == card.id }) { return existing == review }
        roomTokens[address] = nil
        reviews[address,default:[]].append(review)
        return true
    }

    func decide(_ review: CommandReview, allow: Bool) async throws {
        guard visible == review.address, self.review(at:review.address) == review,
              let peer = devices.first(where: { $0.id == review.address.device && $0.grantId == review.grant }),
              submittedReviews.insert(review.id).inserted else { throw StudioSessionFrame.InvalidFrame() }
        let frame = StudioSessionFrame(ns:StudioSessionFrame.namespace,v:1,id:UUID().uuidString.lowercased(),
            kind:"approval_decision",from:StudioSessionFrame.phone,to:review.address,
            text:allow ? "allow_once" : "deny",replyTo:review.input,approvalId:review.id)
        do { try await transmit(frame,to:peer) }
        catch {
            submittedReviews.remove(review.id)
            throw error
        }
    }

    func expireReview(_ review: CommandReview) {
        guard review.expires <= Date() else { return }
        closeReview(review.id,address:review.address,input:review.input)
    }

    private func transmit(_ frame: StudioSessionFrame, to peer: StudioRoster.Device) async throws {
        // Saving the input may overlap a roster renewal. Check the current
        // lease of the original grant, not the old deadline or display name.
        guard let send, devices.contains(where: { $0.active && $0.sameAuthorization(peer) })
        else { throw StudioSessionFrame.InvalidFrame() }
        let epoch = generation
        try await send(human, peer.imUserId, frame.encoded())
        guard generation == epoch else { throw CancellationError() }
    }

    private func indexOf(_ id: String, _ addr: Address) -> Int? {
        turns[addr]?.firstIndex { $0.id == id && !$0.standalone && $0.archived != true }
    }

    // A phase change within the same execution cannot move a row. Patch only
    // the live fields on the merged turn, preserving any history-only reply.
    // A new execution ID can change reply ordering and needs the normal merge.
    private func updateActivity(at address: Address, index: Int, status: String,
                                tool: Bool = false, execution: String? = nil) {
        guard var turn = turns[address]?[index] else { return }
        // A late receipt changes the outgoing row as well as the activity.
        let retryWasVisible = turn.canRetry
        let oldExecution = turn.executionID
        turn.activity(status, tool: tool, execution: execution)
        let cached = projectedLines[address]
        let canReuse = !retryWasVisible && oldExecution == turn.executionID && !changedRooms.contains(address)
        turns[address]?[index] = turn
        guard canReuse, let offset = projectedTurns?[address]?.lastIndex(where: { $0.localID == turn.localID })
        else { return }
        projectedTurns?[address]?[offset].status = turn.status
        projectedTurns?[address]?[offset].usingTool = turn.usingTool
        projectedTurns?[address]?[offset].phaseStarted = turn.phaseStarted
        changedRooms.remove(address)
        projectedLines[address] = cached
        // pending(at:) stays invalidated so the activity bubble sees the new phase.
    }

    func receive(login: String, sender: String, frame: StudioSessionFrame) {
        let a = frame.from
        guard frame.to == StudioSessionFrame.phone, login == human,
              devices.contains(where: { $0.id == a.device && $0.imUserId == sender && $0.active }),
              seen[a]?.contains(frame.id) != true else { return }
        switch frame.kind {
        case "changed":
            catalogs[a.device] = nil
            list(a.device)
        case "session", "end":
            guard let catalog = catalogs[a.device], catalog.id == frame.replyTo else { return }
            if frame.kind == "end" {
                // 只有当前请求的完整目录可以撤下已删除会话和对应未读。
                mailUnread = mailUnread.filter { $0.key.device != a.device || catalog.entries[$0.key.session] != nil }
                publishUnread()
                directoryCounts[a.device] = catalog.entries.count
                sessionAgents[a.device] = catalog.agents
                sessions[a.device] = catalog.entries
                errors[a.device] = nil
                catalogs[a.device] = nil
            } else {
                catalogs[a.device]?.entries[a.session] = String(frame.text.prefix(100))
                catalogs[a.device]?.agents[a.session] = frame.agent.flatMap { Agent(rawValue: $0)?.rawValue }
            }
        default:
            guard let key = frame.replyTo, let index = indexOf(key, a) else { return }
            if frame.kind == "progress", let data = try? JSONSerialization.jsonObject(with: Data(frame.text.utf8)) as? [String:Any],
               data["messageVersion"] != nil {
                guard var turn = turns[a]?[index], let complete = turn.mergeCommentary(frame.text, from: a) else { return }
                turns[a]?[index] = turn
                if complete && visible != a { receivedUnread(a, turn: key) }
                seen[a,default:[]].insert(frame.id)
                save(a.device)
                if complete, let item = data["id"] as? String,
                   let step = turn.commentary?.first(where: { $0.itemId == item }) {
                    receiveTool(step,turn:key,address:a)
                }
                return
            }
            // 乱序的进度和重复结果都不能覆盖已经落库的终态。
            if turns[a]?[index].response != nil { return }
            switch frame.kind {
            case "receipt":
                if ["发送中", Turn.sent, "未确认送达"].contains(turns[a]?[index].status ?? "") {
                    updateActivity(at:a, index:index, status:"已接收")
                }
            case "progress":
                struct Progress: Decodable { let state: String; let kind, turnId: String? }
                guard let p = try? JSONDecoder().decode(Progress.self, from: Data(frame.text.utf8)),
                      let status = ["running":"执行中", "item":"执行中", "approval":"请在电脑上审批",
                                    "question":"请在电脑上回答"][p.state] else { return }
                guard receiveReview(Data(frame.text.utf8), at:a, input:key, execution:p.turnId, state:p.state)
                else { return }
                let tool = p.state == "item" && ["command", "diff", "tool"].contains(p.kind ?? "")
                // An identical heartbeat still needs its durable receipt, but
                // publishing it again would rebuild the conversation behind IM.
                if let previous = turns[a]?[index],
                   previous.status != status || previous.usingTool != tool || previous.phaseStarted == nil ||
                   (p.turnId != nil && p.turnId != previous.executionID) {
                    updateActivity(at:a, index:index, status:status, tool:tool, execution:p.turnId)
                }
            case "result", "error":
                for item in reviews[a] ?? [] where item.input == key {
                    closeReview(item.id,address:a,input:key)
                }
                turns[a]?[index].replyDate = Date()
                let long = frame.kind == "result" && frame.id.range(of: "^end-final-[0-9a-f]{64}$", options: .regularExpression) != nil &&
                    frame.text == "已完成（长答复见分段消息）"
                if long { turns[a]?[index].longResultID = String(frame.id.dropFirst(4)) }
                turns[a]?[index].response = frame.text
                turns[a]?[index].status = frame.kind == "result" ? "已完成" : "失败"
                let joined = frame.kind == "result" && frame.text == Turn.joinedReceipt
                if !long && !joined && visible != a { receivedUnread(a, turn: key) }
            default: return
            }
        }
        seen[a, default: []].insert(frame.id)
        if frame.kind != "session" { save(a.device) }
    }
}

import ImageIO

// 每份附件独占随机临时目录。文件选择器的安全访问权限只在复制期间持有，
// 预览、导出、SDK 发送和收件箱都引用同一份原始字节，最后一个引用释放时清理。
final class StudioFile: Sendable, Identifiable, Codable {
    static let storageKey = CodingUserInfoKey(rawValue: "studioDirectory")!
    private enum Keys: CodingKey { case info, id }
    let id: UUID
    private let temporary: Bool
    let info: StudioAttachment
    let url: URL
    private let directory: URL

    init(_ info: StudioAttachment) throws {
        try info.validate()
        self.info = info
        id = UUID()
        temporary = true
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("studio-" + id.uuidString)
        url = directory.appendingPathComponent(info.name)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false,
                                                attributes: [.posixPermissions: 0o700])
    }
    deinit { if temporary { try? FileManager.default.removeItem(at: directory) } }

    // Persist only relative UUIDs. The app container may move between launches.
    init(from decoder: Decoder) throws {
        guard let root = decoder.userInfo[Self.storageKey] as? URL else { throw StudioFileError.invalid }
        let data = try decoder.container(keyedBy: Keys.self)
        info = try data.decode(StudioAttachment.self, forKey: .info)
        try info.validate()
        id = try data.decode(UUID.self, forKey: .id)
        temporary = false
        directory = root.appendingPathComponent(id.uuidString, isDirectory: true)
        url = directory.appendingPathComponent(info.name)
    }

    func encode(to encoder: Encoder) throws {
        guard let root = encoder.userInfo[Self.storageKey] as? URL else { throw StudioFileError.invalid }
        let dir = root.appendingPathComponent(id.uuidString, isDirectory: true)
        let target = dir.appendingPathComponent(info.name)
        if temporary && !FileManager.default.fileExists(atPath: target.path) {
            try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
            try FileManager.default.copyItem(at: url, to: target)
        }
        var data = encoder.container(keyedBy: Keys.self)
        try data.encode(info, forKey: .info)
        try data.encode(id, forKey: .id)
    }

    // The existing file envelope is understood by both channels. The duration
    // in the display name is just a hint for the standard voice bubble.
    static func voice(_ recording: RemoteIMVoiceRecording) throws -> StudioFile {
        guard (1...1200).contains(recording.durationSeconds) else { throw StudioFileError.size }
        let size = try length(recording.fileURL)
        let name = "studio-voice-\(recording.durationSeconds)s.m4a"
        let file = try StudioFile(.init(kind: "file", name: name, size: size))
        try FileManager.default.copyItem(at: recording.fileURL, to: file.url)
        try file.verify()
        return file
    }

    var voiceDuration: Int? {
        let prefix = "studio-voice-", suffix = "s.m4a"
        guard info.kind == "file", info.name.hasPrefix(prefix), info.name.hasSuffix(suffix),
              let seconds = Int(info.name.dropFirst(prefix.count).dropLast(suffix.count)),
              (1...1200).contains(seconds) else { return nil }
        return seconds
    }

    static func importing(_ source: URL, image: Bool) throws -> StudioFile {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let size = try length(source)
        let file = try StudioFile(StudioAttachment(kind: image ? "image" : "file",
                                                  name: source.lastPathComponent, size: size))
        try FileManager.default.copyItem(at: source, to: file.url)
        try file.verify()
        return file
    }

    private static func length(_ url: URL) throws -> Int {
        let r = try url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey, .isSymbolicLinkKey])
        guard url.isFileURL, r.isRegularFile == true, r.isSymbolicLink != true,
              let size = r.fileSize else { throw StudioFileError.invalid }
        return size
    }
    func verify() throws {
        guard try Self.length(url) == info.size else { throw StudioFileError.invalid }
        if info.kind == "image" {
            let types = ["png":"public.png", "jpg":"public.jpeg", "jpeg":"public.jpeg",
                         "gif":"com.compuserve.gif", "webp":"org.webmproject.webp"]
            guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                  let actual = CGImageSourceGetType(source) as String?,
                  actual == types[url.pathExtension.lowercased()],
                  CGImageSourceGetCount(source) > 0, CGImageSourceGetStatus(source) == .statusComplete
            else { throw StudioFileError.image }
        }
    }
}
