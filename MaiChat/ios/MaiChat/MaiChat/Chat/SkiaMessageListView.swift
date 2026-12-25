// 文件作用：把整页 Skia 消息列表（MaiSkiaListView）包成 SwiftUI 视图。
// IM、创作中心本地、创作中心远端都用这一个包装视图，画和滚动共用 MessageUI。
import SwiftUI

struct SkiaMessageListView: UIViewRepresentable {
    let rows: [[AnyHashable: Any]]

    func makeUIView(context: Context) -> MaiSkiaListView {
        let view = MaiSkiaListView(frame: .zero)
        view.setSkiaRows(rows)
        return view
    }

    func updateUIView(_ uiView: MaiSkiaListView, context: Context) {
        uiView.setSkiaRows(rows)
    }
}
