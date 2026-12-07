// 文件作用：把共用md4c语义事件映射为Foundation属性，不再由平台重复解析Markdown。
import Foundation
internal import MaiMarkdownC

struct NativeMarkdownEvent {
    let kind: Int32
    let block: Int32
    let task: Int32
    let styles: UInt32
    let text: String
    let href: String

    var attributedText: AttributedString {
        var value = AttributedString(text)
        if styles != 0 {
            value.inlinePresentationIntent = []
            if styles & UInt32(MaiMarkdownStrong.rawValue) != 0 { value.inlinePresentationIntent?.insert(.stronglyEmphasized) }
            if styles & UInt32(MaiMarkdownEmphasis.rawValue) != 0 { value.inlinePresentationIntent?.insert(.emphasized) }
            if styles & UInt32(MaiMarkdownCode.rawValue) != 0 { value.inlinePresentationIntent?.insert(.code) }
            if styles & UInt32(MaiMarkdownStrike.rawValue) != 0 { value.inlinePresentationIntent?.insert(.strikethrough) }
            if styles & UInt32(MaiMarkdownHTML.rawValue) != 0 { value.inlinePresentationIntent?.insert(.inlineHTML) }
        }
        if !href.isEmpty { value.link = URL(string: href) }
        return value
    }
}

private final class NativeMarkdownCollector {
    var events: [NativeMarkdownEvent] = []
}

private func copyMarkdownBytes(_ bytes: UnsafePointer<CChar>?, _ count: Int) -> String {
    guard let bytes, count > 0 else { return "" }
    return String(decoding: UnsafeBufferPointer(start: UnsafeRawPointer(bytes).assumingMemoryBound(to: UInt8.self),
                                                count: count), as: UTF8.self)
}

private let collectMarkdownEvent: @convention(c) (UnsafePointer<MaiMarkdownEvent>?, UnsafeMutableRawPointer?) -> Int32 = { event, context in
    guard let event, let context else { return -1 }
    let collector = Unmanaged<NativeMarkdownCollector>.fromOpaque(context).takeUnretainedValue()
    let e = event.pointee
    collector.events.append(NativeMarkdownEvent(kind: e.kind, block: e.block, task: e.task, styles: e.styles,
        text: copyMarkdownBytes(e.text, e.textLength), href: copyMarkdownBytes(e.href, e.hrefLength)))
    return 0
}

enum NativeMarkdown {
    static func events(_ source: String, inlineOnly: Bool) -> [NativeMarkdownEvent]? {
        let collector = NativeMarkdownCollector()
        let bytes = Array(source.utf8)
        let status = bytes.withUnsafeBytes { buffer in
            maiMarkdownParse(buffer.baseAddress?.assumingMemoryBound(to: CChar.self), buffer.count,
                             inlineOnly ? 1 : 0, collectMarkdownEvent, Unmanaged.passUnretained(collector).toOpaque())
        }
        return status == 0 ? collector.events : nil
    }

    static func inlineText(_ source: String) -> AttributedString {
        guard let events = events(source, inlineOnly: true) else { return AttributedString(source) }
        return events.filter { $0.kind == Int32(MaiMarkdownText.rawValue) }
            .reduce(into: AttributedString()) { $0 += MarkdownInlinePresentation.renderingLineBreaks(in: $1.attributedText) }
    }

    static func previewBlocks(_ source: String) -> [String]? {
        guard let events = events(source, inlineOnly: false) else { return nil }
        var blocks: [String] = []
        var text = AttributedString()
        var quoteDepth = 0
        var literalStart = false
        var task = ""
        func flush() {
            guard !text.characters.isEmpty else { return }
            var plain = String(MarkdownInlinePresentation.renderingLineBreaks(in: text).characters)
            if !literalStart, quoteDepth > 0 {
                let quote = MarkdownQuotePresentation(plain)
                if let kind = quote.kind { plain = kind.title + "：" + quote.text }
            }
            blocks.append(task + plain)
            text = AttributedString(); literalStart = false; task = ""
        }
        for event in events {
            if event.kind == Int32(MaiMarkdownText.rawValue) {
                if text.characters.isEmpty {
                    literalStart = event.styles & UInt32(MaiMarkdownCode.rawValue) != 0 || !event.href.isEmpty
                }
                text += MarkdownInlinePresentation.renderingLineBreaks(in: event.attributedText)
                continue
            }
            if event.block == Int32(MaiMarkdownQuote.rawValue) {
                flush()
                quoteDepth += event.kind == Int32(MaiMarkdownEnterBlock.rawValue) ? 1 : -1
                continue
            }
            if [MaiMarkdownParagraph, MaiMarkdownHeading, MaiMarkdownListItem,
                MaiMarkdownCodeBlock, MaiMarkdownTableCell, MaiMarkdownTableHeaderCell, MaiMarkdownDivider].contains(where: { Int32($0.rawValue) == event.block }) {
                flush()
                if event.kind == Int32(MaiMarkdownEnterBlock.rawValue), event.block == Int32(MaiMarkdownListItem.rawValue) {
                    task = event.task == 2 ? "☑ " : event.task == 1 ? "☐ " : ""
                }
            }
        }
        flush()
        return blocks
    }
}
