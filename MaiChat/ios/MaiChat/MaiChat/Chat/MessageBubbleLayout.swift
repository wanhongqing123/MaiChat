// 文件作用：集中实现 IM 与创作中心共用的消息气泡尺寸、消息列表位置观察和 UIKit 导航。
// 消息列表只允许停在已排版内容的范围内；输入、分页和分屏改变可视高度时重新校正偏移。
// ChatNavigationController 保留已打开联系人的页面实例，避免返回会话时重建草稿和滚动状态。
// 本文件不读写消息数据库；可见消息与分页边界由上层状态对象提供。
import SwiftUI
import UIKit
import UniformTypeIdentifiers

enum MessageBubbleMetrics {
    static let horizontalInset: CGFloat = 12
    static let messageSpacing: CGFloat = 14
    // 正文、媒体外沿和工具摘要共用内边距，不能让媒体/标题贴在画布边缘。
    static let textHorizontalInset: CGFloat = 13
    static let avatarSize: CGFloat = 28
}

enum RemoteIMActivityDurationFormatter {
    static func text(seconds: Int) -> String {
        let value = max(0, seconds)
        guard value >= 60 else { return "\(value)秒" }
        return "\(value / 60)分\(value % 60)秒"
    }
}

enum RemoteIMClipboard {
    static func writeText(_ text: String, to pasteboard: UIPasteboard = .general) {
        pasteboard.setItems(
            [[
                UTType.utf8PlainText.identifier: text,
                UTType.plainText.identifier: text,
            ]]
        )
    }
}

/// 发送者身份占消息头的一行，不在正文每一行旁边预留头像列。
/// 短消息保留自身宽度；长文本、代码与表格可使用父容器提供的全部宽度，不读取全屏固定宽度。
struct MessageBubbleLayout<Avatar: View, Metadata: View, Content: View>: View {
    let isOutgoing: Bool
    let showsHeader: Bool
    let avatar: Avatar
    let metadata: Metadata
    let content: Content

    init(
        isOutgoing: Bool,
        showsHeader: Bool = true,
        @ViewBuilder avatar: () -> Avatar,
        @ViewBuilder metadata: () -> Metadata,
        @ViewBuilder content: () -> Content
    ) {
        self.isOutgoing = isOutgoing
        self.showsHeader = showsHeader
        self.avatar = avatar()
        self.metadata = metadata()
        self.content = content()
    }

    var body: some View {
        VStack(alignment: isOutgoing ? .trailing : .leading, spacing: 6) {
            if showsHeader {
                HStack(spacing: 8) {
                    if !isOutgoing { avatar }
                    metadata
                        .layoutPriority(1)
                    if isOutgoing { avatar }
                }
                .frame(maxWidth: .infinity, alignment: isOutgoing ? .trailing : .leading)
            }

            content
        }
        .frame(maxWidth: .infinity, alignment: isOutgoing ? .trailing : .leading)
    }
}

extension View {
    // 由时间线决定消息边界，IM 和创作中心共用留白与画线。装饰不参与点击、
    // 选区或无障碍朗读，也不额外占用一条历史记录。
    func messageDivider(visible: Bool) -> some View {
        self.padding(.top, visible ? MessageBubbleMetrics.messageSpacing : 0)
            .overlay(alignment: .top) {
                if visible {
                    MessageBoundaryLine()
                }
            }
    }
}

// A half point falls between pixels on 3x displays. Resolve its physical
// height once for both timelines so row origins cannot change its contrast.
private struct MessageBoundaryLine: View {
    @Environment(\.displayScale) private var scale

    var body: some View {
        Rectangle()
            .fill(AppAppearance.border.opacity(0.8))
            .frame(height: max(1, (0.5 * scale).rounded()) / max(1, scale))
            .allowsHitTesting(false)
            .accessibilityHidden(true)
    }
}

struct MessageHistoryStack<Item: Identifiable, Row: View>: View {
    let items: [Item]
    // 创作中心一条消息可能被问题分为多段，段标识与原始消息 ID 分开。
    let identity: KeyPath<Item, Item.ID>
    let row: (Item) -> Row
    init(items: [Item], id: KeyPath<Item, Item.ID> = \.id, @ViewBuilder row: @escaping (Item) -> Row) {
        self.items = items; self.identity = id; self.row = row
    }
    var body: some View {
        // 上层只传入当前已开放的历史窗口；直接排版该窗口，滚动高度才与实际消息一致。
        // 旧页读取完成后才追加到此容器，未加载历史不预留可滑入的空白区域。
        VStack(alignment: .leading, spacing: MessageBubbleMetrics.messageSpacing) {
            ForEach(items, id: identity) { item in row(item) }
        }
    }
}

/// 首帧绘制前，在布局阶段确定初始滚动位置。
/// 只设置 initialOffset；后续尺寸变化不得把正在读历史的用户拉回底部。
/// 旧系统保留显式定位兜底。
struct MessageInitialScrollAnchor: ViewModifier {
    static var requiresDeferredPositioning: Bool {
        if #available(iOS 18.0, *) { return false }
        return true
    }

    var startsAtLatest = true

    @ViewBuilder
    func body(content: Content) -> some View {
        if #available(iOS 18.0, *) {
            content.defaultScrollAnchor(startsAtLatest ? .bottom : .top, for: .initialOffset)
        } else {
            content
        }
    }
}


/// 滚动意图不按每像素发布；UIKit 手势回调可立即取消排队中的定位，
/// 同时避免为每次偏移变化触发 SwiftUI 重排。
@MainActor
final class MessageScrollIntent: ObservableObject {
    @Published private(set) var userBrowsedHistory = false
    // 视口和行锚点与阅读意图同生命周期，搜索、工具展开和翻页共用同一组位置。
    let viewport = MessageScrollViewportState()
    let anchors = MessageHistoryAnchors()
    @Published private(set) var latestRequest = 0

    func requestLatest() {
        anchors.cancelPendingPrepend()
        followLatest()
        latestRequest &+= 1
    }

    private var interactionAccount: String?

    private var generation = 0

    func userInteractionBegan(account: String) {
        interactionAccount = account
        cancelPendingPositioning()
    }
    func hasUserInteraction(account: String) -> Bool { interactionAccount == account }

    func userDidScroll() {
        if !userBrowsedHistory { userBrowsedHistory = true }
        generation &+= 1
    }

    func followLatest() {
        if userBrowsedHistory { userBrowsedHistory = false }
    }

    func didReachLatest() {
        if userBrowsedHistory { userBrowsedHistory = false }
    }

    func beginPositioning() -> Int {
        generation &+= 1
        return generation
    }

    func isCurrent(_ token: Int) -> Bool { token == generation }

    func cancelPendingPositioning() { generation &+= 1 }

    func positionAtBottom<ID: Hashable>(proxy: ScrollViewProxy, id: ID, anchor: UnitPoint = .bottom) {
        schedulePositioning {
            var transaction = Transaction(animation: nil)
            transaction.disablesAnimations = true
            withTransaction(transaction) { proxy.scrollTo(id, anchor: anchor) }
        }
    }

    func schedulePositioning(_ action: @escaping () -> Void) {
        let token = beginPositioning()
        DispatchQueue.main.async { [weak self] in
            guard let self, self.isCurrent(token) else { return }
            action()
        }
    }

}

/// 在键盘改变可视高度前记录用户是否靠近消息底部，供动画结束后恢复定位意图。
final class MessageScrollViewportState {
    private struct Resize {
        let fromHeight: Int
        var toHeight: Int
        let nearBottomBefore: Bool
    }

    private var visibleHeight = -1
    private var pendingResize: Resize?
    private(set) var nearBottom = true

    private(set) var contentFits = false

    func record(visible: CGFloat, nearBottom: Bool, content: CGFloat? = nil) {
        if let content { contentFits = content > 0 && content <= visible + 1 }
        let height = Int(visible.rounded())
        if visibleHeight >= 0 && height != visibleHeight {
            if pendingResize == nil {
                pendingResize = Resize(fromHeight: visibleHeight, toHeight: height,
                                       nearBottomBefore: self.nearBottom)
            } else {
                pendingResize?.toHeight = height
            }
        }
        visibleHeight = height
        self.nearBottom = nearBottom
    }

    func nearBottomBeforeKeyboard(opening: Bool) -> Bool {
        defer { pendingResize = nil }
        guard let resize = pendingResize,
              opening ? resize.toHeight < resize.fromHeight :
                        resize.toHeight > resize.fromHeight else { return nearBottom }
        return resize.nearBottomBefore
    }

    func finishKeyboardTransition() { pendingResize = nil }

    func reset() {
        visibleHeight = -1
        contentFits = false
        pendingResize = nil
        nearBottom = true
    }
}

// Presentation geometry only. History remains owned by the existing DB/model.
// A stable row key lets a prepend retain the exact visible pixel, including a
// partly clipped row; content-height deltas would also count unrelated appends.
@MainActor
final class MessageHistoryAnchors: ObservableObject {
    private final class Entry {
        weak var view: UIView?
        let registration: UInt64
        init(_ view: UIView, registration: UInt64) { self.view = view; self.registration = registration }
    }
    struct Snapshot {
        let key: String
        let contentY: CGFloat
    }
    // SwiftUI can update an outgoing group after registering its replacement.
    // Keep registrations per view so dismantling that old group cannot erase
    // the same message aliases already registered by the new collapsed group.
    private var entries: [String: [ObjectIdentifier: Entry]] = [:]
    private var registration: UInt64 = 0
    private(set) var layoutChanged: (() -> Void)?
    private var cancelHold: (() -> Void)?
    private var attachment: UUID?
    func attach(_ token: UUID, layout: @escaping () -> Void, cancel: @escaping () -> Void) {
        attachment = token; layoutChanged = layout; cancelHold = cancel
    }
    func detach(_ token: UUID) {
        guard attachment == token else { return }
        attachment = nil; layoutChanged = nil; cancelHold = nil
    }
    func cancelPendingPrepend() { cancelHold?() }
    func register(_ view: UIView, keys: [String]) {
        registration &+= 1
        let id = ObjectIdentifier(view), entry = Entry(view, registration: registration)
        for key in keys {
            var values = entries[key] ?? [:]
            values = values.filter { $0.value.view != nil }
            values[id] = entry; entries[key] = values
        }
    }
    func remove(_ view: UIView, keys: [String]) {
        let id = ObjectIdentifier(view)
        for key in keys {
            entries[key]?.removeValue(forKey: id)
            if entries[key]?.isEmpty == true { entries.removeValue(forKey: key) }
        }
    }
    func snapshot(in scroll: UIScrollView) -> Snapshot? {
        let top = scroll.contentOffset.y + scroll.adjustedContentInset.top
        let bottom = scroll.contentOffset.y + scroll.bounds.height - scroll.adjustedContentInset.bottom
        var seen = Set<ObjectIdentifier>()
        let candidates = entries.flatMap { key, values in values.values.compactMap { entry -> (String, CGRect)? in
            guard let view = entry.view, view.window != nil, view.isDescendant(of: scroll), view.bounds.height > 0,
                  seen.insert(ObjectIdentifier(view)).inserted else { return nil }
            let frame = view.convert(view.bounds, to: scroll)
            guard frame.maxY > top + 0.5, frame.minY < bottom else { return nil }
            return (key, frame)
        } }
        // Prefer the innermost row intersecting the top over a taller container.
        let crossing = candidates.filter { $0.1.minY <= top + 0.5 }.max { $0.1.minY < $1.1.minY }
        guard let item = crossing ?? candidates.min(by: { $0.1.minY < $1.1.minY }) else { return nil }
        return Snapshot(key: item.0, contentY: item.1.minY)
    }
    // Two source IDs can share a single collapsed tool header. New keys
    // alone do not imply that SwiftUI has laid out any additional height.
    func sharesRow(_ first: String, _ second: String, in scroll: UIScrollView) -> Bool {
        guard let a = entries[first], let b = entries[second] else { return false }
        return a.contains { key, entry in
            guard b[key] != nil, let view = entry.view else { return false }
            return view.window != nil && view.isDescendant(of: scroll)
        }
    }

    func contentY(of snapshot: Snapshot, in scroll: UIScrollView) -> CGFloat? {
        contentY(forKey: snapshot.key, in: scroll)
    }
    func contentY(forKey key: String, in scroll: UIScrollView) -> CGFloat? {
        guard let entry = entries[key]?.values.filter({ entry in
            guard let view = entry.view else { return false }
            return view.window != nil && view.isDescendant(of: scroll) && view.bounds.height > 0
        }).max(by: { $0.registration < $1.registration }), let view = entry.view else { return nil }
        return view.convert(.zero, to: scroll).y
    }
#if DEBUG && targetEnvironment(simulator)
    func traceEntry(_ key: String, in scroll: UIScrollView) -> String {
        guard let values = entries[key] else { return "missing-key" }
        return values.values.map { entry in
            guard let view = entry.view else { return "released-view" }
            return "window=\(view.window != nil),descendant=\(view.isDescendant(of: scroll)),height=\(view.bounds.height)"
        }.joined(separator: ";")
    }
#endif
}

struct MessageHistoryRowMarker: UIViewRepresentable {
    let anchors: MessageHistoryAnchors
    let keys: [String]
    final class Marker: UIView {
        weak var anchors: MessageHistoryAnchors?
        var keys: [String] = []
        override func layoutSubviews() { super.layoutSubviews(); anchors?.layoutChanged?() }
        override func didMoveToWindow() { super.didMoveToWindow(); anchors?.layoutChanged?() }
    }
    func makeUIView(context: Context) -> Marker {
        let view = Marker(); view.isUserInteractionEnabled = false
        view.anchors = anchors; view.keys = keys; anchors.register(view, keys: keys); return view
    }
    func updateUIView(_ view: Marker, context: Context) {
        // 保留同一行的注册顺序，折叠组成员变化时才重新绑定。
        guard view.anchors !== anchors || view.keys != keys else { return }
        view.anchors?.remove(view, keys: view.keys)
        view.anchors = anchors; view.keys = keys; anchors.register(view, keys: keys)
    }
    static func dismantleUIView(_ view: Marker, coordinator: ()) { view.anchors?.remove(view, keys: view.keys) }
}

/// 直接读取 UIScrollView 的真实偏移，不按每像素发布 SwiftUI 状态。
@MainActor
struct MessageScrollPositionReader: UIViewRepresentable {
#if DEBUG && targetEnvironment(simulator)
    // Debug test hosts opt in without making the shared reader depend on the app fixture.
    static var ownedPanBegan: ((UIScrollView) -> Void)?
#endif
    final class MarkerView: UIView {
        var onGeometryChange: (() -> Void)?
        var onHierarchyChange: (() -> Void)?
        override func didMoveToSuperview() {
            super.didMoveToSuperview()
            onHierarchyChange?()
        }
        override func didMoveToWindow() {
            super.didMoveToWindow()
            onHierarchyChange?()
        }
        override var frame: CGRect {
            didSet { if frame != oldValue { onGeometryChange?() } }
        }
        override var bounds: CGRect {
            didSet { if bounds != oldValue { onGeometryChange?() } }
        }
    }

    var restoreInitialScrollableHistory = false
    var allowsBottomFollowing = true
    var bottomCorrectionRequest = 0
    var userScrollAwayThreshold: CGFloat = 0
    var minimumOlderDragDistance: CGFloat = 0
    var olderPrefetchDistance: CGFloat = 0
    var historyPrefetchScreens: CGFloat = 0
    var historyAnchors: MessageHistoryAnchors? = nil
    var historyScope = ""
    var historyHead = ""
    var historyIsLoading = false
    var canLoadEarlier = false
    // 自动补页仅比较统一时间线的真实内容高度，不含填满视口使用的空白。
    var fillShortPage = false
    var deferOffscreenPrepend = false
    var onViewportResizeNeedsBottom: (() -> Void)? = nil
    var onUserInteractionBegan: (() -> Void)? = nil
    var onUserScroll: (() -> Void)? = nil
    var onPrepareEarlier: (() -> Void)? = nil
    var onUserReachedTop: (() -> Bool)? = nil
    var onViewportMeasured: ((CGFloat, CGFloat, CGFloat, CGFloat, Bool) -> Void)? = nil
    let onNearBottomChanged: (Bool) -> Void

    func makeCoordinator() -> Coordinator {
        let coordinator = Coordinator(onNearBottomChanged)
        coordinator.restoreInitialScrollableHistory = restoreInitialScrollableHistory
        coordinator.allowsBottomFollowing = allowsBottomFollowing
        coordinator.userScrollAwayThreshold = userScrollAwayThreshold
        coordinator.minimumOlderDragDistance = minimumOlderDragDistance
        coordinator.olderPrefetchDistance = olderPrefetchDistance
        coordinator.historyPrefetchScreens = historyPrefetchScreens
        coordinator.onViewportResizeNeedsBottom = onViewportResizeNeedsBottom
        coordinator.onUserInteractionBegan = onUserInteractionBegan
        coordinator.onUserScroll = onUserScroll
        coordinator.deferOffscreenPrepend = deferOffscreenPrepend
        coordinator.fillShortPage = fillShortPage
        coordinator.onPrepareEarlier = onPrepareEarlier
        coordinator.onUserReachedTop = onUserReachedTop
        coordinator.configureHistory(anchors: historyAnchors, scope: historyScope, head: historyHead,
                                     loading: historyIsLoading, canLoad: canLoadEarlier)
        coordinator.onViewportMeasured = onViewportMeasured
        return coordinator
    }
    func makeUIView(context: Context) -> UIView {
        let view = MarkerView(frame: .zero)
        view.isUserInteractionEnabled = false
        install(view, context.coordinator)
        return view
    }
    func updateUIView(_ view: UIView, context: Context) {
        context.coordinator.onChanged = onNearBottomChanged
        context.coordinator.onViewportResizeNeedsBottom = onViewportResizeNeedsBottom
        context.coordinator.onUserInteractionBegan = onUserInteractionBegan
        context.coordinator.onUserScroll = onUserScroll
        context.coordinator.deferOffscreenPrepend = deferOffscreenPrepend
        context.coordinator.fillShortPage = fillShortPage
        context.coordinator.onPrepareEarlier = onPrepareEarlier
        context.coordinator.onUserReachedTop = onUserReachedTop
        context.coordinator.configureHistory(anchors: historyAnchors, scope: historyScope, head: historyHead,
                                             loading: historyIsLoading, canLoad: canLoadEarlier)
        context.coordinator.onViewportMeasured = onViewportMeasured
        context.coordinator.userScrollAwayThreshold = userScrollAwayThreshold
        context.coordinator.minimumOlderDragDistance = minimumOlderDragDistance
        context.coordinator.olderPrefetchDistance = olderPrefetchDistance
        context.coordinator.historyPrefetchScreens = historyPrefetchScreens
        context.coordinator.setAllowsBottomFollowing(allowsBottomFollowing)
        context.coordinator.setRestoreInitialScrollableHistory(restoreInitialScrollableHistory)
        install(view, context.coordinator)
        context.coordinator.requestBottomCorrection(bottomCorrectionRequest)
    }
    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        (view as? MarkerView)?.onHierarchyChange = nil
        coordinator.uninstall()
    }

    private func install(_ view: UIView, _ coordinator: Coordinator) {
        let retry = { [weak view, weak coordinator] in
            DispatchQueue.main.async { [weak view, weak coordinator] in
                guard let view, view.window != nil else { return }
                coordinator?.install(from: view)
            }
        }
        (view as? MarkerView)?.onHierarchyChange = retry
        retry()
    }

    @MainActor
    final class Coordinator: NSObject {
        var restoreInitialScrollableHistory = false
        var allowsBottomFollowing = true
        var onChanged: (Bool) -> Void
        var onViewportResizeNeedsBottom: (() -> Void)?
        var onUserInteractionBegan: (() -> Void)?
        var onUserScroll: (() -> Void)?
        var onPrepareEarlier: (() -> Void)?
        var onUserReachedTop: (() -> Bool)?
        var onViewportMeasured: ((CGFloat, CGFloat, CGFloat, CGFloat, Bool) -> Void)?
        var userScrollAwayThreshold: CGFloat = 0
        var minimumOlderDragDistance: CGFloat = 0
        var olderPrefetchDistance: CGFloat = 0
        var historyPrefetchScreens: CGFloat = 0
        private weak var scroll: UIScrollView?
        private weak var contentMarker: UIView?
        private var observations: [NSKeyValueObservation] = []
        private var lastNearBottom: Bool?
        private var previousViewportSize: CGSize?
        private var previousAdjustedInsets: UIEdgeInsets?
        private var previousContentSize: CGSize?
        private var previousMarkerBottom: CGFloat?
        private var needsBoundaryCorrectionAfterLayoutChange = false
        private var markerUpdateScheduled = false
        private var correctingViewport = false
        private var followsLatest = false
        private var notifiedUserScroll = false
        private var requestedTopForGesture = false
        private var draggedTowardOlderEnough = false
        private var restoreGeneration: UInt64 = 0
        private var lastBottomCorrectionRequest = 0
        private let historyAttachment = UUID()
        private var historyAnchors: MessageHistoryAnchors?
        private var historyScope = ""
        private var historyHead = ""
        private var historyLoading = false
        private var canLoadHistory = false
        var fillShortPage = false
        var deferOffscreenPrepend = false
        private var pendingPrepend: DispatchWorkItem?
        private var fillScheduled = false
        private var lastFillHead = ""
        private var fillPages = 0
        private var prependAnchor: MessageHistoryAnchors.Snapshot?
        private var headBeforePrepend = ""
        private var distanceAtPanStart: CGFloat = 0
        private var pagesInPan = 0
        private var prependMoved = false

#if DEBUG && targetEnvironment(simulator)
        private func traceHistory(_ event: String) {
            guard ProcessInfo.processInfo.environment["MAICHAT_HISTORY_TRACE"] == "1" else { return }
            let resolved = prependAnchor.flatMap { a in scroll.flatMap { historyAnchors?.contentY(of: a, in: $0) } }
            let fields = ["anchored": String(prependAnchor != nil), "pages": String(pagesInPan), "near_bottom": String(describing: lastNearBottom),
                "loading": String(historyLoading), "head_changed": String(historyHead != headBeforePrepend),
                "can_load": String(canLoadHistory), "requested": String(requestedTopForGesture),
                "resolved_y": resolved.map(String.init(describing:)) ?? "nil",
                "offset": scroll.map { String(describing: $0.contentOffset.y) } ?? "nil",
                "entry": prependAnchor.flatMap { a in scroll.map { historyAnchors?.traceEntry(a.key, in: $0) ?? "no-registry" } } ?? "no-held"]
            AppDiagnosticLog.shared.record(level: .info, category: "owned-history-trace", event: event, fields: fields)
        }
#endif

        func configureHistory(anchors: MessageHistoryAnchors?, scope: String, head: String, loading: Bool, canLoad: Bool) {
            if historyAnchors !== anchors {
                historyAnchors?.detach(historyAttachment)
                historyAnchors = anchors
                anchors?.attach(historyAttachment, layout: { [weak self] in self?.updateMessageScrollPosition() },
                                cancel: { [weak self] in self?.cancelPrepend() })
            }
            if historyScope != scope || historyHead != head || loading || !canLoad {
                cancelScheduledPrepend()
            }
            if historyScope != scope || head.isEmpty {
                lastFillHead = ""
                fillPages = 0
#if DEBUG && targetEnvironment(simulator)
                if prependAnchor != nil { traceHistory("source-clear") }
#endif
                cancelPrepend()
            }
            historyScope = scope; historyHead = head; historyLoading = loading; canLoadHistory = canLoad
        }

        private func cancelPrepend() {
            cancelScheduledPrepend()
            // 切换会话或显式定位后，旧拖动不能被后续几何变化重新解释为翻页。
            draggedTowardOlderEnough = false
            pagesInPan = 0
            prependAnchor = nil
            headBeforePrepend = ""
        }

        private func preserveHistoryPosition() {
            guard let scroll, let anchor = prependAnchor else { return }
            let top = -scroll.adjustedContentInset.top
            var desired = max(top, scroll.contentOffset.y)
            if let contentY = historyAnchors?.contentY(of: anchor, in: scroll) {
                // Only compensate new content above the reader. A fixed screen
                // coordinate would undo each subsequent movement of this finger.
                let delta = contentY - anchor.contentY
                let maximum = max(top, scroll.contentSize.height + scroll.adjustedContentInset.bottom - scroll.bounds.height)
                guard delta.isFinite, desired + delta <= maximum + 1 else { return }
                desired += delta
                if delta > 0 { prependMoved = true }
                if delta > 0, scroll.isDragging {
                    // At the unloaded edge UIKit could not consume part of the
                    // current pull. Apply just that part once space is available.
                    let travel = scroll.panGestureRecognizer.translation(in: scroll).y
                    desired -= min(delta, max(0, travel - distanceAtPanStart))
                    distanceAtPanStart += delta
                }
                prependAnchor = .init(key: anchor.key, contentY: contentY)
                if historyHead != headBeforePrepend, !historyLoading,
                   prependMoved || historyAnchors?.sharesRow(historyHead, headBeforePrepend, in: scroll) == true {
                    prependAnchor = nil
                    // Folded runs may span several pages. Re-arm only after
                    // the cursor advanced, and only near the real edge.
                    if canLoadHistory, pagesInPan < 8, draggedTowardOlderEnough,
                       scroll.isDragging || scroll.isDecelerating {
                        requestedTopForGesture = false
                        if !prependMoved && desired - top <= 96 {
                            // A stationary finger may produce no more pan callbacks.
                            let scope = historyScope, head = historyHead
                            DispatchQueue.main.async { [weak self, weak scroll] in
                                guard let self, let scroll, self.scroll === scroll, scroll.window != nil,
                                      self.historyScope == scope, self.historyHead == head,
                                      self.pagesInPan > 0, !self.historyLoading, self.canLoadHistory,
                                      scroll.isDragging || scroll.isDecelerating else { return }
                                let distance = scroll.contentOffset.y + scroll.adjustedContentInset.top
                                self.requestHistoryForGesture(preloading: distance > 1)
                            }
                        }
                    }
                }
            }
            desired = max(top, desired)
            if abs(scroll.contentOffset.y - desired) > 0.1 {
                correctingViewport = true
                scroll.setContentOffset(CGPoint(x: scroll.contentOffset.x, y: desired), animated: false)
                correctingViewport = false
            }
        }

        private func cancelScheduledPrepend() {
            pendingPrepend?.cancel()
            pendingPrepend = nil
        }

        // IM 已有历史储备。创作中心在首次接近边界时后台准备一页，不改变视口。
        // 滑动放缓后再提交整页并从当时的实际位置取锚点，避免排版占用连续拖动帧。
        private func schedulePrepend(in scroll: UIScrollView) {
            guard pendingPrepend == nil else { return }
            onPrepareEarlier?()
            let y = scroll.contentOffset.y
            let work = DispatchWorkItem { [weak self, weak scroll] in
                guard let self else { return }
                self.pendingPrepend = nil
                guard let scroll, self.scroll === scroll else { return }
                guard scroll.window != nil, self.canLoadHistory, !self.historyLoading,
                      !self.requestedTopForGesture, self.draggedTowardOlderEnough else { return }
                let remaining = scroll.contentOffset.y + scroll.adjustedContentInset.top
                let movement = y - scroll.contentOffset.y
                // 反向后不再为之前的方向插页；若重新向上浏览，手势回调会重新申请。
                guard movement >= -1, remaining <= scroll.bounds.height * self.historyPrefetchScreens else { return }
                if movement > 1 && (scroll.isTracking || scroll.isDragging || scroll.isDecelerating) {
                    self.requestHistoryForGesture(preloading: remaining > 1)
                } else {
                    self.commitHistoryForGesture(preloading: remaining > 1)
                }
            }
            pendingPrepend = work
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.06, execute: work)
        }

        // 快速甩动可能在松手后才到达边界。KVO 也会在 SwiftUI 更新视图时
        // 同步触发，不能在该回调里写分页状态。和预取共用一个可取消的待办。
        private func reachedHistoryAfterPan(_ scroll: UIScrollView) -> Bool {
            guard !requestedTopForGesture, draggedTowardOlderEnough, !historyLoading,
                  !scroll.isTracking, !scroll.isDragging else { return false }
            let distance = scroll.contentOffset.y + scroll.adjustedContentInset.top
            return distance <= max(max(1, olderPrefetchDistance), scroll.bounds.height * historyPrefetchScreens)
        }

        private func scheduleHistoryAfterPan(_ scroll: UIScrollView) {
            guard pendingPrepend == nil, canLoadHistory || historyAnchors == nil else { return }
            let work = DispatchWorkItem { [weak self, weak scroll] in
                guard let self else { return }
                self.pendingPrepend = nil
                guard let scroll, self.scroll === scroll, scroll.window != nil,
                      self.reachedHistoryAfterPan(scroll) else { return }
                let distance = scroll.contentOffset.y + scroll.adjustedContentInset.top
                self.requestHistoryForGesture(preloading: distance > max(1, self.olderPrefetchDistance))
            }
            pendingPrepend = work
            DispatchQueue.main.async(execute: work)
        }

        private func requestHistoryForGesture(preloading: Bool = false) {
            guard !requestedTopForGesture, canLoadHistory || historyAnchors == nil else { return }
            if pagesInPan > 0, let scroll,
               scroll.contentOffset.y + scroll.adjustedContentInset.top > 96 { return }
            if deferOffscreenPrepend, preloading, let scroll,
               scroll.isTracking || scroll.isDragging || scroll.isDecelerating {
                // 预留至少一段排版时间。快滑接近已加载边界时立即交给原有补页保护。
                let speed = max(0, scroll.panGestureRecognizer.velocity(in: scroll).y)
                let remaining = scroll.contentOffset.y + scroll.adjustedContentInset.top
                if remaining > max(96, speed * 0.12) {
                    schedulePrepend(in: scroll)
                    return
                }
            }
            commitHistoryForGesture(preloading: preloading)
        }

        private func commitHistoryForGesture(preloading: Bool) {
            cancelScheduledPrepend()
            requestedTopForGesture = true
            // 同一手势反向滑回最新时，迟到的预取不能再次切换到历史阅读模式。
            if deferOffscreenPrepend, preloading, let scroll,
               scroll.panGestureRecognizer.translation(in: scroll).y <= 0,
               (remainingDistance() ?? .infinity) <= userScrollAwayThreshold {
                cancelPrepend()
                onChanged(true)
                _ = onUserReachedTop?()
                return
            }
            let anchor = scroll.flatMap { historyAnchors?.snapshot(in: $0) }
            guard onUserReachedTop?() == true else { return }
            if !notifiedUserScroll { notifiedUserScroll = true; onUserScroll?() }
            followsLatest = false; restoreGeneration &+= 1
            pagesInPan += 1
            prependMoved = false
            prependAnchor = anchor
            headBeforePrepend = historyHead
            preserveHistoryPosition()
#if DEBUG && targetEnvironment(simulator)
            traceHistory("requested")
#endif
        }
        init(_ onChanged: @escaping (Bool) -> Void) { self.onChanged = onChanged }

        func setRestoreInitialScrollableHistory(_ enabled: Bool) {
            guard restoreInitialScrollableHistory != enabled else { return }
            restoreInitialScrollableHistory = enabled
            guard enabled, allowsBottomFollowing, !notifiedUserScroll else { return }
            followsLatest = true
            if let scroll,
               scroll.contentSize.height + scroll.adjustedContentInset.top +
                   scroll.adjustedContentInset.bottom > scroll.bounds.height + 1 {
                scheduleBottomCorrection()
            }
        }

        func setAllowsBottomFollowing(_ enabled: Bool) {
            guard allowsBottomFollowing != enabled else { return }
            allowsBottomFollowing = enabled
            restoreGeneration &+= 1
            followsLatest = enabled
            if enabled, let scroll,
               scroll.contentSize.height + scroll.adjustedContentInset.top +
                   scroll.adjustedContentInset.bottom > scroll.bounds.height + 1 {
                scheduleBottomCorrection()
            }
        }

        func requestBottomCorrection(_ request: Int) {
            guard request != lastBottomCorrectionRequest else { return }
            lastBottomCorrectionRequest = request
            guard allowsBottomFollowing else { return }
            cancelScheduledPrepend()
#if DEBUG && targetEnvironment(simulator)
            if prependAnchor != nil { traceHistory("bottom-clear") }
#endif
            prependAnchor = nil
            followsLatest = true
            scheduleBottomCorrection(allowDeceleration: true)
        }

        func install(from view: UIView) {
            var parent = view.superview
            while let candidate = parent, !(candidate is UIScrollView) { parent = candidate.superview }
            guard let next = parent as? UIScrollView else { return }
            if next === scroll {
                updateMessageScrollPosition()
                return
            }
            uninstall()
            scroll = next
            historyAnchors?.attach(historyAttachment, layout: { [weak self] in self?.updateMessageScrollPosition() },
                                   cancel: { [weak self] in self?.cancelPrepend() })
            contentMarker = view
            (view as? MarkerView)?.onGeometryChange = { [weak self] in
                guard let self, !self.markerUpdateScheduled else { return }
                self.markerUpdateScheduled = true
                DispatchQueue.main.async { [weak self] in
                    guard let self else { return }
                    self.markerUpdateScheduled = false
                    self.updateMessageScrollPosition()
                }
            }
            followsLatest = allowsBottomFollowing && restoreInitialScrollableHistory
            next.panGestureRecognizer.addTarget(self, action: #selector(panChanged(_:)))
            observations = [
                next.observe(\.contentOffset, options: [.new]) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateMessageScrollPosition() }
                },
                next.observe(\.contentSize, options: [.new]) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateMessageScrollPosition() }
                },
                next.observe(\.bounds, options: [.new]) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateMessageScrollPosition() }
                },
                next.observe(\.adjustedContentInset, options: [.new]) { [weak self] _, _ in
                    MainActor.assumeIsolated { self?.updateMessageScrollPosition() }
                }
            ]
            let windowFrame = next.convert(next.bounds, to: next.window)
            AppDiagnosticLog.shared.record(level: .debug, category: "message-scroll",
                event: "bridge-installed", fields: ["kind": "position",
                    "bounds_height": String(format: "%.1f", next.bounds.height),
                    "window_min_y": String(format: "%.1f", windowFrame.minY),
                    "window_height": String(format: "%.1f", windowFrame.height),
                    "clips_to_bounds": String(next.clipsToBounds),
                    "inset_top": String(format: "%.1f", next.adjustedContentInset.top),
                    "inset_bottom": String(format: "%.1f", next.adjustedContentInset.bottom)])
            updateMessageScrollPosition()
        }

        func uninstall() {
            restoreGeneration &+= 1
            scroll?.panGestureRecognizer.removeTarget(self, action: #selector(panChanged(_:)))
            observations.forEach { $0.invalidate() }
            observations.removeAll()
            cancelPrepend()
            historyAnchors?.detach(historyAttachment)
            scroll = nil
            (contentMarker as? MarkerView)?.onGeometryChange = nil
            contentMarker = nil
            lastNearBottom = nil
            previousViewportSize = nil
            previousAdjustedInsets = nil
            previousContentSize = nil
            previousMarkerBottom = nil
            needsBoundaryCorrectionAfterLayoutChange = false
            correctingViewport = false
            followsLatest = false
            notifiedUserScroll = false
            requestedTopForGesture = false
            draggedTowardOlderEnough = false
            lastBottomCorrectionRequest = 0
        }

        @objc private func panChanged(_ gesture: UIPanGestureRecognizer) {
            if gesture.state == .began {
                cancelScheduledPrepend()
                onUserInteractionBegan?()
#if DEBUG && targetEnvironment(simulator)
                if let scroll { MessageScrollPositionReader.ownedPanBegan?(scroll) }
                traceHistory("pan-began")
#endif
                notifiedUserScroll = false
                pagesInPan = 0
                requestedTopForGesture = historyLoading
                if !historyLoading { prependAnchor = nil }
                draggedTowardOlderEnough = false
                if let scroll {
                    // The recognizer may report its first translation after the
                    // scroll view already applied a few points of movement.
                    distanceAtPanStart = max(0, scroll.contentOffset.y + scroll.adjustedContentInset.top
                                               + gesture.translation(in: scroll).y)
                }
            }
            if gesture.state == .changed, let scroll,
               gesture.translation(in: scroll).y >= minimumOlderDragDistance {
                draggedTowardOlderEnough = true
            }
            if gesture.state == .changed, draggedTowardOlderEnough, let scroll,
               gesture.translation(in: scroll).y > abs(gesture.translation(in: scroll).x) {
                let distance = scroll.contentOffset.y + scroll.adjustedContentInset.top
                if !requestedTopForGesture, historyPrefetchScreens > 0,
                   distance > max(1, olderPrefetchDistance),
                   distance <= scroll.bounds.height * historyPrefetchScreens {
                    requestHistoryForGesture(preloading: true)
                }
            }
            if gesture.state == .began || gesture.state == .changed {
                userDidBeginScrolling()
            }
            if gesture.state == .changed, !requestedTopForGesture,
               draggedTowardOlderEnough, let scroll, gesture.translation(in: scroll).y > 0,
               scroll.contentOffset.y <= -scroll.adjustedContentInset.top + max(1, olderPrefetchDistance) {
                requestHistoryForGesture()
            }
            if (gesture.state == .ended || gesture.state == .cancelled),
               !notifiedUserScroll, allowsBottomFollowing,
               restoreInitialScrollableHistory {
                followsLatest = true
                scheduleBottomCorrection(allowDeceleration: true)
            }
        }

        func userDidBeginScrolling() {
            let leftBottom = userScrollAwayThreshold <= 0 ||
                (draggedTowardOlderEnough &&
                 (remainingDistance() ?? 0) > userScrollAwayThreshold)
            if !notifiedUserScroll && leftBottom {
                notifiedUserScroll = true
                // 回调只使非发布的滚动意图失效；同步取消可阻止排队中的跳转。
                onUserScroll?()
            }
            followsLatest = false
            restoreGeneration &+= 1
        }

        private func remainingDistance() -> CGFloat? {
            guard let scroll else { return nil }
            let bottom = contentMarker.flatMap { marker in
                marker.bounds.height > 0 ? marker.convert(marker.bounds, to: scroll).maxY : nil
            } ?? scroll.contentSize.height
            return min(bottom, scroll.contentSize.height) + scroll.adjustedContentInset.bottom
                - scroll.contentOffset.y - scroll.bounds.height
        }

        private func fillHeight(in scroll: UIScrollView) -> CGFloat {
            contentMarker?.bounds.height ?? scroll.contentSize.height
        }

        // 一页工具记录可能只排出一个折叠标题。等本轮布局结束后复核真实高度，
        // 复用原分页请求，不模拟拖动、不建立历史锚点。读取失败不重复请求同一游标。
        private func fillFoldedHistoryIfNeeded(_ scroll: UIScrollView) {
            guard fillShortPage, !fillScheduled, canLoadHistory, !historyLoading,
                  !historyHead.isEmpty, historyHead != lastFillHead, fillPages < 8,
                  allowsBottomFollowing, followsLatest, prependAnchor == nil else { return }
            let scope = historyScope, head = historyHead
            fillScheduled = true
            DispatchQueue.main.async { [weak self, weak scroll] in
                guard let self else { return }
                self.fillScheduled = false
                guard let scroll, self.scroll === scroll, scroll.window != nil,
                      self.historyScope == scope, self.historyHead == head,
                      self.fillShortPage, self.canLoadHistory, !self.historyLoading,
                      self.allowsBottomFollowing, self.followsLatest, self.prependAnchor == nil,
                      !scroll.isTracking, !scroll.isDragging, !scroll.isDecelerating else { return }
                let visible = scroll.bounds.height - scroll.adjustedContentInset.top - scroll.adjustedContentInset.bottom
                let height = self.fillHeight(in: scroll)
                guard height > 0, height + 1 < visible,
                      self.onUserReachedTop?() == true else { return }
                self.lastFillHead = head
                self.fillPages += 1
            }
        }

        private func scheduleBottomCorrection(allowDeceleration: Bool = false) {
            restoreGeneration &+= 1
            let generation = restoreGeneration
            DispatchQueue.main.async { [weak self] in
                guard let self, let scroll = self.scroll,
                      self.restoreGeneration == generation, self.followsLatest,
                      self.allowsBottomFollowing, !scroll.isTracking,
                      !scroll.isDragging,
                      (allowDeceleration || !scroll.isDecelerating) else { return }
                scroll.layoutIfNeeded()
                guard self.restoreGeneration == generation else { return }
                let top = -scroll.adjustedContentInset.top
                let contentMaximum = max(top, scroll.contentSize.height +
                    scroll.adjustedContentInset.bottom - scroll.bounds.height)
                let markerBottom: CGFloat
                if let marker = self.contentMarker, marker.bounds.height > 0 {
                    markerBottom = marker.convert(marker.bounds, to: scroll).maxY
                } else {
                    markerBottom = scroll.contentSize.height
                }
                let target = max(top, min(contentMaximum,
                    markerBottom + scroll.adjustedContentInset.bottom - scroll.bounds.height))
                guard target.isFinite, abs(scroll.contentOffset.y - target) > 1 else { return }
                self.correctingViewport = true
                scroll.setContentOffset(CGPoint(x: scroll.contentOffset.x, y: target),
                                        animated: false)
                self.correctingViewport = false
                self.updateMessageScrollPosition()
                self.onViewportResizeNeedsBottom?()
            }
        }

        /// 读取当前可视区和真实内容边界，修正尺寸变化后的越界偏移。
        /// 手指拖动时不抢控制权；松手后的惯性滚动、键盘和播放器分屏都必须守住边界。
        private func updateMessageScrollPosition() {
            guard let scroll, scroll.bounds.height > 0, !correctingViewport else { return }
            preserveHistoryPosition()
            let firstMeasurement = previousViewportSize == nil
            let insets = scroll.adjustedContentInset
            let viewportSize = CGSize(
                width: max(0, scroll.bounds.width - insets.left - insets.right).rounded(),
                height: max(0, scroll.bounds.height - insets.top - insets.bottom).rounded())
            let insetsChanged = previousAdjustedInsets.map { $0 != insets } ?? false
            let viewportChanged = insetsChanged ||
                (previousViewportSize.map { $0 != viewportSize } ?? false)
            previousViewportSize = viewportSize
            previousAdjustedInsets = insets
            let contentSize = CGSize(width: scroll.contentSize.width.rounded(),
                                     height: scroll.contentSize.height.rounded())
            let contentChanged = previousContentSize.map { $0 != contentSize } ?? false
            previousContentSize = contentSize
            if firstMeasurement || viewportChanged || contentChanged {
                needsBoundaryCorrectionAfterLayoutChange = true
            }
            // 播放器进入分屏、键盘出现或流式消息收缩时，SwiftUI 可能先保留旧偏移，
            // 再缩小 contentSize。此时偏移已经落在真实内容之外，视口会整块显示空白。
            // 普通拖动或回弹不会改变内容尺寸，不应触发强制夹取；由 UIScrollView
            // 自己完成边界回弹。尺寸变化期间的修正延后到手势及惯性滚动结束。
            if needsBoundaryCorrectionAfterLayoutChange &&
                !scroll.isTracking && !scroll.isDragging && !scroll.isDecelerating &&
                scroll.contentSize.height > 0 {
                needsBoundaryCorrectionAfterLayoutChange = false
                let top = -scroll.adjustedContentInset.top
                let bottom = max(top, scroll.contentSize.height +
                    scroll.adjustedContentInset.bottom - scroll.bounds.height)
                let clamped = min(max(scroll.contentOffset.y, top), bottom)
                if clamped.isFinite && abs(scroll.contentOffset.y - clamped) > 1 {
                    AppDiagnosticLog.shared.record(
                        level: .warning,
                        category: "message-viewport",
                        event: "scroll-offset-clamped",
                        fields: [
                            "old": String(format: "%.1f", scroll.contentOffset.y),
                            "new": String(format: "%.1f", clamped),
                            "content": String(format: "%.1f", scroll.contentSize.height),
                            "viewport": String(format: "%.1f", scroll.bounds.height)
                        ]
                    )
                    correctingViewport = true
                    scroll.setContentOffset(CGPoint(x: scroll.contentOffset.x, y: clamped),
                                            animated: false)
                    correctingViewport = false
                }
            }
            let scrollable = scroll.contentSize.height + scroll.adjustedContentInset.top +
                scroll.adjustedContentInset.bottom > scroll.bounds.height + 1
            if reachedHistoryAfterPan(scroll) { scheduleHistoryAfterPan(scroll) }
            let bottom = contentMarker.flatMap { marker in
                marker.bounds.height > 0 ? marker.convert(marker.bounds, to: scroll).maxY : nil
            } ?? scroll.contentSize.height
            let markerChanged = previousMarkerBottom.map { abs($0 - bottom) > 1 } ?? false
            previousMarkerBottom = bottom
            let needsBottom = (viewportChanged || contentChanged || markerChanged) ||
                (firstMeasurement && restoreInitialScrollableHistory)
            if needsBottom, scrollable, followsLatest, allowsBottomFollowing,
               !scroll.isTracking, !scroll.isDragging, !scroll.isDecelerating {
                // 根据实际排版后的几何位置响应变化，将连续 KVO 事件合并为一次校正。
                scheduleBottomCorrection()
            }
            let remaining = min(bottom, scroll.contentSize.height) +
                scroll.adjustedContentInset.bottom
                - scroll.contentOffset.y - scroll.bounds.height
            // A speculative page tracks layout deltas without pinning the
            // user. Reversing back to latest must therefore resume following
            // in this same touch, even before a new `.began` clears its anchor.
            let olderMotion = (scroll.isTracking || scroll.isDecelerating) &&
                scroll.panGestureRecognizer.translation(in: scroll).y > 0
            let nearBottom = remaining <= 60 && !(prependAnchor != nil && olderMotion)
            if nearBottom && lastNearBottom == false { notifiedUserScroll = false }
            onViewportMeasured?(scroll.contentSize.height, viewportSize.height,
                                scroll.contentOffset.y, remaining, nearBottom)
            // 排版可能先改变内容尺寸、再改变视口；过渡期间只有用户主动滚动
            // 才能取消跟随最新消息的意图。
            if scroll.isTracking || scroll.isDragging ||
               (userScrollAwayThreshold > 0 && scroll.isDecelerating &&
                draggedTowardOlderEnough && !notifiedUserScroll) {
                userDidBeginScrolling()
            } else if nearBottom && restoreInitialScrollableHistory && allowsBottomFollowing {
                followsLatest = true
            }
            // 限制连续补页，避免异常超长的单组工具把整库带入视图。
            if scrollable { fillPages = 0 }
            else if nearBottom && viewportSize.height > fillHeight(in: scroll) + 1 {
                fillFoldedHistoryIfNeeded(scroll)
            }
            guard nearBottom != lastNearBottom else { return }
            lastNearBottom = nearBottom
#if DEBUG && targetEnvironment(simulator)
            traceHistory("near-bottom-changed")
#endif
            DispatchQueue.main.async { [weak self, weak scroll] in
                guard let self, let scroll, self.scroll === scroll,
                      self.lastNearBottom == nearBottom else { return }
                self.onChanged(nearBottom)
            }
        }
    }
}


enum VoiceTranscriptionTarget: Hashable {
    case send, cancel, edit, finishingSend, finishingEdit
}

enum VoiceTranscriptionHitTest {
    static func target(translation: CGSize, location: CGPoint?,
                       cancelFrame: CGRect?, editFrame: CGRect?,
                       cancelDragDistance: CGFloat = 70) -> VoiceTranscriptionTarget {
        if let location {
            if let frame = cancelFrame, !frame.isEmpty,
               frame.insetBy(dx: -16, dy: -16).contains(location) { return .cancel }
            if let frame = editFrame, !frame.isEmpty,
               frame.insetBy(dx: -16, dy: -16).contains(location) { return .edit }
        }
        if translation.width < -cancelDragDistance { return .cancel }
        if translation.width > 70, translation.height < -35 { return .edit }
        return .send
    }
}

enum RemoteIMScreenshotRecencyPolicy {
    static func accepts(creationDate: Date?, screenshotDate: Date) -> Bool {
        guard let creationDate else { return false }
        return creationDate >= screenshotDate.addingTimeInterval(-3)
            && creationDate <= screenshotDate.addingTimeInterval(10)
    }
}


/// UIKit 原生交互式返回期间保留前后两个页面实例。
/// 只有返回转场完成后才更新会话选中状态；取消手势时原聊天保持完整。
struct ChatNavigationHost: UIViewControllerRepresentable {
    let root: AnyView
    let detail: AnyView?
    let selectionID: String?
    let onPop: () -> Void
    @Environment(\.appTextScale) private var textScale
    @Environment(\.appFontFamily) private var fontFamily
    @Environment(\.colorScheme) private var colorScheme
    @Environment(\.dynamicTypeSize) private var dynamicTypeSize
    @Environment(\.openURL) private var openURL

    // UIKit 建立的 HostingController 不会自动继承外层自定义环境。
    // 每次更新传入相同环境，同时保留 controller 身份、导航和输入草稿。
    private func styled(_ view: AnyView) -> AnyView {
        AnyView(view.environment(\.appTextScale, textScale)
            .environment(\.appFontFamily, fontFamily)
            .environment(\.colorScheme, colorScheme)
            // 缓存的UIKit聊天页沿用宿主链接路由，不丢失正常打开/测试拦截语义。
            .environment(\.openURL, openURL)
            .dynamicTypeSize(dynamicTypeSize)
            .font(AppTypography.resolved(AppTypography.body, scale: textScale, family: fontFamily)))
    }

    func makeUIViewController(context: Context) -> ChatNavigationController {
        let controller = ChatNavigationController()
        controller.overrideUserInterfaceStyle = colorScheme == .dark ? .dark : .light
        controller.update(root: styled(root), detail: detail.map(styled), selectionID: selectionID, onPop: onPop,
                          animated: false)
        return controller
    }

    func updateUIViewController(_ controller: ChatNavigationController, context: Context) {
        controller.overrideUserInterfaceStyle = colorScheme == .dark ? .dark : .light
        controller.update(root: styled(root), detail: detail.map(styled), selectionID: selectionID, onPop: onPop)
    }
}

@MainActor
final class ChatNavigationArrival: ObservableObject {
    @Published private(set) var hasArrived = false
    // 不发布为界面状态：只过滤交互式返回期间的键盘事件。
    var isReturning = false
    weak var scrollIntent: MessageScrollIntent?
    weak var composerView: UIView?
    func complete() {
        if !hasArrived { hasArrived = true }
    }
}

@MainActor
final class ChatNavigationController: UINavigationController,
    UINavigationControllerDelegate, UIGestureRecognizerDelegate {
    private struct CachedChat {
        let controller: UIHostingController<AnyView>
        let arrival: ChatNavigationArrival
        var lastVisited: UInt64
    }

    private let listController = UIHostingController(rootView: AnyView(EmptyView()))
    private var chatController: UIHostingController<AnyView>?
    private var displayedID: String?
    private var cachedChats: [String: CachedChat] = [:]
    private var visitSequence: UInt64 = 0
    private let cachedChatLimit = 24
#if DEBUG
    private var lastRecordedWindowFrame: CGRect?
#endif
    private(set) var arrival = ChatNavigationArrival()
    private var requestedID: String?
    private var requestedDetail: AnyView?
    private var onPop: (() -> Void)?
    private var popInteraction: UIPercentDrivenInteractiveTransition?
    private(set) lazy var fullScreenBackGesture = UIPanGestureRecognizer(
        target: self, action: #selector(handleBackPan(_:)))

    override func viewDidLoad() {
        super.viewDidLoad()
        view.backgroundColor = .systemBackground
        listController.view.backgroundColor = .systemBackground
        setNavigationBarHidden(true, animated: false)
        delegate = self
        interactivePopGestureRecognizer?.isEnabled = false
        fullScreenBackGesture.maximumNumberOfTouches = 1
        fullScreenBackGesture.delegate = self
        view.addGestureRecognizer(fullScreenBackGesture)

    }

#if DEBUG
    // 仅在容器几何变化时记录窗口边界和系统安全区，定位底栏是否覆盖到 home 区域。
    // 这些数据只用于诊断，不写入 SwiftUI 状态，也不参与尺寸或滚动位置计算。
    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        guard let window = view.window else { return }
        let frame = view.convert(view.bounds, to: window)
        guard frame != lastRecordedWindowFrame else { return }
        lastRecordedWindowFrame = frame
        AppDiagnosticLog.shared.record(level: .debug, category: "message-scroll",
            event: "navigation-window-frame", fields: [
                "max_y": String(format: "%.1f", frame.maxY),
                "height": String(format: "%.1f", frame.height),
                "window_height": String(format: "%.1f", window.bounds.height),
                "safe_bottom": String(format: "%.1f", view.safeAreaInsets.bottom)])
    }
#endif

    func update(root: AnyView, detail: AnyView?, selectionID: String?,
                onPop: @escaping () -> Void, animated: Bool = true) {
        loadViewIfNeeded()
        self.onPop = onPop
        requestedID = selectionID
        requestedDetail = detail
        listController.rootView = root
        if viewControllers.isEmpty {
            setViewControllers([listController], animated: false)
        }
        synchronizeNavigationStack(animated: animated)
    }

    /// 把请求的联系人映射到稳定的聊天页控制器，并与 UIKit 导航栈同步。
    /// 同一联系人重复进入时复用页面；手势转场期间延后处理，避免半途替换视图。
    /// 缓存超过上限时按最久未访问回收，不触碰当前显示的页面。
    private func synchronizeNavigationStack(animated: Bool) {
        // 手指控制返回转场时不替换或移除当前页；didShow 再合并手势期间的新输入。
        guard transitionCoordinator == nil else { return }
        guard let requestedID, let requestedDetail else {
            if viewControllers.count > 1 { popToRootViewController(animated: animated) }
            return
        }
        visitSequence &+= 1
        if let chatController, displayedID == requestedID,
           viewControllers.contains(where: { $0 === chatController }) {
            chatController.rootView = AnyView(requestedDetail.environmentObject(arrival))
            cachedChats[requestedID]?.lastVisited = visitSequence
        } else {
            // 已打开过的联系人保留 UIHostingController 和其 SwiftUI 状态。
            // 返回该聊天时复用原页，输入草稿、滚动位置和已绘制消息不会重新初始化。
            let next: UIHostingController<AnyView>
            if var cached = cachedChats[requestedID] {
                cached.lastVisited = visitSequence
                cachedChats[requestedID] = cached
                arrival = cached.arrival
                next = cached.controller
                next.rootView = AnyView(requestedDetail.environmentObject(arrival))
            } else {
                arrival = ChatNavigationArrival()
                next = UIHostingController(rootView: AnyView(requestedDetail.environmentObject(arrival)))
                next.view.backgroundColor = .systemBackground
                cachedChats[requestedID] = CachedChat(
                    controller: next, arrival: arrival, lastVisited: visitSequence)
            }
            chatController = next
            displayedID = requestedID
            if viewControllers.count == 1 {
                pushViewController(next, animated: animated)
            } else {
                setViewControllers([listController, next], animated: false)
            }
            // 只回收长时间未访问的旧页，不因打开新联系人就销毁上一页。
            if cachedChats.count > cachedChatLimit {
                let evictable = cachedChats
                    .filter { $0.key != requestedID && $0.value.controller !== next }
                    .min { $0.value.lastVisited < $1.value.lastVisited }
                if let evictable { cachedChats.removeValue(forKey: evictable.key) }
            }
        }
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer, shouldReceive touch: UITouch) -> Bool {
        guard gestureRecognizer === fullScreenBackGesture else { return true }
        // A nested scroller must be able to return to the beginning of a long
        // code line. At its leading edge the usual full-screen back swipe wins.
        var target = touch.view
        while let current = target, current !== view {
            if let scroll = current as? UIScrollView, scroll.isScrollEnabled,
               scroll.contentSize.width > scroll.bounds.width + 0.5,
               scroll.contentOffset.x + scroll.adjustedContentInset.left > 0.5 {
                return false
            }
            target = current.superview
        }
        return true
    }

    func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
        guard viewControllers.count > 1, transitionCoordinator == nil,
              presentedViewController == nil else { return false }
        if let pan = gestureRecognizer as? UIPanGestureRecognizer {
            let velocity = pan.velocity(in: view)
            guard Self.isRightwardBackGesture(velocity) else { return false }
        }
        return true
    }

    func gestureRecognizer(_ gestureRecognizer: UIGestureRecognizer,
        shouldBeRequiredToFailBy otherGestureRecognizer: UIGestureRecognizer) -> Bool {
        gestureRecognizer === fullScreenBackGesture &&
            otherGestureRecognizer is UIPanGestureRecognizer &&
            otherGestureRecognizer.view?.isDescendant(of: view) == true
    }

    static func isRightwardBackGesture(_ velocity: CGPoint) -> Bool {
        velocity.x > 0 && velocity.x > abs(velocity.y) * 1.2
    }

    @objc private func handleBackPan(_ pan: UIPanGestureRecognizer) {
        let progress = min(1, max(0, pan.translation(in: view).x / max(view.bounds.width, 1)))
        switch pan.state {
        case .began:
            beginBackInteraction()
        case .changed:
            updateBackInteraction(progress: progress)
        case .ended:
            endBackInteraction(progress: progress, velocity: pan.velocity(in: view).x)
        case .cancelled, .failed:
            endBackInteraction(progress: progress, velocity: 0, cancelled: true)
        default: break
        }
    }

    func beginBackInteraction() {
        guard viewControllers.count > 1, transitionCoordinator == nil else { return }
        arrival.isReturning = true
        arrival.scrollIntent?.cancelPendingPositioning()
        // 同一事件里开始收键盘和交互式返回，不等待 keyboardDidHide 才移动页面。
        chatController?.view.endEditing(true)
        startBackTransition()
    }

    private func startBackTransition() {
        popInteraction = UIPercentDrivenInteractiveTransition()
        popInteraction?.completionCurve = .easeOut
        popViewController(animated: true)
    }

    func updateBackInteraction(progress: CGFloat) {
        let progress = min(1, max(0, progress))
        popInteraction?.update(progress)
    }

    private static func shouldFinishBack(progress: CGFloat, velocity: CGFloat, cancelled: Bool) -> Bool {
        !cancelled && (velocity >= 700 || (progress >= 0.33 && velocity > -200))
    }

    func endBackInteraction(progress: CGFloat, velocity: CGFloat, cancelled: Bool = false) {
        if Self.shouldFinishBack(progress: progress, velocity: velocity, cancelled: cancelled) {
            popInteraction?.finish()
        } else {
            popInteraction?.cancel()
        }
    }

    func navigationController(_ navigationController: UINavigationController,
        animationControllerFor operation: UINavigationController.Operation,
        from fromVC: UIViewController, to toVC: UIViewController) -> UIViewControllerAnimatedTransitioning? {
        operation == .pop && popInteraction != nil ? ChatBackAnimator(onCompletion: { [weak self] in
            self?.popInteraction = nil
            self?.arrival.isReturning = false
        }) : nil
    }

    func navigationController(_ navigationController: UINavigationController,
        interactionControllerFor animationController: UIViewControllerAnimatedTransitioning)
        -> UIViewControllerInteractiveTransitioning? {
        popInteraction
    }

    func navigationController(_ navigationController: UINavigationController,
                              didShow viewController: UIViewController, animated: Bool) {
        popInteraction = nil
        arrival.isReturning = false
        if viewController === chatController {
            // SwiftUI 的 onAppear 可能早于 push 完成最终排版；
            // 只通知全新进入，不把取消的返回手势算作一次进入。
            arrival.complete()
        }
        if viewController === listController, let poppedID = displayedID {
            displayedID = nil
            chatController = nil
            if requestedID == poppedID {
                // 这是已完成的交互式返回，不是外部选中状态变化。
                requestedID = nil
                requestedDetail = nil
                onPop?()
            }
        }
        // 等 UIKit 移除已完成的转场协调器后再更新导航状态。
        DispatchQueue.main.async { [weak self] in self?.synchronizeNavigationStack(animated: true) }
    }
}


/// 使用 UIKit 公开转场接口实现返回动画，不依赖私有手势目标或选择器。
@MainActor
final class ChatBackAnimator: NSObject, UIViewControllerAnimatedTransitioning {
    private let onCompletion: () -> Void
    init(onCompletion: @escaping () -> Void) { self.onCompletion = onCompletion }
    func transitionDuration(using transitionContext: UIViewControllerContextTransitioning?) -> TimeInterval { 0.3 }

    func animateTransition(using context: UIViewControllerContextTransitioning) {
        guard let from = context.view(forKey: .from), let to = context.view(forKey: .to),
              let target = context.viewController(forKey: .to) else {
            context.completeTransition(false)
            return
        }
        let container = context.containerView
        let width = container.bounds.width
        to.frame = context.finalFrame(for: target)
        container.insertSubview(to, belowSubview: from)
        to.transform = CGAffineTransform(translationX: -width * 0.25, y: 0)
        UIView.animate(withDuration: transitionDuration(using: context), delay: 0,
                       options: [.curveLinear, .beginFromCurrentState]) {
            from.transform = CGAffineTransform(translationX: width, y: 0)
            to.transform = .identity
        } completion: { _ in
            let completed = !context.transitionWasCancelled
            from.transform = .identity
            to.transform = .identity
            context.completeTransition(completed)
            self.onCompletion()
        }
    }
}

#if targetEnvironment(simulator)
/// 仅供测试读取 UIKit 实际行矩形；SwiftUI 容器的无障碍节点可能落到子 Text，
/// 无法代表整条消息分配到的区域。
struct MessageGeometryProbe: UIViewRepresentable {
    let identifier: String
    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        view.isUserInteractionEnabled = false
        view.isAccessibilityElement = true
        view.accessibilityIdentifier = identifier
        view.accessibilityLabel = "Message row bounds"
        return view
    }
    func updateUIView(_ view: UIView, context: Context) {
        view.accessibilityIdentifier = identifier
    }
}
#endif
