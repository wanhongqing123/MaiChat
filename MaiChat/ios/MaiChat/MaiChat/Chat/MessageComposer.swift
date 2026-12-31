// 共用消息输入栏。录音、文本和附件入口由同一界面管理，提交由会话宿主负责。
import AVFoundation
import OSLog
import MaiChatCore
import SwiftUI
import UIKit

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

/// 所有会话共用输入、语音、引用、编辑菜单与附件入口。调用方持有会话草稿，
/// 提交时只走原来的 IM、工作站或创作中心队列。录音与转写共用同一套取消边界。
struct MessageComposer: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Binding var text: String
    let draftPrompt: RemoteIMDraftState.Prompt
    @Binding var isVoiceMode: Bool
    @Binding var isAttachmentPanelPresented: Bool
    @Binding var composerFocusRequestGeneration: Int
    let transcriptionPresentation: VoiceTranscriptionPresentation
    let peerUserID: String
    let currentOwner: () -> String
    let editorID: String
    let placeholder: String
    let canRecordVoice: Bool
    let sendsAudio: Bool
    let allowsEmptySubmit: Bool
    let commandSuggestions: [RemoteIMSlashCommand]
    let keyboardVisibleHeight: CGFloat
    let quote: String?
    let cancelQuote: () -> Void
    let submitDraft: () -> Void
    let sendRecording: (RemoteIMVoiceRecording, String) async -> Void
    let sendTranscript: (String) async -> Void
    let typing: (Bool) -> Void
    let registerTextView: (UITextView?) -> Void
    let canOpenAttachmentPanel: Bool
    let attachmentPanel: ComposerAttachmentPanel
    @State private var voiceOwner = ""
    @State private var finishing = false
    @State private var recordingStart: Task<Void, Never>?
    @StateObject private var voiceRecorder = VoiceMessageRecorder()
    @StateObject private var realtimeSpeechRecognizer = RealtimeSpeechRecognizer()
    @State private var holdID: UUID?
    @State private var conversion: Task<Void, Never>?
    @Environment(\.scenePhase) private var scenePhase
    @State private var isPressingVoice = false
    @State private var isCancellingVoice = false
    @State private var realtimeStartTask: Task<Void, Never>?
    @State private var speechInput: HoldSpeechInput?
    @State private var speechFinish: Task<Void, Never>?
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
                        text = command.command
                    }
                }

                quoteBar

                // A slow final result must never hold the full-screen gesture UI.
                if (finishing && !sendsAudio) || conversion != nil {
                    HStack {
                        ProgressView().controlSize(.small)
                        Text("正在转文字…").font(AppTypography.metadata)
                        Spacer()
                        Button("取消", action: cancelVoiceLongPress)
                    }
                    .accessibilityIdentifier("voice-transcription-pending")
                }
                composerInputRow
            }
            .padding(.horizontal, 16)
            .padding(.top, 12)
            .padding(.bottom, 10)

            if isAttachmentPanelPresented {
                Divider().background(RemoteIMStyle.border)
                attachmentPanel
                    .transition(.move(edge: .bottom).combined(with: .opacity))
            }
        }
        .animation(.easeOut(duration: 0.18), value: isAttachmentPanelPresented)
        .onChange(of: isVoiceMode) { _ in cancelVoiceLongPress() }
        .onAppear { [transcriptionPresentation] in
            transcriptionPresentation.onCancel = cancelVoiceLongPress
            transcriptionPresentation.onEdit = {
                handleVoicePressEnded(translation: .zero, sendsVoiceDirectly: false, explicitTarget: .edit)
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
        .onChange(of: peerUserID) { _ in
            composerEditMenuState = nil
            cancelVoiceLongPress()
        }
        .onChange(of: sendsAudio) { _ in cancelVoiceLongPress() }
        .onChange(of: appState.remoteDiagnosticsIdentity) { _ in
            // 账号更替连同等待中的凭据请求一起退出；迟到的识别结果不能写入新账号。
            cancelVoiceLongPress()
        }
        .onDisappear {
            composerEditMenuState = nil
            realtimeSpeechRecognizer.onLiveTextUpdate = nil
            realtimeSpeechRecognizer.onFailure = nil
            transcriptionPresentation.onCancel = nil
            transcriptionPresentation.onEdit = nil
            cancelVoiceLongPress()
        }
    }

    @ViewBuilder
    private var quoteBar: some View {
        if let quote {
            HStack(spacing: 8) {
                Capsule()
                    .fill(AppAppearance.accent)
                    .frame(width: 3, height: 26)
                Text(quote)
                    .font(AppTypography.metadata)
                    .foregroundStyle(AppAppearance.secondary)
                    .lineLimit(1)
                Spacer(minLength: 4)
                Button {
                    cancelQuote()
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

    private var composerInputRow: some View {
        HStack(alignment: .bottom, spacing: 8) {
            voiceModeButton.disabled(!canRecordVoice && !isVoiceMode)
            if isVoiceMode {
                PressToTalkButton(
                    isPressing: isPressingVoice,
                    isCancelling: isCancellingVoice,
                    isEnabled: canRecordVoice,
                    idleTitle: sendsAudio ? "按住 发语音" : "按住 转文字",
                    onChanged: { drag in
                        handleVoicePressChanged(translation: drag.translation,
                            showsTranscriptionHighlight: !sendsAudio, location: drag.location, eventTime: drag.time)
                    },
                    onEnded: { drag in
                        handleVoicePressEnded(translation: drag.translation,
                            sendsVoiceDirectly: sendsAudio, location: drag.location)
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
        .accessibilityLabel(isVoiceMode ? "切换到键盘" : (sendsAudio ? "切换到语音" : "切换到按住转文字"))
    }

    private var attachmentButton: some View {
        Button {
            composerEditMenuState = nil
            if isAttachmentPanelPresented {
                isAttachmentPanelPresented = false
            } else {
                composerEditingController.textView?.resignFirstResponder()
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
                text: $text,
                onSubmit: submitDraft,
                focusRequestGeneration: composerFocusRequestGeneration,
                editingController: composerEditingController,
                onEditMenuRequested: updateComposerEditMenu,
                onEditMenuDismissed: dismissComposerEditMenu,
                onTypingActivityChanged: typing,
                voiceTranscriptionEnabled: canRecordVoice,
                onVoiceLongPressChanged: { translation, location in
                    handleVoicePressChanged(
                        translation: translation,
                        showsTranscriptionHighlight: true,
                        location: location
                    )
                },
                onVoiceLongPressEnded: { translation, location in
                    handleVoicePressEnded(translation: translation, sendsVoiceDirectly: false, location: location)
                },
                onVoiceLongPressCancelled: cancelVoiceLongPress,
                allowsEmptySubmit: allowsEmptySubmit,
                registerTextView: registerTextView,
                accessibilityIdentifier: editorID,
                accessibilityLabel: "消息输入框，可按住转文字"
        )
        // 提示只覆盖输入框，不参与测高；空框与底导航共用44pt控制高度。
        .overlay(alignment: .topLeading) {
            InputPrompt(state: draftPrompt, title: textComposerPrompt,
                        color: textComposerPromptColor, emphasized: isPressingVoice)
        }
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(AppAppearance.panel,
                    in: RoundedRectangle(cornerRadius: 14, style: .continuous))
        .overlay(
            // Keep the editor outline independent of draft, IME and network
            // state. The native return key reflects whether text is present.
            RoundedRectangle(cornerRadius: 14, style: .continuous)
                .stroke(AppAppearance.controlBorder, lineWidth: 1)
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

    // The first and last character only change this overlay. Keep the
    // editor, attachment panel and surrounding conversation out of it.
    private struct InputPrompt: View {
        @ObservedObject var state: RemoteIMDraftState.Prompt
        let title: String
        let color: Color
        let emphasized: Bool

        var body: some View {
            if state.visible {
                Text(title)
                    .font(ChatTypography.body.weight(emphasized ? .semibold : .regular))
                    .foregroundStyle(color)
                    .padding(13)
                    .allowsHitTesting(false)
                    .accessibilityHidden(true)
            }
        }
    }

    private var textComposerPrompt: String {
        if isCancellingVoice { return "松开取消" }
        if transcriptionPresentation.target == .edit { return "松开编辑" }
        if isPressingVoice { return "松手发送" }
        return placeholder
    }

    private var textComposerPromptColor: Color {
        if isCancellingVoice { return AppAppearance.danger }
        return isPressingVoice ? AppAppearance.accent : AppAppearance.secondary
    }

    private func handleVoicePressChanged(
        translation: CGSize,
        showsTranscriptionHighlight: Bool,
        location: CGPoint? = nil,
        eventTime: Date? = nil
    ) {
        guard canRecordVoice, conversion == nil, !finishing else { return }
        // Give both recording and hold-to-transcribe gestures the same
        // priority as edits. Never defer the actual gesture or its result.
        ComposerInteraction.note()
        if !isPressingVoice {
            isPressingVoice = true
            let id = UUID()
            holdID = id
            voiceOwner = currentOwner()
            if showsTranscriptionHighlight {
                transcriptionPresentation.prepareForNewSession(
                    account: appState.remoteDiagnosticsAccountTag,
                    peer: peerUserID,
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
                let input: HoldSpeechInput?
                #if DEBUG && targetEnvironment(simulator)
                input = StudioContactUITest.enabled ? nil : HoldSpeechInput()
                #else
                input = HoldSpeechInput()
                #endif
                speechInput = input
                let fields = transcriptionPresentation.diagnosticFields
                realtimeStartTask = Task { @MainActor in
                    guard holdID == id, isPressingVoice, !Task.isCancelled else { return }
                    await startRealtimeTranscription(id: id, input: input, diagnosticFields: fields)
                }
            } else {
                let levels = VoiceLevels(eventTime: eventTime)
                ConversationVoicePlayback.shared.stop()
                transcriptionPresentation.reset()
                transcriptionPresentation.recordingLevels = levels
                transcriptionPresentation.target = .send
                recordingStart = Task {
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

    /// 录音与实时听写共用一次按住手势，松开时只允许投递给按下时的会话。
    /// 松手先同步确定目标并收起浮层。网络收尾不参与手势，迟到的结果仍受会话和手势标识约束。
    private func handleVoicePressEnded(
        translation: CGSize,
        sendsVoiceDirectly: Bool,
        location: CGPoint? = nil,
        explicitTarget: VoiceTranscriptionTarget? = nil
    ) {
        guard isPressingVoice, let id = holdID else { return }
        ComposerInteraction.note()
        let target = explicitTarget ?? (sendsVoiceDirectly
            ? recordingTarget(translation, location)
            : transcriptionTarget(for: translation, location: location))
        let diagnosticFields = transcriptionPresentation.diagnosticFields
        let releasedAt = ProcessInfo.processInfo.systemUptime
        if !sendsVoiceDirectly { transcriptionPresentation.markRelease() }
        transcriptionPresentation.reset()
        isPressingVoice = false
        isCancellingVoice = false
        guard target != .cancel, voiceOwner == currentOwner() else {
            cancelVoiceLongPress()
            return
        }
        // Seal the microphone on the release callback, even while the SDK
        // is waiting for credentials. Only one route may deliver this hold.
        let input = speechInput
        let snapshot = input?.end(streaming: realtimeSpeechRecognizer.isRecognizing) ?? false
        speechInput = nil
        if snapshot {
            realtimeStartTask?.cancel()
            realtimeSpeechRecognizer.cancel()
        }
        realtimeStartTask = nil
        if let input, input.source.durationSeconds == 0 {
            cancelVoiceLongPress()
            AppDiagnosticLog.shared.record(level: .info, category: "asr", event: "released-before-first-frame")
            appState.showTransientError("按住时间太短，请按住说完后再松手")
            return
        }
        finishing = true
        speechFinish = Task { @MainActor in
            guard holdID == id else { return }
            guard voiceOwner == currentOwner() else { cancelVoiceLongPress(); return }
            await finishVoicePress(id: id, sendsVoiceDirectly: sendsVoiceDirectly, target: target,
                                   diagnosticFields: diagnosticFields, releasedAt: releasedAt,
                                   input: input, snapshot: snapshot)
        }
    }

    private func finishVoicePress(id: UUID, sendsVoiceDirectly: Bool, target: VoiceTranscriptionTarget,
                                  diagnosticFields: [String: String], releasedAt: TimeInterval,
                                  input: HoldSpeechInput?, snapshot: Bool) async {
        defer {
            if holdID == id || holdID == nil {
                finishing = false
                speechFinish = nil
            }
        }

        // 直接语音与转写是两条独立链路；直接语音取消不能触发文本发送。
        if sendsVoiceDirectly {
            guard canRecordVoice, voiceRecorder.isRecording else {
                cancelVoiceLongPress()
                return
            }
            guard let recording = await voiceRecorder.stop() else {
                if holdID == id { cancelVoiceLongPress() }
                return
            }
            guard holdID == id, voiceOwner == currentOwner() else {
                voiceRecorder.discard(recording.fileURL)
                if holdID == id { cancelVoiceLongPress() }
                return
            }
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
                        guard holdID == id, voiceOwner == currentOwner(), !Task.isCancelled else { return }
                        guard !text.isEmpty else {
                            appState.showTransientError("没有识别到文字，未发送")
                            return
                        }
                        conversion = nil
                        setVoiceMode(false)
                        self.text += (self.text.isEmpty ? "" : " ") + text
                        composerFocusRequestGeneration &+= 1
                    } catch {
                        guard holdID == id, voiceOwner == currentOwner(), !Task.isCancelled else { return }
                        appState.showTransientError("语音转文字失败，未发送：" + error.localizedDescription)
                    }
                }
            } else {
                holdID = nil
                await sendRecording(recording, voiceOwner)
            }
            return
        }

        // Switching to dictation while typing must preserve the existing
        // draft. Append the transcript for review instead of sending it alone.
        let shouldEdit = target == .edit || !self.text.isEmpty
        AppDiagnosticLog.shared.record(
            level: .info,
            category: "asr",
            event: "gesture-ended",
            fields: ["action": shouldEdit ? "edit" : "send"].merging(diagnosticFields) { _, context in context }
        )
        do {
            let result: String
            if let input {
                AppDiagnosticLog.shared.record(level: .info, category: "asr", event: "hold-audio-sealed",
                    fields: ["mode": snapshot ? "recorded" : "stream",
                             "duration_ms": String(Int(input.source.durationSeconds * 1000))])
                if snapshot {
                    let pcm = try await RemoteIMBackgroundWork.file { input.source.sealedPCM }
                    guard holdID == id, voiceOwner == currentOwner(), !Task.isCancelled else { return }
                    result = try await realtimeSpeechRecognizer.transcribePCM(pcm, provider: input.provider,
                        sentenceCredentialProvider: { try await appState.asrCredential(sentence: true) },
                        tencentCredentialProvider: { try await appState.asrCredential() },
                        aliyunCredentialProvider: { try await appState.aliyunASRCredential() })
                } else {
                    result = try await realtimeSpeechRecognizer.finishStream(input.source)
                }
            } else {
                result = try await realtimeSpeechRecognizer.stop()
            }
            let text = result.trimmingCharacters(in: .whitespacesAndNewlines)
            guard holdID == id else { return }
            guard voiceOwner == currentOwner() else { cancelVoiceLongPress(); return }
            guard !text.isEmpty else {
                AppDiagnosticLog.shared.record(level: .info, category: "asr",
                    event: "transcription-empty", fields: diagnosticFields)
                appState.showTransientError("没有识别到文字，未发送")
                return
            }
            guard holdID == id, voiceOwner == currentOwner() else { return }
            // Release the progress control before handing the message off
            // to the transport. A new gesture must not cancel a sent message.
            let edit = shouldEdit || !self.text.isEmpty
            finishing = false
            speechFinish = nil
            holdID = nil
            if edit {
                setVoiceMode(false)
                self.text += (self.text.isEmpty ? "" : " ") + text
                composerFocusRequestGeneration &+= 1
            } else {
                await sendTranscript(text)
            }
            AppDiagnosticLog.shared.record(
                level: .info,
                category: "asr",
                event: "transcription-applied",
                fields: [
                    "duration_ms": String(Int((ProcessInfo.processInfo.systemUptime - releasedAt) * 1000)),
                    "action": edit ? "edit" : "send",
                    "characters": String(text.count),
                ].merging(diagnosticFields) { _, context in context }
            )
        } catch is CancellationError {
            if holdID == id { transcriptionPresentation.reset() }
        } catch {
            guard holdID == id else { return }
            transcriptionPresentation.reset()
            AppDiagnosticLog.shared.record(level: .warning, category: "asr",
                event: "transcription-apply-failed",
                fields: ["code": String((error as NSError).code)]
                    .merging(diagnosticFields) { _, context in context })
            appState.errorMessage = "语音转文字失败，未发送：\(error.localizedDescription)"
        }
    }

    private func cancelVoiceLongPress() {
        if holdID != nil { ComposerInteraction.note() }
        holdID = nil
        finishing = false
        speechInput?.end(streaming: false)
        speechInput = nil
        speechFinish?.cancel()
        speechFinish = nil
        conversion?.cancel(); conversion = nil
        recordingStart?.cancel(); recordingStart = nil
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

    private func startRealtimeTranscription(id: UUID, input: HoldSpeechInput?,
                                            diagnosticFields: [String: String]) async {
        do {
            try await input?.start { message in
                guard holdID == id, isPressingVoice else { return }
                cancelVoiceLongPress()
                appState.showTransientError(message)
            }
        } catch {
            guard holdID == id, isPressingVoice, !Task.isCancelled else { return }
            cancelVoiceLongPress()
            appState.showTransientError(error.localizedDescription)
            return
        }
        guard holdID == id, isPressingVoice, !Task.isCancelled else { return }
        AppDiagnosticLog.shared.record(level: .info, category: "asr", event: "local-capture-ready")
        do {
            try await realtimeSpeechRecognizer.start(
                diagnosticFields: diagnosticFields, provider: input?.provider ?? .selected(),
                recording: input?.source,
                tencentCredentialProvider: { try await appState.asrCredential() },
                aliyunCredentialProvider: { try await appState.aliyunASRCredential() }
            )
        } catch {
            // A slow or unavailable live service must not close the local
            // microphone. On release use the recorded-speech route instead.
            guard holdID == id, isPressingVoice, !Task.isCancelled else { return }
            AppDiagnosticLog.shared.record(level: .warning, category: "asr",
                event: "live-start-unavailable", fields: ["code": String((error as NSError).code)])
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
        if !isEnabled { return "暂时无法录音" }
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

struct VoiceActionFramesKey: PreferenceKey {
    static let defaultValue: [VoiceTranscriptionTarget: CGRect] = [:]
    static func reduce(
        value: inout [VoiceTranscriptionTarget: CGRect], nextValue: () -> [VoiceTranscriptionTarget: CGRect]
    ) { value.merge(nextValue()) { _, new in new }
    }
}

@MainActor
final class VoiceTranscriptionOverlayState: ObservableObject {
    static let shared = VoiceTranscriptionOverlayState()
    @Published private(set) var activePresentation: VoiceTranscriptionPresentation?

    func show(_ presentation: VoiceTranscriptionPresentation) {
        guard activePresentation !== presentation else { return }
        activePresentation = presentation
    }

    func hide(_ presentation: VoiceTranscriptionPresentation) {
        guard activePresentation === presentation else { return }
        activePresentation = nil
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
    private var overlayStart: TimeInterval?
    private var overlayRelease: TimeInterval?

    // Time only the overlay lifecycle. Never record audio or transcript content.
    func markRelease() { overlayRelease = CACurrentMediaTime() }

    func markOverlay(visible: Bool) {
        guard let start = visible ? overlayStart : overlayRelease else { return }
        let ms = Int((CACurrentMediaTime() - start) * 1000)
        AppDiagnosticLog.shared.record(level: .info, category: "asr",
            event: visible ? "overlay-shown" : "overlay-hidden", fields: ["duration_ms": String(ms)])
        if visible { overlayStart = nil } else { overlayRelease = nil }
    }

    var onCancel: (() -> Void)?
    var onEdit: (() -> Void)?
    var actionFrames: [VoiceTranscriptionTarget: CGRect] = [:]
    private(set) var diagnosticFields: [String: String] = [:]

    /// 在按下输入框时记录手指起点；悬浮层只读取一次，不回写底层页面布局。
    func prepareForNewSession(account: String, peer: String, gestureOrigin: CGPoint? = nil) {
        VoiceTranscriptionOverlayState.shared.hide(self)
        overlayStart = CACurrentMediaTime()
        overlayRelease = nil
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
        ComposerInteraction.note()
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
    // Measure UI entry and recorder readiness independently. No recording,
    // speech, user or conversation identifiers belong in the timing log.
    private let logger = Logger(subsystem: "life.ichat.maiim", category: "voice")
    private let began = CACurrentMediaTime()
    init(eventTime: Date?) {
        // SwiftUI wraps the touch uptime in a Date on iOS. Do not subtract
        // wall-clock time, or log a bogus latency for a different clock base.
        if let eventTime, (0...60).contains(began - eventTime.timeIntervalSinceReferenceDate) {
            let delay = Int((began - eventTime.timeIntervalSinceReferenceDate) * 1000)
            logger.notice("hold_begin event_delay_ms=\(delay)")
        } else {
            logger.notice("hold_begin")
        }
    }
    func appeared() {
        logger.notice("hold_overlay_appear ms=\(Int((CACurrentMediaTime() - self.began) * 1000))")
    }
    func ready() {
        logger.notice("hold_recorder_ready ms=\(Int((CACurrentMediaTime() - self.began) * 1000))")
    }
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
                    .onAppear { levels.appeared() }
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
                .onAppear { presentation.markOverlay(visible: true) }
                .onDisappear { presentation.markOverlay(visible: false) }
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

private struct AudioRecorderReference: @unchecked Sendable {
    let value: AVAudioRecorder
    let url: URL?
}

// IM, Studio and remote Codex use the same 16 kHz mono AAC recording.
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
            levels.ready()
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

enum VoiceRecorderError: LocalizedError {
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
