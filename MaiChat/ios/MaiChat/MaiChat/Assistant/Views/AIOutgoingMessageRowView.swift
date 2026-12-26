// 文件作用：在正常对话消息区展示已经本地保存的待发送消息及真实队列状态。
import MaiChatCore
import SwiftUI

// Pending delivery is a source state, not a second sender renderer. Queue
// receipts retain their actual request ID; no SDK/Core message is fabricated.
struct AIOutgoingMessageRowView: View {
    let row: AIOutgoingMessageRow
    let retry: () -> Void
    var isCurrent: @MainActor () -> Bool = { true }
    var previewImage: ((AIImagePreview) -> Void)?
    var previewVideo: ((String) -> Void)?
    @State private var toolState = ConversationToolCardState()

    private var deliveryActions: ConversationMessageActions {
        var actions = ConversationMessageActions(bindingID: row.entry.requestID, isCurrent: isCurrent)
        // Ordinary delivery uses the same unlabelled bubble as IM. Only an
        // actionable exception adds a notice; queue/receipt state stays intact.
        if row.entry.state == .unknown || row.entry.state == .failed {
            actions.notice = row.status
            if row.allowsRetry {
                if row.entry.state == .failed { actions.retry = retry }
                else {
                    actions.additional.append(.init(id: "outgoing-retry-" + row.entry.requestID,
                        title: "重试确认", symbol: "arrow.clockwise", action: { if isCurrent() { retry() } }))
                }
            }
        }
        return actions
    }

    // The local file is ready as soon as the durable queue accepts it. Keep
    // upload/retry state on one fragment even for a multi-attachment send.
    private func media(_ file: AIOutgoingMessagePayload.File, index: Int) -> some View {
        let id = row.entry.requestID + "-attachment-" + String(index)
        let path = row.localURLs[file.path]?.path
        let kind: ConversationMessagePresentation.Media.Kind = file.isImage ? .image :
            file.mimeType.hasPrefix("video/") ? .video : file.mimeType.hasPrefix("audio/") ? .audio : .file
        let media = ConversationMessagePresentation.Media(kind: kind, state: path == nil ? .failed : .ready,
            path: path ?? "", name: (file.path as NSString).lastPathComponent, mimeType: file.mimeType,
            error: path == nil ? "附件文件已丢失" : nil)
        var actions = index == 0 && row.payload.text.isEmpty ? deliveryActions :
            ConversationMessageActions(bindingID: row.entry.requestID, isCurrent: isCurrent)
        if let path {
            actions.previewImage = { size, source, thumbnail, id in
                previewImage?(AIImagePreview(filePath: path, imageSize: size, sourceFrame: source?.frame,
                                             sourceID: id, thumbnail: thumbnail))
            }
            actions.previewVideo = { previewVideo?(path) }
        }
        // Match the final fragment's time layout before the owner echoes it.
        let time = index == row.payload.files.count - 1
            ? RemoteIMTimestampTextPolicy.displayText(for: row.entry.createdAt) : nil
        return ConversationMessageView(value: .init(id: id, messageID: row.entry.requestID,
            outgoing: true, timestamp: time, content: .media(media)), actions: actions, toolState: $toolState)
    }

    var body: some View {
        VStack(alignment: .trailing, spacing: 14) {
            if !row.payload.text.isEmpty || row.payload.files.isEmpty {
                ConversationMessageView(value: .init(id: row.entry.requestID, messageID: row.entry.requestID,
                    outgoing: true, text: row.payload.text, originalText: row.payload.text,
                    deliveryFailed: row.entry.state == .failed), actions: deliveryActions, toolState: $toolState)
            }
            ForEach(row.payload.files.indices, id: \.self) { index in
                media(row.payload.files[index], index: index)
            }
        }
        .accessibilityElement(children: .contain)
        .accessibilityIdentifier("outgoing-message-" + row.entry.requestID)
    }
}
