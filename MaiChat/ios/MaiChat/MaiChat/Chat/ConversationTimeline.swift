// 会话消息的唯一滚动容器。业务层提供当前窗口的记录、加载动作和附加内容，
// 不在各入口分别监听键盘或计算滚动偏移。分页与位置状态只属于本次会话。
import SwiftUI
import UIKit

struct ConversationHistoryPage {
    // scope 隔离异步翻页；同一会话内更新授权或提交任务可以使旧请求失效。
    let scope: String
    let head: String
    let hasEarlier: Bool
    var fillShortPage = false
    var prepare: (() -> Void)?
    let load: @MainActor () async -> Void
}

enum ConversationTimelineAnchor: Hashable {
    case content
}

struct ConversationTimeline<Item: Identifiable, Header: View, Row: View, Footer: View, Overlay: View>: View {
    let items: [Item]
    var identity: KeyPath<Item, Item.ID> = \.id
    let conversation: String
    let accessibilityID: String
    @ObservedObject var intent: MessageScrollIntent
    let history: ConversationHistoryPage
    var active = true
    var readingTarget = false
    // 短页只改变留白所在方向，不另建列表，工具标题的坐标以内容顶部为准。
    var shortPageAlignment: Alignment = .top
    var horizontalInset: CGFloat = MessageBubbleMetrics.horizontalInset
    var bottomInset: CGFloat = 18
    var blocksScrolling = false
    var interactionAccount = ""
    var onInteraction: (() -> Void)?
    var onMeasure: ((CGFloat, CGFloat, CGFloat, CGFloat, Bool) -> Void)?
    let ownsKeyboard: () -> Bool
    let dismissInput: (UIWindow?) -> Void
    let anchorKeys: (Item) -> [String]
    var dividesRow: (Item) -> Bool = { _ in true }
    @ViewBuilder var header: () -> Header
    @ViewBuilder var row: (Item) -> Row
    @ViewBuilder var footer: () -> Footer
    @ViewBuilder var overlay: (ScrollViewProxy) -> Overlay

    @State private var pageRequest: UUID?
    @State private var keyboardVisible = false
    @State private var keyboardOpening: Bool?
    @State private var followAfterKeyboard: Bool?
    @State private var correction = 0
    @State private var lastHeight: CGFloat = 0

    private var following: Bool { active && !readingTarget && !intent.userBrowsedHistory }
    private var tail: Item.ID? { items.last?[keyPath: identity] }

    var body: some View {
        GeometryReader { geometry in
            ScrollViewReader { proxy in
                ScrollView {
                    transcript
                        // 先测内容，再补齐短页高度，否则折叠的远端历史永远不会自动补页。
                        .background(alignment: .bottom) { reader }
                        .id(ConversationTimelineAnchor.content)
                        .frame(minHeight: geometry.size.height, alignment: shortPageAlignment)
                        .frame(maxWidth: .infinity, alignment: .leading)
                        .background(ScrollViewKeyboardDismissInstaller(onTap: dismissInput))
                }
                .modifier(MessageInitialScrollAnchor(startsAtLatest: !items.isEmpty && !readingTarget))
                .accessibilityIdentifier(accessibilityID)
                .scrollDismissesKeyboard(.interactively)
                .scrollDisabled(blocksScrolling)
                .overlay { overlay(proxy) }
                .overlayPreferenceValue(MessageSelectionToolbar.self) { request in
                    if let request { MessageSelectionControls(request: request) }
                }
                .onChange(of: intent.latestRequest) { _ in
                    // 主动发送/返回最新时行数可能没变，末行 ID 也可能来自上一帧。
                    // 仅在这些显式请求时使用容器锚点，普通流式刷新只走几何校正。
                    guard active else { return }
                    correction &+= 1
                    intent.positionAtBottom(proxy: proxy, id: ConversationTimelineAnchor.content)
                }
                .onChange(of: tail) { _ in
                    guard following, pageRequest == nil else { return }
                    correction &+= 1
                }
                .onChange(of: geometry.size.height, perform: resize)
            }
        }
        .onChange(of: history.scope) { _ in pageRequest = nil }
        .onChange(of: conversation) { _ in
            resetTransientState()
            intent.viewport.reset()
            intent.followLatest()
            correction &+= 1
        }
        .onChange(of: active) { enabled in
            if enabled { intent.followLatest() }
            else { resetTransientState() }
        }
        .onDisappear { resetTransientState() }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillShowNotification)) { _ in
            beginKeyboard(opening: true)
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardWillHideNotification)) { _ in
            beginKeyboard(opening: false)
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardDidShowNotification)) { _ in
            finishKeyboard(opening: true)
        }
        .onReceive(NotificationCenter.default.publisher(for: UIResponder.keyboardDidHideNotification)) { _ in
            finishKeyboard(opening: false)
        }
    }

    private var transcript: some View {
        VStack(alignment: .leading, spacing: MessageBubbleMetrics.messageSpacing) {
            header()
            if let first = items.first {
                MessageHistoryStack(items: items, id: identity) { item in
                    let id = item[keyPath: identity]
                    let keys = anchorKeys(item)
                    row(item)
                        // 正文先注册锚点。补入历史时首行可能新增分隔线，正文位置必须保持。
                        .background {
                            if !keys.isEmpty { MessageHistoryRowMarker(anchors: intent.anchors, keys: keys) }
                        }
                        .messageDivider(visible: id != first[keyPath: identity] && dividesRow(item))
                        .id(id)
                }
            }
            footer()
        }
        .padding(.horizontal, horizontalInset)
        .padding(.top, 18)
        .padding(.bottom, bottomInset)
    }

    private var reader: some View {
        MessageScrollPositionReader(
            restoreInitialScrollableHistory: following && !items.isEmpty,
            allowsBottomFollowing: following && keyboardOpening == nil,
            bottomCorrectionRequest: correction,
            userScrollAwayThreshold: 60, minimumOlderDragDistance: 24,
            olderPrefetchDistance: 1, historyPrefetchScreens: 1.5,
            historyAnchors: intent.anchors, historyScope: history.scope, historyHead: history.head,
            historyIsLoading: pageRequest != nil,
            canLoadEarlier: active && history.hasEarlier && pageRequest == nil,
            fillShortPage: history.fillShortPage && !readingTarget,
            deferOffscreenPrepend: true,
            onUserInteractionBegan: {
                intent.userInteractionBegan(account: interactionAccount)
                onInteraction?()
            },
            onUserScroll: { intent.userDidScroll() },
            onPrepareEarlier: history.prepare,
            onUserReachedTop: loadEarlier,
            onViewportMeasured: { content, height, offset, remaining, near in
                intent.viewport.record(visible: height, nearBottom: near, content: content)
                onMeasure?(content, height, offset, remaining, near)
            }
        ) { near in
            if near && followAfterKeyboard != false && !readingTarget { intent.didReachLatest() }
        }
    }

    private func loadEarlier() -> Bool {
        guard active, history.hasEarlier, pageRequest == nil else { return false }
        let id = UUID()
        pageRequest = id
        Task { @MainActor in
            // 切换会话时旧任务可以结束，但不能释放新会话的翻页锁。
            guard pageRequest == id else { return }
            await history.load()
            if pageRequest == id { pageRequest = nil }
        }
        return true
    }

    private func resetTransientState() {
        pageRequest = nil
        keyboardVisible = false
        keyboardOpening = nil
        followAfterKeyboard = nil
        lastHeight = 0
        intent.viewport.finishKeyboardTransition()
        intent.cancelPendingPositioning()
        intent.anchors.cancelPendingPrepend()
    }

    private func beginKeyboard(opening: Bool) {
        guard active, keyboardOpening != opening, opening ? ownsKeyboard() : keyboardVisible else { return }
        if opening { keyboardVisible = true }
        keyboardOpening = opening
        let near = intent.viewport.nearBottomBeforeKeyboard(opening: opening) && !readingTarget
        followAfterKeyboard = near
        if near { intent.followLatest() } else { intent.userDidScroll() }
    }

    private func finishKeyboard(opening: Bool) {
        guard keyboardOpening == opening else { return }
        if followAfterKeyboard == true && following { correction &+= 1 }
        intent.viewport.finishKeyboardTransition()
        keyboardOpening = nil
        followAfterKeyboard = nil
        keyboardVisible = opening
    }

    private func resize(_ height: CGFloat) {
        let previous = lastHeight
        lastHeight = height
        // 键盘动画结束时只校正一次，候选栏和输入框增高不再叠加 SwiftUI 滚动命令。
        guard keyboardOpening == nil, following, !items.isEmpty,
              previous == 0 || abs(height - previous) >= 44 else { return }
        correction &+= 1
    }
}

// 已加载的群消息可以直接定位，IM 搜索窗口先由业务层切回最新页。
struct ReturnToLatestButton: View {
    let title: String
    let action: () -> Void

    var body: some View {
        Button(action: action) {
            Image(systemName: "arrow.down")
                .font(AppTypography.symbol(size: 17, weight: .semibold))
                .foregroundStyle(AppAppearance.accent)
                .frame(width: 44, height: 44)
                .background(RemoteIMStyle.panelBackground, in: Circle())
                .overlay(Circle().stroke(RemoteIMStyle.border, lineWidth: 1))
        }
        .buttonStyle(.plain)
        .accessibilityLabel(title)
        .padding(16)
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .bottomTrailing)
    }
}

// 空白点击由同一个滚动视图手势处理，不能吞掉文字选区和按钮点击。
private struct ScrollViewKeyboardDismissInstaller: UIViewRepresentable {
    final class MarkerView: UIView {
        var onHierarchyChange: (() -> Void)?
        override func didMoveToSuperview() {
            super.didMoveToSuperview()
            onHierarchyChange?()
        }
        override func didMoveToWindow() {
            super.didMoveToWindow()
            onHierarchyChange?()
        }
    }
    let onTap: (UIWindow?) -> Void

    func makeCoordinator() -> Coordinator {
        Coordinator(onTap: onTap)
    }

    func makeUIView(context: Context) -> UIView {
        let view = MarkerView(frame: .zero)
        view.isUserInteractionEnabled = false
        scheduleInstallation(from: view, coordinator: context.coordinator)
        return view
    }

    func updateUIView(_ view: UIView, context: Context) {
        context.coordinator.onTap = onTap
        scheduleInstallation(from: view, coordinator: context.coordinator)
    }

    static func dismantleUIView(_ view: UIView, coordinator: Coordinator) {
        (view as? MarkerView)?.onHierarchyChange = nil
        coordinator.uninstall()
    }

    private func scheduleInstallation(from view: UIView, coordinator: Coordinator) {
        let retry = { [weak view, weak coordinator] in
            DispatchQueue.main.async { [weak view, weak coordinator] in
                guard let view, view.window != nil, let coordinator else { return }
                coordinator.install(from: view)
            }
        }
        (view as? MarkerView)?.onHierarchyChange = retry
        retry()
    }

    @MainActor
    final class Coordinator: NSObject, UIGestureRecognizerDelegate {
        var onTap: (UIWindow?) -> Void
        private weak var scrollView: UIScrollView?
        private lazy var tapGesture: UITapGestureRecognizer = {
            let gesture = UITapGestureRecognizer(
                target: self,
                action: #selector(handleTap)
            )
            gesture.cancelsTouchesInView = false
            gesture.delegate = self
            return gesture
        }()

        init(onTap: @escaping (UIWindow?) -> Void) {
            self.onTap = onTap
        }

        func install(from view: UIView) {
            var ancestor = view.superview
            while let current = ancestor, !(current is UIScrollView) {
                ancestor = current.superview
            }
            guard let nextScrollView = ancestor as? UIScrollView else { return }
            guard scrollView !== nextScrollView else { return }
            uninstall()
            nextScrollView.addGestureRecognizer(tapGesture)
            scrollView = nextScrollView
            let windowFrame = nextScrollView.convert(nextScrollView.bounds, to: nextScrollView.window)
            AppDiagnosticLog.shared.record(level: .debug, category: "message-scroll",
                event: "bridge-installed", fields: ["kind": "keyboard-dismiss",
                    "bounds_height": String(format: "%.1f", nextScrollView.bounds.height),
                    "window_min_y": String(format: "%.1f", windowFrame.minY),
                    "window_height": String(format: "%.1f", windowFrame.height),
                    "clips_to_bounds": String(nextScrollView.clipsToBounds)])
        }

        func uninstall() {
            scrollView?.removeGestureRecognizer(tapGesture)
            scrollView = nil
        }

        @objc private func handleTap() {
            let tappedWindow = scrollView?.window
            onTap(tappedWindow)
        }

        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
        ) -> Bool {
            true
        }

        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldReceive touch: UITouch
        ) -> Bool {
            var touchedView = touch.view
            while let current = touchedView, current !== scrollView {
                if current is UITextView || current is UIControl {
                    return false
                }
                touchedView = current.superview
            }
            return true
        }
    }
}
