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

    // Parse only message bodies. Literal media and tool labels must retain
    // filenames, underscores and other punctuation exactly as supplied.
    public enum Source: Hashable, Sendable {
        case markdown(String)
        case literal(String)

        public init(message: RemoteIMMessage?) {
            guard let message else { self = .literal("暂无消息"); return }
            if message.imageAttachment != nil || message.fileAttachment != nil ||
                message.videoAttachment != nil || message.voiceAttachment != nil || message.toolCard != nil {
                self = .literal(message.text)
            } else {
                self = .markdown(message.text)
            }
        }

        public var summary: String {
            switch self {
            case .literal(let text): return text
            case .markdown(let text):
                let result = MarkdownConversationPreview.plainText(text)
                return result.isEmpty ? "新消息" : result
            }
        }
    }

    public static func text(for message: RemoteIMMessage?) -> String {
        Source(message: message).summary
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
