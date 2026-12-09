// The existing IM menu/contact picker also hosts Creator source actions. Media
// preparation stays with its source; only ordinary accepted-user sends live here.
import MaiChatCore
import SwiftUI

enum ConversationForwardPayload {
    case text(String)
    case image(RemoteIMImageFile, String, Bool)
    case video(RemoteIMVideoFile, String, Bool)
    case file(RemoteIMFile, String, Bool)
    case voice(RemoteIMVoiceRecording)
}

struct ConversationMenuRequest: Identifiable {
    let id = UUID()  // popup lifecycle only, never an SDK/Core source identity
    let value: ConversationMessagePresentation
    let actions: ConversationMessageActions
    let frame: CGRect
}

private struct ConversationMenuPresenterKey: EnvironmentKey {
    static let defaultValue: (@MainActor (ConversationMenuRequest) -> Void)? = nil
}
extension EnvironmentValues {
    var presentConversationMenu: (@MainActor (ConversationMenuRequest) -> Void)? {
        get { self[ConversationMenuPresenterKey.self] }
        set { self[ConversationMenuPresenterKey.self] = newValue }
    }
}

struct ConversationMessageMenuHost: ViewModifier {
    @EnvironmentObject private var appState: RemoteIMAppState
    @State private var request: ConversationMenuRequest?
    @State private var preparing: ConversationMenuRequest?
    @State private var forward: Forward?
    @State private var error: String?
    private struct Forward: Identifiable {
        let request: ConversationMenuRequest
        let payload: ConversationForwardPayload
        let accountIdentity: String
        var id: UUID { request.id }
    }

    func body(content: Content) -> some View {
        content
            .coordinateSpace(name: RemoteIMImagePreviewLayout.coordinateSpaceName)
            .environment(\.presentConversationMenu, { next in
                guard next.actions.isCurrent() else { return }
                request = next
            })
            .overlay {
                if let request {
                    MessageActionDialog(sourceFrame: request.frame,
                        dismiss: { self.request = nil },
                        reply: request.actions.reply.map { callback in guarded(request) { callback() } },
                        selectCopy: request.actions.select.map { callback in guarded(request) { callback() } },
                        forward: request.actions.prepareForward == nil ? nil : { beginForward(request) },
                        copyAll: request.actions.copyAll.map { callback in guarded(request) { callback() } },
                        canReport: false, report: nil,
                        copyRaw: request.actions.copyRaw.map { callback in guarded(request) { callback() } })
                    .zIndex(60)
                }
                if let preparing {
                    ZStack {
                        Color.clear.contentShape(Rectangle()).onTapGesture { self.preparing = nil }
                        ProgressView("正在准备原消息…").padding(20)
                            .background(AppAppearance.panel, in: RoundedRectangle(cornerRadius: 12))
                    }.zIndex(61).accessibilityAction(.escape) { self.preparing = nil }
                        .task(id: preparing.id) {
                            while !Task.isCancelled {
                                guard preparing.actions.isCurrent() else { self.preparing = nil; return }
                                try? await Task.sleep(for: .milliseconds(100))
                            }
                        }
                }
                if let forward {
                    ForwardMessageDialog(previewText: forward.request.value.text,
                        contacts: appState.chatState.contacts.filter { appState.acceptedFriendIMIDs.contains($0.userID) },
                        accountIDForIM: { appState.maiChatAccountId(forIMUserID: $0) },
                        cancel: { self.forward = nil }, forward: { target in
                            self.forward = nil
                            guard forward.request.actions.isCurrent(), forward.accountIdentity == appState.remoteDiagnosticsIdentity,
                                  appState.acceptedFriendIMIDs.contains(target.userID), appState.connectionState == .connected else { return }
                            Task { @MainActor in
                                guard forward.request.actions.isCurrent(), forward.accountIdentity == appState.remoteDiagnosticsIdentity,
                                      appState.acceptedFriendIMIDs.contains(target.userID) else { return }
                                await deliver(forward.payload, to: target.userID)
                            }
                        }).zIndex(62)
                        .task(id: forward.id) {
                            while !Task.isCancelled {
                                // A retained picker must close on owner/account changes;
                                // its immutable action lease must never become live again.
                                guard forward.request.actions.isCurrent(),
                                      forward.accountIdentity == appState.remoteDiagnosticsIdentity else {
                                    self.forward = nil
                                    return
                                }
                                try? await Task.sleep(for: .milliseconds(100))
                            }
                        }
                }
            }
            .task(id: request?.id) {
                guard let request else { return }
                while !Task.isCancelled {
                    guard request.actions.isCurrent() else { self.request = nil; return }
                    try? await Task.sleep(for: .milliseconds(100))
                }
            }
            .alert("无法转发", isPresented: Binding(get: { error != nil }, set: { if !$0 { error = nil } })) {
                Button("知道了", role: .cancel) { error = nil }
            } message: { Text(error ?? "") }
    }

    private func guarded(_ request: ConversationMenuRequest, _ callback: @escaping () -> Void) -> () -> Void {
        {
            self.request = nil
            if request.actions.isCurrent() { callback() }
        }
    }
    private func beginForward(_ request: ConversationMenuRequest) {
        self.request = nil
        guard request.actions.isCurrent(), let prepare = request.actions.prepareForward else { return }
        let identity = appState.remoteDiagnosticsIdentity
        preparing = request
        prepare { payload, failure in
            guard preparing?.id == request.id else { return }
            preparing = nil
            guard request.actions.isCurrent(), identity == appState.remoteDiagnosticsIdentity else { return }
            if let failure { error = failure; return }
            guard let payload else { error = "原消息没有可转发的内容"; return }
            forward = Forward(request: request, payload: payload, accountIdentity: identity)
        }
    }
    private func deliver(_ payload: ConversationForwardPayload, to peer: String) async {
        switch payload {
        case .text(let text): _ = await appState.sendText(text, to: peer)
        case .image(let image, let caption, let above):
            _ = await appState.sendImageFile(image, to: peer, caption: caption.isEmpty ? nil : caption, captionAbove: above)
        case .video(let video, let caption, let above):
            _ = await appState.sendVideoFile(video, to: peer, caption: caption.isEmpty ? nil : caption, captionAbove: above)
        case .file(let file, let caption, let above):
            _ = await appState.sendFile(file, to: peer, caption: caption.isEmpty ? nil : caption, captionAbove: above)
        case .voice(let voice): _ = await appState.sendVoiceRecording(voice, to: peer)
        }
    }
}
