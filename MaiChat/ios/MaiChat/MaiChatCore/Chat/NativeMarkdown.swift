// 文件作用：把共用md4c语义事件映射为Foundation属性，不再由平台重复解析Markdown。
import Foundation
internal import MaiMarkdownC

struct NativeMarkdownEvent {
    let kind: Int32
    let block: Int32
    let task: Int32
    let styles: UInt32
    let headingLevel: Int32
    let listStart: Int32
    let listTight: Int32
    let alignment: Int32
    let language: String
    // An integer range copied while the C source buffer is borrowed, never a
    // retained pointer. Presentation markers can reject escaped/entity text.
    let sourceOffset: Int?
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
    var sourceAddress: UInt = 0
    var sourceLength = 0
    func sourceOffset(of text: UnsafePointer<CChar>?, length: Int) -> Int? {
        guard let text, sourceAddress != 0, length >= 0 else { return nil }
        let address = UInt(bitPattern: text)
        guard address >= sourceAddress, address - sourceAddress <= UInt(sourceLength) else { return nil }
        let offset = Int(address - sourceAddress)
        return length <= sourceLength - offset ? offset : nil
    }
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
        headingLevel: e.headingLevel, listStart: e.listStart, listTight: e.listTight, alignment: e.alignment,
        language: copyMarkdownBytes(e.language, e.languageLength),
        sourceOffset: collector.sourceOffset(of: e.text, length: e.textLength),
        text: copyMarkdownBytes(e.text, e.textLength), href: copyMarkdownBytes(e.href, e.hrefLength)))
    return 0
}

enum NativeMarkdown {
    static func events(_ source: String, inlineOnly: Bool) -> [NativeMarkdownEvent]? {
        let collector = NativeMarkdownCollector()
        let bytes = Array(source.utf8)
        let status = bytes.withUnsafeBytes { buffer in
            collector.sourceAddress = buffer.baseAddress.map { UInt(bitPattern: $0) } ?? 0
            collector.sourceLength = buffer.count
            return maiMarkdownParse(buffer.baseAddress?.assumingMemoryBound(to: CChar.self), buffer.count,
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
        let document = MarkdownDocumentPresentation.parse(source)
        return document.parsed ? document.previewTextBlocks : nil
    }
}
