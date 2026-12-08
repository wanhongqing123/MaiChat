// 文件作用：把共享解析事件映射为Foundation行内属性；不重新解释已解析文本。
import Foundation

/// 在解析器给出的行内 HTML 节点中呈现换行，不改写 Markdown 原文或代码字面量。
public enum MarkdownInlinePresentation {
    private static let lineBreak = try! NSRegularExpression(
        pattern: "\\A<br[ \\t]*/?>\\z", options: .caseInsensitive)

    public static func parse(_ markdown: String) -> AttributedString {
        // 桌面及移动端共用md4c规则；这里只做原生属性映射，不修改原始消息。
        renderingLineBreaks(in: NativeMarkdown.inlineText(markdown))
    }

    static func renderingLineBreaks(in source: AttributedString) -> AttributedString {
        var result = source
        let ranges = result.runs.compactMap { run -> Range<AttributedString.Index>? in
            guard run.inlinePresentationIntent?.contains(.inlineHTML) == true else { return nil }
            let text = String(result[run.range].characters)
            return lineBreak.firstMatch(in: text, range: NSRange(text.startIndex..., in: text)) != nil
                ? run.range : nil
        }
        // 从后向前替换，保持尚未处理的字符区间有效；粗体和链接等外层属性继续保留。
        for range in ranges.reversed() {
            var replacement = AttributedString("\n", attributes: result[range].runs.first!.attributes)
            replacement.inlinePresentationIntent?.remove(.inlineHTML)
            result.replaceSubrange(range, with: replacement)
        }
        result.markdownSourcePosition = nil
        return result
    }
}

