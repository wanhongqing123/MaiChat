// 文件作用：把消息 Markdown 解析为可展示的文本、附件和预览结构。
// 把消息 Markdown 转为可展示与可复制的内容结构。
// 附件标题和代码内容保持原意，不把文件名误当格式语法。
import Foundation

private final class ConversationPreviewCache: @unchecked Sendable {
    let values = NSCache<NSString, NSString>()
    init() {
        values.countLimit = 512
        values.totalCostLimit = 2 * 1024 * 1024
    }
}

public enum MarkdownConversationPreview {
    private static let cache = ConversationPreviewCache()

    public static func text(for message: RemoteIMMessage?) -> String {
        guard let message else { return "暂无消息" }
        // 保留附件标题和占位内容，不把文件名当作 Markdown 语法解析。
        if message.imageAttachment != nil || message.fileAttachment != nil
            || message.videoAttachment != nil || message.voiceAttachment != nil {
            return message.text
        }
        let preview = plainText(message.text)
        return preview.isEmpty ? "新消息" : preview
    }

    /// 从 Markdown 结构提取适合通知和摘要展示的纯文本。
    /// 跳过格式标记但保留正文顺序，避免把代码或链接路径误当消息主体。
    public static func plainText(_ markdown: String) -> String {
        let input = String(String.UnicodeScalarView(markdown.unicodeScalars.prefix(8192)))
        let key = input as NSString
        if let cached = cache.values.object(forKey: key) { return cached as String }
        let blocks = NativeMarkdown.previewBlocks(input) ?? [input]
        let compact = blocks.joined(separator: " ").split(whereSeparator: \.isWhitespace).joined(separator: " ")
        let result = compact.count > 160 ? String(compact.prefix(160)) + "…" : compact
        cache.values.setObject(result as NSString, forKey: key, cost: input.utf8.count + result.utf8.count)
        return result
    }
}
