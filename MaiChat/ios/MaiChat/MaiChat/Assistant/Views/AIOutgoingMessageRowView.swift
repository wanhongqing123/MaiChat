// 文件作用：在正常对话消息区展示已经本地保存的待发送消息及真实队列状态。
import MaiChatCore
import SwiftUI

// Pending delivery is a source state, not a second sender renderer. Queue
// receipts retain their actual request ID; no SDK/Core message is fabricated.
struct AIOutgoingMessageRowView: View {
    let row: AIOutgoingMessageRow
    let retry: () -> Void
    var isCurrent: @MainActor () -> Bool = { true }
    @State private var toolState = ConversationToolCardState()

    var body: some View {
        let names = row.payload.files.map { ($0.path as NSString).lastPathComponent }
        let body = ([row.payload.text] + names.map { "[附件] " + $0 }).filter { !$0.isEmpty }.joined(separator: "\n")
        VStack(alignment: .trailing, spacing: 6) {
            ConversationMessageView(value: .init(id: row.entry.requestID, messageID: row.entry.requestID,
                outgoing: true, text: body, originalText: row.payload.text),
                actions: .init(bindingID: row.entry.requestID, isCurrent: isCurrent), toolState: $toolState)
            if row.entry.state != .accepted {
                HStack(spacing: 8) {
                    Text(row.status).foregroundStyle(AppAppearance.secondary)
                        .accessibilityIdentifier("outgoing-status-" + row.entry.requestID)
                    if row.allowsRetry {
                        Button("重试确认") { if isCurrent() { retry() } }
                            .accessibilityIdentifier("outgoing-retry-" + row.entry.requestID)
                    }
                }.font(AppTypography.metadata)
                    .padding(.horizontal, MessageBubbleMetrics.textHorizontalInset)
            }
        }.accessibilityElement(children: .contain)
            .accessibilityIdentifier("outgoing-message-" + row.entry.requestID)
    }
}
