// 文件作用：把 IM 的 RemoteIMMessage 列表映射成 Skia MessageUI 的 Row 字典数组。
// IM 消息列表与创作中心都产出 ConversationMessagePresentation，最终共用同一套 Skia 绘制。
import Foundation
import MaiChatCore

enum RemoteIMSkiaRows {
    static func rows(from messages: [RemoteIMMessage]) -> [[AnyHashable: Any]] {
        var result: [[AnyHashable: Any]] = []
        for item in RemoteIMToolTimelineProjection.items(messages) {
            let showsDivider = !result.isEmpty
            switch item {
            case .message(let message):
                result.append(SkiaMessageRowAdapter.row(from: presentation(for: message), showDivider: showsDivider))
            case .toolGroup(let group):
                result.append([
                    "id": "tool-group-" + group.id.uuidString,
                    "kind": "toolGroup",
                    "text": group.summary,
                    "showDivider": showsDivider,
                ])
            }
        }
        return result
    }

    static func presentation(for message: RemoteIMMessage) -> ConversationMessagePresentation {
        var value = ConversationMessagePresentation(
            id: message.id.uuidString,
            messageID: message.remoteID ?? message.id.uuidString,
            outgoing: message.direction == .outgoing,
            text: message.text,
            originalText: RemoteIMMessageCopyPolicy.selectionText(for: message),
            timestamp: RemoteIMTimestampTextPolicy.displayText(for: message.createdAt),
            deliveryFailed: message.status == .failed)
        if let card = message.toolCard {
            let phase = card.phase.lowercased()
            let status = card.failed ? "失败" : card.running ? "运行中" : phase == "pending" ? "等待授权"
                : ["cancelled", "canceled", "interrupted"].contains(phase) ? "已中止"
                : card.completed ? "已完成" : "状态未知"
            value.content = .tool(.init(
                partID: card.cardKey,
                name: card.toolName,
                status: status,
                running: card.running,
                failed: card.failed,
                pending: phase == "pending",
                completed: card.completed,
                incomplete: card.incomplete,
                truncated: card.outputTruncated,
                metadata: card.displayFields.metadata,
                fields: [
                    .input: .init(text: card.displayFields.parameters),
                    .workingDirectory: .init(text: card.displayFields.workingDirectory ?? "未提供"),
                    .output: .init(text: ""),
                    .error: .init(text: card.displayFields.error),
                ]))
        }
        return value
    }
}
