// 文件作用：把共享md4c的完整事件投影为原生块模型，仅在共享模块识别出缺少结构标记的表格时重新排版。
import Foundation
internal import MaiMarkdownC

public struct MarkdownInlineContent: Sendable, ExpressibleByStringLiteral {
    public let attributed: AttributedString
    public var text: String { String(attributed.characters) }
    public init(literal: String) { attributed = AttributedString(literal) }
    public init(stringLiteral value: String) { self.init(literal: value) }
    init(_ value: AttributedString) { attributed = value }
}

// Ordinals are scoped to one presentation document. They preserve an unchanged
// prefix across streaming revisions; none is a Core/SDK identity or wire value.
public struct MarkdownBlockPresentation: Identifiable, Sendable {
    public let id: Int
    public let kind: MarkdownBlockPresentationKind
}

public enum MarkdownBlockPresentationKind: Sendable {
    case paragraph(MarkdownInlineContent)
    case sourceNote(MarkdownInlineContent)
    case heading(level: Int, text: MarkdownInlineContent)
    case list(MarkdownListPresentation)
    case code(language: String, text: String, lineCount: Int)
    case table(MarkdownTablePresentation)
    case quote(MarkdownQuoteBlockPresentation)
    case divider
}

public struct MarkdownListPresentation: Sendable {
    public let items: [MarkdownListItemPresentation]
    public let isTight: Bool
}

public struct MarkdownListItemPresentation: Identifiable, Sendable {
    public let id: Int
    public let marker: String
    public let isChecked: Bool?
    public let blocks: [MarkdownBlockPresentation]
}

public struct MarkdownQuoteBlockPresentation: Sendable {
    public let kind: MarkdownQuotePresentation.Kind?
    public let blocks: [MarkdownBlockPresentation]
}

public enum MarkdownColumnAlignment: Int, Sendable {
    case unspecified = 0, leading = 1, center = 2, trailing = 3
}

public struct MarkdownTablePresentation: Sendable {
    public let headers: [MarkdownInlineContent]
    public let rows: [[MarkdownInlineContent]]
    public let alignments: [MarkdownColumnAlignment]
}

public struct MarkdownDocumentPresentation: Sendable {
    public let source: String
    public let blocks: [MarkdownBlockPresentation]
    public let parsed: Bool

    public static func parse(_ source: String) -> Self {
        guard let events = NativeMarkdown.events(source, inlineOnly: false) else {
            // Failed/cancelled traversal never publishes a partial document.
            return Self(source: source, blocks: source.isEmpty ? [] : [
                MarkdownBlockPresentation(id: 0, kind: .paragraph(MarkdownInlineContent(literal: source)))
            ], parsed: false)
        }
        let builder = MarkdownBlockBuilder(source: source)
        for event in events { builder.receive(event) }
        // Use offsets from the same buffer as the second pass. Original text
        // still owns copying, forwarding, history and message identity.
        if let display = builder.tableSource(), let repaired = NativeMarkdown.events(display, inlineOnly: false) {
            let rendered = MarkdownBlockBuilder(source: display)
            for event in repaired { rendered.receive(event) }
            return Self(source: source, blocks: rendered.blocks(), parsed: true)
        }
        return Self(source: source, blocks: builder.blocks(), parsed: true)
    }
}

// Notifications/previews consume the same typed tree as the body. Flattening
// does not reclassify markers or reinterpret already-resolved inline text.
extension MarkdownDocumentPresentation {
    var previewTextBlocks: [String] { blocks.flatMap(Self.previewText) }
    private static func previewText(_ block: MarkdownBlockPresentation) -> [String] {
        switch block.kind {
        case .paragraph(let value), .sourceNote(let value), .heading(_, let value):
            return [value.text]
        case .code(_, let text, _): return [text]
        case .divider: return []
        case .table(let table): return table.headers.map(\.text) + table.rows.flatMap { $0.map(\.text) }
        case .list(let list):
            return list.items.flatMap { item -> [String] in
                var text = item.blocks.flatMap(previewText)
                if let checked = item.isChecked, !text.isEmpty { text[0] = (checked ? "☑ " : "☐ ") + text[0] }
                return text
            }
        case .quote(let quote):
            var text = quote.blocks.flatMap(previewText)
            if let kind = quote.kind {
                if text.isEmpty { text = [kind.title + "："] }
                else { text[0] = kind.title + "：" + text[0] }
            }
            return text
        }
    }
}

private final class MarkdownBlockNode {
    let id: Int
    let event: NativeMarkdownEvent
    let block: Int32
    var syntheticInline: MarkdownBlockNode?
    var children: [MarkdownBlockNode] = []
    var inline = AttributedString()
    var code = ""
    var firstTextOffset: Int?
    var sawText = false
    init(id: Int, event: NativeMarkdownEvent, block: Int32? = nil) {
        self.id = id; self.event = event; self.block = block ?? event.block
    }
}

private final class MarkdownBlockBuilder {
    let source: [UInt8]
    var roots: [MarkdownBlockNode] = []
    var stack: [MarkdownBlockNode] = []
    var nextID = 0
    private var tableCandidates: [Int] = []

    func tableSource() -> String? {
        guard !tableCandidates.isEmpty else { return nil }
        return source.withUnsafeBytes { buffer -> String? in
            var length = 0
            guard let display = maiMarkdownTableSource(buffer.baseAddress?.assumingMemoryBound(to: CChar.self),
                buffer.count, tableCandidates, tableCandidates.count, &length) else { return nil }
            defer { free(display) }
            return String(decoding: UnsafeRawBufferPointer(start: display, count: length), as: UTF8.self)
        }
    }

    init(source: String) { self.source = Array(source.utf8) }

    func receive(_ event: NativeMarkdownEvent) {
        if event.kind == Int32(MaiMarkdownEnterBlock.rawValue) {
            // Only enter owns language/start/heading/task/alignment metadata;
            // leave events intentionally carry zeroes and must not overwrite it.
            let node = MarkdownBlockNode(id: nextID, event: event)
            nextID += 1
            if let parent = stack.last {
                parent.syntheticInline = nil
                parent.children.append(node)
            }
            else { roots.append(node) }
            stack.append(node)
        } else if event.kind == Int32(MaiMarkdownLeaveBlock.rawValue) {
            if stack.last?.block == event.block { stack.removeLast() }
        } else if event.kind == Int32(MaiMarkdownText.rawValue), let current = stack.last {
            // Only an unescaped paragraph line can introduce a missing table.
            // Do not reinterpret code, list contents or decoded entity text.
            if current.block == Int32(MaiMarkdownParagraph.rawValue), event.styles == 0,
               let offset = event.sourceOffset, offset < source.count,
               offset == 0 || source[offset - 1] == 10,
               source[offset] == 124 || event.text.hasPrefix("格式") {
                tableCandidates.append(offset)
            }
            var node = current
            if current.block == Int32(MaiMarkdownListItem.rawValue) {
                // md4c omits P enter/leave in tight items. Group only the text
                // events between real child blocks; never merge across a code
                // block/nested list or invent a second Markdown recognizer.
                if let inline = current.syntheticInline { node = inline }
                else {
                    let inline = MarkdownBlockNode(id: nextID, event: event,
                                                   block: Int32(MaiMarkdownParagraph.rawValue))
                    nextID += 1
                    current.syntheticInline = inline
                    current.children.append(inline)
                    node = inline
                }
            }
            if !node.sawText { node.firstTextOffset = event.sourceOffset; node.sawText = true }
            if node.block == Int32(MaiMarkdownCodeBlock.rawValue) { node.code += event.text }
            else {
                // Entity/escape resolution and span styles already belong to
                // md4c. Re-parsing this text would turn escaped markers active.
                node.inline += MarkdownInlinePresentation.renderingLineBreaks(in: event.attributedText)
            }
        }
    }

    func blocks() -> [MarkdownBlockPresentation] {
        roots.flatMap { root in
            guard root.block == Int32(MaiMarkdownDocument.rawValue) else { return project(root) }
            return root.children.enumerated().flatMap { index, node -> [MarkdownBlockPresentation] in
                let values = project(node)
                // A transport footer is a document-boundary annotation, never
                // a property of arbitrary paragraph text inside quotes/lists.
                guard index == root.children.count - 1,
                      node.block == Int32(MaiMarkdownParagraph.rawValue),
                      let value = values.first, values.count == 1,
                      case .paragraph(let inline) = value.kind,
                      inline.text == "此消息来自 imcli",
                      inline.attributed.runs.allSatisfy({ $0.link == nil &&
                          ($0.inlinePresentationIntent == nil || $0.inlinePresentationIntent!.isEmpty) }),
                      let offset = node.firstTextOffset, offset <= source.count else { return values }
                // The first visible text may follow an empty link/image. It
                // is not necessarily the start of the source line. Only plain
                // leading space/tab is allowed before this transport marker.
                let lineStart = source[..<offset].lastIndex(where: { $0 == 10 || $0 == 13 })
                    .map { $0 + 1 } ?? 0
                guard source[lineStart..<offset].allSatisfy({ $0 == 9 || $0 == 32 }) else { return values }
                let marker = Array("此消息来自 imcli".utf8)
                guard source[offset...].starts(with: marker) else { return values }
                // Only trailing transport whitespace may follow the literal
                // marker, not entities, empty markup or hidden link definitions.
                let suffix = source[(offset + marker.count)...]
                guard suffix.allSatisfy({ $0 == 9 || $0 == 10 || $0 == 13 || $0 == 32 }) else { return values }
                return [MarkdownBlockPresentation(id: value.id, kind: .sourceNote(inline))]
            }
        }
    }

    private func project(_ node: MarkdownBlockNode) -> [MarkdownBlockPresentation] {
        let kind: MarkdownBlockPresentationKind
        switch node.block {
        case Int32(MaiMarkdownParagraph.rawValue):
            kind = .paragraph(MarkdownInlineContent(node.inline))
        case Int32(MaiMarkdownHeading.rawValue):
            kind = .heading(level: Int(node.event.headingLevel), text: MarkdownInlineContent(node.inline))
        case Int32(MaiMarkdownCodeBlock.rawValue):
            // Preserve the C contract's normalized LF and unconsumed whitespace,
            // including its final LF. Copy uses this value, never global trim.
            let count = node.code.reduce(0) { $0 + ($1 == "\n" ? 1 : 0) }
            let lines = max(1, count + (node.code.hasSuffix("\n") || node.code.isEmpty ? 0 : 1))
            kind = .code(language: node.event.language, text: node.code, lineCount: lines)
        case Int32(MaiMarkdownUnorderedList.rawValue), Int32(MaiMarkdownOrderedList.rawValue):
            let ordered = node.block == Int32(MaiMarkdownOrderedList.rawValue)
            let items = node.children.filter { $0.block == Int32(MaiMarkdownListItem.rawValue) }
                .enumerated().map { index, item in
                    MarkdownListItemPresentation(id: item.id,
                        marker: ordered ? "\(Int(node.event.listStart) + index)." : "•",
                        isChecked: item.event.task == 0 ? nil : item.event.task == 2,
                        blocks: item.children.flatMap(project))
                }
            kind = .list(MarkdownListPresentation(items: items, isTight: node.event.listTight != 0))
        case Int32(MaiMarkdownQuote.rawValue):
            var children = node.children.flatMap(project)
            let callout = removeCalloutMarker(from: node, blocks: &children)
            kind = .quote(MarkdownQuoteBlockPresentation(kind: callout, blocks: children))
        case Int32(MaiMarkdownTable.rawValue):
            let rows = tableRows(node)
            let header = rows.first(where: { $0.children.contains { $0.block == Int32(MaiMarkdownTableHeaderCell.rawValue) } })
            let cells = header?.children ?? []
            kind = .table(MarkdownTablePresentation(
                headers: cells.map { MarkdownInlineContent($0.inline) },
                rows: rows.filter { $0 !== header }.map { $0.children.map { MarkdownInlineContent($0.inline) } },
                alignments: cells.map { MarkdownColumnAlignment(rawValue: Int($0.event.alignment)) ?? .unspecified }))
        case Int32(MaiMarkdownDivider.rawValue): kind = .divider
        default: return node.children.flatMap(project)
        }
        return [MarkdownBlockPresentation(id: node.id, kind: kind)]
    }

    private func tableRows(_ node: MarkdownBlockNode) -> [MarkdownBlockNode] {
        if node.block == Int32(MaiMarkdownTableRow.rawValue) { return [node] }
        return node.children.flatMap(tableRows)
    }

    private func removeCalloutMarker(from node: MarkdownBlockNode,
                                     blocks: inout [MarkdownBlockPresentation]) -> MarkdownQuotePresentation.Kind? {
        guard let paragraph = node.children.first,
              paragraph.block == Int32(MaiMarkdownParagraph.rawValue),
              let first = blocks.first, case .paragraph(let content) = first.kind else { return nil }
        let line = content.text.split(separator: "\n", maxSplits: 1, omittingEmptySubsequences: false).first.map(String.init) ?? ""
        let marker = line.trimmingCharacters(in: .whitespaces)
        guard let kind = MarkdownQuotePresentation.Kind.allCases.first(where: { marker.uppercased() == "[!\($0.rawValue)]" }),
              let offset = paragraph.firstTextOffset, offset <= source.count,
              source[offset...].starts(with: Array(marker.utf8)),
              offset == 0 || source[offset - 1] != 0x5c else { return nil }
        let markerEnd = content.attributed.characters.index(content.attributed.startIndex, offsetBy: line.count)
        let markerRuns = content.attributed[content.attributed.startIndex..<markerEnd].runs
        guard markerRuns.allSatisfy({ $0.link == nil &&
            ($0.inlinePresentationIntent == nil || $0.inlinePresentationIntent!.isEmpty) }) else { return nil }
        var remainder = content.attributed
        var end = markerEnd
        if end < remainder.endIndex, remainder.characters[end] == "\n" { end = remainder.characters.index(after: end) }
        remainder.removeSubrange(remainder.startIndex..<end)
        if remainder.characters.isEmpty { blocks.removeFirst() }
        else { blocks[0] = MarkdownBlockPresentation(id: first.id, kind: .paragraph(MarkdownInlineContent(remainder))) }
        return kind
    }
}

/// 仅保存呈现元数据，不改写原始消息正文。
public struct MarkdownQuotePresentation: Equatable, Sendable {
    public enum Kind: String, CaseIterable, Sendable {
        case note = "NOTE", tip = "TIP", important = "IMPORTANT", warning = "WARNING", caution = "CAUTION"

        public var title: String {
            switch self {
            case .note: "提示"
            case .tip: "建议"
            case .important: "重要"
            case .warning: "注意"
            case .caution: "警告"
            }
        }
    }

    public let kind: Kind?
    public let text: String

    public init(_ quote: String) {
        let normalized = quote.replacingOccurrences(of: "\r\n", with: "\n")
            .replacingOccurrences(of: "\r", with: "\n")
        let lines = normalized.split(separator: "\n", maxSplits: 1, omittingEmptySubsequences: false)
        let first = String(lines.first ?? "").trimmingCharacters(in: .whitespacesAndNewlines).uppercased()
        if let kind = Kind.allCases.first(where: { first == "[!\($0.rawValue)]" }) {
            self.kind = kind
            self.text = lines.count > 1 ? String(lines[1]) : ""
        } else {
            self.kind = nil
            self.text = quote
        }
    }
}

public struct MarkdownTaskPresentation: Equatable, Sendable {
    public let checked: Bool
    public let text: String

    public static func parse(_ text: String) -> Self? {
        for (prefix, checked) in [("[ ]", false), ("[x]", true), ("[X]", true)] {
            guard text.hasPrefix(prefix) else { continue }
            let rest = text.dropFirst(prefix.count)
            guard rest.isEmpty || rest.first == " " || rest.first == "\t" else { return nil }
            return Self(checked: checked, text: String(rest.drop(while: { $0 == " " || $0 == "\t" })))
        }
        return nil
    }
}
