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

    private var colors: [Color] {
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
                                                            sessionCount: friend.sessionCount), unreadCount: count)
            }
            .listRowInsets(EdgeInsets(top: 0, leading: 16, bottom: 0, trailing: 16))
            .listRowSeparator(.hidden)
            .accessibilityIdentifier("studio-friend-" + device.id)
        }
    }
}

// Use the Session's wire ID, just as MaiStudio does. Render at the display
// scale, leaving the title and unread count as the accessible content.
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
    let preview: String
    let date: Date
    let unread: Int
    var id: String { "studio/" + address.device + "/" + address.session }
}

extension StudioInbox {
    var recentItems: [StudioRecent] {
        // Scan the synchronized history once per device, not once per row.
        let known = Dictionary(uniqueKeysWithValues: friends.map { ($0.id, ($0, displaySessions($0.id))) })
        return displayTurns.compactMap { address, history in
            guard let (friend, titles) = known[address.device], titles[address.session] != nil
            else { return nil }
            var latest: (Date, String, Bool)?
            func include(_ date: Date, _ text: String, outgoing: Bool = false) {
                if let latest, latest.0 > date || (latest.0 == date && !latest.2 && outgoing) { return }
                latest = (date, text, outgoing)
            }
            // A reply or incoming file may belong to an earlier input.
            for turn in history {
                if !turn.standalone {
                    if let file = turn.upload {
                        let label = file.voiceDuration != nil ? "[语音]" :
                            file.info.kind == "image" ? "[图片]" : "[文件] " + file.info.name
                        include(turn.date, label, outgoing: true)
                    } else { include(turn.date, turn.input, outgoing: true) }
                }
                for attachment in turn.attachments {
                    let label = attachment.file?.voiceDuration != nil ? "[语音]" :
                        attachment.info.kind == "image" ? "[图片]" : "[文件] " + attachment.info.name
                    include(attachment.date, label)
                }
                for (_,text,date) in turn.publicReplies { include(date,text) }
                if let result = turn.visibleResponse { include(turn.replyDate ?? turn.date, result) }
            }
            guard let (date, text, _) = latest else { return nil }
            let computer = friend.device.deviceName.isEmpty ? friend.device.platform : friend.device.deviceName
            let title = displayTitle(address) + " · " + computer
            let preview = String(text.prefix(160)).split(whereSeparator: { $0.isWhitespace }).joined(separator: " ")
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
            .id(visit).environmentObject(appState))
    }

    private var directory: some View {
        List {
            if !online {
                Text(inbox.errors[device.id] ?? (inbox.hasServerDirectory(device.id)
                    ? "MaiStudio 离线，显示上次同步的会话。" : "正在显示本机历史，MaiStudio 登录后同步。"))
            } else if inbox.loading(device.id) && inbox.sessions[device.id] == nil {
                ProgressView("正在获取会话").accessibilityIdentifier("studio-loading")
            } else if let error = inbox.errors[device.id] {
                Text(error)
            } else if inbox.displaySessions(device.id).isEmpty {
                Text("请先在电脑上新建会话。")
            }
            ForEach(inbox.displaySessions(device.id).keys.sorted(), id: \.self) { key in
                let address = StudioSessionFrame.Address(device: device.id, session: key)
                let count = inbox.unread[address] ?? 0
                Button {
                    visit = UUID()
                    selected = key
                } label: {
                    HStack(spacing: 12) {
                        StudioSessionIcon(sessionID: key).accessibilityHidden(true)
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
        // Match the ordinary IM navigation canvas behind the status bar.
        .background(AppAppearance.page, ignoresSafeAreaEdges: [.top, .bottom])
        .toolbar(selected == nil ? .visible : .hidden, for: .navigationBar)
        .onChange(of: inbox.displaySessions(device.id)) { titles in
            if let selected, titles[selected] == nil { self.selected = nil }
        }
        .navigationTitle(inbox.friendName(device, nickname: nickname))
        .navigationBarTitleDisplayMode(.inline)
        // Live snapshots update in place. Only request a missing directory on entry.
        .onAppear { inbox.list(device.id) }
    }
}

private struct StudioConversationView: View {
    @Environment(\.dismiss) private var dismiss
    @Environment(\.scenePhase) private var scenePhase
    @ObservedObject var inbox: StudioInbox
    let address: StudioSessionFrame.Address
    var deliveredAt: Date? = nil
    var back: (() -> Void)? = nil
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

    private func saveDraft() {
        guard loaded else { return }
        inbox.setDraft(input.text, file: attachment, at: address)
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
    private func messages(for turns: [StudioInbox.Turn]) -> [RemoteIMMessage] {
        var rows: [RemoteIMMessage] = []
        func append(_ id: UUID, _ text: String, _ date: Date, _ file: StudioFile?, out: Bool = false,
                    card: String? = nil) {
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
            rows.append(.init(id: id, fromUserID: out ? "owner" : peer, toUserID: out ? peer : "owner",
                              text: text, mediaCaption: file == nil || text.isEmpty || voice != nil ? nil : text,
                              voiceAttachment: voice, imageAttachment: photo, fileAttachment: document,
                              toolCard: card.flatMap { RemoteIMToolCard(canonicalJSON: $0) },
                              direction: out ? .outgoing : .incoming, status: out ? .sent : .received, createdAt: date))
        }
        for turn in turns {
            if !turn.standalone {
                // Protocol instructions and task status are not user text.
                // Also project previously persisted voice turns as plain audio.
                let hidden = turn.upload.map { file in
                    file.voiceDuration != nil || (file.info.kind == "image" && turn.input == "请查看图片") ||
                        (file.info.kind == "file" && turn.input == "请查看文件")
                } ?? false
                append(turn.localID, hidden ? "" : turn.input, turn.date, turn.upload, out: true)
            }
            for item in turn.attachments {
                let suffix = item.file == nil ? "\n" + (item.error ?? "正在下载 " + item.info.name) : ""
                append(item.localID, item.text + suffix, item.date, item.file)
            }
            // The normal chat surface handles the same card as a Multi-AI Code reply.
            let cards = turn.toolCards
            for (id,text,date) in turn.publicReplies { append(id,text,date,nil,card:cards[id]) }
            if let result = turn.visibleResponse { append(turn.replyID, result, turn.replyDate ?? turn.date, nil) }
        }
        // Match the recent preview: tied inputs precede their replies.
        return rows.sorted {
            if $0.createdAt != $1.createdAt { return $0.createdAt < $1.createdAt }
            return $0.direction == .outgoing && $1.direction == .incoming
        }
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
        // awaiting receipt must not hide a previous task. A recovered final
        // must stop it even if the live result was missed.
        let turns = inbox.displayTurns[address] ?? []
        let pending = online ? StudioInbox.pendingTurns(in: turns) : []
        let active = pending.last { ["已接收", "执行中", "请在电脑上审批", "请在电脑上回答"].contains($0.status) }
        StudioIMDetail(peer: "studio/" + address.device + "/" + address.session, messages: messages(for: turns),
                       deliveredAt: deliveredAt, activity: activity(for: active), draft: input, panel: $showingPanel,
                       actions: StudioComposerActions(
                        voice: sendVoice, submit: send, changed: saveDraft,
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
                } else if !online {
                    if inbox.hasServerDirectory(address.device) {
                        if let expiry = inbox.turns[address]?.last?.queuedUntil {
                            let deadline = Date(timeIntervalSince1970: Double(expiry) / 1000)
                            TimelineView(.explicit([.now, deadline])) { tick in
                                Text(tick.date >= deadline ? "待发消息已过期。" : "消息已排队，等待 MaiStudio 登录。")
                                    .font(AppTypography.metadata).accessibilityIdentifier("studio-queued")
                            }
                        } else {
                            Text("离线补发时限为文字 24 小时、附件 1 小时。").font(AppTypography.metadata)
                        }
                    } else {
                        Text("当前为本机历史，MaiStudio 登录后可发送。").font(AppTypography.metadata)
                    }
                } else if let pending = pending.last,
                          ["未确认送达", "请在电脑上审批", "请在电脑上回答"].contains(pending.status) {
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
                if let failed = inbox.turns[address]?.flatMap(\.attachments).first(where: { $0.retry != nil }) {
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
            ConversationPageHeader(title: inbox.displayTitle(address), studioSessionID: address.session,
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
