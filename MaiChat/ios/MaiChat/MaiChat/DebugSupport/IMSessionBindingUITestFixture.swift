// 隔离模拟器：普通 Native router + AppState 持久化 + 自有 SDK 边界/本机脚本模型。
// 不登录、不读取真实聊天库、不发送网络 IM；只验证宿主适配和明确的回执边界。
#if DEBUG && targetEnvironment(simulator)
import Foundation
import MaiChatCore
import SwiftUI
import UIKit
#if canImport(ImSDK_Plus)
import ImSDK_Plus

private final class OwnedMetadataSDKProbe: @unchecked Sendable {
    private let lock = NSLock()
    private var committed = false
    private var downloads = 0
    private var early = false
    func commit() { lock.lock(); committed = true; lock.unlock() }
    func downloading() { lock.lock(); downloads += 1; early = early || !committed; lock.unlock() }
    func result() -> (Int, Bool) { lock.lock(); defer { lock.unlock() }; return (downloads, early) }
}
private final class OwnedMetadataFileElement: V2TIMFileElem, @unchecked Sendable {
    let probe: OwnedMetadataSDKProbe
    init(probe: OwnedMetadataSDKProbe) { self.probe = probe; super.init() }
    override var uuid: String? { "owned-media-resource" }
    override var filename: String? { "owned-unavailable.txt" }
    override var fileSize: Int32 { 42 }
    override func getUrl(_ urlCallBack: @escaping (String?) -> Void) {
        probe.downloading()
        urlCallBack(nil) // 正常失败下载路径；不访问公网或真实 SDK login。
    }
}
private final class OwnedMetadataSDKMessage: V2TIMMessage, @unchecked Sendable {
    let element: OwnedMetadataFileElement
    init(probe: OwnedMetadataSDKProbe) { element = OwnedMetadataFileElement(probe: probe); super.init() }
    override var msgID: String? { "owned-sdk-raw-metadata" }
    override var sender: String? { "sim-friend-a" }
    override var userID: String? { "sim-friend-a" }
    override var timestamp: Date? { Date(timeIntervalSince1970: 1234.567) }
    override var isSelf: Bool { false }
    override var elemType: V2TIMElemType { V2TIMElemType(rawValue: 6)! }
    override var fileElem: V2TIMFileElem? { element }
}
#endif

@MainActor
private final class SessionBindingTestIMClient: RemoteIMClient {
    var onIncomingToolFrame: ((IncomingRemoteIMToolFrame) async -> RemoteIMToolFrameReceipt)?
    var cameraDelivery: ((String) -> Void)?
    var toolHistoryLoader: ((String, Int, String?) async throws -> RemoteIMToolHistoryPage)?
    func toolHistory(peerUserID: String, count: Int, beforeRemoteID: String?) async throws -> RemoteIMToolHistoryPage {
        if let toolHistoryLoader { return try await toolHistoryLoader(peerUserID, count, beforeRemoteID) }
        return RemoteIMToolHistoryPage(nextCursor: nil, hasMore: false, scannedCount: 0)
    }
    var onIncomingMetadata: ((IncomingRemoteIMMetadata) async -> RemoteIMMetadataReceipt?)?
    let persistenceFence = IMIngressPersistenceFence()
    let metadataGeneration = UUID()
    var incomingPersistenceFence: IMIngressPersistenceFence? { persistenceFence }
    init() {
        persistenceFence.activate(accountTag: RemoteDiagnosticsProtocol.accountTag(sdkAppID: 1,
            ownerUserID: GroupChatUITestData.ownerID), generation: metadataGeneration)
    }
    var onIncomingText: ((IncomingRemoteIMText) -> Void)?
    var onIncomingActivity: ((IncomingRemoteIMActivity) -> Void)?
    var onIncomingVoice: ((IncomingRemoteIMVoice) -> Void)?
    var onIncomingImage: ((IncomingRemoteIMImage) -> Void)?
    var onIncomingFile: ((IncomingRemoteIMFile) -> Void)?
    var onIncomingVideo: ((IncomingRemoteIMVideo) -> Void)?
    var onPresenceStatusChanged: (([String: RemoteIMPresenceStatus]) -> Void)?
    func connect(sdkAppID: Int, userID: String, userSig: String) async throws {}
    func disconnect() async {}
    func sendText(to userID: String, text: String, origin: RemoteIMMessageOrigin,
                  quote: RemoteIMQuote?) async throws -> RemoteIMSendReceipt { throw CancellationError() }
    func sendActivity(to userID: String, signal: RemoteIMActivitySignal) async throws {}
    func sendApprovalDecision(to userID: String, token: String, action: RemoteIMApprovalAction) async throws
        -> RemoteIMSendReceipt { throw CancellationError() }
    func sendVoice(to userID: String, recording: RemoteIMVoiceRecording, origin: RemoteIMMessageOrigin) async throws
        -> RemoteIMSendReceipt { throw CancellationError() }
    func sendImage(to userID: String, image: RemoteIMImageFile, caption: String?, captionAbove: Bool,
                   origin: RemoteIMMessageOrigin) async throws -> RemoteIMSendReceipt {
        guard let cameraDelivery else { throw CancellationError() }
        cameraDelivery(userID + " image")
        return RemoteIMSendReceipt(remoteID: UUID().uuidString, createdAt: Date())
    }
    func sendVideo(to userID: String, video: RemoteIMVideoFile, caption: String?, captionAbove: Bool,
                   origin: RemoteIMMessageOrigin) async throws -> RemoteIMSendReceipt {
        guard let cameraDelivery, video.durationSeconds > 0, video.width > 0, video.height > 0,
              FileManager.default.fileExists(atPath: video.fileURL.path),
              UIImage(contentsOfFile: video.coverFileURL.path) != nil else { throw CancellationError() }
        cameraDelivery(userID + " video")
        return RemoteIMSendReceipt(remoteID: UUID().uuidString, createdAt: Date())
    }
    func sendFile(to userID: String, file: RemoteIMFile, caption: String?, captionAbove: Bool,
                  origin: RemoteIMMessageOrigin) async throws -> RemoteIMSendReceipt { throw CancellationError() }
    func deleteContact(userID: String) async throws {}
    func clearHistory(userID: String) async throws {}
    func refreshUserProfiles(userIDs: [String]) async throws -> [RemoteIMUserProfile] { [] }
    func refreshPresenceStatuses(userIDs: [String]) async throws -> [String: RemoteIMPresenceStatus] { [:] }
    func subscribePresenceStatuses(userIDs: [String]) async throws {}
    func updateApplicationBadgeCount(_ count: Int) {}
}

struct IMSessionBindingUITestRoot: View {
    @StateObject private var state: RemoteIMAppState
    private let client: SessionBindingTestIMClient
    private let historyStore: LocalChatHistoryStore
    @State private var started = false
    @State private var status = "准备 Session IM 宿主测试"
    init() {
        let client = SessionBindingTestIMClient()
        let defaults = UserDefaults(suiteName: "owned-session-binding-" + UUID().uuidString)!
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent("owned-session-im-db-" + UUID().uuidString)
        let historyStore = LocalChatHistoryStore(baseDirectoryURL: directory)
        _state = StateObject(wrappedValue: RemoteIMAppState(settingsStore: LocalSettingsStore(defaults: defaults),
            historyStore: historyStore, client: client, loadedSettings: .empty))
        self.client = client
        self.historyStore = historyStore
    }
    var body: some View {
        RootView().environmentObject(state)
            .overlay(alignment: .bottom) {
                Text(status).font(.caption).padding(10).background(.regularMaterial)
                    .accessibilityIdentifier("im-session-host-status").padding(.bottom, 100)
            }
            .task {
                guard !started else { return }; started = true
                if ProcessInfo.processInfo.arguments.contains("--im-session-wire-v2-ui-test") {
                    runWireV2Contract()
                } else {
                    await runRawSDKMetadata()
                }
            }
    }
    @MainActor private func check(_ value: Bool, _ message: String) throws {
        if !value { throw AIBackendError(message: message) }
    }
    @MainActor private func runWireV2Contract() {
        do {
            // 字段直接来自 producer 冻结 wire contract；不重造 claim/ack ownership。
            let raw = #"""
            {"ok":true,"activities":[{"bridge_id":"owned-wire","scope":{"sdk_app_id":"1","owner_id":"owner","auth_generation":"1","controller_generation":"1"},"peer_id":"peer","session_id":"ses_owned","workspace_key":"workspace","binding_epoch":"2","token":"token","turn_id":"msg_owned","future":{"owned":true},"signal":{"namespace":"multi-ai-code-activity","version":2,"activityId":"evt_owned","sequence":3,"kind":"machine-waiting","active":true,"startedAtMs":1000,"taskStartedAtMs":900,"ttlMs":12000}}],"deliveries":[{"bridge_id":"owned-wire","scope":{"sdk_app_id":"1","owner_id":"owner","auth_generation":"1","controller_generation":"1"},"peer_id":"peer","session_id":"ses_owned","token":"token","dispatch_index":"4","kind":"text","text":"Approve this paid call?","question_id":"qst_owned","future":{"retained":true},"interaction":{"kind":"approval-request","token":"approval-owned","actions":["approve-once","reject"]}}]}
            """#
            let projection = try JSONDecoder().decode(IMSessionBindingProjection.self, from: Data(raw.utf8))
            guard let activity = projection.activities.first, let delivery = projection.deliveries.first,
                  let signal = activity.signal, case .approvalRequest(let request) = delivery.interaction,
                  let scope = delivery.scope else { throw AIBackendError(message: "v2 wire 未被消费") }
            try check(signal.kind == .machineWaiting && signal.sequence == 3 && signal.ttlMilliseconds == 12000,
                      "activity 字段或类型错误")
            try check(try IMSessionJSON.value(activity) == .object(activity.fields), "activity 原字段丢失")
            try check(try IMSessionJSON.value(delivery) == .object(delivery.fields), "delivery 原字段丢失")
            try check(delivery.string("question_id") == "qst_owned" && !request.allows(.approvePrefix),
                      "普通 question/逐次 paid actions 被改写")
            for action in ["claim_activity", "ack_activity", "approval_decision"] {
                try check(!IMSessionBindingControl.accepts(action: action, response: ["ok": .bool(true)]),
                          "缺失控制回执被放行: " + action)
            }
            let requests = IMSessionApprovalRequests()
            requests.recordClaimed(delivery)
            defer { requests.clear(scope: scope) }
            let decision = RemoteIMApprovalDecision(token: request.token, action: .approveOnce)!
            try check(!requests.receive(decision, accountTag: nil, peerID: "peer", messageID: "sdk-1",
                recipientID: "owner", origin: .human, group: false), "错误账号可审批")
            try check(!requests.receive(decision, accountTag: nil, peerID: "peer", messageID: "sdk-1",
                recipientID: "owner", origin: .machine, group: false), "Machine 可审批")
            let ordinary = RemoteIMCloudMetadata(origin: .human)
            try check(RemoteIMCloudMetadataCodec.decode(RemoteIMCloudMetadataCodec.encode(ordinary))?.interaction == nil,
                      "普通文字被当成审批")
            status = "PASS v2 wire: activity/immutable envelopes/paid actions/control replies"
        } catch { status = "FAIL v2 wire: " + error.localizedDescription }
    }
    @MainActor private func wait(_ condition: () -> Bool, _ message: String) async throws {
        let deadline = Date().addingTimeInterval(15)
        while !condition() && Date() < deadline { try await Task.sleep(for: .milliseconds(25)) }
        try check(condition(), message)
    }
    @MainActor private func runRawSDKMetadata() async {
        #if canImport(ImSDK_Plus)
        do {
            let sdk = TencentIMClient()
            try sdk.configureRawIngressIdentityForUITest(sdkAppID: 1, owner: GroupChatUITestData.ownerID)
            let directory = FileManager.default.temporaryDirectory.appendingPathComponent("owned-raw-sdk-" + UUID().uuidString)
            let store = LocalChatHistoryStore(baseDirectoryURL: directory)
            let defaults = UserDefaults(suiteName: "owned-raw-sdk-" + UUID().uuidString)!
            let owner = RemoteIMAppState(settingsStore: LocalSettingsStore(defaults: defaults), historyStore: store,
                client: sdk, loadedSettings: .empty)
            owner.configureGroupUITestFixture()
            let sink = sdk.onIncomingMetadata
            let probe = OwnedMetadataSDKProbe()
            var inserts: [Bool] = []
            sdk.onIncomingMetadata = { metadata in
                let receipt = await sink?(metadata)
                if let receipt { inserts.append(receipt.wasInserted) }
                if receipt?.persisted == true { probe.commit() }
                return receipt
            }
            let message = OwnedMetadataSDKMessage(probe: probe)
            sdk.onRecvNewMessage(msg: message)
            try await wait({ probe.result().0 == 1 }, "真实SDK raw→写库→下载边界未执行")
            let page = try await store.makePersistence().queryMessages(sdkAppID: 1, ownerUserID: GroupChatUITestData.ownerID,
                generation: 1, request: LocalChatMessageQuery(filters: LocalChatMessageFilters(peerID: "sim-friend-a")))
            try check(page.hits.count == 1 && page.hits[0].kind == "file", "失败媒体没有保留普通数据库行")
            try check(!probe.result().1 && inserts == [true], "下载早于真正元数据commit")
            sdk.onRecvNewMessage(msg: message)
            try await wait({ inserts.count == 2 }, "原SDK重放没有走数据库去重")
            try check(inserts == [true, false] && probe.result().0 == 1, "旧行被当作新消息或重新下载")
            status = "PASS raw SDK metadata: actual DB first, unavailable media retained, replay classified"
        } catch { status = "FAIL raw SDK metadata: " + error.localizedDescription }
        #else
        status = "FAIL raw SDK metadata: normal SDK unavailable"
        #endif
    }

}
@MainActor
private final class OwnedHistoryReadGate: ObservableObject {
    @Published var calls = 0
    // Hold the page independently of SDK traffic so opening a different chat
    // or returning to the same chat exercises the real navigation lifetime.
    @Published var cameraResult = "0"
    private var sent = 0
    func delivered(_ result: String) { sent += 1; cameraResult = "\(sent) " + result }
    @Published var localReads = 0
    @Published var committed = 0
    // Send owned data through the ordinary SDK callback, reducer and SQLite
    // writer while a different conversation's first local page is held.
    func streamTools(_ client: SessionBindingTestIMClient, account: String) async throws {
        guard let receive = client.onIncomingToolFrame else { return }
        for i in 1...150 {
            try await Task.sleep(for: .milliseconds(70))
            let id = "owned-call-\(i)"
            let event: [String: Any] = ["protocolVersion": 1, "provider": "codex", "sessionId": "owned-source",
                "threadId": "owned-thread", "turnId": "owned-turn", "itemId": id, "messageId": id,
                "toolType": "commandExecution", "kind": "tool_completed", "sequence": 1,
                "truncated": false, "originalBytes": 0,
                "item": ["id": id, "type": "commandExecution", "command": "owned", "status": "completed",
                         "aggregatedOutput": "owned output", "exitCode": 0]]
            let bytes = try JSONSerialization.data(withJSONObject: event)
            let frame: [String: Any] = ["namespace": "multi-ai-code-tool", "version": 1,
                "transferId": id, "sourceSessionId": "owned-source", "partIndex": 0,
                "partCount": 1, "data": bytes.base64EncodedString()]
            let raw = String(decoding: try JSONSerialization.data(withJSONObject: frame), as: UTF8.self)
            let receipt = await receive(.init(accountTag: account, fromUserID: "sim-tool", frameJSON: raw,
                                              remoteID: id, createdAt: Date(), isHistory: false))
            guard receipt.recognized && receipt.persisted else { return }
            if i == 1 || i == 150 { committed = i }
        }
    }

    private var localWaiters: [CheckedContinuation<Void, Never>] = []
    func holdFirstPeer(_ peer: String) async {
        guard peer == "sim-friend-a" else { return }
        localReads += 1
        await withCheckedContinuation { localWaiters.append($0) }
    }
    private var pending: CheckedContinuation<RemoteIMToolHistoryPage, Never>?
    func read() async -> RemoteIMToolHistoryPage {
        calls += 1
        return await withCheckedContinuation { pending = $0 }
    }
    func release() {
        localWaiters.forEach { $0.resume() }
        localWaiters.removeAll()
        pending?.resume(returning: .init(nextCursor: nil, hasMore: false, scannedCount: 0)); pending = nil
    }
}

struct OwnedLocalHistoryNavigationUITestRoot: View {
    @StateObject private var appState: RemoteIMAppState
    @StateObject private var gate: OwnedHistoryReadGate
    private let client: SessionBindingTestIMClient
    init() {
        let gate = OwnedHistoryReadGate(), client = SessionBindingTestIMClient()
        self.client = client
        if ComposerCamera.simulated { client.cameraDelivery = { gate.delivered($0) } }
        client.toolHistoryLoader = { _, _, _ in await gate.read() }
        _gate = StateObject(wrappedValue: gate)
        let id = UUID().uuidString
        let state = RemoteIMAppState(settingsStore: LocalSettingsStore(defaults: UserDefaults(suiteName: id)!),
            historyStore: LocalChatHistoryStore(baseDirectoryURL: FileManager.default.temporaryDirectory.appendingPathComponent(id)),
            client: client, loadedSettings: .empty)
        if ProcessInfo.processInfo.arguments.contains("--owned-hold-local-page") ||
            ProcessInfo.processInfo.arguments.contains("--owned-hold-preview") {
            state.beforeOwnedInitialPage = { peer in await gate.holdFirstPeer(peer) }
        }
        if ProcessInfo.processInfo.arguments.contains("--owned-fail-first-read") {
            state.beforeOwnedInitialPage = { peer in
                guard gate.localReads == 0 else { return }
                await gate.holdFirstPeer(peer)
                throw CocoaError(.fileReadUnknown)
            }
        }
        _appState = StateObject(wrappedValue: state)
    }
    var body: some View {
        RootView().environmentObject(appState)
            .safeAreaInset(edge: .top) {
                HStack {
                    if ComposerCamera.simulated {
                        Text(gate.cameraResult).accessibilityIdentifier("owned-camera-delivery")
                    }
                    Text(String(gate.committed)).accessibilityIdentifier("owned-committed")
                    Text("Local").accessibilityIdentifier("owned-local-reads").accessibilityValue(String(gate.localReads))
                    Text("SDK reads").accessibilityIdentifier("owned-history-sdk-reads").accessibilityValue(String(gate.calls))
                    Button("Release owned SDK") { gate.release() }.accessibilityIdentifier("owned-history-release")
                }
            }
            .task {
                appState.configureOwnedLocalHistoryNavigationForUITest()
                if ProcessInfo.processInfo.arguments.contains("--owned-hold-local-page") {
                    try? await gate.streamTools(client, account: appState.remoteDiagnosticsAccountTag)
                }
            }
    }
}
// Real local SQLite pages; only the owned read delay is controlled. The exact
// production reader/row markers handle the pan, layout and pixel restoration.
@MainActor
final class OwnedHistoryScrollProbe: ObservableObject {
    @MainActor private final class TickTarget: NSObject {
        weak var owner: OwnedHistoryScrollProbe?
        @objc func tick() { owner?.sample() }
    }
    weak var scroll: UIScrollView?
    private var link: CADisplayLink?
    private var first: CGFloat?
    private var minimum: CGFloat = .infinity
    private var frames = 0
    private var ticks = 0
    private var trackingTicks = 0
    private var draggingTicks = 0
    private var deceleratingTicks = 0
    func start(_ scroll: UIScrollView) {
        self.scroll = scroll
        guard link == nil else { return }
        let target = TickTarget(); target.owner = self
        let link = CADisplayLink(target: target, selector: #selector(TickTarget.tick))
        link.preferredFramesPerSecond = 60;link.add(to: .main, forMode: .common);self.link = link
    }
    func reset() { first = nil;minimum = .infinity;frames = 0 }
    private func sample() {
        ticks += 1
        if scroll?.isTracking == true { trackingTicks += 1 }
        if scroll?.isDragging == true { draggingTicks += 1 }
        if scroll?.isDecelerating == true { deceleratingTicks += 1 }
        // On this runtime isDragging remains true during deceleration. The
        // actual release condition is not tracking plus native deceleration.
        guard let scroll, scroll.isDecelerating, !scroll.isTracking else { return }
        let value = scroll.contentOffset.y + scroll.adjustedContentInset.top
        if first == nil { first = value };minimum = min(minimum, value);frames += 1
    }
    var result: String { "\(frames)|\(first ?? .nan)|\(minimum)|\(scroll != nil)|\(ticks)|\(trackingTicks)|\(draggingTicks)|\(deceleratingTicks)" }
    func stop() { link?.invalidate();link = nil }
}

private struct OwnedHistoryScrollProbeMarker: UIViewRepresentable {
    let probe: OwnedHistoryScrollProbe
    final class Marker: UIView {
        weak var probe: OwnedHistoryScrollProbe?
        override func didMoveToWindow() {
            super.didMoveToWindow();attach()
        }
        override func didMoveToSuperview() { super.didMoveToSuperview();attach() }
        private func attach() {
            DispatchQueue.main.async { [weak self] in
                guard let self, self.window != nil else { return }
                var view = self.superview
                while let current = view {
                    if let scroll = current as? UIScrollView { self.probe?.start(scroll);return };view = current.superview
                }
            }
        }
    }
    func makeUIView(context: Context) -> Marker { let v = Marker();v.isUserInteractionEnabled = false;v.probe = probe;return v }
    func updateUIView(_ view: Marker, context: Context) { view.probe = probe }
}

struct OwnedHistoryPrependUITestRoot: View {
    @StateObject private var anchors = MessageHistoryAnchors()
    @State private var rows: [RemoteIMMessage] = []
    @State private var loading = false
    @State private var more = false
    @State private var persistence: LocalChatHistoryPersistence?
    @State private var directory: URL?
    @State private var pageRelease: CheckedContinuation<Void, Never>?
    @StateObject private var scrollProbe = OwnedHistoryScrollProbe()
    @State private var probeResult = "pending"
    var body: some View {
        ScrollViewReader { proxy in
            VStack {
                HStack {
                    Button("Place at A") { if let id = rows.first?.id { proxy.scrollTo(id, anchor: .top) } }
                        .accessibilityIdentifier("owned-prepend-place-A")
                    Button("Place before edge") { scrollProbe.reset();if rows.count > 4 { proxy.scrollTo(rows[4].id, anchor: .top) } }
                        .accessibilityIdentifier("owned-prepend-before-edge")
                    Button("Place for fling") { scrollProbe.reset();if rows.count > 8 { proxy.scrollTo(rows[8].id, anchor: .top) } }
                        .accessibilityIdentifier("owned-prepend-fling")
                    Button("Release page") { pageRelease?.resume(); pageRelease = nil }
                        .disabled(pageRelease == nil).accessibilityIdentifier("owned-prepend-release")
                    Button("Inspect") { probeResult = scrollProbe.result }.accessibilityIdentifier("owned-scroll-inspect")
                    Text("Loaded").accessibilityIdentifier("owned-prepend-loaded").accessibilityValue(String(rows.count))
                }
                ScrollView {
                    VStack(spacing: 14) {
                        ForEach(rows) { row in
                            Text(row.text).frame(maxWidth: .infinity, minHeight: 80, alignment: .topLeading)
                                .background(MessageHistoryRowMarker(anchors: anchors, keys: [row.id.uuidString]))
                                .id(row.id)
                        }
                        Color.clear.frame(height: 1).background(MessageScrollPositionReader(
                            allowsBottomFollowing: false, minimumOlderDragDistance: 24,
                            olderPrefetchDistance: ProcessInfo.processInfo.environment["MAICHAT_OWNED_PREFETCH"] == "1" ? 1 : 240,
                            historyPrefetchScreens: ProcessInfo.processInfo.environment["MAICHAT_OWNED_PREFETCH"] == "1" ? 1.5 : 0,
                            historyAnchors: anchors, historyScope: "owned-sqlite-prepend",
                            historyHead: rows.first?.id.uuidString ?? "", historyIsLoading: loading,
                            canLoadEarlier: more && !loading, onUserReachedTop: requestOlder,
                            onNearBottomChanged: { _ in }))
                    }.padding(16).background(OwnedHistoryScrollProbeMarker(probe: scrollProbe))
                }.accessibilityIdentifier("owned-prepend-timeline")
            }
            .overlay(alignment: .bottom) { Text(probeResult).font(.caption2).accessibilityIdentifier("owned-scroll-probe") }
        }.task {
            do {
                let root = FileManager.default.temporaryDirectory.appendingPathComponent("OwnedPrepend-" + UUID().uuidString)
                directory = root
                let store = LocalChatHistoryStore(baseDirectoryURL: root).makePersistence()
                persistence = store
                let messages = (0..<60).map { index in RemoteIMMessage(fromUserID: "owned-peer", toUserID: "owned-owner",
                    text: String(format: "ANCHOR MESSAGE %03d", index), direction: .incoming, status: .received,
                    createdAt: Date(timeIntervalSince1970: Double(index + 1))) }
                _ = try await store.persist(mutations: [.upsert(messages, sdkAppID: 1, ownerUserID: "owned-owner")])
                let page = try await store.loadConversationPage(sdkAppID: 1, ownerUserID: "owned-owner",
                    peerUserID: "owned-peer", before: nil, limit: 20)
                rows = page.messages; more = page.hasEarlierMessages
            } catch { rows = [] }
        }.onDisappear { scrollProbe.stop();pageRelease?.resume();pageRelease = nil;if let directory { try? FileManager.default.removeItem(at: directory) } }
    }
    private func requestOlder() -> Bool {
        guard !loading, more, let persistence, let first = rows.first else { return false }
        loading = true
        Task {
            defer { loading = false }
            if ProcessInfo.processInfo.environment["MAICHAT_OWNED_PREPEND_HELD"] == "1" {
                await withCheckedContinuation { pageRelease = $0 }
            } else {
                let ms = Int(ProcessInfo.processInfo.environment["MAICHAT_OWNED_PREPEND_DELAY_MS"] ?? "450") ?? 450
                try? await Task.sleep(for: .milliseconds(ms))
            }
            if let page = try? await persistence.loadConversationPage(sdkAppID: 1, ownerUserID: "owned-owner",
                peerUserID: "owned-peer", before: .init(createdAt: first.createdAt, messageID: first.id), limit: 20) {
                rows.insert(contentsOf: page.messages, at: 0); more = page.hasEarlierMessages
            }
        }
        return true
    }
}
struct OwnedGroupCacheReentryUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(client: SessionBindingTestIMClient(), loadedSettings: .empty)
    @State private var result = "pending"
    var body: some View {
        Text("Owned group reentry").accessibilityIdentifier("owned-group-reentry-result").accessibilityValue(result)
            .task { result = await appState.checkOwnedGroupCacheReentryForUITest() }
    }
}
#endif
