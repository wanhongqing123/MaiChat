// Foundation-only contracts for the production shared-parser block projection.
import Foundation
import XCTest
@testable import MaiChatCore

final class MarkdownBlockPresentationTests: XCTestCase {
    private func code(_ block: MarkdownBlockPresentation, file: StaticString = #filePath,
                      line: UInt = #line) throws -> (String, String, Int) {
        guard case .code(let language, let text, let count) = block.kind else {
            XCTFail("Expected code block", file: file, line: line)
            throw NSError(domain: "OwnedMarkdown", code: 1)
        }
        return (language, text, count)
    }
    private func paragraph(_ block: MarkdownBlockPresentation, file: StaticString = #filePath,
                           line: UInt = #line) throws -> MarkdownInlineContent {
        guard case .paragraph(let text) = block.kind else {
            XCTFail("Expected paragraph", file: file, line: line)
            throw NSError(domain: "OwnedMarkdown", code: 2)
        }
        return text
    }
    private func quote(_ text: String) throws -> MarkdownQuoteBlockPresentation {
        let block = try XCTUnwrap(MarkdownDocumentPresentation.parse(text).blocks.first)
        guard case .quote(let quote) = block.kind else {
            XCTFail("Expected quote")
            throw NSError(domain: "OwnedMarkdown", code: 3)
        }
        return quote
    }

    func testTildeLongAndUnclosedFencesUseSharedGrammar() throws {
        for (source, expected) in [
            ("~~~swift\nlet x = 1\n~~~", "let x = 1\n"),
            ("````swift\n```\n````", "```\n"),
            ("~~~swift\nnot closed", "not closed\n")
        ] {
            let doc = MarkdownDocumentPresentation.parse(source)
            XCTAssertTrue(doc.parsed)
            XCTAssertEqual(doc.blocks.count, 1)
            let value = try code(XCTUnwrap(doc.blocks.first))
            XCTAssertEqual(value.0, "swift")
            XCTAssertEqual(value.1, expected)
            XCTAssertEqual(value.2, 1)
            XCTAssertEqual(doc.source, source)
        }
    }

    func testCodeWhitespaceAndContainerIndentFollowCContract() throws {
        let raw = "~~~swift\r\n\t  keep\tinside  \r\n~~~"
        let doc = MarkdownDocumentPresentation.parse(raw)
        XCTAssertEqual(try code(XCTUnwrap(doc.blocks.first)).1, "\t  keep\tinside  \n")
        XCTAssertEqual(doc.source, raw)
        let indented = MarkdownDocumentPresentation.parse("    let n = 1")
        XCTAssertEqual(try code(XCTUnwrap(indented.blocks.first)).1, "let n = 1\n")
        let listDoc = MarkdownDocumentPresentation.parse("- item\n\n  ~~~swift\n  \tkeep\tinside\n  ~~~\n")
        guard case .list(let list) = try XCTUnwrap(listDoc.blocks.first).kind else { return XCTFail("Expected list") }
        XCTAssertEqual(list.items.count, 1)
        XCTAssertEqual(try code(XCTUnwrap(list.items.first?.blocks.last)).1, "\tkeep\tinside\n")
        let tight = MarkdownDocumentPresentation.parse("- before\n  ~~~text\n  payload\n  ~~~\n  after")
        guard case .list(let tightList) = try XCTUnwrap(tight.blocks.first).kind else { return XCTFail("Expected tight list") }
        XCTAssertTrue(tightList.isTight)
        let children = try XCTUnwrap(tightList.items.first).blocks
        XCTAssertEqual(children.count, 3)
        XCTAssertEqual(try paragraph(children[0]).text, "before")
        XCTAssertEqual(try code(children[1]).1, "payload\n")
        XCTAssertEqual(try paragraph(children[2]).text, "after")
    }

    func testSetextAndAtxMetadataIsCapturedOnEnter() throws {
        let doc = MarkdownDocumentPresentation.parse("Title\n=====\n\n## **second**")
        XCTAssertEqual(doc.blocks.count, 2)
        guard case .heading(let firstLevel, let first) = doc.blocks[0].kind,
              case .heading(let secondLevel, let second) = doc.blocks[1].kind else { return XCTFail("Expected headings") }
        XCTAssertEqual(firstLevel, 1); XCTAssertEqual(first.text, "Title")
        XCTAssertEqual(secondLevel, 2); XCTAssertEqual(second.text, "second")
        XCTAssertTrue(second.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
    }

    func testNestedLooseListsKeepStartingNumberTasksAndBlocks() throws {
        let source = "3. parent\n   - [x] done\n   - second\n\n4. next\n\n   continuation **bold**\n"
        let doc = MarkdownDocumentPresentation.parse(source)
        guard case .list(let list) = try XCTUnwrap(doc.blocks.first).kind else { return XCTFail("Expected list") }
        XCTAssertEqual(list.items.map(\.marker), ["3.", "4."])
        XCTAssertFalse(list.isTight)
        guard case .list(let nested) = try XCTUnwrap(list.items[0].blocks.last).kind else { return XCTFail("Expected nested list") }
        XCTAssertTrue(nested.isTight)
        XCTAssertEqual(nested.items.map(\.isChecked), [true, nil])
        XCTAssertEqual(try paragraph(XCTUnwrap(nested.items[0].blocks.first)).text, "done")
        XCTAssertEqual(list.items[1].blocks.count, 2)
        let continuation = try paragraph(XCTUnwrap(list.items[1].blocks.last))
        XCTAssertEqual(continuation.text, "continuation bold")
        XCTAssertTrue(continuation.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
    }

    func testTableImmediatelyAfterCaption() throws {
        let source = "中位数：\r\n| 场景 | 值 |\r\n| :--- | ---: |\r\n| A | **1** |\r\n\r\n下文"
        let doc = MarkdownDocumentPresentation.parse(source)
        XCTAssertEqual(doc.source, source)
        XCTAssertEqual(doc.blocks.count, 3)
        guard case .table(let table) = try XCTUnwrap(doc.blocks.dropFirst().first).kind else {
            return XCTFail("Expected caption followed by a table")
        }
        XCTAssertEqual(table.headers.map(\.text), ["场景", "值"])
        XCTAssertEqual(table.rows.first?.map(\.text), ["A", "1"])
        XCTAssertTrue(table.rows[0][1].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
    }

    func testNumberedReportPreservesAllRowsAndLiteralExamples() throws {
        let source = "格式：平台 | 版本 | 分类\n" + (1...245).map { "\($0). Mac | 7 | 低" }.joined(separator: "\n")
        let doc = MarkdownDocumentPresentation.parse(source)
        XCTAssertEqual(doc.source, source)
        guard case .table(let table) = try XCTUnwrap(doc.blocks.first).kind else {
            return XCTFail("Expected numbered report")
        }
        XCTAssertEqual(table.headers.map(\.text), ["序号", "平台", "版本", "分类"])
        XCTAssertEqual(table.rows.count, 245)
        XCTAssertEqual(table.rows.last?.map(\.text), ["245", "Mac", "7", "低"])
        for text in ["~~~\n\(source)\n~~~", "普通列表\n1. a | b | c\n2. d | e | f",
                     "格式：a | b | c\n1. a | b | c\n2. 不完整", "说明\n| a | b |\n|---|文字|\n| c | d |"] {
            for block in MarkdownDocumentPresentation.parse(text).blocks {
                if case .table = block.kind { XCTFail("Literal content must not become a table") }
            }
        }
    }

    func testEscapedAndCodePipesKeepCellsAndAlignment() throws {
        let source = "| **same** | `same` |\n| :---: | ---: |\n| a\\|b | `c\\|d` |"
        let doc = MarkdownDocumentPresentation.parse(source)
        guard case .table(let table) = try XCTUnwrap(doc.blocks.first).kind else { return XCTFail("Expected table") }
        XCTAssertEqual(table.alignments, [.center, .trailing])
        XCTAssertEqual(table.headers.map(\.text), ["same", "same"])
        // Keep the shared parser's literal code run, including its backslash;
        // this is not a second unescape/inline-parse opportunity.
        XCTAssertEqual(table.rows.map { $0.map(\.text) }, [["a|b", "c\\|d"]])
        XCTAssertTrue(table.headers[0].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertFalse(table.headers[1].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertTrue(table.rows[0][1].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true })
    }

    func testQuotedBlocksStayBlocksInsteadOfInlineReparsing() throws {
        let value = try quote("> # heading\n>\n> - item\n>\n> ~~~text\n> <br> &amp;\t\n> ~~~")
        XCTAssertEqual(value.blocks.count, 3)
        guard case .heading(let level, _) = value.blocks[0].kind,
              case .list = value.blocks[1].kind else { return XCTFail("Expected quote heading/list") }
        XCTAssertEqual(level, 1)
        XCTAssertEqual(try code(value.blocks[2]).1, "<br> &amp;\t\n")
    }

    func testResolvedInlineRunsAreNeverParsedAgain() throws {
        let source = #"\*literal\* &amp; `**code**` <br> [link](https://example.invalid/?a=1&amp;b=2)"#
        let value = try paragraph(XCTUnwrap(MarkdownDocumentPresentation.parse(source).blocks.first))
        XCTAssertEqual(value.text, "*literal* & **code** \n link")
        XCTAssertFalse(value.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertTrue(value.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true
            && String(value.attributed[$0.range].characters) == "**code**" })
        XCTAssertTrue(value.attributed.runs.contains { $0.link?.absoluteString == "https://example.invalid/?a=1&b=2" })
        let literal = try paragraph(XCTUnwrap(MarkdownDocumentPresentation.parse("`<br>`").blocks.first))
        XCTAssertEqual(literal.text, "<br>")
        XCTAssertTrue(literal.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true })
    }

    func testCalloutKeepsStyledContentAndRejectsLiteralMarkers() throws {
        let note = try quote("> [!NOTE]\n> **bold** `code`")
        XCTAssertEqual(note.kind, .note)
        let content = try paragraph(XCTUnwrap(note.blocks.first))
        XCTAssertEqual(content.text, "bold code")
        XCTAssertTrue(content.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertTrue(content.attributed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true })
        for source in ["> \\[!NOTE]\n> body", "> &#91;!NOTE]\n> body", "> `[!NOTE]`\n> body",
                       "> [[!NOTE]](https://example.invalid)\n> body", "> **[!NOTE]**\n> body"] {
            XCTAssertNil(try quote(source).kind, source)
        }
    }

    func testStableDocumentOrdinalsAndDuplicateTextKeepDistinctStyles() throws {
        let source = "**same**\n\nsame\n\n`same`"
        let first = MarkdownDocumentPresentation.parse(source)
        let second = MarkdownDocumentPresentation.parse(source)
        let extended = MarkdownDocumentPresentation.parse(source + "\n\nnext")
        XCTAssertEqual(first.blocks.map(\.id), second.blocks.map(\.id))
        XCTAssertEqual(first.blocks.map(\.id), Array(extended.blocks.prefix(first.blocks.count)).map(\.id))
        let values = try first.blocks.map { try paragraph($0) }
        XCTAssertEqual(values.map(\.text), ["same", "same", "same"])
        XCTAssertTrue(values[0].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertFalse(values[1].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertTrue(values[2].attributed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true })
    }

    func testPreviewUsesTheSameBlockTreeAndLiteralClassification() {
        XCTAssertEqual(NativeMarkdown.previewBlocks("> \\[!NOTE]\n> body"), ["[!NOTE]\nbody"])
        XCTAssertEqual(NativeMarkdown.previewBlocks("> **[!NOTE]**\n> body"), ["[!NOTE]\nbody"])
        XCTAssertEqual(NativeMarkdown.previewBlocks("- [x] done\n- next"), ["☑ done", "next"])
    }

    func testMalformedUserBackticksKeepOriginalSourceAndWords() {
        let source = "对。比较的是 **AC 和 BD 两组各自从「创建播放器」到「第一次调用 `Prepare``」的等待时间**。每次播放取这一段，`an_f_prepare` 就是它的耗时。"
        let document = MarkdownDocumentPresentation.parse(source)
        XCTAssertTrue(document.parsed)
        XCTAssertEqual(document.source, source)
        let text = document.previewTextBlocks.joined(separator: "\n")
        for word in ["创建播放器", "Prepare", "等待时间", "an_f_prepare", "耗时"] {
            XCTAssertTrue(text.contains(word), word)
        }
        // Invalid producer delimiters remain a parser/literal decision; the
        // projection never strips markers globally or rewrites stored source.
    }

    func testWindowsFileReferenceTargetSurvivesFullProjection() throws {
        let target = "D:/Apollo/u3player-trial/native/engine/inc/stats/ApolloStatBase.h:141"
        let source = "[SDK 计时代码](" + target + ")"
        let document = MarkdownDocumentPresentation.parse(source)
        let content = try paragraph(XCTUnwrap(document.blocks.first))
        XCTAssertEqual(content.text, "SDK 计时代码")
        XCTAssertEqual(content.attributed.runs.compactMap(\.link).map(\.absoluteString), [target])
        XCTAssertEqual(document.source, source)
    }

    func testTransportMarkerAtBeginningOfDocumentRemainsBody() throws {
        let source = "此消息来自 imcli\n\n后续正文"
        let document = MarkdownDocumentPresentation.parse(source)
        XCTAssertEqual(document.source, source)
        XCTAssertEqual(document.blocks.count, 2)
        if case .paragraph(let text) = document.blocks[0].kind { XCTAssertEqual(text.text, "此消息来自 imcli") }
        else { XCTFail("A non-final marker is ordinary body text") }
        let entity = MarkdownDocumentPresentation.parse("此消息来自 imcl&#105;")
        if case .paragraph = try XCTUnwrap(entity.blocks.first).kind {} else { XCTFail("An entity is not a literal transport marker") }
        let decorated = MarkdownDocumentPresentation.parse("此消息来自 imcli[]()")
        if case .paragraph = try XCTUnwrap(decorated.blocks.first).kind {} else { XCTFail("Empty markup is not a literal transport suffix") }
        let followed = MarkdownDocumentPresentation.parse("此消息来自 imcli\n\n---")
        if case .paragraph = try XCTUnwrap(followed.blocks.first).kind {} else { XCTFail("A later non-paragraph block still prevents promotion") }
    }

    func testTransportMarkerInQuoteRemainsBody() throws {
        let source = "> 此消息来自 imcli"
        let document = MarkdownDocumentPresentation.parse(source)
        XCTAssertEqual(document.source, source)
        guard case .quote(let value) = try XCTUnwrap(document.blocks.first).kind else { return XCTFail("Expected quote") }
        if case .paragraph(let text) = try XCTUnwrap(value.blocks.first).kind { XCTAssertEqual(text.text, "此消息来自 imcli") }
        else { XCTFail("A quoted paragraph is never a transport chip") }
    }

    func testTransportMarkerInListRemainsBody() throws {
        let source = "- 此消息来自 imcli"
        let document = MarkdownDocumentPresentation.parse(source)
        XCTAssertEqual(document.source, source)
        guard case .list(let value) = try XCTUnwrap(document.blocks.first).kind else { return XCTFail("Expected list") }
        let block = try XCTUnwrap(value.items.first?.blocks.first)
        if case .paragraph(let text) = block.kind { XCTAssertEqual(text.text, "此消息来自 imcli") }
        else { XCTFail("A list item paragraph is never a transport chip") }
    }

    func testEmptyInlinePrefixesCannotBecomeTransportNotes() throws {
        for source in ["[]()此消息来自 imcli", "![](x)此消息来自 imcli",
                       "正文\n\n[]()此消息来自 imcli", "正文\n\n![](x)此消息来自 imcli",
                       "  []()此消息来自 imcli", "  ![](x)此消息来自 imcli"] {
            let document = MarkdownDocumentPresentation.parse(source)
            XCTAssertEqual(document.source, source)
            if case .paragraph(let text) = try XCTUnwrap(document.blocks.last).kind {
                XCTAssertEqual(text.text, "此消息来自 imcli")
            } else { XCTFail("Invisible inline prefixes are body syntax, not a literal transport line: " + source) }
        }
    }

    func testFinalTopLevelTransportMarkerRemainsNote() throws {
        for source in ["此消息来自 imcli", "正文\n\n此消息来自 imcli", "正文\n\n此消息来自 imcli\n\n",
                       "  此消息来自 imcli", "正文\r\n\r\n   此消息来自 imcli\r\n"] {
            let document = MarkdownDocumentPresentation.parse(source)
            XCTAssertEqual(document.source, source)
            guard case .sourceNote(let text) = try XCTUnwrap(document.blocks.last).kind else { return XCTFail("Expected final top-level transport chip") }
            XCTAssertEqual(text.text, "此消息来自 imcli")
        }
        let styled = MarkdownDocumentPresentation.parse("**此消息来自 imcli**")
        if case .paragraph = try XCTUnwrap(styled.blocks.first).kind {} else { XCTFail("Styled content remains body") }
    }

    func testCopiedAttributesOutliveTheCParseAndLaterDocuments() throws {
        let first = MarkdownDocumentPresentation.parse("[first](https://example.invalid/first)")
        _ = MarkdownDocumentPresentation.parse("[second](https://example.invalid/second)")
        let text = try paragraph(XCTUnwrap(first.blocks.first))
        XCTAssertEqual(text.attributed.runs.compactMap(\.link).map(\.absoluteString), ["https://example.invalid/first"])
        XCTAssertTrue(MarkdownDocumentPresentation.parse("").blocks.isEmpty)
    }
}
