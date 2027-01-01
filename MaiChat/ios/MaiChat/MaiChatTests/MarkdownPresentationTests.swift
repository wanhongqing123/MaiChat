// 文件作用：验证 Markdown 消息到气泡、链接和附件预览的转换结果。
// 验证 Markdown 展示、代码块、附件标题和文本选择。
// 覆盖消息渲染在不同内容结构下的可读性。
import XCTest
import CoreText
import Combine
import SwiftUI
import UIKit
import UniformTypeIdentifiers
@testable import MaiChatCore

final class MarkdownPresentationTests: XCTestCase {
    func testLinkStylingKeepsTargetsAndTextWithoutUnderlining() {
        var source = MarkdownInlinePresentation.parse("查到 [Wine 公开实现](https://example.invalid/owned-link)，普通正文。")
        let linkRanges = source.runs.filter { $0.link != nil }.map(\.range)
        for range in linkRanges { source[range].underlineStyle = .single }
        let styled = MarkdownInlineStyling.apply(to: source)
        XCTAssertEqual(String(styled.characters), "查到 Wine 公开实现，普通正文。")
        let links = styled.runs.filter { $0.link != nil }
        XCTAssertEqual(links.count, 1)
        for run in links {
            XCTAssertEqual(run.link?.absoluteString, "https://example.invalid/owned-link")
            XCTAssertEqual(run.foregroundColor, AppAppearance.link)
            XCTAssertNil(run.underlineStyle)
        }
        XCTAssertEqual(AppTypographyTokens.linkColor, 0x0066cc)
        XCTAssertEqual(AppTypographyTokens.linkDarkColor, 0x66b3ff)
        XCTAssertTrue(source.runs.contains { $0.underlineStyle != nil })
    }
    func testCjkStrongLabelsPreserveCodeAndLiteralMarkers() {
        let source = "**软解：**强制关闭 NV12 上传优化。\n**硬解 NT：**保留补 `RENDER_TARGET` 标志。"
        let parsed = MarkdownInlinePresentation.parse(source)
        XCTAssertEqual(String(parsed.characters), "软解：强制关闭 NV12 上传优化。\n硬解 NT：保留补 RENDER_TARGET 标志。")
        let bold = parsed.runs.filter { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true }
            .map { String(parsed[$0.range].characters) }
        XCTAssertEqual(bold, ["软解：", "硬解 NT："])
        XCTAssertTrue(parsed.runs.contains { $0.inlinePresentationIntent?.contains(.code) == true
            && String(parsed[$0.range].characters) == "RENDER_TARGET" })
        for literal in ["`**软解：**强制`", "\\*\\*软解：\\*\\*强制"] {
            let text = MarkdownInlinePresentation.parse(literal)
            XCTAssertEqual(String(text.characters), "**软解：**强制")
            XCTAssertFalse(text.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        }
        XCTAssertEqual(MarkdownConversationPreview.plainText("- **软解：**强制关闭"), "软解：强制关闭")
    }

    func testNativeInlineKeepsWhitespaceLinksEntitiesAndBlockLiterals() {
        let source = " \t**标签：**正文\n# literal\n- item\n\nlast  \n"
        XCTAssertEqual(String(MarkdownInlinePresentation.parse(source).characters),
                       " \t标签：正文\n# literal\n- item\n\nlast  \n")
        let linked = MarkdownInlinePresentation.parse("[**标签：**正文](https://example.com/?a=1&amp;b=2) &copy; &#x1F600; `&amp;`")
        XCTAssertEqual(String(linked.characters), "标签：正文 © 😀 &amp;")
        XCTAssertTrue(linked.runs.contains { $0.link?.absoluteString == "https://example.com/?a=1&b=2"
            && $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertEqual(String(MarkdownInlinePresentation.parse("[empty]()").characters), "empty")
        XCTAssertEqual(String(MarkdownInlinePresentation.parse("").characters), "")
        XCTAssertEqual(String(MarkdownInlinePresentation.parse("`line1\nline2`").characters), "line1 line2")
    }

    func testAgentFileArtifactRequiresNativeStringAndIntegerJSONTokens() throws {
        let root = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: root) }
        // 直接保留 JSON 数字词法；用 Swift 字典再序列化会把 1.0 等夹具先规范成整数。
        func raw(_ bytes: String, caption: String? = #""""#) -> String {
            #"{"delivery":"current_ai_session","type":"file","path":"owned.bin","name":"owned.bin","mime_type":"application/octet-stream","bytes": v"#
                .replacingOccurrences(of: ": v", with: ": " + bytes) +
                (caption.map { ",\"caption\":" + $0 } ?? "") + "}"
        }
        func parse(_ text: String) -> AIAssistantFileArtifact? {
            AIAssistantFileArtifactPolicy.artifact(tool: "agent_send_file", state: "completed",
                output: text, workspacePath: root.path)
        }
        XCTAssertNotNil(parse(raw("1")))
        XCTAssertNotNil(parse(raw("536870912")))
        for bytes in ["0", "-1", "536870913", "true", #""1""#, "1.0", "1e0",
                      "1.0000000000000000001", "536870912.0000000001"] {
            XCTAssertNil(parse(raw(bytes)), "bytes token: " + bytes)
        }
        XCTAssertNil(parse(raw("1", caption: nil)))
        for caption in ["null", "false", "1", "{}", "[]"] {
            XCTAssertNil(parse(raw("1", caption: caption)), "caption token: " + caption)
        }
        let original = raw("1")
        for field in ["delivery", "type", "path", "name", "mime_type", "caption"] {
            let object = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(original.utf8)) as? [String: Any])
            for replacement in [NSNull(), NSNumber(value: 1)] as [Any] {
                var bad = object; bad[field] = replacement
                let data = try JSONSerialization.data(withJSONObject: bad)
                XCTAssertNil(parse(String(decoding: data, as: UTF8.self)), field)
            }
            var missing = object; missing.removeValue(forKey: field)
            XCTAssertNil(parse(String(decoding: try JSONSerialization.data(withJSONObject: missing), as: UTF8.self)), field)
        }
    }
    func testAgentFileArtifactKeepsMetadataAndRechecksFileBeforeOpening() throws {
        let directory = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: directory) }
        let file = directory.appendingPathComponent("报告.pdf")
        let bytes = Data("%PDF-owned".utf8)
        try bytes.write(to: file)
        let value: [String: Any] = ["delivery": "current_ai_session", "type": "file", "path": "报告.pdf",
            "name": "报告.pdf", "mime_type": "application/pdf", "bytes": bytes.count, "caption": "本轮文件"]
        let output = String(decoding: try JSONSerialization.data(withJSONObject: value), as: UTF8.self)
        let artifact = try XCTUnwrap(AIAssistantFileArtifactPolicy.artifact(tool: "agent_send_file",
            state: "completed", output: output, workspacePath: directory.path))
        XCTAssertEqual(artifact.name, "报告.pdf")
        XCTAssertEqual(artifact.caption, "本轮文件")
        XCTAssertEqual(artifact.bytes, Int64(bytes.count))
        XCTAssertEqual(AIAssistantFileArtifactPolicy.existingURL(artifact, workspacePath: directory.path), file)
        try Data("changed length".utf8).write(to: file)
        XCTAssertNil(AIAssistantFileArtifactPolicy.existingURL(artifact, workspacePath: directory.path))
        try FileManager.default.removeItem(at: file)
        XCTAssertNotNil(AIAssistantFileArtifactPolicy.artifact(tool: "agent_send_file",
            state: "completed", output: output, workspacePath: directory.path))
        XCTAssertNil(AIAssistantFileArtifactPolicy.existingURL(artifact, workspacePath: directory.path))
    }

    func testAgentFileArtifactRejectsOtherDeliveryAndWorkspaceEscapes() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        let root = base.appendingPathComponent("workspace")
        try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: base) }
        let outside = base.appendingPathComponent("outside.bin")
        try Data([1]).write(to: outside)
        try FileManager.default.createSymbolicLink(at: root.appendingPathComponent("link.bin"),
                                                   withDestinationURL: outside)
        let original: [String: Any] = ["delivery": "current_ai_session", "type": "file", "path": "inside.bin",
            "name": "inside.bin", "mime_type": "application/octet-stream", "bytes": 1, "caption": ""]
        let output: ([String: Any]) throws -> String = {
            String(decoding: try JSONSerialization.data(withJSONObject: $0), as: UTF8.self)
        }
        for path in ["../outside.bin", outside.path, "link.bin"] {
            var bad = original
            bad["path"] = path
            bad["name"] = (path as NSString).lastPathComponent
            XCTAssertNil(AIAssistantFileArtifactPolicy.artifact(tool: "agent_send_file", state: "completed",
                output: try output(bad), workspacePath: root.path))
        }
        let mutations: [(String, Any)] = [("delivery", "another_session"), ("type", "image"),
            ("bytes", 0), ("bytes", 512 * 1024 * 1024 + 1), ("bytes", true), ("name", "spoofed.exe")]
        for pair in mutations {
            var bad = original
            bad[pair.0] = pair.1
            XCTAssertNil(AIAssistantFileArtifactPolicy.artifact(tool: "agent_send_file", state: "completed",
                output: try output(bad), workspacePath: root.path))
        }
        XCTAssertNil(AIAssistantFileArtifactPolicy.artifact(tool: "another_tool", state: "completed",
            output: try output(original), workspacePath: root.path))
    }

    @MainActor
    func testBundledCodeFaceUsesCompatibleLatinCjkAndBoxWidths() throws {
        // This standalone unit-test bundle has no UIApplication/UIAppFonts
        // launch phase. Register its packaged copy before checking real advances.
        let file = try XCTUnwrap(Bundle(for: Self.self).url(forResource: "SarasaFixedSC-Regular", withExtension: "ttf"))
        if UIFont(name: "Sarasa-Fixed-SC-Regular", size: 20) == nil {
            XCTAssertTrue(CTFontManagerRegisterFontsForURL(file as CFURL, .process, nil))
        }
        let face = try XCTUnwrap(UIFont(name: "Sarasa-Fixed-SC-Regular", size: 20))
        let width: (String) -> CGFloat = { text in
            (text as NSString).size(withAttributes: [.font: face]).width
        }
        let cell = width("M")
        XCTAssertGreaterThan(cell, 0)
        for glyph in [" ", "-", "|", "┌", "─", "│", "┐", "┴", "┘", "▼", "►", "◄"] {
            XCTAssertEqual(width(glyph), cell, accuracy: 0.25, "Code advance: \(glyph)")
        }
        XCTAssertEqual(width("中"), cell * 2, accuracy: 0.25)
        XCTAssertEqual(width("路径"), cell * 4, accuracy: 0.25)
    }

    func testInlineHtmlBreaksKeepMarkupLiteralsAndStyles() {
        let source = "**Expected**:<br>320x180<br><br>details<br/>next<br />last<BR>end"
        let parsed = MarkdownInlinePresentation.parse(source)
        XCTAssertEqual(String(parsed.characters), "Expected:\n320x180\n\ndetails\nnext\nlast\nend")
        XCTAssertTrue(parsed.runs.first?.inlinePresentationIntent?.contains(.stronglyEmphasized) == true)
        let literals = "`<br>` \\<br> &lt;br&gt; <!-- <br> --> <span title=\"<br>\">x</span>"
        XCTAssertEqual(String(MarkdownInlinePresentation.parse(literals).characters),
                       "<br> <br> <br> <!-- <br> --> <span title=\"<br>\">x</span>")
        XCTAssertEqual(String(MarkdownInlinePresentation.parse("a<br><em>b</em>").characters),
                       "a\n<em>b</em>")
        XCTAssertEqual(String(MarkdownInlinePresentation.parse("**a<br>b**").characters), "a\nb")
    }

    func testScreenshotRecencyRejectsOldOrMissingPhotoAssets() {
        let screenshotDate = Date(timeIntervalSince1970: 1_000)
        XCTAssertTrue(RemoteIMScreenshotRecencyPolicy.accepts(
            creationDate: screenshotDate.addingTimeInterval(-2),
            screenshotDate: screenshotDate
        ))
        XCTAssertTrue(RemoteIMScreenshotRecencyPolicy.accepts(
            creationDate: screenshotDate.addingTimeInterval(2),
            screenshotDate: screenshotDate
        ))
        XCTAssertFalse(RemoteIMScreenshotRecencyPolicy.accepts(
            creationDate: screenshotDate.addingTimeInterval(-4),
            screenshotDate: screenshotDate
        ))
        XCTAssertFalse(RemoteIMScreenshotRecencyPolicy.accepts(
            creationDate: nil,
            screenshotDate: screenshotDate
        ))
    }

    func testActivityDurationUsesMinutesAfterSixtySeconds() {
        XCTAssertEqual(RemoteIMActivityDurationFormatter.text(seconds: 0), "0秒")
        XCTAssertEqual(RemoteIMActivityDurationFormatter.text(seconds: 59), "59秒")
        XCTAssertEqual(RemoteIMActivityDurationFormatter.text(seconds: 60), "1分0秒")
        XCTAssertEqual(RemoteIMActivityDurationFormatter.text(seconds: 62), "1分2秒")
        XCTAssertEqual(RemoteIMActivityDurationFormatter.text(seconds: 417), "6分57秒")
    }

    @MainActor
    func testMessageClipboardPublishesPlainTextForOtherApps() async throws {
        // Exercise the same item-provider API as a receiving editor without
        // reading or replacing anything on the user's general pasteboard.
        let name = UIPasteboard.Name(rawValue: "maichat-clipboard-test-\(UUID())")
        let pasteboard = try XCTUnwrap(UIPasteboard(name: name, create: true))
        defer { UIPasteboard.remove(withName: name) }
        pasteboard.string = "previous"
        let copied = "    第一行 👩🏽‍💻\n\t第二行  \n"
        RemoteIMClipboard.writeText(copied, to: pasteboard)

        XCTAssertTrue(pasteboard.hasStrings)
        XCTAssertEqual(pasteboard.strings, [copied])
        XCTAssertEqual(pasteboard.itemProviders.count, 1)
        let provider = try XCTUnwrap(pasteboard.itemProviders.first)
        XCTAssertTrue(provider.hasItemConformingToTypeIdentifier(UTType.plainText.identifier))
        XCTAssertTrue(provider.canLoadObject(ofClass: NSString.self))
        let loaded: String? = await withCheckedContinuation { continuation in
            provider.loadObject(ofClass: NSString.self) { value, _ in
                continuation.resume(returning: value as? String)
            }
        }
        XCTAssertEqual(loaded, copied)
    }

    @MainActor
    func testComposerTextViewCanPasteCopiedMessageText() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("The simulator's general pasteboard cannot reliably drive UITextView.paste")
        #else
        defer { UIPasteboard.general.items = [] }
        let copied = "选择复制的正文"
        RemoteIMClipboard.writeText(copied)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 390, height: 400))
        window.rootViewController = UIViewController()
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        let textView = UITextView()
        window.rootViewController?.view.addSubview(textView)
        XCTAssertTrue(textView.becomeFirstResponder())
        textView.pasteConfiguration = UIPasteConfiguration(
            acceptableTypeIdentifiers: [
                UTType.utf8PlainText.identifier,
                UTType.plainText.identifier,
                UTType.url.identifier,
            ]
        )

        textView.paste(nil)

        XCTAssertEqual(textView.text, copied)
        #endif
    }

    func testAIComposerReturnBuildsTheSubmittedText() {
        XCTAssertEqual(
            AIComposerSubmissionPolicy.submittedText(
                currentText: "hello",
                replacing: NSRange(location: 5, length: 0),
                with: "\n"
            ),
            "hello"
        )
        XCTAssertEqual(
            AIComposerSubmissionPolicy.submittedText(
                currentText: "",
                replacing: NSRange(location: 0, length: 0),
                with: "你好\n"
            ),
            "你好"
        )
        XCTAssertNil(
            AIComposerSubmissionPolicy.submittedText(
                currentText: "hello",
                replacing: NSRange(location: 5, length: 0),
                with: "!"
            )
        )
    }

    @MainActor
    private struct NavigationLifetimeHarness: View {
        @State private var selection: String? = "a"
        var body: some View {
            ChatNavigationHost(root: AnyView(Text("Conversations")),
                detail: selection.map { _ in AnyView(Text(String(repeating: "历史消息\n", count: 100))) },
                selectionID: selection, onPop: { selection = nil })
        }
    }

    @MainActor
    func testRemovingNavigationHostReleasesControllers() async throws {
        for _ in 0..<3 {
            var host: UIHostingController<NavigationLifetimeHarness>? = UIHostingController(
                rootView: NavigationLifetimeHarness())
            let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
            window.rootViewController = host
            window.makeKeyAndVisible()
            try await Task.sleep(for: .milliseconds(150))
            func findNavigation(_ controller: UIViewController) -> ChatNavigationController? {
                if let navigation = controller as? ChatNavigationController { return navigation }
                return controller.children.lazy.compactMap { findNavigation($0) }.first
            }
            weak var navigation = findNavigation(try XCTUnwrap(host))
            XCTAssertNotNil(navigation)
            weak var chat = navigation?.topViewController
            window.isHidden = true
            window.rootViewController = nil
            host = nil
            try await Task.sleep(for: .milliseconds(500))
            XCTAssertNil(navigation, "Removing the SwiftUI navigation host must release its UIKit container")
            XCTAssertNil(chat, "Removed chats must not retain their message graphs")
        }
    }

    @MainActor
    func testNativeBackNavigationKeepsChatUntilPopCompletes() async throws {
        let navigation = ChatNavigationController()
        var popCount = 0
        let root = AnyView(Text("Conversations"))
        navigation.update(root: root, detail: nil, selectionID: nil,
                          onPop: { popCount += 1 }, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        navigation.update(root: root, detail: AnyView(Text("Chat A")), selectionID: "a",
                          onPop: { popCount += 1 }, animated: false)
        try await Task.sleep(for: .milliseconds(100))
        let chat = try XCTUnwrap(navigation.topViewController)
        let arrival = navigation.arrival
        XCTAssertTrue(arrival.hasArrived)
        let gesture = navigation.fullScreenBackGesture
        XCTAssertTrue(gesture.isEnabled)
        XCTAssertTrue(gesture.view === navigation.view)
        XCTAssertTrue(ChatNavigationController.isRightwardBackGesture(CGPoint(x: 300, y: 20)))
        XCTAssertFalse(ChatNavigationController.isRightwardBackGesture(CGPoint(x: 20, y: 300)))
        XCTAssertFalse(ChatNavigationController.isRightwardBackGesture(CGPoint(x: -300, y: 20)))
        XCTAssertEqual(navigation.viewControllers.count, 2)
        navigation.update(root: root, detail: AnyView(Text("Updated Chat A")), selectionID: "a",
                          onPop: { popCount += 1 }, animated: false)
        XCTAssertTrue(navigation.topViewController === chat, "Message updates retain the hosting controller")
        // UIKit 取消转场后仍报告同一个顶层页面，不能因此清空选中会话。
        navigation.navigationController(navigation, didShow: chat, animated: true)
        XCTAssertEqual(popCount, 0)
        XCTAssertTrue(navigation.arrival === arrival, "Cancelled pop must not issue a new entry/scroll intent")
        XCTAssertTrue(navigation.topViewController === chat)
        navigation.popViewController(animated: true)
        try await Task.sleep(for: .milliseconds(700))
        XCTAssertEqual(popCount, 1)
        XCTAssertEqual(navigation.viewControllers.count, 1)
        XCTAssertFalse(navigation.gestureRecognizerShouldBegin(gesture))
    }

    @MainActor
    func testFullScreenBackInteractionCanCancelAndComplete() async throws {
        let navigation = ChatNavigationController()
        var popCount = 0
        navigation.update(root: AnyView(Color.blue), detail: AnyView(Color.white), selectionID: "a",
                          onPop: { popCount += 1 }, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(150))
        let chat = try XCTUnwrap(navigation.topViewController)
        navigation.beginBackInteraction()
        XCTAssertTrue(navigation.arrival.isReturning)
        navigation.updateBackInteraction(progress: 0.4)
        XCTAssertEqual(navigation.transitionCoordinator?.isInteractive, true)
        navigation.endBackInteraction(progress: 0.4, velocity: 0, cancelled: true)
        try await Task.sleep(for: .milliseconds(700))
        XCTAssertTrue(navigation.topViewController === chat)
        XCTAssertFalse(navigation.arrival.isReturning)
        XCTAssertNil(navigation.transitionCoordinator, "Cancelled animation must fully finish")
        XCTAssertEqual(popCount, 0)
        XCTAssertEqual(chat.view.transform, .identity)
        navigation.beginBackInteraction()
        navigation.updateBackInteraction(progress: 0.7)
        navigation.endBackInteraction(progress: 0.7, velocity: 100)
        try await Task.sleep(for: .milliseconds(700))
        XCTAssertEqual(navigation.viewControllers.count, 1)
        XCTAssertEqual(popCount, 1)
        XCTAssertEqual(navigation.topViewController?.view.transform, .identity)
    }

    @MainActor
    func testBackStartsTogetherWithKeyboardDismissal() async throws {
        for cancelled in [true, false] {
            let navigation = ChatNavigationController()
            var popCount = 0
            navigation.update(root: AnyView(Color.blue), detail: AnyView(Color.white), selectionID: "a",
                              onPop: { popCount += 1 }, animated: false)
            let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
            window.rootViewController = navigation
            window.makeKeyAndVisible()
            defer { window.isHidden = true; window.rootViewController = nil }
            try await Task.sleep(for: .milliseconds(100))
            let chat = try XCTUnwrap(navigation.topViewController)
            let input = UITextField(frame: CGRect(x: 0, y: 100, width: 200, height: 44))
            chat.view.addSubview(input)
            input.becomeFirstResponder()
            try await Task.sleep(for: .milliseconds(350))
            XCTAssertTrue(input.isFirstResponder)
            navigation.beginBackInteraction()
            XCTAssertFalse(input.isFirstResponder)
            XCTAssertEqual(navigation.transitionCoordinator?.isInteractive, true,
                "The page must start returning without waiting for keyboardDidHide")
            navigation.updateBackInteraction(progress: 0.7)
            navigation.endBackInteraction(progress: 0.7, velocity: 100, cancelled: cancelled)
            try await Task.sleep(for: .milliseconds(700))
            XCTAssertEqual(navigation.viewControllers.count, cancelled ? 2 : 1)
            XCTAssertEqual(popCount, cancelled ? 0 : 1)
            XCTAssertFalse(navigation.arrival.isReturning)
            XCTAssertNil(navigation.transitionCoordinator)
        }
    }

    @MainActor
    func testBottomBarRemainsPartOfPreviousPageDuringPop() async throws {
        let navigation = ChatNavigationController()
        let probe = HistoryProbe()
        let root = AnyView(VStack(spacing: 0) {
            Text("Conversations").frame(maxWidth: .infinity, maxHeight: .infinity)
            Color.blue.frame(height: 50).background {
                GeometryReader { geometry in
                    Color.clear.onAppear { probe.frames[0] = geometry.frame(in: .global) }
                        .onChange(of: geometry.frame(in: .global)) { probe.frames[0] = $0 }
                }
            }
        })
        navigation.update(root: root, detail: nil, selectionID: nil, onPop: {}, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(150))
        let originalBar = try XCTUnwrap(probe.frames[0])
        let previousPage = try XCTUnwrap(navigation.topViewController)
        navigation.update(root: root, detail: AnyView(Color.white), selectionID: "a",
                          onPop: {}, animated: false)
        try await Task.sleep(for: .milliseconds(100))
        navigation.popViewController(animated: true)
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertNotNil(
            previousPage.view.superview, "Previous page, including its bar, is visible during the transition")
        XCTAssertEqual(try XCTUnwrap(probe.frames[0]).minY, originalBar.minY, accuracy: 1)
        try await Task.sleep(for: .milliseconds(600))
        XCTAssertTrue(navigation.topViewController === previousPage)
        XCTAssertEqual(try XCTUnwrap(probe.frames[0]).minY, originalBar.minY, accuracy: 1,
                       "Completing pop must not insert an outer bar and resize the page")
    }

    @MainActor
    func testNativeBackNavigationHonorsSelectionChangedDuringPop() async throws {
        let navigation = ChatNavigationController()
        var popCount = 0
        let root = AnyView(Text("Conversations"))
        navigation.update(root: root, detail: AnyView(Text("Chat A")), selectionID: "a",
                          onPop: { popCount += 1 }, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(100))
        navigation.popViewController(animated: true)
        navigation.update(root: root, detail: AnyView(Text("Chat B")), selectionID: "b",
                          onPop: { popCount += 1 })
        try await Task.sleep(for: .milliseconds(1200))
        XCTAssertEqual(popCount, 0, "Finishing A's pop must not clear a newly selected B")
        XCTAssertEqual(navigation.viewControllers.count, 2)
        navigation.update(root: root, detail: nil, selectionID: nil,
                          onPop: { popCount += 1 }, animated: false)
        try await Task.sleep(for: .milliseconds(100))
        XCTAssertEqual(navigation.viewControllers.count, 1)
        XCTAssertEqual(popCount, 0, "The header's explicit back does not trigger a duplicate pop callback")
    }

    @MainActor
    func testPositioningExecutesOnceAndHasNoDelayedSecondCommand() async throws {
        let intent = MessageScrollIntent()
        var calls = 0
        intent.schedulePositioning { calls += 1 }
        try await Task.sleep(for: .milliseconds(80))
        XCTAssertEqual(calls, 1)
        try await Task.sleep(for: .milliseconds(80))
        XCTAssertEqual(calls, 1)
        intent.schedulePositioning { calls += 1 }
        intent.userDidScroll()
        try await Task.sleep(for: .milliseconds(80))
        XCTAssertEqual(calls, 1, "A manual drag cancels the pending command")
    }

    @MainActor
    func testLeavingChatCancelsQueuedPositioning() async throws {
        let intent = MessageScrollIntent()
        var calls = 0
        intent.schedulePositioning { calls += 1 }
        intent.cancelPendingPositioning()
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(calls, 0)
    }

    @MainActor
    func testUserScrollCancelsPendingEntryAndSearchPositioningImmediately() {
        let intent = MessageScrollIntent()
        XCTAssertFalse(intent.userBrowsedHistory)
        let entry = intent.beginPositioning()
        XCTAssertTrue(intent.isCurrent(entry))
        intent.userDidScroll()
        XCTAssertFalse(intent.isCurrent(entry))
        XCTAssertTrue(intent.userBrowsedHistory, "Reappearance and late history loads must preserve history reading")
        let explicitJump = intent.beginPositioning()
        XCTAssertTrue(intent.isCurrent(explicitJump), "An explicit new-message/search action remains available")
        intent.userDidScroll()
        XCTAssertFalse(intent.isCurrent(explicitJump))
        XCTAssertFalse(MessageScrollIntent().userBrowsedHistory, "A newly opened conversation starts at latest")
    }

    func testVoiceCancelUsesVisibleTargetRegardlessOfPressOrigin() {
        let cancel = CGRect(x: 100, y: 600, width: 64, height: 90)
        let edit = CGRect(x: 236, y: 600, width: 64, height: 90)
        let point = CGPoint(x: 132, y: 640)
        for originX: CGFloat in [30, 130, 200, 330] {
            XCTAssertEqual(VoiceTranscriptionHitTest.target(
                translation: CGSize(width: point.x - originX, height: -100), location: point,
                cancelFrame: cancel, editFrame: edit), .cancel)
        }
        XCTAssertEqual(VoiceTranscriptionHitTest.target(
            translation: CGSize(width: -30, height: -100), location: CGPoint(x: 260, y: 640),
            cancelFrame: cancel, editFrame: edit), .edit)
        XCTAssertEqual(VoiceTranscriptionHitTest.target(
            translation: .zero, location: CGPoint(x: 195, y: 780),
            cancelFrame: cancel, editFrame: edit), .send)
        XCTAssertEqual(VoiceTranscriptionHitTest.target(
            translation: CGSize(width: -90, height: 0), location: nil,
            cancelFrame: nil, editFrame: nil), .cancel)
        XCTAssertEqual(VoiceTranscriptionHitTest.target(
            translation: CGSize(width: -90, height: 0), location: nil,
            cancelFrame: nil, editFrame: nil, cancelDragDistance: 120), .send)
        XCTAssertEqual(VoiceTranscriptionHitTest.target(
            translation: CGSize(width: -130, height: 0), location: nil,
            cancelFrame: nil, editFrame: nil, cancelDragDistance: 120), .cancel)
    }

    @MainActor
    private final class TrackingScrollView: UIScrollView {
        var trackingForTest = false
        override var isTracking: Bool { trackingForTest || super.isTracking }
    }

    @MainActor
    func testViewportResizeKeepsLatestButDoesNotMoveHistoryReaders() async throws {
        let scroll = TrackingScrollView(frame: CGRect(x: 0, y: 0, width: 390, height: 700))
        scroll.contentSize = CGSize(width: 390, height: 3000)
        scroll.contentOffset.y = 2300
        let marker = UIView()
        scroll.addSubview(marker)
        let coordinator = MessageScrollPositionReader.Coordinator { _ in }
        coordinator.restoreInitialScrollableHistory = true
        coordinator.install(from: marker)
        defer { coordinator.uninstall() }
        // 键盘先打开再关闭，其间没有新消息到达。
        scroll.frame.size.height = 400
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(scroll.contentOffset.y, 2600, accuracy: 1)
        scroll.frame.size.height = 700
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(scroll.contentOffset.y, 2300, accuracy: 1)
        // 输入栏伸缩会经过多个中间布局尺寸。
        for height in [650.0, 550.0, 450.0, 700.0] {
            scroll.frame.size.height = height
            try await Task.sleep(for: .milliseconds(30))
            XCTAssertEqual(scroll.contentOffset.y, 3000 - height, accuracy: 1)
        }
        // 用户明确在读旧历史时，尺寸变化不能把列表跳到最新。
        scroll.trackingForTest = true
        scroll.contentOffset.y = 900
        scroll.trackingForTest = false
        scroll.frame.size.height = 400
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(scroll.contentOffset.y, 900, accuracy: 1)
        scroll.frame.size.height = 700
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(scroll.contentOffset.y, 900, accuracy: 1)
        scroll.contentOffset.y = 2300
        coordinator.allowsBottomFollowing = false
        scroll.frame.size.height = 400
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(
            scroll.contentOffset.y, 2300, accuracy: 1, "Search positioning disables automatic bottom following")
    }

    @MainActor
    func testUserDragCancelsQueuedBottomRestoration() async throws {
        let scroll = UIScrollView(frame: CGRect(x: 0, y: 0, width: 390, height: 700))
        scroll.contentSize = CGSize(width: 390, height: 3000)
        scroll.contentOffset.y = 2300
        let marker = UIView(); scroll.addSubview(marker)
        var restorations = 0
        let coordinator = MessageScrollPositionReader.Coordinator { _ in }
        coordinator.onViewportResizeNeedsBottom = { restorations += 1 }
        coordinator.install(from: marker)
        defer { coordinator.uninstall() }
        scroll.frame.size.height = 400
        coordinator.userDidBeginScrolling()
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(restorations, 0, "A queued layout restore must not fight a new user drag")
        scroll.contentOffset.y = 2600
        scroll.frame.size.height = 500
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(scroll.contentOffset.y, 2500, accuracy: 1,
                       "UIKit may clamp to the new bottom without a second correction")
        XCTAssertLessThanOrEqual(restorations, 1)
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertLessThanOrEqual(restorations, 1)
    }

    @MainActor
    /// 验证最新消息跟随意图在空会话、发送和重新进入之间保持正确。
    /// 消息尚未出现时不滚进空白区域，出现后定位到真实底部。
    func testLatestIntentRestoresBlankEntryAndResumesAfterSending() async throws {
        let scroll = UIScrollView(frame: CGRect(x: 0, y: 0, width: 390, height: 700))
        scroll.contentSize = CGSize(width: 390, height: 3000)
        scroll.contentOffset.y = 3300
        let marker = UIView(frame: CGRect(x: 0, y: 0, width: 390, height: 3000))
        scroll.addSubview(marker)

        let unchanged = UIScrollView(frame: scroll.frame)
        unchanged.contentSize = scroll.contentSize
        unchanged.contentOffset.y = 3300
        let unchangedMarker = UIView(frame: marker.frame)
        unchanged.addSubview(unchangedMarker)
        let unchangedCoordinator = MessageScrollPositionReader.Coordinator { _ in }
        unchangedCoordinator.install(from: unchangedMarker)
        defer { unchangedCoordinator.uninstall() }
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(unchanged.contentOffset.y, 3300, accuracy: 1,
                       "Without initial restoration the loaded conversation stays beyond its rows")
        unchanged.contentOffset.y = 900
        unchanged.contentSize.height = 3200
        try await Task.sleep(for: .milliseconds(30))
        XCTAssertEqual(unchanged.contentOffset.y, 900, accuracy: 1,
                       "A caller without latest intent must keep its older programmatic position")

        let coordinator = MessageScrollPositionReader.Coordinator { _ in }
        coordinator.restoreInitialScrollableHistory = true
        var restorations = 0
        coordinator.onViewportResizeNeedsBottom = { restorations += 1 }
        coordinator.install(from: marker)
        defer { coordinator.uninstall() }
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(scroll.contentOffset.y, 2300, accuracy: 1)
        XCTAssertEqual(restorations, 1)

        coordinator.setAllowsBottomFollowing(false)
        coordinator.userDidBeginScrolling()
        scroll.contentOffset.y = 900
        coordinator.setAllowsBottomFollowing(true)
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(scroll.contentOffset.y, 2300, accuracy: 1,
                       "Sending after browsing history must restore the latest row")
        XCTAssertEqual(restorations, 2)

        let shortScroll = UIScrollView(frame: CGRect(x: 0, y: 0, width: 390, height: 700))
        shortScroll.contentSize = CGSize(width: 390, height: 120)
        let shortMarker = UIView(frame: CGRect(x: 0, y: 0, width: 390, height: 120))
        shortScroll.addSubview(shortMarker)
        let shortCoordinator = MessageScrollPositionReader.Coordinator { _ in }
        shortCoordinator.restoreInitialScrollableHistory = true
        var shortRestorations = 0
        shortCoordinator.onViewportResizeNeedsBottom = { shortRestorations += 1 }
        shortCoordinator.install(from: shortMarker)
        defer { shortCoordinator.uninstall() }
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(shortScroll.contentOffset.y, 0, accuracy: 1)
        XCTAssertEqual(shortRestorations, 0, "Short conversations remain top-aligned")
    }

    @MainActor
    func testMessagesLoadedAfterInitialLayoutPositionAtLatest() async throws {
        let scroll = UIScrollView(frame: CGRect(x: 0, y: 0, width: 390, height: 700))
        scroll.contentSize = CGSize(width: 390, height: 120)
        let marker = UIView(frame: CGRect(x: 0, y: 0, width: 390, height: 120))
        scroll.addSubview(marker)
        let coordinator = MessageScrollPositionReader.Coordinator { _ in }
        coordinator.install(from: marker)
        defer { coordinator.uninstall() }

        scroll.contentSize.height = 3000
        marker.frame.size.height = 3000
        coordinator.setRestoreInitialScrollableHistory(true)
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(scroll.contentOffset.y, 2300, accuracy: 1,
                       "The first loaded long conversation must show its latest message")

        coordinator.setRestoreInitialScrollableHistory(false)
        scroll.contentOffset.y = 0
        scroll.contentSize.height = 120
        marker.frame.size.height = 120
        coordinator.setRestoreInitialScrollableHistory(true)
        try await Task.sleep(for: .milliseconds(60))
        XCTAssertEqual(scroll.contentOffset.y, 0, accuracy: 1,
                       "A short conversation must not create a blank area above its messages")
    }

    @MainActor
    func testLongBubbleContentUsesAvailableWidthInBothDirections() throws {
        for width: CGFloat in [320, 393, 430, 844] {
            for outgoing in [false, true] {
                let frame = try measureBubbleContent(
                    width: width, outgoing: outgoing, shortMessage: false
                )
                XCTAssertEqual(frame.minX, MessageBubbleMetrics.horizontalInset, accuracy: 1)
                XCTAssertEqual(
                    frame.width, width - MessageBubbleMetrics.horizontalInset * 2, accuracy: 1,
                    "Sender identity and opposite-side spacers must not reserve a text column"
                )
            }
        }
    }

    @MainActor
    func testShortBubblesKeepTheirIntrinsicWidthAndDirection() throws {
        for outgoing in [false, true] {
            let frame = try measureBubbleContent(width: 393, outgoing: outgoing, shortMessage: true)
            XCTAssertGreaterThan(frame.width, 20)
            XCTAssertLessThan(frame.width, 120, "Short messages must not become full-width bars")
            if outgoing {
                XCTAssertEqual(frame.maxX, 393 - MessageBubbleMetrics.horizontalInset, accuracy: 1)
            } else {
                XCTAssertEqual(frame.minX, MessageBubbleMetrics.horizontalInset, accuracy: 1)
            }
        }
    }

    @MainActor
    private final class BubbleGeometry {
        var frame: CGRect?
    }

    @MainActor
    private func measureBubbleContent(
        width: CGFloat,
        outgoing: Bool,
        shortMessage: Bool
    ) throws -> CGRect {
        let measured = BubbleGeometry()
        let view = MessageBubbleLayout(isOutgoing: outgoing) {
            Color.blue.frame(width: MessageBubbleMetrics.avatarSize,
                             height: MessageBubbleMetrics.avatarSize)
        } metadata: {
            Text("Sender · 11:04")
        } content: {
            Group {
                if shortMessage {
                    Text("OK").padding(13)
                } else {
                    Color.blue.frame(height: 80)
                }
            }
            .background {
                GeometryReader { geometry in
                    Color.clear
                        .onAppear { measured.frame = geometry.frame(in: .named("bubble-test")) }
                        .onChange(of: geometry.size) { _ in
                            measured.frame = geometry.frame(in: .named("bubble-test"))
                        }
                }
            }
        }
        .padding(.horizontal, MessageBubbleMetrics.horizontalInset)
        .coordinateSpace(name: "bubble-test")
        .frame(width: width, height: 240, alignment: .topLeading)
        .ignoresSafeArea()
        let controller = UIHostingController(rootView: view)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: width, height: 300))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        defer {
            window.isHidden = true
            window.rootViewController = nil
        }
        controller.view.setNeedsLayout()
        controller.view.layoutIfNeeded()
        let deadline = Date().addingTimeInterval(2)
        while measured.frame == nil, Date() < deadline {
            RunLoop.main.run(until: Date().addingTimeInterval(0.01))
        }
        return try XCTUnwrap(measured.frame, "The rendered content geometry must be observed")
    }

    @MainActor
    func testLongMessageRowContainsAllParagraphsUnderConstrainedProposal() async throws {
        let probe = HistoryProbe()
        let message = MessageBubbleLayout(isOutgoing: false) {
            Color.green.frame(width: 28, height: 28)
        } metadata: { Text("好友 · 12:24") } content: {
            VStack(alignment: .leading, spacing: 12) {
                ForEach(0..<12) { index in
                    Text(String(repeating: "长消息段落 \(index) Commit: 4fe4127c6f71a9e 链接与正文。", count: 5))
                        .fixedSize(horizontal: false, vertical: true)
                        .background {
                            GeometryReader { geometry in
                                Color.clear.onAppear { probe.frames[index] = geometry.frame(in: .named("row")) }
                            }
                        }
                }
            }
        }
        .background {
            GeometryReader { geometry in
                Color.clear.onAppear { probe.frames[-1] = geometry.frame(in: .named("row")) }
            }
        }
        .coordinateSpace(name: "row")
        .frame(width: 393, height: 500, alignment: .topLeading)
        let controller = UIHostingController(rootView: message)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller; window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        controller.view.layoutIfNeeded()
        try await Task.sleep(for: .milliseconds(150))
        let row = try XCTUnwrap(probe.frames[-1])
        for i in 0..<12 {
            let paragraph = try XCTUnwrap(probe.frames[i])
            XCTAssertLessThanOrEqual(paragraph.maxY, row.maxY + 1, "Painted text must fit its row's measured height")
            if i > 0 {
                XCTAssertGreaterThanOrEqual(paragraph.minY, try XCTUnwrap(probe.frames[i - 1]).maxY,
                    "Paragraphs must not overlap even under a short layout proposal")
            }
        }
    }

    private struct HistoryItem: Identifiable { let id: Int }

    @MainActor
    private final class HistoryModel: ObservableObject {
        @Published var locallyQueuedMessageID: Int?
        @Published var viewportHeight: CGFloat = 640
        @Published var expandedRows = false
        @Published var items: [HistoryItem]
        init(_ range: Range<Int>) { items = range.map(HistoryItem.init) }
    }

    @MainActor
    private final class HistoryProbe {
        var mounted = Set<Int>()
        var frames: [Int: CGRect] = [:]
        var proxy: ScrollViewProxy?
        var nearBottom: Bool?
    }

    @MainActor
    private struct HistoryHarness: View {
        @ObservedObject var model: HistoryModel
        let probe: HistoryProbe
        var followsLatest = true
        var body: some View {
            ScrollViewReader { proxy in
                ScrollView {
                    VStack(spacing: 14) {
                        MessageHistoryStack(items: model.items) { item in
                            Text(String(repeating: "Markdown line \(item.id)\n", count: abs(item.id) % 5 + 1))
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .background {
                                    GeometryReader { geometry in
                                        Color.clear.onAppear {
                                            probe.mounted.insert(item.id)
                                            probe.frames[item.id] = geometry.frame(in: .named("history-test"))
                                        }.onChange(of: geometry.frame(in: .named("history-test"))) { frame in
                                            probe.frames[item.id] = frame
                                        }
                                    }
                                }
                                .id(item.id)
                        }
                        Color.clear.frame(height: 1).id("bottom")
                            .background(MessageScrollPositionReader(
                                restoreInitialScrollableHistory: followsLatest && !model.items.isEmpty,
                                allowsBottomFollowing: followsLatest
                            ) { probe.nearBottom = $0 })
                    }
                }
                .onAppear { probe.proxy = proxy }
                .onChange(of: model.items.last?.id) { _ in
                    // 与 MessageListView 布局结束后的唯一出站位置保持一致。
                    DispatchQueue.main.async {
                        proxy.scrollTo("bottom", anchor: .bottom)
                    }
                }
            }
            .coordinateSpace(name: "history-test")
            .frame(width: 393, height: model.viewportHeight)
            .ignoresSafeArea()
        }
    }

    @MainActor
    private struct AIEntryHarness: View {
        @ObservedObject var model: HistoryModel
        let probe: HistoryProbe

        var body: some View {
            ScrollView {
                VStack(alignment: .leading, spacing: 24) {
                    if !model.items.isEmpty {
                        LazyVStack(alignment: .leading, spacing: 24) {
                            ForEach(model.items) { item in
                                Text(String(repeating: "AI message \(item.id)\n", count: 5))
                                    .frame(maxWidth: .infinity, alignment: .leading)
                                    .onAppear { probe.mounted.insert(item.id) }
                            }
                        }
                    }
                    Color.clear.frame(height: 1)
                        .background(MessageScrollPositionReader(
                            restoreInitialScrollableHistory: !model.items.isEmpty
                        ) { probe.nearBottom = $0 })
                }
                .padding(18)
            }
            .frame(width: 393, height: 640)
        }
    }

    @MainActor
    func testAIHistoryMountsBottomMarkerOutsideLazyRows() async throws {
        let model = HistoryModel(0..<100)
        let probe = HistoryProbe()
        let host = UIHostingController(rootView: AIEntryHarness(model: model, probe: probe))
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = host
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertEqual(probe.nearBottom, true)
        XCTAssertTrue(probe.mounted.contains(99),
                      "The latest lazy row must become visible on first entry")
    }

    @MainActor
    private struct EntryHistoryHarness: View {
        @ObservedObject var model: HistoryModel
        @EnvironmentObject var arrival: ChatNavigationArrival
        let intent: MessageScrollIntent
        let probe: HistoryProbe
        var performsExplicitPositioning = true
        var linesPerMessage = 4

        var body: some View {
            let messages = model.items
            let displayedSendID = model.locallyQueuedMessageID.flatMap { id in
                messages.contains(where: { $0.id == id }) ? id : nil
            }
            return ScrollViewReader { proxy in
                ScrollView {
                    VStack(spacing: 14) {
                        MessageHistoryStack(items: messages) { item in
                            Text(String(repeating: "消息 \(item.id)\n",
                                        count: model.expandedRows ? 30 : linesPerMessage))
                                .frame(maxWidth: .infinity, alignment: .leading)
                                .background {
                                    GeometryReader { geometry in
                                        Color.clear.onAppear {
                                            probe.frames[item.id] = geometry.frame(in: .named("entry"))
                                        }.onChange(of: geometry.frame(in: .named("entry"))) {
                                            probe.frames[item.id] = $0
                                        }
                                    }
                                }.id(item.id)
                        }
                        Color.clear.frame(height: 1).id("bottom")
                            .background(MessageScrollPositionReader(
                                restoreInitialScrollableHistory: !messages.isEmpty,
                                allowsBottomFollowing: !intent.userBrowsedHistory,
                                onUserScroll: { intent.userDidScroll() }
                            ) { probe.nearBottom = $0 })
                    }
                }
                .modifier(MessageInitialScrollAnchor())
                .coordinateSpace(name: "entry")
                .onAppear {
                    probe.proxy = proxy
                    if performsExplicitPositioning && MessageInitialScrollAnchor.requiresDeferredPositioning
                        && !intent.userBrowsedHistory, let latestID = messages.last?.id {
                        intent.positionAtBottom(proxy: proxy, id: latestID)
                    }
                }
                .onChange(of: displayedSendID) { targetID in
                    guard let targetID else { return }
                    intent.positionAtBottom(proxy: proxy, id: targetID)
                }
                .onChange(of: arrival.hasArrived) { arrived in
                    if performsExplicitPositioning && MessageInitialScrollAnchor.requiresDeferredPositioning && arrived
                        && !intent.userBrowsedHistory, let latestID = messages.last?.id {
                        intent.positionAtBottom(proxy: proxy, id: latestID)
                    }
                }
            }
        }
    }

    @MainActor
    func testLocalSendPositionsItsRowButIncomingAndReceiptKeepHistory() async throws {
        let model = HistoryModel(0..<5), probe = HistoryProbe(), intent = MessageScrollIntent()
        let controller = UIHostingController(rootView: EntryHistoryHarness(
            model: model, intent: intent, probe: probe,
            performsExplicitPositioning: false, linesPerMessage: 12).environmentObject(ChatNavigationArrival()))
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        controller.view.layoutIfNeeded()
        try await Task.sleep(for: .milliseconds(150))
        probe.proxy?.scrollTo(2, anchor: .center)
        intent.userDidScroll()
        try await Task.sleep(for: .milliseconds(150))
        let historyY = try XCTUnwrap(probe.frames[2]).minY
        model.items.append(HistoryItem(id: 5)) // Incoming: no local send event.
        try await Task.sleep(for: .milliseconds(150))
        XCTAssertEqual(try XCTUnwrap(probe.frames[2]).minY, historyY, accuracy: 2)

        model.items.append(HistoryItem(id: 6)) // Local pending message, before receipt.
        model.locallyQueuedMessageID = 6
        try await Task.sleep(for: .milliseconds(200))
        let sent = try XCTUnwrap(probe.frames[6])
        XCTAssertGreaterThan(sent.maxY, 0)
        XCTAssertLessThanOrEqual(sent.maxY, controller.view.bounds.height + 1)

        probe.proxy?.scrollTo(3, anchor: .center)
        intent.userDidScroll()
        try await Task.sleep(for: .milliseconds(150))
        let afterSendHistoryY = try XCTUnwrap(probe.frames[3]).minY
        model.objectWillChange.send() // Delivery receipt refreshes without another queue event.
        model.items.append(HistoryItem(id: 7))
        try await Task.sleep(for: .milliseconds(150))
        XCTAssertEqual(try XCTUnwrap(probe.frames[3]).minY, afterSendHistoryY, accuracy: 2)
        model.locallyQueuedMessageID = 999 // A send to a different conversation.
        try await Task.sleep(for: .milliseconds(150))
        XCTAssertEqual(try XCTUnwrap(probe.frames[3]).minY, afterSendHistoryY, accuracy: 2)
    }

    @MainActor
    func testLocalSendReachesNewRowFromLongHistory() async throws {
        let model = HistoryModel(0..<350), probe = HistoryProbe(), intent = MessageScrollIntent()
        let controller = UIHostingController(rootView: EntryHistoryHarness(
            model: model, intent: intent, probe: probe,
            performsExplicitPositioning: false).environmentObject(ChatNavigationArrival()))
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        controller.view.layoutIfNeeded()
        try await Task.sleep(for: .milliseconds(200))
        probe.proxy?.scrollTo(100, anchor: .center)
        intent.userDidScroll()
        try await Task.sleep(for: .milliseconds(200))
        model.items.append(HistoryItem(id: 350))
        model.locallyQueuedMessageID = 350
        try await Task.sleep(for: .milliseconds(250))
        let sent = try XCTUnwrap(probe.frames[350])
        XCTAssertGreaterThan(sent.maxY, 0)
        XCTAssertLessThanOrEqual(sent.maxY, controller.view.bounds.height + 1)
    }

    @MainActor
    func testFirstLayoutStartsAtLatestWithoutAnAfterAppearanceJump() async throws {
        let model = HistoryModel(0..<350), probe = HistoryProbe()
        let controller = UIHostingController(rootView: EntryHistoryHarness(
            model: model, intent: MessageScrollIntent(), probe: probe,
            performsExplicitPositioning: false).environmentObject(ChatNavigationArrival()))
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        controller.view.layoutIfNeeded()
        try await Task.sleep(for: .milliseconds(100))
        let last = try XCTUnwrap(probe.frames[349])
        XCTAssertGreaterThan(last.maxY, 0)
        XCTAssertLessThanOrEqual(last.maxY, controller.view.bounds.height + 1,
            "The first layout must start at the latest message without a deferred scrollTo")
    }

    @MainActor
    func testAnimatedEntryPositionsLatestAndCancelledReturnKeepsHistory() async throws {
        let navigation = ChatNavigationController()
        let root = AnyView(Text("Conversations"))
        navigation.update(root: root, detail: nil, selectionID: nil, onPop: {}, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        let model = HistoryModel(0..<350), probe = HistoryProbe(), intent = MessageScrollIntent()
        let detail = AnyView(EntryHistoryHarness(model: model, intent: intent, probe: probe))
        navigation.update(root: root, detail: detail, selectionID: "a", onPop: {})
        try await Task.sleep(for: .milliseconds(900))
        XCTAssertTrue(navigation.arrival.hasArrived)
        let last = try XCTUnwrap(probe.frames[349])
        XCTAssertGreaterThan(last.maxY, 0)
        XCTAssertLessThanOrEqual(last.maxY, navigation.view.bounds.height + 1)
        intent.userDidScroll()
        probe.proxy?.scrollTo(100, anchor: .center)
        try await Task.sleep(for: .milliseconds(300))
        let history = try XCTUnwrap(probe.frames[100])
        XCTAssertGreaterThan(history.maxY, 0)
        XCTAssertLessThan(history.minY, navigation.view.bounds.height)
        // UIKit 取消返回后重新显示同一控制器，以及晚到的消息，
        // 都不能再次触发到达定位或移动正在阅读的历史。
        navigation.navigationController(
            navigation, didShow: try XCTUnwrap(navigation.topViewController), animated: true)
        model.items.append(HistoryItem(id: 350))
        navigation.update(root: root, detail: detail, selectionID: "a", onPop: {})
        try await Task.sleep(for: .milliseconds(300))
        XCTAssertEqual(try XCTUnwrap(probe.frames[100]).minY, history.minY, accuracy: 2)
    }

    @MainActor
    func testReenterLongHistoryShowsLatestRowPromptly() async throws {
        let navigation = ChatNavigationController()
        let root = AnyView(Text("Conversations"))
        navigation.update(root: root, detail: nil, selectionID: nil, onPop: {}, animated: false)
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = navigation
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        let model = HistoryModel(0..<80)

        for attempt in 0..<2 {
            let probe = HistoryProbe()
            model.expandedRows = false
            let detail = AnyView(EntryHistoryHarness(
                model: model, intent: MessageScrollIntent(), probe: probe,
                linesPerMessage: 1
            ))
            navigation.update(root: root, detail: detail, selectionID: "long-history",
                              onPop: {}, animated: false)
            try await Task.sleep(for: .milliseconds(150))
            model.expandedRows = true
            try await Task.sleep(for: .milliseconds(750))
            let latest = try XCTUnwrap(probe.frames[79],
                                       "The latest row must mount on entry \(attempt + 1)")
            XCTAssertGreaterThan(latest.maxY, 0)
            XCTAssertLessThan(latest.minY, navigation.view.bounds.height,
                              "Long history must not leave a blank viewport")
            func findScroll(_ view: UIView) -> UIScrollView? {
                if let scroll = view as? UIScrollView { return scroll }
                for child in view.subviews {
                    if let scroll = findScroll(child) { return scroll }
                }
                return nil
            }
            let scroll = findScroll(navigation.view)
            XCTAssertEqual(probe.nearBottom, true,
                """
                Late row growth must keep the visible conversation at its latest message. latest=\(latest) \
                offset=\(String(describing: scroll?.contentOffset)) \
                content=\(String(describing: scroll?.contentSize)) \
                viewport=\(String(describing: scroll?.bounds))
                """
            )
            navigation.update(root: root, detail: nil, selectionID: nil,
                              onPop: {}, animated: false)
            try await Task.sleep(for: .milliseconds(100))
        }
    }

    @MainActor
    func testShortConversationStartsAtTheTopInsteadOfLeavingABlankScreen() async throws {
        let model = HistoryModel(0..<2), probe = HistoryProbe()
        let controller = UIHostingController(
            rootView: EntryHistoryHarness(
                model: model,
                intent: MessageScrollIntent(),
                probe: probe,
                performsExplicitPositioning: false,
                linesPerMessage: 2
            ).environmentObject(ChatNavigationArrival())
        )
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller
        window.makeKeyAndVisible()
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(150))

        XCTAssertEqual(try XCTUnwrap(probe.frames[0]).minY, 0, accuracy: 2)
        XCTAssertLessThan(try XCTUnwrap(probe.frames[1]).maxY, 320)
    }

    @MainActor
    private func historyWindow(_ model: HistoryModel, _ probe: HistoryProbe,
                               followsLatest: Bool = true) -> UIWindow {
        let controller = UIHostingController(
            rootView: HistoryHarness(model: model, probe: probe, followsLatest: followsLatest)
        )
        let window = UIWindow(frame: CGRect(x: 0, y: 0, width: 393, height: 640))
        window.rootViewController = controller; window.makeKeyAndVisible()
        controller.view.layoutIfNeeded()
        return window
    }

    @MainActor
    func testSingleHistoryPageDoesNotMountEveryOffscreenRow() async throws {
        // 报告中的会话已加载 56 条消息；首个历史页同样要保持合理负载，
        // 不能只针对超过 350 行的会话优化。
        let model = HistoryModel(0..<56), probe = HistoryProbe()
        let window = historyWindow(model, probe)
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(250))
        print("single-page mounted=\(probe.mounted.count)")
        XCTAssertLessThan(probe.mounted.count, 35,
            "Most of a history page must remain unmounted outside the viewport")
    }

    @MainActor
    func testHistoryRenderingIsBoundedAndLatestRowRemainsReachable() async throws {
        for count in [350, 1000] {
            let probe = HistoryProbe(), model = HistoryModel(0..<count)
            // 测试像实际搜索一样，直接驱动 ScrollViewReader 定位到旧行与新行。
            // 产品界面进入搜索后会关闭自动跟随最新消息。
            let window = historyWindow(model, probe, followsLatest: false)
            defer { window.isHidden = true; window.rootViewController = nil }
            try await Task.sleep(for: .milliseconds(250))
            print("history initial loaded=\(count) mounted=\(probe.mounted.count)")
            XCTAssertLessThan(probe.mounted.count, 150, "Offscreen history must not mount every loaded row")
            probe.proxy?.scrollTo(model.items.last!.id, anchor: .bottom)
            try await Task.sleep(for: .milliseconds(200))
            probe.proxy?.scrollTo(model.items.last!.id, anchor: .bottom)
            try await Task.sleep(for: .milliseconds(200))
            let lastFrame = try XCTUnwrap(probe.frames[count - 1])
            XCTAssertGreaterThan(lastFrame.maxY, 0)
            XCTAssertLessThanOrEqual(lastFrame.maxY, 641, "Latest row must be visible without user dragging")
            XCTAssertLessThan(probe.mounted.count, 180)
            // 懒排版栈曾在真实末行之外保留估计 contentSize。
            // 可见性由上面的真实行矩形判断；旧的“接近底部”估计不再驱动 App 滚动。
            print("history after bottom loaded=\(count) mounted=\(probe.mounted.count)")
            probe.proxy?.scrollTo(count / 2, anchor: .center)
            try await Task.sleep(for: .milliseconds(250))
            let target = try XCTUnwrap(probe.frames[count / 2])
            XCTAssertGreaterThan(target.maxY, 0)
            XCTAssertLessThan(target.minY, 640, "Search jump must materialize its older target")
            XCTAssertLessThan(probe.mounted.count, 200)
        }
    }

    @MainActor
    func testLazyHistoryStaysAtBottomAcrossKeyboardSizedChanges() async throws {
        let model = HistoryModel(0..<350), probe = HistoryProbe()
        let window = historyWindow(model, probe)
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(250))
        for _ in 0..<2 {
            probe.proxy?.scrollTo(model.items.last!.id, anchor: .bottom)
            try await Task.sleep(for: .milliseconds(200))
        }
        for height: CGFloat in [350, 640, 400, 640] {
            model.viewportHeight = height
            try await Task.sleep(for: .milliseconds(250))
            let last = try XCTUnwrap(probe.frames[349])
            XCTAssertGreaterThan(last.maxY, 0)
            XCTAssertLessThanOrEqual(last.maxY, height + 1)
            func findScroll(_ view: UIView) -> UIScrollView? {
                if let scroll = view as? UIScrollView { return scroll }
                for child in view.subviews {
                    if let scroll = findScroll(child) { return scroll }
                }
                return nil
            }
            let scroll = findScroll(window)
            XCTAssertEqual(probe.nearBottom, true,
                """
                height=\(height) last=\(last) offset=\(String(describing: scroll?.contentOffset)) \
                content=\(String(describing: scroll?.contentSize))
                """
            )
        }
    }

    @MainActor
    func testRepeatedSendsAndComposerResizesSettleAtLatest() async throws {
        let model = HistoryModel(0..<90), probe = HistoryProbe()
        let window = historyWindow(model, probe)
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(250))
        for _ in 0..<2 {
            probe.proxy?.scrollTo(model.items.last!.id, anchor: .bottom)
            try await Task.sleep(for: .milliseconds(150))
        }
        for id in 90..<100 {
            model.items.append(HistoryItem(id: id))
            model.viewportHeight = id % 2 == 0 ? 350 : 640
            try await Task.sleep(for: .milliseconds(200))
            XCTAssertEqual(probe.nearBottom, true)
        }
        let settled = try XCTUnwrap(probe.frames[99])
        try await Task.sleep(for: .milliseconds(300))
        let later = try XCTUnwrap(probe.frames[99])
        XCTAssertEqual(
            later.minY, settled.minY, accuracy: 1, "No self-sustaining scroll/layout oscillation after sending stops")
    }

    @MainActor
    func testHistoryPrependKeepsTheOldFirstRowAsAnAnchor() async throws {
        let model = HistoryModel(0..<50), probe = HistoryProbe()
        let window = historyWindow(model, probe)
        defer { window.isHidden = true; window.rootViewController = nil }
        try await Task.sleep(for: .milliseconds(200))
        probe.proxy?.scrollTo(0, anchor: .top)
        try await Task.sleep(for: .milliseconds(150))
        model.items = (-50..<50).map(HistoryItem.init)
        try await Task.sleep(for: .milliseconds(150))
        probe.proxy?.scrollTo(0, anchor: .top)
        try await Task.sleep(for: .milliseconds(250))
        XCTAssertEqual(try XCTUnwrap(probe.frames[0]).minY, 0, accuracy: 2)
        probe.proxy?.scrollTo(-50, anchor: .top)
        try await Task.sleep(for: .milliseconds(250))
        XCTAssertEqual(try XCTUnwrap(probe.frames[-50]).minY, 0, accuracy: 2)
    }

    func testStudioPreviewParsesBeforeTruncationAndPreservesFileLabels() {
        typealias Source = MarkdownConversationPreview.Source
        XCTAssertEqual(Source.markdown("**协作方发来的任务**，进入 `main`，查看 [更新](https://example.invalid)").summary,
                       "协作方发来的任务，进入 main，查看 更新")
        XCTAssertEqual(Source.literal("[文件] **raw**.md").summary, "[文件] **raw**.md")
        XCTAssertEqual(Source.markdown("**" + String(repeating: "长", count: 200) + "**").summary,
                       String(repeating: "长", count: 160) + "…")
    }

    func testConversationPreviewUsesReadableMarkdownText() {
        let cases: [(String, String)] = [
            ("## 标题\n\n**重点** 与 `code`", "标题 重点 与 code"),
            ("[文档](https://example.com) 与 ~~旧版~~", "文档 与 旧版"),
            ("```cpp\na*b*c\npath_with_under_score\n```", "a*b*c path_with_under_score"),
            ("> [!TIP]\n> 使用 **独立目录**", "建议：使用 独立目录"),
            ("- [x] 完成\n- [ ] 待办", "☑ 完成 ☐ 待办"),
            ("| A | B |\n|---|---|\n|1|2|", "A B 1 2"),
            ("[文档][ref]\n\n[ref]: https://example.com", "文档"),
            ("![替代文字](https://example.com/a.png)", "替代文字"),
            ("`**literal**` 与 `a_b`", "**literal** 与 a_b"),
            ("```text\n> [!TIP]\n```", "> [!TIP]"),
            ("> `[!TIP]`", "[!TIP]"),
            ("## 标题\r\n\r\n下一段", "标题 下一段")
        ]
        for (source, expected) in cases {
            XCTAssertEqual(MarkdownConversationPreview.plainText(source), expected, source)
            // 重复刷新列表应复用同一份缓存呈现结果。
            XCTAssertEqual(MarkdownConversationPreview.plainText(source), expected, source)
        }
    }

    func testConversationPreviewDoesNotModifyMessagesOrAttachments() {
        var message = RemoteIMMessage(fromUserID: "a", toUserID: "b", text: "## **原文**",
                                      direction: .incoming, status: .received, createdAt: Date())
        XCTAssertEqual(MarkdownConversationPreview.text(for: message), "原文")
        XCTAssertEqual(message.text, "## **原文**")
        message.text = "**更新**"
        XCTAssertEqual(MarkdownConversationPreview.text(for: message), "更新")
        XCTAssertEqual(MarkdownConversationPreview.text(for: nil), "暂无消息")
        let attachment = RemoteIMMessage(fromUserID: "a", toUserID: "b", text: "[文件消息] **report**.md",
            fileAttachment: RemoteIMFileAttachment(
                localFilePath: "/tmp/report.md", fileName: "report.md", mimeType: "text/markdown"),
            direction: .incoming, status: .received, createdAt: Date())
        XCTAssertEqual(MarkdownConversationPreview.text(for: attachment), attachment.text)
    }

    func testConversationPreviewClampsAtWholeEmojiBoundaries() {
        let emoji = "👨‍👩‍👧‍👦"
        XCTAssertEqual(MarkdownConversationPreview.plainText(String(repeating: emoji, count: 170)),
                       String(repeating: emoji, count: 160) + "…")
        XCTAssertLessThanOrEqual(
            MarkdownConversationPreview.plainText(String(repeating: "长", count: 100_000)).count, 161)
        XCTAssertEqual(MarkdownConversationPreview.plainText("---"), "")
    }

    func testInlineCodeStylesEveryRangeAndPreservesOtherTextAndLinks() throws {
        let source = try AttributedString(markdown: "`one` plain `two` **`three`** [link](https://example.com)")
        let styled = MarkdownInlineStyling.apply(to: source)
        XCTAssertEqual(String(styled.characters), String(source.characters))
        var codeTexts: [String] = []
        for run in styled.runs {
            if run.inlinePresentationIntent?.contains(.code) == true {
                codeTexts.append(String(styled[run.range].characters))
                XCTAssertEqual(run.font, MarkdownInlineStyling.codeFont)
                XCTAssertEqual(run.foregroundColor, MarkdownInlineStyling.codeForeground)
                XCTAssertNil(run.backgroundColor)
            } else {
                XCTAssertNil(run.backgroundColor)
                XCTAssertNil(run.font)
            }
        }
        XCTAssertEqual(codeTexts, ["one", "two", "three"])
        XCTAssertTrue(styled.runs.contains { $0.link == URL(string: "https://example.com") })
        XCTAssertTrue(styled.runs.contains { $0.inlinePresentationIntent?.contains(.stronglyEmphasized) == true })
        XCTAssertTrue(source.runs.allSatisfy { $0.backgroundColor == nil })
    }

    func testAdjacentCodeRangesCanMergeWithoutSkippingLaterRanges() throws {
        var first = try AttributedString(markdown: "`one`")
        first.foregroundColor = .red
        var second = try AttributedString(markdown: "`two`")
        second.foregroundColor = .blue
        let source = first + second + AttributedString(" plain ") + (try AttributedString(markdown: "`three`"))
        XCTAssertEqual(String(source.characters), "onetwo plain three")
        let styled = MarkdownInlineStyling.apply(to: source)
        XCTAssertEqual(String(styled.characters), "onetwo plain three")
        let codeRuns = styled.runs.filter { $0.inlinePresentationIntent?.contains(.code) == true }
        XCTAssertEqual(codeRuns.map { String(styled[$0.range].characters) }.joined(), "onetwothree")
        for run in codeRuns {
            XCTAssertEqual(run.font, MarkdownInlineStyling.codeFont)
            XCTAssertEqual(run.foregroundColor, MarkdownInlineStyling.codeForeground)
            XCTAssertNil(run.backgroundColor)
        }
    }

    func testCalloutMarkerCaseAndTrailingHorizontalWhitespace() {
        for marker in ["[!Note] ", "[!note]\t", " [!NOTE]  "] {
            let quote = MarkdownQuotePresentation(marker + "\r\n正文")
            XCTAssertEqual(quote.kind, .note)
            XCTAssertEqual(quote.text, "正文")
        }
        XCTAssertNil(MarkdownQuotePresentation("[!Note]  同行正文").kind)
    }

    func testFiveCalloutsRetainBodyFormatting() {
        for kind in MarkdownQuotePresentation.Kind.allCases {
            let quote = MarkdownQuotePresentation("[!\(kind.rawValue)]\n**重点** 与 `code`\n下一行")
            XCTAssertEqual(quote.kind, kind)
            XCTAssertEqual(quote.text, "**重点** 与 `code`\n下一行")
            XCTAssertFalse(kind.title.isEmpty)
        }
    }

    func testUnknownInlineAndOrdinaryQuotesRemainLiteral() {
        for text in ["[!UNKNOWN]\n正文", "文字 [!NOTE]", "`[!WARNING]`", "[!TIP] 不独占一行", "普通引用"] {
            let quote = MarkdownQuotePresentation(text)
            XCTAssertNil(quote.kind)
            XCTAssertEqual(quote.text, text)
        }
    }

    func testEmptyCalloutAndCRLFMarker() {
        XCTAssertEqual(MarkdownQuotePresentation("[!NOTE]").text, "")
        XCTAssertEqual(MarkdownQuotePresentation("[!NOTE]\r\n正文").kind, .note)
        XCTAssertEqual(MarkdownQuotePresentation("[!TIP]\r\n第一行\n第二行\r\n第三行").text,
                       "第一行\n第二行\n第三行")
    }

    func testTaskMarkersDoNotConsumeBodyMarkdown() {
        XCTAssertEqual(MarkdownTaskPresentation.parse("[ ] **待办**")?.checked, false)
        XCTAssertEqual(MarkdownTaskPresentation.parse("[x] `done`")?.text, "`done`")
        XCTAssertEqual(MarkdownTaskPresentation.parse("[X]\t完成")?.checked, true)
        XCTAssertEqual(MarkdownTaskPresentation.parse("[x]")?.text, "")
        XCTAssertNil(MarkdownTaskPresentation.parse("[x](https://example.com)"))
        XCTAssertNil(MarkdownTaskPresentation.parse("普通 [x] 文字"))
    }
}

final class ComposerDraftStateTests: XCTestCase {
    @MainActor
    func testTypingUpdatesFullTextWithoutInvalidatingSurroundingControlsForEveryKey() {
        let draft = RemoteIMDraftState()
        var updates = 0
        let subscription = draft.objectWillChange.sink { updates += 1 }
        for text in ["n", "ni", "你", "你好", "你好 👨‍👩‍👧‍👦", "你好 👨‍👩‍👧‍👦\n第二行"] {
            draft.updateFromEditor(text)
            XCTAssertEqual(draft.text, text)
        }
        XCTAssertEqual(updates, 0)
        withExtendedLifetime(subscription) {}
    }

    @MainActor
    func testLocalEmptinessStaysNativeButCommandsAndReplacementsStillInvalidate() {
        let draft = RemoteIMDraftState()
        var updates = 0
        let subscription = draft.objectWillChange.sink { updates += 1 }
        XCTAssertTrue(draft.prompt.visible)
        draft.updateFromEditor(" ")
        XCTAssertFalse(draft.prompt.visible)
        XCTAssertEqual(updates, 0) // Only the prompt changes.
        draft.updateFromEditor("  ")
        XCTAssertEqual(updates, 0)
        draft.updateFromEditor(" hi")
        XCTAssertEqual(updates, 0) // The return key is controlled by UITextView.
        draft.updateFromEditor("")
        XCTAssertTrue(draft.prompt.visible)
        XCTAssertEqual(draft.text, "")
        XCTAssertEqual(updates, 0)
        draft.updateFromEditor("/")
        draft.updateFromEditor("/s")
        XCTAssertEqual(updates, 2) // Slash suggestions follow each query.
        draft.text = "语音识别结果"
        XCTAssertEqual(updates, 3)
        XCTAssertFalse(draft.prompt.visible)
        XCTAssertEqual(draft.text, "语音识别结果")
        draft.text = "另一个非空草稿"
        XCTAssertEqual(updates, 4) // External nonempty replacement reaches UITextView.
        draft.text = ""
        XCTAssertEqual(updates, 5) // Send clears the editor immediately.
        draft.text = ""
        XCTAssertEqual(updates, 5)
        withExtendedLifetime(subscription) {}
    }

    @MainActor
    func testQuoteUpdatesRemainObservableAndDoNotDropTypedText() {
        let draft = RemoteIMDraftState()
        draft.updateFromEditor("最新的正文")
        var updates = 0
        let subscription = draft.objectWillChange.sink { updates += 1 }
        draft.quote = RemoteIMQuote(messageID: "message", senderID: "peer", digest: "引用", kind: "text")
        XCTAssertEqual(updates, 1)
        draft.quote = nil
        XCTAssertEqual(updates, 2)
        XCTAssertEqual(draft.text, "最新的正文")
        withExtendedLifetime(subscription) {}
    }

    @MainActor
    func testDraftTextAndQuoteAreScopedToOwnerAndPeer() {
        let draft = RemoteIMDraftState()
        draft.selectConversation(ownerUserID: "owner", peerUserID: "A")
        draft.text = "unsent for A"
        draft.quote = RemoteIMQuote(messageID: "from-a", senderID: "A", digest: "quote", kind: "text")

        draft.selectConversation(ownerUserID: "owner", peerUserID: "B")
        XCTAssertEqual(draft.text, "")
        XCTAssertNil(draft.quote)
        draft.text = "unsent for B"
        draft.selectConversation(ownerUserID: "owner", peerUserID: "A")
        XCTAssertEqual(draft.text, "unsent for A")
        XCTAssertEqual(draft.quote?.messageID, "from-a")

        draft.selectConversation(ownerUserID: "other-owner", peerUserID: "A")
        XCTAssertEqual(draft.text, "")
        XCTAssertNil(draft.quote)
        draft.selectConversation(ownerUserID: "owner", peerUserID: "B")
        XCTAssertEqual(draft.text, "unsent for B")
    }
}

final class AIAssistantPathPolicyTests: XCTestCase {
    func testCompletedPhotoReceiptIsDisplayableWithoutModelImageParts() throws {
        let workspace = FileManager.default.temporaryDirectory
            .appendingPathComponent("ai-photo-artifact-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: workspace) }
        let output = #"{"path":"photo-synthetic.jpg","mime_type":"image/jpeg"}"#
        let expected = workspace.appendingPathComponent("photo-synthetic.jpg").path
        XCTAssertEqual(AIAssistantPhotoArtifactPolicy.photoURL(
            tool: "mobile_take_photo", state: "completed", output: output,
            workspacePath: workspace.path)?.path, expected)
        // Missing/deleted files still get the existing recoverable image-error
        // card. A pending or failed execution must never advertise a result.
        for state in ["pending", "running", "error", "canceled", ""] {
            XCTAssertNil(AIAssistantPhotoArtifactPolicy.photoURL(
                tool: "mobile_take_photo", state: state, output: output, workspacePath: workspace.path))
        }
        XCTAssertNil(AIAssistantPhotoArtifactPolicy.photoURL(
            tool: "view_image", state: "completed", output: output, workspacePath: workspace.path))
        for invalid in [#"{"path":"photo.jpg","mime_type":"text/plain"}"#,
                        #"{"path":"movie.mp4","mime_type":"image/jpeg"}"#,
                        #"{"path":"photo.jpg"}"#, #"{"mime_type":"image/jpeg"}"#, "{"] {
            XCTAssertNil(AIAssistantPhotoArtifactPolicy.photoURL(
                tool: "mobile_take_photo", state: "completed", output: invalid, workspacePath: workspace.path))
        }
    }

    func testPhotoReceiptRejectsAbsoluteTraversalAndSymlinkEscape() throws {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("ai-photo-boundary-\(UUID().uuidString)", isDirectory: true)
        let workspace = root.appendingPathComponent("Workspace", isDirectory: true)
        let sibling = root.appendingPathComponent("OtherSession", isDirectory: true)
        try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: sibling, withIntermediateDirectories: true)
        try FileManager.default.createSymbolicLink(at: workspace.appendingPathComponent("escape"),
                                                  withDestinationURL: sibling)
        defer { try? FileManager.default.removeItem(at: root) }
        for path in [sibling.appendingPathComponent("photo.jpg").path,
                     "../OtherSession/photo.jpg", "escape/photo.jpg", ""] {
            let data = try JSONSerialization.data(withJSONObject: ["path": path, "mime_type": "image/jpeg"])
            XCTAssertNil(AIAssistantPhotoArtifactPolicy.photoURL(
                tool: "mobile_take_photo", state: "completed", output: String(decoding: data, as: UTF8.self),
                workspacePath: workspace.path))
        }
    }

    func testAppContainerSiblingIsAllowedAndOtherContainerIsDenied() throws {
        let temporary = FileManager.default.temporaryDirectory
            .appendingPathComponent("ai-path-test-\(UUID().uuidString)", isDirectory: true)
        let app = temporary.appendingPathComponent("app", isDirectory: true)
        let workspace = app.appendingPathComponent("Workspace", isDirectory: true)
        let media = app.appendingPathComponent("media", isDirectory: true)
        let outside = temporary.appendingPathComponent("other-app", isDirectory: true)
        try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: media, withIntermediateDirectories: true)
        try FileManager.default.createDirectory(at: outside, withIntermediateDirectories: true)
        try FileManager.default.createSymbolicLink(
            at: workspace.appendingPathComponent("escape"), withDestinationURL: outside)
        defer { try? FileManager.default.removeItem(at: temporary) }

        let target = media.appendingPathComponent("note.txt")
        let resolved = AIAssistantPathPolicy.resolve("../media/note.txt",
            workspacePath: workspace.path, appRootPath: app.path)
        XCTAssertEqual(resolved?.path, target.path)
        try Data("hello".utf8).write(to: XCTUnwrap(resolved))
        XCTAssertEqual(AIAssistantPathPolicy.resolve(target.path,
            workspacePath: workspace.path, appRootPath: app.path)?.path, target.path)
        XCTAssertNil(AIAssistantPathPolicy.resolve("../../other-app/private.txt",
            workspacePath: workspace.path, appRootPath: app.path))
        XCTAssertNil(AIAssistantPathPolicy.resolve("escape/private.txt",
            workspacePath: workspace.path, appRootPath: app.path))
    }

    func testMediaMentionsStayWithinOneMessageAndLongListsRemainText() throws {
        let app = FileManager.default.temporaryDirectory
            .appendingPathComponent("ai-mentions-\(UUID().uuidString)", isDirectory: true)
        let workspace = app.appendingPathComponent("Workspace", isDirectory: true)
        try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: app) }
        for name in ["clip.mp4", "voice.wav", "with space.mov",
                     "third.mp4", "fourth.mp4", "fifth.mp4"] {
            try Data([1, 2, 3]).write(to: workspace.appendingPathComponent(name))
        }
        let small = AIAssistantMediaMentionPolicy.cards(
            in: "视频 `clip.mp4`，音频 voice.wav，还有 `with space.mov`。missing.mp4",
            workspacePath: workspace.path, appRootPath: app.path
        )
        XCTAssertEqual(small.map(\.fileName), ["clip.mp4", "with space.mov", "voice.wav"])
        let listing = "clip.mp4 voice.wav third.mp4 fourth.mp4 fifth.mp4"
        XCTAssertTrue(AIAssistantMediaMentionPolicy.cards(
            in: listing, workspacePath: workspace.path, appRootPath: app.path
        ).isEmpty)
        XCTAssertTrue(AIAssistantMediaMentionPolicy.cards(
            in: "```\nclip.mp4\n```", workspacePath: workspace.path, appRootPath: app.path
        ).isEmpty)
        XCTAssertTrue(AIAssistantMediaMentionPolicy.cards(
            in: "`const file = \"clip.mp4\"`", workspacePath: workspace.path,
            appRootPath: app.path
        ).isEmpty)
    }
}

final class AIAssistantTextDecoderTests: XCTestCase {
    func testGb18030BytesBecomeUnicodeText() {
        let bytes = Data([0xC4, 0xE3, 0xBA, 0xC3])
        XCTAssertEqual(AIAssistantTextDecoder.decode(bytes, encodingName: "gb18030"), "你好")
    }
}
