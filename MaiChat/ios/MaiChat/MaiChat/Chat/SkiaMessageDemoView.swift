// 文件作用：Debug 模拟器入口，用合成 Row 验证 Skia Graphite 消息列表宿主。
#if DEBUG && targetEnvironment(simulator)
import SwiftUI

struct SkiaMessageDemoView: View {
    var body: some View {
        SkiaMessageHostView(rows: Self.rows)
            .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
            .background(Color.white)
    }

    static let rows: [[AnyHashable: Any]] = [
        ["id": "in-1", "kind": "text", "side": "incoming",
         "text": "Skia Graphite 中文测试：长按拍摄、松手预览、确认后发送。",
         "timestamp": "1月1日 08:00", "showDivider": false],
        ["id": "out-1", "kind": "text", "side": "outgoing",
         "text": "帮我看下当前仓库的分支和最近的提交", "timestamp": "1月1日 08:01"],
        ["id": "group-1", "kind": "toolGroup", "text": "Shell 执行 2 次 · 已完成"],
        ["id": "tool-1", "kind": "tool", "toolTitle": "shell", "toolStatus": "已完成",
         "toolCompleted": true],
        ["id": "in-2", "kind": "text", "side": "incoming",
         "text": "我会先核对远端发布记录，再确认目前能下载到哪个版本。", "timestamp": "1月1日 08:02"],
    ]
}

struct SkiaMessageHostView: UIViewRepresentable {
    let rows: [[AnyHashable: Any]]

    func makeUIView(context: Context) -> MaiSkiaMessageView {
        let view = MaiSkiaMessageView(frame: .zero)
        view.setSkiaRows(rows)
        return view
    }

    func updateUIView(_ uiView: MaiSkiaMessageView, context: Context) {
        uiView.setSkiaRows(rows)
    }
}
#endif
