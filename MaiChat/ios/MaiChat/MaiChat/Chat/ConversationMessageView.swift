// The sole IM/Creator message renderer. Source adapters prepare values and own
// downloads, permissions, field cursors and delivery; no SDK/Core IDs are forged.
import AVFoundation
import MaiChatCore
import SwiftUI
import UIKit

struct ConversationToolCardState {
    var showsDetails = false
    var outputPage = 0
}

struct ConversationMessageActions {
    var bindingID: String
    var isCurrent: @MainActor () -> Bool
    var mediaOwnerID = ""
    var showMenu: ((String) -> Void)?
    var reply: (() -> Void)?
    var select: (() -> Void)?
    var copyAll: (() -> Void)?
    var copyRaw: (() -> Void)?
    var prepareForward: ((@escaping (ConversationForwardPayload?, String?) -> Void) -> Void)?
    var previewImage: ((CGSize, WindowFrameSnapshot?, UIImage?, UUID) -> Void)?
    var previewVideo: (() -> Void)?
    var previewFile: (() -> Void)?
    var isVideoDownloading = false
    var retry: (() -> Void)?
    // A missing receipt is distinct from a rejection for VoiceOver and retry policy.
    var deliveryUnconfirmed = false
    var openQuote: ((String) -> Void)?
    var decidePermission: ((String, String) async -> Bool)?
    var loadTool: (() -> Void)?
    var loadToolField: ((ConversationMessagePresentation.Tool.FieldKind) -> Void)?
    var restartTool: (() -> Void)?
    var cancelTool: (() -> Void)?
    var additional: [Additional] = []
    var notice: String? = nil
    struct Additional: Identifiable {
        let id: String
        let title: String
        let symbol: String
        let action: () -> Void
    }
}

// Message menu anchors follow the pressed bubble through keyboard and timeline
// layout changes. Only the active row publishes geometry, not every scroll tick.
private struct ActiveMessageMenu: EnvironmentKey {
    static let defaultValue: String? = nil
}

private extension EnvironmentValues {
    var activeMessageMenu: String? {
        get { self[ActiveMessageMenu.self] }
        set { self[ActiveMessageMenu.self] = newValue }
    }
}

private struct MessageMenuBounds: PreferenceKey {
    static var defaultValue: Anchor<CGRect>? { nil }
    static func reduce(value: inout Anchor<CGRect>?, nextValue: () -> Anchor<CGRect>?) {
        if let next = nextValue() { value = next }
    }
}

struct MessageMenuAnchor: ViewModifier {
    let id: String
    @Environment(\.activeMessageMenu) private var activeID

    func body(content: Content) -> some View {
        content.background {
            if activeID == id {
                Color.clear.anchorPreference(key: MessageMenuBounds.self, value: .bounds) { $0 }
            }
        }
    }
}

extension View {
    func messageActionOverlay<Menu: View>(for id: String?,
        @ViewBuilder menu: @escaping (CGRect) -> Menu) -> some View {
        environment(\.activeMessageMenu, id)
            .overlayPreferenceValue(MessageMenuBounds.self) { anchor in
                if id != nil, let anchor {
                    GeometryReader { geometry in
                        let rect = geometry[anchor]
                        if rect.intersects(CGRect(origin: .zero, size: geometry.size)) {
                            menu(rect)
                        }
                    }
                }
            }
    }
}

struct ConversationMessageView: View {
    let value: ConversationMessagePresentation
    let actions: ConversationMessageActions
    @Binding var toolState: ConversationToolCardState
    // 纯文本来源保留系统选择能力，不把用户输入解释为 Markdown。
    var literalText = false
    var fileChange: RemoteIMFileChange? = nil
    var document: DocumentFileCardRequest? = nil
    var mediaRevision: UInt64 = 0
    var activeImagePreviewSourceID: UUID? = nil
    var selectingText = false
    var finishSelecting: () -> Void = {}
    @State private var imageSourceID = UUID() // animation only, never a message/part identity
    @State private var selection = MessageTextSelectionController()
    @State private var permissionPending: String?
    @State private var permissionSent = false
    @State private var bindingGeneration: UInt64 = 0
    @State private var showsRawPermissionInput = false

    private var tool: ConversationMessagePresentation.Tool? {
        if case .tool(let tool) = value.content { return tool }; return nil
    }
    private var media: ConversationMessagePresentation.Media? {
        if case .media(let media) = value.content { return media }; return nil
    }
    private var permissionIdentity: ConversationMessagePresentation.Permission? {
        if case .permission(let permission) = value.content { return permission }
        return value.permission
    }
    private var isVoice: Bool { media?.kind == .audio }
    private var isOutgoingImage: Bool { value.outgoing && media?.kind == .image }
    // 发送图片与语音共用左侧时间，让日期向左延伸，不挤动缩略图或改变预览锚点。
    private var timePrecedesBubble: Bool { isVoice || isOutgoingImage }
    @ViewBuilder private var leadingTime: some View {
        if timePrecedesBubble, let timestamp = value.timestamp, !timestamp.isEmpty {
            Text(verbatim: timestamp)
                .font(ChatTypography.metadata)
                .foregroundStyle(RemoteIMStyle.textSecondary)
                .lineLimit(1).minimumScaleFactor(0.75)
                .accessibilityIdentifier((isVoice ? "voice-time-" : "image-time-") + value.id)
        }
    }

    private var voiceOnly: Bool {
        // Creator measures duration asynchronously, while IM and Studio
        // supply it up front. Neither path needs a second text inset.
        isVoice && media?.state == .ready && value.text.isEmpty && value.quote == nil
    }
    private var inlineTime: Bool {
        if case .text = value.content { return !literalText && value.permission == nil }; return false
    }

    var body: some View {
        MessageBubbleLayout(isOutgoing: value.outgoing, showsHeader: false) { EmptyView() }
        metadata: { EmptyView() } content: {
            HStack(alignment: isVoice ? .center : .bottom, spacing: 10) {
                leadingTime
                VStack(alignment: isOutgoingImage ? .trailing : .leading, spacing: 8) {
                    if let quote = value.quote {
                        Button {
                            if actions.isCurrent() { actions.openQuote?(quote.targetID) }
                        } label: {
                            HStack(spacing: 8) {
                                Capsule().fill(AppAppearance.accent).frame(width: 3, height: 28)
                                Text(quote.sender.isEmpty ? quote.digest : quote.sender + "：" + quote.digest)
                                    .font(ChatTypography.metadata).foregroundStyle(RemoteIMStyle.textSecondary)
                                    .lineLimit(2).multilineTextAlignment(.leading)
                                Spacer(minLength: 0)
                            }.padding(.horizontal, 9).padding(.vertical, 7)
                                .background(AppAppearance.accentSoft, in: RoundedRectangle(cornerRadius: 7))
                        }.buttonStyle(.plain).disabled(quote.targetID.isEmpty || actions.openQuote == nil)
                    }
                    // MarkdownTrailingDate places each child in a horizontal row.
                    // An approval has both a command and controls, so it owns its footer.
                    if case .permission = value.content { content }
                    // Tool records already carry execution time and outcome.
                    // Keep the message clock on adjoining text and media only.
                    else if timePrecedesBubble || tool != nil || inlineTime { content }
                    else { MarkdownTrailingDate(timestamp: value.timestamp) { content } }
                    if let permission = value.permission { permissionView(permission) }
                    ForEach(actions.additional) { action in
                        Button { if actions.isCurrent() { action.action() } } label: {
                            Label(action.title, systemImage: action.symbol).font(AppTypography.detail)
                        }.buttonStyle(.plain).accessibilityIdentifier(action.id)
                    }
                    if let notice = actions.notice {
                        Text(notice).font(AppTypography.metadata).foregroundStyle(RemoteIMStyle.textSecondary)
                    }
                }
                .environment(\.collectingMessageSelection, selectingText && inlineTime)
                .opacity(selectingText && !inlineTime ? 0 : 1)
                .allowsHitTesting(!selectingText)
                .accessibilityHidden(selectingText)
                .overlayPreferenceValue(MessageSelectionBlocks.self) { blocks in
                    if selectingText {
                        GeometryReader { geometry in
                            SelectableMessageTextView(text: value.selectionText ?? value.originalText,
                                selectionController: selection, blocks: blocks, geometry: geometry, rendersOriginal: inlineTime)
                                .frame(width: geometry.size.width, height: geometry.size.height)
                                .anchorPreference(key: MessageSelectionToolbar.self, value: .bounds) { bounds in
                                    .init(bounds: bounds, copy: {
                                        guard actions.isCurrent() else { return }
                                        RemoteIMClipboard.writeText(selection.selectedText(
                                            fallback: value.selectionText ?? value.originalText))
                                        finishSelecting()
                                    }, finish: finishSelecting)
                                }
                        }
                    }
                }
                // 工具组标题、展开行和详情共用正文的左右边距。只让发出的图片和视频贴合气泡。
                .padding(.horizontal, voiceOnly || (media?.kind == .image || media?.kind == .video) && value.outgoing
                         ? 0 : MessageBubbleMetrics.textHorizontalInset)
                .padding(.vertical, voiceOnly || media?.kind == .image || media?.kind == .video || tool != nil ? 0 : 11)
                .background((value.outgoing || voiceOnly) && media?.kind != .image && media?.kind != .video
                            ? RemoteIMStyle.outgoingBubbleBackground : .clear,
                            in: RoundedRectangle(cornerRadius: 10, style: .continuous))
                // Anchor actions to the bubble, excluding the full-width alignment
                // frame, timestamp and optional retry control.
                .modifier(MessageMenuAnchor(id: actions.bindingID))
                if value.deliveryFailed || actions.deliveryUnconfirmed {
                    // Keep the small status glyph, but restore the full retry touch target.
                    Button { if actions.isCurrent() { actions.retry?() } } label: {
                        StatusIcon(status: .failed)
                            .frame(width: 44, height: 44)
                            .contentShape(Rectangle())
                    }
                        .buttonStyle(.plain).disabled(actions.retry == nil)
                        .accessibilityLabel(actions.deliveryUnconfirmed ? "送达待确认" : "发送失败")
                        .accessibilityHint(actions.retry == nil ? "" : "轻点重试")
                        .accessibilityIdentifier("im-message-retry-" + value.id)
                }
            }
        }
        // Preserve the native image/audio buttons and individually selectable
        // text as accessibility children; row actions must not flatten them.
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("conversation-message-" + value.id)
        .onLongPressGesture(minimumDuration: 0.42) {
            guard !selectingText, actions.isCurrent() else { return }
            actions.showMenu?(actions.bindingID)
        }
        .accessibilityAction(named: "消息操作") {
            if actions.isCurrent() { actions.showMenu?(actions.bindingID) }
        }
        .accessibilityAction(named: "引用回复") { if actions.isCurrent() { actions.reply?() } }
        .onChange(of: actions.bindingID) { _ in
            bindingGeneration &+= 1
            permissionPending = nil; permissionSent = false
        }
        .onChange(of: permissionIdentity) { _ in
            bindingGeneration &+= 1
            permissionPending = nil; permissionSent = false
        }
        .task(id: actions.bindingID + "|" + (tool?.sourceRevision ?? "") + "|" + String(toolState.showsDetails)) {
            if toolState.showsDetails && actions.isCurrent() { actions.loadTool?() }
        }
        .onDisappear { actions.cancelTool?() }
    }

    @ViewBuilder private var content: some View {
        switch value.content {
        case .text:
            if literalText {
                Text(verbatim: value.text)
                    .font(AppTypography.detail)
                    .foregroundStyle(RemoteIMStyle.textPrimary)
                    .textSelection(.enabled)
            } else {
                MarkdownLikeText(value.text, trailingTimestamp: inlineTime ? value.timestamp : nil,
                                 retainsPreviousWhilePreparing: true, bodyFont: ChatTypography.body, assistantTypography: true)
                    .foregroundStyle(RemoteIMStyle.textPrimary)
            }
        case .media(let media): mediaView(media)
        case .tool(let tool):
            if let fileChange {
                FileChangeCard(change:fileChange,tool:tool,state:$toolState,isCurrent:actions.isCurrent)
            } else { toolView(tool) }
        case .permission(let permission):
            VStack(alignment: .leading, spacing: 10) {
                if !value.text.isEmpty {
                    MarkdownLikeText(value.text, bodyFont: ChatTypography.body, assistantTypography: true)
                        .environment(\.wrapApprovalCommands, true)
                }
                permissionView(permission, timestamp: value.timestamp)
            }
            .frame(maxWidth: .infinity, alignment: .leading)
        case .activity(let activity):
            HStack(spacing: 8) {
                if activity.busy { ProgressView() }
                Text(activity.text).font(AppTypography.detail)
                    .foregroundStyle(activity.failed ? AppAppearance.danger : AppAppearance.secondary)
            }
        }
    }

    @ViewBuilder private func mediaView(_ media: ConversationMessagePresentation.Media) -> some View {
        if media.captionAbove, !value.text.isEmpty { MarkdownLikeText(value.text, bodyFont: ChatTypography.body, assistantTypography: true) }
        if media.state != .ready {
            Text(media.state == .pending ? (media.error ?? "正在加载附件…") : (media.error ?? "附件加载失败"))
                .font(AppTypography.detail).foregroundStyle(AppAppearance.secondary).padding(12)
            if media.state == .failed, let retry = actions.retry {
                Button(media.kind == .image ? "重新加载图片" : "重新加载附件") { if actions.isCurrent() { retry() } }.font(AppTypography.detail)
            }
        } else {
            switch media.kind {
            case .image:
                ImageBubbleContent(attachment: RemoteIMImageAttachment(localFilePath: media.path,
                    width: media.width, height: media.height, sizeBytes: media.bytes.flatMap { Int(exactly: $0) }),
                    previewImage: { size, frame, image in if actions.isCurrent() { actions.previewImage?(size, frame, image, imageSourceID) } })
                .opacity(activeImagePreviewSourceID == imageSourceID ? 0 : 1)
                .background {
                    GeometryReader { geometry in
                        Color.clear.preference(key: ConversationImageSourceFramesKey.self,
                                               value: [imageSourceID: geometry.frame(in: .global)])
                    }
                }
            case .video:
                RemoteIMVideoButton(attachment: RemoteIMVideoAttachment(localPath: media.path, coverPath: media.coverPath,
                    durationSeconds: media.durationSeconds ?? 0, width: media.width ?? 0, height: media.height ?? 0,
                    sizeBytes: media.bytes ?? 0), isIncoming: !value.outgoing, isDownloadingHint: actions.isVideoDownloading) {
                    if actions.isCurrent() {
                        ConversationVoicePlayback.shared.stop()
                        actions.previewVideo?()
                    }
                }
            case .audio:
                ConversationVoiceContent(media: media, outgoing: value.outgoing,
                    sourceKey: (actions.mediaOwnerID.isEmpty ? actions.bindingID : actions.mediaOwnerID) + "|" + value.id,
                    leaseID: actions.bindingID, isCurrent: actions.isCurrent)
            case .file:
                if let document {
                    Button { if actions.isCurrent() { actions.previewFile?() } } label: {
                        DocumentFileCardContent(request: document, thumbnailIdentifier: "conversation-file-" + value.id,
                                                revision: mediaRevision, decorated: false)
                    }.buttonStyle(.plain)
                } else {
                    Button { if actions.isCurrent() { actions.previewFile?() } } label: {
                        Label(media.name.isEmpty ? "文件" : media.name, systemImage: "doc")
                            .font(AppTypography.body).frame(maxWidth: .infinity, alignment: .leading)
                    }.buttonStyle(.plain).disabled(actions.previewFile == nil)
                }
            }
        }
        if !media.captionAbove, !value.text.isEmpty { MarkdownLikeText(value.text, bodyFont: ChatTypography.body, assistantTypography: true) }
    }

    private func toolView(_ tool: ConversationMessagePresentation.Tool) -> some View {
        let shell = ["Shell","shell","exec_command","commandExecution"].contains(tool.name)
        let edit = ["fileChange","apply_patch"].contains(tool.name)
        let command = tool.command
        let title = edit ? (tool.completed && !tool.failed && tool.status == "已完成" ? "已编辑的文件" : "文件变更") : shell && command != nil
            ? (tool.completed ? "已运行 " : tool.running ? "正在运行 " : "Shell · ") + String((command ?? "").prefix(140).prefix { !$0.isNewline })
            : shell ? "Shell" : tool.name
        return VStack(alignment: .leading, spacing: 10) {
            Button {
                if actions.isCurrent() { toolState.showsDetails.toggle() }
            } label: {
                HStack(spacing: 8) {
                    ToolRecordHeading(title: title, status: tool.status,
                        statusColor: tool.failed || tool.pending ? AppAppearance.danger : tool.running ? AppAppearance.link : tool.completed ? AppAppearance.success : AppAppearance.secondary)
                    ToolDisclosureIndicator(expanded: toolState.showsDetails, identifier: "conversation-tool-chevron-" + value.id)
                }.frame(minHeight: 44).contentShape(Rectangle())
            }.buttonStyle(.plain).accessibilityIdentifier("conversation-tool-" + value.id)
                .accessibilityLabel((shell && command == nil ? "Shell" : tool.name) + "，" + tool.status)
                .accessibilityValue(toolState.showsDetails ? "expanded" : "collapsed")
            if tool.incomplete { Text("记录不完整，部分事件可能尚未送达").font(AppTypography.metadata) }
            if tool.truncated { Text("输出已截断，仅显示已保留内容").font(AppTypography.metadata) }
            if toolState.showsDetails {
                VStack(alignment: .leading, spacing: 8) {
                    if shell {
                        HStack {
                            Text("Shell").foregroundStyle(AppAppearance.secondary)
                            Spacer()
                            if let command, !tool.incomplete {
                                Button("复制命令") { if actions.isCurrent() { UIPasteboard.general.string = command } }
                            }
                        }.font(AppTypography.metadata)
                    }
                    ForEach(ConversationMessagePresentation.Tool.FieldKind.allCases, id: \.self) { kind in
                        let field = tool.fields[kind]
                        if edit && kind == .input, let field, field.loaded, !field.hasMore,
                           !field.invalidUTF8, !field.text.isEmpty {
                            ConversationPatch(source: field.text).id(field.text)
                        } else if edit && (kind == .workingDirectory || (kind != .input && field?.text.isEmpty != false &&
                                   field?.loading != true && field?.error == nil && tool.capturedOutputPages.isEmpty)) {
                            EmptyView()
                        } else if shell, let field, field.loaded, !field.loading, !field.hasMore,
                                  !field.invalidUTF8, field.error == nil, field.text.isEmpty,
                                  kind != .output || tool.capturedOutputPages.isEmpty {
                            // Summary-only records have no capture. Preserve loading and retry controls.
                            EmptyView()
                        } else {
                            toolField(kind, tool: tool, heading: !shell)
                        }
                    }
                    if shell || !tool.metadata.isEmpty {
                        Text([tool.metadata, shell ? tool.status : ""].filter { !$0.isEmpty }.joined(separator: " · "))
                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                            .frame(maxWidth: .infinity, alignment: .trailing)
                    }
                }
                .padding(shell ? 10 : 0)
                .background(shell ? Color.secondary.opacity(0.09) : Color.clear, in: RoundedRectangle(cornerRadius: 10))
                if let restart = actions.restartTool {
                    Button("从头读取") { if actions.isCurrent() { restart() } }.font(AppTypography.detail)
                        .accessibilityIdentifier("tool-detail-restart-" + tool.partID)
                }
            }
        }.frame(maxWidth: .infinity, alignment: .leading)
    }

    @ViewBuilder private func toolField(_ kind: ConversationMessagePresentation.Tool.FieldKind,
                                        tool: ConversationMessagePresentation.Tool, heading: Bool) -> some View {
        let field = tool.fields[kind] ?? .init()
        VStack(alignment: .leading, spacing: 6) {
            if heading { Text(kind.title).font(AppTypography.metadata.weight(.semibold)) }
            if field.retainedFromOffset > 0 { Text("较早内容已收起，可从头读取。").font(AppTypography.metadata) }
            let pages = kind == .output ? tool.capturedOutputPages : []
            let page = min(max(toolState.outputPage, 0), max(0, pages.count - 1))
            // 等待或出错时由下方进度和错误提示说明状态，保留已经显示的分页正文。
            if field.loaded || !pages.isEmpty || (!field.loading && field.error == nil) {
                Text(verbatim: !pages.isEmpty ? pages[page] : field.loaded ? (field.text.isEmpty ? "（空）" : field.text) : "尚未读取")
                    .font(AppTypography.detailMonospaced).textSelection(.enabled)
                    .accessibilityIdentifier("tool-detail-text-" + kind.rawValue + "-" + tool.partID)
                    .frame(maxWidth: .infinity, alignment: .leading).fixedSize(horizontal: false, vertical: true)
            }
            if kind == .workingDirectory && tool.directoryIsRequested {
                Text("参数指定的目录，实际执行目录未回传。").font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
            }
            if field.loading { ProgressView("读取中…") }
            if let error = field.error { Text(error).font(AppTypography.detail).foregroundStyle(AppAppearance.danger) }
            if field.invalidUTF8 {
                Text("原记录含无效 UTF-8，预览使用替换字符。").font(AppTypography.metadata)
                Text(field.rawBase64Pages.joined(separator: "\n")).font(AppTypography.detailMonospaced).textSelection(.enabled)
            }
            if field.hasMore {
                Button("继续加载 \(kind.title)（\(field.sourceBytesRead)/\(field.totalBytes) 字节）") {
                    if actions.isCurrent() { actions.loadToolField?(kind) }
                }.disabled(field.loading)
                    .accessibilityIdentifier("tool-detail-more-" + kind.rawValue + "-" + tool.partID)
            }
            if pages.count > 1 {
                HStack {
                    Button("上一页") { if actions.isCurrent() { toolState.outputPage = max(0, page - 1) } }.disabled(page == 0)
                    Spacer()
                    Text("第 \(page + 1) / \(pages.count) 页")
                    Spacer()
                    Button("下一页") { if actions.isCurrent() { toolState.outputPage = min(pages.count - 1, page + 1) } }.disabled(page == pages.count - 1)
                }.font(AppTypography.metadata)
            }
        }
    }

    private func permissionButton(_ choice: ConversationMessagePresentation.Permission.Choice,
                                  for permission: ConversationMessagePresentation.Permission,
                                  expanded: Bool = false) -> some View {
        let primary = choice.kind == .approve
        let foreground = primary ? AppAppearance.onAccent : choice.kind == .reject ? AppAppearance.text : AppAppearance.accent
        let background = primary ? AppAppearance.accent : choice.kind == .reject ? AppAppearance.page : AppAppearance.accentSoft
        return Button {
            guard actions.isCurrent(), permissionPending == nil, let decide = actions.decidePermission else { return }
            permissionPending = choice.id
            let generation = bindingGeneration
            Task { @MainActor in
                let sent = await decide(permission.targetID, choice.id)
                guard generation == bindingGeneration, actions.isCurrent() else { return }
                permissionPending = nil
                permissionSent = sent
            }
        } label: {
            HStack(spacing: 6) {
                if permissionPending == choice.id { ProgressView().tint(foreground) }
                Text(verbatim: choice.title).font(AppTypography.detail.weight(.semibold))
                    .multilineTextAlignment(.center).fixedSize(horizontal: false, vertical: true)
            }
            .padding(.horizontal, 14).padding(.vertical, 8)
            .frame(minWidth: 64, maxWidth: expanded ? .infinity : nil, minHeight: 44)
            .foregroundStyle(foreground)
            .background(background, in: RoundedRectangle(cornerRadius: 12, style: .continuous))
            .contentShape(Rectangle())
        }
        .buttonStyle(.plain)
        .disabled(permissionPending != nil || actions.decidePermission == nil)
    }

    @ViewBuilder private func permissionView(_ permission: ConversationMessagePresentation.Permission,
                                             timestamp: String? = nil) -> some View {
        let state = permission.state == .available && permissionSent ? .sent : permission.state
        VStack(alignment: .leading, spacing: 9) {
            HStack(spacing: 7) {
                Image(systemName: "shield").foregroundStyle(AppAppearance.secondary).accessibilityHidden(true)
                Text(verbatim: permission.title.isEmpty ? "操作审批" : permission.title)
                    .font(AppTypography.body.weight(.semibold))
            }
            if !permission.summary.isEmpty { Text(permission.summary).font(AppTypography.detail).foregroundStyle(AppAppearance.secondary) }
            if !permission.request.isEmpty {
                // A short request should use its own height, without leaving a
                // blank scroll viewport above the decision buttons.
                let request = Text(verbatim: permission.request).font(AppTypography.body).textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                ViewThatFits(in: .vertical) {
                    request.fixedSize(horizontal: false, vertical: true)
                    ScrollView { request }
                }
                .frame(maxHeight: 220).padding(12)
                .background(AppAppearance.page, in: RoundedRectangle(cornerRadius: 10))
            }
            if !permission.details.isEmpty { Text(permission.details).font(AppTypography.detail).foregroundStyle(AppAppearance.secondary) }
            if !permission.rawInput.isEmpty {
                DisclosureGroup(permission.rawTitle, isExpanded: $showsRawPermissionInput) {
                    ScrollView { Text(verbatim: permission.rawInput).font(AppTypography.detailMonospaced).textSelection(.enabled) }
                        .frame(maxHeight: 180)
                }
            }
            if state == .available {
                // Compact actions where they fit. Large type and longer labels
                // keep the full scope visible in a vertical layout.
                ViewThatFits(in: .horizontal) {
                    HStack(spacing: 8) {
                        ForEach(permission.choices) { choice in
                            permissionButton(choice, for: permission).fixedSize(horizontal: true, vertical: false)
                        }
                    }
                    VStack(spacing: 8) {
                        ForEach(permission.choices) { choice in
                            permissionButton(choice, for: permission, expanded: true)
                        }
                    }
                }.frame(maxWidth: .infinity, alignment: .trailing)
            }
            if state != .available || timestamp != nil {
                HStack(alignment: .lastTextBaseline, spacing: 8) {
                    switch state {
                    case .sending: Label("审批选择正在发送…", systemImage: "clock.arrow.circlepath")
                    case .sent: Label("审批选择已发送", systemImage: "checkmark.circle.fill")
                    case .resolved: Label("审批已处理", systemImage: "checkmark.circle.fill")
                    case .declined: Label("审批已自动拒绝", systemImage: "xmark.circle.fill")
                    case .available: EmptyView()
                    }
                    if let timestamp {
                        Spacer(minLength: 0)
                        Text(timestamp).foregroundStyle(RemoteIMStyle.textSecondary).fixedSize()
                    }
                }
            }
        }
        .font(AppTypography.metadata)
        .padding(12)
        .background(AppAppearance.panel, in: RoundedRectangle(cornerRadius: 16, style: .continuous))
        .overlay(RoundedRectangle(cornerRadius: 16, style: .continuous).strokeBorder(AppAppearance.border, lineWidth: 1))
    }
}


// Voice and Creator audio share both this IM waveform presentation and the same
// native AVAudioPlayer owner. Metadata loading does not start playback.
private struct ConversationVoiceContent: View {
    let media: ConversationMessagePresentation.Media
    let outgoing: Bool
    let sourceKey: String
    let leaseID: String
    let isCurrent: @MainActor () -> Bool
    @ObservedObject private var voice = ConversationVoicePlayback.shared
    @State private var measuredDuration: Int?
    @State private var lastSourceKey = ""
    private var playing: Bool { voice.sourceID == sourceKey && voice.isPlaying }
    // Only audio without a known duration needs an asynchronous measurement.
    var body: some View {
        Button {
            if isCurrent() { voice.toggle(source: sourceKey, path: media.path) }
        } label: {
            if let seconds = measuredDuration ?? media.durationSeconds {
                VoiceBubbleContent(seconds: max(1, seconds), outgoing: outgoing, isPlaying: playing)
            } else {
                Label("音频", systemImage: playing ? "pause.fill" : "play.fill").font(ChatTypography.body)
                    .padding(.horizontal, MessageBubbleMetrics.textHorizontalInset)
                    .frame(minHeight: VoiceBubbleContent.height)
            }
        }
        .buttonStyle(.plain)
        .accessibilityLabel(playing ? "暂停音频" : "播放音频")
        .accessibilityValue((measuredDuration ?? media.durationSeconds).map { "\(max(1, $0)) 秒" } ?? "")
        .task(id: media.path) {
            guard (media.durationSeconds ?? 0) <= 0 else { return }
            let asset = AVURLAsset(url: URL(fileURLWithPath: media.path))
            if let value = try? await asset.load(.duration), value.seconds.isFinite, value.seconds > 0,
               !Task.isCancelled, isCurrent() { measuredDuration = max(1, Int(value.seconds.rounded())) }
        }
        .task(id: leaseID) {
            while !Task.isCancelled {
                if !isCurrent() { voice.pause(source: sourceKey); return }
                try? await Task.sleep(for: .milliseconds(100))
            }
        }
        .onChange(of: media.path) { _ in
            if voice.sourceID == sourceKey { voice.stop() }
            measuredDuration = nil
        }
        .onChange(of: leaseID) { _ in voice.pause(source: sourceKey) }
        .onAppear { lastSourceKey = sourceKey }
        .onChange(of: sourceKey) { next in voice.pause(source: lastSourceKey); lastSourceKey = next }
        .onDisappear { voice.pause(source: sourceKey) }
    }
}

// Both sources provide their existing run summary; the disclosure itself is one
// IM control. Expansion never loads every remote detail field in a group.
struct ConversationToolGroupHeader: View {
    let id: String
    let title: String
    var incomplete = false
    let expanded: Bool
    let toggle: () -> Void
    var body: some View {
        Button(action: toggle) {
            VStack(alignment: .leading, spacing: 4) {
                ToolDisclosureLabel(title: title, expanded: expanded, indicatorIdentifier: id + "-chevron")
                if incomplete {
                    Text("部分记录不完整").font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                }
            }.frame(maxWidth: .infinity, alignment: .leading).contentShape(Rectangle())
        }.buttonStyle(.plain).accessibilityLabel(title)
            .accessibilityValue(expanded ? "expanded" : "collapsed")
            .accessibilityHint(expanded ? "收起工具记录" : "展开原始工具记录")
            .accessibilityIdentifier(id)
    }
}

struct ConversationImageSourceFramesKey: PreferenceKey {
    static let defaultValue: [UUID: CGRect] = [:]
    static func reduce(value: inout [UUID: CGRect], nextValue: () -> [UUID: CGRect]) {
        value.merge(nextValue(), uniquingKeysWith: { _, latest in latest })
    }
}

// This view only reads supplied patch text. A missing or partial payload
// keeps the existing selectable field and continuation controls.
private struct ConversationPatch: View {
    let source: String
    @State private var prepared: [Edit] = []
    @State private var collapsed = Set<Int>()
    private struct Edit: Sendable {
        let name: String
        var lines: [String]
    }

    private nonisolated static func parse(_ source: String) -> [Edit] {
        guard source.utf8.count <= 512 * 1024 else { return [] }
        let value = try? JSONSerialization.jsonObject(with: Data(source.utf8))
        let object = value as? [String:Any]
        let raw = object?["changes"] ?? value
        var result: [Edit] = []
        func append(_ path: String, _ item: [String:Any]) {
            let kind = (item["kind"] as? [String:Any])?["type"] as? String ?? item["type"] as? String
            guard let diff = item["diff"] as? String ?? item["unified_diff"] as? String ?? item["content"] as? String,
                  !path.isEmpty else { return }
            let prefix = kind == "add" ? "+" : kind == "delete" ? "-" : ""
            var lines = diff.components(separatedBy: "\n")
            if lines.last == "" { lines.removeLast() }
            result.append(Edit(name: path, lines: lines.map { prefix + $0 }))
        }
        if let array = raw as? [[String:Any]] {
            for item in array { append(item["path"] as? String ?? "", item) }
        } else if let entries = raw as? [String:[String:Any]] {
            for path in entries.keys.sorted() { if let entry = entries[path] { append(path,entry) } }
        }
        if result.isEmpty {
            let patch = object?["patch"] as? String ?? object?["input"] as? String ?? source
            guard patch.hasPrefix("*** Begin Patch") else { return [] }
            for line in patch.components(separatedBy: "\n") {
                if let marker = ["*** Update File: ","*** Add File: ","*** Delete File: "].first(where: { line.hasPrefix($0) }) {
                    result.append(Edit(name: String(line.dropFirst(marker.count)), lines: []))
                } else if !line.hasPrefix("*** "), !result.isEmpty {
                    result[result.count - 1].lines.append(line)
                }
            }
        }
        return result.count <= 32 && result.reduce(0,{ $0 + $1.lines.count }) <= 5000 ? result : []
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            if prepared.isEmpty { Text(verbatim: source).textSelection(.enabled).font(AppTypography.detailMonospaced) }
            ForEach(prepared.indices, id: \.self) { index in
                let edit = prepared[index]
                Button {
                    if !collapsed.insert(index).inserted { collapsed.remove(index) }
                } label: {
                    HStack(spacing: 6) {
                        Image(systemName: collapsed.contains(index) ? "chevron.right" : "chevron.down")
                        Text(verbatim: (edit.name as NSString).lastPathComponent).lineLimit(1).truncationMode(.middle)
                        Spacer()
                        Text("+\(edit.lines.filter { $0.hasPrefix("+") }.count)").foregroundStyle(AppAppearance.success)
                        Text("−\(edit.lines.filter { $0.hasPrefix("-") }.count)").foregroundStyle(AppAppearance.danger)
                    }.font(AppTypography.detail).frame(minHeight: 44).contentShape(Rectangle())
                }.buttonStyle(.plain).accessibilityIdentifier("edited-file-\(index)")
                if !collapsed.contains(index) {
                    VStack(alignment: .leading, spacing: 0) {
                        ForEach(edit.lines.indices, id: \.self) { row in
                            let line = edit.lines[row]
                            Text(verbatim: line).font(AppTypography.detailMonospaced)
                                .padding(3).frame(maxWidth: .infinity, alignment: .leading)
                                .background(line.hasPrefix("+") ? Color.green.opacity(0.15) :
                                    line.hasPrefix("-") ? Color.red.opacity(0.15) : Color.clear)
                        }
                    }.textSelection(.enabled)
                }
            }
        }
        .task(id: source) {
            let raw = source
            let edits = await Task.detached(priority: .utility) { Self.parse(raw) }.value
            guard !Task.isCancelled else { return }
            prepared = edits
            collapsed = []
        }
    }
}

// A published file owns the same per-message disclosure as other tools.
// The view never resolves a path, reads a workspace or interprets HTML.
private struct FileChangeCard: View {
    static let addition = AppAppearance.color(0x116C36, 0x68DB91)
    static let border = AppAppearance.color(0xD6E0ED, 0x39495D)
    private static let header = AppAppearance.color(0xF3F7FC, 0x202C3C)
    let change: RemoteIMFileChange
    let tool: ConversationMessagePresentation.Tool
    @Binding var state: ConversationToolCardState
    let isCurrent: @MainActor () -> Bool

    // Keep the spoken action and its symbol together. The caller only presents
    // this action for a completed change, never for a rejected or failed tool.
    private var action: (label: String, symbol: String, tint: Color) {
        switch change.file.action {
        case .add: return ("新增", "plus", Self.addition)
        case .delete: return ("已删除", "minus", AppAppearance.danger)
        case .rename: return ("改名", "arrow.right", AppAppearance.color(0x7442BD, 0xC9A8FF))
        case .update: return ("修改", "pencil", AppAppearance.color(0x2164BC, 0x89BFFF))
        }
    }

    var body: some View {
        let file = change.file
        let name = file.path.split(separator: "/").last.map(String.init) ?? file.path
        let counts = change.succeeded && file.action == .update
        let label = change.succeeded ? action.label : tool.status
        let shape = RoundedRectangle(cornerRadius: 10, style: .continuous)
        VStack(alignment: .leading, spacing: 0) {
            Button {
                if isCurrent() { state.showsDetails.toggle() }
            } label: {
                HStack(spacing: 7) {
                    Image(systemName: "doc")
                        .font(AppTypography.symbol(size: 19, weight: .medium))
                        .overlay {
                            HStack(spacing: 1) {
                                Image(systemName: "chevron.left")
                                Image(systemName: "chevron.right")
                            }
                            .font(AppTypography.symbol(size: 7, weight: .bold)).offset(y: 2)
                        }
                        .foregroundStyle(AppAppearance.color(0x516A89, 0xADC5E2))
                    Text(verbatim: name).lineLimit(1).truncationMode(.middle)
                        .font(AppTypography.detail.weight(.semibold))
                    if change.succeeded {
                        Image(systemName: action.symbol)
                            .font(AppTypography.symbol(size: 13, weight: .bold))
                            .foregroundStyle(action.tint)
                            .frame(width: 21, height: 21)
                            .background(action.tint.opacity(0.12), in: RoundedRectangle(cornerRadius: 6))
                    } else {
                        Text(verbatim: label).foregroundStyle(AppAppearance.danger).fixedSize()
                    }
                    if counts {
                        Text(verbatim: "+\(file.additions)").foregroundStyle(Self.addition).fixedSize()
                        Text(verbatim: "−\(file.deletions)").foregroundStyle(AppAppearance.danger).fixedSize()
                    }
                    Spacer(minLength: 0)
                    ToolDisclosureIndicator(expanded: state.showsDetails, identifier: "file-chevron-" + tool.partID)
                        .scaleEffect(0.65)
                }
                .font(AppTypography.metadata.weight(.semibold).monospacedDigit())
                .padding(.horizontal, 10).frame(maxWidth: .infinity, minHeight: 46)
                .background(Self.header)
                .overlay(alignment: .bottom) {
                    if state.showsDetails { Self.border.frame(height: 0.5) }
                }
                .contentShape(Rectangle())
            }
            .buttonStyle(.plain).accessibilityIdentifier("studio-file-" + name)
            .accessibilityLabel(name + "，" + label + (counts ? "，+\(file.additions) −\(file.deletions)" : ""))
            .accessibilityValue(state.showsDetails ? "expanded" : "collapsed")
            if state.showsDetails {
                note((file.oldPath.map { $0 + " → " } ?? "") + file.path)
                if change.succeeded {
                    Self.border.frame(height: 0.5)
                    if let content = change.content {
                        if content.isEmpty {
                            note(file.action == .rename ? "内容未变" : "内容为空")
                        } else {
                            FileChangeSource(change: change)
                        }
                        if change.truncated { note("内容已截断") }
                    } else if let error = tool.fields[.input]?.error {
                        note(error)
                    } else {
                        ProgressView("正在读取详情").padding(10)
                    }
                }
            }
        }
        .background(AppAppearance.panel).clipShape(shape)
        .overlay { shape.strokeBorder(Self.border, lineWidth: 1).allowsHitTesting(false) }
    }

    private func note(_ text: String) -> some View {
        Text(verbatim: text).font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
            .fixedSize(horizontal: false, vertical: true).padding(.horizontal, 12).padding(.vertical, 7)
    }
}

private struct FileChangeSource: View {
    let change: RemoteIMFileChange
    @State private var rows: [RemoteIMFileChange.Line] = []
    @State private var page = 0
    @State private var viewport: CGFloat = 0
    // Bound the number of SwiftUI rows even for a very large archived file.
    private let size = 120

    var body: some View {
        let visible = rows.indices.dropFirst(page * size).prefix(size)
        // One width per page keeps the code aligned across hunk boundaries.
        let largest = visible.reduce(0) { max($0, rows[$1].oldNumber ?? 0, rows[$1].newNumber ?? 0) }
        let digits = String(repeating: "0", count: max(2, String(largest).count))
        VStack(alignment: .leading, spacing: 0) {
            ScrollView(.horizontal) {
                VStack(alignment: .leading, spacing: 0) {
                    ForEach(visible, id: \.self) { index in
                        line(rows[index], digits: digits)
                    }
                }
                .fixedSize(horizontal: true, vertical: true)
            }
            .onGeometryChange(for: CGFloat.self) { $0.size.width } action: { viewport = $0 }
            .accessibilityIdentifier("studio-file-source-" + change.file.path)
            if rows.count > size {
                HStack {
                    Button("上一页") { page -= 1 }.disabled(page == 0)
                    Text("\(page + 1) / \((rows.count + size - 1) / size)")
                    Button("下一页") { page += 1 }.disabled((page + 1) * size >= rows.count)
                }.font(AppTypography.metadata).padding(10)
            }
        }
        .task(id: change) {
            let result = try? await RemoteIMBackgroundWork.parse { change.lines() }
            if !Task.isCancelled, let result { page = 0; rows = result }
        }
    }

    private func column(_ number: Int?, digits: String) -> some View {
        Text(verbatim: digits).hidden()
            .overlay(alignment: .trailing) { Text(verbatim: number.map(String.init) ?? "") }
            .foregroundStyle(AppAppearance.secondary)
            .padding(.horizontal, 7).padding(.vertical, 2)
            .background(AppAppearance.color(0xF5F7FA, 0x222831))
            .overlay(alignment: .trailing) { FileChangeCard.border.frame(width: 0.5) }
    }

    private func line(_ row: RemoteIMFileChange.Line, digits: String) -> some View {
        let tint = row.kind == .addition ? FileChangeCard.addition :
            row.kind == .deletion ? AppAppearance.danger : Color.clear
        return HStack(spacing: 0) {
            if change.file.action == .update || change.file.action == .rename {
                column(row.oldNumber, digits: digits)
                column(row.newNumber, digits: digits)
            } else {
                column(row.number, digits: digits)
            }
            Text(verbatim: String(row.text))
                .foregroundStyle(row.kind == .header ? AppAppearance.secondary : RemoteIMStyle.textPrimary)
                .fixedSize().padding(.horizontal, 8)
        }
        .font(AppTypography.detailMonospaced)
        // Extend the tint through the gutter and the full scrollable width,
        // including the unused width of a short patch.
        .frame(minWidth: viewport, maxWidth: .infinity, alignment: .leading)
        .overlay(tint.opacity(0.11).allowsHitTesting(false))
    }
}
