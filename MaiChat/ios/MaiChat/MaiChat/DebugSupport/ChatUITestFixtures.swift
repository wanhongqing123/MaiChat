// 测试宿主与素材仅供 Debug 使用，正式页面不在本文件实现。
#if DEBUG
import AVFoundation
import AVKit
import CoreTransferable
import CryptoKit
import ImageIO
import MaiChatCore
import Photos
import PhotosUI
import QuickLook
import QuartzCore
import SwiftUI
import UIKit
import UniformTypeIdentifiers
import WebKit

#if targetEnvironment(simulator)
@MainActor
struct GroupChatUITestRoot: View {
    @StateObject private var appState: RemoteIMAppState

    init() {
        let state = RemoteIMAppState(loadedSettings: StoredRemoteIMSettings(
            sdkAppID: nil, masterUserID: "sim-group-owner",
            contacts: [], reconnectOnLaunch: false
        ))
        state.configureGroupUITestFixture()
        _appState = StateObject(wrappedValue: state)
    }

    var body: some View {
        RootView()
            .environmentObject(appState)
            .overlay(alignment: .topLeading) {
                VStack(spacing: 5) {
                    Button("退群") {
                        guard let groupID = appState.selectedGroupID ?? appState.groups.first?.groupID
                        else { return }
                        appState.dropGroupForUITest(groupID: groupID)
                    }
                    .accessibilityIdentifier("fixture-drop-group")
                    Button("切号") { appState.switchOwnerForUITest() }
                        .accessibilityIdentifier("fixture-switch-owner")
                }
                .font(.system(size: 11, weight: .semibold))
                .padding(6)
                .background(Color.yellow.opacity(0.9),
                            in: RoundedRectangle(cornerRadius: 8))
                .padding(.leading, 4)
                .padding(.top, 100)
            }
    }
}

struct ChatAddFriendMenuUITestRoot: View {
    @State private var activeContact: RemoteIMContact?
    @State private var activeGroup: RemoteIMGroup?
    @State private var isShowingAddContact = false
    @State private var isShowingQRScanner = false
    @State private var pendingScannedFriendID: String?
    @StateObject private var appState = RemoteIMAppState(
        loadedSettings: StoredRemoteIMSettings(
            sdkAppID: nil, masterUserID: "im-add-friend-menu-test",
            contacts: [], reconnectOnLaunch: false
        )
    )

    var body: some View {
        ZStack {
            ChatView(
                activeContact: $activeContact,
                activeGroup: $activeGroup,
                showRemoteDesktop: {},
                showCreateGroup: {},
                showAddContact: {
                    appState.newContactUserID = ""
                    isShowingAddContact = true
                },
                showScanQRCode: {
                    isShowingQRScanner = true
                },
                bottomBar: AnyView(Text("消息页签").frame(height: 48))
            )

            if isShowingAddContact {
                AddContactDialog(isPresented: $isShowingAddContact)
                    .zIndex(10)
            }
        }
        .environmentObject(appState)
        .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
        .sheet(isPresented: $isShowingQRScanner, onDismiss: {
            guard let pendingScannedFriendID else { return }
            appState.newContactUserID = pendingScannedFriendID
            self.pendingScannedFriendID = nil
            isShowingAddContact = true
        }) {
            MaiChatQRScanSheet { userID in
                pendingScannedFriendID = userID
                isShowingQRScanner = false
            }
        }
    }
}

struct ChatLandscapeUITestRoot: View {
    @State private var activeContact: RemoteIMContact?
    @State private var activeGroup: RemoteIMGroup?
    @State private var installedLargeHistory = false
    @State private var expandedHistoryReady = false
    @State private var databaseHistoryReady = false
    @State private var olderPageReads: [Int] = []
    @StateObject private var appState = RemoteIMAppState(
        loadedSettings: StoredRemoteIMSettings(
            sdkAppID: nil, masterUserID: "im-layout-test",
            contacts: [RemoteIMContact(userID: "im-test-peer", displayName: "横屏测试联系人")],
            reconnectOnLaunch: false
        )
    )

    var body: some View {
        ChatView(activeContact: $activeContact, activeGroup: $activeGroup,
                 showRemoteDesktop: {}, showCreateGroup: {},
                 showAddContact: {},
                 showScanQRCode: {},
                 bottomBar: AnyView(Text("消息页签").frame(height: 48)))
            .environmentObject(appState)
            .onReceive(NotificationCenter.default.publisher(for: .init("OwnedHistorySQLLimit"))
                .receive(on: DispatchQueue.main)) { note in
                if let limit = note.object as? Int { olderPageReads.append(limit) }
            }
            .overlay(alignment: .bottomLeading) {
                if ProcessInfo.processInfo.environment["MAICHAT_OWNED_HISTORY_RESERVE"] == "1" {
                    Text("Reads").font(.caption2).allowsHitTesting(false)
                        .accessibilityIdentifier("owned-history-read-limits")
                        .accessibilityValue(olderPageReads.map(String.init).joined(separator: ","))
                }
            }
            .overlay(alignment: .topLeading) {
                if expandedHistoryReady {
                    Text("IM 历史已就绪")
                        .font(.caption2)
                        .accessibilityIdentifier("im-history-expanded-ready")
                }
                if databaseHistoryReady {
                    let visible = appState.visibleMessages(with: "im-test-peer")
                    Text("IM 已加载 \(RemoteIMToolTimelineProjection.rowCount(visible[...])) 条")
                        .font(.caption2)
                        .accessibilityIdentifier("im-history-page-count")
                        .accessibilityValue(String(visible.count))
                }
            }
            .overlay(alignment: .topTrailing) {
                if ProcessInfo.processInfo.environment["MAICHAT_IM_PAN_SAMPLE"] == "1" {
                    OwnedPanLabel().allowsHitTesting(false)
                        .onAppear { MessageScrollPositionReader.ownedPanBegan = { OwnedPanSample.shared.begin($0) } }
                        .onDisappear { MessageScrollPositionReader.ownedPanBegan = nil }
                }
                if ProcessInfo.processInfo.environment["MAICHAT_IM_REVERSE_INCOMING"] == "1" {
                    // Inject on demand after the gesture settles, not on a timer during navigation.
                    Button("Owned incoming") {
                        if StudioContactUITest.diskHistory {
                            let inbox = appState.studioInbox
                            guard let source = inbox.sources["fixture-mac"] else { return }
                            let now = Int64(Date().timeIntervalSince1970 * 1000)
                            let row = StudioHistory.Row(deviceId:source.deviceId, imUserId:source.imUserId,
                                grantId:source.grantId, session:"owned", turnId:"desktop-new", itemId:"new",
                                text:"OWNED AFTER REVERSE INCOMING", position:3001, seq:1, created:now, expires:now+600000)
                            try? inbox.acceptHistory(.init(ownerId:"tester", human:"human", sources:[source],
                                rows:[row], next:3001, now:now, more:false), after:inbox.historyCursor)
                        } else {
                            Task { await appState.receiveOwnedHistoryIncomingForUITest() }
                        }
                    }
                        .accessibilityIdentifier("owned-history-incoming").padding(.top, 4)
                }
            }
            .onAppear {
                // Render the same single outgoing row on both real IM and Studio pages.
                if ProcessInfo.processInfo.arguments.contains("--compare-im-progress") {
                    let peer = RemoteIMContact(userID: UUID().uuidString, displayName: "MaiChat")
                    let row = RemoteIMMessage(fromUserID: "im-layout-test", toUserID: peer.userID,
                        text: "你好", direction: .outgoing, status: .sent, createdAt: Date())
                    appState.chatState = MasterChatState(ownerUserID: "im-layout-test", contacts: [peer], messages: [row])
                    appState.showOwnedHistoryActivity(peer.userID)
                    activeContact = peer
                    return
                }
                let searchFocus = ProcessInfo.processInfo.arguments.contains("--im-search-focus-ui-test")
                guard ProcessInfo.processInfo.arguments.contains("--im-large-history-ui-test") ||
                        searchFocus,
                      !installedLargeHistory else { return }
                installedLargeHistory = true
                if StudioContactUITest.diskHistory {
                    StudioContactUITest.prepare(appState.studioInbox)
                }
                if ProcessInfo.processInfo.environment["MAICHAT_IM_HISTORY_PROFILE"] == "1" {
                    // A profiler attaches only to this owned simulator process.
                    try? String(ProcessInfo.processInfo.processIdentifier).write(
                        to: FileManager.default.temporaryDirectory.appendingPathComponent("OwnedHistoryProfile.pid"),
                        atomically: true, encoding: .utf8)
                }
                // Each UI test owns fresh synthetic history; a previous SQLite
                // run must not merge duplicate text rows into this fixture.
                let store = LocalChatHistoryStore()
                try? store.purgeAccount(ownerUserID: "im-layout-test")
                let contact = RemoteIMContact(userID: "im-test-peer", displayName: "横屏测试联系人")
                let historyOptions = ProcessInfo.processInfo.environment
                let foldedTail = historyOptions["MAICHAT_IM_FOLDED_TAIL"] == "1"
                let collapsed = historyOptions["MAICHAT_IM_HISTORY_COLLAPSED_TOOLS"] == "1"
                let runStart = historyOptions["MAICHAT_IM_LONG_FOLDED_RUN"] == "1" ? 2464 : 2504
                let shortPrepend = historyOptions["MAICHAT_IM_HISTORY_SHORT_PREPEND"] == "1"
                let messages = (0..<2544).map { index in
                    var message = RemoteIMMessage(
                        fromUserID: contact.userID,
                        toUserID: "im-layout-test",
                        text: "IM 历史消息 \(index)\n第二行内容",
                        direction: .incoming,
                        status: .sent,
                        createdAt: Date(timeIntervalSince1970: TimeInterval(index))
                    )
                    let tool = foldedTail ? (index >= 2504 && index != 2518)
                        : collapsed && ((runStart...2530).contains(index) || (shortPrepend && (2484...2502).contains(index)))
                    if tool {
                        // Two real groups span the SQL window around one text row.
                        let running = foldedTail && index == 2543
                        // Its header stays at the same contentY after prepend.
                        let card: [String: Any] = ["schema": "multi-ai-code-tool-card", "version": 1,
                            "cardKey": "owned-tool-\(index)", "scopeKey": LocalChatHistoryStore.toolScopeKey(
                                sdkAppID: nil, ownerUserID: "im-layout-test"),
                            "peerId": contact.userID, "sourceSessionId": "owned-session",
                            "threadId": "owned-thread", "turnId": index < runStart ? "owned-older-turn" : "owned-turn",
                            "toolType": "commandExecution", "title": "Owned tool \(index)",
                            "phase": running ? "running" : "completed", "output": "Owned output \(index)",
                            "running": running, "failed": false, "completed": !running,
                            "incomplete": false, "sequence": index]
                        if let data = try? JSONSerialization.data(withJSONObject: card),
                           let json = String(data: data, encoding: .utf8) {
                            message.toolCard = RemoteIMToolCard(canonicalJSON: json)
                        }
                    }
                    return message
                }
                appState.chatState = MasterChatState(
                    ownerUserID: "im-layout-test", contacts: [contact],
                    messages: ProcessInfo.processInfo.environment["MAICHAT_IM_HISTORY_DATABASE"] == "1"
                        ? [] : messages)
                if ProcessInfo.processInfo.environment["MAICHAT_IM_HISTORY_DATABASE"] == "1" {
                    try? store.makePersistence().persist(mutations: [
                        .upsert(messages, sdkAppID: nil, ownerUserID: "im-layout-test")
                    ])
                    Task {
                        await appState.loadInitialMessages(with: contact.userID)
                        if foldedTail { appState.showOwnedHistoryActivity() }
                        databaseHistoryReady = true
                    }
                    return
                }
                if searchFocus {
                    let hit = LocalChatHistorySearchHit(peerUserID: contact.userID,
                                                        message: messages[100])
                    _ = appState.openMessageSearchHit(hit)
                    activeContact = contact
                }
            }
            .onChange(of: activeContact?.userID) { userID in
                guard ProcessInfo.processInfo.environment["MAICHAT_IM_HISTORY_EXPANDED_PAGES"] == "1",
                      let userID else { return }
                expandedHistoryReady = false
                Task {
                    for _ in 0..<8 {
                        await appState.loadEarlierMessages(with: userID)
                    }
                    expandedHistoryReady = true
                }
            }
    }
}

#endif

#if targetEnvironment(simulator)
// 设计审查专用：用真实播放器和创作中心消息列表呈现语音悬浮层，不调用收费服务。
struct VoiceTranscriptionConversationPreviewRoot: View {
    @StateObject private var presentation = VoiceTranscriptionPresentation()

    var body: some View {
        GeometryReader { viewport in
            let dockHeight = min(max(viewport.size.height * 0.62, 320), 560)
            ZStack { AIAssistantView() }
                .padding(.top, dockHeight)
                .overlay {
                    GeometryReader { geometry in
                        let previewVideo = ProcessInfo.processInfo.environment["MAICHAT_VOICE_DESIGN_VIDEO"]
                            .flatMap { FileManager.default.fileExists(atPath: $0) ? $0 : nil }
                            ?? Bundle.main.url(forResource: "ffplay-sample", withExtension: "mp4")?.path
                        if let previewVideo {
                            MaiFfplayVideoScreen(path: previewVideo) {}
                                .frame(width: geometry.size.width, height: dockHeight)
                                .position(x: geometry.size.width / 2, y: dockHeight / 2)
                        }
                    }
                }
        }
        .task {
            AIAssistantModel.shared.installHistoryUITestFixture()
            presentation.prepareForNewSession(account: "preview", peer: "preview")
            presentation.onCancel = { presentation.reset() }
            presentation.onEdit = { presentation.reset() }
            presentation.target = .send
            presentation.updateLiveText("我想从第十秒开始播放这个视频，再看一下人物动作。",
                                        sessionID: 1)
        }
        .onDisappear { presentation.reset() }
    }
}

struct RemoteIMImageFullscreenUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @State private var preview: PresentedRemoteIMImage?
    @State private var imagePath = ""
    @State private var secondImagePath = ""
    @State private var sourceFrameState = "尚未打开"

    var body: some View {
        ZStack {
        ChatNavigationHost(
            root: AnyView(Color.white),
            detail: AnyView(
                VStack(spacing: 0) {
                    ScrollView {
                        VStack {
                            Color.clear.frame(height: 900)
                            if !imagePath.isEmpty {
                                ImageBubbleContent(
                                    attachment: RemoteIMImageAttachment(localFilePath: imagePath,
                                                                         width: 300, height: 500),
                                    previewImage: { imageSize, sourceSnapshot, thumbnailImage in
                                        sourceFrameState = sourceSnapshot?.frame.isEmpty == false
                                            ? "有效" : "无效"
                                        preview = PresentedRemoteIMImage(
                                            item: RemoteIMImagePreviewItem(id: UUID(),
                                                                           localFilePath: imagePath),
                                            imageSize: imageSize,
                                            sourceSnapshot: sourceSnapshot,
                                            thumbnailImage: thumbnailImage,
                                            sequence: testSequence()
                                        )
                                    }
                                )
                            }
                            Color.clear.frame(height: 1000)
                        }
                        .frame(maxWidth: .infinity)
                    }
                    Text(sourceFrameState)
                        .accessibilityIdentifier("im-source-frame-state")
                }
                .environmentObject(appState)
                .background(Color.white)
                .background {
                    RemoteIMImagePresentationHost(presentation: $preview,
                                                  close: closePreview)
                }
            ),
            selectionID: "im-image-fullscreen-test",
            onPop: {}
        )
        }
        .task { prepareImage() }
    }

    private func testSequence() -> MaiMediaSequence? {
        guard !imagePath.isEmpty, !secondImagePath.isEmpty,
              let videoPath = Bundle.main.url(forResource: "ffplay-seek-sample",
                                                  withExtension: "mp4")?.path else { return nil }
        let first = MaiMediaItem(kind: .image, path: imagePath)
        return MaiMediaSequence(selected: first, items: [
            first,
            MaiMediaItem(kind: .image, path: secondImagePath),
            MaiMediaItem(kind: .video, path: videoPath)
        ])
    }

    private func prepareImage() {
        guard imagePath.isEmpty else { return }
        let image = UIGraphicsImageRenderer(size: CGSize(width: 300, height: 500))
            .image { context in
                UIColor.systemBlue.setFill()
                context.fill(CGRect(x: 0, y: 0, width: 300, height: 500))
            }
        let file = FileManager.default.temporaryDirectory
            .appendingPathComponent("im-image-fullscreen-ui-test.png")
        guard let data = image.pngData(),
              (try? data.write(to: file)) != nil else { return }
        imagePath = file.path
        let second = UIGraphicsImageRenderer(size: CGSize(width: 300, height: 500))
            .image { context in
                UIColor.systemOrange.setFill()
                context.fill(CGRect(x: 0, y: 0, width: 300, height: 500))
            }
        let secondFile = FileManager.default.temporaryDirectory
            .appendingPathComponent("im-image-fullscreen-ui-test-second.png")
        guard let secondData = second.pngData(),
              (try? secondData.write(to: secondFile)) != nil else { return }
        secondImagePath = secondFile.path
    }

    private func closePreview() {
        preview = nil
    }
}

struct VoiceTranscriptionDockUITestRoot: View {
    @StateObject private var presentation = VoiceTranscriptionPresentation()
    @State private var inputTapped = false
    @State private var actionTapped = ""

    var body: some View {
        GeometryReader { geometry in
            VStack(spacing: 0) {
                Color.black
                    .frame(height: geometry.size.height * 0.56)
                    .accessibilityIdentifier("voice-test-video")
                VStack {
                    Spacer()
                    Text(actionTapped).accessibilityIdentifier("voice-test-action")
                    Button(inputTapped ? "输入已触达" : "底部输入") {
                        inputTapped = true
                    }
                    .accessibilityIdentifier("voice-test-input")
                    .padding(.bottom, 24)
                }
                .frame(maxWidth: .infinity)
                .frame(height: geometry.size.height * 0.44)
                .background(Color.white)
            }
        }
        .task {
            presentation.onCancel = {
                actionTapped = "已取消"
                presentation.reset()
            }
            presentation.onEdit = {
                actionTapped = "已编辑"
                presentation.reset()
            }
            presentation.target = .send
            presentation.updateLiveText(
                String(repeating: "正在识别你说的话，文字应始终显示在视频下方。", count: 8),
                sessionID: 1)
        }
    }
}
#endif
#endif

#if DEBUG && targetEnvironment(simulator)
/// Measure only the simulator's synthetic drag. Publish once after release so
/// profiling itself does not invalidate the timeline on every display tick.
@MainActor final class OwnedPanSample: NSObject, ObservableObject {
    static let shared = OwnedPanSample()
    @Published var summary = ""
    private var link: CADisplayLink?
    private weak var scroll: UIScrollView?
    private var last: Double = 0
    private var lastY: CGFloat = 0
    private var lastChange: Double = 0
    private var height: CGFloat = 0
    private var intervals: [Double] = []
    private var pages = 0, moving = 0
    private var startedAt = 0.0
    func begin(_ view: UIScrollView) {
        guard link == nil, summary.isEmpty else { return }
        scroll = view
        last = CACurrentMediaTime()
        lastChange = last
        lastY = view.panGestureRecognizer.translation(in: view).y
        height = view.contentSize.height
        startedAt = last
        let timer = CADisplayLink(target: self, selector: #selector(tick))
        link = timer
        timer.add(to: .main, forMode: .common)
    }
    @objc private func tick() {
        guard let scroll else { link?.invalidate(); link = nil; return }
        let now = CACurrentMediaTime()
        let y = scroll.panGestureRecognizer.translation(in: scroll).y
        if abs(y - lastY) > 0.5 { lastChange = now; lastY = y }
        let inMotion = now - lastChange < 0.05
        if inMotion { intervals.append((now - last) * 1000) }
        if scroll.contentSize.height > height + 100 {
            pages += 1
            if inMotion { moving += 1 }
            height = scroll.contentSize.height
        }
        last = now
        guard (!scroll.isTracking && !scroll.isDragging && !scroll.isDecelerating) || now - startedAt > 5 else { return }
        link?.invalidate()
        link = nil
        summary = "movingCommits=\(moving) pages=\(pages) frames=\(intervals.count) over33=\(intervals.filter { $0 > 33 }.count) maxMs=\(Int(intervals.max() ?? 0))"
    }
}
private struct OwnedPanLabel: View {
    @ObservedObject var sample = OwnedPanSample.shared
    var body: some View {
        Text(sample.summary.isEmpty ? "idle" : sample.summary).font(.caption2).accessibilityIdentifier("owned-pan-metrics")
    }
}
#endif

#if DEBUG && targetEnvironment(simulator)
// The real composer, overlay and message renderer run without opening a mic,
// requesting speech permission, sending IM or reading any account data.
enum VoiceHoldFixture {
    static var enabled: Bool {
        let args = ProcessInfo.processInfo.arguments
        return args.contains("--im-voice-hold-ui-test") || args.contains("--owned-voice-connector") || args.contains("--studio-disk-history")
    }
    static let levels: [CGFloat] = [0.14, 0.26, 0.38, 0.86, 0.52, 0.21, 0.12, 0.69, 0.55, 0.24]
    // Test a full minute without a real login, cloud transfer or microphone.
    // A second POST, wrong target or missing audio makes the gesture test fail.
    static func batch(_ sample: Data, provider: SpeechRecognitionProvider) async throws -> String {
        guard sample.count >= 30000 else { throw SpeechRecognitionError.unavailable }
        var pcm = Data()
        while pcm.count < 1_920_000 { pcm.append(sample) }
        let minute = Data(pcm.prefix(1_920_000))
        let expires = Int(Date().timeIntervalSince1970) + 900
        let destination: RecordedSpeechRequest.Provider = provider == .aliyun
            ? .aliyun(.init(appKey: "fixture", token: "fixture", expiresAt: expires))
            : .tencent(.init(appId: "1234567890", secretId: "fixture-identity",
                secretKey: "fixture-signing-material", token: "test-only-session-token", expiresAt: expires))
        let text = provider.title + "语音转写测试"
        let result = try await RecordedSpeechRequest.recognize(minute, provider: destination) { request in
            let reply: [String: Any]
            switch provider {
            case .aliyun:
                guard request.body == minute, request.url.path == "/stream/v1/asr",
                      request.auth.token == "fixture" else { throw SpeechRecognitionError.unavailable }
                reply = ["status": 20000000, "result": text]
            case .tencent:
                guard request.url.host == "asr.tencentcloudapi.com",
                      request.auth.authorization.hasPrefix("TC3-HMAC-SHA256 "),
                      let json = try JSONSerialization.jsonObject(with: request.body) as? [String: Any],
                      let encoded = json["Data"] as? String, Data(base64Encoded: encoded) == minute,
                      json["DataLen"] as? Int == minute.count else { throw SpeechRecognitionError.unavailable }
                reply = ["Response": ["Result": text]]
            }
            return MaiChatHttpResponse(body: try JSONSerialization.data(withJSONObject: reply),
                                       statusCode: 200, redirectLocation: nil)
        }
        guard result == text else { throw SpeechRecognitionError.unavailable }
        return result
    }

    // Consume the decoded audio on a background queue, as the pull SDKs do.
    // Only the network response is synthetic. Missing or truncated PCM fails
    // the UI check rather than substituting a transcript for an empty file.
    static func recognize(_ source: MCRecordedSpeechSource, provider: SpeechRecognitionProvider) async throws -> String {
        try await RemoteIMBackgroundWork.audio {
            source.beginReading()
            defer { source.stop() }
            let frame = provider == .tencent ? 6400 : 640
            var bytes = 0
            while let packet = source.readData(frame) {
                guard packet.count == frame else { throw SpeechRecognitionError.unavailable }
                bytes += packet.count
            }
            guard source.exhausted, bytes >= 30000, bytes < 44000 else { throw SpeechRecognitionError.unavailable }
            return provider.title + "语音转写测试"
        }
    }
    static func recording(seconds: Int = 1) throws -> RemoteIMVoiceRecording {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".m4a")
        let audio = try AVAudioFile(forWriting: url, settings: VoiceRecordingFormat.settings)
        guard let samples = AVAudioPCMBuffer(pcmFormat: audio.processingFormat, frameCapacity: AVAudioFrameCount(16000 * seconds))
        else { throw CocoaError(.fileWriteUnknown) }
        samples.frameLength = AVAudioFrameCount(16000 * seconds)
        samples.floatChannelData?[0].update(repeating: 0, count: 16000 * seconds)
        try audio.write(from: samples)
        return RemoteIMVoiceRecording(fileURL: url, durationSeconds: seconds)
    }
}

struct VoiceHoldUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @StateObject private var draft = RemoteIMDraftState()
    @State private var panel = false
    @State private var rows = [
        RemoteIMMessage(fromUserID: "peer", toUserID: "owner", text: "方便发条语音吗？",
                        direction: .incoming, status: .received, createdAt: Date())
    ]
    var body: some View {
        StudioIMDetail(peer: "peer", messages: rows, readingTail: .constant(nil), draft: draft, panel: $panel,
            actions: StudioComposerActions(voice: { recording in
                rows.append(RemoteIMMessage(fromUserID: "owner", toUserID: "peer", text: "",
                    voiceAttachment: .init(localFilePath: recording.fileURL.path, durationSeconds: recording.durationSeconds),
                    direction: .outgoing, status: .sent, createdAt: Date()))
            }, submit: {}, changed: {}, pickedMedia: { _, _ in }, file: {}, busy: false, hasAttachment: false)) { EmptyView() }
            .environmentObject(appState)
            .onAppear {
                guard ProcessInfo.processInfo.arguments.contains("--voice-bubble-widths"), rows.count == 1 else { return }
                for seconds in [2, 4, 7] {
                    guard let clip = try? VoiceHoldFixture.recording(seconds: seconds) else { continue }
                    let out = seconds != 2
                    rows.append(RemoteIMMessage(fromUserID: out ? "owner" : "peer", toUserID: out ? "peer" : "owner",
                        text: "", voiceAttachment: .init(localFilePath: clip.fileURL.path, durationSeconds: seconds),
                        direction: out ? .outgoing : .incoming, status: out ? .sent : .received, createdAt: Date()))
                }
            }
            .onDisappear {
                for row in rows {
                    if let file = row.voiceAttachment?.localFilePath { try? FileManager.default.removeItem(atPath: file) }
                }
            }
    }
}
#endif

#if DEBUG && targetEnvironment(simulator)
// Use the real Contacts navigation stack and tab bar with a local roster.
// Only the workstation's responses are provided by the fixture.
@MainActor
enum StudioContactUITest {
    static var diskHistory: Bool { ProcessInfo.processInfo.arguments.contains("--studio-disk-history") }
    static var enabled: Bool { ProcessInfo.processInfo.arguments.contains("--owned-studio-contacts") }

    static func prepare(_ inbox: StudioInbox) {
        guard inbox.devices.isEmpty else { return }
        let now = Int64(Date().timeIntervalSince1970 * 1000)
        if ProcessInfo.processInfo.arguments.contains("--studio-directory-badges") {
            // A real directory snapshot and history projection, without login or network access.
            let device = StudioRoster.Device(deviceId: "fixture-win", deviceName: "WIN-DESKTOP-EXAMPLE",
                platform: "windows", imUserId: "ms_win", expires: now + 600000, transport: "maiim", grantId: "grant-a")
            let titles = ["a":"workspace-client-customer-issue-triage", "b":"workspace-desktop",
                          "c":"产品设计", "d":"自动化测试", "e":"发布计划"]
            try? inbox.install(.init(appId: "maistudio", ownerId: "tester", human: "human",
                devices: [device], mock: nil), owner: "tester", login: "human")
            inbox.applyDirectory(.init(deviceId: device.id, imUserId: device.imUserId, deviceName: device.deviceName,
                platform: device.platform, revision: 1, titles: titles,
                agents: ["a":"codex", "b":"antigravity", "c":"future"]), owner: "tester")
            let source = StudioHistory.Source(deviceId: device.id, imUserId: device.imUserId, grantId: "grant-a",
                deviceName: device.deviceName, platform: device.platform, persistent: true)
            var rows: [StudioHistory.Row] = []
            for (session, count) in [("a", 1), ("b", 9), ("d", 100)] {
                for _ in 0..<count {
                    let index = Int64(rows.count + 1)
                    rows.append(.init(deviceId: device.id, imUserId: device.imUserId, grantId: "grant-a",
                        session: session, turnId: "desktop-" + UUID().uuidString, itemId: UUID().uuidString,
                        text: "工作站回复", position: index, seq: 1, created: now, expires: now + 600000))
                }
            }
            try? inbox.acceptHistory(.init(ownerId: "tester", human: "human", sources: [source], rows: rows,
                next: Int64(rows.count), now: now, more: false), after: 0)
            inbox.revokeLogin = { _ in throw StudioSessionFrame.InvalidFrame() }
            return
        }
        let device = StudioRoster.Device(deviceId: "fixture-mac", deviceName: "Mac",
            platform: "mac", imUserId: "ms_fixture", expires: now + 600000,
            transport: "maiim", grantId: "grant-a")
        if ProcessInfo.processInfo.arguments.contains("--compare-im-progress") {
            try? inbox.install(.init(appId: "maistudio", ownerId: "tester", human: "human",
                devices: [device], mock: nil), owner: "tester", login: "human")
            let message = StudioSessionFrame.input(device: device.id, session: "MaiChat", text: "你好")
            _ = inbox.mirror(message, file: nil)
            if ProcessInfo.processInfo.arguments.contains("--studio-joined-final") {
                // Four inputs steer one task. Only its original request's
                // result has reached the phone so far, via history.
                for frame in [message] + (1...3).map({ StudioSessionFrame.input(
                    device: device.id, session: "MaiChat", text: "追加 \($0)") }) {
                    if frame.id != message.id { _ = inbox.mirror(frame, file: nil) }
                    inbox.receive(login: "human", sender: device.imUserId, frame: .init(ns: StudioSessionFrame.namespace,
                        v: 1, id: "live-" + frame.id, kind: "progress", from: frame.to, to: .init(device: "owner", session: "inbox"),
                        text: #"{"state":"running","turnId":"shared-job"}"#, replyTo: frame.id))
                }
                let now = Int64(Date().timeIntervalSince1970 * 1000)
                let source = StudioHistory.Source(deviceId: device.id, imUserId: device.imUserId, grantId: "grant-a",
                    deviceName: "Mac", platform: "mac", persistent: true)
                let final = StudioHistory.Row(deviceId: device.id, imUserId: device.imUserId, grantId: "grant-a",
                    session: "MaiChat", turnId: message.id, itemId: "terminal", text: "任务已完成",
                    position: 1, seq: 1000001, created: now, expires: now + 600000, kind: "result")
                try? inbox.acceptHistory(.init(ownerId: "tester", human: "human", sources: [source], rows: [final],
                    next: 1, now: now, more: false), after: 0)
                return
            }
            inbox.receive(login: "human", sender: device.imUserId, frame: .init(ns: StudioSessionFrame.namespace,
                v: 1, id: "live", kind: "progress", from: message.to, to: .init(device: "owner", session: "inbox"),
                text: #"{"state":"running"}"#, replyTo: message.id))
            if ProcessInfo.processInfo.arguments.contains("--studio-follow-up") {
                // A follow-up is awaiting a receipt when the first task reports another step.
                _ = inbox.mirror(.input(device: device.id, session: "MaiChat", text: "补充要求"), file: nil)
                let step = #"{"messageVersion":1,"sessionId":"MaiChat","turnId":"\#(message.id)","role":"assistant","id":"note","seq":1,"created":0,"completed":0,"active":false,"parts":[{"kind":"text","text":"较早任务的新进度","id":"note","created":0}]}"#
                inbox.receive(login: "human", sender: device.imUserId, frame: .init(ns: StudioSessionFrame.namespace,
                    v: 1, id: "progress-after-input", kind: "progress", from: message.to, to: .init(device: "owner", session: "inbox"),
                    text: step, replyTo: message.id))
            }
            return
        }
        if ProcessInfo.processInfo.arguments.contains("--studio-large-history") {
            try? inbox.install(.init(appId:"maistudio",ownerId:"tester",human:"human",
                devices:[device],mock:nil),owner:"tester",login:"human")
            inbox.openHistory(owner:"tester",login:"human")
            inbox.applyDirectory(.init(deviceId:device.id,imUserId:device.imUserId,deviceName:"Mac",
                platform:"mac",revision:1,titles:["owned":"大历史"]),owner:"tester")
            if diskHistory {
                // Keep a multi-megabyte journal in a different room on this device.
                // Typing and holding to speak in "owned" must not rewrite it on the UI thread.
                let other = StudioSessionFrame.input(device: device.id, session: "other0", text: "fixture")
                _ = inbox.mirror(other, file: nil)
                inbox.receive(login:"human",sender:device.imUserId,frame:.init(ns:StudioSessionFrame.namespace,
                    v:1,id:"fixture-result",kind:"result",from:other.to,to:StudioSessionFrame.phone,
                    text:String(repeating:"history ",count:400000),replyTo:other.id))
                let request = StudioSessionFrame.input(device: device.id, session: "other0", text: "busy")
                _ = inbox.mirror(request, file: nil)
                // Keep mail arriving even while the tester is typing in a normal IM chat.
                Task { @MainActor [weak inbox] in
                    for i in 0..<180 {
                        try? await Task.sleep(for: .milliseconds(200))
                        guard let inbox else { return }
                        _ = await inbox.storeDelivery(for: device) {
                            inbox.receive(login:"human",sender:device.imUserId,frame:.init(ns:StudioSessionFrame.namespace,
                                v:1,id:"step-\(i)",kind:"progress",from:request.to,to:StudioSessionFrame.phone,
                                // Alternate real phases so a no-op heartbeat cannot hide a full rebuild.
                                text:i.isMultiple(of: 2) ? #"{"state":"running","turnId":"job"}"# :
                                    #"{"state":"item","kind":"tool","turnId":"job"}"#,replyTo:request.id))
                            return true
                        }
                    }
                }
            }
            let source = StudioHistory.Source(deviceId:device.id,imUserId:device.imUserId,grantId:"grant-a",
                deviceName:"Mac",platform:"mac",persistent:true)
            var rows: [StudioHistory.Row] = []
            for i in 0..<3000 {
                let session = i < 1500 ? "other\(i%10)" : "owned"
                let stamp = now - Int64(3000-i)*1000
                rows.append(.init(deviceId:device.id,imUserId:device.imUserId,grantId:"grant-a",session:session,
                    turnId:"desktop-\(i)",itemId:"reply\(i)",text:"工作站消息 \(i)",position:Int64(i+1),
                    seq:1,created:stamp,expires:now+600000))
            }
            try? inbox.acceptHistory(.init(ownerId:"tester",human:"human",sources:[source],rows:rows,
                next:3000,now:now,more:false),after:0)
            return
        }
        if ProcessInfo.processInfo.arguments.contains("--studio-fc1") {
            try? inbox.install(.init(appId:"maistudio",ownerId:"tester",human:"human",
                devices:[device],mock:nil),owner:"tester",login:"human")
            inbox.openHistory(owner:"tester",login:"human")
            inbox.applyDirectory(.init(deviceId:device.id,imUserId:device.imUserId,deviceName:"Mac",
                platform:"mac",revision:1,titles:["owned":"FC1"]),owner:"tester")
            let source = StudioHistory.Source(deviceId:device.id,imUserId:device.imUserId,grantId:"grant-a",
                deviceName:"Mac",platform:"mac",persistent:true)
            let turn = "desktop-" + UUID().uuidString.lowercased()
            let files = [("Login.swift","update","completed"),("Note.swift","add","completed"),
                         ("Old.swift","delete","completed"),("New.swift","rename","completed"),
                         ("Denied.swift","update","declined"),("Failed.swift","update","error")]
            var rows: [StudioHistory.Row] = []
            let shares = ProcessInfo.processInfo.arguments.contains("--studio-fc1-shares")
            for (index,file) in files.enumerated() {
                if shares && index > 0 { break }
                let item = String(repeating:String(index),count:64)
                let old = index == 3 ? #","oldPath":"App/Before.swift""# : ""
                let body = #"{"messageVersion":1,"sessionId":"owned","turnId":"\#(turn)","role":"assistant","id":"\#(item)","seq":\#(index+1),"created":0,"completed":0,"active":false,"parts":[{"kind":"tool","tool":"fileChange","state":"\#(file.2)","id":"\#(item)","created":0,"file":{"path":"App/\#(file.0)","action":"\#(file.1)","additions":2,"deletions":1\#(old)}}]}"#
                let content = index == 1 ? "struct Note {\n    let text: String\n}" :
                    index == 2 ? "let previous = true" : "@@ -1 +1,2 @@\n-let before = 1\n+let after = 2\n+let next = 3"
                let detail = StudioCommandDetail(ok:true,device:device.id,grant:"grant-a",session:"owned",
                    turn:turn,item:item,content:content,truncated:index == 2)
                rows.append(.init(deviceId:device.id,imUserId:device.imUserId,grantId:"grant-a",session:"owned",
                    turnId:turn,itemId:item,text:body,position:1,seq:Int64(index+1),created:now,expires:now+600000,
                    kind:"tool",detail:!shares && (index == 0 || index > 3) ? nil : detail))
            }
            // A successful read appends a visible marker. In the retry case
            // both early receipt and first disclosure miss the archive.
            let ready = ProcessInfo.processInfo.arguments.contains("--studio-fc1-ready")
            var attempts = 0
            inbox.readCommand = { [weak inbox] target in
                attempts += 1
                guard attempts == (ready ? 1 : 3) else { throw StudioFileError.invalid }
                let later = StudioHistory.Row(deviceId:device.id,imUserId:device.imUserId,grantId:"grant-a",
                    session:"owned",turnId:"desktop-"+UUID().uuidString.lowercased(),itemId:"more",
                    text:"已收到新消息",position:2,seq:1,created:now+100,expires:now+600000)
                try inbox?.acceptHistory(.init(ownerId:"tester",human:"human",sources:[source],rows:[later],
                    next:2,now:now,more:false),after:1)
                return .init(ok:true,device:target.device,grant:target.grant,session:target.session,turn:target.turn,
                    item:target.item,content:"@@ -8,2 +8,3 @@\n struct Login {\n-    var ready = false\n+    var ready = true\n+    let title = \"Welcome to the workstation session\"",truncated:false)
            }
            try? inbox.acceptHistory(.init(ownerId:"tester",human:"human",sources:[source],rows:rows,
                next:1,now:now,more:false),after:0)
            if shares {
                // Same authorized AI, three independent file sends. One has
                // the same basename as the preceding edit, one is legacy HTML.
                let html = Data("<html><body>Archived report</body></html>".utf8)
                let digest = SHA256.hash(data:html).map { String(format:"%02x",$0) }.joined()
                let samples = [("Existing.swift",Data("let existing = true".utf8)),
                               ("Login.swift",Data("let after = 2".utf8)),
                               ("remote-im-diff-report-\(digest).html",html)]
                for (index,sample) in samples.enumerated() {
                    let info = StudioAttachment(kind:"file",name:sample.0,size:sample.1.count)
                    guard let file = try? StudioFile(info) else { return }
                    try? sample.1.write(to:file.url)
                    let frame = StudioSessionFrame(ns:StudioSessionFrame.namespace,v:1,id:"share-\(index)",
                        kind:"attachment",from:.init(device:device.id,session:"owned"),to:StudioSessionFrame.phone,
                        text:"[文件] " + sample.0,replyTo:nil)
                    let envelope = StudioFileEnvelope(namespace:"multi-ai-code",version:2,origin:"machine",
                        attachment:info,studio:frame)
                    inbox.receiveFile(login:"human",sender:device.imUserId,envelope:envelope,cached:file)
                }
            }
            return
        }
        if ProcessInfo.processInfo.arguments.contains("--studio-directory-test") {
            inbox.openHistory(owner: "tester", login: "human")
            inbox.applyDirectory(.init(deviceId: device.id, imUserId: device.imUserId, deviceName: "Mac",
                platform: "mac", revision: 3, titles: ["owned":"离线项目"]), owner: "tester")
            inbox.enqueue = { [weak inbox] login, peer, message, _ in
                guard message.to.session == "owned", peer == device.imUserId, login == "human" else {
                    throw StudioSessionFrame.InvalidFrame()
                }
                // Simulate a later grant for this one device. Only a receipt and final response
                // are injected. The original input must remain visible exactly once.
                Task { @MainActor in
                    try await Task.sleep(for: .seconds(4))
                    try inbox?.install(.init(appId: "maistudio", ownerId: "tester", human: "human",
                        devices: [device], mock: nil), owner: "tester", login: "human")
                    let response = StudioSessionFrame(ns: StudioSessionFrame.namespace, v: 1,
                        id: UUID().uuidString, kind: "result", from: message.to, to: .init(device: "owner", session: "inbox"),
                        text: "已补发至原会话", replyTo: message.id)
                    inbox?.receive(login: login, sender: peer, frame: response)
                }
                return Int64(Date().timeIntervalSince1970 * 1000) + 86400000
            }
            return
        }
        try? inbox.install(.init(appId: "maistudio", ownerId: "tester", human: "human",
            devices: [device], mock: nil), owner: "tester", login: "human")
        if ProcessInfo.processInfo.environment["MAICHAT_TEST_STUDIO_ROUTE"] != nil {
            // Deliver the target before a more recent unrelated room, after navigation begins.
            Task { @MainActor in
                try? await Task.sleep(for: .milliseconds(600))
                for id in ["owned", "other"] {
                    let input = StudioSessionFrame.input(device: device.id, session: id, text: "request-" + id)
                    _ = inbox.mirror(input, file: nil)
                    let result = StudioSessionFrame(ns: StudioSessionFrame.namespace, v: 1, id: UUID().uuidString,
                        kind: "result", from: input.to, to: .init(device: "owner", session: "inbox"),
                        text: "result-" + id, replyTo: input.id)
                    inbox.receive(login: "human", sender: device.imUserId, frame: result)
                    // A notification can be opened after newer replies have filled the screen.
                    if id == "owned", ProcessInfo.processInfo.arguments.contains("--studio-notice-backlog") {
                        for index in 1...18 {
                            let later = StudioSessionFrame.input(device: device.id, session: id, text: "later-\(index)")
                            _ = inbox.mirror(later, file: nil)
                            inbox.receive(login: "human", sender: device.imUserId, frame: StudioSessionFrame(
                                ns: StudioSessionFrame.namespace, v: 1, id: UUID().uuidString, kind: "result",
                                from: later.to, to: result.to, text: "newer-\(index)", replyTo: later.id))
                        }
                    }
                }
            }
        }
        // The only available read happens during delivery. Reopening must
        // work even when the source no longer serves the command.
        var detailReads = 0
        inbox.readCommand = { target in
            detailReads += 1
            guard detailReads == 1, target.grant == "grant-a", target.session == "owned" else {
                throw StudioFileError.invalid
            }
            return StudioCommandDetail(ok: true, device: target.device, grant: target.grant, session: target.session,
                turn: target.turn, item: target.item, command: "echo owned-detail", output: "owned-output", truncated: false)
        }
        // Only acknowledge a retry of the same owned recording and original request.
        if ProcessInfo.processInfo.arguments.contains("--studio-voice-retry") {
            var first: (StudioSessionFrame, UUID)?
            inbox.sendFile = { [weak inbox] login, sender, data, file in
                let frame = try JSONDecoder().decode(StudioFileEnvelope.self, from: data).studio
                guard let original = first else {
                    first = (frame, file.id)
                    throw NSError(domain: "Fixture", code: 56, userInfo: [
                        NSLocalizedDescriptionKey: "连接登录服务失败，请检查网络后重试（curl 56）"
                    ])
                }
                guard frame == original.0, file.id == original.1, file.voiceDuration != nil else {
                    throw StudioFileError.invalid
                }
                try file.verify()
                inbox?.receive(login: login, sender: sender, frame: .init(ns: StudioSessionFrame.namespace,
                    v: 1, id: UUID().uuidString, kind: "result", from: frame.to, to: StudioSessionFrame.phone,
                    text: "收到原录音", replyTo: frame.id))
            }
        }
        inbox.send = { [weak inbox] login, sender, data in
            let request = try StudioSessionFrame.decode(data)
            @MainActor func reply(_ kind: String, _ session: String, _ text: String) throws {
                let frame = StudioSessionFrame(ns: StudioSessionFrame.namespace, v: 1,
                    id: UUID().uuidString, kind: kind, from: .init(device: request.to.device, session: session),
                    to: .init(device: "owner", session: "inbox"), text: text, replyTo: request.id)
                inbox?.receive(login: login, sender: sender, frame: try StudioSessionFrame.decode(frame.encoded()))
            }
            if request.kind == "list" {
                if inbox?.sessions[request.to.device] != nil {
                    try await Task.sleep(for: .seconds(4))
                }
                try reply("session", "unused", "未交谈的会话")
                try reply("session", "owned", "MaiChat")
                try reply("end", "catalog", "done")
            } else if request.kind == "input" {
                try reply("receipt", "owned", "已接收")
                if request.text == "hello" {
                    try reply("progress", "owned", #"{"state":"running"}"#)
                    try await Task.sleep(for: .milliseconds(1400))
                    try reply("progress", "owned", #"{"messageVersion":1,"sessionId":"owned","turnId":"\#(request.id)","id":"step1","role":"assistant","active":false,"created":0,"completed":0,"seq":1,"parts":[{"kind":"text","id":"step1","created":0,"text":"我先只读检查磁盘剩余空间。"}]}"#)
                    try reply("progress", "owned", #"{"state":"item","kind":"command","text":"不可展示工具原文"}"#)
                    try await Task.sleep(for: .milliseconds(1800))
                    // A validated public step separates text, even if replayed with another delivery ID.
                    for _ in 0..<2 {
                        try reply("progress", "owned", #"{"messageVersion":1,"sessionId":"owned","turnId":"\#(request.id)","id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","seq":2,"role":"assistant","created":0,"completed":0,"active":false,"parts":[{"kind":"tool","id":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","created":0,"tool":"commandExecution","state":"completed","durationMs":53,"exitCode":0}]}"#)
                    }
                    try reply("progress", "owned", #"{"messageVersion":1,"sessionId":"owned","turnId":"\#(request.id)","id":"step2","role":"assistant","active":false,"created":0,"completed":0,"seq":3,"parts":[{"kind":"text","id":"step2","created":0,"text":"缓存。"}],"fragment":{"index":2,"count":2}}"#)
                }
                try reply("result", "owned", "收到 " + request.text)
                if request.text == "hello" {
                    for _ in 0..<2 {
                        try reply("progress", "owned", #"{"messageVersion":1,"sessionId":"owned","turnId":"\#(request.id)","id":"step2","role":"assistant","active":false,"created":0,"completed":0,"seq":3,"parts":[{"kind":"text","id":"step2","created":0,"text":"正在检查"}],"fragment":{"index":1,"count":2}}"#)
                    }
                }
            }
        }
    }
}
#endif
