// 文件作用：把 MaiChatCore 的 ConversationMessagePresentation 映射成 Skia MessageUI 的 Row 字典。
// IM、创作中心本地、创作中心远端都产出同一个 presentation，因此三处共用这份适配。
import Foundation
import MaiChatCore

enum SkiaMessageRowAdapter {
    static func row(from value: ConversationMessagePresentation, showDivider: Bool = true) -> [AnyHashable: Any] {
        var row: [AnyHashable: Any] = [
            "id": value.id,
            "side": value.outgoing ? "outgoing" : "incoming",
            "showDivider": showDivider,
            "deliveryFailed": value.deliveryFailed,
        ]
        if let timestamp = value.timestamp, !timestamp.isEmpty { row["timestamp"] = timestamp }
        switch value.content {
        case .text:
            row["kind"] = "text"
            row["text"] = value.text
        case .tool(let tool):
            row["kind"] = "tool"
            row["toolTitle"] = tool.name
            row["toolStatus"] = tool.status
            row["toolCompleted"] = tool.completed
            row["toolFailed"] = tool.failed
            row["toolPending"] = tool.pending
            row["toolRunning"] = tool.running
        case .activity(let activity):
            row["kind"] = "activity"
            row["activityText"] = activity.text
            row["activityFailed"] = activity.failed
        case .media, .permission:
            // 图片/音视频/审批卡暂由原 SwiftUI 路径处理，这里先退化为文本占位。
            row["kind"] = "text"
            row["text"] = value.text.isEmpty ? "附件" : value.text
        }
        return row
    }

    static func rows(from values: [ConversationMessagePresentation]) -> [[AnyHashable: Any]] {
        values.enumerated().map { index, value in
            row(from: value, showDivider: index > 0)
        }
    }
}
