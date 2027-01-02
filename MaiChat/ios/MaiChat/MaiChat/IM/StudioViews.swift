// 工作站使用账号授权的通道，设备目录和每个会话各自持有独立的导航与草稿。
import SwiftUI
import MaiChatCore
import PhotosUI
import QuickLook
import UniformTypeIdentifiers

// The avatar counts sessions in the last complete directory. The separate trailing
// unread badge continues to count messages across this computer's sessions.
struct StudioDeviceAvatar: View {
    let platform: String
    let sessionCount: Int
    var online = true

    private var colors: [Color] {
        if !online { return [Color(white: 189.0 / 255), Color(white: 137.0 / 255)] }
        switch platform.lowercased() {
        case "mac", "macos":
            return [Color(red: 0.40, green: 0.43, blue: 0.51), Color(red: 0.10, green: 0.12, blue: 0.17)]
        case "windows":
            return [Color(red: 0.09, green: 0.67, blue: 1), Color(red: 0.02, green: 0.31, blue: 0.86)]
        default:
            return [Color(red: 0.10, green: 0.68, blue: 0.59), Color(red: 0.02, green: 0.35, blue: 0.35)]
        }
    }

    @ViewBuilder private var glyph: some View {
        switch platform.lowercased() {
        case "mac", "macos":
            Image(systemName: "apple.logo").resizable().scaledToFit()
                .frame(height: sessionCount == 0 ? 24 : 22)
        case "windows":
            let edge: CGFloat = sessionCount == 0 ? 10 : 9
            VStack(spacing: 2) {
                ForEach(0..<2, id: \.self) { _ in
                    HStack(spacing: 2) {
                        Rectangle().frame(width: edge, height: edge)
                        Rectangle().frame(width: edge, height: edge)
                    }
                }
            }
        default:
            Image(systemName: "desktopcomputer").font(.system(size: 20, weight: .medium))
        }
    }

    var body: some View {
        RoundedRectangle(cornerRadius: 10, style: .continuous)
            .fill(LinearGradient(colors: colors, startPoint: .topLeading, endPoint: .bottomTrailing))
            .frame(width: 40, height: 40)
            .overlay {
                glyph.foregroundStyle(.white)
                    .offset(x: sessionCount == 0 ? 0 : -2, y: sessionCount == 0 ? 0 : -2)
            }
            .overlay(alignment: .bottomTrailing) {
                if sessionCount > 0 {
                    Text(String(sessionCount))
                        .font(.system(size: 11, weight: .bold, design: .rounded))
                        .lineLimit(1)
                        .minimumScaleFactor(0.7)
                        .foregroundStyle(colors[1])
                        .padding(.horizontal, 3)
                        .frame(minWidth: 16, maxWidth: sessionCount > 999 ? 38 : nil, minHeight: 16)
                        .background(.white, in: Capsule())
                        .overlay(Capsule().stroke(colors[1].opacity(0.38), lineWidth: 1))
                        .offset(x: 2, y: 2)
                }
            }
            .accessibilityElement(children: .ignore)
            .accessibilityLabel(platform + (sessionCount > 0 ? " · \(sessionCount) 个会话" : ""))
    }
}

// The directory owns the roster. Tapping a friend opens only that
// installation's sessions, without another device-selection screen.
struct StudioFriendRows: View {
    let nickname: String
    @ObservedObject var inbox: StudioInbox

    var body: some View {
        ForEach(inbox.friends) { friend in
            let device = friend.device
            let count = inbox.unread.filter { $0.key.device == device.id }.values.reduce(0, +)
            NavigationLink {
                StudioSessionsView(nickname: nickname, inbox: inbox, device: device)
            } label: {
                ContactRow(contact: RemoteIMContact(userID: device.imUserId, displayName: inbox.friendName(device, nickname: nickname)),
                           selected: false, presenceStatus: .unknown,
                           studioAvatar: StudioDeviceAvatar(platform: device.avatarPlatform,
                                                            sessionCount: friend.sessionCount, online: device.active), unreadCount: count)
            }
            .listRowInsets(EdgeInsets(top: 0, leading: 16, bottom: 0, trailing: 16))
            .listRowSeparator(.hidden)
            .accessibilityIdentifier("studio-friend-" + device.id)
        }
    }
}

// Match MaiStudio's own glyphs, retaining the stable robot for older catalogs.
private struct StudioAgentIcon: View {
    let agent: StudioInbox.Agent?
    let sessionID: String

    var body: some View {
        switch agent {
        case .codex:
            Image("StudioCodex").renderingMode(.template).resizable().scaledToFit()
                .foregroundStyle(.primary).frame(width: 26, height: 26)
                .frame(width: 36, height: 36).accessibilityLabel("Codex")
        case .antigravity:
            Image("StudioAntigravity").renderingMode(.original).resizable().scaledToFit()
                .frame(width: 26, height: 26).frame(width: 36, height: 36)
                .accessibilityLabel("Antigravity")
        case nil:
            StudioSessionIcon(sessionID: sessionID).accessibilityHidden(true)
        }
    }
}

struct StudioSessionIcon: View {
    let sessionID: String
    var size: CGFloat = 36

    private func color(_ rgb: UInt32) -> Color {
        Color(.sRGB, red: Double(rgb >> 16) / 255, green: Double((rgb >> 8) & 255) / 255,
              blue: Double(rgb & 255) / 255)
    }

    var body: some View {
        let palette = maiStudioSessionColors(sessionID)
        let shell = color(palette.foreground)
        RoundedRectangle(cornerRadius: size * 10 / 36, style: .continuous)
            .fill(color(palette.background))
            .frame(width: size, height: size)
            .overlay {
                Canvas { context, size in
                    context.scaleBy(x: size.width / 32, y: size.height / 32)
                    func part(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ r: CGFloat, _ fill: Color) {
                        let rect = CGRect(x: x, y: y, width: w, height: h)
                        context.fill(Path(roundedRect: rect, cornerRadius: r), with: .color(fill))
                    }
                    part(15, 4, 2, 6, 0, shell)
                    part(13.6, 1.6, 4.8, 4.8, 2.4, shell)
                    part(3, 8, 26, 20, 8, shell)
                    part(0, 14, 32, 8, 3, shell)
                    part(6, 12, 20, 12, 6, color(0x142249).opacity(0.62))
                    part(10.75, 15.35, 2.5, 5.5, 1.25, .white)
                    part(18.75, 15.35, 2.5, 5.5, 1.25, .white)
                }.frame(width: size * 5 / 6, height: size * 5 / 6)
            }
    }
}

// A recent item points back to the original device and session. Never add
// a workstation to the friend store or copy its messages into ordinary IM.
struct StudioRecent: Identifiable {
    let address: StudioInbox.Address
    let device: StudioRoster.Device
    let sessionCount: Int
    let title: String
    let preview: MarkdownConversationPreview.Source
    let date: Date
    let unread: Int
    var id: String { "studio/" + address.device + "/" + address.session }
}

extension StudioInbox {
    var recentItems: [StudioRecent] {
        let known = Dictionary(uniqueKeysWithValues: friends.map { ($0.id, ($0, displaySessions($0.id))) })
        return displayTurns.keys.compactMap { address in
            guard let (friend, titles) = known[address.device], titles[address.session] != nil,
                  let latest = lines(at:address).last else { return nil }
            let date = latest.date
            let text = latest.preview
            let computer = friend.device.deviceName.isEmpty ? friend.device.platform : friend.device.deviceName
            let title = displayTitle(address) + " · " + computer
            // Truncating before parsing can leave an unmatched emphasis marker.
            let preview: MarkdownConversationPreview.Source
            if latest.file == nil && latest.pending == nil && latest.card == nil {
                preview = .markdown(text)
            } else {
                preview = .literal(String(text.prefix(160)).split(whereSeparator: { $0.isWhitespace }).joined(separator: " "))
            }
            return StudioRecent(address: address, device: friend.device, sessionCount: friend.sessionCount,
                title: title, preview: preview, date: date, unread: unread[address] ?? 0)
        }
    }
}

// Both entry points use StudioConversationView, including draft restoration,
// per-installation authorization, file transfer, receipts and read handling.
struct StudioRecentDetail: View {
    @ObservedObject var inbox: StudioInbox
    let item: StudioRecent
    let deliveredAt: Date?
    let back: () -> Void

    private var available: Bool {
        inbox.displayDevices.contains { $0.sameInstallation(item.device) } &&
            inbox.displaySessions(item.address.device)[item.address.session] != nil
    }

    var body: some View {
        if available {
            StudioConversationView(inbox: inbox, address: item.address, deliveredAt: deliveredAt, back: back)
                .equatable()
        } else {
            Color.clear.onAppear(perform: back)
        }
    }
}

private struct StudioSessionsView: View {
    let nickname: String
    @ObservedObject var inbox: StudioInbox
    let device: StudioRoster.Device
    @State private var confirmLogout: StudioHistory.Source?
    @State private var revoking = false
    @State private var revokeError = false
    @EnvironmentObject private var appState: RemoteIMAppState
    @Environment(\.dismiss) private var dismiss
    @State private var selected: String?
    @State private var visit = UUID()

    private var online: Bool {
        inbox.devices.contains { $0.sameInstallation(device) && $0.active }
    }
    // 与消息页复用相同的交互式返回控制器。弹栈只撤下会话，目录仍在好友列表之上。
    private var detail: AnyView? {
        guard let selected else { return nil }
        let address = StudioSessionFrame.Address(device: device.id, session: selected)
        return AnyView(StudioConversationView(inbox: inbox, address: address, back: { self.selected = nil })
            .equatable().id(visit).environmentObject(appState))
    }

    private var directory: some View {
        let titles = inbox.displaySessions(device.id)
        return List {
            if !online {
                Text(inbox.hasServerDirectory(device.id)
                    ? "MaiStudio 离线，显示上次同步的会话。" : "正在显示本机历史，MaiStudio 登录后同步。")
            } else if titles.isEmpty {
                if inbox.loading(device.id) {
                    ProgressView("正在获取会话").accessibilityIdentifier("studio-loading")
                } else if let error = inbox.errors[device.id] {
                    Text(error)
                } else {
                    Text("请先在电脑上新建会话。")
                }
            }
            ForEach(titles.keys.sorted(), id: \.self) { key in
                let address = StudioSessionFrame.Address(device: device.id, session: key)
                let count = inbox.unread[address] ?? 0
                Button {
                    visit = UUID()
                    selected = key
                } label: {
                    HStack(spacing: 12) {
                        StudioAgentIcon(agent: inbox.agent(at: address), sessionID: key)
                        Text(verbatim: inbox.displayTitle(address))
                            .font(AppTypography.body)
                            .lineLimit(2)
                            .truncationMode(.middle)
                            .multilineTextAlignment(.leading)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        // The system list badge sits outside the chevron. Keep
                        // our IM badge inside the row so all arrows align.
                        if count > 0 { RemoteIMUnreadBadge(count: count).fixedSize() }
                        Image(systemName: "chevron.right")
                            .font(AppTypography.metadata.weight(.semibold))
                            .foregroundStyle(AppAppearance.secondary)
                            .accessibilityHidden(true)
                    }
                    .contentShape(Rectangle())
                    .foregroundStyle(.primary)
                    .padding(.vertical, 4)
                }
                .accessibilityIdentifier("studio-session-" + key)
            }
            if let source = inbox.sources[device.id], source.imUserId == device.imUserId,
               source.persistent, inbox.revokeLogin != nil {
                // Keep session navigation separate from account revocation.
                Section {
                    Button(role: .destructive) { confirmLogout = source } label: {
                        Text("退出这台电脑的 MaiStudio")
                            .foregroundStyle(AppAppearance.danger)
                            .frame(maxWidth: .infinity)
                    }
                    .disabled(revoking)
                }
            }
        }
        .safeAreaInset(edge: .top, spacing: 0) {
            ConversationPageHeader(title: inbox.friendName(device, nickname: nickname),
                                   backLabel: "返回好友列表", back: { dismiss() }) {
                Color.clear.frame(width: 36, height: 34).accessibilityHidden(true)
            }
        }
        .alert("退出这台电脑的 MaiStudio？", isPresented: Binding(
            get: { confirmLogout != nil }, set: { if !$0 { confirmLogout = nil } }),
            presenting: confirmLogout) { source in
            Button("退出登录", role: .destructive) {
                revoking = true
                Task {
                    defer { revoking = false }
                    do { try await inbox.revokeLogin?(source) } catch { revokeError = true }
                }
            }
            Button("取消", role: .cancel) {}
        } message: { _ in Text("电脑需重新扫码登录。此授权下的云端回复将不再显示。") }
        .alert("退出失败，请稍后重试", isPresented: $revokeError) { Button("好") {} }
    }

    var body: some View {
        ChatNavigationHost(root: AnyView(directory), detail: detail, selectionID: selected,
                           onPop: { selected = nil })
        // Keep one full-height canvas throughout the inner UIKit push/pop.
        // Toggling the outer navigation bar resizes the incoming composer
        // again at the end of the transition. Each page owns its own header.
        .ignoresSafeArea(.container, edges: .bottom)
        .background(AppAppearance.page, ignoresSafeAreaEdges: [.top, .bottom])
        .toolbar(.hidden, for: .navigationBar)
        .onChange(of: inbox.displaySessions(device.id)) { titles in
            if let selected, titles[selected] == nil { self.selected = nil }
        }
        // Live snapshots update in place. Only request a missing directory on entry.
        .onAppear { inbox.list(device.id) }
    }
}

// Reuse the Creator permission presentation. The command is literal text,
// never Markdown, and only the opaque decision travels back to Studio.
private struct StudioCommandCard: View {
    let review: StudioInbox.CommandReview
    @ObservedObject var inbox: StudioInbox
    @State private var toolState = ConversationToolCardState()
    @State private var failed = false

    var body: some View {
        let current = { @MainActor in inbox.review(at:review.address) == review }
        var actions = ConversationMessageActions(bindingID:review.id,isCurrent:current)
        actions.decidePermission = { target, choice in
            guard current(), target == review.id, ["deny","allow_once"].contains(choice) else { return false }
            failed = false
            do {
                try await inbox.decide(review,allow:choice == "allow_once")
                return true
            } catch {
                if current() { failed = true }
                return false
            }
        }
        let card = review.card
        let permission = ConversationMessagePresentation.Permission(targetID:review.id,choices:[
            .init(id:"deny",title:"拒绝",kind:.reject),
            .init(id:"allow_once",title:"允许一次",kind:.approve)
        ],state:inbox.submittedReviews.contains(review.id) ? .sent : .available,
          title:"允许执行命令？",summary:card.reason ?? "",request:card.command,
          details:card.cwd.map { "工作目录：" + $0 } ?? "")
        return VStack(alignment:.leading,spacing:4) {
            ConversationMessageView(value:.init(id:review.id,messageID:review.id,outgoing:false,
                originalText:card.command,content:.permission(permission)),actions:actions,toolState:$toolState)
            if failed {
                Text("审批未送达，请重试或在电脑上处理。").font(AppTypography.metadata).foregroundStyle(.red)
            }
        }
        .accessibilityIdentifier("studio-command-approval")
        .task(id:review.id) {
            while !Task.isCancelled && review.expires > Date() {
                try? await Task.sleep(for:.seconds(min(660,max(0,review.expires.timeIntervalSinceNow))))
            }
            if !Task.isCancelled { inbox.expireReview(review) }
        }
    }
}

private struct StudioConversationView: View, Equatable {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var scenePhase
    // Both parents observe the live inbox for removals and authorization.
    // Compare only this room before rebuilding the timeline and composer.
    // Each visit has a separate view identity and owns its back action.
    let inbox: StudioInbox
    let address: StudioSessionFrame.Address
    let deliveredAt: Date?
    let back: (() -> Void)?
    private let revision: StudioInbox.RoomRevision

    init(inbox: StudioInbox, address: StudioSessionFrame.Address, deliveredAt: Date? = nil,
         back: (() -> Void)? = nil) {
        self.inbox = inbox
        self.address = address
        self.deliveredAt = deliveredAt
        self.back = back
        revision = inbox.roomRevision(at: address)
    }

    nonisolated static func == (lhs: Self, rhs: Self) -> Bool {
        lhs.inbox === rhs.inbox && lhs.address == rhs.address &&
            lhs.deliveredAt == rhs.deliveredAt && lhs.revision == rhs.revision
    }
    @State private var historyWindow = ConversationHistoryWindow()
    @State private var readingTail: UUID?
    @State private var returnedToLatest = false
    @State private var sending = false
    @State private var failure: String?
    @State private var choosingFile = false
    @State private var preparing = false
    @State private var attachment: StudioFile?
    @State private var preview: URL?
    @State private var exporting: StudioFile?

    private func card(_ file: StudioFile) -> some View {
        HStack {
            Button { preview = file.url } label: {
                Label(file.info.name, systemImage: file.info.kind == "image" ? "photo" : "doc")
                    .lineLimit(2).multilineTextAlignment(.leading)
            }.accessibilityIdentifier("studio-preview")
            Spacer()
            Text(ByteCountFormatter.string(fromByteCount: Int64(file.info.size), countStyle: .file))
                .font(.caption).foregroundStyle(.secondary)
            Button { exporting = file } label: {
                Image(systemName: "square.and.arrow.down").accessibilityLabel("存储到文件")
            }.accessibilityIdentifier("studio-save")
        }.buttonStyle(.borderless)
            .padding(10).background(.quaternary, in: RoundedRectangle(cornerRadius: 12))
    }

    @StateObject private var input = RemoteIMDraftState()
    @State private var showingPanel = false
    @State private var loaded = false

    private var online: Bool {
        inbox.devices.contains { $0.id == address.device && $0.active }
    }

    private var canSend: Bool { inbox.sessions[address.device]?[address.session] != nil && (online || inbox.hasServerDirectory(address.device)) }

    private func saveDraft(editing: Bool = false) {
        guard loaded else { return }
        inbox.setDraft(input.text, file: attachment, at: address, editing: editing)
    }

    private func send() {
        guard !sending, !preparing, attachment != nil ||
            !input.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
        let text = input.text, selected = attachment
        sending = true
        failure = nil
        Task {
            defer { sending = false }
            do {
                try await inbox.input(address, text: text, file: selected)
                if input.text == text { input.text = "" }
                attachment = nil
                saveDraft()
            } catch { failure = error.localizedDescription }
        }
    }

    // Keep retries separate from send(): the user may already be editing another draft.
    private func retry(_ id: UUID) {
        guard !sending, !preparing else { return }
        sending = true
        failure = nil
        Task {
            defer { sending = false }
            do { try await inbox.retry(id, at: address) }
            catch { failure = error.localizedDescription }
        }
    }

    // Both picker and camera have already confirmed the media. Never promote
    // it to a document draft or submit text the user is still editing.
    private func sendMedia(_ load: () async throws -> StudioFile) async throws {
        guard !sending, !preparing, attachment == nil, canSend,
              let device = inbox.devices.first(where: { $0.id == address.device })
        else { throw StudioFileError.invalid }
        failure = nil
        preparing = true
        defer { preparing = false; sending = false }
        let file = try await load()
        guard !Task.isCancelled, canSend, inbox.devices.contains(where: { $0.sameAuthorization(device) })
        else { throw StudioFileError.invalid }
        preparing = false
        sending = true
        try await inbox.input(address, text: "", file: file)
    }

    private func sendCapture(_ url: URL, image: Bool) async throws {
        try await sendMedia {
            try await RemoteIMBackgroundWork.file { try StudioFile.importing(url, image: image) }
        }
    }

    private func sendPickedMedia(_ item: PhotosPickerItem, device: StudioRoster.Device) async throws {
        // A later item in a batch can start after a reconnect. Compare against
        // the grant from picker presentation, not the re-rendered composer.
        guard inbox.devices.contains(where: { $0.sameAuthorization(device) }) else {
            throw CancellationError()
        }
        try await sendMedia {
            guard let original = try await item.loadTransferable(type: StudioOriginal.self)
            else { throw StudioFileError.image }
            return original.file
        }
    }

    // Keep the text draft intact when the user releases the voice button.
    // The recording follows the existing authenticated file route and receipt ID.
    private func sendVoice(_ recording: RemoteIMVoiceRecording) async {
        defer { try? FileManager.default.removeItem(at: recording.fileURL) }
        guard !sending, !preparing, attachment == nil,
              let peer = inbox.devices.first(where: { $0.id == address.device && canSend }) else { return }
        sending = true
        failure = nil
        defer { sending = false }
        do {
            let file = try await Task.detached(priority: .userInitiated) {
                try StudioFile.voice(recording)
            }.value
            guard !Task.isCancelled, canSend, inbox.devices.contains(where: { $0.sameAuthorization(peer) })
            else { throw StudioFileError.invalid }
            try await inbox.input(address, text: "", file: file)
        } catch { failure = error.localizedDescription }
    }

    // Standard IM uses stable row IDs for selection, scroll anchoring and
    // previews. Each attachment and final response gets its own identity.
    private func message(_ line: StudioInbox.Line) -> RemoteIMMessage {
        let file = line.file
        let out = line.outgoing
        // Legacy upload instructions are not user-authored captions.
        let hidden = out && (file.map {
            $0.voiceDuration != nil || ($0.info.kind == "image" && line.text == "请查看图片") ||
                ($0.info.kind == "file" && line.text == "请查看文件")
        } ?? false)
        let text = hidden ? "" : line.text
        var photo: RemoteIMImageAttachment?
        var document: RemoteIMFileAttachment?
        var voice: RemoteIMVoiceAttachment?
        if let file {
            if let seconds = file.voiceDuration {
                voice = .init(localFilePath: file.url.path, durationSeconds: seconds)
            } else if file.info.kind == "image" {
                photo = .init(localFilePath: file.url.path, sizeBytes: file.info.size)
            } else {
                document = .init(localFilePath: file.url.path, fileName: file.info.name,
                                 mimeType: UTType(filenameExtension: file.url.pathExtension)?.preferredMIMEType
                                    ?? "application/octet-stream", sizeBytes: file.info.size)
            }
        }
        let peer = address.device + "/" + address.session
        return .init(id: line.id, fromUserID: out ? "owner" : peer, toUserID: out ? peer : "owner",
                          text: text, mediaCaption: file == nil || text.isEmpty || voice != nil ? nil : text,
                          voiceAttachment: voice, imageAttachment: photo, fileAttachment: document,
                          toolCard: line.card.flatMap { RemoteIMToolCard(canonicalJSON: $0) },
                          direction: out ? .outgoing : .incoming, status: out ? (line.deliveryFailed ? .failed : .sent) : .received,
                          createdAt: line.date)
    }

    // Use IM's background Markdown preparation before extending the window.
    // A placeholder and a finished row can have different heights. Replacing
    // a page of placeholders after anchor restoration moves the reader.
    private func loadEarlier(before first: UUID?) async {
        let lines = inbox.lines(at: address)
        guard let first, let boundary = lines.lastIndex(where: { $0.id == first }),
              boundary > 0 else { return }
        let window = historyWindow
        let page = ConversationHistoryWindow().imPage(lines[..<boundary].lazy.map(message))
        do {
            try await MarkdownPreparation.prepare(page.map(\.text))
        } catch is CancellationError { return }
        catch { /* A cache miss can still be rendered by the individual row. */ }
        // Only advance the limit. The view always reads current, authorized
        // rows, even if delivery or revocation raced the background parse.
        guard !Task.isCancelled, historyWindow == window else { return }
        historyWindow.extend()
    }

    // Bound a notification visit just like an IM search hit. A notification
    // about yesterday must not render every newer message to reach its target.
    private func pageEnd(_ lines: [StudioInbox.Line]) -> Int {
        guard !returnedToLatest, let deliveredAt, lines.count > ConversationHistoryWindow.pageSize,
              let index = lines.indices.lazy.filter({
                  !lines[$0].outgoing && lines[$0].card == nil
              }).min(by: {
                  abs(lines[$0].date.timeIntervalSince(deliveredAt)) < abs(lines[$1].date.timeIntervalSince(deliveredAt))
              }), index < lines.count - ConversationHistoryWindow.pageSize else { return lines.count }
        return index + 1
    }

    // Studio owns task state and timestamps only. The shared IM timeline
    // places and animates the activity immediately after the latest message.
    private func activity(for turn: StudioInbox.Turn?) -> RemoteIMActivitySignal? {
        guard let turn else { return nil }
        let waiting = turn.status == "请在电脑上审批" || turn.status == "请在电脑上回答"
        return RemoteIMActivitySignal(activityID: turn.localID.uuidString,
            kind: waiting ? .machineWaiting : (turn.usingTool == true ? .machineTool : .machineWorking),
            active: true, ttlMilliseconds: 30000,
            startedAtMilliseconds: Int64((turn.phaseStarted ?? turn.date).timeIntervalSince1970 * 1000),
            taskStartedAtMilliseconds: Int64(turn.date.timeIntervalSince1970 * 1000))
    }

    var body: some View {
        // Use the same merged snapshot for rows and progress. A follow-up
        // accepted by the server must not hide a previous task. A recovered final
        // must stop it even if the live result was missed.
        let pending = online ? inbox.pending(at:address) : []
        let active = pending.last { ["已接收", "执行中", "请在电脑上审批", "请在电脑上回答"].contains($0.status) }
        let lines = inbox.lines(at:address)
        let end = pageEnd(lines)
        let visible = historyWindow.imPage(lines[..<end], readingThrough: readingTail, id: \.id, message: message)
        StudioIMDetail(peer: "studio/" + address.device + "/" + address.session, messages: visible,
                       hasEarlier: visible.count < end,
                       loadEarlier: { [first = visible.first?.id] in await loadEarlier(before: first) },
                       hasNewer: end < lines.count, showLatest: {
                           returnedToLatest = true
                           historyWindow = ConversationHistoryWindow()
                       },
                       deliveredAt: deliveredAt, activity: activity(for: active), readingTail: $readingTail, draft: input, panel: $showingPanel,
                       actions: StudioComposerActions(
                        voice: sendVoice, submit: send, retry: retry, changed: { saveDraft(editing: true) },
                        pickedMedia: sendPickedMedia, mediaDevice: inbox.devices.first { $0.id == address.device },
                        file: { choosingFile = true },
                        busy: sending || preparing || !canSend, hasAttachment: attachment != nil, capture: sendCapture)) {
            VStack(spacing: 6) {
                if preparing { ProgressView("正在读取原件") }
                if let failure = failure ?? inbox.storageError {
                    Text(failure).font(.caption).foregroundStyle(.red)
                }
                if inbox.sessions[address.device]?[address.session] == nil {
                    Text("仅显示已同步的回复。").font(AppTypography.metadata)
                } else if !online && !inbox.hasServerDirectory(address.device) {
                    Text("当前为本机历史，MaiStudio 登录后可发送。").font(AppTypography.metadata)
                } else if !online, let expiry = inbox.turns[address]?.last?.queuedUntil {
                    // An accepted offline input needs no banner or peer receipt.
                    // Keep the real deadline visible only once the queue has expired.
                    let deadline = Date(timeIntervalSince1970: Double(expiry) / 1000)
                    TimelineView(.explicit([.now, deadline])) { tick in
                        if tick.date >= deadline {
                            Text("待发消息已过期。").font(AppTypography.metadata)
                        }
                    }
                } else if online, let review = inbox.review(at:address) {
                    StudioCommandCard(review:review,inbox:inbox)
                        .fixedSize(horizontal:false,vertical:true).id(review.id)
                } else if let pending = pending.last,
                          ["请在电脑上审批", "请在电脑上回答"].contains(pending.status) {
                    Text(pending.status).font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                }
                if let attachment {
                    HStack {
                        card(attachment)
                        Button("发送", action: send).disabled(sending || preparing || !canSend)
                            .accessibilityIdentifier("studio-send")
                        Button { self.attachment = nil; failure = nil } label: {
                            Image(systemName: "xmark.circle").accessibilityLabel("移除附件")
                        }.disabled(sending)
                    }
                }
                if let failed = inbox.turns[address]?.lazy.flatMap(\.attachments).first(where: { $0.retry != nil }) {
                    Button("重新下载 " + failed.info.name) { inbox.fetch(address, id: failed.id) }
                }
                #if DEBUG && targetEnvironment(simulator)
                if showingPanel && ProcessInfo.processInfo.arguments.contains("--studio-loopback-ui-test") {
                    if let encoded = ProcessInfo.processInfo.environment["MAICHAT_TEST_VOICE"],
                       let bytes = Data(base64Encoded: encoded) {
                        Button("联调语音") {
                            let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".m4a")
                            do {
                                try bytes.write(to: url)
                                showingPanel = false
                                Task { await sendVoice(.init(fileURL: url, durationSeconds: 1)) }
                            } catch { failure = error.localizedDescription }
                        }
                    }
                    Button("联调文件") {
                        do {
                            let bytes = Data("本地附件".utf8)
                            let file = try StudioFile(.init(kind: "file", name: "联调.txt", size: bytes.count))
                            try bytes.write(to: file.url)
                            attachment = file
                            showingPanel = false
                        } catch { failure = error.localizedDescription }
                    }
                }
                #endif
            }.padding(.horizontal)
        }
        .toolbar(.hidden, for: .navigationBar)
        .safeAreaInset(edge: .top, spacing: 0) {
            // Resolve the actual host even for a history-only room. The room UUID
            // still chooses the robot in the directory, never the title logo.
            ConversationPageHeader(title: inbox.displayTitle(address),
                studioAvatar: StudioDeviceAvatar(platform: inbox.devices.first { $0.id == address.device }?.avatarPlatform
                    ?? inbox.sources[address.device]?.platform ?? "", sessionCount: 0, online: online),
                back: { if let back { back() } else { dismiss() } }) {
                Color.clear.frame(width: 36, height: 34).accessibilityHidden(true)
            }
        }
        .quickLookPreview($preview)
        .sheet(item: $exporting) { StudioExport(file: $0) }
        .fileImporter(isPresented: $choosingFile, allowedContentTypes: [.data]) { result in
            guard case let .success(url) = result else {
                if case let .failure(error) = result { failure = error.localizedDescription }
                return
            }
            preparing = true
            Task {
                defer { preparing = false }
                do {
                    attachment = try await Task.detached(priority: .userInitiated) {
                        try StudioFile.importing(url, image: false)
                    }.value
                    failure = nil
                } catch { failure = error.localizedDescription }
            }
        }
        .onAppear {
            if !loaded {
                let existing = inbox.draft(address)
                input.text = existing.text
                attachment = existing.file
                loaded = true
            }
            inbox.reading(address)
        }
        .onChange(of: attachment?.id) { _ in saveDraft() }
        .onChange(of: scenePhase) { phase in
            if phase != .active { saveDraft() }
            inbox.reading(phase == .active ? address : nil)
        }
        .onDisappear { saveDraft(); inbox.reading(nil) }
    }
}

// 文件表示只在导入回调期间可用。先复制原件，再向界面交付引用，不经 UIImage 重编码。
private struct StudioOriginal: Transferable {
    let file: StudioFile
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(importedContentType: .image) { received in
            StudioOriginal(file: try StudioFile.importing(received.file, image: true))
        }
        FileRepresentation(importedContentType: .movie) { received in
            StudioOriginal(file: try StudioFile.importing(received.file, image: false))
        }
    }
}

private struct StudioExport: UIViewControllerRepresentable {
    let file: StudioFile
    func makeUIViewController(context: Context) -> UIDocumentPickerViewController {
        UIDocumentPickerViewController(forExporting: [file.url], asCopy: true)
    }
    func updateUIViewController(_ controller: UIDocumentPickerViewController, context: Context) {}
}
