// 文件作用：展示 IM 会话列表和聊天页，处理消息气泡、输入草稿、媒体预览与语音转文字。
// 会话入口由 ChatNavigationHost 管理；详情页持有消息列表与输入栏的可见状态。
// 语音悬浮窗只覆盖屏幕，不改变聊天页的可用高度；转写成功后才向 IM 状态层发送文本。
// 消息来源为 RemoteIMAppState，滚动和历史视口由 ConversationTimeline 统一管理。
// 工具摘要只投影连续消息；折叠、详情和输出分页保留在列表父层，不修改消息或未读数据。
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

private struct RemoteIMImageRequest: Hashable, Sendable {
    let filePath: String
    let maximumPixelSize: Int
    let fileSize: Int
    let modificationMilliseconds: Int64

    init?(filePath: String?, maximumPixelSize: CGFloat) {
        guard let filePath,
              !filePath.isEmpty,
              maximumPixelSize.isFinite,
              maximumPixelSize > 0
        else { return nil }
        let fileURL = URL(fileURLWithPath: filePath).standardizedFileURL
        // 封面下载先以元数据公布目标路径，临时文件转正后仍用同一路径再次通知。
        // 文件轻量指纹能触发重新读取，同时阻止旧异步结果覆盖新文件。
        let values = try? fileURL.resourceValues(
            forKeys: [.fileSizeKey, .contentModificationDateKey]
        )
        self.filePath = fileURL.path
        self.maximumPixelSize = max(1, Int(maximumPixelSize.rounded(.up)))
        self.fileSize = values?.fileSize ?? -1
        self.modificationMilliseconds = values?.contentModificationDate.map {
            Int64(($0.timeIntervalSince1970 * 1_000).rounded())
        } ?? -1
    }
}

private final class RemoteIMDecodedImageBox: @unchecked Sendable {
    let image: UIImage
    let memoryCost: Int

    init(image: UIImage, memoryCost: Int) {
        self.image = image
        self.memoryCost = max(memoryCost, 1)
    }
}

private struct RemoteIMImageDecodeOutcome: @unchecked Sendable {
    let image: RemoteIMDecodedImageBox?
    let durationMilliseconds: Int
    let errorCode: Int32
}

private actor RemoteIMImageDecodeLimiter {
    private let limit: Int
    private var activeCount = 0
    private var waiters: [CheckedContinuation<Void, Never>] = []

    init(limit: Int) {
        self.limit = max(limit, 1)
    }

    func acquire() async {
        if activeCount < limit {
            activeCount += 1
            return
        }
        await withCheckedContinuation { continuation in
            waiters.append(continuation)
        }
    }

    func release() {
        if waiters.isEmpty {
            activeCount = max(activeCount - 1, 0)
        } else {
            waiters.removeFirst().resume()
        }
    }
}

private actor RemoteIMImagePipeline {
    static let shared = RemoteIMImagePipeline()

    private let cache = NSCache<NSString, RemoteIMDecodedImageBox>()
    // 一屏图片不能同时启动过多用户级工作，避免占满队列让界面失去响应。
    private let decodeLimiter = RemoteIMImageDecodeLimiter(limit: 2)
    private var requestsInFlight: [RemoteIMImageRequest: Task<RemoteIMImageDecodeOutcome, Never>] = [:]
    private var reportedFailures = Set<RemoteIMImageRequest>()
    private var reportedCacheHits = Set<RemoteIMImageRequest>()

    private init() {
        cache.name = "MaiChat.RemoteIMImagePipeline"
        cache.totalCostLimit = 32 * 1_024 * 1_024
    }

    /// 按目标尺寸查找或解码图片；重复请求合并为同一任务以避免滚动时重复解码。
    /// 成功结果进入内存缓存，失败仅影响当前图片气泡，不阻断消息列表布局。
    func image(for request: RemoteIMImageRequest) async -> RemoteIMDecodedImageBox? {
        let cacheKey = Self.cacheKey(for: request)
        if let cached = cache.object(forKey: cacheKey) {
            if reportedCacheHits.insert(request).inserted {
                Task { @MainActor in
                    AppDiagnosticLog.shared.record(
                        level: .debug,
                        category: "media-performance",
                        event: "image-cache-hit",
                        fields: [
                            "file": DiagnosticLogPrivacy.stableTag(request.filePath, prefix: "f"),
                            "target_pixels": String(request.maximumPixelSize),
                        ]
                    )
                }
            }
            return cached
        }
        if let existing = requestsInFlight[request] {
            return await existing.value.image
        }

        let limiter = decodeLimiter
        let task = Task.detached(priority: .userInitiated) {
            await limiter.acquire()
            let outcome = Self.decode(request)
            await limiter.release()
            return outcome
        }
        requestsInFlight[request] = task
        let outcome = await task.value
        requestsInFlight[request] = nil

        if let image = outcome.image {
            cache.setObject(image, forKey: cacheKey, cost: image.memoryCost)
        }
        let shouldReportFailure = outcome.image == nil && reportedFailures.insert(request).inserted
        let shouldReportSlowDecode = outcome.image != nil && outcome.durationMilliseconds >= 50
        if shouldReportFailure || shouldReportSlowDecode {
            let event = outcome.image == nil ? "image-decode-failed" : "image-decode-slow"
            let level: DiagnosticLogLevel = outcome.image == nil ? .warning : .info
            Task { @MainActor in
                AppDiagnosticLog.shared.record(
                    level: level,
                    category: "media-performance",
                    event: event,
                    fields: [
                        "file": DiagnosticLogPrivacy.stableTag(request.filePath, prefix: "f"),
                        "target_pixels": String(request.maximumPixelSize),
                        "duration_ms": String(outcome.durationMilliseconds),
                        "ffmpeg_error": String(outcome.errorCode),
                    ]
                )
            }
        }
        return outcome.image
    }

    private static func cacheKey(for request: RemoteIMImageRequest) -> NSString {
        "\(request.filePath)#\(request.maximumPixelSize)#\(request.fileSize)#\(request.modificationMilliseconds)"
            as NSString
    }

    nonisolated private static func decode(
        _ request: RemoteIMImageRequest
    ) -> RemoteIMImageDecodeOutcome {
        let startedAt = ProcessInfo.processInfo.systemUptime
        let decoded = request.filePath.withCString { path in
            maiImageDecodeFile(path, Int32(request.maximumPixelSize),
                               Int32(request.maximumPixelSize))
        }
        guard let pixels = decoded.rgba, decoded.width > 0, decoded.height > 0,
              decoded.stride >= decoded.width * 4 else {
            return outcome(image: nil, startedAt: startedAt,
                           errorCode: decoded.error_code)
        }
        let byteCount = Int(decoded.stride) * Int(decoded.height)
        let bytes = Data(bytes: pixels, count: byteCount)
        let iccData = decoded.icc_profile.flatMap { profile -> Data? in
            guard decoded.icc_size > 0 else { return nil }
            return Data(bytes: profile, count: Int(decoded.icc_size))
        }
        maiImageDecodeFree(UnsafeMutableRawPointer(pixels))
        let imageURL = URL(fileURLWithPath: request.filePath)
        let imageSource = CGImageSourceCreateWithURL(imageURL as CFURL, nil)
        let previewOptions: [CFString: Any] = [
            kCGImageSourceCreateThumbnailFromImageAlways: true,
            kCGImageSourceThumbnailMaxPixelSize: 32,
        ]
        let sourceColorSpace = iccData.flatMap { CGColorSpace(iccData: $0 as CFData) }
            ?? imageSource.flatMap {
            CGImageSourceCreateThumbnailAtIndex($0, 0, previewOptions as CFDictionary)?.colorSpace
        }
        let displayColorSpace = sourceColorSpace?.model == .rgb
            ? sourceColorSpace! : CGColorSpaceCreateDeviceRGB()
        guard let provider = CGDataProvider(data: bytes as CFData),
              let cgImage = CGImage(
                  width: Int(decoded.width), height: Int(decoded.height),
                  bitsPerComponent: 8, bitsPerPixel: 32,
                  bytesPerRow: Int(decoded.stride), space: displayColorSpace,
                  bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue)
                      .union(.byteOrder32Big), provider: provider, decode: nil,
                  shouldInterpolate: true, intent: .defaultIntent
              ) else {
            return outcome(image: nil, startedAt: startedAt, errorCode: -1)
        }
        let box = RemoteIMDecodedImageBox(image: UIImage(cgImage: cgImage),
                                           memoryCost: byteCount)
        return outcome(image: box, startedAt: startedAt, errorCode: 0)
    }

    nonisolated private static func outcome(
        image: RemoteIMDecodedImageBox?,
        startedAt: TimeInterval,
        errorCode: Int32
    ) -> RemoteIMImageDecodeOutcome {
        let elapsed = max(ProcessInfo.processInfo.systemUptime - startedAt, 0)
        return RemoteIMImageDecodeOutcome(
            image: image,
            durationMilliseconds: Int((elapsed * 1_000).rounded()),
            errorCode: errorCode
        )
    }
}

private struct RemoteIMImageLoadKey: Hashable, Sendable {
    let filePath: String?
    let pixels: Int
    let revision: UInt64
}

// Reuse the same bounded decoder/cache from UIKit media viewers as chat images.
@MainActor
enum MaiPreviewImageLoader {
    static func image(at url: URL, maximumPixelSize: Int = 4096) async -> UIImage? {
        #if DEBUG && targetEnvironment(simulator)
        // 冷解码的界面回归必须观察等待中的真实画面；延迟宿主只存在于 DebugSupport。
        await AIImagePreviewUITestSupport.waitForFullImageIfRequested()
        #endif
        guard let request = try? await RemoteIMBackgroundWork.metadata({
            RemoteIMImageRequest(filePath: url.path,
                                 maximumPixelSize: CGFloat(maximumPixelSize))
        }), !Task.isCancelled else { return nil }
        let decoded = await RemoteIMImagePipeline.shared.image(for: request)
        return Task.isCancelled ? nil : decoded?.image
    }
}

@MainActor
private final class RemoteIMAsyncImageState: ObservableObject {
    @Published private(set) var image: UIImage?
    @Published private(set) var hasFinished = false
    @Published private(set) var loadedKey: RemoteIMImageLoadKey?
    private var activeRequest: RemoteIMImageRequest?
    private var generation: UInt64 = 0

    func load(_ key: RemoteIMImageLoadKey) async {
        generation &+= 1
        let generation = generation
        do {
            let request = try await RemoteIMBackgroundWork.metadata {
                RemoteIMImageRequest(filePath: key.filePath, maximumPixelSize: CGFloat(key.pixels))
            }
            guard !Task.isCancelled, self.generation == generation else { return }
            if activeRequest == request, image != nil || hasFinished { loadedKey = key; return }
            activeRequest = request
            image = nil
            hasFinished = false
            guard let request else { hasFinished = true; return }
            let result = await RemoteIMImagePipeline.shared.image(for: request)
            guard !Task.isCancelled, self.generation == generation else { return }
            image = result?.image
            loadedKey = key
            hasFinished = true
        } catch { }
    }
}

struct RemoteIMAsyncImage<Content: View, Placeholder: View>: View {
    let filePath: String?
    let maximumPointSize: CGSize
    let revision: UInt64
    @ViewBuilder let content: (UIImage) -> Content
    @ViewBuilder let placeholder: (_ hasFailed: Bool) -> Placeholder
    @Environment(\.displayScale) private var displayScale
    @StateObject private var state = RemoteIMAsyncImageState()

    init(filePath: String?, maximumPointSize: CGSize, revision: UInt64 = 0,
         @ViewBuilder content: @escaping (UIImage) -> Content,
         @ViewBuilder placeholder: @escaping (Bool) -> Placeholder) {
        self.filePath = filePath
        self.maximumPointSize = maximumPointSize
        self.revision = revision
        self.content = content
        self.placeholder = placeholder
    }

    var body: some View {
        let key = RemoteIMImageLoadKey(filePath: filePath,
            pixels: max(1, Int((max(maximumPointSize.width, maximumPointSize.height) * displayScale).rounded(.up))),
            revision: revision)
        return Group {
            if let image = state.image, state.loadedKey?.filePath == key.filePath, state.loadedKey?.revision == key.revision { content(image) }
            else { placeholder(state.hasFinished) }
        }
        .task(id: key) { await state.load(key) }
    }
}

@MainActor
private final class MaiGraphicsWeakView {
    weak var view: MaiGraphicsUIImageView?
    init(_ view: MaiGraphicsUIImageView) { self.view = view }
}

@MainActor
private enum MaiGraphicsViewRegistry {
    static var started = false
    static var views: [UInt64: MaiGraphicsWeakView] = [:]

    static func start() -> Bool {
        if started { return true }
        guard let resources = Bundle.main.resourcePath else { return false }
        let directory = resources + "/MaiAgentGraphics"
        guard FileManager.default.fileExists(atPath: directory + "/default.effect") else {
            return false
        }
        started = directory.withCString { effects in
            maiGraphicsPresenterStart("builtin:metal", effects,
                                      maiGraphicsPresentCallback, nil)
        }
        return started
    }
}

@MainActor
func maiGraphicsPresenterEnsureStarted() -> Bool {
    MaiGraphicsViewRegistry.start()
}

private func maiGraphicsPresentCallback(_ viewID: UInt64, _ success: Bool,
                                        _ userData: UnsafeMutableRawPointer?) {
    _ = userData
    DispatchQueue.main.async {
        MaiGraphicsViewRegistry.views[viewID]?.view?.presentationFinished(success)
    }
}

private func maiGraphicsRetainLayer(_ pointer: UnsafeMutableRawPointer?) {
    if let pointer { _ = Unmanaged<AnyObject>.fromOpaque(pointer).retain() }
}

private func maiGraphicsReleaseLayer(_ pointer: UnsafeMutableRawPointer?) {
    if let pointer { Unmanaged<AnyObject>.fromOpaque(pointer).release() }
}

@MainActor
private final class MaiGraphicsUIImageView: UIView {
    override class var layerClass: AnyClass { CAMetalLayer.self }

    var onFailure: (() -> Void)?
    private var imagePath = ""
    private var fillView = false
    private var viewID: UInt64 = 0
    private var lastSize: CGSize = .zero

    func showImage(_ path: String, fill: Bool) {
        guard imagePath != path || fillView != fill else { return }
        imagePath = path
        fillView = fill
        if viewID != 0 { submitImage() }
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        if window != nil { attach() }
        else { detach() }
    }

    override func layoutSubviews() {
        super.layoutSubviews()
        guard viewID != 0 else { attach(); return }
        let size = CGSize(width: max(1, bounds.width * contentScaleFactor),
                          height: max(1, bounds.height * contentScaleFactor))
        guard size != lastSize else { return }
        lastSize = size
        maiGraphicsPresenterResize(viewID, UInt32(size.width), UInt32(size.height))
    }

    func presentationFinished(_ success: Bool) {
        if !success { onFailure?() }
    }

    private func attach() {
        guard viewID == 0, window != nil, bounds.width > 0, bounds.height > 0,
              MaiGraphicsViewRegistry.start() else { return }
        lastSize = CGSize(width: max(1, bounds.width * contentScaleFactor),
                          height: max(1, bounds.height * contentScaleFactor))
        viewID = maiGraphicsPresenterAttach(
            Unmanaged.passUnretained(layer).toOpaque(), UInt32(lastSize.width),
            UInt32(lastSize.height), maiGraphicsRetainLayer, maiGraphicsReleaseLayer
        )
        guard viewID != 0 else { onFailure?(); return }
        MaiGraphicsViewRegistry.views[viewID] = MaiGraphicsWeakView(self)
        submitImage()
    }

    private func submitImage() {
        guard viewID != 0, !imagePath.isEmpty else { return }
        if !imagePath.withCString({ maiGraphicsPresenterShowImage(viewID, $0, fillView) }) {
            onFailure?()
        }
    }

    private func detach() {
        guard viewID != 0 else { return }
        MaiGraphicsViewRegistry.views.removeValue(forKey: viewID)
        maiGraphicsPresenterDetach(viewID)
        viewID = 0
    }
}

struct MaiGraphicsImageSurface: UIViewRepresentable {
    let filePath: String
    let fillView: Bool
    let onFailure: () -> Void

    init(filePath: String, fillView: Bool = false, onFailure: @escaping () -> Void) {
        self.filePath = filePath
        self.fillView = fillView
        self.onFailure = onFailure
    }

    func makeUIView(context _: Context) -> UIView {
        let view = MaiGraphicsUIImageView()
        view.onFailure = onFailure
        view.showImage(filePath, fill: fillView)
        return view
    }

    func updateUIView(_ uiView: UIView, context _: Context) {
        guard let view = uiView as? MaiGraphicsUIImageView else { return }
        view.onFailure = onFailure
        view.showImage(filePath, fill: fillView)
    }
}

// 页面、原生输入框及 Markdown 共用动态颜色，深色模式同时替换前景和底色。
enum RemoteIMStyle {
    static let pageBackground = AppAppearance.page
    static let panelBackground = AppAppearance.panel
    static let border = AppAppearance.border
    static let textPrimary = AppAppearance.text
    static let textSecondary = AppAppearance.secondary
    static let blue = AppAppearance.accent
    static let blueSoft = AppAppearance.color(AppTypographyTokens.blueSoftColor, AppTypographyTokens.blueSoftDarkColor)
    static let green = AppAppearance.success
    static let greenSoft = AppAppearance.color(AppTypographyTokens.greenSoftColor, AppTypographyTokens.greenSoftDarkColor)
    static let incomingBubbleBorder = AppAppearance.border
    static let incomingBubbleBackground = AppAppearance.color(AppTypographyTokens.incomingBubbleColor, AppTypographyTokens.incomingBubbleDarkColor)
    static let outgoingBubbleBackground = AppAppearance.color(AppTypographyTokens.outgoingBubbleColor, AppTypographyTokens.outgoingBubbleDarkColor)
    static let navMessages = AppAppearance.accent
    static let navMessagesSoft = blueSoft
    static let navAssistant = AppAppearance.accent
    static let navAssistantSoft = AppAppearance.color(AppTypographyTokens.purpleSoftColor, AppTypographyTokens.purpleSoftDarkColor)
    static let navContacts = AppAppearance.accent
    static let navContactsSoft = AppAppearance.color(AppTypographyTokens.contactSoftColor, AppTypographyTokens.contactSoftDarkColor)
    // 选中导航以中性明暗对比区分，不使用各页面独立品牌色。
    static let navProfile = AppAppearance.accent
    static let navProfileSoft = AppAppearance.color(AppTypographyTokens.profileSoftColor, AppTypographyTokens.profileSoftDarkColor)
}

private struct RemoteIMImageEncodingInput: @unchecked Sendable {
    let image: UIImage
}

struct StudioNotice: Identifiable {
    let id = UUID()
    let key: String
    let deliveredAt: Date
}

struct ChatView: View {
    @Binding var activeContact: RemoteIMContact?
    @Binding var activeGroup: RemoteIMGroup?
    var studioNotice: Binding<StudioNotice?> = .constant(nil)
    let showRemoteDesktop: () -> Void
    let showCreateGroup: () -> Void
    let showAddContact: () -> Void
    let showScanQRCode: () -> Void
    let bottomBar: AnyView
    @State private var searchTargetMessageID: UUID?
    @State private var isMessageActionsOpen = false
    @State private var activeStudio: StudioRecent?
    @State private var studioVisit = UUID()
    @State private var studioDelivery: Date?
    @StateObject private var landscapeArrival = ChatNavigationArrival()
    @EnvironmentObject private var appState: RemoteIMAppState

    var body: some View {
        GeometryReader { viewport in
            if viewport.size.width >= 700 && viewport.size.width > viewport.size.height {
                // 横屏把消息主界面固定在左边，选中的聊天在右边，避免来回推入/返回。
                HStack(spacing: 0) {
                    conversationRoot
                        .frame(width: min(max(viewport.size.width * 0.32, 280), 360))
                    Divider()
                    if let detail {
                        detail
                            .environmentObject(landscapeArrival)
                            .frame(maxWidth: .infinity, maxHeight: .infinity)
                            .onAppear { landscapeArrival.complete() }
                    } else {
                        VStack(spacing: 10) {
                            Image(systemName: "bubble.left.and.bubble.right")
                                .font(AppTypography.symbol(size: 32))
                            Text(activeContact == nil && activeGroup == nil
                                 ? "选择一个对话" : "正在加载消息")
                                .font(AppTypography.detail)
                        }
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                        .accessibilityIdentifier("im-landscape-placeholder")
                    }
                }
            } else {
                ChatNavigationHost(
                    root: AnyView(conversationRoot),
                    detail: detail,
                    selectionID: (canPresentGroup ? activeGroup.map { "group:\($0.groupID)" } : nil)
                        ?? (canPresentContact ? activeContact?.userID : activeStudio?.id),
                    onPop: {
                        activeStudio = nil
                        activeContact = nil
                        activeGroup = nil
                    }
                )
                // Keep the native host over the home area. UIKit still gives
                // its child pages the bottom safe inset; the tab background
                // and scrolling content can now reach the window's edge.
                .ignoresSafeArea(.container, edges: .bottom)
            }
        }
        // Keep the navigation canvas stable; only headers and composers use
        // translucent color. Message surfaces do not extend into safe areas.
        .background(AppAppearance.page, ignoresSafeAreaEdges: [.top, .bottom])
        .onChange(of: appState.groups.map(\.groupID)) { joinedGroupIDs in
            guard let activeGroup,
                  !joinedGroupIDs.contains(activeGroup.groupID) else { return }
            self.activeGroup = nil
        }
        .task(id: studioNotice.wrappedValue?.id) {
            guard let request = studioNotice.wrappedValue else { return }
            activeStudio = nil
            searchTargetMessageID = nil
            let inbox = appState.studioInbox
            #if DEBUG && targetEnvironment(simulator)
            if StudioContactUITest.enabled { StudioContactUITest.prepare(inbox) }
            #endif
            // On cold start the tap can precede both roster and mail. Wait for
            // the same authenticated history used by a manual tap, never a fallback.
            for _ in 0..<60 {
                guard !Task.isCancelled, studioNotice.wrappedValue?.id == request.id else { return }
                if let address = inbox.notificationAddress(request.key),
                   let item = inbox.recentItems.first(where: { $0.address == address }) {
                    studioVisit = request.id
                    studioDelivery = request.deliveredAt
                    activeStudio = item
                    studioNotice.wrappedValue = nil
                    return
                }
                do { try await Task.sleep(for: .milliseconds(250)) } catch { return }
            }
            if studioNotice.wrappedValue?.id == request.id { studioNotice.wrappedValue = nil }
        }
        .onChange(of: activeContact?.userID) { if $0 != nil { studioNotice.wrappedValue = nil; activeStudio = nil } }
        .onChange(of: activeGroup?.groupID) { if $0 != nil { studioNotice.wrappedValue = nil; activeStudio = nil } }
        .onChange(of: appState.chatState.ownerUserID) { _ in
            activeStudio = nil
            activeContact = nil
            activeGroup = nil
        }
    }

    private var conversationRoot: some View {
        ZStack(alignment: .topTrailing) {
            ConversationListView(
                    activeContact: $activeContact,
                    activeGroup: $activeGroup,
                    searchTargetMessageID: $searchTargetMessageID,
                    studio: appState.studioInbox,
                    openStudio: { item in
                        studioNotice.wrappedValue = nil
                        activeContact = nil
                        activeGroup = nil
                        studioDelivery = nil
                        studioVisit = UUID()
                        activeStudio = item
                    }
                )
                .safeAreaInset(edge: .top, spacing: 0) {
                    HeaderView(isActionsOpen: $isMessageActionsOpen, showRemoteDesktop: showRemoteDesktop)
                }
                .safeAreaInset(edge: .bottom, spacing: 0) {
                // 竖屏返回时页签随会话列表一同出现；横屏则留在左栏底部。
                bottomBar
                }

            if isMessageActionsOpen {
                Color.black.opacity(0.001)
                    .contentShape(Rectangle())
                    .ignoresSafeArea()
                    .onTapGesture { closeMessageActions() }
                    .accessibilityLabel("关闭消息菜单")

                MessageActionsPopover(
                    createGroup: {
                        closeMessageActions()
                        showCreateGroup()
                    },
                    addFriend: {
                        closeMessageActions()
                        showAddContact()
                    },
                    scanFriend: {
                        closeMessageActions()
                        showScanQRCode()
                    }
                )
                .padding(.top, 58)
                .padding(.trailing, 16)
                .transition(.opacity.combined(with: .scale(scale: 0.96, anchor: .topTrailing)))
                .zIndex(1)
            }
        }
        .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
        .environmentObject(appState)
    }

    private func closeMessageActions() {
        withAnimation(.easeOut(duration: 0.15)) {
            isMessageActionsOpen = false
        }
    }

    private var canPresentContact: Bool {
        guard let contact = activeContact else { return false }
        // 导航只跟随当前选择。历史队列即使一直没有返回，仍能进入、返回或换人。
        return RemoteIMPeerPolicy.isValidPeer(userID: contact.userID, ownerUserID: appState.chatState.ownerUserID)
    }

    private var canPresentGroup: Bool {
        guard let activeGroup else { return false }
        return appState.groups.contains(where: { $0.groupID == activeGroup.groupID })
    }

    private var detail: AnyView? {
        if let activeGroup, canPresentGroup {
            return AnyView(GroupChatDetailView(group: activeGroup, activeGroup: $activeGroup)
                .environmentObject(appState))
        }
        if !canPresentContact, let item = activeStudio {
            // The contact directory can change the same draft between visits.
            // Keep the controller cache but restore from the inbox on re-entry.
            return AnyView(StudioRecentDetail(inbox: appState.studioInbox, item: item, deliveredAt: studioDelivery) {
                if activeStudio?.id == item.id { activeStudio = nil }
            }.id(studioVisit).environmentObject(appState))
        }
        guard let activeContact, canPresentContact else { return nil }
        return AnyView(ChatDetailView(
            contact: activeContact,
            activeContact: $activeContact,
            searchTargetMessageID: searchTargetMessageID,
            showRemoteDesktop: showRemoteDesktop
        ).id(activeContact.userID).environmentObject(appState))
    }
}


struct RemoteIMContactAvatar: View {
    let contact: RemoteIMContact
    let isSelected: Bool
    let presenceStatus: RemoteIMPresenceStatus
    let size: CGFloat

    var body: some View {
        RemoteIMUserAvatar(
            profile: RemoteIMUserProfile(
                userID: contact.userID,
                displayName: contact.displayName,
                avatarURL: contact.avatarURL
            ),
            outgoing: true,
            size: size,
            presenceStatus: presenceStatus,
            selected: isSelected
        )
    }
}

private struct RemoteIMUserAvatar: View {
    @ObservedObject private var avatarImages = RemoteIMAvatarImageStore.shared
    let profile: RemoteIMUserProfile
    let outgoing: Bool
    let size: CGFloat
    var presenceStatus: RemoteIMPresenceStatus = .unknown
    var selected = false

    var body: some View {
        ZStack(alignment: .bottomTrailing) {
            avatarContent
                .frame(width: size, height: size)
                .clipShape(RoundedRectangle(cornerRadius: size >= 40 ? 10 : 8, style: .continuous))
                .overlay(
                    RoundedRectangle(
                        cornerRadius: size >= 40 ? 10 : 8,
                        style: .continuous
                    )
                    .stroke(
                        presenceStatus.isOnline
                            ? AppAppearance.accent
                            : Color.clear,
                        lineWidth: presenceStatus.isOnline ? 2 : 0
                    )
                )
                .overlay(
                    RoundedRectangle(cornerRadius: size >= 40 ? 10 : 8, style: .continuous)
                        .stroke(selected ? AppAppearance.accent : Color.clear, lineWidth: selected ? 1 : 0)
                )

            if presenceStatus.isOnline {
                Circle()
                    .fill(AppAppearance.accent)
                    .frame(width: 11, height: 11)
                    .overlay(Circle().stroke(Color.white, lineWidth: 2))
                    .offset(x: 2, y: 2)
            }
        }
        .accessibilityLabel("\(profile.displayName) 的头像")
    }

    @ViewBuilder
    private var avatarContent: some View {
        if let avatarURL = profile.avatarURL,
           let image = avatarImages.image(for: avatarURL)
        {
            Image(uiImage: image).resizable().scaledToFill()
        } else {
            monogram
        }
    }

    private var monogram: some View {
        let hash = profile.userID.utf8.reduce(UInt32(2166136261)) {
            ($0 ^ UInt32($1)) &* 16777619
        }
        return Image(uiImage: Self.defaultAvatar(index: Int(hash % 26)))
            .resizable()
            .scaledToFill()
    }

    private static let avatarCache = NSCache<NSNumber, UIImage>()

    private static func defaultAvatar(index: Int) -> UIImage {
        let key = NSNumber(value: index)
        if let cached = avatarCache.object(forKey: key) { return cached }
        guard let image = UIImage(named: "DefaultAvatarChibiAtlas")?.cgImage else {
            return UIImage(systemName: "person.crop.square") ?? UIImage()
        }
        let tile = image.width / 6
        let region = CGRect(x: (index % 6) * tile, y: (index / 6) * tile,
                            width: tile, height: tile)
        guard let cropped = image.cropping(to: region) else { return UIImage() }
        let avatar = UIImage(cgImage: cropped)
        avatarCache.setObject(avatar, forKey: key)
        return avatar
    }
}

@MainActor
final class RemoteIMAvatarImageStore: ObservableObject {
    static let shared = RemoteIMAvatarImageStore()

    @Published private(set) var revision = 0
    private let images = NSCache<NSString, UIImage>()
    private var loading = Set<String>()
    private var failed = Set<String>()

    private init() {
        images.totalCostLimit = 48 * 1024 * 1024
    }

    func image(for rawURL: String) -> UIImage? {
        let value = rawURL.trimmingCharacters(in: .whitespacesAndNewlines)
        if let image = images.object(forKey: value as NSString) { return image }
        prefetch([value])
        return nil
    }

    func beginConnection() {
        failed.removeAll()
    }

    func prefetch(_ urls: [String]) {
        for rawURL in Set(urls) {
            let value = rawURL.trimmingCharacters(in: .whitespacesAndNewlines)
            guard let url = URL(string: value),
                  ["https", "http"].contains(url.scheme?.lowercased() ?? ""),
                  images.object(forKey: value as NSString) == nil,
                  !loading.contains(value), !failed.contains(value) else { continue }
            loading.insert(value)
            Task {
                defer { loading.remove(value) }
                do {
                    let response = try await MaiChatHttpClient.request(
                        url: url, method: "GET", maximumResponseBytes: 4 * 1024 * 1024,
                        followSafeGetRedirects: true
                    )
                    let data = response.body
                    guard (200..<300).contains(response.statusCode),
                          data.count <= 4 * 1024 * 1024,
                          let image = Self.thumbnail(from: data) else {
                        failed.insert(value)
                        return
                    }
                    images.setObject(image, forKey: value as NSString, cost: 320 * 320 * 4)
                    revision &+= 1
                } catch {
                    failed.insert(value)
                }
            }
        }
    }

    func store(_ data: Data, for url: String) {
        guard let image = Self.thumbnail(from: data) else { return }
        images.setObject(image, forKey: url as NSString, cost: 320 * 320 * 4)
        failed.remove(url)
        revision &+= 1
    }

    private static func thumbnail(from data: Data) -> UIImage? {
        guard let source = CGImageSourceCreateWithData(data as CFData, nil),
              let image = CGImageSourceCreateThumbnailAtIndex(source, 0, [
                kCGImageSourceCreateThumbnailFromImageAlways: true,
                kCGImageSourceCreateThumbnailWithTransform: true,
                kCGImageSourceThumbnailMaxPixelSize: 320,
              ] as CFDictionary) else { return nil }
        return UIImage(cgImage: image)
    }
}

struct RemoteIMPresenceBadge: View {
    let status: RemoteIMPresenceStatus

    var body: some View {
        switch status {
        case .online:
            Text("在线")
                .font(AppTypography.metadata.weight(.semibold))
                .foregroundStyle(AppAppearance.accent)
                .padding(.horizontal, 7)
                .padding(.vertical, 3)
                .background(AppAppearance.accentSoft, in: Capsule())
        case .offline:
            Text("离线")
                .font(AppTypography.metadata.weight(.semibold))
                .foregroundStyle(RemoteIMStyle.textSecondary)
                .padding(.horizontal, 7)
                .padding(.vertical, 3)
                .background(AppAppearance.tableAlternate, in: Capsule())
        case .unknown:
            EmptyView()
        }
    }
}

private struct HeaderView: View {
    @Binding var isActionsOpen: Bool
    let showRemoteDesktop: () -> Void
    @EnvironmentObject private var appState: RemoteIMAppState

    var body: some View {
        // 列表只保留右侧操作；顶栏仍与聊天页共用高度，保证返回时分隔线同高。
        HStack(spacing: 14) {
            Spacer(minLength: 0)
            RemoteComputerButton(session: appState.remoteDesktop, contact: nil, showRemoteDesktop: showRemoteDesktop)
            Button {
                withAnimation(.easeOut(duration: 0.15)) {
                    isActionsOpen.toggle()
                }
            } label: {
                Image(systemName: "plus")
                    .font(AppTypography.symbol(size: 20, weight: .medium))
                    .foregroundStyle(AppNavigationIconStyle.gradient)
                    .frame(width: 44, height: 44)
                    .contentShape(Rectangle())
            }
            .buttonStyle(.plain)
            .accessibilityLabel("消息更多操作")
            .accessibilityValue(isActionsOpen ? "已展开" : "已收起")
            .accessibilityIdentifier("im-message-actions")
        }
        .padding(.horizontal, 16)
        .frame(height: RemoteIMBarMetrics.headerHeight)
        .remoteIMBarGeometryProbe("im-list-header-frame")
        .remoteIMBarBackground(edges: .top, opacity: RemoteIMStyle.conversationBarOpacity)
        .overlay(alignment: .bottom) {
            RemoteIMBarSeparator()
        }
    }
}

private struct MessageActionsPopover: View {
    let createGroup: () -> Void
    let addFriend: () -> Void
    let scanFriend: () -> Void
    private let background = AppAppearance.panel

    var body: some View {
        VStack(spacing: 0) {
            row("发起群聊", symbol: "bubble.left.and.bubble.right", action: createGroup)
                .accessibilityIdentifier("im-create-group-menu-item")
            Rectangle()
                .fill(AppAppearance.border.opacity(0.6))
                .frame(height: 0.5)
                .padding(.leading, 47)
            row("添加朋友", symbol: "person.badge.plus", action: addFriend)
                .accessibilityIdentifier("im-add-friend-menu-item")
            Rectangle()
                .fill(AppAppearance.border.opacity(0.6))
                .frame(height: 0.5)
                .padding(.leading, 47)
            row("扫一扫", symbol: "qrcode.viewfinder", action: scanFriend)
                .accessibilityIdentifier("im-scan-friend-menu-item")
        }
        .frame(width: 212)
        .background(background, in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(8)))
        .overlay(alignment: .topTrailing) {
            MessageMenuArrow()
                .fill(background)
                .frame(width: 14, height: 8)
                .offset(x: -20, y: -7)
        }
        .overlay(RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(8)).strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth).allowsHitTesting(false))
        .shadow(color: AppAppearance.popupShadow, radius: 12, y: 4)
        .accessibilityIdentifier("im-message-actions-popover")
    }

    private func row(_ title: String, symbol: String, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            HStack(spacing: 12) {
                Image(systemName: symbol)
                    .font(AppTypography.symbol(size: 18, weight: .medium))
                    .frame(width: 23)
                Text(title)
                    .font(AppTypography.detail)
                Spacer(minLength: 0)
            }
            .foregroundStyle(AppAppearance.text)
            .padding(.horizontal, 15)
            .frame(height: 44)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
    }
}

private struct MessageMenuArrow: Shape {
    func path(in rect: CGRect) -> Path {
        Path { path in
            path.move(to: CGPoint(x: rect.minX, y: rect.maxY))
            path.addLine(to: CGPoint(x: rect.midX, y: rect.minY))
            path.addLine(to: CGPoint(x: rect.maxX, y: rect.maxY))
            path.closeSubpath()
        }
    }
}

struct GroupCreationView: View {
    let friends: [RemoteIMContact]
    let recoveryGroup: RemoteIMGroup?
    let refreshFriends: () async -> Void
    let create: (String, [String]) async -> Bool
    let addFriend: () -> Void
    let openRecoveredGroup: () -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var groupName = ""
    @State private var selectedMemberIDs = Set<String>()
    @State private var isCreating = false
    @State private var creationError: String?

    private var availableFriends: [RemoteIMContact] {
        friends.sorted {
            $0.displayName.localizedStandardCompare($1.displayName) == .orderedAscending
        }
    }

    private var canCreate: Bool {
        !groupName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty &&
        !selectedMemberIDs.isEmpty && !isCreating && recoveryGroup == nil
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                ScrollView {
                    VStack(alignment: .leading, spacing: 22) {
                        VStack(alignment: .leading, spacing: 9) {
                            Text("群聊名称")
                                .font(AppTypography.detail.weight(.semibold))
                                .foregroundStyle(RemoteIMStyle.textPrimary)
                            TextField("给群聊起个名字", text: $groupName)
                                .textInputAutocapitalization(.never)
                                .autocorrectionDisabled()
                                .padding(.horizontal, 14)
                                .frame(height: 48)
                                .background(RemoteIMStyle.panelBackground,
                                            in: RoundedRectangle(cornerRadius: 11))
                                .overlay {
                                    RoundedRectangle(cornerRadius: 11)
                                        .stroke(RemoteIMStyle.border, lineWidth: 1)
                                }
                                .accessibilityIdentifier("im-group-name")
                                .onChange(of: groupName) { value in
                                    if value.count > 30 { groupName = String(value.prefix(30)) }
                                }
                            Text("最多 30 个字")
                                .font(AppTypography.metadata)
                                .foregroundStyle(RemoteIMStyle.textSecondary)
                        }

                        VStack(alignment: .leading, spacing: 11) {
                            HStack {
                                Text("邀请好友")
                                    .font(AppTypography.detail.weight(.semibold))
                                    .foregroundStyle(RemoteIMStyle.textPrimary)
                                Spacer()
                                Text("已选 \(selectedMemberIDs.count) 人")
                                    .font(AppTypography.detail)
                                    .foregroundStyle(RemoteIMStyle.textSecondary)
                            }

                            if availableFriends.isEmpty {
                                VStack(alignment: .leading, spacing: 12) {
                                    Text("还没有可以邀请的好友")
                                        .font(AppTypography.detail)
                                        .foregroundStyle(RemoteIMStyle.textSecondary)
                                    Button("添加朋友", action: addFriend)
                                        .font(AppTypography.detail.weight(.semibold))
                                        .accessibilityIdentifier("im-group-add-friend")
                                }
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .padding(18)
                                .background(RemoteIMStyle.panelBackground,
                                            in: RoundedRectangle(cornerRadius: 12))
                            } else {
                                VStack(spacing: 0) {
                                    ForEach(availableFriends) { friend in
                                        Button {
                                            if selectedMemberIDs.contains(friend.userID) {
                                                selectedMemberIDs.remove(friend.userID)
                                            } else if selectedMemberIDs.count < 19 {
                                                selectedMemberIDs.insert(friend.userID)
                                            } else {
                                                creationError = "最多邀请 19 位好友"
                                                return
                                            }
                                            creationError = nil
                                        } label: {
                                            HStack(spacing: 12) {
                                                RemoteIMContactAvatar(
                                                    contact: friend, isSelected: false,
                                                    presenceStatus: .unknown, size: 38)
                                                Text(friend.displayName)
                                                    .font(AppTypography.detail.weight(.medium))
                                                    .foregroundStyle(RemoteIMStyle.textPrimary)
                                                    .lineLimit(1)
                                                Spacer()
                                                Image(systemName: selectedMemberIDs.contains(friend.userID)
                                                      ? "checkmark.circle.fill" : "circle")
                                                    .font(AppTypography.markdownHeading(1))
                                                    .foregroundStyle(selectedMemberIDs.contains(friend.userID)
                                                                     ? AppAppearance.accent
                                                                     : RemoteIMStyle.textSecondary)
                                            }
                                            .frame(height: 58)
                                            .padding(.horizontal, 14)
                                            .contentShape(Rectangle())
                                        }
                                        .buttonStyle(.plain)
                                        .accessibilityIdentifier("im-group-member-\(friend.userID)")
                                        if friend.id != availableFriends.last?.id {
                                            Divider().padding(.leading, 64)
                                        }
                                    }
                                }
                                .background(RemoteIMStyle.panelBackground,
                                            in: RoundedRectangle(cornerRadius: 12))
                            }
                            Text("最多邀请 19 位好友，含你共 20 人")
                                .font(AppTypography.metadata)
                                .foregroundStyle(RemoteIMStyle.textSecondary)
                        }
                    }
                    .padding(20)
                }

                if recoveryGroup != nil {
                    VStack(alignment: .leading, spacing: 8) {
                        Text("群聊已创建，成员通知尚未送达")
                            .font(AppTypography.detail.weight(.semibold))
                        Text("请打开已创建的群聊发送一条消息。重复创建会产生另一个群聊。")
                            .font(AppTypography.detail)
                        Button("打开已创建群聊", action: openRecoveredGroup)
                            .font(AppTypography.detail.weight(.semibold))
                            .accessibilityIdentifier("im-group-open-recovered")
                    }
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(14)
                    .background(AppAppearance.accentSoft,
                                in: RoundedRectangle(cornerRadius: 12))
                    .padding(.horizontal, 20)
                    .padding(.top, 8)
                } else if let creationError {
                    Text(creationError)
                        .font(AppTypography.detail)
                        .foregroundStyle(AppAppearance.danger)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .padding(.horizontal, 20)
                        .padding(.top, 8)
                }
                Button(action: createGroup) {
                    HStack(spacing: 8) {
                        if isCreating { ProgressView().tint(AppAppearance.onAccent) }
                        Text(isCreating ? "创建中" : "创建群聊")
                    }
                    .font(AppTypography.body.weight(.semibold))
                    .foregroundStyle(AppAppearance.onAccent)
                    .frame(maxWidth: .infinity)
                    .frame(height: 48)
                    .background(canCreate ? AppAppearance.accent : RemoteIMStyle.textSecondary,
                                in: RoundedRectangle(cornerRadius: 12))
                }
                .disabled(!canCreate)
                .accessibilityIdentifier("im-group-create")
                .padding(20)
            }
            .background(RemoteIMStyle.pageBackground.ignoresSafeArea())
            .appNavigationTitle("发起群聊")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    Button("取消") { dismiss() }
                }
            }
            .task { await refreshFriends() }
        }
    }

    private func createGroup() {
        guard canCreate else { return }
        isCreating = true
        creationError = nil
        let name = groupName.trimmingCharacters(in: .whitespacesAndNewlines)
        let members = selectedMemberIDs.sorted()
        Task {
            let created = await create(name, members)
            isCreating = false
            if created { dismiss() }
            else { creationError = "创建失败，请检查连接后重试" }
        }
    }
}

private enum ConversationListItem: Identifiable {
    case contact(RemoteIMContact)
    case group(RemoteIMGroup)
    case studio(StudioRecent)

    var room: String? {
        switch self {
        case let .contact(contact): return "direct:" + contact.userID
        case let .group(group): return "group:" + group.groupID
        case .studio: return nil
        }
    }
    var id: String {
        switch self {
        case let .contact(contact): return "contact:\(contact.userID)"
        case let .group(group): return "group:\(group.groupID)"
        case let .studio(item): return item.id
        }
    }
}

private struct ConversationListView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Binding var activeContact: RemoteIMContact?
    @Binding var activeGroup: RemoteIMGroup?
    @Binding var searchTargetMessageID: UUID?
    @ObservedObject var studio: StudioInbox
    let openStudio: (StudioRecent) -> Void
    @State private var pendingClearHistoryContact: RemoteIMContact?
    @State private var pendingPreviewOpen: UUID?

    var body: some View {
        // 一次更新只排序一次，工具连续到达时不为同一组列表重复构造日期表。
        let conversations = sortedConversations
        ZStack {
            VStack(spacing: 0) {
                List {
                    Group {
                        if conversations.isEmpty {
                            EmptyConversationListView()
                                .padding(.top, 96)
                                .listRowInsets(EdgeInsets())
                                .listRowSeparator(.hidden)
                                .listRowBackground(RemoteIMStyle.panelBackground)
                        } else {
                            ForEach(conversations) { item in
                                switch item {
                                case let .contact(contact):
                                    conversationButton(contact).modifier(ChatPreferenceActions(room:"direct:"+contact.userID))
                                case let .group(group):
                                    groupConversationButton(group).modifier(ChatPreferenceActions(room:"group:"+group.groupID))
                                case let .studio(recent): studioButton(recent)
                                }
                            }
                        }
                    }
                    .listRowBackground(AppAppearance.panel)
                }
                .scrollContentBackground(.hidden)
                .background(AppAppearance.groupedPage)
                .listStyle(.plain)
                .scrollContentBackground(.hidden)
                .scrollDismissesKeyboard(.immediately)
                .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
            }
            .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])

            if let pendingClearHistoryContact {
                ClearHistoryDialog(
                    contact: pendingClearHistoryContact,
                    cancel: { self.pendingClearHistoryContact = nil },
                    clear: {
                        self.pendingClearHistoryContact = nil
                        Task {
                            _ = await appState.clearHistory(
                                with: pendingClearHistoryContact.userID
                            )
                        }
                    }
                )
                .transition(.opacity.combined(with: .scale(scale: 0.96)))
                .zIndex(10)
            }
        }
        .animation(.easeOut(duration: 0.18), value: pendingClearHistoryContact?.userID)
        .onDisappear { pendingPreviewOpen = nil }
    }

    @ViewBuilder
    private func conversationButton(_ contact: RemoteIMContact) -> some View {
        ConversationRow(
            contact: contact,
            latestMessage: appState.chatState.latestMessage(with: contact.userID),
            selected: contact.userID == appState.chatState.selectedPeerID,
            presenceStatus: appState.presenceStatus(for: contact),
            unreadCount: appState.unreadCount(for: contact.userID)
        )
        // 行内横拖松手仍在同一行时，plain Button 会触发打开；只接受真正的轻点，
        // 让列表滚动和侧滑操作继续由 List 处理，无障碍激活复用同一个打开动作。
        .contentShape(Rectangle())
        .onTapGesture { openConversation(contact) }
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { openConversation(contact) }
        .accessibilityIdentifier("im-conversation-\(contact.userID)")
        .listRowInsets(EdgeInsets())
        .listRowSeparator(.hidden)
        .listRowBackground(RemoteIMStyle.panelBackground)
        .swipeActions(edge: .trailing, allowsFullSwipe: false) {
            Button {
                pendingClearHistoryContact = contact
            } label: {
                Label("清空消息", systemImage: "eraser")
            }
            .tint(AppAppearance.danger)
        }
    }

    private func studioButton(_ item: StudioRecent) -> some View {
        Button {
            guard studio.displayDevices.contains(where: { $0.sameInstallation(item.device) }) else { return }
            pendingPreviewOpen = nil
            searchTargetMessageID = nil
            openStudio(item)
        } label: {
            HStack(spacing: 12) {
                StudioDeviceAvatar(platform: item.device.avatarPlatform, number: item.number)
                    .frame(width: 42, height: 42)
                ConversationLabels(title: item.title, date: item.date, unreadCount: item.unread) {
                    Text(verbatim: item.preview)
                }
            }
            .padding(.horizontal, 16)
            .frame(height: 72)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier("im-recent-" + item.id)
        .listRowInsets(EdgeInsets())
        .listRowSeparator(.hidden)
        .listRowBackground(RemoteIMStyle.panelBackground)
    }

    private func groupConversationButton(_ group: RemoteIMGroup) -> some View {
        GroupConversationRow(
            group: group,
            latestMessage: appState.chatState.latestMessage(inGroup: group.groupID),
            unreadCount: appState.unreadCountByGroupID[group.groupID] ?? 0
        )
        // 群聊与好友行采用相同轻点边界，横拖不会变成进入会话。
        .contentShape(Rectangle())
        .onTapGesture { openConversation(group) }
        .accessibilityElement(children: .combine)
        .accessibilityAddTraits(.isButton)
        .accessibilityAction { openConversation(group) }
        .accessibilityIdentifier("im-group-conversation-\(group.groupID)")
        .listRowInsets(EdgeInsets())
        .listRowSeparator(.hidden)
        .listRowBackground(RemoteIMStyle.panelBackground)
    }

    private func openConversation(_ contact: RemoteIMContact) {
        pendingPreviewOpen = nil
        guard appState.needsPreviewPage(with: contact.userID) else {
            presentConversation(contact)
            return
        }
        // Give the shared local read a head start before UIKit lays out the
        // push. A stalled read must not block navigation or reopen a stale peer.
        let request = UUID(), account = appState.remoteDiagnosticsIdentity
        let previous = activeContact?.userID, group = activeGroup?.groupID
        pendingPreviewOpen = request
        func presentIfCurrent() {
            guard pendingPreviewOpen == request, account == appState.remoteDiagnosticsIdentity,
                  activeContact?.userID == previous, activeGroup?.groupID == group,
                  let current = appState.chatState.contacts.first(where: { $0.userID == contact.userID }) else { return }
            pendingPreviewOpen = nil
            presentConversation(current)
        }
        Task { @MainActor in
            let deadline = Task { @MainActor in
                try await Task.sleep(for: .milliseconds(90))
                presentIfCurrent()
            }
            defer { deadline.cancel() }
            guard pendingPreviewOpen == request, account == appState.remoteDiagnosticsIdentity else { return }
            await appState.loadInitialMessages(with: contact.userID)
            presentIfCurrent()
        }
    }

    private func presentConversation(_ contact: RemoteIMContact) {
        searchTargetMessageID = nil
        appState.selectContact(contact)
        activeGroup = nil
        activeContact = contact
    }

    private func openConversation(_ group: RemoteIMGroup) {
        pendingPreviewOpen = nil
        searchTargetMessageID = nil
        activeContact = nil
        appState.selectGroup(groupID: group.groupID)
        activeGroup = group
    }

    private var sortedConversations: [ConversationListItem] {
        let recent = studio.recentItems
        let items = appState.chatState.contacts.map(ConversationListItem.contact)
            + appState.groups.map(ConversationListItem.group)
            + recent.map(ConversationListItem.studio)
        var dates: [String: Date] = [:]
        for item in recent { dates[item.id] = item.date }
        for contact in appState.chatState.contacts {
            dates["contact:\(contact.userID)"] =
                appState.chatState.latestMessage(with: contact.userID)?.createdAt ?? .distantPast
        }
        for group in appState.groups {
            dates["group:\(group.groupID)"] =
                appState.chatState.latestMessage(inGroup: group.groupID)?.createdAt ?? .distantPast
        }
        return items.sorted { left, right in
            let lp = appState.pinnedRooms.contains(left.room ?? "")
            let rp = appState.pinnedRooms.contains(right.room ?? "")
            if lp != rp { return lp }
            let leftDate = dates[left.id] ?? .distantPast
            let rightDate = dates[right.id] ?? .distantPast
            return leftDate == rightDate ? left.id < right.id : leftDate > rightDate
        }
    }

}

private struct ChatPreferenceActions: ViewModifier {
    @EnvironmentObject private var state: RemoteIMAppState
    let room: String
    @ViewBuilder func body(content: Content) -> some View {
        if state.nativeChat {
            content.swipeActions(edge:.leading,allowsFullSwipe:false) {
                Button(state.pinnedRooms.contains(room) ? "取消置顶" : "置顶") {
                    Task { await state.changePreference(room,pin:true) }
                }.tint(.blue)
                Button(state.mutedRooms.contains(room) ? "关闭免打扰" : "免打扰") {
                    Task { await state.changePreference(room,pin:false) }
                }.tint(.gray)
            }
            .accessibilityHint("右滑设置置顶和免打扰")
        } else { content }
    }
}

private struct GroupConversationRow: View {
    let group: RemoteIMGroup
    let latestMessage: RemoteIMMessage?
    let unreadCount: Int

    var body: some View {
        HStack(spacing: 12) {
            Image(systemName: "person.3.fill")
                .font(AppTypography.symbol(size: 19, weight: .medium))
                .foregroundStyle(AppAppearance.accent)
                .frame(width: 42, height: 42)
                .background(AppAppearance.accentSoft,
                            in: RoundedRectangle(cornerRadius: 11))
            VStack(alignment: .leading, spacing: 6) {
                HStack(spacing: 8) {
                    Text(group.name)
                        .font(ChatTypography.conversationTitle)
                        .foregroundStyle(RemoteIMStyle.textPrimary)
                        .lineLimit(1)
                    Text("\(group.memberCount)")
                        .font(ChatTypography.conversationPreview)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                    Spacer(minLength: 8)
                    if let latestMessage {
                        Text(RemoteIMTimestampTextPolicy.conversationListText(for: latestMessage.createdAt))
                            .font(ChatTypography.conversationTime)
                            .foregroundStyle(RemoteIMStyle.textSecondary)
                    }
                }
                HStack(spacing: 8) {
                    Text(latestMessage?.text ?? "暂无消息")
                        .font(ChatTypography.conversationPreview)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                        .lineLimit(1)
                    Spacer(minLength: 8)
                    if unreadCount > 0 { RemoteIMUnreadBadge(count: unreadCount) }
                }
            }
        }
        .padding(.horizontal, 16)
        .frame(height: 72)
        .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
    }
}

private struct GroupChatDetailView: View {
    @State private var selectingFile = false
    @State private var showingMembers = false
    let group: RemoteIMGroup
    @Binding var activeGroup: RemoteIMGroup?
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var draft = ""
    @State private var isSending = false
    @StateObject private var scrollIntent = MessageScrollIntent()
    @State private var historyActivation: UInt64 = 0
    @FocusState private var composerFocused: Bool

    private var messages: [RemoteIMMessage] {
        appState.groupMessages(groupID: group.groupID)
    }

    private var currentGroup: RemoteIMGroup {
        appState.groups.first(where: { $0.groupID == group.groupID }) ?? group
    }

    private var canSend: Bool {
        !isSending && appState.connectionState == .connected &&
        !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    var body: some View {
        let rows = messages
        let owner = appState.remoteDiagnosticsIdentity + "|group:" + group.groupID
        ConversationTimeline(
            items: rows, conversation: owner, accessibilityID: "im-group-timeline",
            intent: scrollIntent,
            history: ConversationHistoryPage(
                scope: owner + "|" + String(historyActivation), head: rows.first?.id.uuidString ?? "",
                hasEarlier: appState.hasEarlierGroupMessages(groupID: group.groupID),
                load: { await appState.loadEarlierGroupMessages(groupID: group.groupID) }),
            horizontalInset: 16, ownsKeyboard: { composerFocused }, dismissInput: { _ in composerFocused = false },
            anchorKeys: { [$0.id.uuidString] },
            header: {
                if rows.isEmpty {
                    Text("群聊已创建，发条消息开始聊天吧")
                        .font(AppTypography.detail)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                        .frame(maxWidth: .infinity)
                        .padding(.top, 88)
                }
            },
            row: { message in
                GroupChatMessageRow(message: message, senderName: appState.profile(for: message.fromUserID).displayName)
                    .contextMenu {
                        if appState.nativeChat, message.direction == .outgoing,
                           message.remoteID?.hasPrefix("mi_") == true, message.text != "消息已撤回" {
                            Button("撤回",role:.destructive) { Task { await appState.recallMessage(message) } }
                        }
                    }
            },
            footer: { EmptyView() },
            overlay: { _ in
                if scrollIntent.userBrowsedHistory && !rows.isEmpty {
                    ReturnToLatestButton(title: "回到最新群消息") { scrollIntent.requestLatest() }
                }
            }
        )
        .background(RemoteIMStyle.pageBackground, ignoresSafeAreaEdges: [])
        .safeAreaInset(edge: .top, spacing: 0) { header }
        .safeAreaInset(edge: .bottom, spacing: 0) { composer }
        .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
        .onAppear {
            if appState.selectedGroupID != group.groupID {
                appState.selectGroup(groupID: group.groupID)
            }
            appState.setGroupConversationVisible(groupID: group.groupID, visible: true)
        }
        .onDisappear {
            historyActivation &+= 1
            appState.setGroupConversationVisible(groupID: group.groupID, visible: false)
        }
    }

    private var header: some View {
        HStack(spacing: 10) {
            Button { activeGroup = nil } label: {
                Image(systemName: "chevron.left")
                    .font(AppTypography.symbol(size: 18, weight: .semibold))
                    .frame(width: 44, height: 44)
            }
            .buttonStyle(.plain)
            .foregroundStyle(AppNavigationIconStyle.gradient)
            .accessibilityLabel("返回会话列表")
            VStack(alignment: .leading, spacing: 2) {
                Text(currentGroup.name)
                    .font(AppTypography.heading.weight(.bold))
                    .lineLimit(1)
                Text("\(currentGroup.memberCount) 位成员")
                    .font(AppTypography.metadata)
                    .foregroundStyle(AppAppearance.secondary)
            }
            Spacer()
            if appState.nativeChat {
                Button { showingMembers = true } label: {
                    Image(systemName:"person.2").frame(width:44,height:44)
                }.accessibilityLabel("群管理")
                .sheet(isPresented:$showingMembers) {
                    NativeGroupMembers(group:group) { activeGroup = nil }
                }
            }
        }
        .foregroundStyle(AppAppearance.text)
        .padding(.horizontal, 10)
        .frame(height: 58)
        .remoteIMBarBackground(edges: .top, opacity: RemoteIMStyle.conversationBarOpacity)
        .overlay(alignment: .bottom) { RemoteIMBarSeparator() }
        .accessibilityIdentifier("im-group-header")
    }

    private var composer: some View {
        HStack(alignment: .bottom, spacing: 10) {
            if appState.nativeChat {
                Button { selectingFile = true } label: { Image(systemName:"paperclip").frame(width:40,height:44) }
                    .accessibilityLabel("发送群附件")
                    .fileImporter(isPresented:$selectingFile,allowedContentTypes:[.data]) { result in
                        guard case let .success(url) = result else { return }
                        Task { await appState.sendGroupAttachment(url,group:group.groupID) }
                    }
            }
            TextField("发送文字消息", text: $draft, axis: .vertical)
                .lineLimit(1...4)
                .font(AppTypography.body)
                .padding(.horizontal, 13)
                .padding(.vertical, 10)
                .background(AppAppearance.panel,
                            in: RoundedRectangle(cornerRadius: 12))
                .focused($composerFocused)
                .accessibilityIdentifier("im-group-draft")
                .onSubmit(send)
            Button(action: send) {
                if isSending { ProgressView().tint(AppAppearance.onAccent) }
                else {
                    Image(systemName: "arrow.up")
                        .font(AppTypography.symbol(size: 18, weight: .bold))
                        .foregroundStyle(AppAppearance.onAccent)
                }
            }
            .frame(width: 42, height: 42)
            .background(canSend ? AppAppearance.accent : RemoteIMStyle.textSecondary,
                        in: Circle())
            .buttonStyle(.plain)
            .disabled(!canSend)
            .accessibilityLabel("发送群消息")
            .accessibilityIdentifier("im-group-send")
        }
        .padding(.horizontal, 14)
        .padding(.vertical, 10)
        .foregroundStyle(AppAppearance.text)
        .remoteIMBarBackground(edges: .bottom, opacity: RemoteIMStyle.conversationBarOpacity)
        .overlay(alignment: .top) { RemoteIMBarSeparator() }
    }

    private func send() {
        guard canSend else { return }
        let text = draft.trimmingCharacters(in: .whitespacesAndNewlines)
        isSending = true
        Task {
            let sent = await appState.sendGroupText(text, to: group.groupID)
            isSending = false
            if sent, draft.trimmingCharacters(in: .whitespacesAndNewlines) == text {
                draft = ""
                scrollIntent.requestLatest()
            }
        }
    }
}

// Group and private timelines project the same verified attachment types.
private func applyIMMedia(_ message: RemoteIMMessage,to value: inout ConversationMessagePresentation) {
        if let media = message.videoAttachment {
            value.content = .media(.init(kind: .video, state: .ready, path: media.localPath,
                bytes: media.sizeBytes, width: media.width, height: media.height,
                durationSeconds: media.durationSeconds, coverPath: media.coverPath, captionAbove: message.captionAbove))
        } else if let media = message.imageAttachment {
            value.content = .media(.init(kind: .image, state: .ready, path: media.localFilePath,
                bytes: media.sizeBytes.map(Int64.init), width: media.width, height: media.height, captionAbove: message.captionAbove))
        } else if let media = message.fileAttachment {
            value.content = .media(.init(kind: .file, state: .ready, path: media.localFilePath, name: media.fileName,
                mimeType: media.mimeType, bytes: media.sizeBytes.map(Int64.init), captionAbove: message.captionAbove))
        } else if let media = message.voiceAttachment {
            value.content = .media(.init(kind: .audio, state: .ready, path: media.localFilePath,
                durationSeconds: media.durationSeconds, captionAbove: message.captionAbove))
        }
}

private struct GroupChatMessageRow: View {
    @State private var preview: URL?
    let message: RemoteIMMessage
    let senderName: String

    var body: some View {
        // 群聊沿用纯文本选择、成员名与发送状态。气泡边距和正文由通用渲染器排版。
        let outgoing = message.direction == .outgoing
        let value = groupPresentation(outgoing)
        return groupBody(value,outgoing)
    }
    private func groupPresentation(_ outgoing: Bool) -> ConversationMessagePresentation {
        var value = ConversationMessagePresentation(
            id: message.id.uuidString, messageID: message.remoteID ?? message.id.uuidString,
            outgoing: outgoing, text: message.text, originalText: message.text,
            timestamp: RemoteIMTimestampTextPolicy.displayText(for: message.createdAt))
        applyIMMedia(message,to:&value)
        return value
    }
    private func groupBody(_ value:ConversationMessagePresentation,_ outgoing:Bool) -> some View {
        VStack(alignment: outgoing ? .trailing : .leading, spacing: 5) {
            if !outgoing {
                Text(senderName)
                    .font(AppTypography.metadata.weight(.medium))
                    .foregroundStyle(RemoteIMStyle.textSecondary)
                    .lineLimit(1)
                    .padding(.leading, MessageBubbleMetrics.textHorizontalInset)
            }
            ConversationMessageView(value: value,
                actions: ConversationMessageActions(bindingID: value.id, isCurrent: { true },
                    mediaOwnerID:"group/" + (message.groupID ?? ""),
                    previewImage: { _,_,_,_ in if let path=message.imageAttachment?.localFilePath { preview=URL(fileURLWithPath:path) } },
                    previewVideo: { if let path=message.videoAttachment?.localPath { preview=URL(fileURLWithPath:path) } },
                    previewFile: { if let path=message.fileAttachment?.localFilePath { preview=URL(fileURLWithPath:path) } }),
                toolState: .constant(.init()), literalText: true)
                .quickLookPreview($preview)
            if message.status == .pending || message.status == .failed {
                Text(message.status == .pending ? "发送中" : "发送失败")
                    .font(AppTypography.metadata)
                    .foregroundStyle(message.status == .pending ? RemoteIMStyle.textSecondary : AppAppearance.danger)
            }
        }
        .accessibilityElement(children: .combine)
        .accessibilityIdentifier("im-group-message-\(message.id.uuidString)")
    }
}

private struct ClearHistoryDialog: View {
    let contact: RemoteIMContact
    let cancel: () -> Void
    let clear: () -> Void

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: cancel)

            VStack(alignment: .leading, spacing: 16) {
                Text("清空聊天记录？")
                    .font(AppTypography.title.weight(.bold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                Text("将清空与 \(contact.displayName) 的消息，但保留该好友。")
                    .font(AppTypography.detail)
                    .foregroundStyle(RemoteIMStyle.textSecondary)

                HStack(spacing: 12) {
                    dialogButton(title: "取消", color: RemoteIMStyle.textPrimary, action: cancel)
                    dialogButton(title: "清空", color: AppAppearance.danger, action: clear)
                }
            }
            .padding(20)
            .frame(maxWidth: 360)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
            )
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .accessibilityElement(children: .contain)
        .accessibilityAction(.escape, cancel)
    }

    private func dialogButton(
        title: String,
        color: Color,
        action: @escaping () -> Void
    ) -> some View {
        Button(title, action: action)
            .buttonStyle(.plain)
            .font(AppTypography.body.weight(.semibold))
            .foregroundStyle(color)
            .frame(maxWidth: .infinity)
            .frame(height: 46)
            .background(
                RemoteIMStyle.pageBackground,
                in: RoundedRectangle(cornerRadius: 12, style: .continuous)
            )
    }
}

private struct ConversationPreviewText: View {
    let message: RemoteIMMessage?
    @State private var preparedText: String?
    @State private var preparedSource: String?
    private var fallback: String {
        guard let message else { return "暂无消息" }
        return String(message.text.prefix(160)).replacingOccurrences(of: "\n", with: " ")
    }
    var body: some View {
        Text(preparedSource == message?.text ? (preparedText ?? fallback) : fallback)
            .task(id: message?.text) {
                let message = message
                do {
                let result = try await RemoteIMBackgroundWork.parse { MarkdownConversationPreview.text(for: message) }
                guard !Task.isCancelled else { return }
                    preparedSource = message?.text
                    preparedText = result
                } catch { }
            }
    }
}

private struct ConversationRow: View {
    let contact: RemoteIMContact
    let latestMessage: RemoteIMMessage?
    let selected: Bool
    let presenceStatus: RemoteIMPresenceStatus
    let unreadCount: Int

    var body: some View {
        HStack(spacing: 12) {
            RemoteIMContactAvatar(
                contact: contact,
                isSelected: selected,
                presenceStatus: presenceStatus,
                size: 42
            )

            ConversationLabels(title: contact.displayName, date: latestMessage?.createdAt, unreadCount: unreadCount) {
                ConversationPreviewText(message: latestMessage)
            }
        }
        .padding(.horizontal, 16)
        .frame(height: 72)
        .contentShape(Rectangle())
    }
}

// Friend and workstation rows use the same typography, time and badge.
private struct ConversationLabels<Preview: View>: View {
    let title: String
    let date: Date?
    let unreadCount: Int
    @ViewBuilder let preview: Preview

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 8) {
                Text(verbatim: title)
                    .font(ChatTypography.conversationTitle)
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .lineLimit(1)
                    .truncationMode(.middle)
                Spacer(minLength: 8)
                if let date {
                    Text(RemoteIMTimestampTextPolicy.conversationListText(for: date))
                        .font(ChatTypography.conversationTime)
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                }
            }

            HStack(spacing: 8) {
                preview
                    .font(ChatTypography.conversationPreview)
                    .foregroundStyle(RemoteIMStyle.textSecondary)
                    .lineLimit(1)
                    .truncationMode(.tail)
                Spacer(minLength: 8)
                if unreadCount > 0 {
                    RemoteIMUnreadBadge(count: unreadCount)
                }
            }
        }
    }
}

struct RemoteIMUnreadBadge: View {
    let count: Int

    var body: some View {
        if count > 0 {
            Text(count > 99 ? "99+" : String(count))
                .font(AppTypography.metadata.weight(.bold))
                .foregroundStyle(AppAppearance.onAccent)
                .padding(.horizontal, 5)
                .frame(minWidth: 18, minHeight: 18)
                .background(AppAppearance.danger, in: Capsule())
                .accessibilityLabel("\(count) 条未读消息")
        }
    }
}

private struct EmptyConversationListView: View {
    var body: some View {
        VStack(spacing: 12) {
            Image(systemName: "bubble.left")
                .font(AppTypography.symbol(size: 28))
                .foregroundStyle(AppAppearance.secondary)
            Text("暂无会话")
                .font(AppTypography.body.weight(.bold))
                .foregroundStyle(RemoteIMStyle.textPrimary)
            Text("到通讯录添加好友账号后即可开始聊天。")
                .font(AppTypography.detail)
                .foregroundStyle(RemoteIMStyle.textSecondary)
        }
        .frame(maxWidth: .infinity)
    }
}

private struct AudioPlayerReference: @unchecked Sendable { let value: AVAudioPlayer }

private final class NativeVoicePlayer: NSObject, AVAudioPlayerDelegate, @unchecked Sendable {
    private var player: AVAudioPlayer?
    private var currentID: String?
    private var completed: (@MainActor @Sendable (String) -> Void)?
    deinit {
        guard let player else { return }
        let reference = AudioPlayerReference(value: player)
        RemoteIMBackgroundWork.audioQueue.async { reference.value.delegate = nil; reference.value.stop() }
    }
    func play(url: URL, id: String, cancellation: RemoteIMBackgroundWork.Cancellation,
              completed: @escaping @MainActor @Sendable (String) -> Void) {
        RemoteIMBackgroundWork.audioQueue.async { [self] in
            stopNative()
            do {
                try cancellation.check()
                let session = AVAudioSession.sharedInstance()
                try session.setCategory(.playback, mode: .spokenAudio)
                try session.setActive(true)
                try cancellation.check()
                let next = try AVAudioPlayer(contentsOf: url)
                next.prepareToPlay()
                try cancellation.check()
                player = next; currentID = id; self.completed = completed
                next.delegate = self
                guard next.play() else { throw VoiceRecorderError.startFailed }
            } catch {
                stopNative()
                Task { @MainActor in completed(id) }
            }
        }
    }
    func pause(id: String) {
        RemoteIMBackgroundWork.audioQueue.async { [self] in if currentID == id { player?.pause() } }
    }
    func resume(id: String) {
        RemoteIMBackgroundWork.audioQueue.async { [self] in if currentID == id { player?.play() } }
    }
    func snapshot(_ receive: @escaping @MainActor @Sendable (String?, Double, Double) -> Void) {
        RemoteIMBackgroundWork.audioQueue.async { [self] in
            let id = currentID, position = player?.currentTime ?? 0, duration = player?.duration ?? 0
            Task { @MainActor in receive(id, position, duration) }
        }
    }
    func stop() { RemoteIMBackgroundWork.audioQueue.async { [self] in stopNative() } }
    private func stopNative() {
        player?.delegate = nil; player?.stop(); player = nil; currentID = nil; completed = nil
    }
    func audioPlayerDidFinishPlaying(_ player: AVAudioPlayer, successfully flag: Bool) { finish(player) }
    func audioPlayerDecodeErrorDidOccur(_ player: AVAudioPlayer, error: Error?) { finish(player) }
    private func finish(_ player: AVAudioPlayer) {
        let reference = AudioPlayerReference(value: player)
        RemoteIMBackgroundWork.audioQueue.async { [self] in
            guard self.player === reference.value, let id = currentID, let completed else { return }
            stopNative()
            Task { @MainActor in completed(id) }
        }
    }
}

@MainActor
final class ConversationVoicePlayback: ObservableObject {
    static let shared = ConversationVoicePlayback()
    @Published private(set) var sourceID: String?
    @Published private(set) var isPlaying = false
    @Published private(set) var position: Double = 0
    @Published private(set) var duration: Double = 0
    private let native = NativeVoicePlayer()
    private var cancellation: RemoteIMBackgroundWork.Cancellation?
    private var timer: Timer?
    private var generation: UInt64 = 0
    private var sessionToken = UUID()
    private var sourcePath = ""

    func toggle(source: String, path: String) {
        generation &+= 1
        if sourceID == source && sourcePath == path {
            if isPlaying { pause(source: source) }
            else { native.resume(id: source); isPlaying = true; startTimer() }
            return
        }
        stop()
        sourceID = source; sourcePath = path; isPlaying = true; position = 0; duration = 0
        let token = UUID(); sessionToken = token
        let cancellation = RemoteIMBackgroundWork.Cancellation()
        self.cancellation = cancellation
        native.play(url: URL(fileURLWithPath: path), id: source, cancellation: cancellation) { [weak self] id in
            guard let self, self.sourceID == id, self.sessionToken == token else { return }
            self.sourceID = nil; self.isPlaying = false; self.timer?.invalidate(); self.timer = nil
            self.cancellation = nil
        }
        startTimer()
    }
    func pause(source: String) {
        guard sourceID == source else { return }
        generation &+= 1; native.pause(id: source); isPlaying = false
        timer?.invalidate(); timer = nil
        let stamp = generation
        native.snapshot { [weak self] id, position, duration in
            guard let self, self.generation == stamp, self.sourceID == id else { return }
            self.position = position; self.duration = duration
        }
    }
    private func startTimer() {
        // Only playback regression fixtures observe the position. The normal
        // bubble follows native play/pause/completion without 10 Hz redraws.
        #if DEBUG && targetEnvironment(simulator)
        let args = ProcessInfo.processInfo.arguments
        guard args.contains("--common-message-audio-ui-test") ||
              args.contains("--common-message-audio-tabs-ui-test") else { return }
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            Task { @MainActor in self?.poll() }
        }
        #endif
    }
    private func poll() {
        let stamp = generation
        native.snapshot { [weak self] id, position, duration in
            guard let self, self.generation == stamp, self.sourceID == id else { return }
            self.position = position; self.duration = duration
        }
    }
    func stop() {
        generation &+= 1; cancellation?.cancel(); cancellation = nil; native.stop()
        timer?.invalidate(); timer = nil; sourceID = nil; isPlaying = false
    }
}

enum RemoteIMImagePreviewLayout {
    static let coordinateSpaceName = "remote-im-image-preview-space"
}

enum MaiConversationMedia {
    static func items(in messages: [RemoteIMMessage]) -> [MaiMediaItem] {
        var result: [MaiMediaItem] = []
        for message in messages {
            if let image = message.imageAttachment,
               FileManager.default.fileExists(atPath: image.localFilePath) {
                result.append(MaiMediaItem(kind: .image, path: image.localFilePath))
            }
            if let video = RemoteIMVideoPreviewPolicy.previewItem(for: message) {
                result.append(MaiMediaItem(kind: .video, path: video.localFilePath))
            }
        }
        return result
    }

    static func imageSize(at path: String) -> CGSize {
        let url = URL(fileURLWithPath: path)
        guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
              let properties = CGImageSourceCopyPropertiesAtIndex(source, 0, nil)
                as? [String: Any],
              let width = properties[kCGImagePropertyPixelWidth as String] as? NSNumber,
              let height = properties[kCGImagePropertyPixelHeight as String] as? NSNumber
        else { return .zero }
        return CGSize(width: width.doubleValue, height: height.doubleValue)
    }
}

struct PresentedRemoteIMImage: Identifiable {
    let item: RemoteIMImagePreviewItem
    let imageSize: CGSize
    let sourceSnapshot: WindowFrameSnapshot?
    let thumbnailImage: UIImage?
    var sequence: MaiMediaSequence? = nil

    var id: UUID { item.id }
}

// 透明全屏 UIKit 宿主保留会话背景；同一原生分页容器承担图片放大、回缩及混合浏览。
struct RemoteIMImagePresentationHost: UIViewControllerRepresentable {
    @Binding var presentation: PresentedRemoteIMImage?
    let close: () -> Void

    func makeUIViewController(context: Context) -> RemoteIMImagePresentationController {
        RemoteIMImagePresentationController()
    }
    func updateUIViewController(_ controller: RemoteIMImagePresentationController, context: Context) {
        controller.presentation = presentation
        controller.close = close
        controller.scheduleUpdate()
    }
    static func dismantleUIViewController(_ controller: RemoteIMImagePresentationController, coordinator: ()) {
        controller.dismissPreview()
    }
}

final class RemoteIMImagePresentationController: UIViewController {
    var presentation: PresentedRemoteIMImage?
    var close: (() -> Void)?
    private var previewController: MaiLocalMediaPagerController?
    private var updateScheduled = false

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .clear
        view.isUserInteractionEnabled = false
    }
    override func viewDidAppear(_ animated: Bool) { super.viewDidAppear(animated); scheduleUpdate() }
    func scheduleUpdate() {
        guard !updateScheduled else { return }
        updateScheduled = true
        DispatchQueue.main.async { [weak self] in
            guard let self else { return }
            self.updateScheduled = false
            self.updatePresentation()
        }
    }
    private func updatePresentation() {
        guard isViewLoaded, view.window != nil else { return }
        guard let presentation else { dismissPreview(); return }
        let item = MaiMediaItem(kind: .image, path: presentation.item.localFilePath)
        let sequence = presentation.sequence ?? MaiMediaSequence(selected: item, items: [item])
        let frame: (UIView) -> CGRect? = { presentation.sourceSnapshot?.frame(in: $0) }
        if let previewController {
            previewController.update(sequence: sequence, sourceFrame: frame, selectionChanged: nil,
                                     close: { [weak self] in self?.close?() })
            return
        }
        let preview = MaiLocalMediaPagerController(sequence: sequence,
            imageIdentifier: "remote-im-image-preview", sourceFrame: frame,
            thumbnail: presentation.thumbnailImage, close: { [weak self] in self?.close?() })
        preview.modalPresentationStyle = .overFullScreen
        preview.modalPresentationCapturesStatusBarAppearance = true
        previewController = preview
        present(preview, animated: false)
    }
    func dismissPreview() {
        guard let previewController else { return }
        self.previewController = nil
        previewController.dispose()
        previewController.dismiss(animated: false)
    }
}

private struct PresentedMessageActions: Identifiable {
    let message: RemoteIMMessage
    let sourceFrame: CGRect

    var id: UUID { message.id }
}

private struct RemoteIMScreenshotCandidate: Identifiable {
    let id = UUID()
    let image: UIImage
    let file: RemoteIMImageFile
}

private enum RemoteIMScreenshotLoader {
    @MainActor
    static func recentScreenshot(after screenshotDate: Date) async -> UIImage? {
        let status = PHPhotoLibrary.authorizationStatus(for: .readWrite)
        guard status == .authorized || status == .limited else { return nil }

        for _ in 0..<6 {
            if Task.isCancelled { return nil }
            if let asset = latestScreenshotAsset(after: screenshotDate),
               let image = await image(for: asset) {
                return image
            }
            try? await Task.sleep(for: .milliseconds(150))
        }
        return nil
    }

    @MainActor
    static func captureVisibleApplication() -> UIImage? {
        let window = UIApplication.shared.connectedScenes
            .compactMap { $0 as? UIWindowScene }
            .filter { $0.activationState == .foregroundActive }
            .flatMap(\.windows)
            .first(where: \.isKeyWindow)
        guard let window, !window.bounds.isEmpty else { return nil }

        let format = UIGraphicsImageRendererFormat.default()
        format.scale = window.screen.scale
        let renderer = UIGraphicsImageRenderer(bounds: window.bounds, format: format)
        return renderer.image { _ in
            window.drawHierarchy(in: window.bounds, afterScreenUpdates: false)
        }
    }

    @MainActor
    private static func latestScreenshotAsset(after screenshotDate: Date) -> PHAsset? {
        let options = PHFetchOptions()
        options.fetchLimit = 1
        options.sortDescriptors = [NSSortDescriptor(key: "creationDate", ascending: false)]
        options.predicate = NSPredicate(
            format: "(mediaSubtype & %d) != 0",
            PHAssetMediaSubtype.photoScreenshot.rawValue
        )
        let assets = PHAsset.fetchAssets(with: .image, options: options)
        guard let asset = assets.firstObject,
              RemoteIMScreenshotRecencyPolicy.accepts(
                  creationDate: asset.creationDate,
                  screenshotDate: screenshotDate
              ) else { return nil }
        return asset
    }

    @MainActor
    private static func image(for asset: PHAsset) async -> UIImage? {
        await withCheckedContinuation { continuation in
            let options = PHImageRequestOptions()
            options.deliveryMode = .highQualityFormat
            options.isNetworkAccessAllowed = false
            options.version = .current
            PHImageManager.default().requestImageDataAndOrientation(
                for: asset,
                options: options
            ) { data, _, _, _ in
                continuation.resume(returning: data.flatMap(UIImage.init(data:)))
            }
        }
    }
}

private struct RemoteIMScreenshotQuickSendView: View {
    let image: UIImage
    let isSending: Bool
    let send: () -> Void
    let dismiss: () -> Void

    var body: some View {
        ZStack(alignment: .topTrailing) {
            Button(action: send) {
                Image(uiImage: image)
                    .resizable()
                    .scaledToFill()
                    .frame(width: 82, height: 142)
                    .clipped()
                    .overlay(alignment: .bottom) {
                        HStack(spacing: 4) {
                            Image(systemName: "paperplane.fill")
                            Text("发送")
                        }
                        .font(AppTypography.metadata.weight(.semibold))
                        .foregroundStyle(Color.white)
                        .padding(.horizontal, 8)
                        .frame(height: 25)
                        .background(Color.black.opacity(0.58), in: Capsule())
                        .padding(.bottom, 6)
                    }
                    .overlay {
                        if isSending {
                            ZStack {
                                Color.black.opacity(0.28)
                                ProgressView().tint(.white)
                            }
                        }
                    }
                    .clipShape(RoundedRectangle(cornerRadius: 12, style: .continuous))
                    .overlay(
                        RoundedRectangle(cornerRadius: 12, style: .continuous)
                            .stroke(Color.white.opacity(0.9), lineWidth: 2)
                    )
                    .shadow(color: Color.black.opacity(0.22), radius: 10, y: 4)
            }
            .buttonStyle(.plain)
            .disabled(isSending)
            .accessibilityLabel("发送刚刚的截图")

            Button(action: dismiss) {
                Image(systemName: "xmark")
                    .font(AppTypography.symbol(size: 10, weight: .bold))
                    .foregroundStyle(Color.white)
                    .frame(width: 24, height: 24)
                    .background(Color.black.opacity(0.7), in: Circle())
            }
            .buttonStyle(.plain)
            .disabled(isSending)
            .offset(x: 8, y: -8)
            .accessibilityLabel("关闭截图快捷发送")
        }
    }
}

// One screenshot listener and candidate lifetime for a visible conversation.
// IM retains its outgoing file. Creator imports a private workspace copy.
struct ConversationScreenshotQuickSend: View {
    let bottomInset: CGFloat
    let keepsSentFile: Bool
    let send: @MainActor (RemoteIMImageFile) async -> Bool
    let report: @MainActor (String) -> Void
    @State private var visible = false
    @State private var screenshotCandidate: RemoteIMScreenshotCandidate?
    @State private var isSendingScreenshot = false
    @State private var screenshotTask: Task<Void, Never>?
    @State private var screenshotDismissTask: Task<Void, Never>?

    var body: some View {
        ZStack(alignment: .bottomLeading) {
            Color.clear.allowsHitTesting(false)
            #if DEBUG && targetEnvironment(simulator)
            if ProcessInfo.processInfo.arguments.contains("--owned-screenshot-quick-send") {
                Button("测试截屏") {
                    NotificationCenter.default.post(name: UIApplication.userDidTakeScreenshotNotification, object: nil)
                }.accessibilityIdentifier("owned-take-screenshot")
            }
            #endif
            if let screenshotCandidate {
                RemoteIMScreenshotQuickSendView(
                    image: screenshotCandidate.image,
                    isSending: isSendingScreenshot,
                    send: { sendScreenshot(screenshotCandidate) },
                    dismiss: discardScreenshot
                )
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomLeading)
                .padding(.leading, 14)
                .padding(.bottom, bottomInset)
                .transition(.move(edge: .leading).combined(with: .opacity))
            }
        }
        .onAppear { visible = true }
        .onDisappear {
            visible = false
            screenshotTask?.cancel()
            if !isSendingScreenshot { discardScreenshot() }
        }
        .animation(.easeOut(duration: 0.2), value: screenshotCandidate?.id)
        .onReceive(NotificationCenter.default.publisher(
            for: UIApplication.userDidTakeScreenshotNotification
        )) { _ in
            prepareScreenshotCandidate(at: Date())
        }
    }

    private func prepareScreenshotCandidate(at screenshotDate: Date) {
        guard visible, !isSendingScreenshot else { return }
        screenshotTask?.cancel()
        screenshotDismissTask?.cancel()
        discardScreenshot()
        guard let fallback = RemoteIMScreenshotLoader.captureVisibleApplication() else { return }
        screenshotTask = Task { @MainActor in
            let exact = await RemoteIMScreenshotLoader.recentScreenshot(after: screenshotDate)
            guard !Task.isCancelled else { return }
            let image = exact ?? fallback
            do {
                let input = RemoteIMImageEncodingInput(image: image)
                let file = try await RemoteIMBackgroundWork.file {
                    guard let data = input.image.pngData() else {
                        throw RemoteIMPickedMediaError.coverGenerationFailed
                    }
                    return try makeRemoteIMImageFile(
                        data: data,
                        contentTypes: [.png],
                        stem: "remote-im-screenshot-\(UUID().uuidString)"
                    )
                }
                guard !Task.isCancelled else {
                    try? await RemoteIMBackgroundWork.file { try FileManager.default.removeItem(at: file.fileURL) }
                    return
                }
                screenshotCandidate = RemoteIMScreenshotCandidate(image: image, file: file)
                scheduleScreenshotDismissal()
            } catch {
                report("截图处理失败：\(error.localizedDescription)")
            }
        }
    }

    private func sendScreenshot(_ candidate: RemoteIMScreenshotCandidate) {
        guard visible, !isSendingScreenshot else { return }
        screenshotDismissTask?.cancel()
        isSendingScreenshot = true
        Task { @MainActor in
            let sent = await send(candidate.file)
            isSendingScreenshot = false
            if sent || !visible { clearScreenshotCandidate(removingFile: !(sent && keepsSentFile)) }
            else { scheduleScreenshotDismissal() }
        }
    }

    private func discardScreenshot() {
        clearScreenshotCandidate(removingFile: true)
    }

    private func clearScreenshotCandidate(removingFile: Bool) {
        screenshotDismissTask?.cancel()
        screenshotDismissTask = nil
        let fileURL = screenshotCandidate?.file.fileURL
        withAnimation(.easeOut(duration: 0.16)) { screenshotCandidate = nil }
        if removingFile, let fileURL {
            Task {
                _ = try? await RemoteIMBackgroundWork.file {
                    try? FileManager.default.removeItem(at: fileURL)
                }
            }
        }
    }

    private func scheduleScreenshotDismissal() {
        screenshotDismissTask?.cancel()
        screenshotDismissTask = Task { @MainActor in
            try? await Task.sleep(for: .seconds(12))
            guard !Task.isCancelled, !isSendingScreenshot else { return }
            discardScreenshot()
        }
    }
}

// Studio supplies only the scoped rows and send actions. IM owns rendering,
// keyboard, native image browsing, file preview and the real composer.
struct StudioComposerActions {
    // The workstation owns the destination. Never send to the selected IM friend.
    let voice: (RemoteIMVoiceRecording) async -> Void
    let submit: () -> Void
    let changed: () -> Void
    let photo: () -> Void
    let file: () -> Void
    let busy: Bool
    let hasAttachment: Bool
    var capture: ((URL, Bool) async throws -> Void)? = nil
}

struct StudioIMDetail<Header: View>: View {
    let peer: String
    let messages: [RemoteIMMessage]
    var deliveredAt: Date? = nil
    var activity: RemoteIMActivitySignal? = nil
    @State private var notificationTarget: UUID?
    @State private var positionedNotification = false
    @ObservedObject var draft: RemoteIMDraftState
    @Binding var panel: Bool
    let actions: StudioComposerActions
    @ViewBuilder let header: () -> Header
    @StateObject private var arrival = ChatNavigationArrival()
    @State private var voice = VoiceTranscriptionPresentation()
    @State private var image: PresentedRemoteIMImage?
    @State private var selecting: UUID?
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var selected: PresentedMessageActions?
    @State private var forwarding: RemoteIMMessage?

    // Studio v1 accepts text only. Show an editable quote in this room's
    // draft and never modify the ordinary IM composer's selected peer.
    private func quote(_ message: RemoteIMMessage) {
        let text = RemoteIMMessageCopyPolicy.selectionText(for: message)
        let prefix = text.components(separatedBy: .newlines).map { "> " + $0 }.joined(separator: "\n")
        draft.text = prefix + "\n\n" + draft.text
        actions.changed()
        selecting = nil
        selected = nil
    }

    var body: some View {
        IMConversationMessages(peerUserID: peer, messages: messages, peerRelation: .friend,
                        studioActivity: activity, isStudio: true, searchTargetMessageID: notificationTarget, hasEarlierMessages: false, hasNewerMessages: false,
                        selectingMessageID: selecting, finishSelectingText: { selecting = nil },
                        dismissAttachmentPanel: { panel = false },
                        presentImagePreview: { item, size, source, thumbnail in
                            let chosen = MaiMediaItem(kind: .image, path: item.localFilePath)
                            image = PresentedRemoteIMImage(item: item, imageSize: size, sourceSnapshot: source,
                                thumbnailImage: thumbnail, sequence: MaiMediaSequence(selected: chosen,
                                    items: MaiConversationMedia.items(in: messages)))
                        }, showMessageActions: { message, frame in
                            dismissKeyboard()
                            selected = PresentedMessageActions(message: message, sourceFrame: frame)
                        },
                        replyToMessage: quote, openQuote: { _ in }, loadEarlierMessages: {},
                        returnToLatestMessages: {})
        .id(peer)
        .safeAreaInset(edge: .bottom, spacing: 0) {
            VStack(spacing: 0) {
                header()
                ComposerView(peerUserID: peer, isAttachmentPanelPresented: $panel, draft: draft,
                             transcriptionPresentation: voice, studio: actions).id(peer)
            }
        }
        .environmentObject(arrival)
        .onAppear { arrival.complete() }
        .task(id: deliveredAt != nil && messages.contains { $0.direction == .incoming && $0.toolCard == nil }) {
            // APNs identifies the room only. Choose once per visit from its own
            // rendered rows, then release the highlight so later arrivals can follow.
            guard let deliveredAt, !positionedNotification else { return }
            let incoming = messages.filter { $0.direction == .incoming && $0.toolCard == nil }
            guard let closest = incoming.min(by: {
                abs($0.createdAt.timeIntervalSince(deliveredAt)) < abs($1.createdAt.timeIntervalSince(deliveredAt))
            }) else { return }
            positionedNotification = true
            notificationTarget = closest.id
            defer { notificationTarget = nil }
            try? await Task.sleep(for: .seconds(3))
        }
        .coordinateSpace(name: RemoteIMImagePreviewLayout.coordinateSpaceName)
        .background(RemoteIMStyle.pageBackground, ignoresSafeAreaEdges: [])
        .background { RemoteIMImagePresentationHost(presentation: $image, close: { image = nil }) }
        // Reuse IM geometry and callbacks. An owned workstation is not
        // a reportable friend and does not support message recall.
        .overlay {
            if let selected, let current = messages.first(where: { $0.id == selected.id }) {
                MessageActionDialog(sourceFrame: selected.sourceFrame,
                    dismiss: { self.selected = nil },
                    reply: { quote(current) },
                    selectCopy: { selecting = current.id; self.selected = nil },
                    forward: { forwarding = current; self.selected = nil; selecting = nil },
                    copyAll: {
                        RemoteIMClipboard.writeText(RemoteIMMessageCopyPolicy.fullText(for: current))
                        self.selected = nil
                        selecting = nil
                    }, canReport: false, report: nil)
                .transition(.opacity)
            }
            if let forwarding {
                ForwardMessageDialog(message: forwarding,
                    contacts: appState.chatState.contacts.filter { appState.acceptedFriendIMIDs.contains($0.userID) },
                    accountIDForIM: { appState.maiChatAccountId(forIMUserID: $0) },
                    cancel: { self.forwarding = nil },
                    forward: { contact in
                        self.forwarding = nil
                        guard messages.contains(where: { $0.id == forwarding.id }),
                              appState.acceptedFriendIMIDs.contains(contact.userID) else { return }
                        Task { _ = await appState.forwardMessage(forwarding, to: contact) }
                    })
            }
        }
        .animation(.easeOut(duration: 0.18), value: selected?.id)
        .onChange(of: peer) { _ in selected = nil; forwarding = nil; selecting = nil }
    }
}

private struct ChatDetailView: View {
    let contact: RemoteIMContact
    @Binding var activeContact: RemoteIMContact?
    let searchTargetMessageID: UUID?
    let showRemoteDesktop: () -> Void
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var isAttachmentPanelPresented = false
    @State private var transcriptionPresentation = VoiceTranscriptionPresentation()
    @State private var imagePreviewPresentation: PresentedRemoteIMImage?
    @State private var quoteTargetMessageID: UUID?
    @State private var messageActionTarget: PresentedMessageActions?
    @State private var selectingMessageID: UUID?
    @State private var forwardingMessage: RemoteIMMessage?
    @State private var reportingMessage: RemoteIMMessage?
    private var visibleSearchTargetMessageID: UUID? {
        guard let target = quoteTargetMessageID ?? searchTargetMessageID else { return nil }
        return appState.visibleMessages(with: contact.userID).contains(where: { $0.id == target })
            ? target : nil
    }

    var body: some View {
        // The list summary is not a transcript. Keep navigation and the composer
        // live while SQLite prepares the page, then mount it at its initial anchor.
        let awaitingPage = visibleSearchTargetMessageID == nil && appState.needsPreviewPage(with: contact.userID)
        ZStack {
                IMConversationMessages(
                    peerUserID: contact.userID,
                    messages: awaitingPage ? [] : appState.visibleMessages(with: contact.userID),
                    peerRelation: contact.relation,
                    searchTargetMessageID: visibleSearchTargetMessageID,
                    hasEarlierMessages: appState.hasEarlierMessages(with: contact.userID),
                    hasNewerMessages: appState.hasNewerMessages(with: contact.userID),
                    selectingMessageID: selectingMessageID,
                    finishSelectingText: { selectingMessageID = nil },
                    dismissAttachmentPanel: { isAttachmentPanelPresented = false },
                    presentImagePreview: presentImagePreview,
                    showMessageActions: { message, sourceFrame in
                        dismissKeyboard()
                        messageActionTarget = PresentedMessageActions(
                            message: message,
                            sourceFrame: sourceFrame
                        )
                    },
                    replyToMessage: { message in
                        appState.beginReply(to: message)
                    },
                    openQuote: { quote in
                        Task {
                            quoteTargetMessageID = await appState.openQuotedMessage(
                                quote,
                                peerUserID: contact.userID
                            )
                        }
                    },
                    loadEarlierMessages: {
                        await appState.loadEarlierMessages(with: contact.userID)
                    },
                    returnToLatestMessages: {
                        quoteTargetMessageID = nil
                        appState.showLatestMessages(with: contact.userID)
                    }
                )
                .id(awaitingPage)
                .id(contact.userID)
                .safeAreaInset(edge: .top, spacing: 0) {
                    // 在标题栏下预留重试位置，保留已有消息和输入框，不拦截返回手势。
                    if appState.initialHistoryFailed(with: contact.userID) {
                        Button("历史消息加载失败，点此重试") {
                            Task { await appState.loadInitialMessages(with: contact.userID) }
                        }
                        .frame(minHeight: 44)
                        .accessibilityIdentifier("im-history-retry")
                    } else if appState.isLoadingInitialMessages(with: contact.userID),
                              awaitingPage || appState.chatState.messageCount(with: contact.userID) == 0 {
                        ProgressView("正在加载消息")
                            .accessibilityIdentifier("im-history-loading")
                            .padding()
                            .allowsHitTesting(false)
                    }
                }
                .safeAreaInset(edge: .top, spacing: 0) {
                    ChatDetailHeader(
                        contact: contact,
                        activeContact: $activeContact,
                        session: appState.remoteDesktop,
                        showRemoteDesktop: showRemoteDesktop
                    )
                }
                .safeAreaInset(edge: .bottom, spacing: 0) {
                ComposerView(
                    peerUserID: contact.userID,
                    isAttachmentPanelPresented: $isAttachmentPanelPresented,
                    draft: appState.draft,
                    transcriptionPresentation: transcriptionPresentation
                )
                }
            // 临时语音层不能参与聊天页的尺寸计算；作为同层 ZStack 子视图时，
            // 它的最小高度曾撑大消息列表，并在收起后破坏原有滚动位置。
            .overlay {
            }

            if let messageActionTarget {
                MessageActionDialog(
                    sourceFrame: messageActionTarget.sourceFrame,
                    dismiss: { self.messageActionTarget = nil },
                    reply: {
                        self.messageActionTarget = nil
                        appState.beginReply(to: messageActionTarget.message)
                    },
                    selectCopy: {
                        selectingMessageID = messageActionTarget.message.id
                        self.messageActionTarget = nil
                    },
                    forward: {
                        forwardingMessage = messageActionTarget.message
                        self.messageActionTarget = nil
                        selectingMessageID = nil
                    },
                    copyAll: {
                        RemoteIMClipboard.writeText(
                            RemoteIMMessageCopyPolicy.fullText(for: messageActionTarget.message)
                        )
                        self.messageActionTarget = nil
                        selectingMessageID = nil
                    },
                    canReport: messageActionTarget.message.direction == .incoming,
                    report: {
                        reportingMessage = messageActionTarget.message
                        self.messageActionTarget = nil
                    },
                    recall: appState.nativeChat && messageActionTarget.message.direction == .outgoing &&
                        messageActionTarget.message.remoteID?.hasPrefix("mi_") == true &&
                        messageActionTarget.message.text != "消息已撤回" ? {
                            self.messageActionTarget = nil
                            Task { await appState.recallMessage(messageActionTarget.message) }
                        } : nil
                )
                .transition(.opacity)
                .zIndex(30)
            }

            ConversationScreenshotQuickSend(bottomInset: 78, keepsSentFile: true,
                send: { await appState.sendImageFile($0, to: contact.userID) },
                report: { appState.errorMessage = $0 })
                .id(contact.userID)
                .zIndex(25)

            if let forwardingMessage {
                ForwardMessageDialog(
                    message: forwardingMessage,
                    contacts: appState.chatState.contacts.filter {
                        appState.acceptedFriendIMIDs.contains($0.userID)
                    },
                    accountIDForIM: { appState.maiChatAccountId(forIMUserID: $0) },
                    cancel: { self.forwardingMessage = nil },
                    forward: { contact in
                        self.forwardingMessage = nil
                        Task {
                            _ = await appState.forwardMessage(forwardingMessage, to: contact)
                        }
                    }
                )
                .transition(.opacity.combined(with: .scale(scale: 0.97)))
                .zIndex(40)
            }
        }
        .coordinateSpace(name: RemoteIMImagePreviewLayout.coordinateSpaceName)
        .background(RemoteIMStyle.pageBackground, ignoresSafeAreaEdges: [])
        .toolbar(.hidden, for: .navigationBar)
        .background {
            RemoteIMImagePresentationHost(presentation: $imagePreviewPresentation,
                                          close: closeImagePreview)
        }
        .sheet(item: $reportingMessage) { message in
            AppSheetSurface {
                NavigationStack {
                    SafetyReportView(
                        targetIMUserID: contact.userID,
                        messageID: message.remoteID ?? message.id.uuidString,
                        excerpt: message.text.isEmpty ? nil : message.text
                    )
                }
            }
        }
        .animation(.easeOut(duration: 0.18), value: messageActionTarget?.id)
        .animation(.easeOut(duration: 0.18), value: forwardingMessage?.id)
        .onAppear {
            appState.selectContact(contact, preservingMessageFocus: true)
            appState.setConversationVisible(userID: contact.userID, visible: true)
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "remote-im-ui",
                event: "conversation-opened",
                fields: [
                    "peer": DiagnosticLogPrivacy.stableTag(contact.userID, prefix: "u"),
                    "account": appState.remoteDiagnosticsAccountTag,
                    "cached_messages": String(appState.visibleMessages(with: contact.userID).count),
                ]
            )
        }
        .onDisappear {
            appState.setConversationVisible(userID: contact.userID, visible: false)
            // 上一聊天页可能在下一页出现后才离场；这里不能清除共享草稿，
            // 否则会抹掉新联系人刚恢复的引用回复。
            messageActionTarget = nil
            selectingMessageID = nil
            forwardingMessage = nil
            reportingMessage = nil
        }
        .task(id: contact.userID) {
            // A failed preview read already offers the same explicit retry button.
            guard !appState.initialHistoryFailed(with: contact.userID) else { return }
            let startedAt = ProcessInfo.processInfo.systemUptime
            await appState.loadInitialMessages(with: contact.userID)
            guard !Task.isCancelled, !appState.initialHistoryFailed(with: contact.userID) else { return }
            let elapsed = max(ProcessInfo.processInfo.systemUptime - startedAt, 0)
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "remote-im-ui",
                event: "conversation-history-ready",
                fields: [
                    "peer": DiagnosticLogPrivacy.stableTag(contact.userID, prefix: "u"),
                    "messages": String(appState.visibleMessages(with: contact.userID).count),
                    "has_earlier": appState.hasEarlierMessages(with: contact.userID) ? "true" : "false",
                    "duration_ms": String(Int((elapsed * 1_000).rounded())),
                ]
            )
        }
    }

    private func presentImagePreview(
        item: RemoteIMImagePreviewItem,
        imageSize: CGSize,
        sourceSnapshot: WindowFrameSnapshot?,
        thumbnailImage: UIImage?
    ) {
        let selected = MaiMediaItem(kind: .image, path: item.localFilePath)
        let sequence = MaiMediaSequence(
            selected: selected,
            items: MaiConversationMedia.items(in: appState.visibleMessages(with: contact.userID)))
        imagePreviewPresentation = PresentedRemoteIMImage(
            item: item,
            imageSize: imageSize,
            sourceSnapshot: sourceSnapshot,
            thumbnailImage: thumbnailImage,
            sequence: sequence
        )
    }

    private func closeImagePreview() {
        imagePreviewPresentation = nil
    }


}

struct VoiceActionFramesKey: PreferenceKey {
    static let defaultValue: [VoiceTranscriptionTarget: CGRect] = [:]
    static func reduce(
        value: inout [VoiceTranscriptionTarget: CGRect], nextValue: () -> [VoiceTranscriptionTarget: CGRect]
    ) { value.merge(nextValue()) { _, new in new }
    }
}

final class WindowFrameSnapshot {
    weak var window: UIWindow?
    let frame: CGRect

    init(window: UIWindow, frame: CGRect) {
        self.window = window
        self.frame = frame
    }

    func frame(in targetView: UIView) -> CGRect? {
        guard let window, let targetWindow = targetView.window else { return nil }
        if targetWindow === window { return targetView.convert(frame, from: window) }
        let screenFrame = window.convert(frame, to: nil)
        let targetWindowFrame = targetWindow.convert(screenFrame, from: nil)
        return targetView.convert(targetWindowFrame, from: targetWindow)
    }
}

// 直接用被点击的 UIButton 取坐标。SwiftUI 背景 UIView 在真实图片气泡里可能尚未
// 挂到 UIWindow，导致起点为空；按钮触发时自身一定已在窗口中，且位置是滚动后的现值。
private struct WindowFrameActionButton: UIViewRepresentable {
    let action: (WindowFrameSnapshot?) -> Void

    func makeCoordinator() -> Coordinator { Coordinator(action: action) }

    func makeUIView(context: Context) -> UIButton {
        let button = UIButton(type: .custom)
        button.backgroundColor = .clear
        button.accessibilityLabel = "查看原图"
        button.accessibilityIdentifier = "remote-im-message-image"
        button.addTarget(context.coordinator, action: #selector(Coordinator.activate(_:)),
                         for: .touchUpInside)
        return button
    }

    func updateUIView(_ button: UIButton, context: Context) {
        context.coordinator.action = action
    }

    final class Coordinator: NSObject {
        var action: (WindowFrameSnapshot?) -> Void

        init(action: @escaping (WindowFrameSnapshot?) -> Void) {
            self.action = action
        }

        @objc func activate(_ button: UIButton) {
            let snapshot = button.window.map {
                WindowFrameSnapshot(window: $0, frame: button.convert(button.bounds, to: $0))
            }
            action(snapshot)
        }
    }
}

@MainActor
final class VoiceTranscriptionOverlayState: ObservableObject {
    static let shared = VoiceTranscriptionOverlayState()
    @Published private(set) var activePresentation: VoiceTranscriptionPresentation?

    func show(_ presentation: VoiceTranscriptionPresentation) {
        guard activePresentation !== presentation else { return }
        withAnimation(.spring(response: 0.28, dampingFraction: 0.86)) {
            activePresentation = presentation
        }
    }

    func hide(_ presentation: VoiceTranscriptionPresentation) {
        guard activePresentation === presentation else { return }
        withAnimation(.easeOut(duration: 0.16)) { activePresentation = nil }
    }
}

@MainActor
final class VoiceTranscriptionPresentation: ObservableObject {
    private struct PresentationState: Equatable {
        var target: VoiceTranscriptionTarget?
        var liveText = ""
    }
    @Published private var state = PresentationState()
    fileprivate var recordingLevels: VoiceLevels?
    private(set) var gestureOrigin: CGPoint?
    var target: VoiceTranscriptionTarget? {
        get { state.target }
        set {
            guard state.target != newValue else { return }
            state.target = newValue
            if newValue == nil { VoiceTranscriptionOverlayState.shared.hide(self) }
            else { VoiceTranscriptionOverlayState.shared.show(self) }
        }
    }
    var liveText: String { state.liveText }
    private var firstLoggedSessionID: UInt64?

    var onCancel: (() -> Void)?
    var onEdit: (() -> Void)?
    var actionFrames: [VoiceTranscriptionTarget: CGRect] = [:]
    private(set) var diagnosticFields: [String: String] = [:]

    /// 在按下输入框时记录手指起点；悬浮层只读取一次，不回写底层页面布局。
    func prepareForNewSession(account: String, peer: String, gestureOrigin: CGPoint? = nil) {
        VoiceTranscriptionOverlayState.shared.hide(self)
        self.gestureOrigin = gestureOrigin
        actionFrames = [:]
        diagnosticFields = ["account": account,
                            "peer": DiagnosticLogPrivacy.stableTag(peer, prefix: "u"),
                            "asr_session": UUID().uuidString.lowercased()]
        state = PresentationState()
        firstLoggedSessionID = nil
    }

    func updateLiveText(_ text: String, sessionID: UInt64) {
        guard liveText != text else { return }
        if !text.isEmpty, firstLoggedSessionID != sessionID {
            firstLoggedSessionID = sessionID
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "asr",
                event: "ui-first-text-updated",
                fields: [
                    "session": String(sessionID),
                    "characters": String(text.count),
                ].merging(diagnosticFields) { _, context in context }
            )
        }
        state.liveText = text
    }

    /// 识别结束后显示最终结果；发送前保留短暂可读时间，避免最后一段文字闪退。
    func showFinalTranscript(_ text: String) {
        if state.liveText != text { state.liveText = text }
    }

    func reset() {
        VoiceTranscriptionOverlayState.shared.hide(self)
        state = PresentationState()
        gestureOrigin = nil
        recordingLevels = nil
        actionFrames = [:]
        firstLoggedSessionID = nil
    }
}

// Recordings and live dictation share the window overlay. Only the waveform
// observes metering so the message list stays still while the finger moves.
@MainActor
private final class VoiceLevels: ObservableObject {
    @Published var bars = Array(repeating: CGFloat(0), count: 29)
    func push(_ level: CGFloat) {
        bars = Array(bars.dropFirst()) + [min(1, max(0, level))]
    }
}

private struct RecordingArc: Shape {
    func path(in rect: CGRect) -> Path {
        var p = Path()
        p.move(to: CGPoint(x: 0, y: rect.height))
        p.addLine(to: CGPoint(x: 0, y: 34))
        p.addQuadCurve(to: CGPoint(x: rect.width, y: 34), control: CGPoint(x: rect.midX, y: -24))
        p.addLine(to: CGPoint(x: rect.width, y: rect.height))
        p.closeSubpath()
        return p
    }
}

private struct VoiceHoldOverlay: View {
    @ObservedObject var levels: VoiceLevels
    let target: VoiceTranscriptionTarget
    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    private var instruction: String {
        switch target {
        case .cancel: return "松手取消"
        case .edit: return "松手转文字"
        case .finishingEdit: return "正在转文字…"
        default: return "松手发语音"
        }
    }

    var body: some View {
        GeometryReader { geo in
            let w = geo.size.width, h = geo.size.height
            let compact = h < 520
            let arcHeight = min(132, h * 0.15)
            let y = h - arcHeight - (compact ? 36 : 47)
            let fill = target == .cancel ? AppAppearance.danger : AppAppearance.cloudAction
            ZStack {
                Color.black.opacity(0.68)
                VStack(spacing: 19) {
                    Group {
                        if target == .finishingEdit {
                            ProgressView().tint(.white)
                        } else {
                            HStack(spacing: 2) {
                                ForEach(levels.bars.indices, id: \.self) { i in
                                    Capsule().fill(.white)
                                        .frame(width: 2.5, height: 5 + levels.bars[i] * 36)
                                }
                            }
                            .animation(reduceMotion ? nil : .linear(duration: 0.07), value: levels.bars)
                        }
                    }
                    .frame(width: 174, height: compact ? 60 : 80)
                    .background(fill, in: RoundedRectangle(cornerRadius: 18, style: .continuous))
                    .background(alignment: .bottom) {
                        RoundedRectangle(cornerRadius: 3).fill(fill)
                            .frame(width: 14, height: 14).rotationEffect(.degrees(45)).offset(y: 6)
                    }
                    Text(instruction).font(ChatTypography.body.weight(.semibold))
                        .foregroundStyle(.white).accessibilityIdentifier("im-recording-hint")
                }
                .position(x: w / 2, y: min(h * 0.51, y - (compact ? 105 : 156)))
                if target != .finishingEdit {
                    let width = min(208, w * 0.435)
                    choice(.cancel, "取消", width: width)
                        .position(x: w / 2 - width / 2 - w * 0.04, y: y)
                    choice(.edit, "滑到这里 转文字", width: width)
                        .position(x: w / 2 + width / 2 + w * 0.04, y: y)
                    RecordingArc().fill(Color(white: target == .send ? 0.82 : 0.55))
                        .overlay(alignment: .top) {
                            Image(systemName: "mic.fill").font(.title2)
                                .foregroundStyle(.black.opacity(0.72)).padding(.top, 26)
                        }
                        .frame(height: arcHeight).position(x: w / 2, y: h - arcHeight / 2)
                }
            }
        }
        // The original drag stays captured by its composer. Block new touches
        // from interacting with messages behind the recording controls.
        .contentShape(Rectangle())
    }

    private func choice(_ kind: VoiceTranscriptionTarget, _ label: String, width: CGFloat) -> some View {
        let active = target == kind
        let highlight = kind == .cancel ? AppAppearance.danger : AppAppearance.cloudAction
        return Text(label)
            .font(ChatTypography.body.weight(.medium)).lineLimit(1).minimumScaleFactor(0.72)
            .foregroundStyle(.white)
            .frame(width: width, height: 62)
            .background(active ? highlight : Color.white.opacity(0.18), in: Capsule())
            .overlay(Capsule().stroke(.white.opacity(active ? 0.55 : 0.12), lineWidth: 1))
            .rotationEffect(.degrees(kind == .cancel ? -10 : 10))
            .background(GeometryReader { proxy in
                Color.clear.preference(key: VoiceActionFramesKey.self, value: [kind: proxy.frame(in: .global)])
            })
    }
}

struct VoiceTranscriptionHighlightHost: View {
    @ObservedObject var presentation: VoiceTranscriptionPresentation

    var body: some View {
        Group {
            if let target = presentation.target, let levels = presentation.recordingLevels {
                VoiceHoldOverlay(levels: levels, target: target)
                    .transition(.opacity)
                    .onPreferenceChange(VoiceActionFramesKey.self) { presentation.actionFrames = $0 }
            } else if let target = presentation.target {
                VoiceTranscriptionHighlight(
                    target: target,
                    transcript: presentation.liveText,
                    gestureOrigin: presentation.gestureOrigin,
                    onCancel: { presentation.onCancel?() },
                    onEdit: { presentation.onEdit?() }
                )
                .transition(.asymmetric(
                    insertion: .opacity.combined(with: .scale(scale: 0.94)),
                    removal: .opacity))
                .onPreferenceChange(VoiceActionFramesKey.self) { presentation.actionFrames = $0 }
            }
        }
    }
}

private struct VoiceTranscriptionHighlight: View {
    let target: VoiceTranscriptionTarget
    let transcript: String
    let gestureOrigin: CGPoint?
    let onCancel: () -> Void
    let onEdit: () -> Void

    var body: some View {
        GeometryReader { geometry in
            let cardWidth = min(geometry.size.width - 32, 520)
            let fingerY = gestureOrigin.map {
                $0.y - geometry.frame(in: .global).minY
            } ?? geometry.size.height - 80
            // 操作目标与转写卡片各自定位：从输入框轻微上滑即可命中目标；
            // 卡片保持屏幕居中，自己的高度交给文字真实排版决定。
            let actionCenterY = min(
                max(fingerY - 160, geometry.safeAreaInsets.top + 26),
                geometry.size.height - geometry.safeAreaInsets.bottom - 26
            )
            ZStack(alignment: .top) {
                // 悬浮层只压暗背景，不参与 IM 或创作中心消息列表的尺寸计算。
                Color.black.opacity(0.25)
                    .ignoresSafeArea()
                    .allowsHitTesting(false)

                VStack(alignment: .leading, spacing: 8) {
                    HStack(spacing: 7) {
                        Image(systemName: "mic.fill")
                        Text(statusText)
                    }
                    .font(AppTypography.detail.weight(.medium))
                    .foregroundStyle(AppAppearance.onAccent.opacity(0.84))
                    Text(transcript.isEmpty ? "正在听，请说话…" : String(transcript.suffix(180)))
                        .font(AppTypography.markdownHeading(1).weight(.medium))
                        .foregroundStyle(AppAppearance.onAccent)
                        .frame(maxWidth: .infinity, maxHeight: .infinity,
                               alignment: .topLeading)
                        .lineLimit(8)
                        .truncationMode(.head)
                        .accessibilityIdentifier("voice-transcript")
                }
                .padding(16)
                .frame(width: cardWidth, alignment: .leading)
                .fixedSize(horizontal: false, vertical: true)
                .background(
                    RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                        .fill(AppAppearance.accent)
                )
                .overlay(RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
                    .allowsHitTesting(false))
                .position(x: geometry.size.width / 2, y: geometry.size.height / 2)
                .animation(.easeInOut(duration: 0.2), value: transcript)

                HStack(spacing: 92) {
                    voiceActionButton(
                        title: "取消",
                        systemImage: "xmark",
                        selected: target == .cancel,
                        selectedColor: AppAppearance.danger
                    )
                    voiceActionButton(
                        title: "编辑",
                        systemImage: "pencil",
                        selected: target == .edit || target == .finishingEdit,
                        selectedColor: AppAppearance.accent
                    )
                }
                .frame(width: cardWidth, height: 52)
                .position(x: geometry.size.width / 2, y: actionCenterY)
            }
        }
        .accessibilityElement(children: .contain)
    }

    /// 显示可点击且可通过拖动命中的语音操作目标。
    private func voiceActionButton(
        title: String,
        systemImage: String,
        selected: Bool,
        selectedColor: Color
    ) -> some View {
        Button(action: systemImage == "xmark" ? onCancel : onEdit) {
            Image(systemName: systemImage)
                .font(AppTypography.symbol(size: 20, weight: .semibold))
                .frame(width: 52, height: 52)
                .background(
                    Circle().fill(selected ? selectedColor : Color.black.opacity(0.65))
                )
                .overlay(
                    Circle().stroke(Color.white.opacity(selected ? 0.9 : 0.3), lineWidth: 1.5)
                )
            .foregroundStyle(selected ? AppAppearance.onAccent : Color.white)
            .background {
                GeometryReader { geometry in
                    Color.clear.preference(key: VoiceActionFramesKey.self,
                        value: [systemImage == "xmark" ? .cancel : .edit: geometry.frame(in: .global)])
                }
            }
            .scaleEffect(selected ? 1.12 : 1)
        }
        .buttonStyle(.plain)
        .accessibilityIdentifier(systemImage == "xmark" ? "voice-cancel" : "voice-edit")
        .accessibilityLabel(title)
        .disabled(target == .finishingSend || target == .finishingEdit)
    }

    private var statusText: String {
        switch target {
        case .send:
            return transcript.isEmpty ? "正在听，松手发送" : "松手发送"
        case .cancel:
            return "松手取消"
        case .edit:
            return "松手编辑"
        case .finishingSend:
            return "正在完成识别…"
        case .finishingEdit:
            return "正在准备编辑…"
        }
    }

}


// The same header owns title centering, back affordance and material in
// ordinary IM and in either entry to a workstation conversation.
struct ConversationPageHeader<Trailing: View>: View {
    let title: String
    let back: () -> Void
    @ViewBuilder let trailing: Trailing

    var body: some View {
        HStack(spacing: 10) {
            Button(action: back) {
                Image(systemName: "chevron.left")
                    .font(AppTypography.symbol(size: 18, weight: .semibold))
                    .frame(width: 36, height: 34)
            }
            .buttonStyle(.plain)
            .foregroundStyle(AppNavigationIconStyle.gradient)
            .accessibilityLabel("返回会话列表")
            Text(verbatim: title)
                .font(AppTypography.body.weight(.semibold))
                .foregroundStyle(AppAppearance.text)
                .lineLimit(1)
                .truncationMode(.middle)
                .frame(maxWidth: .infinity, alignment: .center)
                .accessibilityIdentifier("im-conversation-title")
            trailing
        }
        .padding(.horizontal, 10)
        .frame(height: RemoteIMBarMetrics.headerHeight)
        .remoteIMBarGeometryProbe("im-chat-header-frame")
        .remoteIMBarBackground(edges: .top, opacity: RemoteIMStyle.conversationBarOpacity)
        .overlay(alignment: .bottom) { RemoteIMBarSeparator() }
    }
}

private struct ChatDetailHeader: View {
    let contact: RemoteIMContact
    @Binding var activeContact: RemoteIMContact?
    @ObservedObject var session: RemoteDesktopSession
    let showRemoteDesktop: () -> Void
    var body: some View {
        ConversationPageHeader(title: contact.displayName, back: { activeContact = nil }) {
            RemoteComputerButton(session: session, contact: contact, showRemoteDesktop: showRemoteDesktop)
        }
    }
}

/// 消息列表只查本账号，私聊只查对方。发现和邀请共用同一个目标，避免发给另一账号。
private struct RemoteComputerButton: View {
    @ObservedObject var session: RemoteDesktopSession
    let contact: RemoteIMContact?
    let showRemoteDesktop: () -> Void
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var showRemoteDevices = false

    var body: some View {
        Button {
            if session.state.isActive {
                showRemoteDesktop()
            } else {
                showRemoteDevices = true
            }
        } label: {
            ZStack {
                Image(systemName: "display")
                    .font(AppTypography.symbol(size: 16, weight: .semibold))
                if session.state == .inviting || session.state == .connecting {
                    ProgressView()
                        .tint(remoteButtonColor)
                        .scaleEffect(0.65)
                        .offset(x: 12, y: -11)
                }
            }
            .frame(width: contact == nil ? 44 : 36, height: contact == nil ? 44 : 34)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .foregroundStyle(remoteButtonStyle)
        .background(remoteButtonBackground, in: RoundedRectangle(cornerRadius: 8))
        .disabled(!canUseRemoteButton)
        .accessibilityLabel(remoteButtonAccessibilityLabel)
        .accessibilityIdentifier(contact == nil ? "im-my-computer" : "chatRemoteDesktop")
        .sheet(isPresented: $showRemoteDevices, onDismiss: { session.cancelDeviceDiscovery() }) {
            let peerID = contact?.userID ?? appState.masterUserID
            AppSheetSurface {
                NavigationStack {
                    List {
                        Group {
                            if session.isDiscoveringDevices {
                                HStack { ProgressView(); Text("正在查找在线的电脑…") }
                            } else if let error = session.discoveryError {
                                Text(error).foregroundStyle(AppAppearance.secondary)
                            } else if session.discoveredDevices.isEmpty {
                                Text(contact == nil
                                    ? "未发现在线电脑。请在电脑上用当前账号登录 MaiChat，再刷新。"
                                    : "未发现对方的电脑。请确认对方已在电脑上登录 MaiChat 并保持在线，再刷新。")
                                    .foregroundStyle(AppAppearance.secondary)
                            }
                            ForEach(session.discoveredDevices, id: \.sourceDeviceID) { device in
                                Button {
                                    showRemoteDevices = false
                                    showRemoteDesktop()
                                    Task {
                                        await appState.requestRemoteDesktopView(peerUserID: peerID,
                                            targetDeviceID: device.sourceDeviceID)
                                    }
                                } label: {
                                    VStack(alignment: .leading, spacing: 4) {
                                        Label(device.deviceName.isEmpty ? "电脑" : device.deviceName,
                                            systemImage: "desktopcomputer")
                                        Text(device.platform + (device.available ? "" : " · 暂不可连接"))
                                            .font(.caption).foregroundStyle(AppAppearance.secondary)
                                    }
                                }.disabled(!device.available)
                            }
                        }
                        .listRowBackground(AppAppearance.panel)
                    }
                    .scrollContentBackground(.hidden)
                    .background(AppAppearance.groupedPage)
                    .navigationTitle(contact == nil ? "我的电脑" : "对方的电脑")
                    .navigationBarTitleDisplayMode(.inline)
                    .toolbar {
                        ToolbarItem(placement: .cancellationAction) {
                            Button("取消") { showRemoteDevices = false }
                        }
                        ToolbarItem(placement: .primaryAction) {
                            Button("刷新") { Task { await session.discoverDevices(peerUserID: peerID) } }
                        }
                    }
                    .task { await session.discoverDevices(peerUserID: peerID) }
                }
            }
        }
    }

    private var canUseRemoteButton: Bool {
        session.state.isActive ||
            (appState.connectionState == .connected && session.canStart)
    }

    // Pending/disabled colors still come from the existing state presentation.
    private var remoteButtonStyle: AnyShapeStyle {
        switch session.state {
        case .viewing:
            return AnyShapeStyle(AppNavigationIconStyle.gradient)
        case .idle, .failed:
            return canUseRemoteButton ? AnyShapeStyle(AppNavigationIconStyle.gradient) : AnyShapeStyle(remoteButtonColor)
        case .inviting, .connecting:
            return AnyShapeStyle(remoteButtonColor)
        }
    }

    private var remoteButtonColor: Color {
        switch session.state {
        case .inviting, .connecting:
            return AppAppearance.danger
        case .viewing:
            return AppAppearance.accent
        case .idle, .failed:
            return canUseRemoteButton ? AppAppearance.accent : RemoteIMStyle.textSecondary
        }
    }

    private var remoteButtonBackground: Color {
        switch session.state {
        case .inviting, .connecting:
            return AppAppearance.danger.opacity(0.12)
        case .viewing:
            return AppAppearance.accentSoft
        case .idle, .failed:
            return AppAppearance.panel
        }
    }

    private var remoteButtonAccessibilityLabel: String {
        switch session.state {
        case .inviting, .connecting:
            return "查看远程连接进度"
        case .viewing:
            return "进入远程桌面"
        case .idle, .failed:
            return contact.map { "远程控制 \($0.displayName)" } ?? "我的电脑"
        }
    }
}

struct RelationBadge: View {
    let text: String

    var body: some View {
        Text(text)
            .font(AppTypography.metadata.weight(.bold))
            .foregroundStyle(AppAppearance.accent)
            .padding(.horizontal, 8)
            .padding(.vertical, 4)
            .background(AppAppearance.accentSoft, in: Capsule())
    }
}

private enum MessageTimelineItem: Identifiable {
    case message(RemoteIMMessage)
    case toolGroup(RemoteIMToolMessageGroup)
    case activity(RemoteIMActivitySignal)
    var id: String {
        switch self {
        case .message(let message): return message.id.uuidString
        case .toolGroup(let group): return "tool-group-" + group.id.uuidString
        case .activity(let signal): return "activity-" + signal.activityID
        }
    }
}

/// 只在用户展开/收起工具组时保留标题的可视位置，不接管手势或最新消息跟随。
/// 跨页补齐可能改变首 UUID，按任一已有成员复用同一个位置标记。
@MainActor
private final class RemoteIMToolHeaderPositions: ObservableObject {
    private var positions: [UUID: RemoteIMToolHeaderPosition] = [:]

    func position(for group: RemoteIMToolMessageGroup) -> RemoteIMToolHeaderPosition {
        let members = Set(group.messages.map(\.id))
        let position = group.messages.compactMap { positions[$0.id] }
            .first(where: { !$0.members.isDisjoint(with: members) })
            ?? RemoteIMToolHeaderPosition()
        // 中途插入普通正文会拆开原组；拆开的两段不能共用同一个几何标记。
        position.members = members
        for message in group.messages { positions[message.id] = position }
        return position
    }
}

@MainActor
private final class RemoteIMToolHeaderPosition {
    final class Snapshot {
        weak var scrollView: UIScrollView?
        let viewportTop: CGFloat
        var alignment: UnitPoint {
            guard let scrollView else { return .top }
            let inset = scrollView.adjustedContentInset
            let range = scrollView.bounds.height - inset.top - inset.bottom - headerHeight
            return UnitPoint(x: 0.5, y: min(1, max(0, (viewportTop - inset.top) / max(1, range))))
        }
        let headerHeight: CGFloat
        init(scrollView: UIScrollView, viewportTop: CGFloat, headerHeight: CGFloat) {
            self.headerHeight = headerHeight
            self.scrollView = scrollView
            self.viewportTop = viewportTop
        }
    }

    weak var marker: UIView?
    var members = Set<UUID>()

    private var scrollView: UIScrollView? {
        var ancestor = marker?.superview
        while let view = ancestor {
            if let scrollView = view as? UIScrollView { return scrollView }
            ancestor = view.superview
        }
        return nil
    }

    func capture() -> Snapshot? {
        guard let marker, let scrollView else { return nil }
        let top = marker.convert(.zero, to: scrollView).y - scrollView.contentOffset.y
        return Snapshot(scrollView: scrollView, viewportTop: top, headerHeight: marker.bounds.height)
    }

    func restore(_ snapshot: Snapshot?) {
        guard let snapshot, let marker, let scrollView,
              snapshot.scrollView === scrollView, scrollView.window != nil,
              !scrollView.isDragging, !scrollView.isDecelerating else { return }
        scrollView.layoutIfNeeded()
        let minimum = -scrollView.adjustedContentInset.top
        let maximum = max(minimum, scrollView.contentSize.height - scrollView.bounds.height
                          + scrollView.adjustedContentInset.bottom)
        let desired = marker.convert(.zero, to: scrollView).y - snapshot.viewportTop
        scrollView.setContentOffset(CGPoint(x: scrollView.contentOffset.x,
                                           y: min(maximum, max(minimum, desired))), animated: false)
    }
}

private struct RemoteIMToolHeaderPositionReader: UIViewRepresentable {
    let position: RemoteIMToolHeaderPosition

    func makeUIView(context: Context) -> UIView {
        let marker = UIView(frame: .zero)
        marker.isUserInteractionEnabled = false
        position.marker = marker
        return marker
    }

    func updateUIView(_ view: UIView, context: Context) { position.marker = view }
}

private struct IMConversationMessages: View {
    let peerUserID: String
    let messages: [RemoteIMMessage]
    let peerRelation: RemoteIMContactRelation
    // Studio supplies its own authenticated turn. Both sources use the same
    // timeline row, spacing, scrolling and keyboard behavior.
    var studioActivity: RemoteIMActivitySignal? = nil
    var isStudio = false
    @StateObject private var scrollIntent = MessageScrollIntent()
    let searchTargetMessageID: UUID?
    let hasEarlierMessages: Bool
    let hasNewerMessages: Bool
    let selectingMessageID: UUID?
    let finishSelectingText: () -> Void
    let dismissAttachmentPanel: () -> Void
    let presentImagePreview: (RemoteIMImagePreviewItem, CGSize, WindowFrameSnapshot?, UIImage?) -> Void
    let showMessageActions: (RemoteIMMessage, CGRect) -> Void
    let replyToMessage: (RemoteIMMessage) -> Void
    let openQuote: (RemoteIMQuote) -> Void
    let loadEarlierMessages: () async -> Void
    let returnToLatestMessages: () -> Void
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var filePreviewItem: RemoteIMFilePreviewItem?
    @State private var isVisible = false
    @State private var messageActionEpoch: UInt64 = 0
    // 组只是消息行的投影。成员 UUID 让补入更早记录后仍能保留展开，
    // 卡片详情和输出页数由列表持有，收起整组不会销毁用户的阅读状态。
    @State private var expandedToolMessageIDs = Set<UUID>()
    @State private var toolCardPresentations: [UUID: RemoteIMToolCardPresentation] = [:]
    @StateObject private var toolHeaderPositions = RemoteIMToolHeaderPositions()
    @State private var pendingToolAnchor: (position: RemoteIMToolHeaderPosition,
        snapshot: RemoteIMToolHeaderPosition.Snapshot?, headerID: UUID, generation: Int, preserveTop: Bool)?

    @EnvironmentObject private var navigationArrival: ChatNavigationArrival
    @State private var lastLoggedHistoryCount = -1

    private var approvalDecisionStates: [String: ApprovalDecisionDisplayState] {
        var states: [String: ApprovalDecisionDisplayState] = [:]
        for message in messages {
            guard let decision = message.approvalDecision else { continue }
            let token = decision.token
            if decision.action == .autoDeclined {
                states[token] = .autoDeclined
            } else if decision.action == .resolved, states[token] != .autoDeclined {
                states[token] = .resolved
            } else if states[token] == .resolved || states[token] == .autoDeclined {
                continue
            } else if message.status == .sent {
                states[token] = .sent
            } else if message.status == .pending, states[token] != .sent {
                states[token] = .sending
            }
        }
        return states
    }

    var body: some View {
        let decisionStates = approvalDecisionStates
        let activity = studioActivity ?? appState.activity(with: peerUserID)
        let timeline: [MessageTimelineItem] = RemoteIMToolTimelineProjection.items(messages).map { item in
            switch item {
            case .message(let message): return .message(message)
            case .toolGroup(let group): return .toolGroup(group)
            }
        }
            + (activity.map { [.activity($0)] } ?? [])
        let owner = appState.remoteDiagnosticsIdentity + "|" + peerUserID
        let folded = timeline.count < messages.count + (activity == nil ? 0 : 1)
        ConversationTimeline(
            items: timeline, conversation: owner, accessibilityID: "im-message-timeline",
            intent: scrollIntent,
            history: ConversationHistoryPage(
                scope: owner + "|" + String(messageActionEpoch),
                head: messages.first?.id.uuidString ?? "", hasEarlier: hasEarlierMessages,
                fillShortPage: folded && !hasNewerMessages && pendingToolAnchor == nil,
                load: { await loadEarlierMessages() }),
            active: isVisible, readingTarget: searchTargetMessageID != nil,
            interactionAccount: appState.remoteDiagnosticsAccountTag,
            ownsKeyboard: { !navigationArrival.isReturning && navigationArrival.composerView?.isFirstResponder == true },
            dismissInput: { window in
                dismissAttachmentPanel()
                dismissKeyboard(in: window)
                if selectingMessageID != nil { finishSelectingText() }
            },
            anchorKeys: { item in
                // 工具组的多个成员锚定同一个标题，活动状态不属于历史记录。
                if case .message = item { return [item.id] }
                return []
            },
            dividesRow: { item in
                if case .message = item { return true }
                return false
            },
            header: { EmptyView() },
            row: { item in
                switch item {
                case .activity(let signal):
                    RemoteIMActivityBubble(signal: signal)
                case .message(let message):
                    messageRow(message, decisionStates: decisionStates)
                case .toolGroup(let group):
                    toolGroupRow(group, decisionStates: decisionStates)
                }
            },
            footer: { EmptyView() },
            overlay: { proxy in navigationControls(proxy) }
        )
        .background(AppAppearance.color(0xffffff, AppTypographyTokens.panelDarkColor),
                    ignoresSafeAreaEdges: [])
        .onAppear {
            messageActionEpoch &+= 1
            isVisible = true
            navigationArrival.scrollIntent = scrollIntent
            recordHistoryLayout()
        }
        .onDisappear {
            messageActionEpoch &+= 1
            isVisible = false
        }
        .onChange(of: messages.count) { _ in recordHistoryLayout() }
        .onChange(of: appState.locallyQueuedMessageID) { id in
            // onChange 闭包可能捕获上一轮视图的消息数组；
            // 这里必须向当前状态模型核对，不能相信旧数组快照。
            guard isVisible, !navigationArrival.isReturning, let id,
                  appState.chatState.message(id: id)?.toUserID == peerUserID else { return }
            scrollIntent.requestLatest()
        }
        .fullScreenCover(item: $filePreviewItem) { item in
            FullScreenFilePreviewView(item: item) {
                filePreviewItem = nil
            }
        }
    }

    // 搜索命中、折叠工具标题和交互返回属于 IM 导航，普通键盘和滚动逻辑不依赖它们。
    private func navigationControls(_ proxy: ScrollViewProxy) -> some View {
        Color.clear.allowsHitTesting(false)
            .overlay(alignment: .topTrailing) {
#if DEBUG && targetEnvironment(simulator)
                if ProcessInfo.processInfo.environment["MAICHAT_IM_REVERSE_INCOMING"] == "1" {
                    VStack {
                        Text(scrollIntent.userBrowsedHistory ? "history" : "latest")
                            .accessibilityIdentifier("owned-private-reading-mode")
                        Text(navigationArrival.hasArrived ? "ready" : "arriving")
                            .accessibilityIdentifier("owned-private-arrival")
                    }.font(.caption2).allowsHitTesting(false).padding(.top, 60)
                }
#endif
            }
            .overlay(alignment: .bottomTrailing) {
                if hasNewerMessages {
                    ReturnToLatestButton(title: "回到最新消息") {
                        scrollIntent.anchors.cancelPendingPrepend()
                        returnToLatestMessages()
                    }
                }
            }
            .onChange(of: expandedToolMessageIDs) { _ in
                // 补齐历史后，组首 UUID 和位置标记都可能更换。等展开状态进入
                // 新一轮布局才恢复，避免在旧的短列表上把偏移量截为零。
                guard let anchor = pendingToolAnchor else { return }
                pendingToolAnchor = nil
                DispatchQueue.main.async {
                    guard isVisible, scrollIntent.isCurrent(anchor.generation) else { return }
                    // SwiftUI 也要锚定补齐后的标题。仅设置 UIKit 偏移会被短页
                    // 首次变为可滚动时的默认底部位置覆盖。
                    var transaction = Transaction(animation: nil)
                    transaction.disablesAnimations = true
                    withTransaction(transaction) {
                        if anchor.preserveTop && messages.first?.id == anchor.headerID {
                            // 第一组上方也有内容边距，直接对齐标题会丢掉这段距离。
                            proxy.scrollTo(ConversationTimelineAnchor.content, anchor: .top)
                        } else {
                            proxy.scrollTo("tool-group-header-" + anchor.headerID.uuidString,
                                           anchor: anchor.snapshot?.alignment ?? .top)
                        }
                    }
                    anchor.position.restore(anchor.snapshot)
                }
            }
            .onChange(of: hasNewerMessages) { showingOlderWindow in
                guard !showingOlderWindow, isVisible,
                      let latestID = messages.last?.id else { return }
                scrollIntent.followLatest()
                DispatchQueue.main.async {
                    var transaction = Transaction(animation: nil)
                    transaction.disablesAnimations = true
                    withTransaction(transaction) {
                        scrollToReadingAnchor(latestID, proxy: proxy, anchor: .bottom)
                    }
                }
            }
            .onChange(of: searchTargetMessageID) { targetID in
                _ = scrollToSearchTarget(proxy: proxy, targetID: targetID)
            }
            .onChange(of: navigationArrival.hasArrived) { arrived in
                guard arrived else { return }
                if !scrollToSearchTarget(proxy: proxy, targetID: searchTargetMessageID) {
                    // Initial navigation may finish after the user's first
                    // pan. Do not turn that newer intent back into "latest".
                    guard !scrollIntent.hasUserInteraction(account: appState.remoteDiagnosticsAccountTag) else { return }
                    // The initial bottom anchor and geometry reader already positioned
                    // the padded timeline. Scrolling to the last bubble again at didShow
                    // would remove its bottom inset in a second visible step.
                    guard MessageInitialScrollAnchor.requiresDeferredPositioning else { return }
                    scrollIntent.requestLatest()
                }
            }
    }

    private func toolCardBinding(for messageID: UUID) -> Binding<RemoteIMToolCardPresentation> {
        Binding(
            get: { toolCardPresentations[messageID] ?? RemoteIMToolCardPresentation() },
            set: {
                scrollIntent.userDidScroll()
                toolCardPresentations[messageID] = $0
            }
        )
    }

    private func isToolGroupExpanded(_ group: RemoteIMToolMessageGroup) -> Bool {
        group.messages.contains { expandedToolMessageIDs.contains($0.id) }
    }

    @ViewBuilder
    private func toolGroupRow(_ group: RemoteIMToolMessageGroup,
                              decisionStates: [String: ApprovalDecisionDisplayState]) -> some View {
        let expanded = isToolGroupExpanded(group)
        VStack(alignment: .leading, spacing: 14) {
            RemoteIMToolGroupHeader(group: group, expanded: expanded) {
                toggleToolGroup(group)
            }
            .padding(.horizontal, MessageBubbleMetrics.textHorizontalInset)
            .background(RemoteIMToolHeaderPositionReader(position: toolHeaderPositions.position(for: group)))
            .background(MessageHistoryRowMarker(anchors: scrollIntent.anchors, keys: group.messages.map { $0.id.uuidString }))
            .id("tool-group-header-" + group.id.uuidString)
            if expanded {
                ForEach(group.messages) { message in
                    messageRow(message, decisionStates: decisionStates)
                        .messageDivider(visible: message.id != messages.first?.id)
                }
            }
        }
    }

    private func toggleToolGroup(_ group: RemoteIMToolMessageGroup) {
        let members = Set(group.messages.map(\.id))
        // 点击详情属于主动阅读，新的输出与跨页补齐不能把用户带回最新消息。
        scrollIntent.userDidScroll()
        let generation = scrollIntent.beginPositioning()
        let position = toolHeaderPositions.position(for: group)
        let snapshot = position.capture()
        // 自动补页会换掉组首 ID，旧标题标记可能已释放。短页以整个内容顶部为锚。
        let preserveTop = scrollIntent.viewport.contentFits && group.id == messages.first?.id
        if isToolGroupExpanded(group) {
            pendingToolAnchor = (position, snapshot, group.id, generation, preserveTop)
            expandedToolMessageIDs.subtract(members)
            return
        }
        guard let first = group.messages.first else { return }
        // 已知run只开放内存窗口，展开反馈同步完成；滚动校正失效不能取消用户的展开意图。
        appState.revealToolRun(containing: first.id, with: peerUserID)
        let current = toolGroup(containing: first.id)
        pendingToolAnchor = (position, snapshot, current?.id ?? group.id, generation, preserveTop)
        expandedToolMessageIDs.formUnion(current?.messages.map(\.id) ?? group.messages.map(\.id))
    }

    private func toolGroup(containing messageID: UUID) -> RemoteIMToolMessageGroup? {
        for item in RemoteIMToolTimelineProjection.items(appState.visibleMessages(with: peerUserID)) {
            if case .toolGroup(let group) = item, group.messages.contains(where: { $0.id == messageID }) {
                return group
            }
        }
        return nil
    }

    private func scrollToReadingAnchor(_ messageID: UUID, proxy: ScrollViewProxy, anchor: UnitPoint) {
        if let group = toolGroup(containing: messageID), !isToolGroupExpanded(group) {
            proxy.scrollTo("tool-group-header-" + group.id.uuidString, anchor: anchor)
        } else {
            proxy.scrollTo(messageID, anchor: anchor)
        }
    }

    @ViewBuilder
    private func messageRow(_ message: RemoteIMMessage,
                            decisionStates: [String: ApprovalDecisionDisplayState]) -> some View {
        let epoch = messageActionEpoch
        let bubble = MessageBubbleView(
            appState: appState,
            identity: appState.remoteDiagnosticsIdentity,
            message: message,
            sourceBindingID: peerUserID + "|" + String(epoch),
            sourceIsCurrent: { isVisible && messageActionEpoch == epoch },
            toolPresentation: toolCardBinding(for: message.id),
            approvalDecisionState: message.approvalRequest.map {
                decisionStates[$0.token] ?? .available
            } ?? .available,
            isVideoDownloading: appState.isVideoDownloading(
                remoteID: message.remoteID,
                localPath: message.videoAttachment?.localPath ?? ""
            ),
            previewImage: { imageSize, sourceSnapshot, thumbnailImage in
                guard let nextItem = RemoteIMImagePreviewPolicy.previewItem(
                    for: message
                ) else { return }
                presentImagePreview(nextItem, imageSize, sourceSnapshot,
                                    thumbnailImage)
            },
            previewVideo: {
                if let item = RemoteIMVideoPreviewPolicy.previewItem(for: message) {
                    let selected = MaiMediaItem(kind: .video,
                                                path: item.localFilePath)
                    let sequence = MaiMediaSequence(
                        selected: selected,
                        items: MaiConversationMedia.items(in: messages))
                    appState.agentVideoPresentation = MaiFfplayPresentation(
                        sequence: sequence)
                }
            },
            previewFile: {
                filePreviewItem = RemoteIMFilePreviewItem(message: message)
            },
            isSelectingText: selectingMessageID == message.id,
            finishSelectingText: finishSelectingText,
            showActions: { sourceFrame in
                showMessageActions(message, sourceFrame)
            },
            reply: { replyToMessage(message) },
            openQuote: openQuote
        )
        Group {
            if message.toolCard == nil && message.approvalRequest == nil && message.approvalDecision == nil &&
                message.voiceAttachment == nil && message.videoAttachment == nil &&
                message.fileAttachment == nil && message.imageAttachment == nil {
                StableIMTextRow(bubble: bubble).equatable()
            } else {
                bubble
            }
        }
            .padding(searchTargetMessageID == message.id ? 4 : 0)
            .overlay {
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .stroke(
                        searchTargetMessageID == message.id
                            ? AppAppearance.danger
                            : Color.clear,
                        lineWidth: 2
                    )
            }
            // 搜索和引用仍使用原始 UUID，外层时间线标识用于分组与翻页。
            .id(message.id)
            .onAppear {
                let owner = appState.chatState.ownerUserID
                guard message.fromUserID == owner || message.toUserID == owner else { return }
                let peer = message.direction == .incoming ? message.fromUserID : message.toUserID
                AppDiagnosticLog.shared.record(
                    level: .debug, category: "remote-im-ui", event: "row-presented",
                    fields: [
                        "account": appState.remoteDiagnosticsAccountTag,
                        "peer": DiagnosticLogPrivacy.stableTag(peer, prefix: "u"),
                        "message": DiagnosticLogPrivacy.stableTag(
                            message.remoteID ?? message.id.uuidString, prefix: "m"),
                        "text_bytes": String(message.text.utf8.count),
                    ])
            }
    }

    private func recordHistoryLayout() {
        guard messages.count != lastLoggedHistoryCount, let message = messages.last else { return }
        let owner = appState.chatState.ownerUserID
        guard message.fromUserID == owner || message.toUserID == owner else { return }
        lastLoggedHistoryCount = messages.count
        let peer = message.direction == .incoming ? message.fromUserID : message.toUserID
        AppDiagnosticLog.shared.record(level: .info, category: "remote-im-ui", event: "history-layout", fields: [
            "account": appState.remoteDiagnosticsAccountTag,
            "peer": DiagnosticLogPrivacy.stableTag(peer, prefix: "u"),
            "layout": "paged-measured-stack", "loaded_messages": String(messages.count)
        ])
    }

    @discardableResult
    private func scrollToSearchTarget(proxy: ScrollViewProxy, targetID: UUID?) -> Bool {
        // Studio rows live in StudioInbox, outside the ordinary IM store.
        guard let targetID else { return false }
        let source = isStudio ? messages : appState.chatState.messages(with: peerUserID)
        guard source.contains(where: { $0.id == targetID }) else { return false }
        let generation = scrollIntent.beginPositioning()
        Task { @MainActor in
            // 引用可能指向折叠组中的任意成员，也可能跨过当前的 36 条窗口。
            // 先补齐并展开同一运行，再让原来的消息 UUID 定位到真实消息行。
            if !isStudio { appState.revealToolRun(containing: targetID, with: peerUserID) }
            guard isVisible, scrollIntent.isCurrent(generation) else { return }
            scrollIntent.anchors.cancelPendingPrepend()
            if let group = toolGroup(containing: targetID) {
                expandedToolMessageIDs.formUnion(group.messages.map(\.id))
            }
            DispatchQueue.main.async {
                guard isVisible, scrollIntent.isCurrent(generation) else { return }
                withAnimation(.easeOut(duration: 0.2)) {
                    proxy.scrollTo(targetID, anchor: .center)
                }
            }
        }
        return true
    }
}

private typealias RemoteIMToolCardPresentation = ConversationToolCardState

private struct RemoteIMToolGroupHeader: View {
    let group: RemoteIMToolMessageGroup
    let expanded: Bool
    let toggle: () -> Void

    var body: some View {
        ConversationToolGroupHeader(id: "im-tool-group-" + group.id.uuidString,
            title: group.summary, incomplete: group.messages.contains { $0.toolCard?.incomplete == true },
            expanded: expanded, toggle: toggle)
    }

}

private struct RemoteIMActivityBubble: View {
    let signal: RemoteIMActivitySignal

    var body: some View {
        HStack(spacing: signal.kind == .humanTyping ? 7 : 9) {
            if signal.kind == .humanTyping {
                TimelineView(.animation(minimumInterval: 0.32)) { context in
                    let phase = Int(context.date.timeIntervalSinceReferenceDate / 0.32) % 3
                    HStack(spacing: 5) {
                        ForEach(0..<3, id: \.self) { index in
                            Circle()
                                .fill(AppAppearance.accent)
                                .frame(width: 7, height: 7)
                                .opacity(index == phase ? 1 : 0.38)
                                .scaleEffect(index == phase ? 1.12 : 0.92)
                        }
                    }
                }
                .accessibilityElement(children: .ignore)
                .accessibilityLabel("对方正在输入")
            } else {
                ConversationMachineActivity(kind: signal.kind,
                    startedAt: signal.startedAtMilliseconds, taskStartedAt: signal.taskStartedAtMilliseconds)
            }
        }
        .padding(.horizontal, signal.kind == .humanTyping ? 14 : 12)
        .frame(height: 42)
        .frame(maxWidth: .infinity, alignment: .leading)
    }
}

// Keep the clock in the status line. A tick must never invalidate the whole
// timeline or repeat Markdown preparation while a tool is running.
struct ConversationMachineActivity: View {
    let kind: RemoteIMActivityKind
    let startedAt: Int64
    let taskStartedAt: Int64

    var body: some View {
        TimelineView(.periodic(from: .now, by: 1)) { context in
            HStack(spacing: 9) {
                ProgressView()
                    .progressViewStyle(.circular)
                    .tint(AppAppearance.accent)
                    .scaleEffect(0.72)
                    .accessibilityHidden(true)
                Text(machineStatusText(at: context.date))
                    .font(AppTypography.metadata.weight(.semibold))
                    .foregroundStyle(AppAppearance.accent)
                    .lineLimit(1)
                    .minimumScaleFactor(0.8)
            }
        }
    }

    private func machineStatusText(at date: Date) -> String {
        let startedAt = Date(timeIntervalSince1970: TimeInterval(self.startedAt) / 1_000)
        let taskStartedAt = Date(timeIntervalSince1970: TimeInterval(self.taskStartedAt) / 1_000)
        let elapsed = max(0, Int(date.timeIntervalSince(startedAt)))
        let taskElapsed = max(elapsed, Int(date.timeIntervalSince(taskStartedAt)))
        let title: String
        switch kind {
        case .machineThinking: title = "思考中"
        case .machineTool: title = "正在使用工具"
        case .machineWaiting: title = "等待确认"
        case .machineWorking: title = "正在执行"
        case .humanTyping: return ""
        }
        let phaseDuration = RemoteIMActivityDurationFormatter.text(seconds: elapsed)
        let taskDuration = RemoteIMActivityDurationFormatter.text(seconds: taskElapsed)
        return "\(title)\(phaseDuration)，任务总耗时\(taskDuration)"
    }
}

@MainActor
private func dismissKeyboard(in window: UIWindow?) {
    let didEndEditing = window?.endEditing(true) ?? false
    if !didEndEditing {
        UIApplication.shared.sendAction(
            #selector(UIResponder.resignFirstResponder),
            to: nil,
            from: nil,
            for: nil
        )
    }
}

@MainActor
private func dismissKeyboard() {
    let activeWindow = UIApplication.shared.connectedScenes
        .compactMap { $0 as? UIWindowScene }
        .filter { $0.activationState == .foregroundActive }
        .flatMap(\.windows)
        .first(where: \.isKeyWindow)
    dismissKeyboard(in: activeWindow)
}

// 列表已订阅账号状态。纯文本行的回调只绑定该条消息及当前会话，
// 翻页时同一代际、同一内容和选区可复用。工具、媒体和审批仍走动态刷新。
private struct StableIMTextRow: View, Equatable {
    let bubble: MessageBubbleView
    nonisolated static func == (lhs: Self, rhs: Self) -> Bool {
        let a = lhs.bubble, b = rhs.bubble
        return a.appState === b.appState && a.identity == b.identity &&
            a.sourceBindingID == b.sourceBindingID && a.isSelectingText == b.isSelectingText &&
            a.message == b.message
    }
    var body: some View { bubble }
}

private struct MessageBubbleView: View {
    let appState: RemoteIMAppState
    let identity: String
    let message: RemoteIMMessage
    let sourceBindingID: String
    let sourceIsCurrent: @MainActor () -> Bool
    @Binding var toolPresentation: RemoteIMToolCardPresentation
    let approvalDecisionState: ApprovalDecisionDisplayState
    let isVideoDownloading: Bool
    let previewImage: (CGSize, WindowFrameSnapshot?, UIImage?) -> Void
    let previewVideo: () -> Void
    let previewFile: () -> Void
    let isSelectingText: Bool
    let finishSelectingText: () -> Void
    let showActions: (CGRect) -> Void
    let reply: () -> Void
    let openQuote: (RemoteIMQuote) -> Void
    // Only old or incomplete deliveries need a read on expansion. Successful
    // snapshots are saved by StudioInbox and rendered by the ordinary IM path.
    @State private var commandRead: UUID?
    @State private var commandDetails: StudioCommandDetail?
    @State private var commandUnavailable = false

    private func toggleCommandDetails(_ open: Bool) {
        commandRead = nil
        commandDetails = nil
        commandUnavailable = false
        guard open, let card = message.toolCard, card.toolType == "commandExecution", card.command == nil,
              sourceBindingID.hasPrefix("studio/"), sourceIsCurrent() else { return }
        let inbox = appState.studioInbox
        let revision = UUID()
        commandRead = revision
        Task { @MainActor in
            let result = try? await inbox.commandDetail(message: message.id, turn: card.turnID, card: card.canonicalJSON)
            guard commandRead == revision else { return }
            commandRead = nil
            guard toolPresentation.showsDetails, sourceIsCurrent(),
                  identity == appState.remoteDiagnosticsIdentity else { return }
            commandDetails = result
            commandUnavailable = result == nil
        }
    }

    @State private var preparedPages: [String] = []
    @State private var preparedToolRevision = ""
    @State private var previewRevision: UInt64 = 0

    private var toolRevision: String {
        guard let card = message.toolCard else { return "" }
        return card.cardKey + ":" + String(card.lastSequence) + (card.command == nil ? "" : ":command")
    }

    private var presentation: ConversationMessagePresentation {
        var value = ConversationMessagePresentation(id: message.id.uuidString, messageID: message.remoteID ?? message.id.uuidString,
            outgoing: message.direction == .outgoing, text: message.text,
            originalText: RemoteIMMessageCopyPolicy.selectionText(for: message),
            timestamp: RemoteIMTimestampTextPolicy.displayText(for: message.createdAt), deliveryFailed: message.status == .failed)
        if let quote = message.quote {
            value.quote = .init(targetID: quote.messageID, sender: quote.senderID, digest: quote.digest)
        }
        applyIMMedia(message,to:&value)
        if let request = message.approvalRequest {
            let state: ConversationMessagePresentation.Permission.State
            switch approvalDecisionState {
            case .available: state = .available
            case .sending: state = .sending
            case .sent: state = .sent
            case .resolved: state = .resolved
            case .autoDeclined: state = .declined
            }
            let choices = request.actions.map { action in
                ConversationMessagePresentation.Permission.Choice(id: action.rawValue, title: action.title,
                    kind: action == .reject ? .reject : action == .approvePrefix ? .remember : .approve)
            }
            value.content = .permission(.init(targetID: request.token, choices: choices, state: state))
        } else if let card = message.toolCard, message.approvalDecision == nil {
            let phase = card.phase.lowercased()
            let status = card.failed ? "失败" : card.running ? "运行中" : phase == "pending" ? "等待授权"
                : phase == "declined" ? "已拒绝"
                : ["cancelled", "canceled", "interrupted"].contains(phase) ? "已中止" : card.completed ? "已完成" : "状态未知"
            let ready = preparedToolRevision == toolRevision
            let detail = card.command == nil ? commandDetails : nil
            let command = detail?.command ?? card.command
            value.content = .tool(.init(partID: card.cardKey, name: card.toolName, status: status,
                running: card.running, failed: card.failed, pending: phase == "pending", completed: card.completed,
                incomplete: card.incomplete, truncated: card.outputTruncated || detail?.truncated == true,
                metadata: card.displayFields.metadata,
                fields: [.input: .init(text: command ?? card.displayFields.parameters, loading: commandRead != nil,
                                      loaded: commandRead == nil && !commandUnavailable, error: commandUnavailable ? "命令详情暂不可用，重新展开可重试" : nil),
                         .workingDirectory: .init(text: card.displayFields.workingDirectory ?? ""),
                         .output: .init(loading: !ready, loaded: ready), .error: .init(text: card.displayFields.error)],
                capturedOutputPages: detail.map { ConversationCapturedOutput.pages($0.output) } ?? (ready ? preparedPages : []),
                sourceRevision: toolRevision, command: detail?.truncated == true || card.outputTruncated ? nil : command))
        }
        if message.imageAttachment != nil || message.videoAttachment != nil || message.voiceAttachment != nil || message.fileAttachment != nil {
            let caption = message.fileAttachment == nil ? message.text : (message.mediaCaption ?? message.text)
            let clean = caption.trimmingCharacters(in: .whitespacesAndNewlines)
            value.text = clean.hasPrefix("[图片消息]") || clean.hasPrefix("[视频消息") || clean.hasPrefix("[语音消息") ||
                clean.hasPrefix("[文件消息]") || (message.fileAttachment.map { clean == "[文件] " + $0.fileName } ?? false) ? "" : caption
        }
        return value
    }

    var body: some View {
        let current = { @MainActor in appState.remoteDiagnosticsIdentity == identity && sourceIsCurrent() }
        var actions = ConversationMessageActions(bindingID: identity + "|" + sourceBindingID + "|" + message.id.uuidString, isCurrent: current)
        actions.mediaOwnerID = appState.chatState.ownerUserID + "|" + message.fromUserID + "|" + message.toUserID
        actions.showMenu = showActions
        actions.reply = reply
        actions.previewImage = { size, frame, image, _ in previewImage(size, frame, image) }
        actions.previewVideo = previewVideo
        actions.previewFile = {
            previewRevision &+= 1
            previewFile()
        }
        actions.isVideoDownloading = isVideoDownloading
        actions.openQuote = { target in
            if let quote = message.quote, quote.messageID == target { openQuote(quote) }
        }
        if appState.canRetryMessage(message) {
            actions.retry = { Task { await appState.retryMessage(message.id) } }
        }
        actions.decidePermission = { target, key in
            guard current(), let request = message.approvalRequest, request.token == target,
                  let action = request.actions.first(where: { $0.rawValue == key }) else { return false }
            return await appState.sendApprovalDecision(action, for: request)
        }
        let request = message.fileAttachment.map {
            DocumentFileCardRequest(attachment: $0, owner: appState.chatState.ownerUserID, messageID: message.id)
        }
        return ConversationMessageView(value: presentation, actions: actions, toolState: $toolPresentation,
            document: request, mediaRevision: appState.mediaFileRevision &+ previewRevision,
            selectingText: isSelectingText, finishSelecting: finishSelectingText)
        .onChange(of: toolPresentation.showsDetails) { toggleCommandDetails($0) }
        .onChange(of: toolRevision) { _ in
            if message.toolCard?.command != nil { toggleCommandDetails(false) }
        }
        .onDisappear { toggleCommandDetails(false) }
        .task(id: toolRevision) {
            guard let card = message.toolCard else { return }
            let revision = toolRevision
            let pages = try? await RemoteIMBackgroundWork.parse {
                ConversationCapturedOutput.pages(card.output)
            }
            guard !Task.isCancelled, current(), let pages else { return }
            preparedPages = pages; preparedToolRevision = revision
        }
    }
}

private enum ApprovalDecisionDisplayState {
    case available
    case sending
    case sent
    case resolved
    case autoDeclined
}

struct MessageActionDialog: View {
    let sourceFrame: CGRect
    let dismiss: () -> Void
    let reply: (() -> Void)?
    let selectCopy: (() -> Void)?
    let forward: (() -> Void)?
    let copyAll: (() -> Void)?
    let canReport: Bool
    let report: (() -> Void)?
    var copyRaw: (() -> Void)? = nil
    var recall: (() -> Void)? = nil

    var body: some View {
        GeometryReader { geometry in
            let panelWidth = min(CGFloat(344), max(268, geometry.size.width - 48))
            let showAbove = sourceFrame.minY > 116
            let centerX = min(
                max(sourceFrame.midX, panelWidth / 2 + 16),
                geometry.size.width - panelWidth / 2 - 16
            )
            let centerY = showAbove
                ? max(58, sourceFrame.minY - 50)
                : min(geometry.size.height - 58, sourceFrame.maxY + 50)

            ZStack {
                Color.clear
                    .contentShape(Rectangle())
                    .onTapGesture(perform: dismiss)

                VStack(spacing: 0) {
                    if !showAbove {
                        MessageActionPointer()
                            .fill(AppAppearance.panel)
                            .frame(width: 20, height: 9)
                            .rotationEffect(.degrees(180))
                    }

                    HStack(spacing: 0) {
                        if let reply { actionButton(title: "引用", systemImage: "quote.opening", action: reply) }
                        if let selectCopy { actionButton(title: "选择", systemImage: "text.cursor", action: selectCopy) }
                        if let forward { actionButton(title: "转发", systemImage: "arrowshape.turn.up.right", action: forward) }
                        if let copyAll { actionButton(title: "复制", systemImage: "doc.on.doc", action: copyAll) }
                        if let copyRaw { actionButton(title: "原文", systemImage: "doc.text", action: copyRaw) }
                        if let recall { actionButton(title:"撤回",systemImage:"arrow.uturn.backward",action:recall) }
                        if canReport, let report {
                            actionButton(
                                title: "举报",
                                systemImage: "exclamationmark.bubble",
                                action: report
                            )
                        }
                    }
                    .frame(width: panelWidth, height: 74)
                    .background(
                        AppAppearance.panel,
                        in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(14), style: .continuous)
                    )
                    .overlay(RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(14), style: .continuous)
                        .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
                        .allowsHitTesting(false).accessibilityHidden(true))

                    if showAbove {
                        MessageActionPointer()
                            .fill(AppAppearance.panel)
                            .frame(width: 20, height: 9)
                    }
                }
                .shadow(color: AppAppearance.popupShadow, radius: 14, y: 5)
                .position(x: centerX, y: centerY)
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityLabel("消息操作")
        .accessibilityAction(.escape, dismiss)
    }

    private func actionButton(
        title: String,
        systemImage: String,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            VStack(spacing: 6) {
                Image(systemName: systemImage)
                    .font(AppTypography.symbol(size: 18, weight: .semibold))
                Text(title)
                    .font(AppTypography.detail.weight(.medium))
            }
            .foregroundStyle(AppAppearance.text)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
    }
}

private struct MessageActionPointer: Shape {
    func path(in rect: CGRect) -> Path {
        var path = Path()
        path.move(to: CGPoint(x: rect.minX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.maxX, y: rect.minY))
        path.addLine(to: CGPoint(x: rect.midX, y: rect.maxY))
        path.closeSubpath()
        return path
    }
}

struct ForwardMessageDialog: View {
    let previewText: String
    let contacts: [RemoteIMContact]
    let accountIDForIM: (String) -> String
    let cancel: () -> Void
    let forward: (RemoteIMContact) -> Void
    @State private var searchText = ""

    init(message: RemoteIMMessage, contacts: [RemoteIMContact], accountIDForIM: @escaping (String) -> String,
         cancel: @escaping () -> Void, forward: @escaping (RemoteIMContact) -> Void) {
        self.init(previewText: RemoteIMMessageCopyPolicy.selectionText(for: message), contacts: contacts,
                  accountIDForIM: accountIDForIM, cancel: cancel, forward: forward)
    }
    init(previewText: String, contacts: [RemoteIMContact], accountIDForIM: @escaping (String) -> String,
         cancel: @escaping () -> Void, forward: @escaping (RemoteIMContact) -> Void) {
        self.previewText = previewText; self.contacts = contacts; self.accountIDForIM = accountIDForIM
        self.cancel = cancel; self.forward = forward
    }

    private var filteredContacts: [RemoteIMContact] {
        let query = searchText.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        guard !query.isEmpty else { return contacts }
        return contacts.filter {
            $0.displayName.lowercased().contains(query)
                || accountIDForIM($0.userID).lowercased().contains(query)
        }
    }

    var body: some View {
        ZStack {
            Color.black.opacity(0.28)
                .ignoresSafeArea()
                .contentShape(Rectangle())
                .onTapGesture(perform: cancel)

            VStack(alignment: .leading, spacing: 14) {
                HStack {
                    VStack(alignment: .leading, spacing: 3) {
                        Text("转发给")
                            .font(AppTypography.title.weight(.bold))
                            .foregroundStyle(RemoteIMStyle.textPrimary)
                        Text(previewText)
                            .font(AppTypography.metadata)
                            .foregroundStyle(RemoteIMStyle.textSecondary)
                            .lineLimit(1)
                    }
                    Spacer()
                    Button("取消", action: cancel)
                        .buttonStyle(.plain)
                        .font(AppTypography.detail.weight(.semibold))
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                }

                HStack(spacing: 10) {
                    Image(systemName: "magnifyingglass")
                        .font(AppTypography.symbol(size: 16, weight: .semibold))
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                    TextField("搜索联系人", text: $searchText)
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                }
                .padding(.horizontal, 13)
                .frame(height: 46)
                .background(
                    RemoteIMStyle.pageBackground,
                    in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                )
                .overlay {
                    RoundedRectangle(cornerRadius: 12, style: .continuous)
                        .stroke(RemoteIMStyle.border, lineWidth: 1)
                }

                ScrollView {
                    LazyVStack(spacing: 8) {
                        ForEach(filteredContacts) { contact in
                            Button {
                                forward(contact)
                            } label: {
                                HStack(spacing: 12) {
                                    Text(String(contact.displayName.prefix(1)).uppercased())
                                        .font(AppTypography.detail.weight(.bold))
                                        .foregroundStyle(AppAppearance.onAccent)
                                        .frame(width: 38, height: 38)
                                        .background(AppAppearance.accent, in: Circle())
                                    VStack(alignment: .leading, spacing: 2) {
                                        Text(contact.displayName)
                                            .font(AppTypography.detail.weight(.semibold))
                                            .foregroundStyle(RemoteIMStyle.textPrimary)
                                            .lineLimit(1)
                                        let accountID = accountIDForIM(contact.userID)
                                        if !accountID.isEmpty && contact.displayName != accountID {
                                            Text(accountID)
                                                .font(AppTypography.detailMonospaced)
                                                .foregroundStyle(RemoteIMStyle.textSecondary)
                                                .lineLimit(1)
                                                .truncationMode(.middle)
                                        }
                                    }
                                    Spacer(minLength: 0)
                                    Image(systemName: "paperplane.fill")
                                        .font(AppTypography.symbol(size: 14, weight: .semibold))
                                        .foregroundStyle(AppAppearance.accent)
                                }
                                .padding(.horizontal, 12)
                                .frame(height: 58)
                                .background(
                                    RemoteIMStyle.pageBackground,
                                    in: RoundedRectangle(cornerRadius: 12, style: .continuous)
                                )
                            }
                            .buttonStyle(.plain)
                            .accessibilityLabel("转发给 \(contact.displayName)")
                        }

                        if filteredContacts.isEmpty {
                            Text("没有匹配的联系人")
                                .font(AppTypography.detail)
                                .foregroundStyle(RemoteIMStyle.textSecondary)
                                .padding(.vertical, 28)
                        }
                    }
                }
                .frame(maxHeight: 340)
            }
            .padding(18)
            .frame(maxWidth: 380)
            .background(
                RemoteIMStyle.panelBackground,
                in: RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
            )
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(18), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }
            .shadow(color: AppAppearance.popupShadow, radius: 18, y: 6)
            .padding(.horizontal, 24)
        }
        .accessibilityElement(children: .contain)
        .accessibilityAction(.escape, cancel)
    }
}

private final class MenuSuppressingTextView: UITextView {
    override func addInteraction(_ interaction: any UIInteraction) {
        guard !(interaction is UIEditMenuInteraction) else { return }
        super.addInteraction(interaction)
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        guard #available(iOS 16.0, *) else { return }
        for interaction in interactions where interaction is UIEditMenuInteraction {
            removeInteraction(interaction)
        }
    }

    override func canPerformAction(_ action: Selector, withSender sender: Any?) -> Bool {
        action == #selector(UIResponderStandardEditActions.copy(_:))
    }
}

@MainActor
final class MessageTextSelectionController {
    weak var textView: UITextView?

    func selectedText(fallback: String) -> String {
        guard let textView else { return fallback }
        let fullText = textView.text as NSString
        let range = textView.selectedRange
        guard range.location != NSNotFound,
              range.length > 0,
              NSMaxRange(range) <= fullText.length
        else { return fallback }
        return fullText.substring(with: range)
    }
}

struct SelectableMessageTextView: UIViewRepresentable {
    @Environment(\.appFontFamily) private var fontFamily
    @Environment(\.appTextScale) private var textScale
    let text: String
    let selectionController: MessageTextSelectionController

    func makeCoordinator() -> Coordinator {
        Coordinator(selectionController: selectionController)
    }

    func makeUIView(context: Context) -> UITextView {
        let textView = MenuSuppressingTextView()
        textView.isEditable = false
        textView.isSelectable = true
        textView.isScrollEnabled = false
        textView.alwaysBounceVertical = false
        textView.backgroundColor = .clear
        textView.font = AppTypography.uiFont(.body, scale: textScale, family: fontFamily)
        textView.adjustsFontForContentSizeCategory = false
        textView.textColor = UIColor(RemoteIMStyle.textPrimary)
        textView.textContainerInset = .zero
        textView.textContainer.lineFragmentPadding = 0
        textView.textContainer.widthTracksTextView = true
        textView.textContainer.heightTracksTextView = false
        textView.textContainer.lineBreakMode = .byWordWrapping
        textView.clipsToBounds = true
        textView.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        textView.setContentHuggingPriority(.defaultLow, for: .horizontal)
        textView.delegate = context.coordinator
        textView.text = text
        textView.selectedRange = NSRange(location: 0, length: (text as NSString).length)
        selectionController.textView = textView
        DispatchQueue.main.async { [weak textView] in
            guard let textView, textView.window != nil else { return }
            textView.becomeFirstResponder()
            textView.selectedRange = NSRange(location: 0, length: (textView.text as NSString).length)
        }
        textView.accessibilityIdentifier = "selectable-message-copy-text"
        textView.accessibilityLabel = "可选择的消息正文"
        return textView
    }

    func updateUIView(_ textView: UITextView, context: Context) {
        selectionController.textView = textView
        textView.font = AppTypography.uiFont(.body, scale: textScale, family: fontFamily)
        guard textView.text != text else { return }
        textView.text = text
        // 选择模式只承载一条不可编辑的消息快照；它不会在展示期间被服务端改写。
        // 若视图因复用拿到另一条文本，重置为全选比保留上一条消息的 NSRange 更安全。
        textView.selectedRange = NSRange(location: 0, length: (text as NSString).length)
    }

    static func dismantleUIView(
        _ textView: UITextView,
        coordinator: Coordinator
    ) {
        textView.resignFirstResponder()
        textView.delegate = nil
        if coordinator.selectionController?.textView === textView {
            coordinator.selectionController?.textView = nil
        }
    }

    final class Coordinator: NSObject, UITextViewDelegate {
        weak var selectionController: MessageTextSelectionController?

        init(selectionController: MessageTextSelectionController) {
            self.selectionController = selectionController
        }

        @available(iOS 16.0, *)
        func textView(
            _ textView: UITextView,
            editMenuForTextIn range: NSRange,
            suggestedActions: [UIMenuElement]
        ) -> UIMenu? {
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "remote-im-ui",
                event: "message-system-edit-menu-suppressed",
                fields: ["api": "single-range"]
            )
            return UIMenu(children: [])
        }

        @available(iOS 26.0, *)
        func textView(
            _ textView: UITextView,
            editMenuForTextInRanges ranges: [NSValue],
            suggestedActions: [UIMenuElement]
        ) -> UIMenu? {
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "remote-im-ui",
                event: "message-system-edit-menu-suppressed",
                fields: ["api": "multi-range"]
            )
            return UIMenu(children: [])
        }
    }
}

private enum RemoteIMPhotoLibraryWriter {
    // Photos 会在自己的私有串行队列执行 change block。隔离保证写在真正执行
    // performChanges 的函数上，调用方无论来自哪个 actor，都不会把 MainActor
    // 隔离传进 change block。
    nonisolated static func saveImage(at fileURL: URL) async -> String? {
        let saveRequestedAt = Date()
        do {
            try await PHPhotoLibrary.shared().performChanges {
                PHAssetChangeRequest.creationRequestForAssetFromImage(atFileURL: fileURL)?
                    .creationDate = saveRequestedAt
            }
            return nil
        } catch {
            return error.localizedDescription
        }
    }
}

struct ImagePreviewZoomModifier: ViewModifier {
    let enabled: Bool
    let imageSize: CGSize
    let viewportSize: CGSize
    var onScaleChanged: ((CGFloat) -> Void)? = nil
    @State private var settledScale: CGFloat = 1
    @State private var settledOffset: CGSize = .zero
    @GestureState private var pinchScale: CGFloat = 1
    @GestureState private var dragOffset: CGSize = .zero

    static func maximumDecodePointSize(for viewport: CGSize) -> CGSize {
        let limit = 4096 / UIScreen.main.scale
        return CGSize(width: min(viewport.width * 3, limit),
                      height: min(viewport.height * 3, limit))
    }

    private var scale: CGFloat {
        enabled ? min(4, max(1, settledScale * pinchScale)) : 1
    }

    private func bounded(_ offset: CGSize, at scale: CGFloat) -> CGSize {
        let horizontal = max(0, (imageSize.width * scale - viewportSize.width) / 2)
        let vertical = max(0, (imageSize.height * scale - viewportSize.height) / 2)
        return CGSize(width: min(horizontal, max(-horizontal, offset.width)),
                      height: min(vertical, max(-vertical, offset.height)))
    }

    func body(content: Content) -> some View {
        let offset = bounded(
            CGSize(width: settledOffset.width + dragOffset.width,
                   height: settledOffset.height + dragOffset.height), at: scale)
        content
            .scaleEffect(scale)
            .offset(offset)
            .simultaneousGesture(
                MagnificationGesture()
                    .updating($pinchScale) { value, state, _ in
                        if enabled { state = value }
                    }
                    .onEnded { value in
                        guard enabled else { return }
                        settledScale = min(4, max(1, settledScale * value))
                        settledOffset = bounded(settledOffset, at: settledScale)
                        onScaleChanged?(settledScale)
                    }
            )
            .simultaneousGesture(
                DragGesture(minimumDistance: 8)
                    .updating($dragOffset) { value, state, _ in
                        if enabled && scale > 1.01 { state = value.translation }
                    }
                    .onEnded { value in
                        guard enabled && settledScale > 1.01 else { return }
                        settledOffset = bounded(
                            CGSize(width: settledOffset.width + value.translation.width,
                                   height: settledOffset.height + value.translation.height),
                            at: settledScale)
                    }
            )
            .onChange(of: enabled) { expanded in
                if !expanded {
                    settledScale = 1
                    settledOffset = .zero
                    onScaleChanged?(1)
                }
            }
    }
}

/// 保留完整图片比例，同时用同一张图片的柔化延展填满屏幕两侧。
struct ImagePreviewBackdrop: View {
    let filePath: String
    let viewportSize: CGSize

    var body: some View {
        RemoteIMAsyncImage(filePath: filePath,
                           maximumPointSize: viewportSize) { image in
            Image(uiImage: image)
                .resizable()
                .scaledToFill()
                .frame(width: viewportSize.width, height: viewportSize.height)
                .blur(radius: 28)
                .overlay(Color.black.opacity(0.16))
                .clipped()
        } placeholder: { _ in
            Color.black
        }
        .frame(width: viewportSize.width, height: viewportSize.height)
        .allowsHitTesting(false)
    }
}

struct RemoteIMFilePreviewItem: Identifiable {
    let id: UUID
    let attachment: RemoteIMFileAttachment

    init(attachment: RemoteIMFileAttachment) {
        id = UUID()
        self.attachment = attachment
    }

    init?(message: RemoteIMMessage) {
        guard let attachment = message.fileAttachment else { return nil }
        self.id = message.id
        self.attachment = attachment
    }
}

struct FullScreenFilePreviewView: View {
    let item: RemoteIMFilePreviewItem
    let close: () -> Void
    var closeIdentifier = "document-file-preview-close"
    @State private var loaded = false
    @State private var integrityError: String?
    @State private var previewText = ""

    var body: some View {
        NavigationStack {
            Group {
                if !loaded {
                    ProgressView("正在读取文件")
                } else if let integrityError {
                    VStack(spacing: 12) {
                        Image(systemName: "exclamationmark.shield")
                            .font(AppTypography.symbol(size: 34, weight: .semibold))
                            .foregroundStyle(AppAppearance.danger)
                        Text(isGitDiff ? "Diff 校验失败" : "文件无法预览")
                            .font(AppTypography.heading)
                        Text(integrityError)
                            .font(AppTypography.detail)
                            .foregroundStyle(RemoteIMStyle.textSecondary)
                    }
                    .padding(24)
                } else if isHTML {
                    RemoteIMHTMLPreview(filePath: item.attachment.localFilePath, html: previewText)
                } else if isMarkdown {
                    RemoteIMMarkdownFilePreview(text: previewText)
                } else {
                    RemoteIMQuickLookPreview(filePath: item.attachment.localFilePath)
                }
            }
            .appNavigationTitle(isGitDiff ? "代码 Diff" : item.attachment.fileName)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .topBarLeading) {
                    ShareLink(item: URL(fileURLWithPath: item.attachment.localFilePath)) {
                        Image(systemName: "square.and.arrow.up")
                    }
                    .accessibilityLabel("分享文件")
                }
                ToolbarItem(placement: .topBarTrailing) {
                    Button("关闭", action: close)
                        .accessibilityIdentifier(closeIdentifier)
                }
            }
        }
        .task(id: item.attachment.localFilePath) { await loadPreview() }
    }

    private var isGitDiff: Bool {
        isHTML && RemoteIMGitDiffDisplayPolicy.expectedSHA256(fileName: item.attachment.fileName) != nil
    }

    private var documentMIME: String {
        item.attachment.mimeType.split(separator: ";").first?.trimmingCharacters(in: .whitespaces).lowercased() ?? ""
    }
    private var isHTML: Bool {
        documentMIME == "text/html" || ["html", "htm"].contains((item.attachment.fileName as NSString).pathExtension.lowercased())
    }
    private var isMarkdown: Bool {
        documentMIME == "text/markdown" || ["md", "markdown"].contains((item.attachment.fileName as NSString).pathExtension.lowercased())
    }

    private func loadPreview() async {
        loaded = false
        let path = item.attachment.localFilePath
        let expected = isGitDiff ? RemoteIMGitDiffDisplayPolicy.expectedSHA256(fileName: item.attachment.fileName) : nil
        let readsText = isHTML || isMarkdown
        let preparesMarkdown = isMarkdown && !isHTML
        do {
            let result = try await RemoteIMBackgroundWork.fileCancellable { cancellation -> (String?, String) in
                let url = URL(fileURLWithPath: path)
                if let expected {
                    let handle = try FileHandle(forReadingFrom: url)
                    defer { try? handle.close() }
                    var hash = SHA256()
                    while let chunk = try handle.read(upToCount: 64 * 1024), !chunk.isEmpty {
                        try cancellation.check()
                        hash.update(data: chunk)
                    }
                    let actual = hash.finalize().map { String(format: "%02x", $0) }.joined()
                    if actual != expected { return ("文件内容与发送方提供的 SHA256 不一致，已停止渲染。", "") }
                }
                if readsText {
                    // 完整文本预览同样有界，不能在共享入口一次读入任意大的HTML/MD。
                    // 超限仍保留工具栏分享，用户可保存原文件到外部应用查看。
                    try cancellation.check()
                    let handle = try FileHandle(forReadingFrom: url)
                    defer { try? handle.close() }
                    let bytes = try handle.seekToEnd()
                    guard bytes <= 8 * 1024 * 1024 else {
                        throw NSError(domain: "MaiChat.DocumentPreview", code: 1,
                            userInfo: [NSLocalizedDescriptionKey: "文件超过 8 MB，请通过分享保存后查看。"])
                    }
                    try handle.seek(toOffset: 0)
                    let data = try handle.read(upToCount: Int(bytes) + 1) ?? Data()
                    guard data.count == Int(bytes) else {
                        throw NSError(domain: "MaiChat.DocumentPreview", code: 2,
                            userInfo: [NSLocalizedDescriptionKey: "文件读取期间已变化，请重新打开。"])
                    }
                    guard let text = String(data: data, encoding: .utf8) else { throw CocoaError(.fileReadInapplicableStringEncoding) }
                    return (nil, text)
                }
                return (nil, "")
            }
            guard !Task.isCancelled else { return }
            if result.0 == nil, preparesMarkdown {
                try await MarkdownPreparation.prepare([result.1])
            }
            guard !Task.isCancelled else { return }
            integrityError = result.0
            previewText = result.1
            loaded = true
        } catch {
            guard !Task.isCancelled else { return }
            integrityError = "无法读取文件：" + error.localizedDescription
            loaded = true
        }
    }

}

struct RemoteIMQuickLookPreview: UIViewControllerRepresentable {
    let filePath: String

    func makeCoordinator() -> Coordinator {
        Coordinator(filePath: filePath)
    }

    func makeUIViewController(context: Context) -> QLPreviewController {
        let controller = QLPreviewController()
        controller.dataSource = context.coordinator
        return controller
    }

    func updateUIViewController(_ controller: QLPreviewController, context: Context) {
        guard context.coordinator.filePath != filePath else { return }
        context.coordinator.filePath = filePath
        controller.reloadData()
    }

    final class Coordinator: NSObject, QLPreviewControllerDataSource {
        var filePath: String

        init(filePath: String) {
            self.filePath = filePath
        }

        func numberOfPreviewItems(in _: QLPreviewController) -> Int {
            1
        }

        func previewController(_: QLPreviewController, previewItemAt _: Int) -> QLPreviewItem {
            URL(fileURLWithPath: filePath) as NSURL
        }
    }
}

private struct RemoteIMMarkdownFilePreview: View {
    let text: String

    var body: some View {
        ScrollView {
            MarkdownLikeText(text)
                .font(AppTypography.detail)
                .padding(18)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
        .background(RemoteIMStyle.panelBackground, ignoresSafeAreaEdges: [])
    }


}

private struct RemoteIMHTMLPreview: UIViewRepresentable {
    let filePath: String
    let html: String
    final class Coordinator {
        var filePath: String?
        var html: String?
    }
    func makeCoordinator() -> Coordinator { Coordinator() }

    func makeUIView(context _: Context) -> WKWebView {
        let configuration = WKWebViewConfiguration()
        configuration.preferences.javaScriptEnabled = false
        let webView = WKWebView(frame: .zero, configuration: configuration)
        webView.backgroundColor = .white
        return webView
    }

    func updateUIView(_ webView: WKWebView, context: Context) {
        guard context.coordinator.filePath != filePath || context.coordinator.html != html else { return }
        context.coordinator.filePath = filePath
        context.coordinator.html = html
        webView.loadHTMLString(html, baseURL: URL(fileURLWithPath: filePath).deletingLastPathComponent())
    }
}

private struct RemoteIMVideoFileState: Equatable, Sendable {
    let isPlayable: Bool
    let isDownloading: Bool

    init(isPlayable: Bool, isDownloading: Bool) {
        self.isPlayable = isPlayable
        self.isDownloading = isDownloading
    }

    init(attachment: RemoteIMVideoAttachment, isDownloadingHint: Bool) {
        guard !attachment.localPath.isEmpty else {
            self.isPlayable = false
            self.isDownloading = false
            return
        }

        let localURL = URL(fileURLWithPath: attachment.localPath)
        let values = try? localURL.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey])
        let isPlayable = values?.isRegularFile == true && (values?.fileSize ?? 0) > 0
        self.isPlayable = isPlayable
        // The shared downloader uses a private temporary file. A legacy .part
        // file may be left by an older App version, so only live state is trusted.
        self.isDownloading = !isPlayable && isDownloadingHint
    }
}

private struct RemoteIMVideoStatusKey: Equatable {
    let attachment: RemoteIMVideoAttachment
    let downloading: Bool
    let revision: UInt64
}

enum ImageBubbleSize {
    static let maximum = CGSize(width: 220, height: 180)
    static let assistantMaximum = CGSize(width: 280, height: 340)

    static func fitted(_ source: CGSize, maximum: CGSize = ImageBubbleSize.maximum) -> CGSize {
        guard source.width.isFinite, source.height.isFinite,
              source.width > 0, source.height > 0 else {
            return maximum
        }
        let scale = min(maximum.width / source.width, maximum.height / source.height)
        return CGSize(width: max(1, (source.width * scale).rounded()),
                      height: max(1, (source.height * scale).rounded()))
    }
}

enum VideoBubbleSize {
    static let maximum = CGSize(width: 220, height: 240)
    static let fallback = CGSize(width: 220, height: 142)
    static let assistantMaximum = CGSize(width: 280, height: 320)

    static func fitted(_ source: CGSize, maximum: CGSize = VideoBubbleSize.maximum) -> CGSize {
        guard source.width.isFinite, source.height.isFinite,
              source.width > 0, source.height > 0 else {
            let scale = maximum.width / VideoBubbleSize.maximum.width
            return CGSize(width: maximum.width,
                          height: min(maximum.height, (fallback.height * scale).rounded()))
        }
        let scale = min(maximum.width / source.width, maximum.height / source.height)
        return CGSize(width: max(1, (source.width * scale).rounded()),
                      height: max(1, (source.height * scale).rounded()))
    }
}

struct RemoteIMVideoButton: View {
    let attachment: RemoteIMVideoAttachment
    let isIncoming: Bool
    let isDownloadingHint: Bool
    let action: () -> Void
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var fileState = RemoteIMVideoFileState(isPlayable: false, isDownloading: true)
    var body: some View {
        Button(action: action) {
            VideoBubbleContent(attachment: attachment, isIncoming: isIncoming, fileState: fileState)
        }
        .buttonStyle(.plain)
        .disabled(!fileState.isPlayable)
        .accessibilityIdentifier("remote-im-video-bubble")
        .task(id: RemoteIMVideoStatusKey(attachment: attachment, downloading: isDownloadingHint,
                                       revision: appState.mediaFileRevision)) {
            let attachment = attachment
            let hint = isDownloadingHint
            do {
                let result = try await RemoteIMBackgroundWork.metadata {
                    RemoteIMVideoFileState(attachment: attachment, isDownloadingHint: hint)
                }
                guard !Task.isCancelled else { return }
                fileState = result
            } catch { }
        }
    }
}

// Imported videos already have a playable local file. Generate only a
// bounded poster from it when no SDK-supplied cover is available.
enum ConversationVideoPoster {
    static func load(path: String) async -> (image: UIImage, seconds: Int)? {
        guard !path.isEmpty else { return nil }
        let asset = AVURLAsset(url: URL(fileURLWithPath: path))
        let generator = AVAssetImageGenerator(asset: asset)
        generator.appliesPreferredTrackTransform = true
        generator.maximumSize = CGSize(width: 540, height: 540)
        guard let frame = try? await generator.image(at: .zero), !Task.isCancelled else { return nil }
        let duration = (try? await asset.load(.duration))?.seconds ?? 0
        let seconds = duration > 0 ? Int(exactly: duration.rounded(.up)) ?? 0 : 0
        return (UIImage(cgImage: frame.image), seconds)
    }
}

private struct VideoBubbleContent: View {
    let attachment: RemoteIMVideoAttachment
    let isIncoming: Bool
    let fileState: RemoteIMVideoFileState
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var coverSize: CGSize?
    @State private var poster: (path: String, image: UIImage, seconds: Int)?

    var body: some View {
        ZStack {
            if let cover = attachment.coverPath {
                RemoteIMAsyncImage(
                    filePath: cover,
                    maximumPointSize: previewSize,
                    revision: appState.mediaFileRevision
                ) { image in
                    Image(uiImage: image).resizable().scaledToFit()
                        .task(id: image.size) { coverSize = image.size }
                } placeholder: { _ in
                    Color.clear
                }
                .frame(width: previewSize.width, height: previewSize.height)
                .clipped()
                .accessibilityLabel("视频封面")
                .accessibilityIdentifier("remote-im-video-cover")
            } else if let poster, poster.path == attachment.localPath {
                Image(uiImage: poster.image).resizable().scaledToFit()
                    .frame(width: previewSize.width, height: previewSize.height)
                    .accessibilityLabel("视频封面")
                    .accessibilityIdentifier("remote-im-video-cover")
            } else {
                ZStack {
                    LinearGradient(
                        colors: [
                            Color(white: 0.16),
                            Color(white: 0.30),
                        ],
                        startPoint: .topLeading, endPoint: .bottomTrailing)
                    Image(systemName: "video.fill")
                        .font(AppTypography.symbol(size: 30, weight: .semibold))
                        .foregroundStyle(.white.opacity(0.72))
                }
                .frame(width: previewSize.width, height: previewSize.height)
            }

            if fileState.isPlayable {
                Image(systemName: "play.fill")
                    .font(AppTypography.symbol(size: 20, weight: .bold))
                    .foregroundStyle(.white)
                    .frame(width: 52, height: 52)
                    .background(.black.opacity(0.5), in: Circle())
                    .overlay(Circle().stroke(.white.opacity(0.85), lineWidth: 1.5))
            } else if fileState.isDownloading {
                VStack(spacing: 8) {
                    ProgressView()
                        .tint(.white)
                    Text("视频下载中")
                        .font(AppTypography.metadata.weight(.semibold))
                        .foregroundStyle(.white)
                }
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                .background(.black.opacity(0.5), in: Capsule())
            } else {
                VStack(spacing: 8) {
                    Image(systemName: "exclamationmark.triangle.fill")
                        .font(AppTypography.symbol(size: 20, weight: .bold))
                    Text(isIncoming ? "视频文件已丢失" : "本地视频已丢失")
                        .font(AppTypography.metadata.weight(.semibold))
                }
                .foregroundStyle(.white)
                .padding(.horizontal, 14)
                .padding(.vertical, 10)
                .background(.black.opacity(0.56), in: Capsule())
            }

            Text(durationText)
                .font(AppTypography.detailMonospaced.weight(.semibold))
                .foregroundStyle(.white)
                .padding(.horizontal, 7)
                .frame(height: 22)
                .background(.black.opacity(0.56), in: Capsule())
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
                .padding(8)
        }
        .frame(width: previewSize.width, height: previewSize.height)
        .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        .contentShape(Rectangle())
        .task(id: fileState.isPlayable && attachment.coverPath == nil ? attachment.localPath : "") {
            poster = nil
            guard fileState.isPlayable, attachment.coverPath == nil,
                  let frame = await ConversationVideoPoster.load(path: attachment.localPath),
                  !Task.isCancelled else { return }
            poster = (attachment.localPath, frame.image, frame.seconds)
        }
    }

    private var previewSize: CGSize {
        VideoBubbleSize.fitted(
            (poster?.path == attachment.localPath ? poster?.image.size : coverSize)
                ?? CGSize(
                    width: attachment.width,
                    height: attachment.height))
    }

    private var durationText: String {
        let duration = attachment.durationSeconds > 0 ? attachment.durationSeconds : (poster?.seconds ?? 0)
        let minutes = duration / 60
        let seconds = duration % 60
        return String(format: "%d:%02d", minutes, seconds)
    }
}

struct ImageBubbleContent: View {
    let attachment: RemoteIMImageAttachment
    let previewImage: (CGSize, WindowFrameSnapshot?, UIImage?) -> Void
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var decodedSize: CGSize?
    @State private var thumbnailImage: UIImage?
    @State private var thumbnailImagePath: String?

    private var imageSize: CGSize {
        decodedSize ?? CGSize(width: max(1, attachment.width ?? 220),
                              height: max(1, attachment.height ?? 180))
    }

    private var thumbnailSize: CGSize {
        ImageBubbleSize.fitted(imageSize)
    }

    var body: some View {
        RemoteIMAsyncImage(filePath: attachment.localFilePath,
                               maximumPointSize: thumbnailSize,
                               revision: appState.mediaFileRevision) { image in
                Image(uiImage: image).resizable().scaledToFit()
                    .task(id: ObjectIdentifier(image)) {
                        if let pixels = image.cgImage {
                            decodedSize = CGSize(width: pixels.width, height: pixels.height)
                        }
                        thumbnailImage = image
                        thumbnailImagePath = attachment.localFilePath
                    }
            } placeholder: { failed in
                if failed {
                    Label("图片无法显示", systemImage: "photo")
                        .foregroundStyle(RemoteIMStyle.textSecondary)
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                } else {
                    Color.clear
                }
            }
            .frame(width: thumbnailSize.width, height: thumbnailSize.height)
            .clipShape(RoundedRectangle(cornerRadius: 8, style: .continuous))
            .overlay {
                // 整张缩略图都是点击区域，保留窗口坐标采集，不再叠加放大角标。
                WindowFrameActionButton { sourceSnapshot in
                    guard thumbnailImagePath == attachment.localFilePath else { return }
                    previewImage(imageSize, sourceSnapshot, thumbnailImage)
                }
                .frame(width: thumbnailSize.width, height: thumbnailSize.height)
                .accessibilityLabel("查看原图")
                .accessibilityIdentifier("remote-im-message-image")
            }
    }
}

// IM 与创作中心复用文件内容行，按真实类型和大小展示普通文件。
struct FileBubbleContent: View {
    let attachment: RemoteIMFileAttachment

    var body: some View {
        HStack(spacing: 10) {
            Image(
                systemName: isGitDiff
                    ? "arrow.left.arrow.right.square" : attachment.mimeType == "text/html" ? "safari" : "doc.text"
            ).font(AppTypography.symbol(size: 20, weight: .semibold))
                .foregroundStyle(AppAppearance.accent)
                .frame(width: 38, height: 38)
                .background(AppAppearance.accentSoft, in: RoundedRectangle(cornerRadius: 10, style: .continuous))

            VStack(alignment: .leading, spacing: 4) {
                Text(attachment.fileName)
                    .font(AppTypography.detail.weight(.semibold))
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .lineLimit(1)
                    .truncationMode(.middle)
                Text(detail)
                    .font(AppTypography.metadata.weight(.medium))
                    .foregroundStyle(RemoteIMStyle.textSecondary)
            }
        }
        .frame(minWidth: 190, alignment: .leading)
        .contentShape(Rectangle())
    }

    private var isGitDiff: Bool {
        RemoteIMGitDiffDisplayPolicy.isGitDiff(attachment)
    }

    private var detail: String {
        let kind: String
        if isGitDiff { kind = "代码 Diff" }
        else if attachment.mimeType == "text/html" { kind = "HTML 文件" }
        else if attachment.mimeType == "text/markdown" { kind = "Markdown 文件" }
        else {
            let ext = (attachment.fileName as NSString).pathExtension.uppercased()
            kind = ext.isEmpty ? "文件" : ext + " 文件"
        }
        if let bytes = attachment.sizeBytes, bytes > 0 {
            return kind + " · " + ByteCountFormatter.string(fromByteCount: Int64(bytes), countStyle: .file)
        }
        return kind + " · 点击查看"
    }
}

struct VoiceBubbleContent: View {
    let seconds: Int
    let outgoing: Bool
    let isPlaying: Bool

    @Environment(\.accessibilityReduceMotion) private var reduceMotion

    // 短语音按秒拉开长度，长语音封顶。时长、声波和整块点按范围在播放时不移动。
    var body: some View {
        HStack(spacing: 8) {
            if outgoing { Spacer(minLength: 0); duration }
            TimelineView(.animation(minimumInterval: 0.24, paused: !isPlaying || reduceMotion)) { tick in
                let count = isPlaying && !reduceMotion ? 1 + Int(tick.date.timeIntervalSinceReferenceDate / 0.24) % 3 : 3
                Canvas { context, size in
                    let origin = CGPoint(x: 1, y: size.height / 2)
                    for index in 0..<count {
                        var arc = Path()
                        arc.addArc(center: origin, radius: 3 + CGFloat(index) * 5.5,
                                   startAngle: .degrees(-36), endAngle: .degrees(36), clockwise: false)
                        context.stroke(arc, with: .foreground, style: StrokeStyle(lineWidth: 2.3, lineCap: .round))
                    }
                }
                .frame(width: 17, height: 22)
                .scaleEffect(x: outgoing ? -1 : 1, y: 1)
                .foregroundStyle(isPlaying && reduceMotion ? AppAppearance.accent : RemoteIMStyle.textPrimary)
            }
            if !outgoing { duration; Spacer(minLength: 0) }
        }
        .foregroundStyle(RemoteIMStyle.textPrimary)
        .padding(.horizontal, MessageBubbleMetrics.textHorizontalInset)
        .frame(width: 74 + CGFloat(min(17, seconds)) * 8, height: 44)
        .contentShape(Rectangle())
    }

    private var duration: some View {
        Text("\(seconds)\"").font(ChatTypography.body)
            .monospacedDigit().lineLimit(1).minimumScaleFactor(0.75)
    }
}

struct StatusIcon: View {
    let status: RemoteIMMessageStatus

    var body: some View {
        Image(systemName: systemName)
            .font(AppTypography.symbol(size: 16, weight: .semibold))
            .foregroundStyle(color)
            .accessibilityLabel(accessibilityText)
            .accessibilityIdentifier("im-message-status-" + status.rawValue)
    }

    private var systemName: String {
        switch status {
        case .pending:
            return "clock.fill"
        case .sent, .received:
            return "checkmark.circle.fill"
        case .failed:
            return "exclamationmark.circle.fill"
        }
    }

    private var color: Color {
        switch status {
        case .pending:
            return AppAppearance.danger
        case .sent, .received:
            return AppAppearance.messageSent
        case .failed:
            return AppAppearance.danger
        }
    }

    private var accessibilityText: String {
        switch status {
        case .pending:
            return "发送中"
        case .sent:
            return "已发送"
        case .received:
            return "已收到"
        case .failed:
            return "发送失败"
        }
    }
}

private struct PreparedMarkdown: Sendable {
    let source: String
    let blocks: [MarkdownBlock]
}

private final class PreparedMarkdownBox {
    let value: PreparedMarkdown
    init(_ value: PreparedMarkdown) { self.value = value }
}

private final class MarkdownRenderCache: @unchecked Sendable {
    static let shared = MarkdownRenderCache()
    private let values = NSCache<NSString, PreparedMarkdownBox>()
    private init() { values.countLimit = 256; values.totalCostLimit = 4 * 1024 * 1024 }
    func cached(_ text: String) -> PreparedMarkdown? { values.object(forKey: text as NSString)?.value }
    #if DEBUG
    func removeForThumbnailTest(_ text: String) { values.removeObject(forKey: text as NSString) }
    #endif
    func prepare(_ text: String) -> PreparedMarkdown {
        dispatchPrecondition(condition: .notOnQueue(.main))
        if let cached = cached(text) { return cached }
        let document = MarkdownDocumentPresentation.parse(cleanRemoteIMMessageDisplayText(text))
        let result = PreparedMarkdown(source: text, blocks: document.blocks)
        let cost = max(1, text.utf8.count) * 12
        values.setObject(PreparedMarkdownBox(result), forKey: text as NSString, cost: cost)
        return result
    }
}

enum MarkdownPreparation {
    #if DEBUG
    static func evictForThumbnailTest(_ text: String) { MarkdownRenderCache.shared.removeForThumbnailTest(text) }
    #endif
    static func prepare(_ texts: [String]) async throws {
        try await RemoteIMBackgroundWork.parseCancellable { cancellation in
            for text in texts {
                try cancellation.check()
                _ = MarkdownRenderCache.shared.prepare(text)
            }
        }
    }
}


// Soft wrap only approval commands. Keep the source string and the ordinary
// Markdown code scroller unchanged for copy and code browsing.
private struct WrapApprovalCommandsKey: EnvironmentKey {
    static let defaultValue = false
}

extension EnvironmentValues {
    var wrapApprovalCommands: Bool {
        get { self[WrapApprovalCommandsKey.self] }
        set { self[WrapApprovalCommandsKey.self] = newValue }
    }
}

private struct MarkdownAssistantTypographyKey: EnvironmentKey {
    static let defaultValue = false
}

private extension EnvironmentValues {
    var markdownAssistantTypography: Bool {
        get { self[MarkdownAssistantTypographyKey.self] }
        set { self[MarkdownAssistantTypographyKey.self] = newValue }
    }
}

struct MarkdownLikeText: View {
    @Environment(\.appTextScale) private var textScale
    private let source: String
    private let bodyFont: AppFontStyle
    private let assistantTypography: Bool
    @State private var prepared: PreparedMarkdown?
    private let retainedDocument: PreparedMarkdown?
    private let trailingTimestamp: String?

    private let retainsPreviousWhilePreparing: Bool

    init(_ text: String, trailingTimestamp: String? = nil,
         retainsPreviousWhilePreparing: Bool = false,
         bodyFont: AppFontStyle = AppTypography.body,
         assistantTypography: Bool = false) {
        self.retainsPreviousWhilePreparing = retainsPreviousWhilePreparing
        self.source = text
        self.bodyFont = bodyFont
        self.assistantTypography = assistantTypography
        self.retainedDocument = nil
        _prepared = State(initialValue: MarkdownRenderCache.shared.cached(text))
        self.trailingTimestamp = trailingTimestamp
    }

    // 离屏呈现必须直接持有这次准备结果；NSCache可在await返回前后随时驱逐条目，
    // 不能用“先预热cache、再构造View”作为图像渲染的可靠交付协议。
    @MainActor static func preparedDocument(_ text: String,
        bodyFont: AppFontStyle = AppTypography.body) async throws -> MarkdownLikeText {
        let document = try await RemoteIMBackgroundWork.parse { MarkdownRenderCache.shared.prepare(text) }
        try Task.checkCancellation()
        return MarkdownLikeText(document: document, bodyFont: bodyFont)
    }

    private init(document: PreparedMarkdown, bodyFont: AppFontStyle) {
        source = document.source
        self.bodyFont = bodyFont
        assistantTypography = false
        retainsPreviousWhilePreparing = false
        trailingTimestamp = nil
        retainedDocument = document
        _prepared = State(initialValue: document)
    }

    var body: some View {
        let document =
            retainedDocument ?? (prepared?.source == source ? prepared : nil) ?? MarkdownRenderCache.shared.cached(source)
            ?? (retainsPreviousWhilePreparing ? prepared : nil)
        let blocks = document?.blocks ?? []
        return VStack(alignment: .leading, spacing: AppTypography.paragraphSpacing * textScale) {
            if document == nil { ProgressView() }
            MarkdownPreparedBlocksView(blocks: blocks, trailingTimestamp: trailingTimestamp)
        }
        .font(bodyFont)
        .lineSpacing(AppTypography.lineSpacing * textScale)
        .tint(AppAppearance.accent)
        .lineLimit(nil)
        .multilineTextAlignment(.leading)
        .environment(\.markdownAssistantTypography, assistantTypography)
        .task(id: source) {
            if prepared?.source == source { return }
            if let cached = MarkdownRenderCache.shared.cached(source) { prepared = cached; return }
            do {
                let source = source
                let result = try await RemoteIMBackgroundWork.parse { MarkdownRenderCache.shared.prepare(source) }
                guard !Task.isCancelled else { return }
                prepared = result
            } catch { }
        }
        .fixedSize(horizontal: false, vertical: true)
        // 普通态长按统一交给 MessageActionDialog。这里启用系统选择会优先弹出
        // Copy / Share…，绕过 MaiChat 的自绘菜单；需要选字时由“选择”动作切换到
        // 不触发系统菜单的文本视图 MenuSuppressingTextView。
    }
}

// Both ordinary IM and Creator consume this same shared-parser value tree.
// Type erasure only breaks the recursive SwiftUI body type for list/quote
// children; sources never provide view factories or alternate renderers.
private struct MarkdownPreparedBlocksView: View {
    let blocks: [MarkdownBlock]
    var trailingTimestamp: String? = nil
    @Environment(\.appTextScale) private var textScale
    var body: some View {
        VStack(alignment: .leading, spacing: AppTypography.paragraphSpacing * textScale) {
            // Empty trailing quote/list content still owns its one logical
            // message time. The outer document uses this same path, not a copy.
            if blocks.isEmpty, let trailingTimestamp {
                MarkdownInlineText(text: "", trailingTimestamp: trailingTimestamp)
            }
            ForEach(blocks) { block in
                let timestamp = block.id == blocks.last?.id ? trailingTimestamp : nil
                switch block.kind {
                case .paragraph(let text):
                    MarkdownInlineText(text: text, trailingTimestamp: timestamp)
                case .sourceNote(let text):
                    MarkdownTrailingDate(timestamp: timestamp) {
                        MarkdownInlineText(text: text)
                            .font(AppTypography.metadata.weight(.semibold))
                            .foregroundStyle(AppAppearance.accent)
                            .padding(.horizontal, 6).padding(.vertical, 2)
                            .background(AppAppearance.accentSoft, in: RoundedRectangle(cornerRadius: 4))
                    }
                case .heading(let level, let text):
                    MarkdownHeadingView(level: level, text: text, trailingTimestamp: timestamp)
                case .list(let list):
                    MarkdownListView(list: list, trailingTimestamp: timestamp)
                case .code(let language, let code, let lineCount):
                    // The last code block needs the same width as earlier blocks.
                    // Keep the date outside the horizontal scroller so a long
                    // localized timestamp never takes a column from the code.
                    VStack(alignment: .trailing, spacing: 4) {
                        MarkdownCodeBlock(language: language, code: code, lineCount: lineCount)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        if let timestamp {
                            Text(timestamp)
                                .font(ChatTypography.metadata)
                                .foregroundStyle(RemoteIMStyle.textSecondary)
                                .accessibilityIdentifier("markdown-code-timestamp")
                        }
                    }
                case .table(let table):
                    MarkdownTrailingDate(timestamp: timestamp) { MarkdownTableView(table: table) }
                case .quote(let quote):
                    MarkdownQuoteView(quote: quote, trailingTimestamp: timestamp)
                case .divider:
                    MarkdownTrailingDate(timestamp: timestamp) {
                        Rectangle().fill(RemoteIMStyle.border).frame(height: 1).padding(.vertical, 3)
                    }
                }
            }
        }
    }
}

private typealias MarkdownBlock = MarkdownBlockPresentation
private typealias MarkdownList = MarkdownListPresentation
private typealias MarkdownTable = MarkdownTablePresentation

private extension MarkdownTablePresentation {
    func columnWidths(family: AppFontFamily) -> [CGFloat] {
        let count = max(headers.count, rows.map(\.count).max() ?? 0)
        return (0..<count).map { column in
            let values: [MarkdownInlineContent] = [headers[safe: column] ?? ""] + rows.map { $0[safe: column] ?? "" }
            let font = AppTypography.uiFont(.body, weight: .semibold, scale: 1, family: family)
            // These are already-decoded runs. Re-parsing here would activate
            // literal escapes and duplicate the background parser on UI.
            let longest = values.flatMap { $0.text.components(separatedBy: .newlines) }
                .map { ($0 as NSString).size(withAttributes: [.font: font]).width }.max() ?? 0
            return min(260, max(112, ceil(longest) + 24))
        }
    }
}

struct MarkdownTrailingDate<Content: View>: View {
    let timestamp: String?
    @ViewBuilder let content: () -> Content
    var body: some View {
        if let timestamp {
            HStack(alignment: .bottom, spacing: 8) {
                content()
                Text("· " + timestamp)
                    .font(ChatTypography.metadata)
                    .foregroundStyle(RemoteIMStyle.textSecondary)
                    .fixedSize()
            }
        } else { content() }
    }
}

private struct MarkdownInlineText: View {
    let text: MarkdownInlineContent
    var trailingTimestamp: String? = nil
    @Environment(\.appTextScale) private var textScale
    @Environment(\.markdownAssistantTypography) private var assistantTypography
    var body: some View {
        var rendered = MarkdownInlineStyling.apply(to: text.attributed, scale: textScale)
        if let trailingTimestamp {
            var date = AttributedString("  · " + trailingTimestamp)
            date.font = AppTypography.resolved(AppTypography.metadata.weight(.semibold), scale: textScale)
            date.foregroundColor = AppAppearance.accent
            rendered.append(date)
        }
        return Text(rendered)
            .lineLimit(nil)
            .multilineTextAlignment(.leading)
            .fixedSize(horizontal: false, vertical: true)
    }
}

private struct MarkdownQuoteView: View {
    let quote: MarkdownQuoteBlockPresentation
    var trailingTimestamp: String? = nil
    @Environment(\.markdownAssistantTypography) private var assistantTypography

    private var accent: Color {
        switch quote.kind {
        case .note: AppAppearance.color(AppTypographyTokens.noteColor, AppTypographyTokens.noteDarkColor)
        case .tip: AppAppearance.color(AppTypographyTokens.tipColor, AppTypographyTokens.tipDarkColor)
        case .important: AppAppearance.color(AppTypographyTokens.importantColor, AppTypographyTokens.importantDarkColor)
        case .warning: AppAppearance.color(AppTypographyTokens.warningColor, AppTypographyTokens.warningDarkColor)
        case .caution: AppAppearance.color(AppTypographyTokens.cautionColor, AppTypographyTokens.cautionDarkColor)
        case nil: AppAppearance.quoteAccent
        }
    }

    private var symbol: String {
        switch quote.kind {
        case .note: "info.circle.fill"
        case .tip: "lightbulb.fill"
        case .important: "exclamationmark.bubble.fill"
        case .warning: "exclamationmark.triangle.fill"
        case .caution: "exclamationmark.octagon.fill"
        case nil: "quote.opening"
        }
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            if let kind = quote.kind {
                Label(kind.title, systemImage: symbol)
                    .font(AppTypography.detail.weight(.semibold))
                    .foregroundStyle(accent)
            }
            if !quote.blocks.isEmpty || trailingTimestamp != nil {
                AnyView(MarkdownPreparedBlocksView(blocks: quote.blocks, trailingTimestamp: trailingTimestamp))
                    .foregroundStyle(RemoteIMStyle.textSecondary)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .padding(12)
        .padding(.leading, 3)
        .background(quote.kind == nil ? AppAppearance.quoteBackground : accent.opacity(0.10),
                    in: RoundedRectangle(cornerRadius: 8))
        .overlay(alignment: .leading) {
            RoundedRectangle(cornerRadius: 2).fill(accent).frame(width: 3)
        }
    }
}

private struct MarkdownHeadingView: View {
    let level: Int
    let text: MarkdownInlineContent
    var trailingTimestamp: String? = nil
    @Environment(\.markdownAssistantTypography) private var assistantTypography

    var body: some View {
        MarkdownInlineText(text: text, trailingTimestamp: trailingTimestamp)
            .font(AppTypography.markdownHeading(level))
            .foregroundStyle(level <= 2 ? AppAppearance.heading : RemoteIMStyle.textPrimary)
            .lineSpacing(3)
            .padding(.top, level <= 2 ? 4 : 2)
            .accessibilityAddTraits(.isHeader)
    }

}

private struct MarkdownListView: View {
    let list: MarkdownList
    var trailingTimestamp: String? = nil
    @Environment(\.markdownAssistantTypography) private var assistantTypography

    @Environment(\.appTextScale) private var textScale
    var body: some View {
        VStack(alignment: .leading, spacing: (list.isTight ? AppTypography.lineSpacing : AppTypography.paragraphSpacing) * textScale) {
            ForEach(list.items) { item in
                HStack(alignment: .firstTextBaseline, spacing: 8) {
                    Group {
                        if let checked = item.isChecked {
                            Image(systemName: checked ? "checkmark.square.fill" : "square")
                            .foregroundStyle(
                                checked ? AppAppearance.color(AppTypographyTokens.tipColor, AppTypographyTokens.tipDarkColor) : RemoteIMStyle.textSecondary
                            ).accessibilityLabel(checked ? "已完成" : "未完成")
                        } else {
                            Text(item.marker).foregroundStyle(AppAppearance.accent)
                        }
                    }
                    .font(AppTypography.body)
                    .frame(minWidth: 16, alignment: .trailing)
                    AnyView(MarkdownPreparedBlocksView(blocks: item.blocks,
                        trailingTimestamp: item.id == list.items.last?.id ? trailingTimestamp : nil))
                        .font(AppTypography.body)
                        .foregroundStyle(RemoteIMStyle.textPrimary)
                        .frame(maxWidth: .infinity, alignment: .leading)
                }
                .accessibilityElement(children: .combine)
            }
        }
    }
}

private struct MarkdownCodeBlock: View {
    @Environment(\.wrapApprovalCommands) private var wrapsCommand
    let language: String
    let code: String
    let lineCount: Int
    @State private var copied = false
    @State private var copyFeedbackID: UUID?
    @Environment(\.markdownAssistantTypography) private var assistantTypography

    private var displayCode: String { code.hasSuffix("\n") ? String(code.dropLast()) : code }

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 6) {
                Image(systemName: "chevron.left.forwardslash.chevron.right")
                    .accessibilityHidden(true)
                Text(language.isEmpty ? "代码" : language)
                    .lineLimit(1)
                Spacer(minLength: 8)
                Text("\(lineCount) 行")
                    .foregroundStyle(RemoteIMStyle.textSecondary)
                Button {
                    // IM 与创作中心共用此块；只写入解析后的正文，保留缩进、空行和换行。
                    UIPasteboard.general.string = code
                    copied = true
                    copyFeedbackID = UUID()
                    UIAccessibility.post(notification: .announcement, argument: "代码已复制")
                } label: {
                    Image(systemName: copied ? "checkmark" : "doc.on.doc")
                        .font(AppTypography.symbol(size: 14, weight: .medium))
                        .frame(width: 44, height: 44)
                        .contentShape(Rectangle())
                }
                .buttonStyle(.plain)
                .accessibilityLabel(copied ? "代码已复制" : "复制代码")
                .accessibilityHint("复制此代码块的全部内容")
                .accessibilityIdentifier("markdown-code-copy")
            }
            .font(AppTypography.metadata.weight(.medium))
            .foregroundStyle(AppAppearance.heading)
            .padding(.leading, 12)
            .padding(.trailing, 4)
            .frame(maxWidth: .infinity, alignment: .leading)
            .background(AppAppearance.tableHeader)

            let source = Text(verbatim: displayCode.isEmpty ? " " : displayCode)
                .font(MarkdownCodeTypography.font(size: AppTypography.uiFont(.detail).pointSize))
                .lineSpacing(4)
                .foregroundStyle(RemoteIMStyle.textPrimary)
                .fixedSize(horizontal: !wrapsCommand, vertical: true)
                .padding(12)
            if wrapsCommand {
                source.frame(maxWidth: .infinity, alignment: .leading)
            } else {
                ScrollView(.horizontal, showsIndicators: true) { source }
                    .accessibilityIdentifier("markdown-code-scroll")
            }
        }
        .background(AppAppearance.codeBackground)
        .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 10, style: .continuous)
                .stroke(RemoteIMStyle.border.opacity(0.7), lineWidth: 0.5)
        )
        .onChange(of: code) { _ in
            copied = false
            copyFeedbackID = nil
        }
        // 每次点击重新计时；内容变化或消息离开视图时取消旧反馈任务。
        .task(id: copyFeedbackID) {
            guard copyFeedbackID != nil else { return }
            do {
                try await Task.sleep(nanoseconds: 1_500_000_000)
                copied = false
            } catch {}
        }
    }
}

private struct MarkdownTableView: View {
    let table: MarkdownTable
    @Environment(\.appTextScale) private var textScale
    @Environment(\.appFontFamily) private var fontFamily
    private var columnWidths: [CGFloat] { table.columnWidths(family: fontFamily).map { $0 * textScale } }
    @Environment(\.markdownAssistantTypography) private var assistantTypography

    init(table: MarkdownTable) {
        self.table = table
    }

    var body: some View {
        let widths = columnWidths
        return ScrollView(.horizontal, showsIndicators: true) {
            VStack(alignment: .leading, spacing: 0) {
                HStack(alignment: .top, spacing: 0) {
                    ForEach(0..<widths.count, id: \.self) { column in
                        tableCell(
                            table.headers[safe: column] ?? "",
                            isHeader: true,
                            width: widths[column],
                            alignment: table.alignments[safe: column] ?? .unspecified
                        )
                    }
                }
                .background(AppAppearance.tableHeader)
                ForEach(Array(table.rows.enumerated()), id: \.offset) { rowIndex, row in
                    HStack(alignment: .top, spacing: 0) {
                        ForEach(0..<widths.count, id: \.self) { column in
                            tableCell(
                                row[safe: column] ?? "",
                                isHeader: false,
                                width: widths[column],
                                alignment: table.alignments[safe: column] ?? .unspecified
                            )
                        }
                    }
                    .background(
                        rowIndex.isMultiple(of: 2)
                            ? RemoteIMStyle.panelBackground : AppAppearance.tableAlternate
                    ).overlay(alignment: .bottom) {
                        Rectangle().fill(RemoteIMStyle.border.opacity(0.6)).frame(height: 0.5)
                    }
                }
            }
            .clipShape(RoundedRectangle(cornerRadius: 10, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 10, style: .continuous)
                    .stroke(RemoteIMStyle.border, lineWidth: 0.5)
            )
        }
    }

    private func tableCell(_ text: MarkdownInlineContent, isHeader: Bool, width: CGFloat,
                           alignment: MarkdownColumnAlignment) -> some View {
        MarkdownInlineText(text: text)
            .font(AppTypography.body.weight(isHeader ? .semibold : .regular))
            .foregroundStyle(RemoteIMStyle.textPrimary)
            .lineLimit(nil)
            .lineSpacing(AppTypography.lineSpacing * textScale)
            .multilineTextAlignment(alignment == .center ? .center : alignment == .trailing ? .trailing : .leading)
            .frame(width: max(1, width - 24), alignment: alignment == .center ? .top : alignment == .trailing ? .topTrailing : .topLeading)
            .padding(.horizontal, 12)
            .padding(.vertical, 10)
            .frame(width: width, alignment: .topLeading)
    }
}

// Strip only an actual leading transport marker. Whitespace belongs to the
// Markdown grammar (especially indented code); do not globally trim the source.
private func cleanRemoteIMMessageDisplayText(_ source: String) -> String {
    for prefix in ["\u{2063}\u{200B}\u{200C}\u{200D}\u{2063}",
                   "【AICLI 输出】", "[AICLI 输出]", "【AICLI输出】", "[AICLI输出]"] {
        if source.hasPrefix(prefix) { return String(source.dropFirst(prefix.count)) }
    }
    return source
}

private extension Array {
    subscript(safe index: Int) -> Element? {
        indices.contains(index) ? self[index] : nil
    }
}

private struct AudioRecorderReference: @unchecked Sendable {
    let value: AVAudioRecorder
    let url: URL?
}

// Encode once on capture. Both IM providers and Studio send the same
// short mono AAC file, matching the Android voice recording profile.
enum VoiceRecordingFormat {
    static var settings: [String: Any] {
        [AVFormatIDKey: Int(kAudioFormatMPEG4AAC), AVSampleRateKey: 16_000,
         AVNumberOfChannelsKey: 1, AVEncoderBitRateKey: 32_000]
    }
}

private final class NativeVoiceRecorder: @unchecked Sendable {
    private var recorder: AVAudioRecorder?
    private var recordingURL: URL?
    private var sessionID: UUID?
    deinit {
        guard let recorder else { return }
        let reference = AudioRecorderReference(value: recorder, url: recordingURL)
        RemoteIMBackgroundWork.audioQueue.async {
            reference.value.stop()
            if let url = reference.url { try? FileManager.default.removeItem(at: url) }
        }
    }

    @MainActor
    func start(id: UUID, cancellation: RemoteIMBackgroundWork.Cancellation) async throws {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
            RemoteIMBackgroundWork.audioQueue.async { [self] in
                var pendingURL: URL?
                var pendingRecorder: AVAudioRecorder?
                do {
                    try cancellation.check()
                    let session = AVAudioSession.sharedInstance()
                    try session.setCategory(.playAndRecord, mode: .spokenAudio, options: [.defaultToSpeaker])
                    try session.setActive(true)
                    try cancellation.check()
                    let url = RemoteIMMediaStorage.fileURL(category: .outgoingVoices,
                        stem: "remote-im-voice-\(UUID().uuidString)", pathExtension: "m4a")
                    pendingURL = url
                    let next = try AVAudioRecorder(url: url, settings: VoiceRecordingFormat.settings)
                    next.isMeteringEnabled = true
                    pendingRecorder = next
                    next.prepareToRecord()
                    guard next.record() else { throw VoiceRecorderError.startFailed }
                    try cancellation.check()
                    recorder = next; recordingURL = url
                    sessionID = id
                    continuation.resume()
                } catch {
                    pendingRecorder?.stop()
                    if let url = pendingURL { try? FileManager.default.removeItem(at: url) }
                    continuation.resume(throwing: error)
                }
            }
        }
    }

    func level(id: UUID) async -> CGFloat {
        await withCheckedContinuation { result in
            RemoteIMBackgroundWork.audioQueue.async { [self] in
                guard sessionID == id, let recorder else { result.resume(returning: 0); return }
                recorder.updateMeters()
                result.resume(returning: CGFloat((recorder.averagePower(forChannel: 0) + 55) / 50))
            }
        }
    }

    @MainActor
    func stop(id: UUID) async -> RemoteIMVoiceRecording? {
        await withCheckedContinuation { continuation in
            RemoteIMBackgroundWork.audioQueue.async { [self] in
                guard sessionID == id, let recorder, let url = recordingURL else {
                    continuation.resume(returning: nil); return
                }
                // Match the encoded duration shown after download. Permission
                // prompts and delayed stop callbacks must not count as speech.
                let duration = max(1, Int(recorder.currentTime.rounded()))
                recorder.stop()
                self.recorder = nil; recordingURL = nil; sessionID = nil
                continuation.resume(returning: RemoteIMVoiceRecording(fileURL: url, durationSeconds: duration))
            }
        }
    }

    @MainActor
    func cancel(id: UUID) {
        RemoteIMBackgroundWork.audioQueue.async { [self] in
            guard sessionID == id else { return }
            recorder?.stop(); recorder = nil; sessionID = nil
            if let url = recordingURL { try? FileManager.default.removeItem(at: url) }
            recordingURL = nil
        }
    }
}

@MainActor
private final class VoiceMessageRecorder: ObservableObject {
    @Published private(set) var isRecording = false
    private let native = NativeVoiceRecorder()
    private var sessionID: UUID?
    private var cancellation: RemoteIMBackgroundWork.Cancellation?

    private var meterTask: Task<Void, Never>?

    func discard(_ url: URL) {
        RemoteIMBackgroundWork.audioQueue.async { try? FileManager.default.removeItem(at: url) }
    }

    private func meter(id: UUID, levels: VoiceLevels) {
        meterTask = Task { [weak self] in
            while !Task.isCancelled, let self, self.sessionID == id {
                let level = await self.native.level(id: id)
                guard self.sessionID == id else { return }
                levels.push(level)
                try? await Task.sleep(for: .milliseconds(70))
            }
        }
    }
    func start(levels: VoiceLevels) async throws {
        guard sessionID == nil else { return }
        let id = UUID(), cancellation = RemoteIMBackgroundWork.Cancellation()
        sessionID = id; self.cancellation = cancellation
        #if DEBUG && targetEnvironment(simulator)
        if VoiceHoldFixture.enabled {
            isRecording = true
            meterTask = Task {
                while !Task.isCancelled {
                    for value in VoiceHoldFixture.levels {
                        guard !Task.isCancelled else { return }
                        levels.push(value)
                        try? await Task.sleep(for: .milliseconds(70))
                    }
                }
            }
            return
        }
        #endif
        do {
            let granted = await withCheckedContinuation { continuation in
                AVAudioSession.sharedInstance().requestRecordPermission { continuation.resume(returning: $0) }
            }
            guard granted else { throw VoiceRecorderError.microphonePermissionDenied }
            try cancellation.check(); try Task.checkCancellation()
            try await native.start(id: id, cancellation: cancellation)
            guard sessionID == id, !Task.isCancelled else { native.cancel(id: id); throw CancellationError() }
            isRecording = true
            meter(id: id, levels: levels)
        } catch {
            native.cancel(id: id)
            if sessionID == id { sessionID = nil; self.cancellation = nil; isRecording = false }
            throw error
        }
    }

    func stop() async -> RemoteIMVoiceRecording? {
        guard let id = sessionID else { return nil }
        cancellation?.cancel(); cancellation = nil
        sessionID = nil; isRecording = false
        meterTask?.cancel(); meterTask = nil
        #if DEBUG && targetEnvironment(simulator)
        if VoiceHoldFixture.enabled { return try? VoiceHoldFixture.recording() }
        #endif
        return await native.stop(id: id)
    }

    func cancel() {
        meterTask?.cancel(); meterTask = nil
        cancellation?.cancel(); cancellation = nil
        guard let id = sessionID else { return }
        sessionID = nil; isRecording = false
        native.cancel(id: id)
    }
}

private enum VoiceRecorderError: LocalizedError {
    case microphonePermissionDenied
    case startFailed

    var errorDescription: String? {
        switch self {
        case .microphonePermissionDenied:
            return "没有麦克风权限"
        case .startFailed:
            return "录音启动失败"
        }
    }
}

struct RemoteIMSlashCommandBar: View {
    let commands: [RemoteIMSlashCommand]
    let visibleHeight: CGFloat
    let onSelect: (RemoteIMSlashCommand) -> Void

    private let rowHeight: CGFloat = 44
    private let rowSpacing: CGFloat = 8
    private let verticalPadding: CGFloat = 16

    var body: some View {
        ScrollView(.vertical, showsIndicators: commands.count > 4) {
            VStack(spacing: 8) {
                ForEach(commands) { command in
                    Button {
                        onSelect(command)
                    } label: {
                        HStack(spacing: 6) {
                            Text(command.command)
                                .font(AppTypography.detailMonospaced.weight(.semibold))
                                .foregroundStyle(AppAppearance.accent)
                            Text(command.label)
                                .font(AppTypography.metadata.weight(.medium))
                                .foregroundStyle(RemoteIMStyle.textSecondary)
                            Spacer(minLength: 0)
                        }
                        .padding(.horizontal, 11)
                        .frame(height: rowHeight)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(AppAppearance.accentSoft, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
                        .overlay(
                            RoundedRectangle(cornerRadius: 12, style: .continuous)
                                .stroke(AppAppearance.accentSoft, lineWidth: 1)
                        )
                    }
                    .buttonStyle(.plain)
                    .accessibilityIdentifier("slash-command-" + command.name)
                }
            }
            .padding(.horizontal, 2)
            .padding(.vertical, verticalPadding / 2)
        }
        .frame(height: panelHeight)
    }

    private var panelHeight: CGFloat {
        let spacingHeight = CGFloat(max(commands.count - 1, 0)) * rowSpacing
        let contentHeight = CGFloat(commands.count) * rowHeight + spacingHeight + verticalPadding
        let availableHeight = max(160, visibleHeight * 0.68)
        return min(contentHeight, availableHeight)
    }
}

private enum RemoteIMPickedMediaError: LocalizedError {
    case videoReadFailed
    case videoTrackMissing
    case coverGenerationFailed

    var errorDescription: String? {
        switch self {
        case .videoReadFailed:
            return "视频读取失败"
        case .videoTrackMissing:
            return "所选文件没有可用的视频轨道"
        case .coverGenerationFailed:
            return "视频封面生成失败"
        }
    }
}

private struct RemoteIMPickedVideoTransfer: Transferable, Sendable {
    let fileURL: URL

    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(contentType: .movie) { video in
            SentTransferredFile(video.fileURL)
        } importing: { received in
            let sourceURL = received.file
            let targetURL = try await RemoteIMBackgroundWork.file {
                let sourceExtension = sourceURL.pathExtension.trimmingCharacters(in: .whitespacesAndNewlines)
                let targetURL = RemoteIMMediaStorage.fileURL(
                    category: .outgoingVideos,
                    stem: "remote-im-video-\(UUID().uuidString)",
                    pathExtension: sourceExtension.isEmpty ? "mov" : sourceExtension
                )
                try FileManager.default.copyItem(at: sourceURL, to: targetURL)
                return targetURL
            }
            return RemoteIMPickedVideoTransfer(fileURL: targetURL)
        }
    }
}

struct ComposerAttachmentPanel: View {
    let canSendImage: Bool
    let canSendVideo: Bool
    let canSendFile: Bool
    let canSendVoice: Bool
    let openLibrary: () -> Void
    let openCamera: () -> Void
    let openFile: () -> Void
    let openVoiceInput: () -> Void
    var openMusic: (() -> Void)? = nil
    var openScreenShare: (() -> Void)? = nil
    var screenShareTitle = "共享屏幕"
    var showsVoiceInput = true
    var usesWhiteIconTiles = false
    var showsCamera = true

    private var columns: [GridItem] {
        Array(
            repeating: GridItem(.flexible(), spacing: 12, alignment: .top),
            count: showsVoiceInput || openMusic != nil ? 4 : (showsCamera ? 3 : 2)
        )
    }

    var body: some View {
        LazyVGrid(columns: columns, alignment: .center, spacing: 14) {
            actionButton(
                title: "相册",
                systemImage: "photo",
                enabled: canSendImage || canSendVideo,
                action: openLibrary
            )
            if showsCamera {
            actionButton(
                title: "拍摄",
                systemImage: "camera.fill",
                enabled: canSendImage,
                action: openCamera
            )
            }
            actionButton(
                title: "文件",
                systemImage: "doc.fill",
                enabled: canSendFile,
                action: openFile
            )
            if let openMusic {
                actionButton(
                    title: "音乐",
                    systemImage: "music.note",
                    enabled: true,
                    action: openMusic
                )
            }
            if let openScreenShare {
                actionButton(
                    title: screenShareTitle,
                    systemImage: "rectangle.on.rectangle",
                    enabled: true,
                    action: openScreenShare
                )
            }
            if showsVoiceInput {
                actionButton(
                    title: "语音输入",
                    systemImage: "mic.fill",
                    enabled: canSendVoice,
                    action: openVoiceInput
                )
            }
        }
        .padding(.horizontal, 18)
        .padding(.top, 18)
        .padding(.bottom, 20)
        .background(usesWhiteIconTiles ? AppAppearance.groupedPage : RemoteIMStyle.pageBackground, ignoresSafeAreaEdges: [])
    }

    private func actionButton(
        title: String,
        systemImage: String,
        enabled: Bool,
        action: @escaping () -> Void
    ) -> some View {
        Button(action: action) {
            VStack(spacing: 8) {
                if usesWhiteIconTiles {
                    // The tile owns its size; an SF Symbol's intrinsic aspect ratio
                    // must not shrink the background to the glyph. Narrow columns
                    // can reduce the square below the normal 64-point edge.
                    RoundedRectangle(cornerRadius: 16, style: .continuous)
                        .fill(AppAppearance.panel)
                        .aspectRatio(1, contentMode: .fit)
                        .frame(maxWidth: 64)
                        .overlay {
                            Image(systemName: systemImage)
                                .font(AppTypography.symbol(size: 28, weight: .medium))
                                .foregroundStyle(enabled ? AppAppearance.secondary
                                    : RemoteIMStyle.textSecondary.opacity(0.5))
                        }
                        .frame(maxWidth: .infinity)
                } else {
                    Image(systemName: systemImage)
                        .font(AppTypography.symbol(size: usesWhiteIconTiles ? 28 : 25, weight: .medium))
                        .foregroundStyle(
                            enabled ? (usesWhiteIconTiles ? AppAppearance.secondary : actionColor(systemImage)) : RemoteIMStyle.textSecondary.opacity(0.5)
                        )
                        .frame(maxWidth: .infinity)
                        .aspectRatio(1, contentMode: .fit)
                        .background(
                            usesWhiteIconTiles ? AppAppearance.panel : (enabled ? actionColor(systemImage).opacity(0.09) : RemoteIMStyle.panelBackground),
                            in: RoundedRectangle(cornerRadius: usesWhiteIconTiles ? 16 : 13, style: .continuous)
                        )
                }
                Text(title)
                    .font(AppTypography.metadata.weight(.medium))
                    .foregroundStyle(
                        enabled ? RemoteIMStyle.textSecondary : RemoteIMStyle.textSecondary.opacity(0.5)
                    )
                    .lineLimit(1)
            }
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(!enabled)
        .accessibilityLabel(title)
    }

    private func actionColor(_ symbol: String) -> Color {
        switch symbol {
        case "sparkles": return AppAppearance.accent
        case "photo": return AppAppearance.accent
        case "camera.fill": return AppAppearance.accent
        case "doc.fill": return AppAppearance.accent
        case "music.note": return AppAppearance.accent
        case "mic.fill": return AppAppearance.accent
        default: return AppAppearance.accent
        }
    }
}

private struct ComposerView: View {
    let peerUserID: String
    @Binding var isAttachmentPanelPresented: Bool
    @EnvironmentObject private var appState: RemoteIMAppState
    @EnvironmentObject private var navigationArrival: ChatNavigationArrival
    @ObservedObject var draft: RemoteIMDraftState
    let transcriptionPresentation: VoiceTranscriptionPresentation
    var studio: StudioComposerActions? = nil
    @StateObject private var voiceRecorder = VoiceMessageRecorder()
    @StateObject private var realtimeSpeechRecognizer = RealtimeSpeechRecognizer()
    @State private var isVoiceMode = false
    @State private var holdID: UUID?
    @State private var conversion: Task<Void, Never>?
    @Environment(\.scenePhase) private var scenePhase
    @State private var isPressingVoice = false
    @State private var isCancellingVoice = false
    @State private var realtimeStartTask: Task<Bool, Never>?
    @State private var composerFocusRequestGeneration = 0
    @State private var isCameraPresented = false
    private enum ConfirmedCapture { case photo(UIImage), video(ComposerMovie) }
    @State private var cameraIdentity = ""
    @State private var confirmedCapture: ConfirmedCapture?
    @State private var isPhotoPickerPresented = false
    @State private var isFileImporterPresented = false
    @State private var selectedMediaItems: [PhotosPickerItem] = []
    @State private var keyboardVisibleHeight = UIScreen.main.bounds.height
    @State private var composerEditingController = ComposerTextEditingController()
    @State private var composerEditMenuState: ComposerEditMenuState?

    var body: some View {
        VStack(spacing: 0) {
            VStack(spacing: 8) {
                if !isVoiceMode && !commandSuggestions.isEmpty {
                    RemoteIMSlashCommandBar(
                        commands: commandSuggestions,
                        visibleHeight: keyboardVisibleHeight
                    ) { command in
                        draft.text = command.command
                    }
                }

                quoteBar

                composerInputRow
            }
            .padding(.horizontal, 16)
            .padding(.top, 12)
            .padding(.bottom, 10)

            if isAttachmentPanelPresented {
                Divider().background(RemoteIMStyle.border)
                ComposerAttachmentPanel(
                    canSendImage: studio == nil ? appState.canSendImage : canOpenAttachmentPanel,
                    canSendVideo: studio == nil ? appState.canSendVideo : canOpenAttachmentPanel,
                    canSendFile: studio == nil ? appState.canSendFile : canOpenAttachmentPanel,
                    canSendVoice: canRecordVoice,
                    openLibrary: {
                        isAttachmentPanelPresented = false
                        if let studio { studio.photo() }
                        else { Task { await openPhotoPicker() } }
                    },
                    openCamera: {
                        isAttachmentPanelPresented = false
                        Task { await openCamera() }
                    },
                    openFile: {
                        isAttachmentPanelPresented = false
                        if let studio { studio.file() }
                        else { isFileImporterPresented = true }
                    },
                    openVoiceInput: { setVoiceMode(true) },
                    usesWhiteIconTiles: true,
                    showsCamera: studio == nil || studio?.capture != nil
                )
                .transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .animation(.easeOut(duration: 0.18), value: isAttachmentPanelPresented)
        .onChange(of: draft.quote) { quote in
            if quote != nil {
                composerFocusRequestGeneration &+= 1
            }
        }
        .remoteIMBarGeometryProbe("im-chat-composer-frame")
        .remoteIMBarBackground(edges: .bottom, opacity: RemoteIMStyle.conversationBarOpacity)
        .overlay(alignment: .top) {
            RemoteIMBarSeparator()
        }
        .photosPicker(
            isPresented: $isPhotoPickerPresented,
            selection: $selectedMediaItems,
            maxSelectionCount: 20,
            selectionBehavior: .ordered,
            matching: .any(of: [.images, .videos]),
            photoLibrary: .shared()
        )
        .fullScreenCover(isPresented: $isCameraPresented, onDismiss: dispatchCapture) {
            ComposerCamera(confirm: "发送", onPhoto: { image in
                confirmedCapture = .photo(image)
                isCameraPresented = false
            }, onVideo: { movie in
                confirmedCapture = .video(movie)
                isCameraPresented = false
            }, onCancel: { isCameraPresented = false })
        }
        .fileImporter(
            isPresented: $isFileImporterPresented,
            allowedContentTypes: [.item],
            allowsMultipleSelection: false
        ) { result in
            Task { await sendSelectedFile(result) }
        }
        .onChange(of: selectedMediaItems) { items in
            guard !items.isEmpty else { return }
            Task { await sendSelectedMedia(items) }
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillChangeFrameNotification)) {
            notification in updateKeyboardVisibleHeight(from: notification)
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillHideNotification)) { _ in
            keyboardVisibleHeight = UIScreen.main.bounds.height
        }
        .onAppear {
            transcriptionPresentation.onCancel = cancelVoiceLongPress
            transcriptionPresentation.onEdit = {
                Task {
                    await handleVoicePressEnded(translation: .zero, sendsVoiceDirectly: false,
                                               explicitTarget: .edit)
                }
            }
            realtimeSpeechRecognizer.onLiveTextUpdate = {
                [weak transcriptionPresentation] text, sessionID in
                guard transcriptionPresentation?.target != nil else { return }
                transcriptionPresentation?.updateLiveText(text, sessionID: sessionID)
            }
            realtimeSpeechRecognizer.onFailure = { error, _ in
                // stop 前收到服务端错误同样结束长按，保留输入草稿且不发送部分识别结果。
                isPressingVoice = false
                isCancellingVoice = false
                transcriptionPresentation.reset()
                appState.errorMessage = "语音转文字失败，未发送：\(error.localizedDescription)"
            }
        }
        .onChange(of: scenePhase) { phase in
            if phase == .background { cancelVoiceLongPress() }
        }
        .onChange(of: peerUserID) { _ in cancelVoiceLongPress() }
        .onChange(of: appState.remoteDiagnosticsIdentity) { _ in
            // 账号更替连同等待中的凭据请求一起退出；迟到的识别结果不能写入新账号。
            cancelVoiceLongPress()
        }
        .onDisappear {
            if studio == nil { appState.updateHumanTyping(false, to: peerUserID) }
            composerEditMenuState = nil
            realtimeSpeechRecognizer.onLiveTextUpdate = nil
            realtimeSpeechRecognizer.onFailure = nil
            transcriptionPresentation.onCancel = nil
            transcriptionPresentation.onEdit = nil
            cancelVoiceLongPress()
            isAttachmentPanelPresented = false
        }
    }

    @ViewBuilder
    private var quoteBar: some View {
        if let quote = draft.quote {
            HStack(spacing: 8) {
                Capsule()
                    .fill(AppAppearance.accent)
                    .frame(width: 3, height: 26)
                Text(replyQuoteTitle(quote))
                    .font(AppTypography.metadata)
                    .foregroundStyle(AppAppearance.secondary)
                    .lineLimit(1)
                Spacer(minLength: 4)
                Button {
                    appState.cancelReply()
                } label: {
                    Image(systemName: "xmark")
                        .font(AppTypography.symbol(size: 12, weight: .bold))
                        .frame(width: 30, height: 30)
                }
                .buttonStyle(.plain)
                .foregroundStyle(AppAppearance.secondary)
                .accessibilityLabel("取消引用回复")
            }
            .padding(.leading, 9)
            .padding(.trailing, 4)
            .frame(height: 40)
            .background(AppAppearance.accent.opacity(0.12), in: RoundedRectangle(cornerRadius: 9))
        }
    }

    private func replyQuoteTitle(_ quote: RemoteIMQuote) -> String {
        quote.senderID.isEmpty ? quote.digest : "回复 \(quote.senderID)：\(quote.digest)"
    }

    private var canRecordVoice: Bool {
        guard let studio else { return appState.canSendVoice }
        return !studio.busy && !studio.hasAttachment
    }

    private var composerInputRow: some View {
        HStack(alignment: .bottom, spacing: 8) {
            voiceModeButton.disabled(studio != nil && !canRecordVoice && !isVoiceMode)
            if isVoiceMode {
                PressToTalkButton(
                    isPressing: isPressingVoice,
                    isCancelling: isCancellingVoice,
                    isEnabled: canRecordVoice,
                    idleTitle: "按住 发语音",
                    onChanged: { drag in
                        handleVoicePressChanged(translation: drag.translation,
                            showsTranscriptionHighlight: false, location: drag.location)
                    },
                    onEnded: { drag in
                        Task {
                            await handleVoicePressEnded(translation: drag.translation,
                                sendsVoiceDirectly: true, location: drag.location)
                        }
                    }
                )
            } else {
                textComposer
            }
            attachmentButton
        }
    }

    private var voiceModeButton: some View {
        Button {
            composerEditMenuState = nil
            setVoiceMode(!isVoiceMode)
        } label: {
            Image(systemName: isVoiceMode ? "keyboard" : "speaker.wave.2")
                .font(AppTypography.symbol(size: 18, weight: .bold))
                .frame(width: 44, height: 44)
                .background(AppAppearance.accentSoft, in: Circle())
                .overlay(Circle().stroke(RemoteIMStyle.border, lineWidth: 1))
        }
        .buttonStyle(.plain)
        .foregroundStyle(AppAppearance.accent)
        .accessibilityLabel(isVoiceMode ? "切换到键盘" : "切换到语音")
    }

    private var attachmentButton: some View {
        Button {
            composerEditMenuState = nil
            if isAttachmentPanelPresented {
                isAttachmentPanelPresented = false
            } else {
                dismissKeyboard()
                isAttachmentPanelPresented = true
            }
        } label: {
            Image(systemName: "plus")
                .font(AppTypography.symbol(size: 20, weight: .semibold))
                .frame(width: 44, height: 44)
                .background(AppAppearance.panel, in: Circle())
                .overlay(Circle().stroke(RemoteIMStyle.border, lineWidth: 1))
        }
        .buttonStyle(.plain)
        .foregroundStyle(
            canOpenAttachmentPanel ? AppAppearance.text : AppAppearance.secondary
        )
        .disabled(!canOpenAttachmentPanel)
        .accessibilityLabel(isAttachmentPanelPresented ? "收起更多功能" : "展开更多功能")
    }

    private var textComposer: some View {
        ComposerTextView(
                text: Binding(
                    get: { draft.text },
                    set: { draft.updateFromEditor($0); studio?.changed() }
                ),
                onSubmit: submitDraft,
                focusRequestGeneration: composerFocusRequestGeneration,
                editingController: composerEditingController,
                onEditMenuRequested: updateComposerEditMenu,
                onEditMenuDismissed: dismissComposerEditMenu,
                onTypingActivityChanged: { active in
                    if studio == nil { appState.updateHumanTyping(active, to: peerUserID) }
                },
                voiceTranscriptionEnabled: canRecordVoice && draft.text.isEmpty,
                onVoiceLongPressChanged: { translation, location in
                    handleVoicePressChanged(
                        translation: translation,
                        showsTranscriptionHighlight: true,
                        location: location
                    )
                },
                onVoiceLongPressEnded: { translation, location in
                    Task {
                        await handleVoicePressEnded(
                            translation: translation,
                            sendsVoiceDirectly: false,
                            location: location
                        )
                    }
                },
                onVoiceLongPressCancelled: cancelVoiceLongPress,
                registerTextView: { navigationArrival.composerView = $0 },
                accessibilityIdentifier: studio == nil ? "message-composer-text-view" : "studio-input",
                accessibilityLabel: "消息输入框，长按语音转文字"
        )
        // 提示只覆盖输入框，不参与测高；空框与底导航共用44pt控制高度。
        .overlay(alignment: .topLeading) {
            if draft.text.isEmpty {
                Text(textComposerPrompt)
                    .font(ChatTypography.body.weight(isPressingVoice ? .semibold : .regular))
                    .foregroundStyle(textComposerPromptColor)
                    .padding(.horizontal, 13)
                    .padding(.vertical, 13)
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            }
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(AppAppearance.panel,
                    in: RoundedRectangle(cornerRadius: 14, style: .continuous))
        .overlay(
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .stroke(
                    appState.canSend ? AppAppearance.focus : AppAppearance.controlBorder,
                    lineWidth: appState.canSend ? 1.5 : 1
                )
        )
        .overlay(alignment: .topLeading) {
            if let state = composerEditMenuState {
                ComposerEditActionBar(
                    state: state,
                    pasteTarget: composerEditingController.textView,
                    perform: performComposerEditAction
                )
                .offset(x: 4, y: -50)
                .transition(.opacity)
                .zIndex(20)
            }
        }
        .zIndex(composerEditMenuState == nil ? 0 : 20)
    }

    private func updateComposerEditMenu(_ state: ComposerEditMenuState) {
        let nextState = state.hasActions ? state : nil
        guard composerEditMenuState != nextState else { return }
        withAnimation(.easeOut(duration: 0.1)) { composerEditMenuState = nextState }
    }

    private func dismissComposerEditMenu() {
        guard composerEditMenuState != nil else { return }
        withAnimation(.easeOut(duration: 0.08)) { composerEditMenuState = nil }
    }

    private var commandSuggestions: [RemoteIMSlashCommand] {
        studio == nil ? RemoteIMSlashCommand.suggestions(for: draft.text) : []
    }

    private var canOpenAttachmentPanel: Bool {
        if let studio { return !studio.hasAttachment && !studio.busy }
        return appState.canSendImage || appState.canSendVideo || appState.canSendFile || appState.canSendVoice
    }

    private func performComposerEditAction(_ action: ComposerEditAction) {
        composerEditingController.perform(action)
        switch action {
        case .select, .selectAll:
            let nextState = composerEditingController.menuState()
            composerEditMenuState = nextState.hasActions ? nextState : nil
        case .paste, .cut, .copy, .readAloud, .newLine:
            composerEditMenuState = nil
        }
    }

    private func setVoiceMode(_ enabled: Bool) {
        isAttachmentPanelPresented = false
        guard RemoteIMVoiceModeTransitionPolicy.requiresCleanup(
            current: isVoiceMode,
            target: enabled
        ) else { return }
        cancelVoiceLongPress()
        isVoiceMode = enabled
    }

    private var textComposerPrompt: String {
        if isCancellingVoice { return "松开取消" }
        if transcriptionPresentation.target == .edit { return "松开编辑" }
        if isPressingVoice { return "松手发送" }
        return "可按住 转文字"
    }

    private var textComposerPromptColor: Color {
        if isCancellingVoice { return AppAppearance.danger }
        return isPressingVoice ? AppAppearance.accent : AppAppearance.secondary
    }

    private func openPhotoPicker() async {
        guard appState.canSendImage || appState.canSendVideo else { return }
        guard await requestPhotoLibraryPermission() else {
            appState.errorMessage = "没有相册权限，请在系统设置中允许访问照片"
            return
        }
        isPhotoPickerPresented = true
    }

    // Queue only after the original conversation is visible again. Enqueuing
    // during full-screen dismissal loses its follow-latest event on long chats.
    private func dispatchCapture() {
        let owner = cameraIdentity
        let capture = confirmedCapture
        confirmedCapture = nil
        guard let capture, cameraTargetIsCurrent(owner) else { return }
        Task {
            guard cameraTargetIsCurrent(owner) else { return }
            if let studio {
                guard let send = studio.capture else { return }
                do {
                    switch capture {
                    case .photo(let image):
                        let photo = RemoteIMImageEncodingInput(image: image)
                        let url = try await RemoteIMBackgroundWork.file {
                            guard let data = photo.image.jpegData(compressionQuality: 0.9) else {
                                throw RemoteIMPickedMediaError.coverGenerationFailed
                            }
                            let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".jpg")
                            try data.write(to: url, options: .atomic)
                            return url
                        }
                        defer { try? FileManager.default.removeItem(at: url) }
                        guard cameraTargetIsCurrent(owner) else { return }
                        try await send(url, true)
                    case .video(let movie):
                        defer { withExtendedLifetime(movie) {} }
                        try await send(movie.url, false)
                    }
                } catch { appState.showTransientError(error.localizedDescription) }
                return
            }
            switch capture {
            case .photo(let image): await sendCapturedPhoto(image, identity: owner)
            case .video(let movie): await sendCapturedVideo(movie, identity: owner)
            }
        }
    }

    private func cameraTargetIsCurrent(_ owner: String) -> Bool {
        guard owner == appState.remoteDiagnosticsIdentity else { return false }
        if let studio { return studio.capture != nil && !studio.busy && !studio.hasAttachment }
        return appState.selectedContact?.userID == peerUserID
    }

    private func openCamera() async {
        let owner = appState.remoteDiagnosticsIdentity
        guard studio != nil || appState.canSendImage, cameraTargetIsCurrent(owner) else { return }
        if !ComposerCamera.simulated {
            guard UIImagePickerController.isSourceTypeAvailable(.camera) else {
                appState.errorMessage = "当前设备不支持拍摄"
                return
            }
            guard await requestCameraPermission() else {
                appState.errorMessage = "没有相机权限，请在系统设置中允许\(AppVersion.displayName)使用相机"
                return
            }
        }
        guard cameraTargetIsCurrent(owner) else { return }
        cameraIdentity = owner
        confirmedCapture = nil
        isCameraPresented = true
    }

    private func requestCameraPermission() async -> Bool {
        switch AVCaptureDevice.authorizationStatus(for: .video) {
        case .authorized:
            return true
        case .notDetermined:
            return await withCheckedContinuation { continuation in
                AVCaptureDevice.requestAccess(for: .video) { granted in
                    continuation.resume(returning: granted)
                }
            }
        case .denied, .restricted:
            return false
        @unknown default:
            return false
        }
    }

    private func requestPhotoLibraryPermission() async -> Bool {
        switch PHPhotoLibrary.authorizationStatus(for: .readWrite) {
        case .authorized, .limited:
            return true
        case .notDetermined:
            let status = await withCheckedContinuation { continuation in
                PHPhotoLibrary.requestAuthorization(for: .readWrite) { status in
                    continuation.resume(returning: status)
                }
            }
            return status == .authorized || status == .limited
        case .denied, .restricted:
            return false
        @unknown default:
            return false
        }
    }

    private func submitDraft() {
        if let studio { studio.submit(); return }
        guard appState.canSend else { return }
        if studio == nil { appState.updateHumanTyping(false, to: peerUserID) }
        Task { await appState.sendDraft(to: peerUserID) }
    }

    private func updateKeyboardVisibleHeight(from notification: Notification) {
        guard
            let endFrame = notification.userInfo?[UIResponder.keyboardFrameEndUserInfoKey] as? CGRect
        else {
            keyboardVisibleHeight = UIScreen.main.bounds.height
            return
        }

        let screenHeight = UIScreen.main.bounds.height
        keyboardVisibleHeight = max(0, min(screenHeight, endFrame.minY))
        if endFrame.minY < screenHeight - 1 {
            isAttachmentPanelPresented = false
        }
    }

    private func handleVoicePressChanged(
        translation: CGSize,
        showsTranscriptionHighlight: Bool,
        location: CGPoint? = nil
    ) {
        guard canRecordVoice, conversion == nil else { return }
        if !isPressingVoice {
            isPressingVoice = true
            if showsTranscriptionHighlight {
                transcriptionPresentation.prepareForNewSession(
                    account: appState.remoteDiagnosticsAccountTag,
                    peer: appState.chatState.selectedPeerID ?? "",
                    gestureOrigin: location
                )
                transcriptionPresentation.target = .send
                AppDiagnosticLog.shared.record(
                    level: .info,
                    category: "asr",
                    event: "gesture-started",
                    fields: ["mode": "transcription"].merging(transcriptionPresentation.diagnosticFields) {
                        _, context in context
                    })
                realtimeStartTask = Task { await startRealtimeTranscription() }
            } else {
                let id = UUID(), levels = VoiceLevels()
                holdID = id
                ConversationVoicePlayback.shared.stop()
                transcriptionPresentation.reset()
                transcriptionPresentation.recordingLevels = levels
                transcriptionPresentation.target = .send
                Task {
                    guard holdID == id, isPressingVoice else { return }
                    await startVoiceRecording(levels: levels, id: id)
                }
            }
        }
        if showsTranscriptionHighlight {
            let target = transcriptionTarget(for: translation, location: location)
            let nextIsCancelling = target == .cancel
            if isCancellingVoice != nextIsCancelling {
                isCancellingVoice = nextIsCancelling
            }
            if transcriptionPresentation.target != target {
                transcriptionPresentation.target = target
            }
        } else {
            let target = recordingTarget(translation, location)
            isCancellingVoice = target == .cancel
            transcriptionPresentation.target = target
        }
    }

    // A vertical swipe outside the choices retains the existing cancel
    // gesture. Never turn a missed cancel into an accidental voice send.
    private func recordingTarget(_ translation: CGSize, _ location: CGPoint?) -> VoiceTranscriptionTarget {
        let target = transcriptionTarget(for: translation, location: location)
        return target == .send && translation.height < -70 ? .cancel : target
    }

    /// 处理语音手势松开：区分直接发语音、转写取消、编辑和发送四条路径。
    /// 转写完成后先收起顶层悬浮层，再把文本交给 IM 状态层；失败时保留聊天内容。
    private func handleVoicePressEnded(
        translation: CGSize,
        sendsVoiceDirectly: Bool,
        location: CGPoint? = nil,
        explicitTarget: VoiceTranscriptionTarget? = nil
    ) async {
        guard isPressingVoice else { return }
        isPressingVoice = false

        // 直接语音与转写是两条独立链路；直接语音取消不能触发文本发送。
        if sendsVoiceDirectly {
            let target = recordingTarget(translation, location)
            isCancellingVoice = false
            guard target != .cancel, canRecordVoice, let id = holdID else {
                cancelVoiceLongPress()
                return
            }
            if target == .edit { transcriptionPresentation.target = .finishingEdit }
            else { transcriptionPresentation.reset() }
            guard let recording = await voiceRecorder.stop() else {
                if holdID == id { cancelVoiceLongPress() }
                return
            }
            guard holdID == id else { voiceRecorder.discard(recording.fileURL); return }
            if target == .edit {
                conversion = Task { @MainActor in
                    defer {
                        voiceRecorder.discard(recording.fileURL)
                        if holdID == id {
                            holdID = nil
                            conversion = nil
                            transcriptionPresentation.reset()
                        }
                    }
                    do {
                        let text = try await realtimeSpeechRecognizer.transcribeRecording(recording.fileURL,
                            sentenceCredentialProvider: { try await appState.asrCredential(sentence: true) },
                            tencentCredentialProvider: { try await appState.asrCredential() },
                            aliyunCredentialProvider: { try await appState.aliyunASRCredential() }
                        ).trimmingCharacters(in: .whitespacesAndNewlines)
                        guard holdID == id, !Task.isCancelled else { return }
                        guard !text.isEmpty else {
                            appState.showTransientError("没有识别到文字，未发送")
                            return
                        }
                        conversion = nil
                        setVoiceMode(false)
                        draft.text += (draft.text.isEmpty ? "" : " ") + text
                        studio?.changed()
                        composerFocusRequestGeneration &+= 1
                    } catch {
                        guard holdID == id, !Task.isCancelled else { return }
                        appState.showTransientError("语音转文字失败，未发送：" + error.localizedDescription)
                    }
                }
            } else {
                holdID = nil
                if let studio { await studio.voice(recording) }
                else { await appState.sendVoiceRecording(recording, to: peerUserID) }
            }
            return
        }

        let diagnosticFields = transcriptionPresentation.diagnosticFields
        let releasedAt = ProcessInfo.processInfo.systemUptime
        let releaseTarget = explicitTarget ?? transcriptionTarget(for: translation, location: location)
        isCancellingVoice = false
        // 取消立即结束识别并收起浮层；编辑和发送都要等待最终转写回调。
        if releaseTarget == .cancel {
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "asr",
                event: "gesture-ended",
                fields: ["action": "cancel"].merging(diagnosticFields) { _, context in context }
            )
            realtimeStartTask?.cancel()
            realtimeStartTask = nil
            realtimeSpeechRecognizer.cancel()
            transcriptionPresentation.reset()
            return
        }

        let shouldEdit = releaseTarget == .edit
        AppDiagnosticLog.shared.record(
            level: .info,
            category: "asr",
            event: "gesture-ended",
            fields: ["action": shouldEdit ? "edit" : "send"].merging(diagnosticFields) { _, context in context }
        )
        transcriptionPresentation.target = shouldEdit ? .finishingEdit : .finishingSend
        let didStart = await realtimeStartTask?.value ?? realtimeSpeechRecognizer.isRecognizing
        realtimeStartTask = nil
        guard didStart, realtimeSpeechRecognizer.isRecognizing else {
            transcriptionPresentation.reset()
            return
        }
        do {
            let text = try await realtimeSpeechRecognizer.stop()
                .trimmingCharacters(in: .whitespacesAndNewlines)
            // 保留最终文字一小段时间让用户看清，再撤掉独立悬浮层；消息列表不参与该动画。
            if !text.isEmpty {
                transcriptionPresentation.showFinalTranscript(text)
                try? await Task.sleep(for: .milliseconds(240))
            }
            transcriptionPresentation.reset()
            guard !text.isEmpty else {
                AppDiagnosticLog.shared.record(level: .info, category: "asr",
                    event: "transcription-empty", fields: diagnosticFields)
                appState.showTransientError("没有识别到文字，未发送")
                return
            }
            // Keep the studio destination even when an ordinary contact was
            // selected earlier. Editing only updates this conversation's draft.
            if shouldEdit || studio != nil {
                draft.text = text
                studio?.changed()
                if shouldEdit { composerFocusRequestGeneration &+= 1 }
                else { studio?.submit() }
            } else {
                await appState.sendText(text, to: peerUserID)
            }
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "asr",
                event: "transcription-applied",
                fields: [
                    "duration_ms": String(Int((ProcessInfo.processInfo.systemUptime - releasedAt) * 1000)),
                    "action": shouldEdit ? "edit" : "send",
                    "characters": String(text.count),
                ].merging(diagnosticFields) { _, context in context }
            )
        } catch is CancellationError {
            transcriptionPresentation.reset()
        } catch {
            transcriptionPresentation.reset()
            AppDiagnosticLog.shared.record(level: .warning, category: "asr",
                event: "transcription-apply-failed",
                fields: ["code": String((error as NSError).code)]
                    .merging(diagnosticFields) { _, context in context })
            appState.errorMessage = "语音转文字失败，未发送：\(error.localizedDescription)"
        }
    }

    private func cancelVoiceLongPress() {
        holdID = nil
        conversion?.cancel(); conversion = nil
        voiceRecorder.cancel()
        transcriptionPresentation.reset()
        isPressingVoice = false
        isCancellingVoice = false
        realtimeStartTask?.cancel()
        realtimeStartTask = nil
        realtimeSpeechRecognizer.cancel()
    }

    private func transcriptionTarget(for translation: CGSize, location: CGPoint?) -> VoiceTranscriptionTarget {
        VoiceTranscriptionHitTest.target(translation: translation, location: location,
            cancelFrame: transcriptionPresentation.actionFrames[.cancel],
            editFrame: transcriptionPresentation.actionFrames[.edit])
    }

    private func startRealtimeTranscription() async -> Bool {
        let diagnosticFields = transcriptionPresentation.diagnosticFields
        do {
            try await realtimeSpeechRecognizer.start(
                diagnosticFields: diagnosticFields,
                tencentCredentialProvider: { try await appState.asrCredential() },
                aliyunCredentialProvider: { try await appState.aliyunASRCredential() }
            )
            guard !Task.isCancelled else { return false }
            return true
        } catch is CancellationError {
            // 手势取消已同步关闭本轮会话；旧凭据请求迟到时不能再次取消新一轮识别。
            return false
        } catch {
            guard !Task.isCancelled else { return false }
            transcriptionPresentation.reset()
            isPressingVoice = false
            isCancellingVoice = false
            appState.errorMessage = error.localizedDescription
            AppDiagnosticLog.shared.record(
                level: .warning,
                category: "asr",
                event: "session-start-failed",
                fields: [
                    "error_domain": (error as NSError).domain,
                    "code": String((error as NSError).code),
                ].merging(diagnosticFields) { _, context in context }
            )
            return false
        }
    }

    private func startVoiceRecording(levels: VoiceLevels, id: UUID) async {
        do {
            try await voiceRecorder.start(levels: levels)
        } catch {
            if error is CancellationError || holdID != id { return }
            holdID = nil
            transcriptionPresentation.reset()
            isPressingVoice = false
            isCancellingVoice = false
            appState.errorMessage = error.localizedDescription
        }
    }

    private func sendSelectedMedia(_ items: [PhotosPickerItem]) async {
        let identity = appState.remoteDiagnosticsIdentity
        defer { selectedMediaItems = [] }
        var sentCount = 0
        var failedReadCount = 0

        for item in items {
            do {
                if item.supportedContentTypes.contains(where: { $0.conforms(to: .movie) }) {
                    let video = try await preparePickedVideo(item)
                    guard appState.remoteDiagnosticsIdentity == identity, !Task.isCancelled else { return }
                    await appState.sendVideoFile(video, to: peerUserID)
                } else {
                    guard let data = try await item.loadTransferable(type: Data.self) else {
                        failedReadCount += 1
                        continue
                    }
                    let contentTypes = item.supportedContentTypes
                    let imageFile = try await RemoteIMBackgroundWork.file {
                        try makeRemoteIMImageFile(data: data, contentTypes: contentTypes)
                    }
                    guard appState.remoteDiagnosticsIdentity == identity, !Task.isCancelled else { return }
                    await appState.sendImageFile(imageFile, to: peerUserID)
                }
                sentCount += 1
            } catch {
                failedReadCount += 1
            }
        }

        if failedReadCount > 0 {
            appState.errorMessage = sentCount > 0
                ? "已发送 \(sentCount) 项，另有 \(failedReadCount) 项读取失败"
                : "所选照片或视频读取失败"
        }
    }

    private func preparePickedVideo(_ item: PhotosPickerItem) async throws -> RemoteIMVideoFile {
        guard let pickedVideo = try await item.loadTransferable(type: RemoteIMPickedVideoTransfer.self) else {
            throw RemoteIMPickedMediaError.videoReadFailed
        }
        return try await prepareVideo(at: pickedVideo.fileURL)
    }

    // Only a confirmed clip enters the persistent outgoing store. After
    // enqueue, the history owns both video and cover, including failed sends.
    private func sendCapturedVideo(_ movie: ComposerMovie, identity: String) async {
        let url = RemoteIMMediaStorage.fileURL(category: .outgoingVideos,
            stem: "remote-im-video-\(UUID().uuidString)", pathExtension: movie.url.pathExtension)
        do {
            try await RemoteIMBackgroundWork.file { try FileManager.default.copyItem(at: movie.url, to: url) }
            let video = try await prepareVideo(at: url)
            guard cameraTargetIsCurrent(identity), appState.canSendVideo, !Task.isCancelled else {
                try? FileManager.default.removeItem(at: video.coverFileURL)
                try? FileManager.default.removeItem(at: url)
                if cameraTargetIsCurrent(identity) { appState.errorMessage = "连接不可用，视频未发送" }
                return
            }
            await appState.sendVideoFile(video, to: peerUserID)
        } catch {
            try? FileManager.default.removeItem(at: url)
            if cameraTargetIsCurrent(identity) { appState.errorMessage = "拍摄的视频处理失败，请重试" }
        }
    }

    private func prepareVideo(at fileURL: URL) async throws -> RemoteIMVideoFile {
        let asset = AVURLAsset(url: fileURL)
        let duration = try await asset.load(.duration)
        let durationValue = CMTimeGetSeconds(duration)
        let durationSeconds = durationValue.isFinite
            ? max(1, Int(ceil(durationValue)))
            : 1

        let videoTracks = try await asset.loadTracks(withMediaType: .video)
        guard let videoTrack = videoTracks.first else {
            throw RemoteIMPickedMediaError.videoTrackMissing
        }
        let naturalSize = try await videoTrack.load(.naturalSize)
        let preferredTransform = try await videoTrack.load(.preferredTransform)
        let transformedRect = CGRect(origin: .zero, size: naturalSize).applying(preferredTransform)
        let width = max(0, Int(abs(transformedRect.width).rounded()))
        let height = max(0, Int(abs(transformedRect.height).rounded()))

        let imageGenerator = AVAssetImageGenerator(asset: asset)
        imageGenerator.appliesPreferredTrackTransform = true
        imageGenerator.maximumSize = CGSize(width: 1_280, height: 1_280)
        let coverTime = CMTime(
            seconds: durationValue.isFinite && durationValue > 0.2 ? 0.1 : 0,
            preferredTimescale: 600
        )
        let generatedCover = try await imageGenerator.image(at: coverTime)
        let cover = RemoteIMImageEncodingInput(image: UIImage(cgImage: generatedCover.image))
        return try await RemoteIMBackgroundWork.file {
            guard let coverData = cover.image.jpegData(compressionQuality: 0.86) else {
                throw RemoteIMPickedMediaError.coverGenerationFailed
            }
            let coverFileURL = RemoteIMMediaStorage.fileURL(
                category: .outgoingVideoCovers,
                stem: fileURL.deletingPathExtension().lastPathComponent,
                pathExtension: "jpg"
            )
            try coverData.write(to: coverFileURL, options: .atomic)
            let resourceValues = try fileURL.resourceValues(forKeys: [.fileSizeKey])
            let fileType = fileURL.pathExtension.trimmingCharacters(in: .whitespacesAndNewlines)
            return RemoteIMVideoFile(fileURL: fileURL, coverFileURL: coverFileURL,
                fileType: fileType.isEmpty ? "mp4" : fileType.lowercased(),
                durationSeconds: durationSeconds, width: width, height: height,
                sizeBytes: Int64(max(0, resourceValues.fileSize ?? 0)))
        }
    }

    private func sendCapturedPhoto(_ image: UIImage, identity: String) async {
        do {
            let input = RemoteIMImageEncodingInput(image: image)
            let imageFile = try await RemoteIMBackgroundWork.file {
                guard let data = input.image.jpegData(compressionQuality: 0.9) else {
                    throw RemoteIMPickedMediaError.coverGenerationFailed
                }
                return try makeRemoteIMImageFile(data: data, contentTypes: [.jpeg])
            }
            guard cameraTargetIsCurrent(identity), !Task.isCancelled else { return }
            await appState.sendImageFile(imageFile, to: peerUserID)
        } catch {
            appState.errorMessage = error.localizedDescription
        }
    }

    private func sendSelectedFile(_ result: Result<[URL], Error>) async {
        let identity = appState.remoteDiagnosticsIdentity
        do {
            guard let selectedURL = try result.get().first else { return }
            let file = try await RemoteIMBackgroundWork.file { try Self.copyImportedFileToCache(selectedURL) }
            guard appState.remoteDiagnosticsIdentity == identity, !Task.isCancelled else { return }
                    await appState.sendFile(file, to: peerUserID)
        } catch {
            appState.errorMessage = error.localizedDescription
        }
    }

    nonisolated private static func copyImportedFileToCache(_ sourceURL: URL) throws -> RemoteIMFile {
        let accessedSecurityScopedResource = sourceURL.startAccessingSecurityScopedResource()
        defer {
            if accessedSecurityScopedResource {
                sourceURL.stopAccessingSecurityScopedResource()
            }
        }

        let fileName = sourceURL.lastPathComponent.isEmpty ? "file" : sourceURL.lastPathComponent
        let targetURL = RemoteIMMediaStorage.fileURL(
            category: .outgoingFiles,
            stem: UUID().uuidString,
            pathExtension: sourceURL.pathExtension
        )
        try FileManager.default.copyItem(at: sourceURL, to: targetURL)

        let resourceValues = try? targetURL.resourceValues(forKeys: [.fileSizeKey])
        let mimeType = UTType(filenameExtension: sourceURL.pathExtension)?.preferredMIMEType ??
            "application/octet-stream"
        return RemoteIMFile(
            fileURL: targetURL,
            fileName: fileName,
            mimeType: mimeType,
            sizeBytes: resourceValues?.fileSize
        )
    }

}

enum ComposerEditAction: CaseIterable, Identifiable {
    case paste
    case select
    case selectAll
    case cut
    case copy
    case readAloud
    case newLine

    var id: Self { self }

    var title: String {
        switch self {
        case .paste: return "粘贴"
        case .select: return "选择"
        case .selectAll: return "全选"
        case .cut: return "剪切"
        case .copy: return "复制"
        case .readAloud: return "朗读"
        case .newLine: return "换行"
        }
    }

    var systemImage: String {
        switch self {
        case .paste: return "doc.on.clipboard"
        case .select: return "selection.pin.in.out"
        case .selectAll: return "text.badge.checkmark"
        case .cut: return "scissors"
        case .copy: return "doc.on.doc"
        case .readAloud: return "speaker.wave.2"
        case .newLine: return "return"
        }
    }
}

struct ComposerEditMenuState: Equatable {
    let actions: [ComposerEditAction]
    let disabledActions: Set<ComposerEditAction>

    var hasActions: Bool { !actions.isEmpty }

    func isEnabled(_ action: ComposerEditAction) -> Bool {
        !disabledActions.contains(action)
    }
}

@MainActor
final class ComposerTextEditingController {
    weak var textView: UITextView?
    private let speechSynthesizer = AVSpeechSynthesizer()

    func menuState() -> ComposerEditMenuState {
        guard let textView else {
            return ComposerEditMenuState(actions: [], disabledActions: [])
        }
        let textLength = (textView.text as NSString).length
        let selectedRange = textView.selectedRange
        let hasSelection = selectedRange.location != NSNotFound && selectedRange.length > 0
        let hasText = textLength > 0

        // UIPasteControl 会根据 target 的 pasteConfiguration 自己决定能否粘贴，
        // 这里不主动读取系统剪贴板，避免触发跨 App 粘贴授权提示。
        let actions: [ComposerEditAction] = hasSelection
            ? [.copy, .cut, .paste, .readAloud, .newLine]
            : [.paste, .select, .selectAll, .readAloud, .newLine]
        var disabledActions = Set<ComposerEditAction>()
        if !hasText {
            disabledActions.formUnion([.select, .selectAll, .readAloud])
        }
        return ComposerEditMenuState(actions: actions, disabledActions: disabledActions)
    }

    /// 执行输入框编辑菜单操作，并让系统原生粘贴控件处理授权语义。
    /// 每项只修改当前 UITextView，操作完成后由输入框回调同步草稿状态。
    func perform(_ action: ComposerEditAction) {
        guard let textView else { return }
        switch action {
        case .paste:
            // 粘贴必须由 UIPasteControl 发起，才能保留 iOS 16+ 的受信任
            // 用户操作语义；自定义按钮直接读剪贴板会触发授权提示。
            break
        case .select:
            textView.select(nil)
        case .selectAll:
            textView.selectAll(nil)
        case .cut:
            textView.cut(nil)
        case .copy:
            textView.copy(nil)
        case .readAloud:
            let fullText = textView.text ?? ""
            let selectedRange = textView.selectedRange
            let spokenText: String
            if selectedRange.location != NSNotFound,
               selectedRange.length > 0,
               NSMaxRange(selectedRange) <= (fullText as NSString).length {
                spokenText = (fullText as NSString).substring(with: selectedRange)
            } else {
                spokenText = fullText
            }
            guard !spokenText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
                return
            }
            speechSynthesizer.stopSpeaking(at: .immediate)
            let utterance = AVSpeechUtterance(string: spokenText)
            AppReadingPreferences.apply(to: utterance)
            speechSynthesizer.speak(utterance)
        case .newLine:
            let fullText = textView.text ?? ""
            let textLength = (fullText as NSString).length
            let selectedRange = textView.selectedRange
            let insertionRange = selectedRange.location != NSNotFound
                && NSMaxRange(selectedRange) <= textLength
                ? selectedRange
                : NSRange(location: textLength, length: 0)
            textView.text = (fullText as NSString).replacingCharacters(
                in: insertionRange,
                with: "\n"
            )
            textView.selectedRange = NSRange(
                location: insertionRange.location + 1,
                length: 0
            )
            textView.delegate?.textViewDidChange?(textView)
        }
    }
}

struct ComposerEditActionBar: View {
    let state: ComposerEditMenuState
    weak var pasteTarget: UITextView?
    let perform: (ComposerEditAction) -> Void

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            HStack(spacing: 0) {
                ForEach(state.actions) { action in
                    if action == .paste {
                        ComposerPasteControl(
                            target: pasteTarget
                        )
                        .frame(width: 58, height: 42)
                        .overlay {
                            ZStack {
                                RemoteIMStyle.panelBackground
                                Text("粘贴")
                                    .font(AppTypography.detail.weight(.medium))
                                    .foregroundStyle(RemoteIMStyle.textPrimary)
                            }
                            .allowsHitTesting(false)
                            .accessibilityHidden(true)
                        }
                        .accessibilityLabel("粘贴")
                        .accessibilityIdentifier("composer-custom-paste-control")
                    } else {
                        Button {
                            perform(action)
                        } label: {
                            Text(action.title)
                                .font(AppTypography.detail.weight(.medium))
                                .foregroundStyle(RemoteIMStyle.textPrimary)
                                .frame(minWidth: 58, minHeight: 42)
                                .contentShape(Rectangle())
                        }
                        .buttonStyle(.plain)
                        .disabled(!state.isEnabled(action))
                        .opacity(state.isEnabled(action) ? 1 : 0.35)
                        .accessibilityLabel(action.title)
                    }

                    if action.id != state.actions.last?.id {
                        Divider()
                            .frame(height: 42)
                            .overlay(RemoteIMStyle.border)
                    }
                }
            }
            .background(RemoteIMStyle.panelBackground)
            .clipShape(RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(12), style: .continuous))
            .overlay {
                RoundedRectangle(cornerRadius: AppAppearance.popupCornerRadius(12), style: .continuous)
                    .strokeBorder(AppAppearance.popupBorder, lineWidth: AppAppearance.popupBorderWidth)
            }

            MessageActionPointer()
                .fill(RemoteIMStyle.panelBackground)
                .frame(width: 16, height: 7)
                .padding(.leading, 20)
                .offset(y: -0.5)
        }
        .shadow(color: AppAppearance.popupShadow, radius: 11, y: 4)
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("composer-custom-edit-action-bar")
    }
}

private struct ComposerPasteControl: UIViewRepresentable {
    weak var target: UITextView?

    func makeUIView(context _: Context) -> UIPasteControl {
        let configuration = UIPasteControl.Configuration()
        configuration.displayMode = .iconOnly
        configuration.cornerRadius = 0
        configuration.baseForegroundColor = .white
        // 显式白底避免 `.clear` 在 iOS 26 被回退成独立灰/黑按钮；
        // 可见的“粘贴”文字由上层自绘，系统控件只保留受信任点击能力。
        configuration.baseBackgroundColor = .white
        let control = UIPasteControl(configuration: configuration)
        control.target = target
        control.accessibilityIdentifier = "composer-custom-paste-control"
        return control
    }

    func updateUIView(_ control: UIPasteControl, context _: Context) {
        control.target = target
    }
}

final class GrowingComposerUITextView: UITextView {
    var onContentHeightChange: (() -> Void)?

    override func addInteraction(_ interaction: any UIInteraction) {
        guard !(interaction is UIEditMenuInteraction) else { return }
        super.addInteraction(interaction)
    }

    override func didMoveToWindow() {
        super.didMoveToWindow()
        removeSystemEditMenuInteractions()
    }

    func removeSystemEditMenuInteractions() {
        guard #available(iOS 16.0, *) else { return }
        for interaction in interactions where interaction is UIEditMenuInteraction {
            removeInteraction(interaction)
        }
    }

    override func canPerformAction(_ action: Selector, withSender sender: Any?) -> Bool {
        switch action {
        case #selector(UIResponderStandardEditActions.paste(_:)),
             #selector(UIResponderStandardEditActions.select(_:)),
             #selector(UIResponderStandardEditActions.selectAll(_:)),
             #selector(UIResponderStandardEditActions.cut(_:)),
             #selector(UIResponderStandardEditActions.copy(_:)):
            return super.canPerformAction(action, withSender: sender)
        default:
            return false
        }
    }

    override var contentSize: CGSize {
        didSet {
            guard abs(oldValue.height - contentSize.height) > 0.5 else { return }
            onContentHeightChange?()
        }
    }
}

struct ComposerTextView: UIViewRepresentable {
    @Environment(\.appFontFamily) private var fontFamily
    @Environment(\.appTextScale) private var textScale
    @Binding var text: String
    let onSubmit: () -> Void
    let focusRequestGeneration: Int
    let editingController: ComposerTextEditingController
    let onEditMenuRequested: (ComposerEditMenuState) -> Void
    let onEditMenuDismissed: () -> Void
    let onTypingActivityChanged: (Bool) -> Void
    let voiceTranscriptionEnabled: Bool
    let onVoiceLongPressChanged: (CGSize, CGPoint) -> Void
    let onVoiceLongPressEnded: (CGSize, CGPoint) -> Void
    let onVoiceLongPressCancelled: () -> Void
    // 创作中心用键盘发送附件时可能没有文字；其他 IM 输入框维持原自动禁用空回车行为。
    var allowsEmptySubmit = false
    var registerTextView: (UITextView?) -> Void = { _ in }
    var accessibilityIdentifier = "message-composer-text-view"
    var accessibilityLabel = "消息输入框，长按语音转文字"

    private let minimumHeight: CGFloat = RemoteIMBarMetrics.minimumControlHeight
    private let maximumLineCount: CGFloat = 5
    private let verticalInset: CGFloat = 11

    func makeCoordinator() -> Coordinator {
        Coordinator(parent: self)
    }

    /// 创建 IM 和创作中心共用的可增长输入框，安装输入、选区和长按转写手势。
    /// 控件首次创建时固定 TextKit 1 与输入行为，后续更新只同步数据和尺寸。
    func makeUIView(context: Context) -> GrowingComposerUITextView {
        // 输入框只承载纯文本；显式使用 TextKit 1，避免连续输入时 TextKit 2
        // 的视口和光标重排开销。
        let textView = GrowingComposerUITextView(usingTextLayoutManager: false)
        AppDiagnosticLog.shared.record(
            level: .info,
            category: "remote-im-ui",
            event: "composer-created",
            fields: ["layout_engine": "textkit1"]
        )
        textView.delegate = context.coordinator
        textView.backgroundColor = .clear
        textView.font = AppTypography.uiFont(.body, scale: textScale, family: fontFamily)
        textView.textColor = UIColor(AppAppearance.text)
        textView.tintColor = UIColor(AppAppearance.accent)
        textView.autocapitalizationType = .none
        // 普通会话沿用用户的系统纠错设置，让输入法处理邻键误拼。
        // 不按字母位置或两次输入的间隔删字，避免破坏拼音、叠字和连续输入。
        textView.autocorrectionType = .default
        textView.spellCheckingType = .default
        textView.pasteConfiguration = UIPasteConfiguration(
            acceptableTypeIdentifiers: [
                UTType.utf8PlainText.identifier,
                UTType.plainText.identifier,
                UTType.url.identifier,
            ]
        )
        textView.returnKeyType = .send
        textView.enablesReturnKeyAutomatically = !allowsEmptySubmit
        textView.textContainerInset = UIEdgeInsets(
            top: verticalInset,
            left: 13,
            bottom: verticalInset,
            right: 13
        )
        textView.textContainer.lineFragmentPadding = 0
        textView.textContainer.widthTracksTextView = true
        textView.textContainer.heightTracksTextView = false
        // TextKit 文档容器不设高度上限；外层 SwiftUI 只限制可见五行，
        // 超出的文本由输入视图自身滚动。
        textView.isScrollEnabled = true
        textView.bounces = false
        textView.alwaysBounceVertical = false
        textView.showsVerticalScrollIndicator = false
        textView.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        textView.accessibilityIdentifier = accessibilityIdentifier
        textView.accessibilityLabel = accessibilityLabel
        editingController.textView = textView
        registerTextView(textView)
        let voiceLongPress = UILongPressGestureRecognizer(
            target: context.coordinator,
            action: #selector(Coordinator.handleVoiceLongPress(_:))
        )
        voiceLongPress.minimumPressDuration = 0.35
        voiceLongPress.allowableMovement = 400
        voiceLongPress.cancelsTouchesInView = true
        voiceLongPress.delegate = context.coordinator
        textView.addGestureRecognizer(voiceLongPress)
        context.coordinator.voiceLongPressGesture = voiceLongPress

        let editTap = UITapGestureRecognizer(
            target: context.coordinator,
            action: #selector(Coordinator.handleEditTap(_:))
        )
        editTap.cancelsTouchesInView = false
        editTap.delegate = context.coordinator
        textView.addGestureRecognizer(editTap)
        context.coordinator.editTapGesture = editTap

        let editLongPress = UILongPressGestureRecognizer(
            target: context.coordinator,
            action: #selector(Coordinator.handleEditLongPress(_:))
        )
        editLongPress.minimumPressDuration = 0.5
        editLongPress.cancelsTouchesInView = false
        editLongPress.delegate = context.coordinator
        textView.addGestureRecognizer(editLongPress)
        context.coordinator.editLongPressGesture = editLongPress
        textView.removeSystemEditMenuInteractions()
        textView.onContentHeightChange = { [weak coordinator = context.coordinator, weak textView] in
            guard let coordinator, let textView else { return }
            coordinator.scheduleContentHeightRefresh(for: textView)
        }
        return textView
    }

    func updateUIView(_ textView: GrowingComposerUITextView, context: Context) {
        let started = ProcessInfo.processInfo.systemUptime
        defer { AppDiagnosticLog.shared.recordDuration(.composerUpdate, since: started) }
        context.coordinator.parent = self
        // 只改字体及测量缓存，不重建输入控件，保留选区、键盘、语音状态和未发送草稿。
        let font = AppTypography.uiFont(.body, scale: textScale, family: fontFamily)
        if textView.font != font {
            textView.font = font
            context.coordinator.requireMeasurement()
            context.coordinator.scheduleContentHeightRefresh(for: textView)
        }
        if textView.enablesReturnKeyAutomatically == allowsEmptySubmit {
            textView.enablesReturnKeyAutomatically = !allowsEmptySubmit
            if textView.isFirstResponder { textView.reloadInputViews() }
        }
        editingController.textView = textView
        registerTextView(textView)
        if textView.text != text {
            let nextText = text
            context.coordinator.applyExternalText(nextText, to: textView)
        }
        if context.coordinator.lastFocusRequestGeneration != focusRequestGeneration {
            context.coordinator.lastFocusRequestGeneration = focusRequestGeneration
            DispatchQueue.main.async { [weak textView] in
                textView?.becomeFirstResponder()
            }
        }
    }

    static func dismantleUIView(
        _ textView: GrowingComposerUITextView,
        coordinator: Coordinator
    ) {
        textView.delegate = nil
        textView.onContentHeightChange = nil
        if coordinator.parent.editingController.textView === textView {
            coordinator.parent.editingController.textView = nil
        }
        coordinator.parent.registerTextView(nil)
    }

    func sizeThatFits(
        _ proposal: ProposedViewSize,
        uiView textView: GrowingComposerUITextView,
        context: Context
    ) -> CGSize? {
        guard
            let width = proposal.width,
            width.isFinite,
            width > 0
        else {
            return nil
        }
        return context.coordinator.sizeThatFits(width: width, textView: textView)
    }

    @MainActor
    final class Coordinator: NSObject, UITextViewDelegate, UIGestureRecognizerDelegate {
        var parent: ComposerTextView
        private var cachedWidth: CGFloat?
        private var cachedHeight: CGFloat
        private var requiresMeasurement = true
        private var hasScheduledContentHeightRefresh = false
        private var isApplyingExternalText = false
        private var pendingTextChangeUptime: TimeInterval?
        private var voiceLongPressOrigin: CGPoint?
        private var editTapBeganWhileFocused = false
        private var editTapInitialSelection: NSRange?
        weak var voiceLongPressGesture: UILongPressGestureRecognizer?
        weak var editTapGesture: UITapGestureRecognizer?
        weak var editLongPressGesture: UILongPressGestureRecognizer?
        var lastFocusRequestGeneration: Int

        init(parent: ComposerTextView) {
            self.parent = parent
            cachedHeight = parent.minimumHeight
            lastFocusRequestGeneration = parent.focusRequestGeneration
        }

        @discardableResult
        func requireMeasurement() -> Bool {
            let wasRequired = requiresMeasurement
            requiresMeasurement = true
            return !wasRequired
        }

        func sizeThatFits(width: CGFloat, textView: UITextView) -> CGSize {
            let widthChanged = cachedWidth.map { abs($0 - width) >= 0.5 } ?? true
            if requiresMeasurement || widthChanged {
                let started = ProcessInfo.processInfo.systemUptime
                defer { AppDiagnosticLog.shared.recordDuration(.composerLayout, since: started) }
                let fittingSize = textView.sizeThatFits(
                    CGSize(width: width, height: .greatestFiniteMagnitude)
                )
                cachedWidth = width
                requiresMeasurement = false
                updateCachedHeight(
                    contentHeight: fittingSize.height,
                    textView: textView,
                    invalidatingIntrinsicSize: false
                )
            }
            return CGSize(width: width, height: cachedHeight)
        }

        func applyExternalText(_ text: String, to textView: UITextView) {
            pendingTextChangeUptime = nil
            isApplyingExternalText = true
            defer { isApplyingExternalText = false }

            textView.unmarkText()
            textView.text = text
            textView.selectedRange = NSRange(
                location: (text as NSString).length,
                length: 0
            )
            requireMeasurement()
            textView.invalidateIntrinsicContentSize()
        }

        func textViewDidChange(_ textView: UITextView) {
            let started = ProcessInfo.processInfo.systemUptime
            defer { AppDiagnosticLog.shared.recordDuration(.composerEdit, since: started) }
            if let acceptedAt = pendingTextChangeUptime {
                pendingTextChangeUptime = nil
                AppDiagnosticLog.shared.recordDuration(
                    .composerTextMutation, since: acceptedAt, until: started
                )
            }
            if !isApplyingExternalText, parent.text != textView.text {
                parent.text = textView.text
            }
            parent.onTypingActivityChanged(
                textView.isFirstResponder && !textView.text.isEmpty
            )
            parent.onEditMenuDismissed()
            scheduleContentHeightRefresh(for: textView)
        }

        func textViewDidEndEditing(_ textView: UITextView) {
            parent.onTypingActivityChanged(false)
            parent.onEditMenuDismissed()
        }

        func textViewDidChangeSelection(_ textView: UITextView) {
            guard textView.isFirstResponder, textView.markedTextRange == nil else { return }
            if textView.selectedRange.length > 0 {
                requestCustomEditMenu()
            } else {
                parent.onEditMenuDismissed()
            }
        }

        @available(iOS 16.0, *)
        func textView(
            _ textView: UITextView,
            editMenuForTextIn range: NSRange,
            suggestedActions: [UIMenuElement]
        ) -> UIMenu? {
            requestCustomEditMenu(systemAPI: "single-range")
            return UIMenu(children: [])
        }

        @available(iOS 26.0, *)
        func textView(
            _ textView: UITextView,
            editMenuForTextInRanges ranges: [NSValue],
            suggestedActions: [UIMenuElement]
        ) -> UIMenu? {
            requestCustomEditMenu(systemAPI: "multi-range")
            return UIMenu(children: [])
        }

        private func requestCustomEditMenu(systemAPI: String? = nil) {
            if let systemAPI {
                AppDiagnosticLog.shared.record(
                    level: .info,
                    category: "remote-im-ui",
                    event: "composer-system-edit-menu-suppressed",
                    fields: ["api": systemAPI]
                )
            }
            (parent.editingController.textView as? GrowingComposerUITextView)?
                .removeSystemEditMenuInteractions()
            parent.onEditMenuRequested(parent.editingController.menuState())
        }

        func textView(
            _ textView: UITextView,
            shouldChangeTextIn _: NSRange,
            replacementText: String
        ) -> Bool {
            guard
                textView.markedTextRange == nil,
                RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: replacementText)
            else {
                // 这是应用侧最早收到的编辑回调，并非物理按键时刻。
                pendingTextChangeUptime = ProcessInfo.processInfo.systemUptime
                return true
            }

            pendingTextChangeUptime = nil
            parent.onSubmit()
            return false
        }

        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            if gestureRecognizer === voiceLongPressGesture {
                return parent.voiceTranscriptionEnabled
            }
            if gestureRecognizer === editLongPressGesture {
                return !parent.voiceTranscriptionEnabled
            }
            return true
        }

        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
        ) -> Bool {
            gestureRecognizer === editTapGesture
                || gestureRecognizer === editLongPressGesture
                || otherGestureRecognizer === editTapGesture
                || otherGestureRecognizer === editLongPressGesture
        }

        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldReceive touch: UITouch
        ) -> Bool {
            if gestureRecognizer === editTapGesture,
               let textView = gestureRecognizer.view as? UITextView {
                // 第一次点击只负责聚焦并打开键盘；已经聚焦后的再次点击才
                // 展示编辑操作条，避免用户每次开始输入都被菜单打扰。
                editTapBeganWhileFocused = textView.isFirstResponder
                editTapInitialSelection = textView.selectedRange
            }
            return true
        }

        @objc func handleEditTap(_ gesture: UITapGestureRecognizer) {
            guard gesture.state == .ended, editTapBeganWhileFocused else { return }
            DispatchQueue.main.async { [weak self] in
                guard let self,
                      let textView = gesture.view as? UITextView,
                      self.editTapInitialSelection == textView.selectedRange
                else { return }
                // 有文本时第一次点到新位置只移动光标；再次点同一位置才弹条。
                // 空文本的选区始终为 0,0，因此聚焦后的再次点击可直接粘贴。
                self.requestCustomEditMenu()
            }
        }

        @objc func handleEditLongPress(_ gesture: UILongPressGestureRecognizer) {
            guard gesture.state == .ended else { return }
            DispatchQueue.main.async { [weak self] in
                self?.requestCustomEditMenu()
            }
        }

        @objc func handleVoiceLongPress(_ gesture: UILongPressGestureRecognizer) {
            let location = gesture.location(in: gesture.view?.window)
            switch gesture.state {
            case .began:
                guard parent.voiceTranscriptionEnabled else { return }
                voiceLongPressOrigin = location
                gesture.view?.resignFirstResponder()
                parent.onVoiceLongPressChanged(.zero, location)
            case .changed:
                guard let origin = voiceLongPressOrigin else { return }
                parent.onVoiceLongPressChanged(
                    CGSize(width: location.x - origin.x, height: location.y - origin.y), location
                )
            case .ended:
                guard let origin = voiceLongPressOrigin else { return }
                voiceLongPressOrigin = nil
                parent.onVoiceLongPressEnded(
                    CGSize(width: location.x - origin.x, height: location.y - origin.y), location
                )
            case .cancelled, .failed:
                voiceLongPressOrigin = nil
                parent.onVoiceLongPressCancelled()
            case .possible:
                break
            @unknown default:
                voiceLongPressOrigin = nil
                parent.onVoiceLongPressCancelled()
            }
        }

        func scheduleContentHeightRefresh(for textView: UITextView) {
            guard !hasScheduledContentHeightRefresh else { return }
            hasScheduledContentHeightRefresh = true
            let enqueuedUptime = ProcessInfo.processInfo.systemUptime
            DispatchQueue.main.async { [weak self, weak textView] in
                guard let self else { return }
                self.hasScheduledContentHeightRefresh = false
                guard let textView else { return }
                AppDiagnosticLog.shared.recordDuration(.composerHeightQueue, since: enqueuedUptime)
                guard
                    let cachedWidth = self.cachedWidth,
                    textView.bounds.width.isFinite,
                    textView.bounds.width > 0,
                    abs(textView.bounds.width - cachedWidth) < 0.5
                else {
                    if self.requireMeasurement() {
                        textView.invalidateIntrinsicContentSize()
                    }
                    return
                }
                self.updateCachedHeight(
                    contentHeight: textView.contentSize.height,
                    textView: textView,
                    invalidatingIntrinsicSize: true
                )
            }
        }

        private func updateCachedHeight(
            contentHeight: CGFloat,
            textView: UITextView,
            invalidatingIntrinsicSize: Bool
        ) {
            let lineHeight = textView.font?.lineHeight ?? 17
            let maximumHeight = ceil(
                lineHeight * parent.maximumLineCount + parent.verticalInset * 2
            )
            let nextHeight = min(
                max(ceil(contentHeight), parent.minimumHeight),
                maximumHeight
            )

            if contentHeight <= maximumHeight, textView.contentOffset != .zero {
                textView.setContentOffset(.zero, animated: false)
            }
            guard abs(cachedHeight - nextHeight) > 0.5 else { return }
            cachedHeight = nextHeight
            if invalidatingIntrinsicSize {
                textView.invalidateIntrinsicContentSize()
            }
        }
    }
}

struct RemoteIMCameraPicker: UIViewControllerRepresentable {
    let onCapture: (UIImage) -> Void
    let onCancel: () -> Void

    func makeCoordinator() -> Coordinator {
        Coordinator(onCapture: onCapture, onCancel: onCancel)
    }

    func makeUIViewController(context: Context) -> UIImagePickerController {
        let controller = UIImagePickerController()
        controller.sourceType = .camera
        controller.cameraCaptureMode = .photo
        controller.allowsEditing = false
        controller.delegate = context.coordinator
        return controller
    }

    func updateUIViewController(_: UIImagePickerController, context _: Context) {}

    final class Coordinator: NSObject, UIImagePickerControllerDelegate, UINavigationControllerDelegate {
        private let onCapture: (UIImage) -> Void
        private let onCancel: () -> Void

        init(onCapture: @escaping (UIImage) -> Void, onCancel: @escaping () -> Void) {
            self.onCapture = onCapture
            self.onCancel = onCancel
        }

        func imagePickerController(
            _: UIImagePickerController,
            didFinishPickingMediaWithInfo info: [UIImagePickerController.InfoKey: Any]
        ) {
            guard let image = info[.originalImage] as? UIImage else {
                onCancel()
                return
            }
            onCapture(image)
        }

        func imagePickerControllerDidCancel(_: UIImagePickerController) {
            onCancel()
        }
    }
}

private struct PressToTalkButton: View {
    let isPressing: Bool
    let isCancelling: Bool
    let isEnabled: Bool
    let idleTitle: String
    let onChanged: (DragGesture.Value) -> Void
    let onEnded: (DragGesture.Value) -> Void

    var body: some View {
        Text(title)
            .font(AppTypography.detail.weight(.semibold))
            .foregroundStyle(isEnabled ? AppAppearance.text : AppAppearance.secondary)
            .frame(maxWidth: .infinity, minHeight: 44)
            .background(backgroundColor, in: RoundedRectangle(cornerRadius: 14, style: .continuous))
            .overlay(
                RoundedRectangle(cornerRadius: 14, style: .continuous)
                    .stroke(borderColor, lineWidth: isPressing ? 1.5 : 1)
            )
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 0, coordinateSpace: .global)
                    .onChanged { value in
                        onChanged(value)
                    }
                    .onEnded { value in
                        onEnded(value)
                    }
            )
            .accessibilityIdentifier("im-voice-hold")
            .allowsHitTesting(isEnabled)
    }

    private var title: String {
        if !isEnabled { return "选择联系人后可发送语音" }
        if isCancelling { return "松开取消" }
        return isPressing ? "松开发送" : idleTitle
    }

    private var backgroundColor: Color {
        if !isEnabled { return AppAppearance.panel }
        if isCancelling { return AppAppearance.danger.opacity(0.08) }
        return isPressing ? AppAppearance.accent.opacity(0.16) : AppAppearance.panel
    }

    private var borderColor: Color {
        if isCancelling { return AppAppearance.danger }
        return isPressing ? AppAppearance.accent : RemoteIMStyle.border
    }
}

// Membership and permissions are confirmed by the current group directory.
private struct NativeGroupMembers: View {
    let group: RemoteIMGroup
    let leave: () -> Void
    @EnvironmentObject private var state: RemoteIMAppState
    @Environment(\.dismiss) private var dismiss
    @State private var ids = [String]()
    @State private var busy = false
    @State private var confirmation = ""
    @State private var failure = false
    var body: some View {
        NavigationStack {
            List {
                if failure { Text("操作未完成，请检查群权限或重试").foregroundStyle(.red) }
                Section("群成员") {
                    ForEach(ids,id:\.self) { id in
                        HStack {
                            Text(state.profile(for:id).displayName)
                            Spacer()
                            if id != state.chatState.ownerUserID {
                                Menu {
                                    Button("禁言 1 小时") { change("mute-member",id,3600) }
                                    Button("解除禁言") { change("mute-member",id,0) }
                                    Button("移出群聊",role:.destructive) { change("remove-member",id) }
                                } label: { Image(systemName:"ellipsis.circle") }
                            }
                        }
                    }
                }
                let available = state.acceptedFriendIMIDs.subtracting(ids).sorted()
                if !available.isEmpty {
                    Section("邀请好友") {
                        ForEach(available,id:\.self) { id in
                            Button(state.profile(for:id).displayName) { change("invite-members",id) }
                        }
                    }
                }
                Section {
                    Button("退出群聊",role:.destructive) { confirmation="leave-group" }
                    Button("解散群聊",role:.destructive) { confirmation="dismiss-group" }
                }
            }
            .disabled(busy)
            .navigationTitle(group.name)
            .navigationBarTitleDisplayMode(.inline)
            .toolbar { Button("完成") { dismiss() } }
            .task { ids = await state.groupMembers(group.groupID); failure=ids.isEmpty }
            .confirmationDialog("确认操作",isPresented:Binding(get:{ !confirmation.isEmpty },
                set:{ if !$0 { confirmation="" } })) {
                let action=confirmation
                Button(action=="leave-group" ? "退出群聊" : "解散群聊",role:.destructive) { change(action) }
            }
        }
    }
    private func change(_ action:String,_ peer:String? = nil,_ seconds:Int? = nil) {
        guard !busy else { return }
        busy = true
        Task {
            defer { busy=false }
            failure = !(await state.manageGroup(group.groupID,action:action,peer:peer,seconds:seconds))
            if !failure && (action=="leave-group" || action=="dismiss-group") { dismiss(); leave() }
            else { ids = await state.groupMembers(group.groupID) }
        }
    }
}
