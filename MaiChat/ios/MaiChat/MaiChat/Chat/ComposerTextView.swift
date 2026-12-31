// 共享编辑器的输入法、粘贴、编辑菜单、语音长按和自适应高度。
import AVFoundation
import MaiChatCore
import SwiftUI
import UIKit
import UIKit.UIGestureRecognizerSubclass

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

// Share a short quiet window across IM, Studio and Creator. Never publish
// SwiftUI state or enqueue a job on each key. Only background history consults
// this deadline. It expires even if an input view disappears mid-gesture.
@MainActor
enum ComposerInteraction {
    private static var until: TimeInterval = 0

    static func note() { until = ProcessInfo.processInfo.systemUptime + 0.08 }

    static func yieldForInput() async throws {
        let remaining = until - ProcessInfo.processInfo.systemUptime
        // One bounded wait per page. Sustained typing cannot starve delivery.
        if remaining > 0 { try await Task.sleep(for: .seconds(remaining)) }
    }
}

// An empty editor has one hold owner. Use the original touch timestamps,
// not the interval between UIKit delivering two target/action callbacks.
// A common-mode timer keeps running while the keyboard tracks the finger.
@MainActor
fileprivate final class ComposerHoldRecognizer: UIGestureRecognizer {
    weak var owner: ComposerTextView.Coordinator?
    private weak var finger: UITouch?
    private var timer: Timer?
    private var downAt: TimeInterval = 0
    private var firedAt: TimeInterval?
    private var origin = CGPoint.zero
    private static let threshold: TimeInterval = 0.22

    override func touchesBegan(_ touches: Set<UITouch>, with event: UIEvent) {
        guard finger == nil, touches.count == 1, let touch = touches.first,
              owner?.canDictate == true else { abandon(); return }
        finger = touch
        downAt = touch.timestamp
        origin = touch.location(in: view?.window)
        ComposerInteraction.note()
        let delay = max(0, Self.threshold - (ProcessInfo.processInfo.systemUptime - downAt))
        let pending = Timer(fireAt: Date(timeIntervalSinceNow: delay), interval: 0, target: self,
                            selector: #selector(beginHold), userInfo: nil, repeats: false)
        timer = pending
        RunLoop.main.add(pending, forMode: .common)
    }

    @objc private func beginHold() {
        timer = nil
        guard state == .possible, let touch = finger,
              touch.phase == .began || touch.phase == .stationary || touch.phase == .moved,
              view?.window != nil, owner?.canDictate == true else { abandon(); return }
        state = .began
        guard state == .began, let owner else { abandon(); return }
        let now = ProcessInfo.processInfo.systemUptime
        firedAt = now
        owner.beginDictation(at: origin)
        AppDiagnosticLog.shared.record(level: .info, category: "asr", event: "touch-to-hold",
            fields: ["duration_ms": String(Int((now - downAt) * 1000))])
    }

    override func touchesMoved(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let touch = finger, touches.contains(touch) else { return }
        let point = touch.location(in: view?.window)
        let delta = CGSize(width: point.x - origin.x, height: point.y - origin.y)
        guard firedAt != nil else {
            // A swipe that begins before the threshold is not dictation.
            if abs(delta.width) > 20 || abs(delta.height) > 20 { abandon() }
            return
        }
        state = .changed
        owner?.parent.onVoiceLongPressChanged(delta, point)
    }

    override func touchesEnded(_ touches: Set<UITouch>, with event: UIEvent) {
        guard let touch = finger, touches.contains(touch) else { return }
        timer?.invalidate()
        timer = nil
        finger = nil
        guard let began = firedAt else { state = .failed; return }
        firedAt = nil
        let point = touch.location(in: view?.window)
        let now = ProcessInfo.processInfo.systemUptime
        let duration = touch.timestamp - downAt
        owner?.parent.onVoiceLongPressEnded(
            CGSize(width: point.x - origin.x, height: point.y - origin.y), point)
        AppDiagnosticLog.shared.record(level: .info, category: "asr", event: "touch-ended",
            fields: ["duration_ms": String(Int(duration * 1000)),
                     "elapsed_ms": String(Int((now - began) * 1000))])
        state = .ended
    }

    override func touchesCancelled(_ touches: Set<UITouch>, with event: UIEvent) { abandon() }

    func abandon() {
        let active = firedAt != nil
        clearTracking()
        if state == .possible { state = .failed }
        else if active { state = .cancelled }
    }

    private func clearTracking() {
        timer?.invalidate()
        timer = nil
        finger = nil
        if firedAt != nil {
            firedAt = nil
            owner?.parent.onVoiceLongPressCancelled()
        }
    }

    override func reset() {
        clearTracking()
        super.reset()
    }
}

final class GrowingComposerUITextView: UITextView {
    // Native edit operations can start after shouldChange (notably for an
    // IME). Keep the two intervals separate. No text or ranges are recorded.
    override func insertText(_ text: String) {
        let start = ProcessInfo.processInfo.systemUptime
        super.insertText(text)
        AppDiagnosticLog.shared.recordDuration(.composerInsert, since: start)
    }

    // The Pinyin keyboard can bypass setMarkedText and send attributed
    // composition directly. Preserve the attributed value and the selection.
    // If UIKit forwards between these APIs, count only the outer operation.
    private var applyingMarkedText = false

    override func setAttributedMarkedText(_ markedText: NSAttributedString?, selectedRange: NSRange) {
        measureMarkedText { super.setAttributedMarkedText(markedText, selectedRange: selectedRange) }
    }

    override func setMarkedText(_ markedText: String?, selectedRange: NSRange) {
        measureMarkedText { super.setMarkedText(markedText, selectedRange: selectedRange) }
    }

    private func measureMarkedText(_ apply: () -> Void) {
        guard !applyingMarkedText else { apply(); return }
        applyingMarkedText = true
        defer { applyingMarkedText = false }
        let start = ProcessInfo.processInfo.systemUptime
        (delegate as? ComposerTextView.Coordinator)?.willApplyMarkedText(at: start)
        ComposerInteraction.note()
        apply()
        AppDiagnosticLog.shared.recordDuration(.composerMarked, since: start)
    }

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
        let voiceLongPress = ComposerHoldRecognizer(target: nil, action: nil)
        voiceLongPress.owner = context.coordinator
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
        coordinator.voiceLongPressGesture?.abandon()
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
        // One accepted edit can span several run-loop iterations. CPU
        // includes all main-thread work in that interval, including UIKit.
        private struct PendingEdit {
            let accepted: TimeInterval
            let cpu: UInt64
            var marked: TimeInterval?
        }
        private var pendingEdit: PendingEdit?

        fileprivate func willApplyMarkedText(at time: TimeInterval) {
            if pendingEdit?.marked == nil { pendingEdit?.marked = time }
        }

        private var editTapBeganWhileFocused = false
        private var editTapInitialSelection: NSRange?
        fileprivate weak var voiceLongPressGesture: ComposerHoldRecognizer?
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
            pendingEdit = nil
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
            if let edit = pendingEdit {
                let cpu = clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID)
                pendingEdit = nil
                let log = AppDiagnosticLog.shared
                // Keep the original 5 ms budget over the entire interval.
                // The two phase metrics only count paired marked edits.
                log.recordDuration(.composerTextMutation, since: edit.accepted, until: started)
                if cpu >= edit.cpu {
                    log.recordDuration(.composerMutationCPU, since: 0, until: Double(cpu - edit.cpu) / 1e9)
                }
                if let marked = edit.marked {
                    log.recordDuration(.composerBeforeMarked, since: edit.accepted, until: marked)
                    log.recordDuration(.composerMarkedToChange, since: marked, until: started)
                }
            }
            // Fetch UIKit text once, including any marked text. The native
            // contentSize observer schedules measurement on actual height
            // changes; a same-line edit needs no extra main queue round trip.
            let value = textView.text ?? ""
            if !isApplyingExternalText, parent.text != value {
                parent.text = value
            }
            parent.onTypingActivityChanged(textView.isFirstResponder && !value.isEmpty)
            parent.onEditMenuDismissed()
        }

        func textViewDidBeginEditing(_ textView: UITextView) {
            ComposerInteraction.note()
        }

        func textViewDidEndEditing(_ textView: UITextView) {
            pendingEdit = nil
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
            ComposerInteraction.note()
            guard
                textView.markedTextRange == nil,
                RemoteIMDraftSubmitPolicy.shouldSubmit(replacementText: replacementText)
            else {
                // 这是应用侧最早收到的编辑回调，并非物理按键时刻。
                pendingEdit = PendingEdit(accepted: ProcessInfo.processInfo.systemUptime,
                                          cpu: clock_gettime_nsec_np(CLOCK_THREAD_CPUTIME_ID))
                return true
            }

            pendingEdit = nil
            parent.onSubmit()
            return false
        }

        // Check the live field at gesture start. A draft no longer has to
        // rebuild this representable to switch between dictation and editing.
        fileprivate var canDictate: Bool {
            guard let editor = voiceLongPressGesture?.view as? UITextView else { return false }
            return parent.voiceTranscriptionEnabled && editor.text.isEmpty
        }

        // When the keyboard is already up, the system selection loupe
        // otherwise wins the long press even after deleting the last letter.
        // Keep single taps, scrolling and selection of nonempty drafts intact.
        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldBeRequiredToFailBy other: UIGestureRecognizer
        ) -> Bool {
            guard gestureRecognizer === voiceLongPressGesture, canDictate,
                  let editor = gestureRecognizer.view, let target = other.view,
                  target === editor || target.isDescendant(of: editor) else { return false }
            return other is UILongPressGestureRecognizer
        }

        func gestureRecognizerShouldBegin(_ gestureRecognizer: UIGestureRecognizer) -> Bool {
            if gestureRecognizer === voiceLongPressGesture {
                return canDictate
            }
            if gestureRecognizer === editLongPressGesture {
                return !canDictate
            }
            return true
        }

        func gestureRecognizer(
            _ gestureRecognizer: UIGestureRecognizer,
            shouldRecognizeSimultaneouslyWith otherGestureRecognizer: UIGestureRecognizer
        ) -> Bool {
            // A focused tap can also end when a hold is released. A
            // successful dictation must not reopen the editing popover.
            if gestureRecognizer === voiceLongPressGesture || otherGestureRecognizer === voiceLongPressGesture {
                return false
            }
            return gestureRecognizer === editTapGesture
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
                      textView.isFirstResponder, self.editTapBeganWhileFocused,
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

        fileprivate func beginDictation(at location: CGPoint) {
            // Keep focus stable throughout the hold. Resigning here can move
            // the input view and invalidate a touch already being tracked.
            editTapBeganWhileFocused = false
            parent.onEditMenuDismissed()
            parent.onVoiceLongPressChanged(.zero, location)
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
