// 文件作用：创建 iOS App 场景，初始化日志、通知、账号状态与全局共享服务。
// 窗口最外层承载 IM 和创作中心共用的语音转写悬浮窗；悬浮窗只负责覆盖显示。
// 启动、后台和返回前台的状态流在此接线，具体业务页面由 RootView 组织。
// 模拟器专用入口用于不触发付费服务的真实界面验收，不进入真机发布路径。
import MaiChatCore
import SwiftUI
import UserNotifications
import UIKit
#if DEBUG && targetEnvironment(simulator)
import PDFKit
#endif

@MainActor
final class IOSBackgroundActivityKeeper {
    static let shared = IOSBackgroundActivityKeeper()

    private var taskIdentifier: UIBackgroundTaskIdentifier = .invalid

    private init() {
    }

    /// 请求 iOS 授予普通 App 的有限后台执行窗口。
    /// 不播放静音音频，也不虚报定位或 VoIP 模式；这些都不是通用 IM 的合法保活方式，
    /// 进程仍会被 iOS 结束。
    func beginIfNeeded() {
        guard taskIdentifier == .invalid else { return }
        taskIdentifier = UIApplication.shared.beginBackgroundTask(
            withName: "MaiChat.IMBackgroundKeepAlive"
        ) { [weak self] in
            Task { @MainActor in
                self?.end(cause: "system-expired")
            }
        }
        let started = taskIdentifier != .invalid
        AppDiagnosticLog.shared.record(
            level: started ? .info : .warning,
            category: "app",
            event: started ? "background-keepalive-started" : "background-keepalive-unavailable",
            fields: [
                "remaining_seconds": remainingSecondsText(),
            ]
        )
    }

    func end(cause: String) {
        guard taskIdentifier != .invalid else { return }
        let identifier = taskIdentifier
        taskIdentifier = .invalid
        UIApplication.shared.endBackgroundTask(identifier)
        AppDiagnosticLog.shared.record(
            level: .info,
            category: "app",
            event: "background-keepalive-ended",
            fields: ["cause": cause]
        )
    }

    private func remainingSecondsText() -> String {
        let remaining = UIApplication.shared.backgroundTimeRemaining
        guard remaining.isFinite, remaining >= 0, remaining <= Double(Int.max) else {
            return "unknown"
        }
        return String(Int(remaining.rounded(.down)))
    }
}

// 普通通知提交后端与策略分开：线上仍只使用 UserNotifications；
// 自有模拟器可在同一控制器上精确暂停异步提交，验证偏好切换的先后顺序。
@MainActor
protocol RemoteIMNotificationDelivery: AnyObject {
    func authorizationStatus() async -> UNAuthorizationStatus
    func add(_ request: UNNotificationRequest) async throws
    func pendingIdentifiers() async -> [String]
    func deliveredIdentifiers() async -> [String]
    func removePending(_ identifiers: [String])
    func removeDelivered(_ identifiers: [String])
    func setBadgeCount(_ count: Int)
}

@MainActor
private final class RemoteIMUserNotificationDelivery: RemoteIMNotificationDelivery {
    private let center: UNUserNotificationCenter
    init(center: UNUserNotificationCenter) { self.center = center }
    func authorizationStatus() async -> UNAuthorizationStatus {
        await center.notificationSettings().authorizationStatus
    }
    func add(_ request: UNNotificationRequest) async throws { try await center.add(request) }
    func pendingIdentifiers() async -> [String] {
        await withCheckedContinuation { continuation in
            center.getPendingNotificationRequests { requests in
                continuation.resume(returning: requests.map(\.identifier))
            }
        }
    }
    func deliveredIdentifiers() async -> [String] {
        await withCheckedContinuation { continuation in
            center.getDeliveredNotifications { notifications in
                continuation.resume(returning: notifications.map { $0.request.identifier })
            }
        }
    }
    func removePending(_ identifiers: [String]) {
        center.removePendingNotificationRequests(withIdentifiers: identifiers)
    }
    func removeDelivered(_ identifiers: [String]) {
        center.removeDeliveredNotifications(withIdentifiers: identifiers)
    }
    func setBadgeCount(_ count: Int) {
        if #available(iOS 16.0, *) { center.setBadgeCount(count) }
    }
}

enum RemoteIMNotificationPostResult: Equatable, Sendable {
    case posted, suppressed, failed
}

@MainActor
final class RemoteIMSystemNotificationCenter: NSObject, ObservableObject, UNUserNotificationCenterDelegate {
    static let shared = RemoteIMSystemNotificationCenter()

    private let center: UNUserNotificationCenter
    private let delivery: any RemoteIMNotificationDelivery
    private let preferences: RemoteIMNotificationPreferences
    private var postingTask: Task<RemoteIMNotificationPostResult, Never>?
    private var postSequence: UInt64 = 0
    private var knownIdentifiers: Set<String> = []
    private var latestBadgeCount: Int?
    private var friendUnread = 0
    // 腾讯 SDK 退后台时会再次询问系统角标。弱引用当前客户端，避免通知中心
    // 延长登录生命周期，或让 SDK 使用上一次只包含普通聊天的值。
    private weak var badgeClient: (any RemoteIMClient)?
    @Published private(set) var sessionUnread = 0
    private let sessionPrefix = "remote-im-message-session-"
    // Only signed push builds register a token. Never persist it in app
    // preferences, diagnostic output or the local conversation database.
    enum SessionPushRegistration: Equatable, Sendable {
        case pending
        case disabled
        case enabled(String)
    }
    private var sessionDeviceToken: String?
    var sessionPushRegistrationDidChange: (() -> Void)?
    var sessionPushRegistration: SessionPushRegistration {
        if isDoNotDisturbEnabled || authorizationStatus == .denied { return .disabled }
        // 首次系统查询与 APNs 回调没有先后保证。等待期间不撤销上次有效登记。
        guard authorizationStatus == .authorized || authorizationStatus == .provisional ||
                authorizationStatus == .ephemeral, let sessionDeviceToken else { return .pending }
        return .enabled(sessionDeviceToken)
    }
    private func updateSessionPush(_ change: () -> Void) {
        let previous = sessionPushRegistration
        change()
        if previous != sessionPushRegistration { sessionPushRegistrationDidChange?() }
    }
    func acceptSessionToken(_ data: Data) {
        guard !data.isEmpty else { return }
        updateSessionPush { sessionDeviceToken = data.map { String(format: "%02x", $0) }.joined() }
    }
    private var sessionPosts: [String:Task<Void, Never>] = [:]
    @Published private(set) var isDoNotDisturbEnabled: Bool
    @Published private(set) var pendingRouteRevision: UInt64 = 0
    @Published private(set) var authorizationStatus: UNAuthorizationStatus = .notDetermined
    // 冷启动时通知点击可能先于 RootView 到达，保留最近一次目标直至前台消费。
    enum NotificationRoute: Sendable {
        case session(String?)
        case studio(String, deliveredAt: Date)
        case chat
        case peer(String)
    }
    private var pendingRoute: NotificationRoute?

    init(defaults: UserDefaults = .standard, delivery: (any RemoteIMNotificationDelivery)? = nil) {
        let center = UNUserNotificationCenter.current()
        let preferences = RemoteIMNotificationPreferences(defaults: defaults)
        self.center = center
        self.delivery = delivery ?? RemoteIMUserNotificationDelivery(center: center)
        self.preferences = preferences
        isDoNotDisturbEnabled = preferences.isDoNotDisturbEnabled
        super.init()
    }

    func install() {
        center.delegate = self
        #if DEBUG && targetEnvironment(simulator)
        // 模拟系统在 RootView 建立前送达的通知点击，不申请真实推送权限。
        if ProcessInfo.processInfo.arguments.contains("--app-bars-layout-ui-test") {
            switch ProcessInfo.processInfo.environment["MAICHAT_NOTIFICATION_LAUNCH"] {
            case "session": queueNotificationRoute(.session(nil))
            case "chat": queueNotificationRoute(.chat)
            default: break
            }
        }
        if StudioContactUITest.enabled,
           let key = ProcessInfo.processInfo.environment["MAICHAT_TEST_STUDIO_ROUTE"],
           let route = Self.studioRoute(["maiim_studio": true, "maiim_room": key]) {
            queueNotificationRoute(route)
        }
        if ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_AUTH_PORT"] == "18190",
           let room = ProcessInfo.processInfo.environment["MAICHAT_TEST_SESSION_ROUTE"] {
            queueNotificationRoute(.session(room))
        }
        #endif
        if isDoNotDisturbEnabled { _ = clearOwnedNotifications(revision: preferences.revision) }
    }

    /// 只更新本机提醒及其远端登记，消息和未读计数保持不变。
    @discardableResult
    func setDoNotDisturb(_ enabled: Bool) -> Task<Void, Never>? {
        guard preferences.setDoNotDisturb(enabled) else { return nil }
        updateSessionPush { isDoNotDisturbEnabled = enabled }
        guard enabled else { return nil }
        let identifiers = Array(knownIdentifiers)
        delivery.removePending(identifiers)
        delivery.removeDelivered(identifiers)
        knownIdentifiers.removeAll()
        return clearOwnedNotifications(revision: preferences.revision)
    }

    func prepareNotification() -> RemoteIMNotificationPreferences.Permit? {
        preferences.prepareNotification()
    }

    private func clearOwnedNotifications(revision: UInt64) -> Task<Void, Never> {
        Task { @MainActor [weak self] in
            guard let self else { return }
            let pending = await self.delivery.pendingIdentifiers()
            guard self.isDoNotDisturbEnabled, self.preferences.revision == revision else { return }
            self.delivery.removePending(pending.filter { $0.hasPrefix("remote-im-message-") })
            let delivered = await self.delivery.deliveredIdentifiers()
            guard self.isDoNotDisturbEnabled, self.preferences.revision == revision else { return }
            self.delivery.removeDelivered(delivered.filter { $0.hasPrefix("remote-im-message-") })
            if let badge = self.latestBadgeCount { self.delivery.setBadgeCount(badge) }
        }
    }

    func requestAuthorizationIfNeeded() async {
        await refreshAuthorizationStatus()
        guard authorizationStatus == .notDetermined else { return }
        _ = try? await center.requestAuthorization(options: [.alert, .sound, .badge])
        await refreshAuthorizationStatus()
    }

    private var authorizationQuery: UInt64 = 0
    func refreshAuthorizationStatus() async {
        authorizationQuery &+= 1
        let query = authorizationQuery
        let status = await delivery.authorizationStatus()
        guard query == authorizationQuery else { return }
        updateSessionPush { authorizationStatus = status }
    }

    func post(
        peerUserID: String, title: String, body: String, badgeCount: Int,
        permit preparedPermit: RemoteIMNotificationPreferences.Permit? = nil
    ) async -> RemoteIMNotificationPostResult {
        // 预览可能晚于下一条消息或已读操作返回；只有普通未读状态更新能
        // 改写权威角标，旧 post 即使仍有有效 permit 也不能把它退回旧值。
        guard let permit = preparedPermit ?? preferences.prepareNotification(),
              preferences.allowsNotification(permit), !Task.isCancelled else { return .suppressed }
        let previous = postingTask
        postSequence &+= 1
        let sequence = postSequence
        // 同一个 peer 继续沿用聚合 ID；串行提交确保旧 add 完成后的撤销
        // 一定早于 off 后新消息的 add，不会误删或覆盖新的同 ID 提醒。
        let task = Task { @MainActor [weak self] in
            if let previous { _ = await previous.value }
            guard let self else { return RemoteIMNotificationPostResult.suppressed }
            return await self.performPost(peerUserID: peerUserID, title: title, body: body,
                                          badgeCount: badgeCount, permit: permit)
        }
        postingTask = task
        let result = await withTaskCancellationHandler {
            await task.value
        } onCancel: {
            task.cancel()
        }
        if postSequence == sequence { postingTask = nil }
        return result
    }

    private func performPost(
        peerUserID: String, title: String, body: String, badgeCount: Int,
        permit: RemoteIMNotificationPreferences.Permit
    ) async -> RemoteIMNotificationPostResult {
        guard preferences.allowsNotification(permit), !Task.isCancelled else { return .suppressed }
        let status = await delivery.authorizationStatus()
        guard preferences.allowsNotification(permit), !Task.isCancelled else { return .suppressed }
        guard status == .authorized || status == .provisional || status == .ephemeral else { return .failed }
        let identifier = notificationIdentifier(peerUserID)
        knownIdentifiers.insert(identifier)
        delivery.removePending([identifier])
        delivery.removeDelivered([identifier])
        let content = UNMutableNotificationContent()
        content.title = title
        content.body = body
        content.sound = .default
        // 查授权的 await 期间未读也可变化。提交时取当前权威值（包括 0），
        // 没有接入未读状态的普通调用方才使用这次请求携带的回退值。
        content.badge = NSNumber(value: latestBadgeCount
            ?? RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: badgeCount))
        content.threadIdentifier = "remote-im-\(peerUserID)"
        content.userInfo = ["peerUserID": peerUserID]
        // 此前最后一次 await 后重新查 permit；关闭免打扰不会使旧 permit 复活。
        guard preferences.allowsNotification(permit), !Task.isCancelled else { return .suppressed }
        do {
            try await delivery.add(UNNotificationRequest(identifier: identifier, content: content, trigger: nil))
            if let badge = latestBadgeCount { delivery.setBadgeCount(badge) }
            guard preferences.allowsNotification(permit), !Task.isCancelled else {
                delivery.removePending([identifier])
                delivery.removeDelivered([identifier])
                return .suppressed
            }
            return .posted
        } catch {
            return preferences.allowsNotification(permit) && !Task.isCancelled ? .failed : .suppressed
        }
    }

    func clear(peerUserID: String, badgeCount: Int) {
        let identifier = notificationIdentifier(peerUserID)
        delivery.removePending([identifier])
        delivery.removeDelivered([identifier])
        knownIdentifiers.remove(identifier)
        updateBadgeCount(badgeCount)
    }

    // Combine only the system badge. Never overwrite the Tencent conversation count.
    func setSessionUnread(_ total: Int, room: String? = nil, roomUnread: Int = 0, notify: Bool = false) {
        let increased = total > sessionUnread
        if total != sessionUnread {
            sessionUnread = max(0, total)
            updateBadgeCount(friendUnread)
        }
        // 每个房间单独合并。查看 A 不得取消 B 的待发通知或覆盖 B 的点击目标。
        if total <= 0 {
            sessionPosts.values.forEach { $0.cancel() }
            sessionPosts.removeAll()
            let ids = knownIdentifiers.filter { $0.hasPrefix(sessionPrefix) }
            delivery.removePending(Array(ids))
            delivery.removeDelivered(Array(ids))
            knownIdentifiers.subtract(ids)
            return
        }
        guard let room, Self.validRoom(room) else { return }
        let identifier = sessionPrefix + room
        if roomUnread <= 0 {
            sessionPosts.removeValue(forKey: room)?.cancel()
            delivery.removePending([identifier])
            delivery.removeDelivered([identifier])
            knownIdentifiers.remove(identifier)
            return
        }
        guard increased, notify, UIApplication.shared.applicationState != .active,
              let permit = prepareNotification() else { return }
        sessionPosts[room]?.cancel()
        sessionPosts[room] = Task { @MainActor [weak self] in
            // Coalesce bursts and never put conversation contents on the lock screen.
            try? await Task.sleep(for: .milliseconds(250))
            guard let self, !Task.isCancelled, self.preferences.allowsNotification(permit) else { return }
            let status = await self.delivery.authorizationStatus()
            guard status == .authorized || status == .provisional || status == .ephemeral,
                  !Task.isCancelled, self.preferences.allowsNotification(permit),
                  UIApplication.shared.applicationState != .active else { return }
            let content = UNMutableNotificationContent()
            content.title = "创作中心"
            content.body = "远端会话有 \(roomUnread) 条未读消息"
            content.userInfo = ["maiim_session": true, "maiim_room": room]
            content.sound = .default
            content.badge = NSNumber(value: self.latestBadgeCount ?? total)
            self.knownIdentifiers.insert(identifier)
            try? await self.delivery.add(UNNotificationRequest(identifier: identifier,
                                                                content: content, trigger: nil))
            if !self.preferences.allowsNotification(permit) || self.sessionUnread == 0 || !self.knownIdentifiers.contains(identifier) {
                self.delivery.removeDelivered([identifier])
            }
            if !Task.isCancelled { self.sessionPosts[room] = nil }
            if let badge = self.latestBadgeCount { self.delivery.setBadgeCount(badge) }
        }
    }

    func bindApplicationBadge(to client: any RemoteIMClient, ordinaryUnread: Int) {
        badgeClient = client
        updateBadgeCount(ordinaryUnread)
    }

    func updateBadgeCount(_ badgeCount: Int) {
        friendUnread = badgeCount
        let count = RemoteIMNewMessageNotificationPolicy.systemBadgeCount(totalUnreadCount: badgeCount + sessionUnread)
        latestBadgeCount = count
        badgeClient?.updateApplicationBadgeCount(count)
        delivery.setBadgeCount(count)
    }

    func consumePendingRoute() -> NotificationRoute? {
        defer { pendingRoute = nil }
        return pendingRoute
    }

    // A Studio alert must never fall through to the last creator or ordinary chat.
    nonisolated private static func studioRoute(_ info: [AnyHashable: Any], deliveredAt: Date = Date()) -> NotificationRoute? {
        guard info["maiim_studio"] as? Bool == true, let key = info["maiim_room"] as? String,
              validRoom(key) else { return nil }
        return .studio(key, deliveredAt: deliveredAt)
    }

    nonisolated static func validRoom(_ key: String) -> Bool {
        key.utf8.count == 64 && key.utf8.allSatisfy { (48...57).contains($0) || (97...102).contains($0) }
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        willPresent notification: UNNotification
    ) async -> UNNotificationPresentationOptions {
        // 这个回调只会在 App 位于前台时触发。前台已经有会话列表和未读红点，
        // 不再叠一层系统横幅；退到后台后由系统按通知内容正常展示。
        []
    }

    nonisolated func userNotificationCenter(
        _ center: UNUserNotificationCenter,
        didReceive response: UNNotificationResponse,
        withCompletionHandler completionHandler: @escaping () -> Void
    ) {
        let request = response.notification.request
        let route: NotificationRoute
        if request.content.userInfo["maiim_studio"] != nil {
            guard let studio = Self.studioRoute(request.content.userInfo, deliveredAt: response.notification.date) else { completionHandler(); return }
            route = studio
        } else if request.content.userInfo["maiim_chat"] as? Bool == true {
            route = .chat
        } else if request.identifier == "remote-im-message-session-summary" ||
                    request.content.userInfo["maiim_session"] as? Bool == true {
            let room = request.content.userInfo["maiim_room"] as? String
            route = .session(room.flatMap { Self.validRoom($0) ? $0 : nil })
        } else if let peer = request.content.userInfo["peerUserID"] as? String,
                  !peer.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            route = .peer(peer)
        } else {
            completionHandler()
            return
        }
        completionHandler()
        // 真机上的异步 UNUserNotificationCenterDelegate 入口运行在协作队列。
        // 从自动生成的异步桥接中调用 UIKit，曾在进入 MainActor 方法前就崩溃。
        // 改由带完成回调的入口显式切到 GCD 主队列，越过真实线程边界后再断言 actor 隔离。
        DispatchQueue.main.async { [weak self] in
            MainActor.assumeIsolated {
                self?.queueNotificationRoute(route)
            }
        }
    }

    private func queueNotificationRoute(_ route: NotificationRoute) {
        pendingRoute = route
        pendingRouteRevision &+= 1
        guard case .peer(let peerUserID) = route else { return }
        AppDiagnosticLog.shared.record(
            level: .info,
            category: "remote-im",
            event: "notification-route-queued",
            fields: [
                "peer": DiagnosticLogPrivacy.stableTag(peerUserID, prefix: "u"),
                "main_thread": Thread.isMainThread ? "true" : "false",
                "revision": String(pendingRouteRevision),
            ]
        )
    }

    private func notificationIdentifier(_ peerUserID: String) -> String {
        "remote-im-message-\(peerUserID)"
    }
}

@MainActor
private final class MaiChatBootstrap: ObservableObject {
    @Published private(set) var appState: RemoteIMAppState?
    @Published private(set) var errorMessage: String?
    private var loading = false
    func load() async {
        guard appState == nil, !loading else { return }
        loading = true
        errorMessage = nil
        defer { loading = false }
        do {
            let loaded = try await RemoteIMBackgroundWork.file {
                _ = RemoteIMBackgroundWork.audioQueue
                try RemoteIMMediaStorage.prepareDirectories()
                let settings = LocalSettingsStore()
                return (settings, settings.load())
            }
            guard !Task.isCancelled else { return }
            let state = RemoteIMAppState(
                settingsStore: loaded.0,
                loadedSettings: loaded.1
            )
            AIMobileHostToolProvider.shared.appState = state
            appState = state
            if state.hasUnifiedAccount {
                // 冷启动只在恢复账号后预取，密钥仅存在内存。会话恢复不等待网络。
                AICloudCredentialSync.accountModelKeysTask()
                AIAssistantModel.shared.startSessionSyncForAccount()
            }
        } catch {
            if !Task.isCancelled { errorMessage = error.localizedDescription }
        }
    }
}

#if MAICHAT_SESSION_APNS
private final class SessionPushDelegate: NSObject, UIApplicationDelegate {
    func application(_ application: UIApplication, didFinishLaunchingWithOptions options:
                     [UIApplication.LaunchOptionsKey: Any]? = nil) -> Bool {
        #if !targetEnvironment(simulator)
        application.registerForRemoteNotifications()
        #endif
        return true
    }
    func application(_ application: UIApplication, didRegisterForRemoteNotificationsWithDeviceToken token: Data) {
        RemoteIMSystemNotificationCenter.shared.acceptSessionToken(token)
    }
}
#endif

// Observe press/release only at the overlay. Publishing the gesture at App
// scope also makes unrelated tabs participate in the overlay animation.
private struct VoiceOverlayHost: View {
    @ObservedObject private var overlay = VoiceTranscriptionOverlayState.shared
    var body: some View {
        if let presentation = overlay.activePresentation {
            VoiceTranscriptionHighlightHost(presentation: presentation).ignoresSafeArea()
        }
    }
}

@main
struct MaiChatApp: App {
    #if MAICHAT_SESSION_APNS
    @UIApplicationDelegateAdaptor(SessionPushDelegate.self) private var sessionPush
    #endif
    @StateObject private var bootstrap = MaiChatBootstrap()

    init() {
        #if MAICHAT_LOCAL_HISTORY_REPAIR && !targetEnvironment(simulator)
        // Explicitly provisioned maintenance builds only. The device launcher
        // supplies verified partition digests, never messages or access tokens.
        // Normal builds have no recovery input or remote import interface.
        if let encoded = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_HISTORY_LINKS"],
           let keys = Data(base64Encoded: encoded), keys.count >= 64, keys.count <= 32 * 33,
           keys.count.isMultiple(of: 32),
           let support = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first {
            let file = support.appendingPathComponent("SessionLocal/messages.sqlite")
            if FileManager.default.fileExists(atPath: file.path) {
                keys.withUnsafeBytes { raw in
                    guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return }
                    for offset in stride(from: 32, to: keys.count, by: 32) {
                        if maiimSessionImportViewerHistory(file.path, base, base.advanced(by: offset), 32) == 0 { break }
                    }
                }
            }
        }
        #endif
        AppDiagnosticLog.shared.install()
        MaiCloudDriveAgentPlaybackCache.shared.cleanupOrphans()
        RemoteIMSystemNotificationCenter.shared.install()
        #if DEBUG && !targetEnvironment(simulator)
        AIPrimaryModelDeviceProbe.startIfRequested()
        #endif
    }

    var body: some Scene {
        WindowGroup {
            Group {
                #if DEBUG
                if let testEntry = MaiChatUITestSupport.entryView() {
                    testEntry
                } else {
                    appContent
                }
                #else
                appContent
                #endif
            }
            .appPreferences()
            .overlay {
                // IM 和创作中心共用的语音悬浮层放在窗口最外侧，始终盖过视频播放器。
                VoiceOverlayHost()
            }
            .task {
                #if DEBUG
                if MaiChatUITestSupport.bypassesBootstrap { return }
                #endif
                await bootstrap.load()
                #if DEBUG && targetEnvironment(simulator)
                await MaiChatUITestSupport.configureAfterBootstrap(bootstrap.appState)
                #endif
            }
        }
    }

    @ViewBuilder private var appContent: some View {
        if let appState = bootstrap.appState {
            RootView().environmentObject(appState)
                .overlay(alignment: .topTrailing) {
                    #if DEBUG
                    MaiChatUITestSupport.overlayProbes(appState: appState)
                    #endif
                }
        } else if let error = bootstrap.errorMessage {
            VStack(spacing: 12) {
                Text("加载失败")
                Text(error).font(AppTypography.detail)
                Button("重试") { Task { await bootstrap.load() } }
            }.padding()
        } else {
            ProgressView("正在加载")
        }
    }
}
