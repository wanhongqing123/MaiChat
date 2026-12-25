// 文件作用：把创作中心（本地/远端/Codex 连接器）的 AIMessage 序列映射为 Skia Row 字典。
// 与 IM 共用同一份 Skia 列表与渲染代码；片段/工具组复用 AICreatorMessageProjection。
import Foundation
import MaiChatCore

enum CreatorSkiaRows {
    static func rows(from messages: [AIMessage], workspace: String) -> [[AnyHashable: Any]] {
        var result: [[AnyHashable: Any]] = []
        for message in messages {
            let fragments = AICreatorMessageProjection.prepare(
                message, workspace: workspace, downloaded: [:], answers: [:],
                details: [:], downloadErrors: [:], states: [:])
            for fragment in fragments {
                if let group = fragment.group {
                    if group.firstID == fragment.id {
                        result.append([
                            "id": group.id,
                            "kind": "toolGroup",
                            "text": group.summary,
                            "showDivider": !result.isEmpty,
                        ])
                    }
                    continue
                }
                result.append(SkiaMessageRowAdapter.row(from: fragment.value, showDivider: !result.isEmpty))
            }
        }
        return result
    }
}
