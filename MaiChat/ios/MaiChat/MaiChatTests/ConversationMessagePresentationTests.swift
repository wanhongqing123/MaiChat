import Foundation
import XCTest
@testable import MaiChatCore

final class ConversationMessagePresentationTests: XCTestCase {
    func testCapturedPagesPreserveUnicodeCRLFAndTrailingWhitespace() {
        let source = String(repeating: "👩🏽‍💻界\t  \r\n", count: 2000) + "tail\t  "
        let pages = ConversationCapturedOutput.pages(source)
        XCTAssertGreaterThan(pages.count, 100)
        XCTAssertEqual(pages.joined(), source)
        XCTAssertTrue(pages.allSatisfy { !$0.isEmpty && $0.count <= 1200 })
        XCTAssertTrue(pages.dropLast().allSatisfy { !$0.hasSuffix("\r") })
        XCTAssertEqual(pages.last?.suffix(7), "tail\t  ")
    }

    func testCapturedLongLineIsReachableWithoutTruncation() {
        let source = String(repeating: "🧑‍🚀", count: 2401)
        let pages = ConversationCapturedOutput.pages(source)
        XCTAssertEqual(pages.map(\.count), [1200, 1200, 1])
        XCTAssertEqual(pages.joined(), source)
        XCTAssertTrue(ConversationCapturedOutput.pages("").isEmpty)
    }

    func testSourceCursorAndInvalidUTF8RemainDistinctFromCapturedDisplayPages() {
        let field = ConversationMessagePresentation.Tool.Field(text: "a�", hasMore: true,
            sourceBytesRead: 2, totalBytes: 9000, retainedFromOffset: 4096,
            invalidUTF8: true, rawBase64Pages: [Data([0x61, 0xff]).base64EncodedString()])
        let tool = ConversationMessagePresentation.Tool(partID: "real-part", name: "Shell", status: "running",
            running: true, fields: [.output: field], sourceRevision: "rev")
        XCTAssertTrue(tool.capturedOutputPages.isEmpty)
        XCTAssertEqual(tool.fields[.output]?.retainedFromOffset, 4096)
        XCTAssertEqual(tool.fields[.output]?.sourceBytesRead, 2)
        XCTAssertEqual(tool.fields[.output]?.totalBytes, 9000)
        XCTAssertTrue(tool.fields[.output]?.hasMore == true)
        XCTAssertEqual(Data(base64Encoded: tool.fields[.output]!.rawBase64Pages[0]), Data([0x61, 0xff]))
        XCTAssertEqual(ConversationMessagePresentation.Tool.FieldKind.allCases.map(\.rawValue),
                       ["input", "workingDirectory", "output", "error"])
    }

    func testPermissionInputChangeIsVisibleEvenWhenTargetIDIsUnchanged() {
        let choice = ConversationMessagePresentation.Permission.Choice(id: "approved", title: "批准", kind: .approve)
        let first = ConversationMessagePresentation.Permission(targetID: "real-permission", choices: [choice],
            title: "付费确认", summary: "¥1", request: "first", rawInput: "original")
        var second = first
        second.request = "different paid request"
        XCTAssertNotEqual(first, second)
        second = first; second.rawInput = "changed source"
        XCTAssertNotEqual(first, second)
        second = first; second.state = .sending
        XCTAssertNotEqual(first, second)
    }

    func testOriginalSourceAndSelectableBodyDoNotOverwriteEachOther() {
        var message = ConversationMessagePresentation(id: "real-part", messageID: "real-message", outgoing: false,
            text: "shown", originalText: "{\"text\":\"source\"}", selectionText: "source")
        let original = message.originalText
        message.timestamp = "12:34"
        message.content = .activity(.init(text: "loading", busy: true))
        XCTAssertEqual(message.id, "real-part")
        XCTAssertEqual(message.messageID, "real-message")
        XCTAssertEqual(message.originalText, original)
        XCTAssertEqual(message.selectionText, "source")
    }
}
