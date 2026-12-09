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

    var body: some View {
        let names = row.payload.files.map { ($0.path as NSString).lastPathComponent }
        let body = ([row.payload.text] + names.map { "[附件] " + $0 }).filter { !$0.isEmpty }.joined(separator: "\n")
        ConversationMessageView(value: .init(id: row.entry.requestID, messageID: row.entry.requestID,
            outgoing: true, text: body, originalText: row.payload.text,
            deliveryFailed: row.entry.state == .failed), actions: deliveryActions, toolState: $toolState)
            .accessibilityElement(children: .contain)
            .accessibilityIdentifier("outgoing-message-" + row.entry.requestID)
    }
}
