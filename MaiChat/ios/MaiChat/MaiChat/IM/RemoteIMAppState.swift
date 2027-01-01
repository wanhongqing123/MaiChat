// 文件作用：维护 IM 登录、会话、消息和连接状态，向界面发布可显示的数据。
// 阅读边界：网络请求由客户端执行，历史消息由本地存储保存。
// 连接账号、IM SDK 和本地历史，统一维护联系人、未读和消息状态。
import Foundation
import MaiChatCore
import UIKit
import UniformTypeIdentifiers

nonisolated func makeRemoteIMImageFile(
    data: Data,
    contentTypes: [UTType],
    stem: String = "remote-im-image-\(UUID().uuidString)"
) throws -> RemoteIMImageFile {
    let contentType = contentTypes.first(where: { $0.conforms(to: .image) })
    let fileExtension = contentType?.preferredFilenameExtension ?? "jpg"
    let fileURL = RemoteIMMediaStorage.fileURL(
        category: .outgoingImages,
        stem: stem,
        pathExtension: fileExtension
    )
    try data.write(to: fileURL, options: .atomic)

    let image = UIImage(data: data)
    let width = image.map { Int($0.size.width * $0.scale) }
    let height = image.map { Int($0.size.height * $0.scale) }
    return RemoteIMImageFile(fileURL: fileURL, width: width,
                             height: height, sizeBytes: data.count)
}

struct RemoteIMBroadcastResult: Equatable {
    let total: Int
    let failedUserIDs: [String]
}

enum MaiChatSocialAccountOutcome: Sendable {
    case signedIn
    case phoneBindingRequired(MaiChatSocialBindingIntent)
}

private final class AccountInvalidationObservers {
    let tokens: [NSObjectProtocol]

    init(tokens: [NSObjectProtocol]) {
        self.tokens = tokens
    }

    deinit {
        for token in tokens { NotificationCenter.default.removeObserver(token) }
    }
}

@MainActor
final class RemoteIMAppState: ObservableObject, RemoteDiagnosticsContextProvider {
    private struct ConversationHistoryState {
        var hasLoadedInitialPage = false
        var isLoading = false
        var hasEarlierMessages = false
        var oldestLoadedCursor: LocalChatHistoryCursor?
        var initialRead: Task<Void, Never>?
        var initialFailed = false
        // Only the latest row is restored by the conversation-list query.
        var summaryID: UUID?
        var groupRequestID: UUID?
    }

    enum ConnectionState: String {
        case disconnected = "未连接"
        case connecting = "连接中"
        case connected = "已连接"
        case failed = "连接失败"

        var diagnosticName: String {
            switch self {
            case .disconnected: return "disconnected"
            case .connecting: return "connecting"
            case .connected: return "connected"
            case .failed: return "failed"
            }
        }
    }

    @Published var sdkAppIDText = ""
    @Published var masterUserID = "" {
        didSet {
            if oldValue != masterUserID {
                sessionSharing?.stop()
                visibleReadTask?.cancel()
                chatPollTask?.cancel()
                chatPollTask = nil
                workstation.stop()
                studioInbox.reset()
                cancelAvatarMutations()
                refreshPersistedIMQueryAdmission()
            }
        }
    }
    @Published var maiChatAccountID = "" {
        didSet {
            if oldValue != maiChatAccountID { cancelAvatarMutations() }
            if oldValue != maiChatAccountID,
               MaiCloudDriveAgentPlaybackCache.shared.accountChanged(to: maiChatAccountID) {
                agentVideoPresentation = nil
                if let path = AIAssistantModel.shared.previewImage?.filePath,
                   MaiCloudDriveAgentPlaybackCache.shared.ownsAgentImage(path: path) {
                    AIAssistantModel.shared.previewImage = nil
                }
            }
        }
    }
    @Published var maiChatNickname = ""
    @Published var maiChatPhoneMasked: String?
    @Published var newContactUserID = ""
    @Published var newContactRelation: RemoteIMContactRelation = .friend
    @Published var errorMessage: String?
    @Published var agentVideoPresentation: MaiFfplayPresentation? {
        didSet {
            MaiCloudDriveAgentPlaybackCache.shared.presentationChanged(
                to: agentVideoPresentation?.path)
        }
    }
    @Published var connectionState: ConnectionState = .disconnected
    // 仅本机用户主动发送入队时发布；历史回灌和投递状态变化不触发此标识。
    @Published private(set) var locallyQueuedMessageID: UUID?
    @Published var chatState: MasterChatState {
        didSet {
            if oldValue.ownerUserID != chatState.ownerUserID { refreshPersistedIMQueryAdmission() }
        }
    }
    @Published private(set) var groups: [RemoteIMGroup] = []
    @Published private(set) var groupCreationRecovery: RemoteIMGroup? {
        didSet {
            if oldValue?.groupID != groupCreationRecovery?.groupID {
                groupRecoveryGeneration &+= 1
            }
        }
    }
    @Published private(set) var unreadCountByGroupID: [String: Int] = [:] {
        didSet { synchronizeSystemNotificationBadge() }
    }
    @Published var hasCompletedInitialLogin = false
    @Published private(set) var hasUnifiedAccount = false {
        didSet {
            if oldValue != hasUnifiedAccount {
                sessionSharing?.stop()
                visibleReadTask?.cancel()
                chatPollTask?.cancel()
                chatPollTask = nil
                workstation.stop()
                studioInbox.reset()
                if hasUnifiedAccount { startStudioPolling() }
                refreshPersistedIMQueryAdmission()
            }
        }
    }
    // 登录短信的截止时间按号码保留在账号状态中，返回、切换登录方式或重建页面不会重置。
    // 只限制发送短信；验证码校验和密码登录不经过此门禁。
    @Published private var accountCodeCooldown = AccountCodeCooldown()
    // 真实登录 adopt 的代际独立于聊天/历史重建；同账号重新认证也要使旧安全表单失效。
    // 令牌后台刷新不经过 finishAccountLogin，不推进此值，也不会重建页面或清空草稿。
    @Published private var accountAuthenticationGeneration: UInt64 = 0
    @Published var presenceStatusByUserID: [String: RemoteIMPresenceStatus] = [:]
    @Published private(set) var pendingFriendRequests: [RemoteIMFriendRequest] = []
    @Published private(set) var acceptedFriendIMIDs: Set<String> = []
    private var friendAccountByIMID: [String: String] = [:]
    private var friendDisplayByIMID: [String: String] = [:]
    private var friendRequestIDByIMID: [String: String] = [:]

    func maiChatAccountId(forIMUserID userID: String) -> String {
        friendAccountByIMID[userID] ?? ""
    }

    func selfDisplayName() -> String {
        if !maiChatNickname.isEmpty { return maiChatNickname }
        return maiChatAccountID.isEmpty ? "账号 ID 待同步" : maiChatAccountID
    }
    @Published private(set) var unreadCountByUserID: [String: Int] = [:] {
        didSet { synchronizeSystemNotificationBadge() }
    }
    @Published private(set) var userProfileByUserID: [String: RemoteIMUserProfile] = [:]
    @Published private(set) var downloadingVideoKeys = Set<String>()
    @Published private(set) var mediaFileRevision: UInt64 = 0
    @Published private(set) var accountDeletionReceipt: MaiChatAccountDeletionReceipt?
    @Published private(set) var blockedIMUserIDs: Set<String> = []
    @Published private(set) var activityByUserID: [String: RemoteIMActivitySignal] = [:]

    let remoteDesktop: RemoteDesktopSession
    let draft = RemoteIMDraftState()
    lazy var remoteDiagnostics = RemoteDiagnosticsCoordinator(appState: self)

    private let settingsStore: LocalSettingsStore
    // Capture before login and retain across credential/session changes.
    private let messageManager: any IIMClient
    var nativeChat: Bool { messageManager.deliversPresenceWithInbox }
    @Published private(set) var pinnedRooms = Set<String>()
    @Published private(set) var mutedRooms = Set<String>()
    private var nativeReconnect: Task<Void,Never>?
    private var nativeRetries = 0
    private var nativeGroupBefore: [String:String] = [:]
    private var nativeGroupLoading = Set<String>()
    private var nativeGroupLoaded = Set<String>()
    let sessionSharing: SessionSharing?
    private var chatPollTask: Task<Void, Never>?
    private var visibleReadTask: Task<Void, Never>?
    private let workstation: any WorkstationChannel
    let studioInbox: StudioInbox = {
        #if DEBUG && targetEnvironment(simulator)
        if StudioContactUITest.enabled {
            // Exercise the real journal without reading a signed-in user's data.
            let root = StudioContactUITest.diskHistory ? FileManager.default.temporaryDirectory
                .appendingPathComponent(UUID().uuidString, isDirectory: true) : nil
            return StudioInbox(storageRoot: root)
        }
        #endif
        return StudioInbox(storageRoot: StudioInbox.localStorage)
    }()
    private let accountAuth = MaiChatAuthClient.shared
    private var accountInvalidationObservers: AccountInvalidationObservers?
    private var isHandlingAccountInvalidation = false
    private var accountInvalidationReason: MaiChatAuthError?
    private let historyPersistence: LocalChatHistoryPersistence
    private let client: RemoteIMClient
    private let historyDatabasePath: String
    private let shouldConnectOnLaunch: Bool
    private var reconnectOnLaunch: Bool
    private var connectionAttemptGate = RemoteIMConnectionAttemptGate()
    private var didHandleLaunchAutoConnect = false
    private var visibleConversationUserID: String?
    private var visibleGroupID: String?
    private var groupRecoveryGeneration: UInt64 = 0
#if targetEnvironment(simulator)
    private var groupUIFixtureMode = false
    private var groupUIFixtureActivationFailure = false
    private var groupUIFixtureGeneration: UInt64 = 0
#endif
    private var groupHistoryStateByID: [String: ConversationHistoryState] = [:]
    private var visibleGroupMessageLimitByID: [String: Int] = [:]
    private var conversationHistoryStateByUserID: [String: ConversationHistoryState] = [:]
    // 内存中的完整历史供搜索和引用使用；界面只接收已开放的最近消息页。
    // 单聊窗口仅记录逻辑行数。数据库游标和每条工具记录仍使用原 ID。
    private var visibleTimelineLimitByUserID: [String: Int] = [:]
    private var toolPeerEpochs: [String: UInt64] = [:]
    private var clearingToolPeers = Set<String>()
    private var focusedToolRuns: [String: (UUID, UUID)] = [:]

    // 搜索与引用可定位旧消息，但只给界面一个有界的目标窗口。
    private var focusedMessageIDByUserID: [String: UUID] = [:]
    private var conversationHistoryLoadGenerationByUserID: [String: UInt64] = [:]
    nonisolated let persistedIMQueryAdmission = LocalChatMessageQueryAdmission()
    private var historyAccountGeneration: UInt64 = 0 {
        didSet { stopHistoryReserve(); refreshPersistedIMQueryAdmission() }
    }
    private var accountRebuildRequestGeneration: UInt64 = 0
    private var chatHistorySDKAppID: Int? {
        didSet { if oldValue != chatHistorySDKAppID { stopHistoryReserve(); refreshPersistedIMQueryAdmission() } }
    }
    private var pendingHistoryMutations: [LocalChatHistoryMutation] = []
    private var historyEnqueuedSequence: UInt64 = 0
    private var historyCommittedSequence: UInt64 = 0
    private var historySaveTask: Task<Void, Never>?
    private var pendingIncomingRemoteIDs = Set<String>()
    private var pendingRecalls = Set<UUID>()
    private var replyPreparationTask: Task<Void, Never>?
    private var videoMetadataChecks: [String: UInt64] = [:]
    private var videoMetadataSequence: UInt64 = 0
    private var profileRefreshUserIDsInFlight = Set<String>()
    private var profileFetchedForConnection = Set<String>()
    private var profileFetchGeneration = 0
    private var activityExpiryTasks: [String: Task<Void, Never>] = [:]
    private var outgoingTypingTasks: [String: Task<Void, Never>] = [:]
    private var outgoingTypingIDs: [String: String] = [:]
    private var typingSequence: [String: Int] = [:]
    private var typingLastEdit: [String: Date] = [:]
    private var closedActivityIDs: [String] = []
    private var activitySequence: [String: Int] = [:]
    private var transientErrorTask: Task<Void, Never>?
    private let avatarUploader: any MaiAccountAvatarUploading
    // 列表加载可注入隔离数据源；普通宿主未注入时仍使用同一个账号客户端。
    private let friendRequestsLoader: (@Sendable () async throws -> [MaiChatFriendRequest])?
    private let acceptedFriendsLoader: (@Sendable () async throws -> [MaiChatFriend])?
    private var avatarMutations: [UUID: MaiAvatarMutationRequest] = [:]
    private let messagePageSize = ConversationHistoryWindow.pageSize
    // Not published. Refilling must not rebuild the current SwiftUI timeline.
    private var historyReserve: LocalChatHistoryReserve?
    private var reserveTask: Task<Void, Never>?
    private var reserveTarget: LocalHistoryTarget?
    private var reserveGeneration: UInt64 = 0

    private func stopHistoryReserve(_ target: LocalHistoryTarget? = nil) {
        if let target, target != reserveTarget { return }
        reserveGeneration &+= 1
        reserveTask?.cancel()
        reserveTask = nil
        reserveTarget = nil
        if let reader = historyReserve { Task { await reader.close() } }
        historyReserve = nil
    }

    private func startHistoryReserve(_ target: LocalHistoryTarget) {
        if reserveTarget != target {
            stopHistoryReserve()
            reserveTarget = target
        }
        refillHistoryReserve(target)
    }

    private func refillHistoryReserve(_ target: LocalHistoryTarget) {
        guard reserveTarget == target else { return }
        let state: ConversationHistoryState?
        switch target {
        case .peer(let peer):
            guard focusedMessageIDByUserID[peer] == nil, focusedToolRuns[peer] == nil else { return }
            state = conversationHistoryStateByUserID[peer]
        case .group(let group): state = groupHistoryStateByID[group]
        }
        guard let state, state.hasLoadedInitialPage, !state.isLoading,
              state.hasEarlierMessages, let cursor = state.oldestLoadedCursor else { return }
        let account = LocalChatHistoryAccount(sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID)
        guard !account.ownerUserID.isEmpty else { return }
        let reader = historyReserve ?? LocalChatHistoryReserve(databasePath: historyDatabasePath,
                                                              account: account, target: target)
        historyReserve = reader
        reserveTask?.cancel()
        reserveTask = Task(priority: .utility) {
            let texts = await reader.refill(before: cursor)
            // Yield between small batches so incoming text can use the shared parser.
            for start in stride(from: 0, to: texts.count, by: 8) {
                guard !Task.isCancelled else { return }
                do { try await MarkdownPreparation.prepare(Array(texts[start..<min(start + 8, texts.count)])) }
                catch { return }
            }
        }
    }

    private func earlierPage(_ target: LocalHistoryTarget, account: LocalChatHistoryAccount,
                             before cursor: LocalChatHistoryCursor) async throws -> LocalChatHistoryPage {
        if let reader = historyReserve, reader.target == target, reader.account == account,
           let page = await reader.take(before: cursor, limit: messagePageSize) {
            return page
        }
        // A cold, changed or oversized reserve cannot advance the durable cursor.
        switch target {
        case .peer(let peer):
            return try await historyPersistence.loadConversationPage(sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID, peerUserID: peer, before: cursor, limit: messagePageSize, timeline: true)
        case .group(let group):
            return try await historyPersistence.loadGroupConversationPage(sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID, groupID: group, before: cursor, limit: messagePageSize)
        }
    }

    init(
        settingsStore: LocalSettingsStore = LocalSettingsStore(),
        historyStore: LocalChatHistoryStore = LocalChatHistoryStore(),
        client: RemoteIMClient = IMClientFactory.platform(),
        avatarUploader: any MaiAccountAvatarUploading = MaiAccountAvatarUploader(),
        friendRequestsLoader: (@Sendable () async throws -> [MaiChatFriendRequest])? = nil,
        acceptedFriendsLoader: (@Sendable () async throws -> [MaiChatFriend])? = nil,
        loadedSettings: StoredRemoteIMSettings
    ) {
        self.settingsStore = settingsStore
        self.client = client
        self.workstation = InstalledWorkstationChannel(client: client, account: .shared, inbox: studioInbox)
        let manager = IMClientFactory.messages(client: client)
        self.messageManager = manager
        self.sessionSharing = SessionSharing(messages: manager, platform: client)
        self.historyDatabasePath = historyStore.persistentDatabasePath
        self.avatarUploader = avatarUploader
        self.friendRequestsLoader = friendRequestsLoader
        self.acceptedFriendsLoader = acceptedFriendsLoader
        self.remoteDesktop = RemoteDesktopSession()

        var settings = loadedSettings
        let debugRequestedAutoConnect = Self.applyDebugLaunchOverrides(settings: &settings)
        let pendingDeletion = settingsStore.pendingAccountDeletionUserID() != nil
        let hasAccountSession = !pendingDeletion && !KeychainSecretStore(
            account: "maichat-account-refresh-token"
        ).readSecretKey().isEmpty
        let hasRestorableAccount = RemoteIMLoginCredentialPolicy.shouldRestoreSavedSession(
            userID: settings.masterUserID
        ) && hasAccountSession
        self.shouldConnectOnLaunch = hasAccountSession && (debugRequestedAutoConnect ||
            RemoteIMLoginCredentialPolicy.shouldAutoConnectSavedSession(
                userID: settings.masterUserID,
                reconnectOnLaunch: settings.reconnectOnLaunch
            ))
        self.reconnectOnLaunch = settings.reconnectOnLaunch
        self.hasCompletedInitialLogin = hasRestorableAccount
        self.hasUnifiedAccount = hasAccountSession
        self.sdkAppIDText = settings.sdkAppID.map(String.init) ?? ""
        self.masterUserID = settings.masterUserID
        self.maiChatAccountID = hasAccountSession ? settings.maiChatAccountID : ""
        self.maiChatNickname = hasAccountSession ? settings.maiChatNickname : ""
        self.maiChatPhoneMasked = hasAccountSession ? settings.maiChatPhoneMasked : nil
        self.chatHistorySDKAppID = settings.sdkAppID
        self.accountDeletionReceipt = settingsStore.loadDeletionReceipt()
        if hasAccountSession {
            // 升级时只把旧 AI 数据库归属给当前已验证的手机号账号。
            try? AIAssistantWorkspaceLocator.claimLegacyWorkspace(for: settings.masterUserID)
        }

        let loadedState = MasterChatState(
            ownerUserID: settings.masterUserID,
            contacts: Self.contacts(from: settings),
            contactGroups: settings.contactGroups,
            messages: []
        )
        self.chatState = loadedState
        self.historyPersistence = historyStore.makePersistence()
        self.unreadCountByUserID = settings.unreadCountByUserID.filter { userID, count in
            count > 0 && loadedState.contacts.contains(where: { $0.userID == userID })
        }
        self.userProfileByUserID = Dictionary(
            uniqueKeysWithValues: loadedState.contacts.map { contact in
                (
                    contact.userID,
                    RemoteIMUserProfile(
                        userID: contact.userID,
                        displayName: contact.displayName,
                        avatarURL: contact.avatarURL
                    )
                )
            }
        )
        if hasAccountSession, !settings.masterUserID.isEmpty,
           let avatarURL = settings.selfAvatarURL, !avatarURL.isEmpty {
            self.userProfileByUserID[settings.masterUserID] = RemoteIMUserProfile(
                userID: settings.masterUserID,
                displayName: settings.masterUserID,
                avatarURL: avatarURL
            )
        }
        RemoteIMSystemNotificationCenter.shared.bindApplicationBadge(to: client, ordinaryUnread: totalUnreadCount)
        workstation.subscribe(identity: { [weak self] in
            guard let self, self.hasUnifiedAccount else { return nil }
            return WorkstationAccount(owner: self.maiChatAccountID, login: self.masterUserID,
                                      generation: self.accountAuthenticationGeneration)
        }, connected: { [weak self] in self?.connectionState == .connected })
        self.client.onIncomingMetadata = { [weak self] metadata in
            await self?.persistIncomingMetadata(metadata)
        }
        self.client.onIncomingToolFrame = { [weak self] event in
            guard let self else { return RemoteIMToolFrameReceipt(recognized: false, persisted: false) }
            return await self.receiveToolFrame(event)
        }
        self.client.onMessageRevoked = { [weak self] owner, id in
            guard let self, !self.nativeChat, self.chatState.ownerUserID == owner else { return }
            let generation = self.accountAuthenticationGeneration
            Task { @MainActor [weak self] in
                guard let self, self.accountAuthenticationGeneration == generation else { return }
                do {
                    if try await !self.persistRecall(id), self.accountAuthenticationGeneration == generation {
                        self.showTransientError("撤回状态未能保存，请稍后重试")
                    }
                } catch {
                    if self.accountAuthenticationGeneration == generation { self.showTransientError("撤回状态未能保存") }
                }
            }
        }
        self.client.onIncomingText = { [weak self] event in
            Task { @MainActor in
                await self?.receive(event)
            }
        }
        self.client.onIncomingGroupText = { [weak self] event in
            Task { @MainActor in await self?.receive(event) }
        }
        self.client.onGroupMembershipChanged = { [weak self] in
            Task { @MainActor in await self?.refreshJoinedGroups() }
        }
        self.client.onIncomingActivity = { [weak self] event in
            self?.receive(event)
        }
        self.client.onIncomingVoice = { [weak self] event in
            Task { @MainActor in
                await self?.receive(event)
            }
        }
        self.client.onIncomingImage = { [weak self] event in
            Task { @MainActor in
                await self?.receive(event)
            }
        }
        self.client.onIncomingFile = { [weak self] event in
            Task { @MainActor in
                await self?.receive(event)
            }
        }
        self.client.onIncomingVideo = { [weak self] event in
            Task { @MainActor in
                await self?.receive(event)
            }
        }
        AppDiagnosticLog.shared.setPerformanceAccount(remoteDiagnosticsAccountTag)
        self.client.onPresenceStatusChanged = { [weak self] updates in
            Task { @MainActor in
                guard let self, !self.messageManager.deliversPresenceWithInbox else { return }
                self.applyPresenceStatusUpdates(updates)
            }
        }
        self.client.onSelfProfileChanged = { [weak self] profile in
            guard let self, self.hasUnifiedAccount, profile.userID == self.masterUserID else { return }
            self.userProfileByUserID[profile.userID] = profile
            _ = self.settingsStore.saveImmediately(self.currentStoredSettings())
        }
        let sessionReplacedToken = NotificationCenter.default.addObserver(
            forName: .maiChatAccountSessionReplaced, object: nil, queue: .main
        ) { [weak self] _ in
            Task { @MainActor [weak self] in
                await self?.handleAccountSessionInvalidation(.sessionReplaced)
            }
        }
        let deviceSlotToken = NotificationCenter.default.addObserver(
            forName: .maiChatAccountDeviceSlotRequired, object: nil, queue: .main
        ) { [weak self] _ in
            Task { @MainActor [weak self] in
                await self?.handleAccountSessionInvalidation(.deviceSlotRequired)
            }
        }
        let accountDeletionToken = NotificationCenter.default.addObserver(
            forName: .maiChatAccountDeletion, object: nil, queue: .main
        ) { [weak self] _ in
            Task { @MainActor [weak self] in
                await self?.handleAccountSessionInvalidation(.accountDeleted)
            }
        }
        accountInvalidationObservers = AccountInvalidationObservers(
            tokens: [sessionReplacedToken, deviceSlotToken, accountDeletionToken])
        if let pendingOwner = settingsStore.pendingAccountDeletionUserID() {
            Task { [weak self] in
                await self?.purgeDeletedAccountData(ownerUserID: pendingOwner)
            }
        }
        Task { [weak self] in
            await self?.loadConversationSummariesForCurrentAccount()
        }
        Task { [weak self] in
            await self?.loadStoredGroupsForCurrentAccount()
        }
        refreshPersistedIMQueryAdmission()
    }

    var selectedContact: RemoteIMContact? {
        guard let selectedPeerID = chatState.selectedPeerID else { return nil }
        return chatState.contacts.first(where: { $0.userID == selectedPeerID })
    }

    var totalUnreadCount: Int {
        unreadCountByUserID.values.reduce(0, +) + unreadCountByGroupID.values.reduce(0, +)
    }

    var selectedGroupID: String? { chatState.selectedGroupID }

#if DEBUG && targetEnvironment(simulator)
    func showOwnedHistoryActivity(_ userID: String = "im-test-peer") {
        guard chatState.ownerUserID == "im-layout-test" else { return }
        activityByUserID[userID] = RemoteIMActivitySignal(
            activityID: "owned-task", kind: .machineWorking, active: true, ttlMilliseconds: 30000)
    }

    func receiveOwnedHistoryIncomingForUITest() async {
        guard ProcessInfo.processInfo.environment["MAICHAT_IM_REVERSE_INCOMING"] == "1",
              chatState.ownerUserID == "im-layout-test" else { return }
        await receive(IncomingRemoteIMText(fromUserID: "im-test-peer",
            text: "OWNED AFTER REVERSE INCOMING\nOWNED LINE 2\nOWNED LINE 3\nOWNED LINE 4\nOWNED LINE 5\nOWNED INCOMING END",
            remoteID: "owned-reverse-" + UUID().uuidString, origin: .human,
            approvalRequest: nil, approvalDecision: nil, createdAt: Date()))
    }

    func checkOwnedGroupCacheReentryForUITest() async -> String {
        guard ProcessInfo.processInfo.arguments.contains("--owned-group-cache-reentry-ui-test") else { return "missing-explicit-fixture" }
        let suffix = UUID().uuidString
        let owner = "owned-cache-owner-" + suffix, group = "owned-cache-group-" + suffix
        masterUserID = owner; chatHistorySDKAppID = 1
        groups = [.init(groupID: group, name: "Owned cached group", memberCount: 2)]
        chatState = MasterChatState(ownerUserID: owner, contacts: [], messages: [])
        let items = (0..<40).compactMap { index in
            chatState.receiveGroupText("OWNED GROUP " + String(index), groupID: group,
                fromUserID: "owned-peer", remoteID: "owned-group-" + String(index),
                now: Date(timeIntervalSince1970: Double(index + 1)))
        }
        do {
            // Normal startup restores group metadata asynchronously. Seed that
            // same metadata store before yielding, rather than letting an empty
            // fixture metadata page erase the owned group during the check.
            try await persistGroupMetadata()
            _ = try await historyPersistence.persist(mutations: [.upsert(items, sdkAppID: 1, ownerUserID: owner)])
            let page = try await historyPersistence.loadGroupConversationPage(sdkAppID: 1, ownerUserID: owner,
                groupID: group, before: nil, limit: 40)
            guard page.messages.count == 40, !page.hasEarlierMessages else { return "database-count=\(page.messages.count),more=\(page.hasEarlierMessages)" }
            chatState.mergeMessages(page.messages, historyPage: true)
            groupHistoryStateByID[group] = ConversationHistoryState(hasLoadedInitialPage: true, isLoading: false,
                hasEarlierMessages: false, oldestLoadedCursor: page.messages.first.map {
                    LocalChatHistoryCursor(createdAt: $0.createdAt, messageID: $0.id)
                })
            visibleGroupMessageLimitByID[group] = 40
            guard groupMessages(groupID: group).count == 40 else { return "cache-count=\(groupMessages(groupID: group).count)" }
            // The ordinary reentry path resets visibility, not the local cache.
            selectGroup(groupID: group)
            guard groupMessages(groupID: group).count == 20, hasEarlierGroupMessages(groupID: group) else { return "reentry-count=\(groupMessages(groupID: group).count),earlier=\(hasEarlierGroupMessages(groupID: group))" }
            await loadEarlierGroupMessages(groupID: group)
            return groupMessages(groupID: group).count == 40 && groupMessages(groupID: group).first?.text == "OWNED GROUP 0" ? "true" : "expanded-count=\(groupMessages(groupID: group).count)"
        } catch { return "fixture-persistence-error" }
    }
    var beforeOwnedInitialPage: ((String) async throws -> Void)?
    func configureOwnedLocalHistoryNavigationForUITest() {
        guard ProcessInfo.processInfo.arguments.contains("--owned-local-history-navigation-ui-test") else { return }
        let owner = GroupChatUITestData.ownerID, peer = "sim-friend-a"
        masterUserID = owner; chatHistorySDKAppID = 1; connectionState = .connected
        chatState = MasterChatState(ownerUserID: owner,
            contacts: [.init(userID: peer, displayName: "Owned local conversation"),
                       .init(userID: "sim-friend-b", displayName: "Owned second conversation")],
            messages: (0..<20).map { index in
                RemoteIMMessage(fromUserID: peer, toUserID: owner, text: "OWNED LOCAL HISTORY \(index)",
                    direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: Double(index + 1)))
            } + [RemoteIMMessage(fromUserID: "sim-friend-b", toUserID: owner, text: "OWNED OTHER HISTORY",
                                 direction: .incoming, status: .received, createdAt: Date(timeIntervalSince1970: 1))])
        if ProcessInfo.processInfo.arguments.contains("--owned-preview-only") {
            // Simulate a cold contact outside the warmed window. Only the preview is resident.
            let rows = chatState.messages(with: peer)
            chatState.removeMessages(with: peer)
            let summary = Array(rows.suffix(1))
            markConversationSummaries(summary, owner: owner)
            chatState.mergeMessages(summary)
            let hold = beforeOwnedInitialPage
            beforeOwnedInitialPage = { [historyPersistence] peer in
                try await hold?(peer)
                _ = try await historyPersistence.persist(mutations: [.upsert(rows, sdkAppID: 1, ownerUserID: owner)])
                try await Task.sleep(for: .milliseconds(40))
            }
        }
        if ProcessInfo.processInfo.arguments.contains("--owned-fail-first-read") {
            chatState.removeMessages(with: peer)
        }
        hasCompletedInitialLogin = true
    }
    // 正常好友页复用本地账号样本，覆盖列表、账号复制与资料字体；不依赖线上好友数据。
    func configureTypographyUITestFriends() {
        guard ProcessInfo.processInfo.arguments.contains("--typography-ui-test") else { return }
        acceptedFriendIMIDs = Set(chatState.contacts.map(\.userID))
        if ProcessInfo.processInfo.arguments.contains("--contacts-profile-ui-test") {
            friendAccountByIMID = Dictionary(uniqueKeysWithValues: chatState.contacts.map {
                ($0.userID, "sample-account-\($0.userID)")
            })
        }
        if ProcessInfo.processInfo.arguments.contains("--im-list-font-ui-test") {
            // 只在隔离模拟器补齐群聊和未读徽标，普通账号及历史不经过此分支。
            // 阻止异步的本地群恢复覆盖样本；联网刷新也复用既有群聊夹具隔离。
            groupUIFixtureMode = true
            connectionState = .connected
            groups = [RemoteIMGroup(groupID: "font-group", name: "偏好设置", memberCount: 3)]
            chatState.receiveGroupText("偏好设置", groupID: "font-group",
                fromUserID: "bars-peer-34", now: Date(timeIntervalSince1970: 900))
            unreadCountByUserID["bars-peer-34"] = 10
            unreadCountByGroupID["font-group"] = 7
        }
    }

    func configureGroupUITestFixture() {
        let arguments = ProcessInfo.processInfo.arguments
        guard arguments.contains("--im-group-ui-test") ||
              arguments.contains("--im-group-activation-fail-ui-test") else { return }
        groupUIFixtureMode = true
        groupUIFixtureGeneration &+= 1
        groupUIFixtureActivationFailure = arguments.contains("--im-group-activation-fail-ui-test")
        historyAccountGeneration &+= 1
        sdkAppIDText = "1"
        chatHistorySDKAppID = 1
        masterUserID = GroupChatUITestData.ownerID
        maiChatAccountID = GroupChatUITestData.ownerID
        maiChatNickname = GroupChatUITestData.nickname
        hasUnifiedAccount = true
        hasCompletedInitialLogin = true
        connectionState = .connected
        let contacts = GroupChatUITestData.contacts
        chatState = MasterChatState(ownerUserID: masterUserID, contacts: contacts, messages: [])
        acceptedFriendIMIDs = Set(contacts.map(\.userID))
        if let fence = client.incomingPersistenceFence,
           (try? fence.capture(accountTag: RemoteDiagnosticsProtocol.accountTag(sdkAppID: 1, ownerUserID: masterUserID),
                               peerID: "sim-friend-a")) == nil {
            fence.activate(accountTag: RemoteDiagnosticsProtocol.accountTag(sdkAppID: 1, ownerUserID: masterUserID), generation: UUID())
        }
        friendDisplayByIMID = Dictionary(uniqueKeysWithValues: contacts.map { ($0.userID, $0.displayName) })
        userProfileByUserID = Dictionary(uniqueKeysWithValues: contacts.map {
            ($0.userID, RemoteIMUserProfile(userID: $0.userID, displayName: $0.displayName, avatarURL: nil))
        })
        groups = []
        groupCreationRecovery = nil
        unreadCountByGroupID = [:]
    }

    func dropGroupForUITest(groupID: String) {
        guard groupUIFixtureMode, groups.contains(where: { $0.groupID == groupID }) else { return }
        groupUIFixtureGeneration &+= 1
        groups.removeAll { $0.groupID == groupID }
        if chatState.selectedGroupID == groupID { chatState.clearSelectedGroup() }
        if groupCreationRecovery?.groupID == groupID { groupCreationRecovery = nil }
        if visibleGroupID == groupID { visibleGroupID = nil }
        unreadCountByGroupID[groupID] = nil
        stopHistoryReserve(.group(groupID))
        groupHistoryStateByID[groupID] = nil
        visibleGroupMessageLimitByID[groupID] = nil
    }

    func switchOwnerForUITest() {
        guard groupUIFixtureMode else { return }
        groupUIFixtureGeneration &+= 1
        historyAccountGeneration &+= 1
        accountRebuildRequestGeneration &+= 1
        masterUserID = GroupChatUITestData.switchedOwnerID
        maiChatAccountID = masterUserID
        maiChatNickname = GroupChatUITestData.switchedNickname
        chatState = MasterChatState(ownerUserID: masterUserID)
        groups = []
        groupCreationRecovery = nil
        unreadCountByGroupID = [:]
        unreadCountByUserID = [:]
        acceptedFriendIMIDs = []
        friendDisplayByIMID = [:]
        userProfileByUserID = [:]
        visibleConversationUserID = nil
        visibleGroupID = nil
        conversationHistoryStateByUserID = [:]
        focusedToolRuns = [:]
        visibleTimelineLimitByUserID = [:]
        focusedMessageIDByUserID = [:]
        conversationHistoryLoadGenerationByUserID = [:]
        pendingIncomingRemoteIDs = []
        groupHistoryStateByID = [:]
        visibleGroupMessageLimitByID = [:]
    }
#endif

    func showTransientError(_ message: String, duration: Duration = .seconds(3)) {
        transientErrorTask?.cancel()
        errorMessage = message
        transientErrorTask = Task { @MainActor [weak self] in
            try? await Task.sleep(for: duration)
            guard !Task.isCancelled, let self, self.errorMessage == message else { return }
            self.errorMessage = nil
            self.transientErrorTask = nil
        }
    }

    func profile(for userID: String) -> RemoteIMUserProfile {
        let accountName = userID == masterUserID && hasUnifiedAccount
            ? selfDisplayName() : friendDisplayByIMID[userID]
        if let profile = userProfileByUserID[userID] {
            return RemoteIMUserProfile(userID: userID,
                displayName: accountName ?? profile.displayName, avatarURL: profile.avatarURL)
        }
        if let contact = chatState.contacts.first(where: { $0.userID == userID }) {
            return RemoteIMUserProfile(
                userID: contact.userID, displayName: accountName ?? contact.displayName,
                avatarURL: contact.avatarURL
            )
        }
        return RemoteIMUserProfile(userID: userID,
            displayName: accountName ?? userID, avatarURL: nil)
    }

    // 本机账号快照不等同于在线校验；断网仍能读已登录账号，不伪造实时验证结果。
    func currentAccountProfile() -> MaiChatCurrentAccountProfile {
        guard hasUnifiedAccount, !maiChatAccountID.isEmpty, !masterUserID.isEmpty else {
            return MaiChatCurrentAccountProfile(loggedIn: false)
        }
        return MaiChatCurrentAccountProfile(loggedIn: true, accountID: maiChatAccountID,
            imUserID: masterUserID, nickname: maiChatNickname.isEmpty ? nil : maiChatNickname,
            phoneMasked: maiChatPhoneMasked, avatarURL: profile(for: masterUserID).avatarURL)
    }

    func changeSelfAvatar(fileURL: URL, requestID: String? = nil) async throws -> String {
        try await changeSelfAvatar(requestID: requestID) { try MaiAvatarImagePreparation.jpeg(fileURL: fileURL) }
    }

    // 普通设置页与工具只在图片来源上有区别；后续上传、账号保护和 SDK 提交共用此方法。
    func uploadSelfAvatar(image: UIImage) async -> Bool {
        do {
            _ = try await changeSelfAvatar { try MaiAvatarImagePreparation.jpeg(image: image) }
            return true
        } catch is CancellationError {
            return false
        } catch {
            showTransientError((error as? MaiChatAvatarError)?.localizedDescription ?? "头像修改失败，请重试")
            return false
        }
    }

    private func cancelAvatarMutations() {
        for request in avatarMutations.values { request.cancel() }
    }

    @discardableResult func cancelAvatarMutation(requestID: String) -> Bool {
        let matching = avatarMutations.values.filter { $0.externalID == requestID }
        for request in matching { request.cancel() }
        return !matching.isEmpty
    }

    private func changeSelfAvatar(requestID: String? = nil,
                                  prepare: @escaping @Sendable () throws -> Data) async throws -> String {
        guard hasUnifiedAccount, !maiChatAccountID.isEmpty, !masterUserID.isEmpty else {
            throw MaiChatAvatarError.signInRequired
        }
        guard connectionState == .connected else { throw MaiChatAvatarError.imUnavailable }
        // 普通设置页与不同 Agent Session 共用同一闸门；不能让旧 SDK 回调覆盖较新的头像。
        // 取消只标记请求，直到上传结束或已派发 SDK 回调确认/超时后才在 defer 释放。
        guard avatarMutations.isEmpty else { throw MaiChatAvatarError.busy }
        guard let request = MaiAvatarMutationRequest(externalID: requestID) else { throw MaiChatAvatarError.invalidResponse }
        let identity = remoteDiagnosticsIdentity, accountID = maiChatAccountID, userID = masterUserID
        avatarMutations[request.id] = request
        defer { avatarMutations[request.id] = nil }
        return try await withTaskCancellationHandler {
            try Task.checkCancellation()
            let jpeg = try await Task.detached(priority: .userInitiated, operation: prepare).value
            try request.checkActive()
            guard remoteDiagnosticsIdentity == identity else { throw MaiChatAvatarError.accountChanged }
            let url = try await avatarUploader.upload(jpeg: jpeg, accountID: accountID, request: request)
            try request.checkActive()
            guard remoteDiagnosticsIdentity == identity, connectionState == .connected else {
                throw MaiChatAvatarError.accountChanged
            }
            do {
                if nativeChat {
                    guard request.beginSDKMutation() else { throw CancellationError() }
                    try await accountAuth.changeChat("set-avatar",fields:["avatar_url":url])
                    request.confirmSDKMutation()
                } else {
                    try await client.setSelfAvatar(url: url, expectedUserID: userID, request: request)
                }
            } catch is CancellationError { throw CancellationError() }
            catch { throw MaiChatAvatarError.sdkRejected }
            guard request.wasConfirmedBySDK else { throw MaiChatAvatarError.sdkRejected }
            // SDK 已确认旧账号写入时，真实结果仍是成功；新账号的界面和缓存保持隔离。
            guard remoteDiagnosticsIdentity == identity else { return url }
            let current = profile(for: userID)
            userProfileByUserID[userID] = RemoteIMUserProfile(userID: userID,
                displayName: current.displayName, avatarURL: url)
            RemoteIMAvatarImageStore.shared.store(jpeg, for: url)
            _ = settingsStore.saveImmediately(currentStoredSettings())
            return url
        } onCancel: { request.cancel() }
    }

    var shouldShowInitialLogin: Bool {
        !hasCompletedInitialLogin
    }

    var canSend: Bool {
        connectionState == .connected &&
        selectedContact != nil &&
        !draft.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    var canSendVoice: Bool {
        connectionState == .connected && selectedContact != nil
    }

    var canSendImage: Bool {
        connectionState == .connected && selectedContact != nil
    }

    var canSendVideo: Bool {
        connectionState == .connected && selectedContact != nil
    }

    var canSendFile: Bool {
        connectionState == .connected && selectedContact != nil
    }

    func presenceStatus(for contact: RemoteIMContact) -> RemoteIMPresenceStatus {
        presenceStatusByUserID[contact.userID] ?? .unknown
    }

    @discardableResult
    func saveSettings() async -> Bool {
        do {
            guard await rebuildChatStateForCurrentAccount() else { return false }
            settingsStore.save(currentStoredSettings())
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            let errorValue = error as NSError
            logIM(
                level: .error,
                event: "settings-save-failed",
                fields: [
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                ]
            )
            return false
        }
    }

    /// 用绝对截止时间计算剩余秒数，后台暂停界面计时也不会延长一分钟的等待。
    func accountCodeRetryAfter(phone: String, at date: Date = Date()) -> Int {
        accountCodeCooldown.retryAfter(phone: phone, at: date)
    }

    func isRequestingAccountCode(phone: String) -> Bool {
        accountCodeCooldown.isRequesting(phone: phone)
    }

    func requestAccountCode(
        phone: String, purpose: String = "login", ageConfirmed: Bool
    ) async throws -> MaiChatAuthChallenge {
        // 绑定手机沿用其已有流程；普通登录的所有发码入口共用此发送门禁。
        guard purpose == "login" else {
            return try await accountAuth.requestCode(
                phone: phone, purpose: purpose, ageConfirmed: ageConfirmed
            )
        }
        guard accountCodeCooldown.beginRequest(phone: phone) else {
            throw MaiChatAuthError.requestFailed("请稍候再获取验证码")
        }
        var resendAfter: Int?
        defer { accountCodeCooldown.finishRequest(phone: phone, resendAfter: resendAfter) }
        let challenge = try await accountAuth.requestCode(
            phone: phone, purpose: purpose, ageConfirmed: ageConfirmed
        )
        resendAfter = challenge.resendAfter
        return challenge
    }

    func loginWithAccountCode(
        phone: String, challengeId: String, code: String, ageConfirmed: Bool
    ) async throws {
        let session = try await accountAuth.verifyCode(
            phone: phone, challengeId: challengeId, code: code,
            ageConfirmed: ageConfirmed
        )
        try await finishAccountLogin(session)
    }

    func loginWithAccountPassword(
        account: String, password: String, ageConfirmed: Bool
    ) async throws {
        let session = try await accountAuth.loginWithPassword(
            account: account, password: password, ageConfirmed: ageConfirmed
        )
        try await finishAccountLogin(session)
    }

    /// 普通界面只接收登录结果；微信/QQ SDK 的凭据交由账号客户端和服务端核验。
    func loginWithSocialCredential(
        _ credential: MaiChatSocialCredential, ageConfirmed: Bool
    ) async throws -> MaiChatSocialAccountOutcome {
        let result = try await accountAuth.loginSocial(
            credential: credential, ageConfirmed: ageConfirmed
        )
        switch result {
        case let .signedIn(session):
            try await finishAccountLogin(session)
            return .signedIn
        case let .bindingRequired(intent):
            return .phoneBindingRequired(intent)
        }
    }

    func requestSocialBindingCode(
        phone: String, ageConfirmed: Bool
    ) async throws -> MaiChatAuthChallenge {
        try await requestAccountCode(
            phone: phone, purpose: "social_bind", ageConfirmed: ageConfirmed
        )
    }

    func completeSocialBinding(
        intent: MaiChatSocialBindingIntent, phone: String,
        challengeId: String, code: String, ageConfirmed: Bool
    ) async throws {
        let session = try await accountAuth.bindSocial(
            intent: intent, phone: phone, challengeId: challengeId,
            code: code, ageConfirmed: ageConfirmed
        )
        try await finishAccountLogin(session)
    }

    /// 领取账号临时 ASR 凭据；两处输入栏共用账号会话，不创建独立密钥来源。
    func asrCredential(sentence: Bool = false) async throws -> MaiChatASRCredential {
        let identity = remoteDiagnosticsIdentity
        guard hasUnifiedAccount else { throw MaiChatAuthError.sessionExpired }
        let credential = try await (sentence ? accountAuth.sentenceCredential() : accountAuth.asrCredential())
        try Task.checkCancellation()
        guard hasUnifiedAccount, remoteDiagnosticsIdentity == identity else {
            throw MaiChatAuthError.identityMismatch
        }
        return credential
    }

    /// 阿里云与腾讯共享账号身份校验，令牌只在当前登录代际内使用。
    func aliyunASRCredential() async throws -> MaiChatAliyunASRCredential {
        let identity = remoteDiagnosticsIdentity
        guard hasUnifiedAccount else { throw MaiChatAuthError.sessionExpired }
        let credential = try await accountAuth.aliyunASRCredential()
        try Task.checkCancellation()
        guard hasUnifiedAccount, remoteDiagnosticsIdentity == identity else {
            throw MaiChatAuthError.identityMismatch
        }
        return credential
    }

    /// 登录与有效会话恢复后立即预取；转写启动复用账号客户端中的缓存或同一领取任务。
    private func prefetchASRCredentialAfterLogin() {
        let identity = remoteDiagnosticsIdentity
        Task { @MainActor [weak self] in
            guard let self, self.hasUnifiedAccount,
                  self.remoteDiagnosticsIdentity == identity else { return }
            // 只预取当前选择的服务；凭据暂不可用不影响登录，长按时可重新领取。
            switch SpeechRecognitionProvider.selected() {
            case .tencent: _ = try? await self.asrCredential()
            case .aliyun: _ = try? await self.aliyunASRCredential()
            }
        }
    }

    func setAccountPassword(_ password: String, expectedIdentity: String? = nil) async throws {
        // 普通设置页和 Agent 打开的页均绑定进入时的账号；密码本身不进入 Agent 协议。
        let identity = expectedIdentity ?? remoteDiagnosticsIdentity
        guard hasUnifiedAccount, remoteDiagnosticsIdentity == identity else {
            throw MaiChatAuthError.identityMismatch
        }
        try await accountAuth.setPassword(password)
        guard hasUnifiedAccount, remoteDiagnosticsIdentity == identity else {
            throw MaiChatAuthError.identityMismatch
        }
    }

    func setMaiChatNickname(_ nickname: String) async throws {
        guard hasUnifiedAccount else { throw MaiChatAuthError.sessionExpired }
        let identity = remoteDiagnosticsIdentity
        let user = try await accountAuth.updateNickname(nickname)
        guard remoteDiagnosticsIdentity == identity,
              user.imUserId == masterUserID else {
            throw MaiChatAuthError.identityMismatch
        }
        maiChatNickname = user.nickname ?? ""
        _ = settingsStore.saveImmediately(currentStoredSettings())
    }

    func resetAccountPassword(
        phone: String, challengeId: String, code: String,
        newPassword: String, ageConfirmed: Bool
    ) async throws {
        let session = try await accountAuth.resetPassword(
            phone: phone, challengeId: challengeId, code: code,
            newPassword: newPassword, ageConfirmed: ageConfirmed
        )
        try await finishAccountLogin(session)
    }

    #if DEBUG && targetEnvironment(simulator)
    func prepareStudioMailFixture(_ roster: StudioRoster) async throws {
        guard ProcessInfo.processInfo.arguments.contains("--studio-maiim-test"), roster.mock == true else { throw StudioFileError.invalid }
        masterUserID = roster.human
        maiChatAccountID = roster.ownerId
        hasUnifiedAccount = true
        try await refreshStudioDevices()
    }
    #endif

    private func startStudioPolling() {
        if hasUnifiedAccount && chatPollTask == nil { startChatPolling() }
        if hasUnifiedAccount { workstation.start() }
    }

    func refreshStudioDevices() async throws {
        try await workstation.refresh()
        startStudioPolling()
    }

    func decideStudioLogin(id: String, code: String, approved: Bool) async throws {
        try await accountAuth.decideDesktopLoginRequest(id: id, code: code, approved: approved, studio: true)
        if approved {
            Task { @MainActor [weak self] in
                try? await Task.sleep(for: .seconds(2))
                try? await self?.refreshStudioDevices()
            }
        }
    }

    func desktopLoginRequestInfo(id: String, code: String, studio: Bool = false) async throws
        -> MaiChatDesktopLoginRequestInfo {
        try await accountAuth.desktopLoginRequestInfo(id: id, code: code, studio: studio)
    }

    func approveDesktopLoginRequest(id: String, code: String) async throws {
        try await accountAuth.approveDesktopLoginRequest(id: id, code: code)
    }

    func denyDesktopLoginRequest(id: String, code: String) async throws {
        try await accountAuth.denyDesktopLoginRequest(id: id, code: code)
    }

    func validateCurrentAccountSession() async {
#if targetEnvironment(simulator)
        if groupUIFixtureMode { return }
#endif
        guard hasUnifiedAccount, hasCompletedInitialLogin,
              !masterUserID.isEmpty else { return }
        let expectedUserID = masterUserID
        let identity = remoteDiagnosticsIdentity
        do {
            let user = try await accountAuth.validateCurrentSession(
                expectedUserID: expectedUserID
            )
            guard hasUnifiedAccount, masterUserID == expectedUserID,
                  remoteDiagnosticsIdentity == identity else { return }
            prefetchASRCredentialAfterLogin()
            if maiChatAccountID != user.id || maiChatNickname != (user.nickname ?? "") ||
                maiChatPhoneMasked != user.phoneMasked {
                maiChatAccountID = user.id
                maiChatNickname = user.nickname ?? ""
                maiChatPhoneMasked = user.phoneMasked
                _ = settingsStore.saveImmediately(currentStoredSettings())
            }
        } catch MaiChatAuthError.sessionReplaced, MaiChatAuthError.deviceSlotRequired {
            // 账号客户端已经通知统一的退出流程。
        } catch MaiChatAuthError.sessionExpired {
            guard remoteDiagnosticsIdentity == identity else { return }
            await endInvalidAccountSession(
                expectedUserID: expectedUserID, error: .sessionExpired)
        } catch MaiChatAuthError.identityMismatch {
            guard remoteDiagnosticsIdentity == identity else { return }
            await endInvalidAccountSession(
                expectedUserID: expectedUserID, error: .identityMismatch)
        } catch {
            AppDiagnosticLog.shared.record(
                level: .warning, category: "auth",
                event: "foreground-session-check-failed",
                fields: ["error": error.localizedDescription]
            )
        }
    }

    func refreshAvatarImagesForCurrentUsers() {
        RemoteIMAvatarImageStore.shared.beginConnection()
        RemoteIMAvatarImageStore.shared.prefetch(
            userProfileByUserID.values.compactMap(\.avatarURL)
                + chatState.contacts.compactMap(\.avatarURL)
        )
    }

    private func endInvalidAccountSession(
        expectedUserID: String, error: MaiChatAuthError
    ) async {
        guard masterUserID == expectedUserID else { return }
        await handleAccountSessionInvalidation(error)
    }

    @discardableResult
    func switchPhoneAccount() async -> Bool {
        cancelAvatarMutations()
        // 先落盘旧账号消息，再撤销本机登录。这样进程中途结束也不会自动回到旧账号。
        guard await flushHistoryPersistence() else {
            showTransientError("保存当前账号消息失败，请稍后重试")
            return false
        }
        guard settingsStore.saveAccountSnapshot(currentStoredSettings()) else {
            showTransientError("保存当前账号设置失败，请稍后重试")
            return false
        }
        do {
            try AIAssistantWorkspaceLocator.claimLegacyWorkspace(for: masterUserID)
        } catch {
            showTransientError("保存创作中心账号归属失败，请稍后重试")
            return false
        }
        let oldToken = await accountAuth.discardLocalSession()
        await clearLocalAccountPresentation()
        if let oldToken {
            Task { await accountAuth.revokeServerSession(oldToken) }
        }
        return true
    }

    func accountDeletionOptions() async throws -> MaiChatAccountDeletionOptions {
        try await accountAuth.accountDeletionOptions()
    }

    func requestAccountDeletionCode() async throws -> MaiChatAuthChallenge {
        try await accountAuth.requestAccountDeletionCode()
    }

    func submitAccountDeletion(password: String?, challengeID: String?,
                               code: String?) async throws -> MaiChatAccountDeletionReceipt {
        let owner = masterUserID
        let receipt = try await accountAuth.requestAccountDeletion(
            accountID: maiChatAccountID, password: password,
            challengeID: challengeID, code: code
        )
        guard receipt.status == "pending" else { throw MaiChatAuthError.invalidServerResponse }
        accountDeletionReceipt = receipt
        settingsStore.saveDeletionReceipt(receipt)
        settingsStore.markAccountDeletionPending(owner)
        _ = await accountAuth.discardLocalSession()
        await purgeDeletedAccountData(ownerUserID: owner)
        return receipt
    }

    func dismissAccountDeletionReceipt() {
        accountDeletionReceipt = nil
        settingsStore.clearDeletionReceipt()
    }

    func refreshAccountDeletionStatus() async throws {
        guard let receipt = accountDeletionReceipt, receipt.status == "pending" else { return }
        let status = try await accountAuth.accountDeletionStatus(receipt)
        guard status.requestId == receipt.requestId else {
            throw MaiChatAuthError.invalidServerResponse
        }
        let updated = MaiChatAccountDeletionReceipt(
            requestId: receipt.requestId, status: status.status,
            dueAt: status.dueAt, supportEmail: status.supportEmail,
            receiptToken: receipt.receiptToken, completedAt: status.completedAt
        )
        accountDeletionReceipt = updated
        settingsStore.saveDeletionReceipt(updated)
    }

    private func purgeDeletedAccountData(ownerUserID: String) async {
        guard !ownerUserID.isEmpty else { return }
        let historyAppID = chatHistorySDKAppID
        stopAllActivity()
        await disconnect()
        _ = await flushHistoryPersistence()
        pendingHistoryMutations.removeAll()
        // 删除前等待旧输入队列和媒体任务永久失效，迟到的回执不能重建已删除的账号目录。
        await AIAssistantModel.invalidateOutgoingForDeletedAccount()
        AIAssistantModel.resetForAccountSwitch()
        do {
            try await historyPersistence.purgeAccount(
                ownerUserID: ownerUserID, sdkAppID: historyAppID
            )
            try AIAssistantWorkspaceLocator.removeWorkspace(for: ownerUserID)
            settingsStore.removeAccountSnapshot(ownerUserID)
            await clearLocalAccountPresentation()
            settingsStore.clearPendingAccountDeletion()
        } catch {
            await clearLocalAccountPresentation()
            errorMessage = "本机账号数据清理未完成；下次启动会继续清理。"
        }
    }

    private func handleAccountSessionInvalidation(_ reason: MaiChatAuthError) async {
        if case .accountDeleted = reason {
            let owner = masterUserID.isEmpty
                ? settingsStore.pendingAccountDeletionUserID() ?? "" : masterUserID
            if !owner.isEmpty {
                settingsStore.markAccountDeletionPending(owner)
                _ = await accountAuth.discardLocalSession()
                await purgeDeletedAccountData(ownerUserID: owner)
            }
            accountInvalidationReason = reason
            return
        }
        // 专用 401 比并发请求产生的普通“会话过期”更准确，退出期间保留它。
        switch reason {
        case .deviceSlotRequired, .sessionReplaced:
            accountInvalidationReason = reason
        default:
            if accountInvalidationReason == nil { accountInvalidationReason = reason }
        }
        guard hasUnifiedAccount || hasCompletedInitialLogin else {
            errorMessage = accountInvalidationReason?.localizedDescription
            return
        }
        guard !isHandlingAccountInvalidation else { return }
        isHandlingAccountInvalidation = true
        defer { isHandlingAccountInvalidation = false }
        let didSwitch = await switchPhoneAccount()
        if !didSwitch {
            // 凭据已失效时仍须离开旧 IM 会话；本地保存失败不能让旧账号停在界面中。
            _ = await accountAuth.discardLocalSession()
            await clearLocalAccountPresentation()
        }
        errorMessage = accountInvalidationReason?.localizedDescription
    }

    private func clearLocalAccountPresentation() async {
        // 首个 await 之前作废旧 native 排队租约；身份发布后新调用再获取新租约。
        persistedIMQueryAdmission.invalidate()
        cancelAvatarMutations()
        try? await AIMobileSMSInbox.shared.disableAndClear()
        AICloudCredentialSync.invalidateAccountModelCredentials()
        AIAssistantModel.resetForAccountSwitch()
        await disconnect()
        masterUserID = ""
        maiChatAccountID = ""
        maiChatNickname = ""
        maiChatPhoneMasked = nil
        acceptedFriendIMIDs = []
        blockedIMUserIDs = []
        friendAccountByIMID = [:]
        friendDisplayByIMID = [:]
        friendRequestIDByIMID = [:]
        sdkAppIDText = ""
        hasUnifiedAccount = false
        hasCompletedInitialLogin = false
        resetAccountPresentation(userID: "", saved: nil)
        _ = settingsStore.saveImmediately(currentStoredSettings())
        errorMessage = nil
    }

    private func finishAccountLogin(_ session: MaiChatAuthSession) async throws {
        persistedIMQueryAdmission.invalidate()
        defer { refreshPersistedIMQueryAdmission() }
        // 所有调用点均在 password/SMS/social/bind/reset 成功 adopt 后进入，普通 refresh 不调用此处。
        // 在首次 await 前推进，让旧账号密码/PDF request 即刻失效；不触发整套聊天状态重置。
        cancelAvatarMutations()
        workstation.stop()
        accountAuthenticationGeneration &+= 1
        let credential = try await accountAuth.credentialIfAvailable(
            expectedUserID: session.user.imUserId
        )
        guard let credential, credential.sdkAppId > 0 else {
            throw MaiChatAuthError.invalidServerResponse
        }
        let previousUserID = masterUserID
        let wasConnected = connectionState == .connected
        if previousUserID != session.user.imUserId {
            try? await AIMobileSMSInbox.shared.disableAndClear()
            AICloudCredentialSync.invalidateAccountModelCredentials()
            AIAssistantModel.resetForAccountSwitch()
        }
        if wasConnected && previousUserID != session.user.imUserId {
            await disconnect()
        }
        if previousUserID != session.user.imUserId {
            // 只恢复新手机号自己的联系人和未读数，不能沿用前一个 IM 账号的界面状态。
            if !previousUserID.isEmpty {
                _ = settingsStore.saveAccountSnapshot(currentStoredSettings())
            }
            let saved = settingsStore.loadAccountSnapshot(session.user.imUserId)
            resetAccountPresentation(userID: session.user.imUserId, saved: saved)
        }
        masterUserID = session.user.imUserId
        maiChatAccountID = session.user.id
        maiChatNickname = session.user.nickname ?? ""
        maiChatPhoneMasked = session.user.phoneMasked
        sdkAppIDText = String(credential.sdkAppId)
        accountInvalidationReason = nil
        errorMessage = nil
        hasUnifiedAccount = true
        startStudioPolling()
        // 手机号验证已完成；IM 暂时连不上时仍进入账号页，保留重连入口。
        hasCompletedInitialLogin = true
        guard settingsStore.saveImmediately(currentStoredSettings()) else {
            throw NSError(domain: "MaiChatSettings", code: 1, userInfo: [
                NSLocalizedDescriptionKey: "保存登录账号失败，请重试"
            ])
        }
        prefetchASRCredentialAfterLogin()
        // 用户仍在 IM 页面时也让已登录的创作 Session 保持可发现和可接收远端操作。
        AICloudCredentialSync.accountModelKeysTask()
        AIAssistantModel.shared.remoteDesktopViewer = remoteDesktop
        AIAssistantModel.shared.startSessionSyncForAccount()
        if wasConnected && previousUserID == session.user.imUserId {
            await refreshAcceptedFriends()
            return
        }
        await requestConnection()
    }

    private func resetAccountPresentation(userID: String, saved: StoredRemoteIMSettings?) {
        accountRebuildRequestGeneration &+= 1
        nativeReconnect?.cancel()
        nativeRetries = 0
        pinnedRooms = []; mutedRooms = []
        nativeGroupBefore = [:]; nativeGroupLoading = []; nativeGroupLoaded = []
        historyAccountGeneration &+= 1
        profileFetchGeneration += 1
        profileRefreshUserIDsInFlight.removeAll()
        profileFetchedForConnection.removeAll()
        chatHistorySDKAppID = nil
        conversationHistoryStateByUserID = [:]
        focusedToolRuns = [:]
        visibleTimelineLimitByUserID = [:]
        focusedMessageIDByUserID = [:]
        conversationHistoryLoadGenerationByUserID = [:]
        pendingIncomingRemoteIDs = []
        downloadingVideoKeys = []
        presenceStatusByUserID = [:]
        groups = []
        groupCreationRecovery = nil
        unreadCountByGroupID = [:]
        visibleGroupID = nil
        groupHistoryStateByID = [:]
        visibleGroupMessageLimitByID = [:]
        let contacts = saved.map(Self.contacts(from:)) ?? []
        chatState = MasterChatState(
            ownerUserID: userID, contacts: contacts,
            contactGroups: saved?.contactGroups ?? [], messages: []
        )
        unreadCountByUserID = (saved?.unreadCountByUserID ?? [:]).filter { userID, count in
            count > 0 && contacts.contains(where: { $0.userID == userID })
        }
        userProfileByUserID = Dictionary(uniqueKeysWithValues: contacts.map { contact in
            (contact.userID, RemoteIMUserProfile(
                userID: contact.userID, displayName: contact.displayName,
                avatarURL: contact.avatarURL
            ))
        })
        friendDisplayByIMID = [:]
        if !userID.isEmpty, let avatarURL = saved?.selfAvatarURL, !avatarURL.isEmpty {
            userProfileByUserID[userID] = RemoteIMUserProfile(
                userID: userID, displayName: userID, avatarURL: avatarURL
            )
        }
    }

    /// 网络连接开始前先记录用户的连接意图。首次登录失败后，即使进程重启也必须可重试；
    /// 不能变成既不显示登录页、又不会自动重连的离线账号。
    func requestConnection() async {
        guard connectionState != .connecting else { return }
        guard hasUnifiedAccount else {
            errorMessage = "请先登录账号"
            return
        }
        if let validationError = RemoteIMLoginCredentialPolicy.validationError(userID: masterUserID) {
            errorMessage = validationError
            return
        }
        persistReconnectOnLaunchIntent(
            RemoteIMConnectionIntentPolicy.afterUserRequestedConnection()
        )
        await connect()
    }

    /// 建立当前 MaiChat 账号对应的 IM 连接并恢复会话状态。
    /// 鉴权、SDK 登录、联系人和历史同步分阶段进行；失败保留本地可读历史。
    func connect() async {
        guard connectionAttemptGate.begin() else {
            logIM(level: .info, event: "connect-blocked", fields: ["reason": "attempt-in-flight"])
            return
        }
        connectionState = .connecting
        defer { connectionAttemptGate.end() }

        guard await saveSettings() else {
            connectionState = .failed
            return
        }
        guard let sdkAppID = Int(sdkAppIDText.trimmingCharacters(in: .whitespacesAndNewlines)),
              sdkAppID > 0
        else {
            logIM(
                level: .warning,
                event: "connect-blocked",
                fields: ["reason": "invalid-sdk-app-id"]
            )
            errorMessage = "IM 应用配置无效"
            connectionState = .failed
            return
        }
        let cleanMasterUserID = masterUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        let startedAt = ProcessInfo.processInfo.systemUptime

        do {
            logIM(
                level: .info,
                event: "connect-start",
                fields: ["sdk_app_id": String(sdkAppID)],
                userID: cleanMasterUserID
            )
            let identity = remoteDiagnosticsIdentity
            if nativeChat {
                // Keep the existing local history namespace without signing in
                // to the platform IM SDK. Authentication belongs to the account.
                try await accountAuth.connectChat(owner: cleanMasterUserID)
                guard identity == remoteDiagnosticsIdentity, connectionState == .connecting else { return }
                nativeRetries = 0
                nativeReconnect?.cancel()
            } else {
                guard let credential = try await accountAuth.credentialIfAvailable(
                    expectedUserID: cleanMasterUserID
                ) else { throw MaiChatAuthError.sessionExpired }
                guard credential.sdkAppId == sdkAppID else {
                    throw MaiChatAuthError.invalidServerResponse
                }
                guard remoteDiagnosticsIdentity == identity else { return }
                try await client.connect(
                    sdkAppID: sdkAppID,
                    userID: cleanMasterUserID,
                    userSig: credential.userSig
                )
            }
            connectionState = .connected
            resumeVisibleChatRead()
            profileFetchGeneration += 1
            profileRefreshUserIDsInFlight.removeAll()
            profileFetchedForConnection.removeAll()
            RemoteIMAvatarImageStore.shared.beginConnection()
            persistReconnectOnLaunchIntent(
                RemoteIMConnectionIntentPolicy.afterUserRequestedConnection()
            )
            logIM(
                level: .info,
                event: "connect-finished",
                fields: [
                    "result": "ok",
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ],
                userID: cleanMasterUserID
            )
            await refreshProfilesForCurrentUsers()
            await refreshAcceptedFriends()
            Task { @MainActor [weak self] in
                await self?.refreshJoinedGroups()
            }
            RemoteIMAvatarImageStore.shared.prefetch(
                userProfileByUserID.values.compactMap(\.avatarURL)
                    + chatState.contacts.compactMap(\.avatarURL)
            )
            await refreshPresenceForCurrentContacts()
            errorMessage = nil

        } catch {
            connectionState = .failed
            if case MaiChatAuthError.sessionExpired = error {
                hasUnifiedAccount = false
                hasCompletedInitialLogin = false
            } else if case MaiChatAuthError.identityMismatch = error {
                hasUnifiedAccount = false
                hasCompletedInitialLogin = false
            }
            if nativeChat, hasUnifiedAccount {
                let epoch = accountAuthenticationGeneration
                let delay = 1 << min(nativeRetries,4)
                nativeRetries += 1
                nativeReconnect?.cancel()
                nativeReconnect = Task { @MainActor [weak self] in
                    do { try await Task.sleep(for: .seconds(delay)) } catch { return }
                    guard let self, self.accountAuthenticationGeneration == epoch,
                          self.hasUnifiedAccount, self.connectionState == .failed else { return }
                    self.nativeReconnect = nil
                    await self.connect()
                }
            }
            let errorValue = error as NSError
            logIM(
                level: .error,
                event: "connect-finished",
                fields: [
                    "result": "failed",
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ],
                userID: cleanMasterUserID
            )
            errorMessage = error.localizedDescription
        }
    }

    func connectOnLaunchIfNeeded() async {
        if hasUnifiedAccount { startStudioPolling() }
#if targetEnvironment(simulator)
        if groupUIFixtureMode { return }
#endif
        guard shouldConnectOnLaunch, !didHandleLaunchAutoConnect else { return }
        didHandleLaunchAutoConnect = true
        await connect()
    }

    func disconnect() async {
        cancelAvatarMutations()
        let startedAt = ProcessInfo.processInfo.systemUptime
        // 在异步断开前先保存用户意图；即使 iOS 此刻终止进程，
        // 下次启动也应保持断开，而不是撤销用户刚点击的操作。
        persistReconnectOnLaunchIntent(
            RemoteIMConnectionIntentPolicy.afterUserDisconnected()
        )
        logIM(level: .info, event: "disconnect-start", userID: masterUserID)
        await remoteDesktop.stop(cause: "im-disconnect")
        stopAllActivity()
        nativeReconnect?.cancel()
        nativeRetries = 0
        if nativeChat {
            connectionState = .disconnected
            await accountAuth.disconnectChat()
        } else { await client.disconnect() }
        presenceStatusByUserID = [:]
        pendingFriendRequests = []
        downloadingVideoKeys = []
        connectionState = .disconnected
        logIM(
            level: .info,
            event: "disconnect-finished",
            fields: ["duration_ms": elapsedMilliseconds(since: startedAt)],
            userID: masterUserID
        )
    }

    func activity(with userID: String) -> RemoteIMActivitySignal? {
        activityByUserID[userID]
    }

    func updateHumanTyping(_ active: Bool, to userID: String) {
        let peer = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !peer.isEmpty else { return }
        if active {
            guard connectionState == .connected else { return }
            typingLastEdit[peer] = Date()
            guard outgoingTypingTasks[peer] == nil else { return }
            let activityID = "typing:\(UUID().uuidString.lowercased())"
            outgoingTypingIDs[peer] = activityID
            typingSequence[peer] = 0
            outgoingTypingTasks[peer] = Task { @MainActor [weak self] in
                var nextSend = Date.distantPast
                while !Task.isCancelled {
                    guard let self, self.outgoingTypingIDs[peer] == activityID else { return }
                    if Date().timeIntervalSince(self.typingLastEdit[peer] ?? .distantPast) >= 4 {
                        self.updateHumanTyping(false, to: peer)
                        return
                    }
                    if Date() >= nextSend {
                        self.typingSequence[peer, default: 0] += 1
                        if let signal = RemoteIMActivitySignal(
                            activityID: activityID, kind: .humanTyping, active: true,
                            ttlMilliseconds: 12_000, sequence: self.typingSequence[peer] ?? 1
                        ) {
                            try? await self.client.sendActivity(to: peer, signal: signal)
                        }
                        nextSend = Date().addingTimeInterval(3)
                    }
                    do { try await Task.sleep(nanoseconds: 500_000_000) }
                    catch { return }
                }
            }
            return
        }
        let activityID = outgoingTypingIDs.removeValue(forKey: peer)
        outgoingTypingTasks.removeValue(forKey: peer)?.cancel()
        typingLastEdit.removeValue(forKey: peer)
        let sequence = (typingSequence.removeValue(forKey: peer) ?? 0) + 1
        guard let activityID,
              let signal = RemoteIMActivitySignal(
                activityID: activityID, kind: .humanTyping, active: false,
                ttlMilliseconds: 1_000, sequence: sequence
              ) else { return }
        let account = remoteDiagnosticsIdentity
        Task { [weak self] in
            guard let self, self.remoteDiagnosticsIdentity == account else { return }
            try? await self.client.sendActivity(to: peer, signal: signal)
        }
    }

    /// 接收 SDK 推送的消息并合并进当前账号状态。
    /// 先保存可恢复消息，再通知界面刷新，避免前台切换时出现短暂空页。
    private func receive(_ event: IncomingRemoteIMActivity) {
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "activity") else { return }
        guard chatState.contacts.contains(where: { $0.userID == event.fromUserID }) else { return }
        let userID = event.fromUserID
        let identity = userID + "|" + event.signal.activityID
        guard !closedActivityIDs.contains(identity) else { return }
        guard event.signal.sequence > (activitySequence[identity] ?? -1) else { return }
        activitySequence[identity] = event.signal.sequence
        if activitySequence.count > 512 { activitySequence = [identity: event.signal.sequence] }
        if !event.signal.active {
            rememberClosedActivity(identity)
            if activityByUserID[userID]?.activityID == event.signal.activityID {
                clearActivity(from: userID)
            }
            return
        }
        activityExpiryTasks[userID]?.cancel()
        if let old = activityByUserID[userID], old.activityID != event.signal.activityID {
            rememberClosedActivity(userID + "|" + old.activityID)
        }
        let old = activityByUserID[userID]
        if old?.activityID != event.signal.activityID || old?.kind != event.signal.kind {
            activityByUserID[userID] = event.signal
        }
        let activityID = event.signal.activityID
        let delay = UInt64(event.signal.ttlMilliseconds) * 1_000_000
        activityExpiryTasks[userID] = Task { @MainActor [weak self] in
            do { try await Task.sleep(nanoseconds: delay) } catch { return }
            guard self?.activityByUserID[userID]?.activityID == activityID else { return }
            self?.activityByUserID.removeValue(forKey: userID)
            self?.activityExpiryTasks[userID] = nil
        }
    }

    private func rememberClosedActivity(_ identity: String) {
        if !closedActivityIDs.contains(identity) { closedActivityIDs.append(identity) }
        if closedActivityIDs.count > 256 { closedActivityIDs.removeFirst() }
    }

    private func clearActivity(from userID: String) {
        activityExpiryTasks.removeValue(forKey: userID)?.cancel()
        if let old = activityByUserID[userID] {
            rememberClosedActivity(userID + "|" + old.activityID)
            activityByUserID.removeValue(forKey: userID)
        }
    }

    private func stopAllActivity() {
        for task in activityExpiryTasks.values { task.cancel() }
        for task in outgoingTypingTasks.values { task.cancel() }
        activityExpiryTasks.removeAll()
        outgoingTypingTasks.removeAll()
        outgoingTypingIDs.removeAll()
        typingSequence.removeAll()
        typingLastEdit.removeAll()
        closedActivityIDs.removeAll()
        activitySequence.removeAll()
        activityByUserID.removeAll()
    }

    @discardableResult
    func addContact() async -> Bool {
        await requestFriend(userID: newContactUserID)
    }

    @discardableResult
    func requestFriend(userID: String) async -> Bool {
        guard hasUnifiedAccount else {
            showTransientError("请先登录账号")
            return false
        }
        let account = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        let identity = remoteDiagnosticsIdentity
        do {
            try await accountAuth.requestFriend(account: account)
            guard remoteDiagnosticsIdentity == identity else { return false }
            if newContactUserID == account { newContactUserID = "" }
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            let errorValue = error as NSError
            logIM(
                level: .error,
                event: "contact-add-failed",
                fields: [
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                ]
            )
            return false
        }
    }

    func refreshFriendRequests() async {
        guard !Task.isCancelled else { return }
        guard hasUnifiedAccount else {
            pendingFriendRequests = []
            return
        }
        let identity = remoteDiagnosticsIdentity
        do {
            let requests: [MaiChatFriendRequest]
            if let friendRequestsLoader { requests = try await friendRequestsLoader() }
            else { requests = try await accountAuth.friendRequests() }
            guard !Task.isCancelled, remoteDiagnosticsIdentity == identity else { return }
            friendRequestIDByIMID = Dictionary(uniqueKeysWithValues:
                requests.map { ($0.imUserId, $0.id) })
            pendingFriendRequests = requests.map { request in
                RemoteIMFriendRequest(userID: request.imUserId,
                    displayName: request.nickname ?? request.accountId,
                    avatarURL: nil, message: "")
            }
        } catch is CancellationError {
            // 离开好友页会正常取消SwiftUI任务，不把导航取消当成请求失败。
        } catch {
            if !Task.isCancelled && remoteDiagnosticsIdentity == identity {
                showTransientError("获取好友申请失败，请稍后重试")
            }
        }
    }

    func refreshAcceptedFriends() async {
        guard !Task.isCancelled else { return }
#if targetEnvironment(simulator)
        if groupUIFixtureMode && acceptedFriendsLoader == nil { return }
#endif
        guard hasUnifiedAccount else { return }
        let identity = remoteDiagnosticsIdentity
        do {
            let friends: [MaiChatFriend]
            if let acceptedFriendsLoader { friends = try await acceptedFriendsLoader() }
            else { friends = try await accountAuth.friends() }
            guard !Task.isCancelled, remoteDiagnosticsIdentity == identity else { return }
            acceptedFriendIMIDs = Set(friends.map(\.imUserId))
            friendAccountByIMID = Dictionary(uniqueKeysWithValues:
                friends.map { ($0.imUserId, $0.accountId) })
            friendDisplayByIMID = Dictionary(uniqueKeysWithValues:
                friends.map { ($0.imUserId, $0.nickname ?? $0.accountId) })
            var added: [String] = []
            var changed = false
            for friend in friends {
                let userID = friend.imUserId
                let existing = chatState.contacts.first(where: { $0.userID == userID })
                let displayName = friend.nickname ?? friend.accountId
                guard existing == nil || existing?.displayName != displayName else { continue }
                try chatState.upsertContact(userID: userID, relation: .friend,
                    displayName: displayName)
                changed = true
                if existing == nil { added.append(userID) }
            }
            if changed { settingsStore.save(currentStoredSettings()) }
            if !added.isEmpty { await refreshProfiles(userIDs: added) }
        } catch is CancellationError {
            // 与申请刷新共用取消边界；过期结果不回写当前账号或弹跨页提示。
        } catch {
            guard !Task.isCancelled, remoteDiagnosticsIdentity == identity else { return }
            logIM(level: .warning, event: "friend-list-refresh-failed")
            showTransientError("获取好友列表失败，请稍后重试")
        }
    }

    func acceptFriendRequest(userID: String) async {
        let identity = remoteDiagnosticsIdentity
        do {
            guard let id = friendRequestIDByIMID[userID] else { return }
            try await accountAuth.decideFriendRequest(id: id, accept: true)
            guard remoteDiagnosticsIdentity == identity else { return }
            try chatState.upsertContact(userID: userID, relation: .friend)
            settingsStore.save(currentStoredSettings())
            pendingFriendRequests.removeAll { $0.userID == userID }
            friendRequestIDByIMID.removeValue(forKey: userID)
            await refreshAcceptedFriends()
            await refreshProfiles(userIDs: [userID])
        } catch { showTransientError(error.localizedDescription) }
    }

    func refuseFriendRequest(userID: String) async {
        let identity = remoteDiagnosticsIdentity
        do {
            guard let id = friendRequestIDByIMID[userID] else { return }
            try await accountAuth.decideFriendRequest(id: id, accept: false)
            guard remoteDiagnosticsIdentity == identity else { return }
            pendingFriendRequests.removeAll { $0.userID == userID }
            friendRequestIDByIMID.removeValue(forKey: userID)
        } catch { showTransientError(error.localizedDescription) }
    }

    @discardableResult
    func createContactGroup(name: String) -> Bool {
        guard chatState.createContactGroup(name: name) else { return false }
        settingsStore.save(currentStoredSettings())
        return true
    }

    @discardableResult
    func renameContactGroup(from: String, to: String) -> Bool {
        guard chatState.renameContactGroup(from: from, to: to) else { return false }
        settingsStore.save(currentStoredSettings())
        return true
    }

    @discardableResult
    func deleteContactGroup(name: String) -> Bool {
        guard chatState.deleteContactGroup(name: name) else { return false }
        settingsStore.save(currentStoredSettings())
        return true
    }

    @discardableResult
    func setContactGroup(userID: String, groupName: String) -> Bool {
        guard chatState.setContactGroup(userID: userID, groupName: groupName) else { return false }
        settingsStore.save(currentStoredSettings())
        return true
    }

    func deleteContact(_ contact: RemoteIMContact) async -> Bool {
        await deleteContact(userID: contact.userID)
    }

    func deleteContact(userID: String) async -> Bool {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard let accountID = friendAccountByIMID[cleanUserID] else { return false }
        do {
            try await accountAuth.removeFriend(account: accountID)
        } catch {
            errorMessage = error.localizedDescription
            return false
        }
        acceptedFriendIMIDs.remove(cleanUserID)
        friendAccountByIMID.removeValue(forKey: cleanUserID)
        friendDisplayByIMID.removeValue(forKey: cleanUserID)
        if newContactUserID.trimmingCharacters(in: .whitespacesAndNewlines) == cleanUserID {
            newContactUserID = ""
        }
        errorMessage = nil
        return true
    }

    func refreshBlockedUsers() async {
#if DEBUG && targetEnvironment(simulator)
        // 本地资料验收没有登录 IM SDK；只检查实际页面，不发起屏蔽名单请求。
        if ProcessInfo.processInfo.arguments.contains("--contacts-profile-ui-test") { return }
#endif
        do { blockedIMUserIDs = Set(try await messageManager.blockedUserIDs()) }
        catch { errorMessage = error.localizedDescription }
    }

    func blockUser(_ userID: String) async -> Bool {
        do {
            try await messageManager.setBlocked(true, userID: userID)
            blockedIMUserIDs.insert(userID)
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            return false
        }
    }

    func unblockUser(_ userID: String) async -> Bool {
        do {
            try await messageManager.setBlocked(false, userID: userID)
            blockedIMUserIDs.remove(userID)
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            return false
        }
    }

    func submitSafetyReport(targetIMUserID: String, messageID: String?,
                            excerpt: String?, reason: String, details: String) async throws
        -> MaiChatSafetyReportReceipt {
        try await accountAuth.submitSafetyReport(
            targetIMUserID: targetIMUserID, messageID: messageID,
            excerpt: excerpt, reason: reason, details: details
        )
    }

    func safetyReports() async throws -> [MaiChatSafetyReport] {
        try await accountAuth.safetyReports()
    }

    func clearHistory(with userID: String) async -> Bool {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cleanUserID.isEmpty else { return false }
        clearingToolPeers.insert(cleanUserID)
        toolPeerEpochs[cleanUserID, default: 0] &+= 1
        defer {
            clearingToolPeers.remove(cleanUserID)
            toolPeerEpochs[cleanUserID, default: 0] &+= 1
            focusedToolRuns[cleanUserID] = nil
        }
        do {
            try await messageManager.clearHistory(userID: cleanUserID)
            chatState.removeMessages(with: cleanUserID)
            visibleTimelineLimitByUserID[cleanUserID] = nil
            focusedMessageIDByUserID[cleanUserID] = nil
            invalidateConversationHistoryLoad(for: cleanUserID)
            unreadCountByUserID[cleanUserID] = nil
            conversationHistoryStateByUserID[cleanUserID] = ConversationHistoryState(
                hasLoadedInitialPage: true,
                isLoading: false,
                hasEarlierMessages: false,
                oldestLoadedCursor: nil
            )
            enqueueHistoryMutation(.removeConversation(
                peerUserID: cleanUserID,
                sdkAppID: chatHistorySDKAppID,
                ownerUserID: chatState.ownerUserID
            ))
            settingsStore.save(currentStoredSettings())
            guard await flushHistoryPersistence() else {
                errorMessage = "聊天记录已清空，但本地清理尚未保存，请稍后重试"
                return false
            }
            errorMessage = nil
            return true
        } catch {
            errorMessage = error.localizedDescription
            return false
        }
    }

    func selectContact(_ contact: RemoteIMContact,
                       preservingMessageFocus: Bool = false) {
        // 普通进入恢复最近一页；搜索结果进入详情时保留已经设置的目标窗口。
        if !preservingMessageFocus {
            focusedMessageIDByUserID[contact.userID] = nil
            visibleTimelineLimitByUserID[contact.userID] = messagePageSize
        }
        if chatState.selectedPeerID != contact.userID || chatState.selectedGroupID != nil {
            replyPreparationTask?.cancel()
            replyPreparationTask = nil
            draft.selectConversation(ownerUserID: chatState.ownerUserID, peerUserID: contact.userID)
            chatState.selectPeer(userID: contact.userID)
            visibleGroupID = nil
        } else {
            draft.selectConversation(ownerUserID: chatState.ownerUserID, peerUserID: contact.userID)
        }
        if unreadCountByUserID.removeValue(forKey: contact.userID) != nil {
            settingsStore.save(currentStoredSettings())
        }
        clearSystemNotification(for: contact.userID)
    }

    @discardableResult
    func createGroup(name: String, memberUserIDs: [String]) async -> RemoteIMGroup? {
        guard groupCreationRecovery == nil else {
            showTransientError("上次创建的群尚未通知成员，请先打开该群并发送消息")
            return nil
        }
#if targetEnvironment(simulator)
        if groupUIFixtureMode {
            let cleanName = name.trimmingCharacters(in: .whitespacesAndNewlines)
            let members = Array(Set(memberUserIDs))
            guard !cleanName.isEmpty, !members.isEmpty,
                  members.allSatisfy(acceptedFriendIMIDs.contains) else { return nil }
            let group = RemoteIMGroup(
                groupID: "sim-group-\(UUID().uuidString)", name: cleanName,
                memberCount: members.count + 1
            )
            groups.insert(group, at: 0)
            if groupUIFixtureActivationFailure {
                groupUIFixtureActivationFailure = false
                groupCreationRecovery = group
                showTransientError("群已创建，但成员通知未送达。请打开群聊并发送一条消息")
                return nil
            }
            selectGroup(groupID: group.groupID)
            return group
        }
#endif
        guard connectionState == .connected else {
            showTransientError("请先连接 IM")
            return nil
        }
        let identity = remoteDiagnosticsIdentity
        do {
            let stored = try await historyPersistence.loadGroups(
                sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID
            )
            guard remoteDiagnosticsIdentity == identity else { return nil }
            if let pending = stored.first(where: \.pendingActivation) {
                let group = RemoteIMGroup(
                    groupID: pending.groupID, name: pending.name, memberCount: pending.memberCount
                )
                if !groups.contains(where: { $0.groupID == group.groupID }) {
                    groups.insert(group, at: 0)
                }
                groupCreationRecovery = group
                showTransientError("已有创建成功但尚未通知成员的群，请先打开它并发送消息")
                return nil
            }
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return nil }
            showTransientError("无法检查上次建群状态，请稍后重试")
            return nil
        }
        do {
            let group = try await messageManager.createGroup(name: name, memberUserIDs: memberUserIDs)
            guard remoteDiagnosticsIdentity == identity else { return nil }
            if !groups.contains(where: { $0.groupID == group.groupID }) {
                groups.insert(group, at: 0)
            }
            groupCreationRecovery = nil
            try? await persistGroupMetadata()
            guard remoteDiagnosticsIdentity == identity else { return nil }
            selectGroup(groupID: group.groupID)
            return group
        } catch RemoteIMClientError.groupActivationFailed(let groupID, _, _) {
            guard remoteDiagnosticsIdentity == identity else { return nil }
            let partial = RemoteIMGroup(
                groupID: groupID,
                name: name.trimmingCharacters(in: .whitespacesAndNewlines),
                memberCount: Set(memberUserIDs).count + 1
            )
            if !groups.contains(where: { $0.groupID == groupID }) {
                groups.insert(partial, at: 0)
            }
            groupCreationRecovery = partial
            do {
                try await persistGroupMetadata()
            } catch {
                guard remoteDiagnosticsIdentity == identity else { return nil }
                showTransientError("群已创建（ID：\(groupID)），但本地恢复状态保存失败，请勿重复建群")
                return nil
            }
            guard remoteDiagnosticsIdentity == identity else { return nil }
            showTransientError("群已创建，但成员通知未送达。请打开群聊并发送一条消息")
            return nil
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return nil }
            showTransientError(error.localizedDescription)
            return nil
        }
    }

    func refreshJoinedGroups() async {
#if targetEnvironment(simulator)
        if groupUIFixtureMode { return }
#endif
        guard connectionState == .connected else { return }
        let identity = remoteDiagnosticsIdentity
        let recoveryGeneration = groupRecoveryGeneration
        do {
            let saved = try await historyPersistence.loadGroups(
                sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID
            )
            guard remoteDiagnosticsIdentity == identity,
                  groupRecoveryGeneration == recoveryGeneration else { return }
            let pending = groupCreationRecovery ?? saved.first(where: \.pendingActivation).map {
                RemoteIMGroup(groupID: $0.groupID, name: $0.name, memberCount: $0.memberCount)
            }
            let joined = try await messageManager.joinedGroups()
            guard remoteDiagnosticsIdentity == identity,
                  groupRecoveryGeneration == recoveryGeneration else { return }
            var merged = joined
            if let pending, !merged.contains(where: { $0.groupID == pending.groupID }) {
                merged.insert(pending, at: 0)
            }
            groups = merged
            groupCreationRecovery = pending
            let appliedRecoveryGeneration = groupRecoveryGeneration
            try? await persistGroupMetadata()
            guard remoteDiagnosticsIdentity == identity,
                  groupRecoveryGeneration == appliedRecoveryGeneration else { return }
            let joinedIDs = Set(merged.map(\.groupID))
            if case let .group(active) = reserveTarget, !joinedIDs.contains(active) {
                stopHistoryReserve(.group(active))
            }
            groupHistoryStateByID = groupHistoryStateByID.filter { joinedIDs.contains($0.key) }
            if let selectedGroupID, !joinedIDs.contains(selectedGroupID) {
                chatState.clearSelectedGroup()
                visibleGroupID = nil
            }
            unreadCountByGroupID = unreadCountByGroupID.filter { joinedIDs.contains($0.key) }
            let summaries = try await historyPersistence.loadGroupConversationSummaries(
                sdkAppID: chatHistorySDKAppID,
                ownerUserID: chatState.ownerUserID,
                groupIDs: merged.map(\.groupID)
            )
            guard remoteDiagnosticsIdentity == identity else { return }
            chatState.mergeMessages(summaries)
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return }
            showTransientError(error.localizedDescription)
        }
    }

    func selectGroup(groupID: String) {
        let cleanGroupID = groupID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard groups.contains(where: { $0.groupID == cleanGroupID }) else { return }
        chatState.selectGroup(groupID: cleanGroupID)
        visibleGroupMessageLimitByID[cleanGroupID] = messagePageSize
        if nativeChat { Task { await syncGroupPage(cleanGroupID, earlier:false) } }
        unreadCountByGroupID[cleanGroupID] = nil
#if targetEnvironment(simulator)
        if groupUIFixtureMode { return }
#endif
        Task { @MainActor [weak self] in
            await self?.loadInitialGroupMessages(groupID: cleanGroupID)
        }
    }

    func setGroupConversationVisible(groupID: String, visible: Bool) {
        if visible {
            visibleGroupID = groupID
            markChatReadIfVisible(peer: "", group: groupID)
            startHistoryReserve(.group(groupID))
            unreadCountByGroupID[groupID] = nil
        } else if visibleGroupID == groupID {
            visibleReadTask?.cancel()
            stopHistoryReserve(.group(groupID))
            visibleGroupID = nil
        }
    }

    func groupMessages(groupID: String) -> [RemoteIMMessage] {
        guard groups.contains(where: { $0.groupID == groupID }) else { return [] }
        let limit = visibleGroupMessageLimitByID[groupID] ?? messagePageSize
        return ConversationHistoryWindow(limit: limit).page(chatState.messages(inGroup: groupID))
    }

    /// Read a joined group's recent text without selecting it or clearing its unread count.
    func groupMessagesForHostTool(groupID: String, limit: Int) async -> [RemoteIMMessage] {
        let group = groupID.trimmingCharacters(in: .whitespacesAndNewlines)
        let safeLimit = min(max(limit, 1), 20)
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        let identity = remoteDiagnosticsIdentity
        guard !group.isEmpty, !account.ownerUserID.isEmpty,
              groups.contains(where: { $0.groupID == group }) else { return [] }

        _ = await flushHistoryPersistence()
        guard remoteDiagnosticsIdentity == identity,
              historyAccountGeneration == accountGeneration,
              chatState.ownerUserID == account.ownerUserID,
              chatHistorySDKAppID == account.sdkAppID else { return [] }

        do {
            let page = try await historyPersistence.loadGroupConversationPage(
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID,
                groupID: group,
                before: nil,
                limit: safeLimit
            )
            guard remoteDiagnosticsIdentity == identity,
                  historyAccountGeneration == accountGeneration,
                  chatState.ownerUserID == account.ownerUserID,
                  chatHistorySDKAppID == account.sdkAppID else { return [] }
            chatState.mergeMessages(page.messages, historyPage: true)
            return page.messages
        } catch {
            recordHistoryLoadFailure(error, operation: "host-tool-group-messages")
            return []
        }
    }

    func hasEarlierGroupMessages(groupID: String) -> Bool {
        guard groups.contains(where: { $0.groupID == groupID }) else { return false }
        if nativeChat && nativeGroupBefore[groupID] != nil { return true }
        return chatState.messages(inGroup: groupID).count > (visibleGroupMessageLimitByID[groupID] ?? messagePageSize) ||
            groupHistoryStateByID[groupID]?.hasEarlierMessages == true
    }

    @discardableResult
    func sendGroupText(
        _ text: String, to groupID: String,
        onQueued: ((UUID) -> Void)? = nil
    ) async -> Bool {
#if targetEnvironment(simulator)
        if groupUIFixtureMode {
            guard groups.contains(where: { $0.groupID == groupID }) else { return false }
            do {
                let queued = try chatState.queueOutgoingGroupText(to: groupID, text: text)
                onQueued?(queued.id)
                try chatState.updateMessageDelivery(
                    id: queued.id, remoteID: "sim-msg-\(UUID().uuidString)", createdAt: Date()
                )
                if groupCreationRecovery?.groupID == groupID {
                    groupCreationRecovery = nil
                }
                let fixtureGeneration = groupUIFixtureGeneration
                Task { @MainActor [weak self] in
                    try? await Task.sleep(for: .milliseconds(350))
                    guard let self, self.groupUIFixtureMode,
                          self.groupUIFixtureGeneration == fixtureGeneration,
                          self.groups.contains(where: { $0.groupID == groupID }) else { return }
                    let event = IncomingRemoteIMGroupText(
                        groupID: groupID, fromUserID: "sim-friend-a",
                        text: "已收到群消息", remoteID: "sim-reply-\(UUID().uuidString)",
                        createdAt: Date()
                    )
                    await self.receive(event)
                }
                return true
            } catch {
                showTransientError(error.localizedDescription)
                return false
            }
        }
#endif
        guard connectionState == .connected,
              groups.contains(where: { $0.groupID == groupID }) else {
            showTransientError("群聊不可用，请检查连接")
            return false
        }
        let identity = remoteDiagnosticsIdentity
        var messageID: UUID?
        do {
            let queued = try chatState.queueOutgoingGroupText(to: groupID, text: text)
            messageID = queued.id
            onQueued?(queued.id)
            enqueueHistoryUpsert(queued)
            let receipt = try await messageManager.sendMessage(id: queued.id, to: groupID, payload: .groupText(queued.text))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.reconcileOutgoingGroupDelivery(
                id: queued.id, remoteID: receipt.remoteID, createdAt: receipt.createdAt
            )
            if let current = chatState.message(id: queued.id) {
                enqueueHistoryUpsert(current)
            } else {
                enqueueHistoryMutation(.removeMessage(
                    id: queued.id, sdkAppID: chatHistorySDKAppID,
                    ownerUserID: chatState.ownerUserID
                ))
            }
            if groupCreationRecovery?.groupID == groupID {
                groupCreationRecovery = nil
                do {
                    try await persistGroupMetadata()
                } catch {
                    guard remoteDiagnosticsIdentity == identity else { return false }
                    showTransientError("消息已发送，但群状态保存失败；重启后可能仍提示继续通知成员")
                }
            }
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let messageID {
                try? chatState.updateMessageStatus(id: messageID, status: .failed)
                enqueueCurrentMessage(id: messageID)
            }
            showTransientError(error.localizedDescription)
            return false
        }
    }

    private func loadInitialGroupMessages(groupID: String) async {
        guard groupHistoryStateByID[groupID]?.hasLoadedInitialPage != true,
              groupHistoryStateByID[groupID]?.isLoading != true else { return }
        var state = ConversationHistoryState()
        let requestID = UUID()
        state.groupRequestID = requestID
        state.isLoading = true
        groupHistoryStateByID[groupID] = state
        let identity = remoteDiagnosticsIdentity
        do {
            let page = try await historyPersistence.loadGroupConversationPage(
                sdkAppID: chatHistorySDKAppID,
                ownerUserID: chatState.ownerUserID,
                groupID: groupID,
                before: nil,
                limit: messagePageSize
            )
            guard remoteDiagnosticsIdentity == identity, groupHistoryStateByID[groupID]?.groupRequestID == requestID,
                  groups.contains(where: { $0.groupID == groupID }) else { return }
            chatState.mergeMessages(page.messages, historyPage: true)
            state.hasLoadedInitialPage = true
            state.isLoading = false
            state.groupRequestID = nil
            state.hasEarlierMessages = page.hasEarlierMessages
            state.oldestLoadedCursor = page.messages.first.map {
                LocalChatHistoryCursor(createdAt: $0.createdAt, messageID: $0.id)
            }
            groupHistoryStateByID[groupID] = state
            refillHistoryReserve(.group(groupID))
            markChatReadIfVisible(peer: "", group: groupID)
            objectWillChange.send()
        } catch {
            guard remoteDiagnosticsIdentity == identity,
                  groupHistoryStateByID[groupID]?.groupRequestID == requestID else { return }
            state.isLoading = false
            state.groupRequestID = nil
            groupHistoryStateByID[groupID] = state
            showTransientError(error.localizedDescription)
        }
    }

    func loadEarlierGroupMessages(groupID: String) async {
        guard groupHistoryStateByID[groupID]?.isLoading != true else { return }
        let cached = chatState.messages(inGroup: groupID).count
        let visible = visibleGroupMessageLimitByID[groupID] ?? messagePageSize
        if cached > visible {
            visibleGroupMessageLimitByID[groupID] = min(cached, visible + messagePageSize)
            objectWillChange.send()
            return
        }
        if nativeChat && nativeGroupBefore[groupID] != nil {
            await syncGroupPage(groupID,earlier:true)
            return
        }
        let identity = remoteDiagnosticsIdentity
        let activation = reserveGeneration
        var state = groupHistoryStateByID[groupID] ?? ConversationHistoryState()
        let requestID = UUID()
        state.groupRequestID = requestID
        state.isLoading = true
        groupHistoryStateByID[groupID] = state
        defer {
            if remoteDiagnosticsIdentity == identity, groups.contains(where: { $0.groupID == groupID }),
               groupHistoryStateByID[groupID]?.groupRequestID == requestID {
                state.isLoading = false
                state.groupRequestID = nil
                groupHistoryStateByID[groupID] = state
                refillHistoryReserve(.group(groupID))
            }
        }
        do {
            if state.hasEarlierMessages, let cursor = state.oldestLoadedCursor {
                let account = LocalChatHistoryAccount(sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID)
                let page = try await earlierPage(.group(groupID), account: account, before: cursor)
                guard remoteDiagnosticsIdentity == identity, reserveGeneration == activation,
                      groupHistoryStateByID[groupID]?.groupRequestID == requestID,
                      groups.contains(where: { $0.groupID == groupID }) else { return }
                chatState.mergeMessages(page.messages, historyPage: true)
                state.hasEarlierMessages = page.hasEarlierMessages
                state.oldestLoadedCursor = page.messages.first.map {
                    LocalChatHistoryCursor(createdAt: $0.createdAt, messageID: $0.id)
                } ?? cursor
                visibleGroupMessageLimitByID[groupID, default: messagePageSize] += page.messages.count
                objectWillChange.send()
                return
            }
        } catch {
            guard remoteDiagnosticsIdentity == identity, reserveGeneration == activation,
                  groupHistoryStateByID[groupID]?.groupRequestID == requestID else { return }
            showTransientError(error.localizedDescription)
        }
    }

    func clearSystemNotification(for userID: String) {
        RemoteIMSystemNotificationCenter.shared.clear(
            peerUserID: userID,
            badgeCount: RemoteIMNewMessageNotificationPolicy.systemBadgeCount(
                totalUnreadCount: totalUnreadCount
            )
        )
    }

    func synchronizeSystemNotificationBadge() {
        // 普通会话和创作中心保留独立计数，由通知中心合并一次后同步给 SDK 和系统。
        RemoteIMSystemNotificationCenter.shared.updateBadgeCount(totalUnreadCount)
    }

    func setConversationVisible(userID: String, visible: Bool) {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        var shouldPersistSettings = false
        if visible {
            visibleConversationUserID = cleanUserID
            markChatReadIfVisible(peer: cleanUserID, group: "")
            startHistoryReserve(.peer(cleanUserID))
            shouldPersistSettings = unreadCountByUserID.removeValue(forKey: cleanUserID) != nil
        } else if visibleConversationUserID == cleanUserID {
            visibleReadTask?.cancel()
            stopHistoryReserve(.peer(cleanUserID))
            visibleConversationUserID = nil
        }
        if shouldPersistSettings {
            settingsStore.save(currentStoredSettings())
        }
    }

    func unreadCount(for userID: String) -> Int {
        unreadCountByUserID[userID] ?? 0
    }

    func isVideoDownloading(remoteID: String?, localPath: String) -> Bool {
        downloadingVideoKeys.contains(
            Self.videoDownloadKey(remoteID: remoteID, localPath: localPath)
        )
    }

    func visibleMessages(with userID: String, readingThrough tail: UUID? = nil) -> [RemoteIMMessage] {
        let messages = chatState.messages(with: userID)
        if let run = focusedToolRuns[userID],
           let first = messages.firstIndex(where: { $0.id == run.0 }),
           let last = messages.firstIndex(where: { $0.id == run.1 }), first <= last {
            return Array(messages[max(0, first - 1)...min(messages.count - 1, last + 1)])
        }
        if let focusedID = focusedMessageIDByUserID[userID],
           let index = messages.firstIndex(where: { $0.id == focusedID }) {
            // 命中项及其前面的可见行组成连续窗口；同一工具组只扣一个名额。
            let prefix = messages[...index]
            return ConversationHistoryWindow(limit: 10).imPage(prefix)
        }
        let limit = visibleTimelineLimitByUserID[userID] ?? messagePageSize
        return ConversationHistoryWindow(limit: limit).imPage(messages, readingThrough: tail, id: \.id) { $0 }
    }

    /// 搜索或引用定位旧消息时建立有界窗口，不展开目标之后的全部历史。
    private func revealMessage(_ id: UUID, with userID: String) {
        focusedToolRuns[userID] = nil
        let messages = chatState.messages(with: userID)
        guard let index = messages.firstIndex(where: { $0.id == id }) else { return }
        let recentLimit = visibleTimelineLimitByUserID[userID] ?? messagePageSize
        focusedMessageIDByUserID[userID] = index >= messages.count - RemoteIMToolTimelineProjection.suffixSize(messages, limit: recentLimit) ? nil : id
        objectWillChange.send()
    }

    func hasNewerMessages(with userID: String) -> Bool {
        focusedMessageIDByUserID[userID] != nil || focusedToolRuns[userID] != nil
    }

    func showLatestMessages(with userID: String) {
        focusedToolRuns[userID] = nil
        guard focusedMessageIDByUserID[userID] != nil else { return }
        focusedMessageIDByUserID[userID] = nil
        visibleTimelineLimitByUserID[userID] = messagePageSize
        objectWillChange.send()
    }

    func beginReply(to message: RemoteIMMessage) {
        cancelReply()
        let identity = remoteDiagnosticsIdentity
        let peer = chatState.selectedPeerID
        replyPreparationTask = Task { [weak self] in
            guard
                let quote = try? await RemoteIMBackgroundWork.parse({ RemoteIMMessageQuotePolicy.quote(for: message) }),
                let self, !Task.isCancelled, self.remoteDiagnosticsIdentity == identity,
                  self.chatState.selectedPeerID == peer else { return }
            self.draft.quote = quote
        }
    }

    func cancelReply() {
        replyPreparationTask?.cancel()
        replyPreparationTask = nil
        draft.quote = nil
    }

    func openQuotedMessage(_ quote: RemoteIMQuote, peerUserID: String) async -> UUID? {
        let remoteID = quote.messageID.trimmingCharacters(in: .whitespacesAndNewlines)
        let peer = peerUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !remoteID.isEmpty, !peer.isEmpty else { return nil }
        if let cached = chatState.messages(with: peer).first(where: {
            $0.remoteID == remoteID || $0.toolCard?.cardKey == remoteID || $0.id.uuidString == remoteID
        }) {
            revealMessage(cached.id, with: peer)
            return cached.id
        }
        _ = await flushHistoryPersistence()
        do {
            guard let stored = try await historyPersistence.message(
                remoteID: remoteID,
                sdkAppID: chatHistorySDKAppID,
                ownerUserID: chatState.ownerUserID,
                peerUserID: peer
            ) else { return nil }
            chatState.mergeMessages([stored])
            revealMessage(stored.id, with: peer)
            return stored.id
        } catch {
            recordHistoryLoadFailure(error, operation: "quoted-message")
            return nil
        }
    }

    func searchMessages(_ query: String, limit: Int = 100) async -> [LocalChatHistorySearchHit] {
        let cleanQuery = query.trimmingCharacters(in: .whitespacesAndNewlines)
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        guard !cleanQuery.isEmpty, !account.ownerUserID.isEmpty else { return [] }

        // 搜索也要包含刚接收、尚未批量落入 SQLite 的消息。
        _ = await flushHistoryPersistence()
        guard historyAccountGeneration == accountGeneration,
              chatState.ownerUserID == account.ownerUserID,
              chatHistorySDKAppID == account.sdkAppID
        else { return [] }

        do {
            let hits = try await historyPersistence.searchMessages(
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID,
                query: cleanQuery,
                limit: limit
            )
            guard historyAccountGeneration == accountGeneration,
                  chatState.ownerUserID == account.ownerUserID,
                  chatHistorySDKAppID == account.sdkAppID
            else { return [] }
            logIM(
                level: .info,
                event: "message-search-finished",
                fields: [
                    "query_characters": String(cleanQuery.count),
                    "results": String(hits.count),
                ]
            )
            return hits
        } catch {
            recordHistoryLoadFailure(error, operation: "message-search")
            return []
        }
    }

    // Agent 查询只读持久化 IM 数据，不合并进 UI 缓存或改变未读状态。
    // pending 入库先完成；之后查询使用独立 worker，新的保存无需等待查询结束。
    var persistedIMQueryIdentity: LocalChatMessageQueryIdentity {
        LocalChatMessageQueryIdentity(sdk: chatHistorySDKAppID, owner: chatState.ownerUserID,
            generation: historyAccountGeneration,
            authenticated: hasUnifiedAccount && masterUserID == chatState.ownerUserID)
    }

    func refreshPersistedIMQueryAdmission() {
        persistedIMQueryAdmission.update(persistedIMQueryIdentity)
    }

    func validatePersistedIMQueryAdmission(_ lease: LocalChatMessageQueryAdmission.Lease) throws {
        guard lease.belongs(to: persistedIMQueryAdmission), lease.isCurrent,
              persistedIMQueryIdentity == lease.identity else { throw LocalChatMessageQueryError.changed }
    }

#if DEBUG && targetEnvironment(simulator)
    private(set) var persistedIMReadCountForUITesting = 0
#endif

    func queryPersistedIMMessages(_ request: LocalChatMessageQuery,
        admission: LocalChatMessageQueryAdmission.Lease) async throws -> LocalChatMessageQueryPage {
        try validatePersistedIMQueryAdmission(admission)
        let deadline = min(request.deadlineUptimeNanoseconds ?? UInt64.max,
                           DispatchTime.now().uptimeNanoseconds + 5_000_000_000)
        let account = LocalChatHistoryAccount(sdkAppID: chatHistorySDKAppID,
                                              ownerUserID: chatState.ownerUserID)
        let generation = historyAccountGeneration
        guard hasUnifiedAccount, !account.ownerUserID.isEmpty,
              masterUserID == account.ownerUserID else { throw LocalChatMessageQueryError.unavailable }
        try Task.checkCancellation()
        startHistorySaveTaskIfNeeded()
        // 不等待一个可被持续新消息无限续长的 flush；这段等待与 SQL 共用总截止时间。
        while historySaveTask != nil {
            try Task.checkCancellation()
            try validatePersistedIMQueryAdmission(admission)
            guard generation == historyAccountGeneration, account.ownerUserID == chatState.ownerUserID,
                  account.sdkAppID == chatHistorySDKAppID, hasUnifiedAccount else {
                throw LocalChatMessageQueryError.changed
            }
            guard DispatchTime.now().uptimeNanoseconds < deadline else {
                throw LocalChatMessageQueryError(code: "busy", message: "Pending IM persistence exceeded the query deadline.")
            }
            try await Task.sleep(for: .milliseconds(10))
        }
        guard pendingHistoryMutations.isEmpty else { throw LocalChatMessageQueryError.unavailable }
        try validatePersistedIMQueryAdmission(admission)
        guard generation == historyAccountGeneration, account.ownerUserID == chatState.ownerUserID,
              account.sdkAppID == chatHistorySDKAppID, hasUnifiedAccount else {
            throw LocalChatMessageQueryError.changed
        }
        var boundedRequest = request
        boundedRequest.deadlineUptimeNanoseconds = deadline
#if DEBUG && targetEnvironment(simulator)
        persistedIMReadCountForUITesting += 1
#endif
        let page = try await historyPersistence.queryMessages(sdkAppID: account.sdkAppID,
            ownerUserID: account.ownerUserID, generation: generation, request: boundedRequest)
        try Task.checkCancellation()
        try validatePersistedIMQueryAdmission(admission)
        guard DispatchTime.now().uptimeNanoseconds < deadline else {
            throw LocalChatMessageQueryError(code: "busy", message: "The local IM query deadline elapsed.")
        }
        guard generation == historyAccountGeneration, account.ownerUserID == chatState.ownerUserID,
              account.sdkAppID == chatHistorySDKAppID, hasUnifiedAccount else {
            throw LocalChatMessageQueryError.changed
        }
        return page
    }

    func messagesForHostTool(peerUserID: String, limit: Int) async -> [RemoteIMMessage] {
        let peer = peerUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        let safeLimit = min(max(limit, 1), 200)
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        guard !peer.isEmpty,
              !account.ownerUserID.isEmpty,
              chatState.contacts.contains(where: { $0.userID == peer })
        else { return [] }

        _ = await flushHistoryPersistence()
        guard historyAccountGeneration == accountGeneration,
              chatState.ownerUserID == account.ownerUserID,
              chatHistorySDKAppID == account.sdkAppID
        else { return [] }

        do {
            let page = try await historyPersistence.loadConversationPage(
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID,
                peerUserID: peer,
                before: nil,
                limit: safeLimit
            )
            guard historyAccountGeneration == accountGeneration,
                  chatState.ownerUserID == account.ownerUserID,
                  chatHistorySDKAppID == account.sdkAppID
            else { return [] }
            chatState.mergeMessages(page.messages, historyPage: true)
            return page.messages
        } catch {
            recordHistoryLoadFailure(error, operation: "host-tool-messages")
            return []
        }
    }

    func messageForHostTool(peerUserID: String, messageID: String) async -> RemoteIMMessage? {
        let peer = peerUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        let identifier = messageID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !peer.isEmpty, !identifier.isEmpty else { return nil }
        if let uuid = UUID(uuidString: identifier),
           let cached = chatState.message(id: uuid),
           cached.fromUserID == peer || cached.toUserID == peer {
            return cached
        }
        if let cached = chatState.message(remoteID: identifier),
           cached.fromUserID == peer || cached.toUserID == peer {
            return cached
        }
        let quote = RemoteIMQuote(
            messageID: identifier,
            senderID: "",
            digest: "host tool lookup",
            kind: "text"
        )
        guard let id = await openQuotedMessage(quote, peerUserID: peer) else { return nil }
        return chatState.message(id: id)
    }

    @discardableResult
    func openMessageSearchHit(_ hit: LocalChatHistorySearchHit) -> RemoteIMContact? {
        guard let contact = chatState.contacts.first(where: { $0.userID == hit.peerUserID })
        else { return nil }
        // 搜索覆盖整库；旧命中项可能不在当前 20 条可见页中。
        // 打开前先合并数据库中的权威消息行，让滚动目标确实存在。
        chatState.mergeMessages([hit.message])
        selectContact(contact)
        revealMessage(hit.message.id, with: hit.peerUserID)
        return contact
    }

    func initialHistoryFailed(with userID: String) -> Bool {
        conversationHistoryStateByUserID[userID]?.initialFailed == true
    }

    /// Startup restores just one summary per peer. Never treat that row as a
    /// complete page, or delay a warm conversation, a search hit or a retry.
    func needsPreviewPage(with userID: String) -> Bool {
        guard let state = conversationHistoryStateByUserID[userID], let summaryID = state.summaryID else { return false }
        return !state.hasLoadedInitialPage && !state.initialFailed &&
            chatState.messageCount(with: userID) == 1 && chatState.latestMessage(with: userID)?.id == summaryID
    }

    func isLoadingInitialMessages(with userID: String) -> Bool {
        guard let state = conversationHistoryStateByUserID[userID] else { return false }
        return state.isLoading && !state.hasLoadedInitialPage
    }

    func hasEarlierMessages(with userID: String) -> Bool {
        if focusedMessageIDByUserID[userID] != nil || focusedToolRuns[userID] != nil { return false }
        if conversationHistoryStateByUserID[userID]?.hasEarlierMessages == true { return true }
        let cached = chatState.messages(with: userID)
        let visibleLimit = visibleTimelineLimitByUserID[userID] ?? messagePageSize
        return cached.count > RemoteIMToolTimelineProjection.suffixSize(cached, limit: visibleLimit)
    }

    /// 为指定联系人读取本地首屏。读取属于会话，同代际的 A → B → A 复用一次请求。
    /// 首屏完成前保留原会话内容，读取成功后按稳定标识合并。
    func loadInitialMessages(with userID: String) async {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cleanUserID.isEmpty else { return }
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        let loadGeneration = conversationHistoryLoadGeneration(for: cleanUserID)
        guard chatState.contacts.contains(where: { $0.userID == cleanUserID }) else { return }
        let current = conversationHistoryStateByUserID[cleanUserID] ?? ConversationHistoryState()
        if current.hasLoadedInitialPage {
            // Reopening a locally prepared conversation does not query SDK history.
            return
        }
        if let read = current.initialRead {
            await read.value
            return
        }
        guard !current.isLoading else { return }
        // SwiftUI 会在返回或旋转时取消详情页任务。已提交的首读不继承页面取消，
        // 否则快速重入撞到旧 isLoading 后就没有人再完成首屏。
        let read = Task { [weak self] in
            guard let self, self.isCurrentHistoryLoad(account: account, accountGeneration: accountGeneration,
                peerUserID: cleanUserID, loadGeneration: loadGeneration) else { return }
            await self.readInitialPage(with: cleanUserID, account: account, accountGeneration: accountGeneration,
                                       loadGeneration: loadGeneration, previous: current)
        }
        var loading = current
        loading.isLoading = true
        loading.initialFailed = false
        loading.initialRead = read
        conversationHistoryStateByUserID[cleanUserID] = loading
        objectWillChange.send()
        await read.value
    }

    private func readInitialPage(with cleanUserID: String, account: LocalChatHistoryAccount,
                                 accountGeneration: UInt64, loadGeneration: UInt64,
                                 previous current: ConversationHistoryState) async {
        do {
            let historyReadStart = ProcessInfo.processInfo.systemUptime
#if DEBUG && targetEnvironment(simulator)
            try await beforeOwnedInitialPage?(cleanUserID)
#endif
            let page = try await historyPersistence.loadConversationPage(
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID,
                peerUserID: cleanUserID,
                before: nil,
                limit: messagePageSize, timeline: true
            )
            let historyReadDuration = elapsedMilliseconds(since: historyReadStart)
            try await MarkdownPreparation.prepare(page.messages.map(\.text))
            guard isCurrentHistoryLoad(
                account: account,
                accountGeneration: accountGeneration,
                peerUserID: cleanUserID,
                loadGeneration: loadGeneration
            )
            else { return }
            logIM(level: .info, event: "history-load-completed", fields: [
                "peer": DiagnosticLogPrivacy.stableTag(cleanUserID, prefix: "u"),
                "duration_ms": historyReadDuration,
                "message_count": String(page.messages.count), "operation": "page-await"
            ])
            chatState.mergeMessages(page.messages, historyPage: true)
            conversationHistoryStateByUserID[cleanUserID] = ConversationHistoryState(
                hasLoadedInitialPage: true,
                isLoading: false,
                hasEarlierMessages: page.hasEarlierMessages,
                oldestLoadedCursor: page.messages.first.map {
                    LocalChatHistoryCursor(createdAt: $0.createdAt, messageID: $0.id)
                }
            )
            refillHistoryReserve(.peer(cleanUserID))
            markChatReadIfVisible(peer: cleanUserID, group: "")
            objectWillChange.send()
        } catch {
            guard isCurrentHistoryLoad(
                account: account,
                accountGeneration: accountGeneration,
                peerUserID: cleanUserID,
                loadGeneration: loadGeneration
            ) else { return }
            var failed = current
            failed.initialFailed = !(error is CancellationError)
            conversationHistoryStateByUserID[cleanUserID] = failed
            objectWillChange.send()
            if error is CancellationError { return }
            // 详情页提供局部重试，不让全局提示盖住按钮或出现在下一位联系人上。
            recordHistoryLoadFailure(error, operation: "initial-page", presentError: false)
        }
    }

    /// 按游标加载当前会话更早的一页消息。
    /// 未取回的页不占用可滚动高度，加载完成后维持用户原有阅读锚点。
    func loadEarlierMessages(with userID: String) async {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cleanUserID.isEmpty else { return }
        let cached = chatState.messages(with: cleanUserID)
        let visibleLimit = visibleTimelineLimitByUserID[cleanUserID] ?? messagePageSize
        if cached.count > RemoteIMToolTimelineProjection.suffixSize(cached, limit: visibleLimit) {
            // 先开放已在内存中的上一页；无需再次请求数据库或预留空白高度。
            visibleTimelineLimitByUserID[cleanUserID] = visibleLimit + messagePageSize
            objectWillChange.send()
            return
        }
        // Both ordinary messages and committed tool cards page from the same
        // local store. Realtime SDK receipt/persistence remains independent.
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        let loadGeneration = conversationHistoryLoadGeneration(for: cleanUserID)
        if conversationHistoryStateByUserID[cleanUserID]?.hasLoadedInitialPage != true {
            await loadInitialMessages(with: cleanUserID)
            return
        }
        guard var state = conversationHistoryStateByUserID[cleanUserID],
              state.hasEarlierMessages,
              !state.isLoading,
              let oldestLoadedCursor = state.oldestLoadedCursor
        else { return }
        let activation = reserveGeneration
        state.isLoading = true
        conversationHistoryStateByUserID[cleanUserID] = state
        // Loading state lives in the gesture coordinator. Publishing it here
        // would lay out the complete visible history again before the append.
        do {
            let historyReadStart = ProcessInfo.processInfo.systemUptime
            let page = try await earlierPage(.peer(cleanUserID), account: account, before: oldestLoadedCursor)
            let historyReadDuration = elapsedMilliseconds(since: historyReadStart)
#if DEBUG && targetEnvironment(simulator)
            let ownedPrepareStart = ProcessInfo.processInfo.systemUptime
#endif
            try await MarkdownPreparation.prepare(page.messages.map(\.text))
#if DEBUG && targetEnvironment(simulator)
            let ownedPrepareDuration = elapsedMilliseconds(since: ownedPrepareStart)
#endif
            guard isCurrentHistoryLoad(
                account: account,
                accountGeneration: accountGeneration,
                peerUserID: cleanUserID,
                loadGeneration: loadGeneration
            )
            else { return }
            guard reserveGeneration == activation else {
                state.isLoading = false
                conversationHistoryStateByUserID[cleanUserID] = state
                refillHistoryReserve(.peer(cleanUserID))
                return
            }
            logIM(level: .info, event: "history-load-completed", fields: [
                "peer": DiagnosticLogPrivacy.stableTag(cleanUserID, prefix: "u"),
                "duration_ms": historyReadDuration,
                "message_count": String(page.messages.count), "operation": "page-await"
            ])
#if DEBUG && targetEnvironment(simulator)
            let ownedMergeStart = ProcessInfo.processInfo.systemUptime
#endif
            chatState.mergeMessages(page.messages, historyPage: true)
            let nextLimit = visibleLimit + RemoteIMToolTimelineProjection.rowCount(page.messages[...])
            visibleTimelineLimitByUserID[cleanUserID] = nextLimit
            state.isLoading = false
            state.hasEarlierMessages = page.hasEarlierMessages
            if let oldestMessage = page.messages.first {
                state.oldestLoadedCursor = LocalChatHistoryCursor(
                    createdAt: oldestMessage.createdAt,
                    messageID: oldestMessage.id
                )
            }
            conversationHistoryStateByUserID[cleanUserID] = state
            refillHistoryReserve(.peer(cleanUserID))
            objectWillChange.send()
#if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.environment["MAICHAT_IM_HISTORY_PROFILE"] == "1" {
                AppDiagnosticLog.shared.record(level: .info, category: "owned-history-performance", event: "page-stages",
                    fields: ["read_ms": historyReadDuration, "prepare_ms": ownedPrepareDuration,
                             "merge_publish_ms": elapsedMilliseconds(since: ownedMergeStart),
                             "page_rows": String(page.messages.count), "visible_rows": String(nextLimit)])
            }
#endif
        } catch {
            guard isCurrentHistoryLoad(
                account: account,
                accountGeneration: accountGeneration,
                peerUserID: cleanUserID,
                loadGeneration: loadGeneration
            ) else { return }
            state.isLoading = false
            conversationHistoryStateByUserID[cleanUserID] = state
            if error is CancellationError || reserveGeneration != activation { return }
            recordHistoryLoadFailure(error, operation: "earlier-page")
        }
    }

    func sendDraft(to recipient: String? = nil) async {
        guard canSend else { return }
        let text = draft.text
        let quote = draft.quote
        draft.text = ""
        cancelReply()
        await sendText(text, quote: quote, to: recipient)
    }

    var remoteDiagnosticsIdentity: String {
        """
        \(chatState.ownerUserID)|\(historyAccountGeneration)|\(accountRebuildRequestGeneration)\
        |\(chatHistorySDKAppID ?? 0)|\(accountAuthenticationGeneration)
        """
    }

    func remoteDiagnosticsLogs(peer: String, since: Date) -> [RemoteDiagnosticsLogEntry] {
        AppDiagnosticLog.shared.remoteMetadata(peerUserID: peer, accountTag: remoteDiagnosticsAccountTag, since: since)
    }

    var remoteDiagnosticsAccountTag: String {
        guard let sdkAppID = chatHistorySDKAppID else { return "" }
        return RemoteDiagnosticsProtocol.accountTag(sdkAppID: sdkAppID, ownerUserID: chatState.ownerUserID)
    }

    func remoteDiagnosticsMayContinue(identity: String, peer: String, recipient: String) -> Bool {
        connectionState == .connected && remoteDiagnosticsIdentity == identity &&
            chatState.contacts.contains(where: { $0.userID == peer }) &&
            chatState.contacts.contains(where: { $0.userID == recipient }) &&
            recipient != chatState.ownerUserID
    }

    func sendRemoteDiagnosticsText(_ text: String, to peerID: String, identity: String) async -> Bool {
        guard remoteDiagnosticsMayContinue(identity: identity, peer: peerID, recipient: peerID) else { return false }
        var messageID: UUID?
        do {
            let message = try chatState.queueOutgoingText(to: peerID, text: text)
            messageID = message.id
            enqueueHistoryUpsert(message)
            let receipt = try await messageManager.sendMessage(id: message.id, to: peerID, payload: .text(text, nil))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id, remoteID: receipt.remoteID, createdAt: receipt.createdAt)
            enqueueCurrentMessage(id: message.id)
            return true
        } catch {
            if remoteDiagnosticsIdentity == identity, let messageID {
                try? chatState.updateMessageStatus(id: messageID, status: .failed)
                enqueueCurrentMessage(id: messageID)
            }
            return false
        }
    }

    func sendRemoteDiagnosticsReport(_ file: URL, to recipient: RemoteIMContact, identity: String) async -> Bool {
        guard remoteDiagnosticsMayContinue(identity: identity, peer: recipient.userID, recipient: recipient.userID)
        else { return false }
        let source = RemoteIMMessage(fromUserID: chatState.ownerUserID, toUserID: recipient.userID,
            text: "请协助分析这份远程排障报告。",
            fileAttachment: RemoteIMFileAttachment(
                localFilePath: file.path, fileName: file.lastPathComponent, mimeType: "text/markdown"),
            direction: .outgoing, status: .pending, createdAt: Date())
        var messageID: UUID?
        do {
            // 明确锁定目标会话，不再读取随后可能切换的聊天选中项。
            let queued = try chatState.queueForwardedMessage(source, to: recipient.userID)
            messageID = queued.id
            enqueueHistoryUpsert(queued)
            let receipt = try await messageManager.sendMessage(id: queued.id, to: recipient.userID,
                payload: .file(RemoteIMFile(
                    fileURL: file, fileName: file.lastPathComponent, mimeType: "text/markdown", sizeBytes: nil), nil, false))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(id: queued.id, remoteID: receipt.remoteID, createdAt: receipt.createdAt)
            enqueueCurrentMessage(id: queued.id)
            return true
        } catch {
            if remoteDiagnosticsIdentity == identity, let messageID {
                try? chatState.updateMessageStatus(id: messageID, status: .failed)
                enqueueCurrentMessage(id: messageID)
            }
            return false
        }
    }

    /// 直接发一段文本（语音识别结果走这里）。与 sendDraft 共用同一套排队/落库/回执逻辑，
    /// 避免语音输入这条路径漏掉其中任何一步。
    @discardableResult
    func sendText(_ text: String, quote: RemoteIMQuote? = nil, to recipient: String? = nil,
                  canDispatch: (@MainActor () -> Bool)? = nil) async -> Bool {
        await sendQueuedText(text, quote: quote, to: recipient, canDispatch: canDispatch) { [messageManager] userID, queuedText, id in
            try await messageManager.sendMessage(id: id, to: userID, payload: .text(queuedText, quote))
        }
    }

    /// 显式重发只更新原消息，沿用SDK发送入口；不从当前选中会话或输入草稿重新取内容。
    func canRetryMessage(_ message: RemoteIMMessage) -> Bool {
        message.direction == .outgoing && message.status == .failed &&
            message.fromUserID == chatState.ownerUserID && message.groupID == nil &&
            message.toolCard == nil && message.approvalRequest == nil
    }

    @discardableResult
    func retryMessage(_ id: UUID) async -> Bool {
        guard let message = chatState.message(id: id), canRetryMessage(message) else { return false }
        guard outgoingRecipient(message.toUserID) != nil else {
            errorMessage = "当前未连接，连接后可再次点击重发。"
            return false
        }
        let identity = remoteDiagnosticsIdentity
        func localFile(_ path: String) throws -> URL {
            var directory: ObjCBool = false
            guard !path.isEmpty, FileManager.default.fileExists(atPath: path, isDirectory: &directory),
                  !directory.boolValue else { throw CocoaError(.fileNoSuchFile) }
            return URL(fileURLWithPath: path)
        }
        do {
            // MainActor上先转pending，连续点击不会对同一条失败并发派发。
            try chatState.updateMessageStatus(id: id, status: .pending)
            enqueueCurrentMessage(id: id)
            let receipt: RemoteIMSendReceipt
            if let decision = message.approvalDecision {
                receipt = try await client.sendApprovalDecision(to: message.toUserID,
                    token: decision.token, action: decision.action)
            } else if let image = message.imageAttachment {
                receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                    payload: .image(RemoteIMImageFile(fileURL: try localFile(image.localFilePath),
                        width: image.width, height: image.height, sizeBytes: image.sizeBytes),
                    message.mediaCaption, message.captionAbove))
            } else if let video = message.videoAttachment {
                let url = try localFile(video.localPath)
                receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                    payload: .video(RemoteIMVideoFile(fileURL: url,
                        coverFileURL: try localFile(video.coverPath ?? ""),
                        fileType: url.pathExtension, durationSeconds: video.durationSeconds,
                        width: video.width, height: video.height, sizeBytes: video.sizeBytes),
                    message.mediaCaption, message.captionAbove))
            } else if let voice = message.voiceAttachment {
                receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                    payload: .voice(RemoteIMVoiceRecording(fileURL: try localFile(voice.localFilePath),
                                                       durationSeconds: voice.durationSeconds)))
            } else if let file = message.fileAttachment {
                receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                    payload: .file(RemoteIMFile(fileURL: try localFile(file.localFilePath),
                        fileName: file.fileName, mimeType: file.mimeType, sizeBytes: file.sizeBytes),
                    message.mediaCaption, message.captionAbove))
            } else {
                receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                                                               payload: .text(message.text, message.quote))
            }
            // 切号、清空或删除消息后，迟到回执不能写回另一个账号/重新创建原行。
            guard remoteDiagnosticsIdentity == identity,
                  chatState.message(id: id)?.status == .pending else { return false }
            try chatState.updateMessageDelivery(id: id, remoteID: receipt.remoteID, createdAt: receipt.createdAt)
            enqueueCurrentMessage(id: id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity,
                  chatState.message(id: id)?.status == .pending else { return false }
            try? chatState.updateMessageStatus(id: id, status: .failed)
            enqueueCurrentMessage(id: id)
            errorMessage = error.localizedDescription
            return false
        }
    }

    func broadcastText(to rawUserIDs: [String], text: String) async -> RemoteIMBroadcastResult {
        let recipients = RemoteIMBroadcastSelectionPolicy.uniqueRecipientIDs(rawUserIDs)
        let cleanText = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !recipients.isEmpty, !cleanText.isEmpty, connectionState == .connected else {
            return RemoteIMBroadcastResult(total: 0, failedUserIDs: recipients)
        }

        // 先把每一条独立私聊消息全部写进模型和持久化队列；当前打开的会话不参与寻址。
        var queued: [(userID: String, messageID: UUID)] = []
        do {
            for userID in recipients {
                let message = try chatState.queueOutgoingText(to: userID, text: cleanText)
                enqueueHistoryUpsert(message)
                queued.append((userID, message.id))
            }
        } catch {
            errorMessage = error.localizedDescription
            return RemoteIMBroadcastResult(total: 0, failedUserIDs: recipients)
        }

        var delivery = RemoteIMBroadcastDeliveryTracker(total: queued.count)
        for item in queued {
            do {
                let receipt = try await messageManager.sendMessage(id: item.messageID, to: item.userID, payload: .text(cleanText, nil))
                try chatState.updateMessageDelivery(
                    id: item.messageID,
                    remoteID: receipt.remoteID,
                    createdAt: receipt.createdAt
                )
            } catch {
                try? chatState.updateMessageStatus(id: item.messageID, status: .failed)
                delivery.record(userID: item.userID, succeeded: false)
            }
            enqueueCurrentMessage(id: item.messageID)
        }
        // 群发失败统一由调用方最后报一次，不逐条覆盖全局 error toast。
        errorMessage = nil
        return RemoteIMBroadcastResult(total: delivery.total, failedUserIDs: delivery.failedUserIDs)
    }

    @discardableResult
    func forwardMessage(_ source: RemoteIMMessage, to contact: RemoteIMContact) async -> Bool {
        let targetUserID = contact.userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard connectionState == .connected,
              !targetUserID.isEmpty,
              targetUserID != chatState.ownerUserID
        else {
            errorMessage = "当前无法转发消息"
            return false
        }
        let identity = remoteDiagnosticsIdentity
        let attachmentReady =
            (try? await RemoteIMBackgroundWork.metadata { Self.forwardAttachmentIsReady(source) }) ?? false
        guard identity == remoteDiagnosticsIdentity, !Task.isCancelled else { return false }
        guard attachmentReady else {
            errorMessage = "附件尚未下载完成，暂时无法转发"
            return false
        }

        var queuedMessageID: UUID?
        do {
            // 转发是新的出站消息，不继承原消息的 remoteID、引用或审批语义。
            let queued = try chatState.queueForwardedMessage(source, to: targetUserID)
            queuedMessageID = queued.id
            locallyQueuedMessageID = queued.id
            enqueueHistoryUpsert(queued)
            let receipt = try await deliverForwardedMessage(source, to: targetUserID, id: queued.id)
            try chatState.updateMessageDelivery(
                id: queued.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: queued.id)
            errorMessage = nil
            return true
        } catch {
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    nonisolated private static func forwardAttachmentIsReady(_ message: RemoteIMMessage) -> Bool {
        let manager = FileManager.default
        if let attachment = message.imageAttachment {
            return manager.fileExists(atPath: attachment.localFilePath)
        }
        if let attachment = message.fileAttachment {
            return manager.fileExists(atPath: attachment.localFilePath)
        }
        if let attachment = message.voiceAttachment {
            return manager.fileExists(atPath: attachment.localFilePath)
        }
        if let attachment = message.videoAttachment {
            guard manager.fileExists(atPath: attachment.localPath),
                  let coverPath = attachment.coverPath,
                  manager.fileExists(atPath: coverPath)
            else { return false }
        }
        return !message.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    /// 按媒体类型把转发内容交付给目标联系人。
    /// 发送失败应保留来源与目标信息供重试，不把未确认发送当作成功。
    private func deliverForwardedMessage(
        _ message: RemoteIMMessage,
        to targetUserID: String, id: UUID
    ) async throws -> RemoteIMSendReceipt {
        if let attachment = message.imageAttachment {
            return try await messageManager.sendMessage(id: id, to: targetUserID,
                payload: .image(RemoteIMImageFile(
                    fileURL: URL(fileURLWithPath: attachment.localFilePath),
                    width: attachment.width,
                    height: attachment.height,
                    sizeBytes: attachment.sizeBytes
                ),
                message.mediaCaptionForForwarding, message.captionAbove))
        }
        if let attachment = message.fileAttachment {
            return try await messageManager.sendMessage(id: id, to: targetUserID,
                payload: .file(RemoteIMFile(
                    fileURL: URL(fileURLWithPath: attachment.localFilePath),
                    fileName: attachment.fileName,
                    mimeType: attachment.mimeType,
                    sizeBytes: attachment.sizeBytes
                ),
                message.mediaCaptionForForwarding, message.captionAbove))
        }
        if let attachment = message.voiceAttachment {
            return try await messageManager.sendMessage(id: id, to: targetUserID,
                payload: .voice(RemoteIMVoiceRecording(
                    fileURL: URL(fileURLWithPath: attachment.localFilePath),
                    durationSeconds: attachment.durationSeconds
                )))
        }
        if let attachment = message.videoAttachment,
           let coverPath = attachment.coverPath
        {
            return try await messageManager.sendMessage(id: id, to: targetUserID,
                payload: .video(RemoteIMVideoFile(
                    fileURL: URL(fileURLWithPath: attachment.localPath),
                    coverFileURL: URL(fileURLWithPath: coverPath),
                    fileType: URL(fileURLWithPath: attachment.localPath).pathExtension,
                    durationSeconds: attachment.durationSeconds,
                    width: attachment.width,
                    height: attachment.height,
                    sizeBytes: attachment.sizeBytes
                ),
                message.mediaCaptionForForwarding, message.captionAbove))
        }
        return try await messageManager.sendMessage(id: id, to: targetUserID,
            payload: .text(message.text.trimmingCharacters(in: .whitespacesAndNewlines), nil))
    }

    @discardableResult
    func sendApprovalDecision(
        _ action: RemoteIMApprovalAction,
        for request: RemoteIMApprovalRequest
    ) async -> Bool {
        guard request.allows(action) else {
            errorMessage = "该审批请求不允许此操作"
            return false
        }
        let decision = RemoteIMApprovalDecision(token: request.token, action: action)
        return await sendQueuedText(
            action.decisionDisplayText,
            approvalDecision: decision
        ) { [client] userID, _, _ in
            try await client.sendApprovalDecision(
                to: userID,
                token: request.token,
                action: action
            )
        }
    }

    private func sendQueuedText(
        _ text: String,
        approvalDecision: RemoteIMApprovalDecision? = nil,
        quote: RemoteIMQuote? = nil,
        to recipient: String? = nil,
        canDispatch: (@MainActor () -> Bool)? = nil,
        deliver: (String, String, UUID) async throws -> RemoteIMSendReceipt
    ) async -> Bool {
        // Check the ordinary caller admission before queueing any local or SDK effect.
        guard canDispatch?() != false, let peerID = outgoingRecipient(recipient) else { return false }   // 连接 + 已选联系人；正文非空由调用方保证
        let identity = remoteDiagnosticsIdentity
        var queuedMessageID: UUID?
        do {
            let message = if let approvalDecision {
                try chatState.queueOutgoingApprovalDecision(
                    token: approvalDecision.token,
                    action: approvalDecision.action
                )
            } else {
                try chatState.queueOutgoingText(to: peerID, text: text, quote: quote)
            }
            queuedMessageID = message.id
            enqueueHistoryUpsert(message)
            try await MarkdownPreparation.prepare([message.text])
            guard remoteDiagnosticsIdentity == identity else { return false }
            // Markdown preparation suspends; a revoked Agent call cannot send afterward.
            if canDispatch?() == false { throw CancellationError() }
            locallyQueuedMessageID = message.id
            let receipt = try await deliver(message.toUserID, message.text, message.id)
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: message.id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    private func outgoingRecipient(_ explicit: String?) -> String? {
        guard connectionState == .connected,
              let id = (explicit ?? selectedContact?.userID)?.trimmingCharacters(in: .whitespacesAndNewlines),
              chatState.contacts.contains(where: { $0.userID == id }) else { return nil }
        return id
    }

    @discardableResult
    func sendVoiceRecording(_ recording: RemoteIMVoiceRecording, to recipient: String? = nil) async -> Bool {
        guard let peerID = outgoingRecipient(recipient) else { return false }

        let identity = remoteDiagnosticsIdentity
        var queuedMessageID: UUID?
        do {
            let message = try chatState.queueOutgoingVoice(
                filePath: recording.fileURL.path,
                durationSeconds: recording.durationSeconds,
                to: peerID
            )
            queuedMessageID = message.id
            locallyQueuedMessageID = message.id
            enqueueHistoryUpsert(message)
            let receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID, payload: .voice(recording))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: message.id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    @discardableResult
    func sendImageFile(_ image: RemoteIMImageFile, to recipient: String? = nil,
                       caption: String? = nil, captionAbove: Bool = false,
                       canDispatch: (@MainActor () -> Bool)? = nil) async -> Bool {
        // Check the ordinary caller admission before queueing any local or SDK effect.
        guard canDispatch?() != false, let peerID = outgoingRecipient(recipient) else { return false }

        let identity = remoteDiagnosticsIdentity
        var queuedMessageID: UUID?
        do {
            let message = try chatState.queueOutgoingImage(
                filePath: image.fileURL.path,
                width: image.width,
                height: image.height,
                sizeBytes: image.sizeBytes,
                to: peerID,
                caption: caption,
                captionAbove: captionAbove
            )
            queuedMessageID = message.id
            locallyQueuedMessageID = message.id
            enqueueHistoryUpsert(message)
            let receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                payload: .image(image, caption, captionAbove))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: message.id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    @discardableResult
    func sendVideoFile(_ video: RemoteIMVideoFile, to recipient: String? = nil,
                       caption: String? = nil, captionAbove: Bool = false,
                       canDispatch: (@MainActor () -> Bool)? = nil) async -> Bool {
        // Check the ordinary caller admission before queueing any local or SDK effect.
        guard canDispatch?() != false, let peerID = outgoingRecipient(recipient) else { return false }

        let identity = remoteDiagnosticsIdentity
        var queuedMessageID: UUID?
        do {
            let message = try chatState.queueOutgoingVideo(
                filePath: video.fileURL.path,
                coverPath: video.coverFileURL.path,
                durationSeconds: video.durationSeconds,
                width: video.width,
                height: video.height,
                sizeBytes: video.sizeBytes,
                to: peerID,
                caption: caption,
                captionAbove: captionAbove
            )
            queuedMessageID = message.id
            locallyQueuedMessageID = message.id
            enqueueHistoryUpsert(message)
            let receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                payload: .video(video, caption, captionAbove))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: message.id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    @discardableResult
    func sendFile(_ file: RemoteIMFile, to recipient: String? = nil,
                  caption: String? = nil, captionAbove: Bool = false,
                       canDispatch: (@MainActor () -> Bool)? = nil) async -> Bool {
        // Check the ordinary caller admission before queueing any local or SDK effect.
        guard canDispatch?() != false, let peerID = outgoingRecipient(recipient) else { return false }

        let identity = remoteDiagnosticsIdentity
        var queuedMessageID: UUID?
        do {
            let message = try chatState.queueOutgoingFile(
                filePath: file.fileURL.path,
                fileName: file.fileName,
                mimeType: file.mimeType,
                sizeBytes: file.sizeBytes,
                to: peerID,
                caption: caption,
                captionAbove: captionAbove
            )
            queuedMessageID = message.id
            locallyQueuedMessageID = message.id
            enqueueHistoryUpsert(message)
            let receipt = try await messageManager.sendMessage(id: message.id, to: message.toUserID,
                payload: .file(file, caption, captionAbove))
            guard remoteDiagnosticsIdentity == identity else { return false }
            try chatState.updateMessageDelivery(
                id: message.id,
                remoteID: receipt.remoteID,
                createdAt: receipt.createdAt
            )
            enqueueCurrentMessage(id: message.id)
            errorMessage = nil
            return true
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return false }
            if let queuedMessageID {
                try? chatState.updateMessageStatus(id: queuedMessageID, status: .failed)
                enqueueCurrentMessage(id: queuedMessageID)
            }
            errorMessage = error.localizedDescription
            return false
        }
    }

    func requestRemoteDesktopView(peerUserID: String, targetDeviceID: String) async {
        let localUserID = masterUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        do {
            let identity = remoteDiagnosticsIdentity
            let credential = try await accountAuth.remoteDesktopCredential(
                deviceID: remoteDesktop.localDeviceID, expectedUserID: localUserID)
            guard remoteDiagnosticsIdentity == identity else { return }
            await remoteDesktop.requestView(
                peerUserID: peerUserID,
                targetDeviceID: targetDeviceID,
                localUserID: localUserID,
                credential: credential
            )
            errorMessage = nil
        } catch {
            errorMessage = error.localizedDescription
        }
    }

    func stopRemoteDesktopView(cause: String = "user") async {
        await remoteDesktop.stop(cause: cause)
    }

    private func receive(_ event: IncomingRemoteIMText) async {
        if event.metadataReceipt != nil {
            // 下载只使同一条已持久化 metadata 的本机引用可用，不重新判定首次 live 资格。
            mediaFileRevision &+= 1
            objectWillChange.send()
            return
        }
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "text") else { return }
        let receivingIdentity = remoteDiagnosticsIdentity
        // Never accept remote-desktop control from a legacy Tencent chat packet.
        if RemoteDesktopSignal.isSignalText(event.text) { return }
        guard remoteDiagnosticsIdentity == receivingIdentity,
              await shouldAcceptIncomingMessage(remoteID: event.remoteID) else { return }
        guard remoteDiagnosticsIdentity == receivingIdentity else { return }
        let identity = receivingIdentity
        do { try await MarkdownPreparation.prepare([event.text]) }
        catch { return }
        guard remoteDiagnosticsIdentity == identity else { return }
        let previousCount = chatState.messages.count
        let message = chatState.receiveText(
            event.text,
            fromUserID: event.fromUserID,
            remoteID: event.remoteID,
            approvalRequest: event.approvalRequest,
            approvalDecision: event.approvalDecision,
            quote: event.quote,
            now: event.createdAt
        )
        let wasInserted = chatState.messages.count > previousCount
        logMessageIngested(
            kind: "text",
            userID: event.fromUserID,
            remoteID: event.remoteID,
            wasInserted: wasInserted,
            fields: [
                "content_bytes": String(event.text.lengthOfBytes(using: .utf8)),
                "interaction": event.approvalRequest != nil
                    ? "approval-request"
                    : event.approvalDecision != nil ? "approval-resolved" : "none",
            ]
        )
        updateUnreadAfterReceiving(from: event.fromUserID, wasInserted: wasInserted)
        await postSystemNotificationIfNeeded(
            message: message,
            from: event.fromUserID,
            wasInserted: wasInserted
        )
        refreshProfileIfNeeded(userID: event.fromUserID)
        if wasInserted {
            enqueueHistoryUpsert(message)
            settingsStore.save(currentStoredSettings())
        }
    }

    private func receive(_ event: IncomingRemoteIMGroupText) async {
        let identity = remoteDiagnosticsIdentity
        guard connectionState == .connected,
              !event.groupID.isEmpty,
              !event.fromUserID.isEmpty,
              await shouldAcceptIncomingMessage(remoteID: event.remoteID),
              remoteDiagnosticsIdentity == identity else { return }
        do { try await MarkdownPreparation.prepare([event.text]) }
        catch { return }
        guard remoteDiagnosticsIdentity == identity else { return }
        let previousCount = chatState.messages.count
        guard let message = chatState.receiveGroupText(
            event.text, groupID: event.groupID, fromUserID: event.fromUserID,
            remoteID: event.remoteID, now: event.createdAt
        ), chatState.messages.count > previousCount else { return }
        enqueueHistoryUpsert(message)
        if event.fromUserID != chatState.ownerUserID {
            refreshProfileIfNeeded(userID: event.fromUserID)
        }
        if !groups.contains(where: { $0.groupID == event.groupID }) {
            Task { @MainActor [weak self] in await self?.refreshJoinedGroups() }
        }
        if event.fromUserID != chatState.ownerUserID,
           (visibleGroupID != event.groupID || (nativeChat && UIApplication.shared.applicationState != .active)) {
            unreadCountByGroupID[event.groupID, default: 0] += 1
        }
    }

    private func receive(_ event: IncomingRemoteIMVoice) async {
        if event.metadataReceipt != nil {
            // 下载只使同一条已持久化 metadata 的本机引用可用，不重新判定首次 live 资格。
            mediaFileRevision &+= 1
            objectWillChange.send()
            return
        }
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "voice") else { return }
        guard await shouldAcceptIncomingMessage(remoteID: event.remoteID) else { return }
        let previousCount = chatState.messages.count
        let message = chatState.receiveVoice(
            filePath: event.fileURL.path,
            durationSeconds: event.durationSeconds,
            fromUserID: event.fromUserID,
            remoteID: event.remoteID,
            quote: event.quote,
            now: event.createdAt
        )
        let wasInserted = chatState.messages.count > previousCount
        logMessageIngested(
            kind: "voice",
            userID: event.fromUserID,
            remoteID: event.remoteID,
            wasInserted: wasInserted,
            fields: ["duration_seconds": String(event.durationSeconds)]
        )
        updateUnreadAfterReceiving(from: event.fromUserID, wasInserted: wasInserted)
        await postSystemNotificationIfNeeded(
            message: message,
            from: event.fromUserID,
            wasInserted: wasInserted
        )
        refreshProfileIfNeeded(userID: event.fromUserID)
        if wasInserted {
            enqueueHistoryUpsert(message)
            settingsStore.save(currentStoredSettings())
        }
    }

    private func receive(_ event: IncomingRemoteIMImage) async {
        if event.metadataReceipt != nil {
            // 下载只使同一条已持久化 metadata 的本机引用可用，不重新判定首次 live 资格。
            mediaFileRevision &+= 1
            objectWillChange.send()
            return
        }
        mediaFileRevision &+= 1
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "image") else { return }
        guard await shouldAcceptIncomingMessage(remoteID: event.remoteID) else { return }
        let previousCount = chatState.messages.count
        let message = chatState.receiveImage(
            filePath: event.fileURL.path,
            fromUserID: event.fromUserID,
            remoteID: event.remoteID,
            width: event.width,
            height: event.height,
            sizeBytes: event.sizeBytes,
            caption: event.caption,
            captionAbove: event.captionAbove,
            quote: event.quote,
            now: event.createdAt
        )
        let wasInserted = chatState.messages.count > previousCount
        logMessageIngested(
            kind: "image",
            userID: event.fromUserID,
            remoteID: event.remoteID,
            wasInserted: wasInserted,
            fields: [
                "width": event.width.map(String.init) ?? "unknown",
                "height": event.height.map(String.init) ?? "unknown",
                "bytes": event.sizeBytes.map(String.init) ?? "unknown",
            ]
        )
        updateUnreadAfterReceiving(from: event.fromUserID, wasInserted: wasInserted)
        await postSystemNotificationIfNeeded(
            message: message,
            from: event.fromUserID,
            wasInserted: wasInserted
        )
        refreshProfileIfNeeded(userID: event.fromUserID)
        if wasInserted {
            enqueueHistoryUpsert(message)
            settingsStore.save(currentStoredSettings())
        }
    }

    private func receive(_ event: IncomingRemoteIMFile) async {
        if event.metadataReceipt != nil {
            // 下载只使同一条已持久化 metadata 的本机引用可用，不重新判定首次 live 资格。
            mediaFileRevision &+= 1
            objectWillChange.send()
            return
        }
        mediaFileRevision &+= 1
        guard !remoteDiagnosticsAccountTag.isEmpty, event.accountTag == remoteDiagnosticsAccountTag else { return }
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "file") else { return }
        guard await shouldAcceptIncomingMessage(remoteID: event.remoteID) else { return }
        // 历史查询会挂起；等待期间若账号切换，旧账号下载结果不能进入新账号存储。
        guard event.accountTag == remoteDiagnosticsAccountTag else { return }
        let previousCount = chatState.messages.count
        let message = chatState.receiveFile(
            filePath: event.fileURL.path,
            fromUserID: event.fromUserID,
            fileName: event.fileName,
            mimeType: event.mimeType,
            remoteID: event.remoteID,
            sizeBytes: event.sizeBytes,
            caption: event.caption,
            captionAbove: event.captionAbove,
            quote: event.quote,
            now: event.createdAt
        )
        let wasInserted = chatState.messages.count > previousCount
        logMessageIngested(
            kind: "file",
            userID: event.fromUserID,
            remoteID: event.remoteID,
            wasInserted: wasInserted,
            fields: [
                "bytes": event.sizeBytes.map(String.init) ?? "unknown",
                "mime_type": event.mimeType,
            ]
        )
        updateUnreadAfterReceiving(from: event.fromUserID, wasInserted: wasInserted)
        await postSystemNotificationIfNeeded(
            message: message,
            from: event.fromUserID,
            wasInserted: wasInserted
        )
        refreshProfileIfNeeded(userID: event.fromUserID)
        if wasInserted {
            enqueueHistoryUpsert(message)
            settingsStore.save(currentStoredSettings())
        }
    }

    /// 接收视频消息并与同一远端消息标识的旧记录合并。
    /// 先校验发送者和去重状态，再更新附件、保存历史和触发媒体视图刷新；
    /// 下载或封面尚未完成时保留消息行，避免整个聊天页重新布局。
    private func receive(_ event: IncomingRemoteIMVideo) async {
        if event.metadataReceipt != nil {
            updateVideoDownloadState(for: event)
            // 下载只使同一条已持久化 metadata 的本机引用可用，不重新判定首次 live 资格。
            mediaFileRevision &+= 1
            objectWillChange.send()
            return
        }
        mediaFileRevision &+= 1
        guard shouldAcceptIncomingSender(event.fromUserID, kind: "video") else { return }
        let existingMessage = chatState.message(remoteID: event.remoteID)
        if existingMessage == nil {
            guard await shouldAcceptIncomingMessage(remoteID: event.remoteID) else { return }
        }

        let previousCount = chatState.messages.count
        let previousAttachment = existingMessage?.videoAttachment
        let message = chatState.receiveVideo(
            filePath: event.videoFileURL.path,
            coverFilePath: event.coverFileURL?.path,
            durationSeconds: event.durationSeconds,
            width: event.width,
            height: event.height,
            sizeBytes: event.sizeBytes,
            fromUserID: event.fromUserID,
            remoteID: event.remoteID,
            caption: event.caption,
            captionAbove: event.captionAbove,
            quote: event.quote,
            now: event.createdAt
        )
        let wasInserted = chatState.messages.count > previousCount
        let wasUpdated = !wasInserted && previousAttachment != message.videoAttachment
        updateVideoDownloadState(for: event)
        logMessageIngested(
            kind: "video",
            userID: event.fromUserID,
            remoteID: event.remoteID,
            wasInserted: wasInserted,
            fields: [
                "stage": event.stage.rawValue,
                "downloading": isVideoDownloading(
                    remoteID: event.remoteID,
                    localPath: event.videoFileURL.path
                ) ? "1" : "0",
                "updated": wasUpdated ? "1" : "0",
                "duration_seconds": String(event.durationSeconds),
                "width": String(event.width),
                "height": String(event.height),
                "bytes": String(event.sizeBytes),
            ]
        )
        updateUnreadAfterReceiving(from: event.fromUserID, wasInserted: wasInserted)
        await postSystemNotificationIfNeeded(
            message: message,
            from: event.fromUserID,
            wasInserted: wasInserted
        )
        refreshProfileIfNeeded(userID: event.fromUserID)
        enqueueHistoryUpsert(message)
        if wasInserted {
            settingsStore.save(currentStoredSettings())
        }
        // 附件从元数据阶段就使用稳定路径；后续下载只让同一路径出现真实文件，
        // 因此需明确刷新气泡和播放器，而不是重建消息。
        objectWillChange.send()
    }

    private func updateVideoDownloadState(for event: IncomingRemoteIMVideo) {
        let key = Self.videoDownloadKey(remoteID: event.remoteID, localPath: event.videoFileURL.path)
        let next = RemoteIMVideoDownloadTrackingPolicy.updatedKeys(current: downloadingVideoKeys,
            key: key, stage: event.stage, fileIsUsable: false)
        if next != downloadingVideoKeys { downloadingVideoKeys = next }
        if event.stage == .videoReady || event.stage == .videoFailed {
            videoMetadataChecks[key] = nil
        } else if event.stage == .metadata {
            videoMetadataSequence &+= 1
            let sequence = videoMetadataSequence
            videoMetadataChecks[key] = sequence
            let url = event.videoFileURL
            let identity = remoteDiagnosticsIdentity
            Task { [weak self] in
                let usable = (try? await RemoteIMBackgroundWork.metadata { Self.isUsableLocalFile(url) }) ?? false
                guard let self, self.remoteDiagnosticsIdentity == identity,
                      self.videoMetadataChecks[key] == sequence else { return }
                self.videoMetadataChecks[key] = nil
                let next = RemoteIMVideoDownloadTrackingPolicy.updatedKeys(current: self.downloadingVideoKeys,
                    key: key, stage: .metadata, fileIsUsable: usable)
                if next != self.downloadingVideoKeys { self.downloadingVideoKeys = next }
            }
        }
    }

    private static func videoDownloadKey(remoteID: String?, localPath: String) -> String {
        let cleanRemoteID = remoteID?.trimmingCharacters(in: .whitespacesAndNewlines) ?? ""
        return cleanRemoteID.isEmpty
            ? URL(fileURLWithPath: localPath).standardizedFileURL.path
            : cleanRemoteID
    }

    nonisolated private static func isUsableLocalFile(_ url: URL) -> Bool {
        guard let values = try? url.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey]) else {
            return false
        }
        return values.isRegularFile == true && (values.fileSize ?? 0) > 0
    }

    private func shouldAcceptIncomingSender(_ userID: String, kind: String) -> Bool {
        let cleanUserID = userID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard RemoteIMPeerPolicy.isValidPeer(
            userID: cleanUserID,
            ownerUserID: chatState.ownerUserID
        ) else {
            logIM(
                level: .warning,
                event: "message-dropped",
                fields: [
                    "kind": kind,
                    "reason": cleanUserID.isEmpty ? "empty-sender" : "sender-is-current-user",
                ],
                userID: cleanUserID
            )
            return false
        }
        return true
    }

    private func updateUnreadAfterReceiving(from userID: String, wasInserted: Bool) {
        guard wasInserted else { return }
        if visibleConversationUserID == userID && (!nativeChat || UIApplication.shared.applicationState == .active) {
            unreadCountByUserID[userID] = nil
        } else {
            unreadCountByUserID[userID, default: 0] += 1
        }
    }

    private func postSystemNotificationIfNeeded(
        message: RemoteIMMessage,
        from userID: String,
        wasInserted: Bool
    ) async {
        let isApplicationActive = UIApplication.shared.applicationState == .active
        let notifications = RemoteIMSystemNotificationCenter.shared
        let badgeCount = RemoteIMNewMessageNotificationPolicy.systemBadgeCount(
            totalUnreadCount: totalUnreadCount
        )
        notifications.updateBadgeCount(badgeCount)
        guard !mutedRooms.contains("direct:"+userID),
              RemoteIMNewMessageNotificationPolicy.shouldNotify(
            wasInserted: wasInserted,
            isApplicationActive: isApplicationActive,
            incomingUserID: userID,
            doNotDisturb: notifications.isDoNotDisturbEnabled
        ), let permit = notifications.prepareNotification() else {
            logIM(
                level: .debug,
                event: "notification-suppressed",
                fields: [
                    "reason": notifications.isDoNotDisturbEnabled ? "do-not-disturb"
                        : (wasInserted ? "app-foreground" : "duplicate-or-history"),
                ],
                userID: userID
            )
            return
        }

        let profile = profile(for: userID)
        let pendingCount = unreadCountByUserID[userID] ?? 1
        let identity = remoteDiagnosticsIdentity
        guard let body = try? await RemoteIMBackgroundWork.parse({
            RemoteIMNewMessageNotificationPolicy.aggregatedPreview(for: message, pendingCount: pendingCount)
        }), remoteDiagnosticsIdentity == identity else { return }
        let outcome = await notifications.post(
            peerUserID: userID,
            title: profile.displayName,
            body: body,
            badgeCount: badgeCount,
            permit: permit
        )
        logIM(
            level: outcome == .suppressed ? .debug : (outcome == .posted ? .info : .warning),
            event: outcome == .suppressed ? "notification-suppressed"
                : (outcome == .posted ? "notification-requested" : "notification-failed"),
            fields: [
                "badge_count": String(badgeCount),
                "unread_count": String(totalUnreadCount),
            ],
            userID: userID
        )
    }

    private func currentStoredSettings() -> StoredRemoteIMSettings {
        StoredRemoteIMSettings(
            sdkAppID: Int(sdkAppIDText.trimmingCharacters(in: .whitespacesAndNewlines)),
            masterUserID: masterUserID.trimmingCharacters(in: .whitespacesAndNewlines),
            maiChatAccountID: hasUnifiedAccount ? maiChatAccountID : "",
            maiChatNickname: hasUnifiedAccount ? maiChatNickname : "",
            maiChatPhoneMasked: hasUnifiedAccount ? maiChatPhoneMasked : nil,
            selfAvatarURL: userProfileByUserID[masterUserID]?.avatarURL,
            friendUserIDs: chatState.contacts
                .map(\.userID),
            slaveUserIDs: [],
            contacts: chatState.contacts,
            contactGroups: chatState.contactGroups,
            unreadCountByUserID: unreadCountByUserID,
            reconnectOnLaunch: reconnectOnLaunch
        )
    }

    private func persistReconnectOnLaunchIntent(_ value: Bool) {
        let cleanMasterUserID = masterUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !cleanMasterUserID.isEmpty else {
            logIM(
                level: .warning,
                event: "connection-intent-not-persisted",
                fields: ["reason": "empty-user-id"]
            )
            return
        }
        reconnectOnLaunch = value
        var settings = settingsStore.load()
        // 账号切换过程中的部分写入也要可恢复：
        // 若完整重建前进程退出，不能让 B 账号继续使用 A 账号的联系人和未读数。
        if settings.masterUserID.trimmingCharacters(in: .whitespacesAndNewlines) != cleanMasterUserID {
            settings.friendUserIDs = []
            settings.slaveUserIDs = []
            settings.contacts = []
            settings.contactGroups = []
            settings.unreadCountByUserID = [:]
            settings.maiChatAccountID = ""
            settings.maiChatNickname = ""
            settings.maiChatPhoneMasked = nil
            settings.selfAvatarURL = nil
        }
        settings.sdkAppID = currentSDKAppID()
        settings.masterUserID = cleanMasterUserID
        settings.maiChatAccountID = maiChatAccountID
        settings.maiChatNickname = maiChatNickname
        settings.maiChatPhoneMasked = maiChatPhoneMasked
        settings.selfAvatarURL = userProfileByUserID[cleanMasterUserID]?.avatarURL
        settings.reconnectOnLaunch = value
        settingsStore.save(settings)
    }

    /// 账号切换后重建联系人、消息和未读状态。
    /// 隔离不同手机号的数据，完成状态恢复后再开放对应的会话入口。
    private func rebuildChatStateForCurrentAccount() async -> Bool {
        stopAllActivity()
        accountRebuildRequestGeneration &+= 1
        let requestGeneration = accountRebuildRequestGeneration
        let cleanMasterUserID = masterUserID.trimmingCharacters(in: .whitespacesAndNewlines)
        let nextSDKAppID = currentSDKAppID()
        guard chatState.ownerUserID != cleanMasterUserID || chatHistorySDKAppID != nextSDKAppID else {
            return true
        }
        guard await flushHistoryPersistence() else {
            guard isCurrentAccountRebuildRequest(
                generation: requestGeneration,
                sdkAppID: nextSDKAppID,
                ownerUserID: cleanMasterUserID
            ) else { return false }
            errorMessage = "保存当前账号消息失败，请稍后重试"
            logIM(
                level: .error,
                event: "account-switch-blocked",
                fields: ["reason": "history-flush-failed"]
            )
            return false
        }
        guard isCurrentAccountRebuildRequest(
            generation: requestGeneration,
            sdkAppID: nextSDKAppID,
            ownerUserID: cleanMasterUserID
        ) else { return false }
        let summaries: [RemoteIMMessage]
        do {
            summaries = try await historyPersistence.loadConversationSummaries(
                sdkAppID: nextSDKAppID,
                ownerUserID: cleanMasterUserID,
                peerUserIDs: chatState.contacts.map(\.userID)
            )
        } catch {
            guard isCurrentAccountRebuildRequest(
                generation: requestGeneration,
                sdkAppID: nextSDKAppID,
                ownerUserID: cleanMasterUserID
            ) else { return false }
            recordHistoryLoadFailure(error, operation: "account-summaries")
            return false
        }
        guard isCurrentAccountRebuildRequest(
            generation: requestGeneration,
            sdkAppID: nextSDKAppID,
            ownerUserID: cleanMasterUserID
        ) else { return false }

        let currentPeerUserIDs = Set(chatState.contacts.map(\.userID))
        let currentSummaries = summaries.filter { message in
            currentPeerUserIDs.contains(
                historyPeerUserID(for: message, ownerUserID: cleanMasterUserID)
            )
        }
        presenceStatusByUserID = [:]
        downloadingVideoKeys = []
        groups = []
        groupCreationRecovery = nil
        unreadCountByGroupID = [:]
        visibleGroupID = nil
        groupHistoryStateByID = [:]
        visibleGroupMessageLimitByID = [:]
        historyAccountGeneration &+= 1
        chatHistorySDKAppID = nextSDKAppID
        conversationHistoryStateByUserID = [:]
        focusedToolRuns = [:]
        visibleTimelineLimitByUserID = [:]
        focusedMessageIDByUserID = [:]
        conversationHistoryLoadGenerationByUserID = [:]
        pendingIncomingRemoteIDs = []
        markConversationSummaries(currentSummaries, owner: cleanMasterUserID)
        let nextState = MasterChatState(
            ownerUserID: cleanMasterUserID,
            contacts: chatState.contacts,
            contactGroups: chatState.contactGroups,
            messages: currentSummaries,
            selectedPeerID: chatState.selectedPeerID,
            selectedGroupID: nil
        )
        chatState = nextState
        AppDiagnosticLog.shared.setPerformanceAccount(remoteDiagnosticsAccountTag)
        Task { @MainActor [weak self] in
            await self?.loadStoredGroupsForCurrentAccount()
        }
        Task {
            await refreshPresenceForCurrentContacts()
        }
        return true
    }

    private func isCurrentAccountRebuildRequest(
        generation: UInt64,
        sdkAppID: Int?,
        ownerUserID: String
    ) -> Bool {
        accountRebuildRequestGeneration == generation &&
            currentSDKAppID() == sdkAppID &&
            masterUserID.trimmingCharacters(in: .whitespacesAndNewlines) == ownerUserID
    }

    private func loadConversationSummariesForCurrentAccount() async {
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        let accountGeneration = historyAccountGeneration
        let requestedPeerGenerations = Dictionary(uniqueKeysWithValues: chatState.contacts.map {
            ($0.userID, conversationHistoryLoadGeneration(for: $0.userID))
        })
        guard !account.ownerUserID.isEmpty else { return }
        do {
            let summaries = try await historyPersistence.loadConversationSummaries(
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID,
                peerUserIDs: chatState.contacts.map(\.userID)
            )
            guard historyAccountGeneration == accountGeneration,
                  chatHistorySDKAppID == account.sdkAppID,
                  chatState.ownerUserID == account.ownerUserID
            else { return }
            let currentPeerUserIDs = Set(chatState.contacts.map(\.userID))
            let currentSummaries = summaries.filter { message in
                let peerUserID = historyPeerUserID(for: message, ownerUserID: account.ownerUserID)
                return currentPeerUserIDs.contains(peerUserID) &&
                    requestedPeerGenerations[peerUserID] == conversationHistoryLoadGeneration(for: peerUserID)
            }
            markConversationSummaries(currentSummaries, owner: account.ownerUserID)
            chatState.mergeMessages(currentSummaries)
        } catch {
            guard historyAccountGeneration == accountGeneration,
                  chatHistorySDKAppID == account.sdkAppID,
                  chatState.ownerUserID == account.ownerUserID
            else { return }
            recordHistoryLoadFailure(error, operation: "conversation-summaries")
        }
    }

    private func loadStoredGroupsForCurrentAccount() async {
        let identity = remoteDiagnosticsIdentity
        let recoveryGeneration = groupRecoveryGeneration
        guard !chatState.ownerUserID.isEmpty else { return }
        do {
            let saved = try await historyPersistence.loadGroups(
                sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID
            )
            guard remoteDiagnosticsIdentity == identity,
                  connectionState != .connected,
                  groupRecoveryGeneration == recoveryGeneration else { return }
            groups = saved.map {
                RemoteIMGroup(groupID: $0.groupID, name: $0.name, memberCount: $0.memberCount)
            }
            groupCreationRecovery = saved.first(where: \.pendingActivation).map {
                RemoteIMGroup(groupID: $0.groupID, name: $0.name, memberCount: $0.memberCount)
            }
            let summaries = try await historyPersistence.loadGroupConversationSummaries(
                sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID,
                groupIDs: saved.map(\.groupID)
            )
            guard remoteDiagnosticsIdentity == identity else { return }
            chatState.mergeMessages(summaries)
        } catch {
            guard remoteDiagnosticsIdentity == identity else { return }
            recordHistoryLoadFailure(error, operation: "group-summaries")
        }
    }

    private func persistGroupMetadata() async throws {
        // The trial refreshes its own directory on login. It cannot replace
        // the production provider's cached group metadata or recovery rows.
        guard messageManager.usesHostGroupCache else { return }
        let pendingID = groupCreationRecovery?.groupID
        let records = groups.map {
            LocalChatHistoryGroup(
                groupID: $0.groupID, name: $0.name, memberCount: $0.memberCount,
                pendingActivation: $0.groupID == pendingID
            )
        }
        try await historyPersistence.replaceGroups(
            records, sdkAppID: chatHistorySDKAppID, ownerUserID: chatState.ownerUserID
        )
    }

    private func enqueueHistoryUpsert(_ message: RemoteIMMessage) {
        enqueueHistoryMutation(.upsert(
            [message],
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        ))
    }

    private func conversationHistoryLoadGeneration(for userID: String) -> UInt64 {
        conversationHistoryLoadGenerationByUserID[userID] ?? 0
    }

    private func invalidateConversationHistoryLoad(for userID: String) {
        stopHistoryReserve(.peer(userID))
        conversationHistoryLoadGenerationByUserID[userID] =
            conversationHistoryLoadGeneration(for: userID) &+ 1
        conversationHistoryStateByUserID[userID] = nil
    }

    private func isCurrentHistoryLoad(
        account: LocalChatHistoryAccount,
        accountGeneration: UInt64,
        peerUserID: String,
        loadGeneration: UInt64
    ) -> Bool {
        historyAccountGeneration == accountGeneration &&
            chatHistorySDKAppID == account.sdkAppID &&
            chatState.ownerUserID == account.ownerUserID &&
            conversationHistoryLoadGeneration(for: peerUserID) == loadGeneration &&
            chatState.contacts.contains(where: { $0.userID == peerUserID })
    }

    private func markConversationSummaries(_ rows: [RemoteIMMessage], owner: String) {
        for row in rows {
            let peer = historyPeerUserID(for: row, ownerUserID: owner)
            guard conversationHistoryStateByUserID[peer]?.hasLoadedInitialPage != true else { continue }
            conversationHistoryStateByUserID[peer, default: ConversationHistoryState()].summaryID = row.id
        }
    }

    private func historyPeerUserID(
        for message: RemoteIMMessage,
        ownerUserID: String
    ) -> String {
        message.fromUserID == ownerUserID ? message.toUserID : message.fromUserID
    }

    private func enqueueCurrentMessage(id: UUID) {
        guard let message = chatState.message(id: id) else { return }
        enqueueHistoryUpsert(message)
    }

    private func enqueueHistoryMutation(_ mutation: LocalChatHistoryMutation) {
        historyEnqueuedSequence &+= 1
        pendingHistoryMutations.append(mutation)
        startHistorySaveTaskIfNeeded()
    }

    private func startHistorySaveTaskIfNeeded() {
        guard !pendingHistoryMutations.isEmpty else { return }
        guard historySaveTask == nil else { return }
        historySaveTask = Task { [weak self] in
            await self?.drainPendingHistoryMutations()
        }
    }

    @discardableResult
    func flushHistoryPersistence() async -> Bool {
        startHistorySaveTaskIfNeeded()
        while let task = historySaveTask {
            await task.value
        }
        return pendingHistoryMutations.isEmpty
    }

    /// 批量提交等待写盘的 IM 历史变更。
    /// 按到达顺序落库，失败时保留队列以免丢失尚未持久化的消息。
    private func drainPendingHistoryMutations() async {
        while !pendingHistoryMutations.isEmpty {
            let mutations = pendingHistoryMutations
            let committedThrough = historyEnqueuedSequence
            pendingHistoryMutations.removeAll(keepingCapacity: true)
            var saveResult: LocalChatHistorySaveResult?
            var saveError: Error?
            for attempt in 1 ... 3 {
                do {
                    saveResult = try await historyPersistence.persist(mutations: mutations)
                    saveError = nil
                    break
                } catch {
                    saveError = error
                    if attempt < 3 {
                        try? await Task.sleep(for: .milliseconds(50 * attempt))
                    }
                }
            }

            if let result = saveResult {
                historyCommittedSequence = max(historyCommittedSequence, committedThrough)
                if result.durationMilliseconds >= 50, mutations.allSatisfy({
                    $0.account.sdkAppID == chatHistorySDKAppID && $0.account.ownerUserID == chatState.ownerUserID
                }) {
                    logIM(
                        level: .warning,
                        event: "history-save-slow",
                        fields: [
                            "duration_ms": String(result.durationMilliseconds),
                            "mutation_count": String(mutations.count),
                            "upserted_count": String(result.upsertedCount),
                            "removed_count": String(result.removedCount),
                        ]
                    )
                }
            } else if let error = saveError {
                pendingHistoryMutations.insert(contentsOf: mutations, at: 0)
                errorMessage = error.localizedDescription
                let errorValue = error as NSError
                logIM(
                    level: .error,
                    event: "history-save-failed",
                    fields: [
                        "error_domain": errorValue.domain,
                        "error_code": String(errorValue.code),
                        "mutation_count": String(mutations.count),
                    ]
                )
                break
            }
        }
        historySaveTask = nil
    }

    private func shouldAcceptIncomingMessage(remoteID: String?) async -> Bool {
        guard let remoteID, !remoteID.isEmpty else { return true }
        guard pendingIncomingRemoteIDs.insert(remoteID).inserted else { return false }
        defer { pendingIncomingRemoteIDs.remove(remoteID) }
        let account = LocalChatHistoryAccount(
            sdkAppID: chatHistorySDKAppID,
            ownerUserID: chatState.ownerUserID
        )
        do {
            let exists = try await historyPersistence.containsMessage(
                remoteID: remoteID,
                sdkAppID: account.sdkAppID,
                ownerUserID: account.ownerUserID
            )
            guard chatHistorySDKAppID == account.sdkAppID,
                  chatState.ownerUserID == account.ownerUserID
            else { return false }
            return !exists
        } catch {
            recordHistoryLoadFailure(error, operation: "remote-id-lookup")
            return true
        }
    }

    private func recordHistoryLoadFailure(_ error: Error, operation: String, presentError: Bool = true) {
        let errorValue = error as NSError
        if presentError { errorMessage = error.localizedDescription }
        logIM(
            level: .error,
            event: "history-load-failed",
            fields: [
                "operation": operation,
                "error_domain": errorValue.domain,
                "error_code": String(errorValue.code),
            ]
        )
    }

    /// 刷新当前联系人在线状态并发布必要的界面变化。
    /// 接口部分失败时不清空已有联系人或消息列表。
    private func refreshPresenceForCurrentContacts() async {
        guard connectionState == .connected else { return }
        let contactUserIDs = chatState.contacts.map(\.userID)
        guard !contactUserIDs.isEmpty else {
            presenceStatusByUserID = [:]
            return
        }

        do {
            let startedAt = ProcessInfo.processInfo.systemUptime
            let generation = accountAuthenticationGeneration
            let updates = try await messageManager.presence(userIDs: contactUserIDs)
            guard generation == accountAuthenticationGeneration, connectionState == .connected else { return }
            applyPresenceStatusUpdates(updates)
            logIM(
                level: .info,
                event: "presence-refresh",
                fields: [
                    "result": "ok",
                    "requested": String(contactUserIDs.count),
                    "received": String(updates.count),
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ]
            )
        } catch {
            presenceStatusByUserID = RemoteIMPresenceStatusPolicy.merged(
                current: presenceStatusByUserID,
                updates: [:],
                contactUserIDs: contactUserIDs
            )
            let errorValue = error as NSError
            logIM(
                level: .warning,
                event: "presence-refresh",
                fields: [
                    "result": "failed",
                    "requested": String(contactUserIDs.count),
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                ]
            )
        }

        guard !messageManager.deliversPresenceWithInbox else { return }
        do {
            try await client.subscribePresenceStatuses(userIDs: contactUserIDs)
            logIM(
                level: .info,
                event: "presence-subscribe",
                fields: [
                    "result": "ok",
                    "requested": String(contactUserIDs.count),
                ]
            )
        } catch {
            let errorValue = error as NSError
            logIM(
                level: .warning,
                event: "presence-subscribe",
                fields: [
                    "result": "failed",
                    "requested": String(contactUserIDs.count),
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                ]
            )
        }
    }

    private func refreshProfilesForCurrentUsers() async {
        await refreshProfiles(
            userIDs: [chatState.ownerUserID] + chatState.contacts.map(\.userID)
        )
    }

    /// 批量更新联系人资料、头像与显示名称。
    /// 网络结果只覆盖有变化的字段，避免因资料刷新重建整个会话页。
    private func refreshProfiles(userIDs: [String]) async {
        guard connectionState == .connected else { return }
        let generation = profileFetchGeneration
        let requestedUserIDs = Set(userIDs.lazy.map {
            $0.trimmingCharacters(in: .whitespacesAndNewlines)
        }.filter { !$0.isEmpty })
        let pendingUserIDs = requestedUserIDs.subtracting(profileRefreshUserIDsInFlight)
            .subtracting(profileFetchedForConnection)
        guard !pendingUserIDs.isEmpty else { return }
        profileRefreshUserIDsInFlight.formUnion(pendingUserIDs)
        profileFetchedForConnection.formUnion(pendingUserIDs)
        defer {
            if generation == profileFetchGeneration {
                profileRefreshUserIDsInFlight.subtract(pendingUserIDs)
            }
        }

        let pendingUserIDList = pendingUserIDs.sorted()
        let startedAt = ProcessInfo.processInfo.systemUptime
        do {
            let profiles = try await messageManager.profiles(userIDs: pendingUserIDList)
            guard generation == profileFetchGeneration, connectionState == .connected else { return }
            var nextProfiles = userProfileByUserID
            var nextChatState = chatState
            for profile in profiles {
                let cachedSelfAvatar = profile.userID == masterUserID || messageManager.deliversPresenceWithInbox
                    ? nextProfiles[profile.userID]?.avatarURL : nil
                let displayName = friendDisplayByIMID[profile.userID] ?? profile.displayName
                nextProfiles[profile.userID] = RemoteIMUserProfile(
                    userID: profile.userID, displayName: displayName,
                    avatarURL: profile.avatarURL ?? cachedSelfAvatar
                )
                if let contact = nextChatState.contacts.first(where: { $0.userID == profile.userID }) {
                    try nextChatState.upsertContact(
                        userID: profile.userID,
                        relation: contact.relation,
                        displayName: displayName,
                        avatarURL: profile.avatarURL ?? cachedSelfAvatar
                    )
                }
            }
            if nextProfiles != userProfileByUserID {
                userProfileByUserID = nextProfiles
            }
            RemoteIMAvatarImageStore.shared.prefetch(
                profiles.compactMap { nextProfiles[$0.userID]?.avatarURL }
            )
            if nextChatState != chatState {
                chatState = nextChatState
            }
            settingsStore.save(currentStoredSettings())
            logIM(
                level: .info,
                event: "profile-refresh",
                fields: [
                    "result": "ok",
                    "requested": String(pendingUserIDList.count),
                    "received": String(profiles.count),
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ]
            )
        } catch {
            let errorValue = error as NSError
            logIM(
                level: .warning,
                event: "profile-refresh",
                fields: [
                    "result": "failed",
                    "requested": String(pendingUserIDList.count),
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ]
            )
        }
    }

    private func refreshProfileIfNeeded(userID: String) {
        let profile = profile(for: userID)
        guard profile.displayName == userID && profile.avatarURL == nil else { return }
        Task { await refreshProfiles(userIDs: [userID]) }
    }

    private func applyPresenceStatusUpdates(_ updates: [String: RemoteIMPresenceStatus]) {
        presenceStatusByUserID = RemoteIMPresenceStatusPolicy.merged(
            current: presenceStatusByUserID,
            updates: updates,
            contactUserIDs: chatState.contacts.map(\.userID)
        )
    }

    private func logMessageIngested(
        kind: String,
        userID: String,
        remoteID: String?,
        wasInserted: Bool,
        fields: [String: String] = [:]
    ) {
        var values = fields
        values["kind"] = kind
        values["inserted"] = wasInserted ? "true" : "false"
        if let remoteID, !remoteID.isEmpty {
            values["message"] = DiagnosticLogPrivacy.stableTag(remoteID, prefix: "m")
        } else {
            values["message"] = "none"
        }
        logIM(
            level: .info,
            event: "message-ingested",
            fields: values,
            userID: userID
        )
    }

    private func logIM(
        level: DiagnosticLogLevel,
        event: String,
        fields: [String: String] = [:],
        userID: String? = nil
    ) {
        var values = fields
        values["connection_state"] = connectionState.diagnosticName
        let resolvedUserID = userID ?? masterUserID
        if resolvedUserID == chatState.ownerUserID { values["account"] = remoteDiagnosticsAccountTag }
        if !resolvedUserID.isEmpty {
            values["user"] = DiagnosticLogPrivacy.stableTag(resolvedUserID, prefix: "u")
        }
        AppDiagnosticLog.shared.record(
            level: level,
            category: "remote-im",
            event: event,
            fields: values
        )
    }

    private func elapsedMilliseconds(since startedAt: TimeInterval) -> String {
        let elapsed = max(ProcessInfo.processInfo.systemUptime - startedAt, 0)
        return String(Int((elapsed * 1_000).rounded()))
    }

    private func currentSDKAppID() -> Int? {
        Int(sdkAppIDText.trimmingCharacters(in: .whitespacesAndNewlines))
    }

    private static func contacts(from settings: StoredRemoteIMSettings) -> [RemoteIMContact] {
        var contacts = settings.contacts
        for userID in settings.friendUserIDs + settings.slaveUserIDs
        where !contacts.contains(where: { $0.userID == userID }) {
            contacts.append(RemoteIMContact(userID: userID, displayName: userID, relation: .friend))
        }
        return contacts
    }

    private static func applyDebugLaunchOverrides(settings: inout StoredRemoteIMSettings) -> Bool {
        #if DEBUG
        let environment = ProcessInfo.processInfo.environment
        if let rawSDKAppID = environment["MAICHAT_SDK_APP_ID"],
           let sdkAppID = Int(rawSDKAppID.trimmingCharacters(in: .whitespacesAndNewlines)),
           sdkAppID > 0
        {
            settings.sdkAppID = sdkAppID
        }
        if let masterUserID = cleanEnvironmentValue(
            environment["MAICHAT_MASTER_USER_ID"]
        ) {
            settings.masterUserID = masterUserID
        }
        if let rawSlaveUserIDs = environment["MAICHAT_SLAVE_USER_IDS"] {
            settings.slaveUserIDs = rawSlaveUserIDs
                .split(separator: ",")
                .map { String($0).trimmingCharacters(in: .whitespacesAndNewlines) }
                .filter { !$0.isEmpty }
        }
        if let rawFriendUserIDs = environment["MAICHAT_FRIEND_USER_IDS"] {
            settings.friendUserIDs = rawFriendUserIDs
                .split(separator: ",")
                .map { String($0).trimmingCharacters(in: .whitespacesAndNewlines) }
                .filter { !$0.isEmpty }
        }
        return environment["MAICHAT_AUTO_CONNECT"] == "1"
        #else
        return false
        #endif
    }

    private static func cleanEnvironmentValue(_ value: String?) -> String? {
        guard let cleanValue = value?.trimmingCharacters(in: .whitespacesAndNewlines),
              !cleanValue.isEmpty
        else {
            return nil
        }
        return cleanValue
    }
}

// 普通 IM 持久化与历史查询独立于创作会话。
extension RemoteIMAppState {
    private func awaitHistoryCommit(through sequence: UInt64, identity: String,
                                    deadline: UInt64) async throws {
        startHistorySaveTaskIfNeeded()
        while historyCommittedSequence < sequence {
            try Task.checkCancellation()
            guard remoteDiagnosticsIdentity == identity else { throw LocalChatMessageQueryError.changed }
            guard DispatchTime.now().uptimeNanoseconds < deadline, historySaveTask != nil else {
                throw LocalChatMessageQueryError(code: "history_persistence_failed", message: "本地消息尚未保存，请重试")
            }
            try await Task.sleep(for: .milliseconds(10))
        }
    }
    // SDK工具帧只影响普通IM显示，C++处理及SQLite提交由同一持久化actor串行完成。
    private func receiveToolFrame(_ event: IncomingRemoteIMToolFrame) async -> RemoteIMToolFrameReceipt {
        guard connectionState == .connected, event.accountTag == remoteDiagnosticsAccountTag,
              let sdk = chatHistorySDKAppID, sdk > 0,
              masterUserID == chatState.ownerUserID,
              shouldAcceptIncomingSender(event.fromUserID, kind: "tool-frame") else {
            return RemoteIMToolFrameReceipt(recognized: false, persisted: false)
        }
        let peer = event.fromUserID
        guard !clearingToolPeers.contains(peer) else {
            return RemoteIMToolFrameReceipt(recognized: true, persisted: false)
        }
        let identity = remoteDiagnosticsIdentity, owner = chatState.ownerUserID
        let peerEpoch = toolPeerEpochs[peer, default: 0]
        let requiredSequence = historyEnqueuedSequence
        var stage = "history-commit"
        do {
            // 仅在有前序写入时提前分流。无积压时由持久化 actor 在获取写锁前分流。
            // 不把活动信号排在五秒提交等待之后，也不在主线程解析 custom JSON。
            if historyCommittedSequence < requiredSequence,
               try await RemoteIMBackgroundWork.parse({ LocalChatHistoryStore.isNonToolFrame(event.frameJSON) }) {
                return RemoteIMToolFrameReceipt(recognized: false, persisted: false)
            }
            let deadline = DispatchTime.now().uptimeNanoseconds + 5_000_000_000
            try await awaitHistoryCommit(through: requiredSequence, identity: identity, deadline: deadline)
            guard remoteDiagnosticsIdentity == identity, chatHistorySDKAppID == sdk,
                  toolPeerEpochs[peer, default: 0] == peerEpoch,
                  !clearingToolPeers.contains(peer) else {
                return RemoteIMToolFrameReceipt(recognized: true, persisted: false)
            }
            stage = "tool-transaction"
            let result = try await historyPersistence.ingestToolFrame(frameJSON: event.frameJSON,
                peerUserID: peer, remoteID: event.remoteID, createdAt: event.createdAt,
                nowMs: Int64(Date().timeIntervalSince1970 * 1000), sdkAppID: sdk, ownerUserID: owner)
            guard remoteDiagnosticsIdentity == identity, chatHistorySDKAppID == sdk,
                  toolPeerEpochs[peer, default: 0] == peerEpoch,
                  !clearingToolPeers.contains(peer) else {
                return RemoteIMToolFrameReceipt(recognized: true, persisted: false)
            }
            if result.applied, let message = result.message {
                _ = chatState.upsertToolCardMessage(message)
                if result.inserted && !event.isHistory {
                    updateUnreadAfterReceiving(from: peer, wasInserted: true)
                    settingsStore.save(currentStoredSettings())
                }
                // chatState 已按提交结果发布，不额外重复刷新全部会话视图。
                persistedIMQueryAdmission.advanceRevision()
            }
            if result.status == "limit_exceeded" { errorMessage = "远程工具记录超过显示预算，请稍后重试" }
            return RemoteIMToolFrameReceipt(recognized: result.status != "not_tool", persisted: true)
        } catch {
            if remoteDiagnosticsIdentity == identity && toolPeerEpochs[peer, default: 0] == peerEpoch {
                // 只记录阶段和错误码，不记录消息、工具输入或路径。
                logIM(level: .error, event: "tool-frame-save-failed", fields: [
                    "stage": stage, "error_code": String((error as NSError).code)
                ])
                errorMessage = "远程工具记录保存失败，请重试"
            }
            return RemoteIMToolFrameReceipt(recognized: true, persisted: false)
        }
    }

    /// 展开当前已知连续工具run；仍使用原UUID，不把数据库/远端未知记录伪装为已加载。
    func revealToolRun(containing messageID: UUID, with peerUserID: String) {
        let values = chatState.messages(with: peerUserID)
        guard let target = values.first(where: { $0.id == messageID }), target.toolCard != nil else { return }
        var run = [target]
        for item in RemoteIMToolTimelineProjection.items(values) {
            if case let .toolGroup(group) = item, group.messages.contains(where: { $0.id == messageID }) {
                run = group.messages; break
            }
        }
        guard let first = run.first, let last = run.last,
              let start = values.firstIndex(where: { $0.id == first.id }) else { return }
        if focusedMessageIDByUserID[peerUserID] != nil {
            // 深历史引用保留有界连续窗口，不把目标之后全部新消息一起物化。
            focusedToolRuns[peerUserID] = (first.id, last.id)
            focusedMessageIDByUserID[peerUserID] = nil
        } else {
            visibleTimelineLimitByUserID[peerUserID] = max(
                visibleTimelineLimitByUserID[peerUserID] ?? messagePageSize, RemoteIMToolTimelineProjection.rowCount(values[start...]))
        }
        objectWillChange.send()
    }

    private func persistIncomingMetadata(_ metadata: IncomingRemoteIMMetadata) async -> RemoteIMMetadataReceipt? {
        let identity = remoteDiagnosticsIdentity
        guard connectionState == .connected, metadata.accountTag == remoteDiagnosticsAccountTag,
              metadata.message.toUserID == masterUserID, masterUserID == chatState.ownerUserID,
              shouldAcceptIncomingSender(metadata.message.fromUserID, kind: "metadata") else { return nil }
        let sdk = chatHistorySDKAppID, owner = chatState.ownerUserID
        do {
            let deadline = DispatchTime.now().uptimeNanoseconds + 5_000_000_000
            try await awaitHistoryCommit(through: historyEnqueuedSequence, identity: identity, deadline: deadline)
            let result = try await historyPersistence.insertIncomingMetadata(metadata.message, sdkAppID: sdk, ownerUserID: owner)
            guard remoteDiagnosticsIdentity == identity, chatHistorySDKAppID == sdk else { return nil }
            if result.inserted {
                chatState.mergeMessages([result.message])
                if result.recalled {
                    return RemoteIMMetadataReceipt(localID: result.message.id, wasInserted: false,
                        persisted: true, createdAt: result.message.createdAt, message: result.message)
                }
                updateUnreadAfterReceiving(from: result.message.fromUserID, wasInserted: true)
                settingsStore.save(currentStoredSettings())
                Task { @MainActor [weak self] in
                    guard let self, self.remoteDiagnosticsIdentity == identity else { return }
                    try? await MarkdownPreparation.prepare([result.message.text])
                    guard self.remoteDiagnosticsIdentity == identity else { return }
                    await self.postSystemNotificationIfNeeded(message: result.message,
                        from: result.message.fromUserID, wasInserted: true)
                    self.refreshProfileIfNeeded(userID: result.message.fromUserID)
                }
            }
            return RemoteIMMetadataReceipt(localID: result.message.id, wasInserted: result.inserted,
                persisted: true, createdAt: result.message.createdAt, message: result.message)
        } catch {
            if remoteDiagnosticsIdentity == identity { errorMessage = "本地消息保存失败，请重试" }
            return nil
        }
    }
}

extension RemoteIMAppState {
    // The provider owns transport, pagination and acknowledgments. The
    // existing app state only admits events and commits the resulting rows.
    private func startChatPolling() {
        let generation = accountAuthenticationGeneration
        sessionSharing?.start(identity: { [weak self] peer in
            guard let self, self.accountAuthenticationGeneration == generation,
                  self.connectionState == .connected, !self.chatState.ownerUserID.isEmpty,
                  peer.isEmpty || (self.acceptedFriendIMIDs.contains(peer) && !self.blockedIMUserIDs.contains(peer))
            else { return nil }
            return self.chatState.ownerUserID
        }, commit: { [weak self] id, sender, text in
            guard let self, self.accountAuthenticationGeneration == generation else { return false }
            return try await self.commitChat(id, sender: sender, group: "", event: .text(.init(
                fromUserID:sender,text:text,remoteID:id,origin:.machine,approvalRequest:nil,
                approvalDecision:nil,createdAt:Date())))
        })
        chatPollTask = messageManager.subscribe(IMInboxSink(
            owner: { [weak self] in
                guard let self, self.accountAuthenticationGeneration == generation,
                      self.connectionState == .connected else { return nil }
                return self.chatState.ownerUserID
            },
            accountTag: { [weak self] in self?.remoteDiagnosticsAccountTag ?? "" },
            contacts: { [weak self] in self?.chatState.contacts.map(\.userID) ?? [] },
            snapshot: { [weak self] snapshot in
                guard let self, self.accountAuthenticationGeneration == generation else { return }
                self.applyPresenceStatusUpdates(snapshot.status)
                self.applyNativeAvatars(snapshot.profiles)
            },
            preferences: { [weak self] rows in
                guard let self,self.accountAuthenticationGeneration == generation else { return }
                self.applyChatPreferences(rows)
            },
            hasUnread: { [weak self] in
                guard let self, self.accountAuthenticationGeneration == generation else { return false }
                return self.totalUnreadCount > 0
            },
            reconcileUnread: { [weak self] rows in
                guard let self, self.accountAuthenticationGeneration == generation else { return }
                self.applyChatUnread(rows)
            },
            contains: { [weak self] id in
                guard let self, self.accountAuthenticationGeneration == generation else { throw CancellationError() }
                return try await self.historyPersistence.containsMessage(remoteID: id,
                    sdkAppID: self.chatHistorySDKAppID, ownerUserID: self.chatState.ownerUserID)
            },
            commit: { [weak self] id, sender, group, event in
                guard let self, self.accountAuthenticationGeneration == generation else { return false }
                return try await self.commitChat(id, sender: sender, group: group, event: event)
            },
            custom: { [weak self] peer, data in
                guard let self, self.accountAuthenticationGeneration == generation else { return false }
                return (try? await self.sessionSharing?.receive(peer, data)) ?? false
            }))
    }

    private func commitChat(_ id: String, sender: String, group: String, event: IMReceivedContent) async throws -> Bool {
        let owner = chatState.ownerUserID
        let sdk = chatHistorySDKAppID
        let generation = accountAuthenticationGeneration
        if !group.isEmpty && !groups.contains(where: { $0.groupID == group }) {
            await refreshJoinedGroups()
            guard generation == accountAuthenticationGeneration, groups.contains(where: { $0.groupID == group })
            else { return false }
        }
        switch event {
        case .recall:
            return try await persistRecall(id)
        case .groupMedia(let message):
            let previous = chatState.messages.count
            chatState.mergeMessages([message])
            enqueueHistoryUpsert(message)
            if previous != chatState.messages.count &&
                (visibleGroupID != group || UIApplication.shared.applicationState != .active) {
                unreadCountByGroupID[group, default:0] += 1
            }
        case .text(let item): await receive(item)
        case .group(let item): await receive(item)
        case .image(let item): await receive(item)
        case .file(let item): await receive(item)
        case .voice(let item): await receive(item)
        case .video(let item): await receive(item)
        }
        guard owner == chatState.ownerUserID, sdk == chatHistorySDKAppID,
              await flushHistoryPersistence() else { return false }
        let committed = try await historyPersistence.containsMessage(remoteID: id, sdkAppID: sdk, ownerUserID: owner)
        if committed && generation == accountAuthenticationGeneration {
            markChatReadIfVisible(peer: group.isEmpty ? sender : "", group: group)
        }
        return committed
    }

    // 应用退到后台时页面仍可能挂载。恢复前台后同步该页面的实际阅读位置，
    // 避免将后台投递当成已读，或因页面没有重新 onAppear 而漏交回执。
    func suspendVisibleChatRead() {
        visibleReadTask?.cancel()
    }

    func resumeVisibleChatRead() {
        guard nativeChat, connectionState == .connected, UIApplication.shared.applicationState == .active else { return }
        if let group = visibleGroupID {
            markChatReadIfVisible(peer: "", group: group)
            if unreadCountByGroupID.removeValue(forKey: group) != nil { synchronizeSystemNotificationBadge() }
        } else if let peer = visibleConversationUserID {
            markChatReadIfVisible(peer: peer, group: "")
            if unreadCountByUserID.removeValue(forKey: peer) != nil {
                settingsStore.save(currentStoredSettings())
                clearSystemNotification(for: peer)
            }
        }
    }

    // A login may synchronize in the background. Only a visible conversation
    // in the foreground reports user reads; never treat transport ACK as read.
    private func markChatReadIfVisible(peer: String, group: String) {
        guard nativeChat, connectionState == .connected, UIApplication.shared.applicationState == .active,
              group.isEmpty ? visibleConversationUserID == peer : visibleGroupID == group else { return }
        let rows = group.isEmpty ? chatState.messages(with: peer) : chatState.messages(inGroup: group)
        guard let last = rows.last(where: { $0.fromUserID != chatState.ownerUserID && $0.remoteID.map(messageManager.supportsReadReceipt(for:)) == true }),
              let id = last.remoteID else { return }
        let generation = accountAuthenticationGeneration
        visibleReadTask?.cancel()
        visibleReadTask = Task { [weak self] in
            guard let self, !Task.isCancelled, self.accountAuthenticationGeneration == generation,
                  await self.flushHistoryPersistence(), !Task.isCancelled,
                  self.accountAuthenticationGeneration == generation, self.connectionState == .connected,
                  UIApplication.shared.applicationState == .active,
                  group.isEmpty ? self.visibleConversationUserID == peer : self.visibleGroupID == group else { return }
            try? await self.messageManager.markRead(peer: peer, group: group, through: id)
        }
    }
}

// These actions use the selected account channel and the ordinary history
// writer. Late responses from a previous account must not mutate this one.
extension RemoteIMAppState {
    private func applyChatUnread(_ rows: [MaiChatAuthClient.ChatSummary]) {
        guard nativeChat, connectionState == .connected else { return }
        var direct = unreadCountByUserID, groups = unreadCountByGroupID
        for row in rows {
            if row.room.hasPrefix("direct:") {
                let peer = String(row.room.dropFirst(7))
                guard let local = direct[peer],
                      let count = chatState.reconciledUnread(in: .direct(peer), latest: row.last.id,
                                                             local: local, remote: row.unread) else { continue }
                direct[peer] = count == 0 ? nil : count
            } else if row.room.hasPrefix("group:") {
                let group = String(row.room.dropFirst(6))
                guard let local = groups[group],
                      let count = chatState.reconciledUnread(in: .group(group), latest: row.last.id,
                                                             local: local, remote: row.unread) else { continue }
                groups[group] = count == 0 ? nil : count
            }
        }
        let cleared = unreadCountByUserID.keys.filter { direct[$0] == nil }
        guard direct != unreadCountByUserID || groups != unreadCountByGroupID else { return }
        if direct != unreadCountByUserID {
            unreadCountByUserID = direct
            settingsStore.save(currentStoredSettings())
        }
        if groups != unreadCountByGroupID { unreadCountByGroupID = groups }
        for peer in cleared { clearSystemNotification(for: peer) }
        synchronizeSystemNotificationBadge()
    }

    // Profile sheets read the profile dictionary. The contact list and the
    // next launch read the contact snapshot. Reconcile both on the same watch
    // event, without publishing or writing settings on unchanged heartbeats.
    private func applyNativeAvatars(_ profiles: [String: String]) {
        let urls = profiles.filter { id, url in
            (id == masterUserID || acceptedFriendIMIDs.contains(id)) &&
                url.hasPrefix("https://ichat.life/maichat/avatars/")
        }
        guard !urls.isEmpty else { return }
        var nextProfiles = userProfileByUserID
        var profileChanged = false
        for (id, url) in urls where nextProfiles[id]?.avatarURL != url {
            nextProfiles[id] = .init(userID: id, displayName: profile(for: id).displayName, avatarURL: url)
            profileChanged = true
        }
        var nextChat = chatState
        let contactsChanged = nextChat.updateContactAvatars(urls)
        guard profileChanged || contactsChanged else { return }
        if profileChanged { userProfileByUserID = nextProfiles }
        if contactsChanged { chatState = nextChat }
        settingsStore.save(currentStoredSettings())
    }

    private func applyChatPreferences(_ rows: [MaiChatAuthClient.ChatPreference]) {
        let pins = Set(rows.filter(\.pinned).map(\.room))
        let quiet = Set(rows.filter(\.muted).map(\.room))
        if pins != pinnedRooms { pinnedRooms = pins }
        if quiet != mutedRooms { mutedRooms = quiet }
    }

    func changePreference(_ room: String, pin: Bool) async {
        guard nativeChat, connectionState == .connected else { return }
        let epoch = accountAuthenticationGeneration
        let group = room.hasPrefix("group:")
        let peer = String(room.dropFirst(group ? 6 : 7))
        guard group || room.hasPrefix("direct:") else { return }
        do {
            try await accountAuth.changeChat("set-preferences", fields: [group ? "group_id" : "receiver":peer],
                flags: pin ? ["pinned":!pinnedRooms.contains(room)] : ["muted":!mutedRooms.contains(room)])
            guard epoch == accountAuthenticationGeneration else { return }
            let rows = try await accountAuth.chatPreferences()
            if epoch == accountAuthenticationGeneration { applyChatPreferences(rows) }
        } catch { if epoch == accountAuthenticationGeneration { showTransientError("会话设置未保存") } }
    }

    private func persistRecall(_ id: String) async throws -> Bool {
        let epoch = accountAuthenticationGeneration
        let owner = chatState.ownerUserID, sdk = chatHistorySDKAppID
        guard !id.isEmpty, id.hasPrefix("mi_") == nativeChat, !owner.isEmpty else { return false }
        // Hide confirmed content immediately. Persist after pending message writes
        // so a late send receipt cannot overwrite the replacement on disk.
        chatState.redactChatMessage(remoteID: id)
        mediaFileRevision &+= 1
        guard await flushHistoryPersistence(), epoch == accountAuthenticationGeneration,
              owner == chatState.ownerUserID, sdk == chatHistorySDKAppID else { return false }
        try await historyPersistence.redact(remoteID: id, sdkAppID: sdk, owner: owner)
        return epoch == accountAuthenticationGeneration
    }

    func canRecall(_ message: RemoteIMMessage) -> Bool {
        message.canRecall(owner: chatState.ownerUserID, nativeChat: nativeChat)
    }

    func recallMessage(_ message: RemoteIMMessage) async {
        guard let current = chatState.message(id: message.id), current.remoteID == message.remoteID,
              let id = current.remoteID else { return }
        // A menu opened just before expiry can remain on screen beyond it.
        guard canRecall(current) else {
            showTransientError("消息已无法撤回，请检查发送时间")
            return
        }
        guard pendingRecalls.insert(current.id).inserted else { return }
        defer { pendingRecalls.remove(current.id) }
        let epoch = accountAuthenticationGeneration
        do {
            if nativeChat {
                try await accountAuth.changeChat("recall", fields: ["id": id])
            } else {
                try await client.revokeMessage(current)
            }
        } catch {
            guard epoch == accountAuthenticationGeneration else { return }
            if case RemoteIMClientError.operationFailed(let code, _) = error,
               [6223, 20016, 10031].contains(code) {
                showTransientError("已超过可撤回时间")
            } else {
                showTransientError("未能撤回，请检查网络和发送时间")
            }
            return
        }
        guard epoch == accountAuthenticationGeneration else { return }
        if (try? await persistRecall(id)) != true, epoch == accountAuthenticationGeneration {
            showTransientError("撤回已提交，等待同步")
        }
    }

    func groupMembers(_ group: String) async -> [String] {
        let epoch = accountAuthenticationGeneration
        guard nativeChat, let ids = try? await accountAuth.chatMembers(group),
              epoch == accountAuthenticationGeneration else { return [] }
        return ids
    }

    func manageGroup(_ group: String, action: String, peer: String? = nil, seconds: Int? = nil) async -> Bool {
        guard nativeChat, groups.contains(where: {$0.groupID == group}) else { return false }
        let epoch = accountAuthenticationGeneration
        var fields = ["group_id":group]
        if let peer { fields["member"] = peer }
        do {
            try await accountAuth.changeChat(action,fields:fields,seconds:seconds)
            guard epoch == accountAuthenticationGeneration else { return false }
            await refreshJoinedGroups()
            return true
        } catch {
            if epoch == accountAuthenticationGeneration { showTransientError("群设置未更新，请检查网络和群权限") }
            return false
        }
    }

    private func syncGroupPage(_ group: String, earlier: Bool) async {
        guard nativeChat, connectionState == .connected, !nativeGroupLoading.contains(group),
              groups.contains(where: { $0.groupID == group }) else { return }
        let epoch = accountAuthenticationGeneration, owner = chatState.ownerUserID
        nativeGroupLoading.insert(group)
        defer { if epoch == accountAuthenticationGeneration { nativeGroupLoading.remove(group) } }
        do {
            let page = try await accountAuth.groupPage(group,before:earlier ? nativeGroupBefore[group] : nil)
            for item in page.messages.reversed() {
                guard epoch == accountAuthenticationGeneration, groups.contains(where: { $0.groupID == group })
                else { return }
                if item.recalled == true { _ = try await persistRecall(item.id); continue }
                if try await historyPersistence.containsMessage(remoteID:item.id,sdkAppID:chatHistorySDKAppID,ownerUserID:owner) { continue }
                guard epoch == accountAuthenticationGeneration else { return }
                let row = try await accountAuth.groupRecord(item,owner:owner)
                guard epoch == accountAuthenticationGeneration, groups.contains(where: { $0.groupID == group }),
                      !chatState.messages.contains(where: { $0.remoteID == item.id }) else { continue }
                chatState.mergeMessages([row])
                enqueueHistoryUpsert(row)
            }
            guard epoch == accountAuthenticationGeneration else { return }
            if earlier || !nativeGroupLoaded.contains(group) {
                nativeGroupBefore[group] = page.more ? page.next_cursor : nil
                nativeGroupLoaded.insert(group)
            }
            if earlier { visibleGroupMessageLimitByID[group,default:messagePageSize] += page.messages.count }
            else { markChatReadIfVisible(peer: "", group: group) }
            objectWillChange.send()
        } catch {
            if epoch == accountAuthenticationGeneration { showTransientError("群历史同步失败，可重新进入重试") }
        }
    }

    func sendGroupAttachment(_ url: URL, group: String) async {
        guard nativeChat, selectedGroupID == group, connectionState == .connected else { return }
        let epoch = accountAuthenticationGeneration
        let access = url.startAccessingSecurityScopedResource()
        defer { if access { url.stopAccessingSecurityScopedResource() } }
        let image = ["jpg","jpeg","png","webp","gif"].contains(url.pathExtension.lowercased())
        let payload: ConversationPayload = image ?
            .image(.init(fileURL:url,width:nil,height:nil,sizeBytes:nil),nil,false) :
            .file(.init(fileURL:url,fileName:url.lastPathComponent,mimeType:"application/octet-stream",sizeBytes:nil),nil,false)
        do {
            _ = try await accountAuth.sendChat(id:UUID(),to:group,payload:payload,inGroup:true)
            guard epoch == accountAuthenticationGeneration else { return }
            await syncGroupPage(group,earlier:false)
        } catch { if epoch == accountAuthenticationGeneration { showTransientError("群附件未确认送达") } }
    }
}
