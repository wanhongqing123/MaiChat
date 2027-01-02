// 文件作用：驱动真实 iOS 界面，验证创作中心和 IM 的关键操作及画面状态。
// 驱动真实 iOS 页面检查会话切换、媒体预览、语音层和滚动边界。
// 使用本机测试账号与无付费素材，并保留关键页面截图供人工验收。
import XCTest
import ObjectiveC
import UIKit
@preconcurrency import Network

// The simulator runs the actual Alibaba NUI framework. This local peer
// omits a transcript on early stop, just as an empty upload would produce.
private final class VoiceASRPeer: @unchecked Sendable {
    private let listener: NWListener
    private let queue = DispatchQueue(label: "maichat.voice-asr-fixture")
    private(set) var port: UInt16 = 0
    private var acceptedAt: TimeInterval?
    private var packets = 0

    init() throws {
        let parameters = NWParameters.tcp
        parameters.requiredLocalEndpoint = .hostPort(host: "127.0.0.1", port: .any)
        parameters.defaultProtocolStack.applicationProtocols.insert(NWProtocolWebSocket.Options(), at: 0)
        listener = try NWListener(using: parameters)
        let ready = DispatchSemaphore(value: 0)
        listener.stateUpdateHandler = { [weak self] state in
            if case .ready = state, let self { self.port = self.listener.port?.rawValue ?? 0; ready.signal() }
            if case .failed = state { ready.signal() }
        }
        listener.newConnectionHandler = { [weak self] connection in
            guard let self else { connection.cancel(); return }
            connection.start(queue: self.queue)
            self.receive(connection)
        }
        listener.start(queue: queue)
        guard ready.wait(timeout: .now() + 5) == .success, port > 0 else {
            throw NSError(domain: "VoiceASRPeer", code: 1)
        }
    }

    deinit { listener.cancel() }

    private func receive(_ connection: NWConnection) {
        connection.receiveMessage { [weak self] data, context, _, error in
            guard let self, error == nil, let data,
                  let meta = context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                    as? NWProtocolWebSocket.Metadata else { connection.cancel(); return }
            if meta.opcode == .binary {
                if self.acceptedAt != nil && !data.isEmpty { self.packets += 1 }
            } else if meta.opcode == .text,
                      let request = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                      let header = request["header"] as? [String: Any],
                      let id = header["task_id"] as? String {
                if header["name"] as? String == "StartTranscription" {
                    self.queue.asyncAfter(deadline: .now() + 0.65) {
                        self.acceptedAt = ProcessInfo.processInfo.systemUptime
                        self.reply("TranscriptionStarted", id, connection)
                    }
                } else if header["name"] as? String == "StopTranscription" {
                    let elapsed = ProcessInfo.processInfo.systemUptime - (self.acceptedAt ?? .infinity)
                    print("NUI loopback received \(self.packets) packets over \(elapsed) seconds")
                    if self.packets >= 14, elapsed >= 0.92 {
                        self.reply("SentenceEnd", id, connection, ["index": 1, "time": 1000, "result": "阿里云语音转写测试"])
                    }
                    self.reply("TranscriptionCompleted", id, connection)
                }
            } else { connection.cancel(); return }
            self.receive(connection)
        }
    }

    private func reply(_ name: String, _ id: String, _ connection: NWConnection, _ payload: [String: Any] = [:]) {
        let header: [String: Any] = ["task_id": id, "name": name, "namespace": "SpeechTranscriber",
            "message_id": UUID().uuidString.replacingOccurrences(of: "-", with: ""),
            "status": 20000000, "status_text": "OK"]
        guard let data = try? JSONSerialization.data(withJSONObject: ["header": header, "payload": payload]) else { return }
        let context = NWConnection.ContentContext(identifier: name,
            metadata: [NWProtocolWebSocket.Metadata(opcode: .text)])
        connection.send(content: data, contentContext: context, isComplete: true, completion: .contentProcessed { _ in })
    }
}


final class AIAssistantUITests: XCTestCase {
    @MainActor func testLocalTextCapsuleAfterClear() throws {
        guard let port = ProcessInfo.processInfo.environment["MAICHAT_CAPSULE_TEST_PORT"],
              UInt16(port) != nil else { throw XCTSkip("需要本机模型回环") }
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--capsule-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL_PORT"] = port
        app.launch()
        defer { app.terminate() }
        let editor = app.descendants(matching: .any).matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        editor.tap()
        editor.typeText("Capsule question\n")
        let answer = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "Capsule Answer")).firstMatch
        XCTAssertTrue(answer.waitForExistence(timeout: 15))
        app.buttons["更多"].tap()
        XCTAssertTrue(app.buttons["ai-time-capsule"].waitForExistence(timeout: 4))
        app.buttons["清空当前对话"].tap()
        app.buttons["清空消息"].tap()
        XCTAssertTrue(answer.waitForNonExistence(timeout: 5))
        app.terminate()
        app.launch()
        XCTAssertTrue(app.buttons["更多"].waitForExistence(timeout: 15))
        app.buttons["更多"].tap()
        app.buttons["ai-time-capsule"].tap()
        for text in ["Capsule question", "Capsule Answer"] {
            let row = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 6))
            row.tap()
        }
        let sheet = XCTAttachment(screenshot: app.screenshot())
        sheet.lifetime = .keepAlways
        add(sheet)
        app.buttons["导入草稿（2）"].tap()
        let imported = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value CONTAINS %@ AND value CONTAINS %@",
            "Capsule question", "Capsule Answer"), object: editor)
        XCTAssertEqual(XCTWaiter.wait(for: [imported], timeout: 4), .completed)
    }

    @MainActor func testLandscapeAssistantHeadersShareSeparatorHeight() {
        continueAfterFailure = false
        defer { XCUIDevice.shared.orientation = .portrait }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_BAR_ALIGNMENT_PROBES"] = "1"
        defer { app.terminate() }
        for direction in ["left", "right"] {
            app.launchEnvironment["MAICHAT_FIXTURE_ORIENTATION"] = direction
            XCUIDevice.shared.orientation = direction == "left" ? .landscapeRight : .landscapeLeft
            app.launch()
            XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
            app.buttons["创作中心"].tap()
            let sidebar = app.otherElements["ai-session-header-frame"]
            let conversation = app.otherElements["ai-conversation-header-frame"]
            XCTAssertTrue(sidebar.waitForExistence(timeout: 10))
            XCTAssertTrue(conversation.waitForExistence(timeout: 10))
            let landscape = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
                app.frame.width > app.frame.height && sidebar.frame.minX >= 0
            }, object: nil)
            XCTAssertEqual(XCTWaiter.wait(for: [landscape], timeout: 8), .completed)
            func check(_ name: String) {
                let metrics = XCTAttachment(string: "sidebar=\(sidebar.frame); conversation=\(conversation.frame)")
                metrics.name = name + "-bounds"; metrics.lifetime = .keepAlways; add(metrics)
                let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
                shot.name = name; shot.lifetime = .keepAlways; add(shot)
                XCTAssertEqual(sidebar.frame.minY, conversation.frame.minY, accuracy: 0.5)
                XCTAssertEqual(sidebar.frame.maxY, conversation.frame.maxY, accuracy: 0.5,
                               "横屏左右标题栏分隔线必须同高")
            }
            check("assistant-landscape-\(direction)-headers")
            app.buttons["收起"].tap(); app.buttons["对话列表"].tap()
            XCTAssertTrue(sidebar.waitForExistence(timeout: 5))
            check("assistant-landscape-\(direction)-reopened")
            app.terminate()
        }
        app.launchEnvironment["MAICHAT_FIXTURE_ORIENTATION"] = "portrait"
        XCUIDevice.shared.orientation = .portrait
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["对话列表"].isHittable)
    }

    @MainActor func testConversationHeaderKeepsActionsWithoutStaticTitle() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test", "--markdown-breaks-ui-test", "--typography-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 8))
        XCTAssertFalse(app.staticTexts["创作中心"].exists)
        XCTAssertFalse(app.staticTexts["工作助手"].exists)
        XCTAssertTrue(app.buttons["对话列表"].isHittable)
        XCTAssertTrue(app.buttons["ai-session-tasks-entry"].isHittable)
        XCTAssertTrue(app.buttons["更多"].isHittable)
        app.buttons["更多"].tap()
        XCTAssertTrue(app.buttons["主模型"].waitForExistence(timeout: 5))
    }

    @MainActor private func launchEmptyCompletionShape(_ shape: String, boundaries: Bool = false) -> XCUIApplication {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-history-ui-test", "--ai-empty-completion-ui-test"]
        if boundaries { app.launchArguments.append("--ai-empty-completion-boundaries") }
        app.launchEnvironment["MAICHAT_EMPTY_COMPLETION_SHAPE"] = shape
        app.launch()
        let input = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "OWNED INPUT " + shape)).firstMatch
        if !input.waitForExistence(timeout: 5) { print(app.debugDescription) }
        XCTAssertTrue(input.exists)
        return app
    }

    @MainActor
    func testCompletedEmptyReplyRemainsExplainedAfterTransientErrorExpires() throws {
        for shape in ["empty", "reasoning", "whitespace", "expired-error"] {
            let app = launchEmptyCompletionShape(shape)
            XCTAssertTrue(app.staticTexts["本次未生成可显示的回复"].waitForExistence(timeout: 3), shape)
            XCTAssertFalse(app.staticTexts["用时 0 秒"].exists)
            XCTAssertFalse(app.staticTexts["用时 18 秒"].exists)
            XCTAssertFalse(app.buttons["复制回复"].exists)
            XCTAssertFalse(app.buttons["引用这条消息"].exists)
            XCTAssertFalse(app.staticTexts["OWNED HIDDEN REASONING"].exists)
            if shape == "expired-error" {
                let banner = app.staticTexts["OWNED TRANSIENT ERROR"]
                XCTAssertTrue(banner.waitForExistence(timeout: 2))
                let expired = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: banner)
                XCTAssertEqual(XCTWaiter.wait(for: [expired], timeout: 10), .completed)
                XCTAssertTrue(app.staticTexts["本次未生成可显示的回复"].exists)
            }
            let notice = app.staticTexts["本次未生成可显示的回复"]
            XCTAssertTrue(notice.waitForExistence(timeout: 2), shape)
            XCTAssertTrue(notice.isHittable, shape)
            let attachment = XCTAttachment(screenshot: app.screenshot())
            attachment.name = "empty-completion-" + shape
            attachment.lifetime = .keepAlways
            add(attachment)
            app.terminate()
        }
    }

    @MainActor
    func testEmptyReplyNoticeDoesNotReplaceExistingOrActiveContent() throws {
        for shape in ["text", "tool", "question", "media", "unknown", "attachment", "reasoning-path", "active",
                      "projection", "intermediate", "source-text", "interrupted"] {
            let app = launchEmptyCompletionShape(shape, boundaries: true)
            XCTAssertFalse(app.staticTexts["本次未生成可显示的回复"].exists, shape)
            if shape == "text" {
                XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "OWNED VISIBLE ANSWER"))
                    .firstMatch.waitForExistence(timeout: 3))
            }
            if shape == "interrupted" { XCTAssertTrue(app.staticTexts["已中断"].exists) }
            app.terminate()
        }
    }

    @MainActor func testCreatorUsesIMMenuAndSelectableBodyWithoutLegacyFooter() {
        continueAfterFailure = false
        let app = launchEmptyCompletionShape("text")
        defer { app.terminate() }
        let body = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "OWNED VISIBLE ANSWER")).firstMatch
        XCTAssertTrue(body.waitForExistence(timeout: 5))
        let originalFrame = body.frame
        XCTAssertFalse(app.buttons["复制回复"].exists)
        XCTAssertFalse(app.buttons["引用这条消息"].exists)
        body.press(forDuration: 0.65)
        for title in ["引用", "选择", "转发", "复制", "原文"] {
            XCTAssertTrue(app.buttons[title].waitForExistence(timeout: 3), title)
        }
        let popup = XCTAttachment(screenshot: app.screenshot())
        popup.name = "creator-shared-im-menu"; popup.lifetime = .keepAlways; add(popup)
        app.buttons["选择"].tap()
        let selected = app.textViews["selectable-message-copy-text"]
        XCTAssertTrue(selected.waitForExistence(timeout: 3))
        XCTAssertEqual(selected.value as? String, "OWNED VISIBLE ANSWER")
        let done = app.buttons["完成选择"]
        XCTAssertTrue(done.waitForExistence(timeout: 3))
        // On this short answer the toolbar fits outside the entire text rect.
        XCTAssertTrue(done.frame.maxY <= selected.frame.minY || done.frame.minY >= selected.frame.maxY)
        let selection = XCTAttachment(screenshot: app.screenshot())
        selection.name = "creator-shared-selection"; selection.lifetime = .keepAlways; add(selection)
        done.tap()
        XCTAssertFalse(selected.exists)
        XCTAssertTrue(body.exists)
        XCTAssertEqual(body.frame.height, originalFrame.height, accuracy: 1)
        XCTAssertEqual(body.frame.minY, originalFrame.minY, accuracy: 1)
    }

    @MainActor func testVoiceBubbleWidths() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-voice-hold-ui-test", "--voice-bubble-widths"]
        app.launch()
        defer { app.terminate() }
        let clips = app.buttons.matching(NSPredicate(format: "label == %@", "播放音频"))
        let last = clips.element(boundBy: 2)
        XCTAssertTrue(last.waitForExistence(timeout: 8))
        let short = clips.element(boundBy: 1)
        XCTAssertEqual(short.value as? String, "4 秒")
        XCTAssertEqual(last.value as? String, "7 秒")
        XCTAssertEqual(short.frame.maxX, last.frame.maxX, accuracy: 1)
        XCTAssertGreaterThan(last.frame.width - short.frame.width, 20)
        XCTAssertEqual(last.frame.height, 44, accuracy: 1)
        // 时间统一放在收发气泡外左侧，和播放按钮垂直居中。
        let times = app.staticTexts.matching(NSPredicate(format: "identifier BEGINSWITH 'voice-time-'"))
        XCTAssertEqual(times.count, 3)
        for index in 0..<3 {
            let button = clips.element(boundBy: index).frame
            let clock = times.element(boundBy: index)
            XCTAssertFalse(clock.label.hasPrefix("·"))
            XCTAssertEqual(clock.frame.midY, button.midY, accuracy: 1)
            XCTAssertLessThan(clock.frame.maxX, button.minX)
        }
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "voice-clocks"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testOwnerToolActivityClock() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test", "--native-tool-run-test",
                               "--remote-activity-clock"]
        app.launch()
        defer { app.terminate() }
        let status = app.staticTexts.matching(NSPredicate(format: "label CONTAINS '正在使用工具' AND label CONTAINS '任务总耗时'")).firstMatch
        XCTAssertTrue(status.waitForExistence(timeout: 10))
    }

    @MainActor func testVoiceMessageHoldSlideAndDuration() {
        verifyVoiceHold(provider: "tencent", label: "腾讯云")
    }

    @MainActor func testAliyunRecordedVoiceUsesDraftOnly() throws {
        let peer = try VoiceASRPeer()
        withExtendedLifetime(peer) {
            verifyVoiceHold(provider: "aliyun", label: "阿里云", port: peer.port)
        }
    }

    @MainActor func testAliyunMinuteUsesSingleRequest() {
        verifyVoiceHold(provider: "aliyun", label: "阿里云", batch: true)
    }

    @MainActor func testTencentMinuteUsesSingleRequest() {
        verifyVoiceHold(provider: "tencent", label: "腾讯云", batch: true)
    }

    @MainActor private func verifyVoiceHold(provider: String, label: String, port: UInt16? = nil, batch: Bool = false) {
        continueAfterFailure = false
        let app = XCUIApplication()
        if let port { app.launchEnvironment["MAICHAT_NUI_LOOPBACK"] = String(port) }
        app.launchArguments = ["--ai-ui-test", "--im-voice-hold-ui-test", "-maichat.speech.provider", provider]
        if batch { app.launchArguments.append("--sentence-request-ui-test") }
        app.launch(); defer { app.terminate() }
        let mode = app.buttons["切换到语音"]
        XCTAssertTrue(mode.waitForExistence(timeout: 8)); mode.tap()
        let button = app.staticTexts["im-voice-hold"]
        XCTAssertTrue(button.waitForExistence(timeout: 4))
        let play = app.buttons["播放音频"]
        let origin = button.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
        func slide(_ x: CGFloat) {
            let end = app.coordinate(withNormalizedOffset: CGVector(dx: x, dy: 0.80))
            origin.press(forDuration: 1.3, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.8)
        }
        slide(0.2)
        XCTAssertFalse(play.exists)
        origin.press(forDuration: 1.5)
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        XCTAssertEqual(play.value as? String, "1 秒")
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "one-second-voice"; shot.lifetime = .keepAlways; add(shot)
        play.tap()
        // XCTest's first timed poll is after the one-second fixture finishes.
        XCTAssertTrue(app.buttons["暂停音频"].exists)
        XCTAssertFalse(app.progressIndicators["播放进度"].exists)
        XCTAssertTrue(play.waitForExistence(timeout: 3))
        slide(0.8)
        XCTAssertTrue(mode.waitForExistence(timeout: 10))
        XCTAssertTrue(app.textViews.matching(NSPredicate(format: "value CONTAINS %@", label + "语音转写测试")).firstMatch.waitForExistence(timeout: 4))
        XCTAssertEqual(app.buttons.matching(NSPredicate(format: "label == %@", "播放音频")).count, 1)
    }

    @MainActor func testSharedAudioPausesAcrossOwnerAndResumesWithoutWarmReset() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--common-message-audio-ui-test"]
        app.launch()
        defer { app.terminate() }
        let state = app.staticTexts["owned-audio-state"]
        func values() -> [String] { (state.value as? String ?? "").components(separatedBy: "|") }
        func position() -> Double { let parts = values(); return parts.count > 1 ? Double(parts[1]) ?? -1 : -1 }
        func wait(_ predicate: @escaping () -> Bool) {
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in predicate() }, object: nil)], timeout: 5), .completed)
        }
        let play = app.buttons["播放音频"], pause = app.buttons["暂停音频"]
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        let original = play.frame
        play.tap()
        wait { values().first == "true" && position() > 0.2 }
        XCTAssertFalse(app.progressIndicators["播放进度"].exists)
        XCTAssertEqual(pause.frame.width, original.width, accuracy: 1)
        XCTAssertEqual(pause.frame.minY, original.minY, accuracy: 1)
        pause.tap(); wait { values().first == "false" }
        XCTAssertFalse(app.progressIndicators["播放进度"].exists)
        XCTAssertEqual(play.frame.minY, original.minY, accuracy: 1)
        let paused = position(); Thread.sleep(forTimeInterval: 0.4)
        XCTAssertEqual(position(), paused, accuracy: 0.08)
        play.tap(); wait { values().first == "true" && position() > paused + 0.2 }
        let beforeWarm = position(); app.buttons["owned-audio-warm"].tap()
        wait { values().first == "true" && position() > beforeWarm + 0.2 }
        app.buttons["owned-audio-B"].tap(); wait { values().first == "false" }
        let hidden = position(); app.buttons["owned-audio-A"].tap()
        XCTAssertTrue(play.waitForExistence(timeout: 3)); Thread.sleep(forTimeInterval: 0.4)
        XCTAssertEqual(position(), hidden, accuracy: 0.08)
        XCTAssertEqual(values().first, "false", "Returning must not resume automatically")
        play.tap(); wait { values().first == "true" && position() > hidden + 0.2 }
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "shared-audio-real-native-resume"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testApprovalUsesFullMessageWidth() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-approval-layout-ui-test"]
        app.launch()
        defer { app.terminate() }
        let copy = app.buttons["markdown-code-copy"].firstMatch
        let remember = app.buttons["同意并记住"].firstMatch
        func capture(_ state: String) {
            let evidence = XCTAttachment(screenshot: app.screenshot())
            evidence.name = "approval-" + state
            evidence.lifetime = .keepAlways
            add(evidence)
        }
        guard copy.waitForExistence(timeout: 10), remember.waitForExistence(timeout: 5) else {
            capture("missing")
            return XCTFail("Missing approval controls")
        }
        let command = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "FINAL_MARKER")).firstMatch
        XCTAssertTrue(command.waitForExistence(timeout: 3))
        XCTAssertFalse(app.scrollViews["markdown-code-scroll"].exists)
        XCTAssertLessThanOrEqual(command.frame.maxX, app.frame.maxX)
        XCTAssertGreaterThan(command.frame.height, 32)
        capture("pending")
        let edge = app.frame.maxX - 60
        XCTAssertGreaterThan(copy.frame.maxX, edge)
        XCTAssertGreaterThan(remember.frame.minY, command.frame.maxY)
        for name in ["同意", "同意并记住", "拒绝"] {
            let choice = app.buttons[name].firstMatch
            XCTAssertTrue(choice.isHittable)
            XCTAssertGreaterThan(choice.frame.width, app.frame.width * 0.75)
        }
        remember.tap()
        let status = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "审批已处理")).firstMatch
        XCTAssertTrue(status.waitForExistence(timeout: 5))
        capture("resolved")
        XCTAssertFalse(remember.exists)
        XCTAssertGreaterThan(copy.frame.maxX, edge)
        XCTAssertGreaterThan(status.frame.minY, command.frame.maxY)
        XCTAssertTrue(app.staticTexts["22:20"].exists)
        XCTAssertTrue(copy.isHittable)
    }

    @MainActor func testSharedCodeHorizontalScrollKeepsCopyHeaderInPlace() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--common-message-audio-ui-test"]
        app.launch(); defer { app.terminate() }
        let scroll = app.scrollViews["markdown-code-scroll"]
        XCTAssertTrue(scroll.waitForExistence(timeout: 5))
        let code = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "OWNED START ")).firstMatch
        let copy = app.buttons["markdown-code-copy"]
        XCTAssertTrue(code.exists); XCTAssertTrue(copy.isHittable)
        let original = code.frame, header = copy.frame
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "common-code-before-horizontal"; before.lifetime = .keepAlways; add(before)
        scroll.swipeLeft(velocity: .slow)
        XCTAssertLessThan(code.frame.minX, original.minX - 20)
        XCTAssertEqual(code.frame.minY, original.minY, accuracy: 0.5)
        XCTAssertEqual(copy.frame.minX, header.minX, accuracy: 0.5)
        XCTAssertEqual(copy.frame.minY, header.minY, accuracy: 0.5)
        XCTAssertTrue(copy.isHittable)
        let after = XCTAttachment(screenshot: app.screenshot())
        after.name = "common-code-after-horizontal"; after.lifetime = .keepAlways; add(after)
    }

    @MainActor func testCreatorTabAcceptsOneTapAcrossItsBarCell() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 10))
        // Use physical offsets from the icon. The tab bar extends above and
        // below the former 44-point button, including on a retained return.
        for offset in [-27, 0, 26] {
            let tab = app.buttons["创作中心"].firstMatch
            tab.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
                .withOffset(CGVector(dx: 0, dy: offset)).tap()
            XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 3), "图标中心偏移 \(offset) 点")
            XCTAssertTrue((app.buttons["创作中心"].firstMatch.value as? String)?.contains("已选择") == true)
            app.buttons["消息"].firstMatch.tap()
            XCTAssertTrue((app.buttons["消息"].firstMatch.value as? String)?.contains("已选择") == true)
            XCTAssertEqual(app.buttons.matching(NSPredicate(format: "label == %@", "创作中心")).count, 1)
        }
    }

    @MainActor func testCreatorTabSingleTapAfterBackgroundRetainsDraft() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 10))
        tab.tap()
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        editor.tap()
        editor.typeText("owned draft")
        app.buttons["消息"].tap()
        XCUIDevice.shared.press(.home)
        app.activate()
        XCTAssertTrue(tab.waitForExistence(timeout: 8))
        tab.tap()
        XCTAssertTrue((tab.value as? String)?.contains("已选择") == true)
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        XCTAssertEqual(editor.value as? String, "owned draft")
    }

    @MainActor func testCreatorOpensWhileAccountCredentialsArePending() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--hold-model-keys",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        let loading = app.descendants(matching: .any)["ai-creator-preparing"]
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: loading)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 3), .completed)
        editor.tap()
        editor.typeText("offline draft")
        XCTAssertEqual(editor.value as? String, "offline draft")
    }

    @MainActor func testCreatorLocalOpenFailureCanRetry() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--creator-open-fail-once",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.staticTexts["测试工作区暂不可用"].waitForExistence(timeout: 6))
        XCTAssertFalse(app.descendants(matching: .any)["ai-creator-preparing"].exists)
        app.buttons["重试"].tap()
        XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["重试"].exists)
    }

    @MainActor func testCreatorTabRespondsWhileFirstPageIsPending() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test", "--creator-pending-tab-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        func tab(_ label: String) -> XCUIElement {
            let candidates = app.buttons.matching(NSPredicate(format: "label == %@", label))
            return candidates.allElementsBoundByIndex.first(where: { $0.isHittable }) ?? candidates.firstMatch
        }
        func selected(_ label: String) -> Bool {
            (tab(label).value as? String)?.contains("已选择") == true
        }
        let finish = app.buttons["creator-test-finish-load"]
        XCTAssertTrue(finish.waitForExistence(timeout: 10))
        XCTAssertTrue(tab("创作中心").waitForExistence(timeout: 8))
        tab("创作中心").tap()
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "first-tap-pending"; shot.lifetime = .keepAlways; add(shot)
        XCTAssertTrue(selected("创作中心"), "首屏未返回时也应一次点亮创作中心")
        XCTAssertTrue(app.descendants(matching: .any)["ai-creator-preparing"].exists)
        tab("消息").tap()
        XCTAssertTrue(selected("消息"))
        finish.tap()
        XCTAssertTrue(selected("消息"), "后台准备完成后不能抢回当前页面")
        for destination in ["我的", "好友列表", "消息"] {
            tab("创作中心").tap()
            XCTAssertTrue(selected("创作中心"))
            XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 5))
            tab(destination).tap()
            XCTAssertTrue(selected(destination))
        }
    }

    @MainActor func testRetainedCreatorMainTabPausesAudioAndKeepsCodePosition() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--common-message-audio-tabs-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch(); defer { app.terminate() }
        let state = app.staticTexts["owned-main-tab-audio-state"]
        func values() -> [String] { (state.value as? String ?? "").components(separatedBy: "|") }
        func position() -> Double { let p = values(); return p.count > 1 ? Double(p[1]) ?? -1 : -1 }
        func wait(_ stage: String, _ predicate: @escaping () -> Bool) {
            let result = XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in predicate() }, object: nil)], timeout: 5)
            XCTAssertEqual(result, .completed, stage + ": " + values().joined(separator: "|"))
        }
        func tapTab(_ title: String) {
            let tabs = app.buttons.matching(NSPredicate(format: "label == %@", title)).allElementsBoundByIndex
            guard let visible = tabs.first(where: { $0.isHittable }) else { XCTFail("No visible main tab " + title); return }
            visible.tap()
        }
        tapTab("创作中心")
        let play = app.buttons["播放音频"]
        XCTAssertTrue(play.waitForExistence(timeout: 8)); play.tap()
        wait("initial native playback") { values().first == "true" && position() > 0.2 }
        let code = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "OWNED TAB CODE ")).firstMatch
        let original = code.frame
        app.scrollViews["markdown-code-scroll"].swipeLeft(velocity: .slow)
        XCTAssertLessThan(code.frame.minX, original.minX - 20)
        let offset = code.frame.minX
        tapTab("消息")
        wait("main tab became inactive") { values().last == "false" }
        wait("inactive page paused native playback") { values().first == "false" }
        let paused = position(); Thread.sleep(forTimeInterval: 0.4)
        XCTAssertEqual(position(), paused, accuracy: 0.08)
        tapTab("创作中心")
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        XCTAssertEqual(values().first, "false")
        XCTAssertEqual(position(), paused, accuracy: 0.08)
        XCTAssertEqual(code.frame.minX, offset, accuracy: 1, "Retained main-tab content must not be rebuilt")
        play.tap(); wait("explicit resume") { values().first == "true" && position() > paused + 0.2 }
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "retained-main-tab-manual-audio-resume"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testConversationSwitchDoesNotWaitForLocalHistory() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test",
                               "--owned-hold-local-page", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let title = app.staticTexts["im-conversation-title"]
        let committed = app.staticTexts["owned-committed"]
        let started = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == '1'"), object: committed)
        XCTAssertEqual(XCTWaiter.wait(for: [started], timeout: 8), .completed)
        for peer in ["a", "b", "a"] {
            let row = app.buttons["im-conversation-sim-friend-" + peer]
            XCTAssertTrue(row.waitForExistence(timeout: 5))
            row.tap()
            XCTAssertTrue(title.waitForExistence(timeout: 1), "Navigation waited for a held local read")
            XCTAssertEqual(title.label, peer == "a" ? "Owned local conversation" : "Owned second conversation")
            let body = peer == "a" ? "OWNED LOCAL HISTORY 19" : "OWNED OTHER HISTORY"
            XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", body)).firstMatch.exists)
            XCTAssertEqual(app.staticTexts["owned-local-reads"].value as? String, "1")
            app.buttons["返回会话列表"].tap()
        }
        app.buttons["owned-history-release"].tap()
        let done = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == '150'"), object: committed)
        XCTAssertEqual(XCTWaiter.wait(for: [done], timeout: 20), .completed)
        XCTAssertFalse(title.exists)
        XCTAssertTrue(app.buttons["im-conversation-sim-tool"].exists)
    }

    @MainActor func testEmptyHistoryAllowsBackAndFailedPageCanRetry() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test",
                               "--owned-fail-first-read", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let row = app.buttons["im-conversation-sim-friend-a"]
        let loading = app.descendants(matching: .any)["im-history-loading"]
        let retry = app.buttons["im-history-retry"]
        for visit in 0...1 {
            XCTAssertTrue(row.waitForExistence(timeout: 6))
            row.tap()
            XCTAssertTrue(loading.waitForExistence(timeout: 1))
            if visit == 0 { app.buttons["返回会话列表"].tap() }
        }
        app.buttons["owned-history-release"].tap()
        XCTAssertTrue(retry.waitForExistence(timeout: 3))
        XCTAssertTrue(retry.isHittable)
        retry.tap()
        XCTAssertTrue(retry.waitForNonExistence(timeout: 3))
        XCTAssertFalse(loading.exists)
        app.buttons["返回会话列表"].tap()
        XCTAssertTrue(row.waitForExistence(timeout: 3))
    }

    @MainActor func testIMHeldPreviewDoesNotFlashAsTimeline() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test", "--owned-preview-only",
                               "--owned-hold-preview", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(peer.waitForExistence(timeout: 8))
        peer.tap()
        let last = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED LOCAL HISTORY 19")).firstMatch
        XCTAssertTrue(app.staticTexts["im-conversation-title"].waitForExistence(timeout: 1))
        XCTAssertTrue(app.descendants(matching: .any)["im-history-loading"].waitForExistence(timeout: 2))
        XCTAssertFalse(last.exists)
        app.buttons["owned-history-release"].tap()
        XCTAssertTrue(last.waitForExistence(timeout: 3))
        XCTAssertTrue(last.isHittable)
        XCTAssertEqual(app.staticTexts["owned-local-reads"].value as? String, "1")
    }

    // Replace the sensor and IM transport only. Use the real shutter gestures,
    // video player, thumbnail preparation, recipient and outgoing queue.
    @MainActor func testComposerCameraReviewsBeforeSending() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test",
                               "--composer-camera-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let chat = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(chat.waitForExistence(timeout: 12))
        chat.tap()
        let counter = app.staticTexts["owned-camera-delivery"]
        let shutter = app.buttons["composer-shutter"]
        let confirm = app.buttons["camera-confirm"]
        func camera() {
            let more = app.buttons["展开更多功能"]
            XCTAssertTrue(more.waitForExistence(timeout: 6))
            more.tap()
            let entry = app.buttons["拍摄"]
            XCTAssertTrue(entry.waitForExistence(timeout: 4))
            entry.tap()
            XCTAssertTrue(shutter.waitForExistence(timeout: 6))
        }
        func movie() {
            shutter.press(forDuration: 1.25)
            XCTAssertTrue(confirm.waitForExistence(timeout: 8))
            XCTAssertTrue(app.descendants(matching: .any)["camera-video-review"].exists)
        }
        camera()
        movie()
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "chat-captured-video-review"; shot.lifetime = .keepAlways; add(shot)
        app.buttons["camera-retake"].tap()
        XCTAssertTrue(shutter.waitForExistence(timeout: 4))
        shutter.tap()
        XCTAssertTrue(confirm.waitForExistence(timeout: 5))
        XCTAssertTrue(app.images["camera-photo-review"].exists)
        app.buttons["camera-cancel"].tap()
        XCTAssertTrue(counter.waitForExistence(timeout: 5))
        XCTAssertEqual(counter.label, "0")
        camera()
        movie()
        confirm.tap()
        let result = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == '1 sim-friend-a video'"), object: counter)
        XCTAssertEqual(XCTWaiter.wait(for: [result], timeout: 10), .completed)
        let bubble = app.buttons["remote-im-video-bubble"].firstMatch
        XCTAssertTrue(bubble.waitForExistence(timeout: 6))
        XCTAssertTrue(bubble.isHittable)
        // A bubble partially covered by the composer can still be hittable.
        let visible = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            bubble.frame.maxY <= app.textViews["message-composer-text-view"].frame.minY && bubble.frame.height > 50
        }, object: bubble)
        XCTAssertEqual(XCTWaiter.wait(for: [visible], timeout: 4), .completed)
        let done = XCTAttachment(screenshot: app.screenshot())
        done.name = "chat-captured-video-sent"; done.lifetime = .keepAlways; add(done)
    }

    @MainActor func testCreatorFailedMediaStaysAtOriginalSendTime() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-manual-camera-ui-test",
                               "--owned-voice-connector", "--owned-failed-timeline",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        tab.tap()
        let clips = app.buttons.matching(NSPredicate(format:"label == %@", "播放音频"))
        XCTAssertTrue(clips.element(boundBy:1).waitForExistence(timeout:10))
        let first = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "第一条回复")).firstMatch
        let latest = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "最新回复")).firstMatch
        let caption = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "图片说明")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout:5))
        let retry = app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH 'im-message-retry-'"))
        XCTAssertEqual(retry.count,3)
        let rows = app.descendants(matching:.any).matching(NSPredicate(format:"identifier BEGINSWITH 'outgoing-message-'"))
        for i in 0...1 {
            XCTAssertEqual(rows.element(boundBy:i).frame.height,44,accuracy:1)
            XCTAssertLessThan(clips.element(boundBy:i).frame.maxY,first.frame.minY)
        }
        XCTAssertLessThan(first.frame.maxY, caption.frame.minY)
        XCTAssertLessThan(caption.frame.maxY,latest.frame.minY)
        let shot = XCTAttachment(screenshot:app.screenshot())
        shot.name = "creator-failed-order"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testRemoteConnectorUsesIMVoiceComposer() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-manual-camera-ui-test",
                               "--owned-voice-connector", "-maichat.speech.provider", "tencent",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        tab.tap()
        let mode = app.buttons["切换到语音"]
        XCTAssertTrue(mode.waitForExistence(timeout: 12))
        let editor = app.textViews["ai-composer"]
        editor.tap()
        editor.typeText("Draft ")
        mode.tap()
        let hold = app.staticTexts["im-voice-hold"]
        XCTAssertTrue(hold.waitForExistence(timeout: 4))
        let origin = hold.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
        func slide(_ x: CGFloat) {
            let end = app.coordinate(withNormalizedOffset: CGVector(dx: x, dy: 0.80))
            origin.press(forDuration: 1.1, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.4)
        }
        let play = app.buttons["播放音频"]
        slide(0.2)
        XCTAssertFalse(play.exists)
        origin.press(forDuration: 1.4)
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        let queue = app.descendants(matching: .any).matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "outgoing-message-")).firstMatch
        XCTAssertTrue(queue.exists)
        // The button alone was already 44 pt while the gray bubble was 66.
        // Check the entire outgoing row before its remote echo replaces it.
        XCTAssertEqual(queue.frame.height, 44, accuracy: 1)
        XCTAssertTrue(queue.waitForNonExistence(timeout: 12))
        XCTAssertTrue(play.waitForExistence(timeout: 5))
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "connector-voice"; shot.lifetime = .keepAlways; add(shot)
        slide(0.8)
        XCTAssertTrue(mode.waitForExistence(timeout: 10))
        XCTAssertTrue(app.textViews.matching(NSPredicate(format: "value BEGINSWITH %@ AND value CONTAINS %@",
            "Draft", "语音转写测试")).firstMatch.waitForExistence(timeout: 5))
        XCTAssertEqual(app.buttons.matching(NSPredicate(format: "label == %@", "播放音频")).count, 1)
    }

    @MainActor func testCreatorCameraKeepsVideoInDraft() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-manual-camera-ui-test",
                               "--composer-camera-test", "--owned-video-connector", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        tab.tap()
        let more = app.buttons["展开更多功能"]
        XCTAssertTrue(more.waitForExistence(timeout: 8))
        more.tap()
        app.buttons["拍摄"].tap()
        let shutter = app.buttons["composer-shutter"]
        XCTAssertTrue(shutter.waitForExistence(timeout: 6))
        shutter.press(forDuration: 1.2)
        let confirm = app.buttons["camera-confirm"]
        XCTAssertTrue(confirm.waitForExistence(timeout: 6))
        XCTAssertFalse(app.scrollViews["ai-pending-attachments"].exists)
        confirm.tap()
        let pending = app.scrollViews["ai-pending-attachments"]
        XCTAssertTrue(pending.waitForExistence(timeout: 10))
        XCTAssertTrue(pending.buttons.matching(NSPredicate(format: "label BEGINSWITH %@", "预览视频")).firstMatch.exists)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "creator-video-draft"; shot.lifetime = .keepAlways; add(shot)
        let editor = app.textViews["ai-composer"]
        editor.tap()
        let send = app.keyboards.buttons.matching(NSPredicate(
            format: "label ==[c] %@ OR label == %@ OR identifier ==[c] %@", "send", "发送", "send")).firstMatch
        XCTAssertTrue(send.waitForExistence(timeout: 5))
        send.tap()
        let movie = app.buttons["remote-im-video-bubble"].firstMatch
        XCTAssertTrue(movie.waitForExistence(timeout: 8))
        XCTAssertTrue(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true"), object: movie)], timeout: 6) == .completed)
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "[附件] ")).firstMatch.exists)
        let queue = app.descendants(matching: .any).matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "outgoing-message-")).firstMatch
        XCTAssertTrue(queue.exists)
        let sent = XCTAttachment(screenshot: app.screenshot())
        sent.name = "creator-queued-video"; sent.lifetime = .keepAlways; add(sent)
        movie.tap()
        let close = app.buttons["ffplay-close"]
        XCTAssertTrue(close.waitForExistence(timeout: 6))
        close.tap()
        XCTAssertTrue(queue.waitForNonExistence(timeout: 12))
        XCTAssertTrue(movie.waitForExistence(timeout: 5))
        XCTAssertTrue(movie.isEnabled)
        let echo = XCTAttachment(screenshot: app.screenshot())
        echo.name = "creator-video-echo"; echo.lifetime = .keepAlways; add(echo)
    }

    @MainActor func testIMScreenshotQuickSendStillUsesSelectedPeer() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test", "--composer-camera-test",
                               "--owned-screenshot-quick-send", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(peer.waitForExistence(timeout: 12))
        peer.tap()
        let capture = app.buttons["owned-take-screenshot"]
        XCTAssertTrue(capture.waitForExistence(timeout: 6))
        capture.tap()
        let quick = app.buttons["发送刚刚的截图"]
        XCTAssertTrue(quick.waitForExistence(timeout: 6))
        let counter = app.staticTexts["owned-camera-delivery"]
        XCTAssertEqual(counter.label, "0")
        quick.tap()
        let receipt = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == '1 sim-friend-a image'"),
                                               object: counter)
        XCTAssertEqual(XCTWaiter.wait(for: [receipt], timeout: 6), .completed)
        XCTAssertTrue(quick.waitForNonExistence(timeout: 5))
    }

    @MainActor func testCreatorScreenshotQuickSendPreservesDraft() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-manual-camera-ui-test",
                               "--owned-screenshot-quick-send", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        tab.tap()
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 8))
        editor.tap()
        editor.typeText("draft 123")
        let capture = app.buttons["owned-take-screenshot"]
        let quick = app.buttons["发送刚刚的截图"]
        XCTAssertTrue(capture.waitForExistence(timeout: 5))
        capture.tap()
        XCTAssertTrue(quick.waitForExistence(timeout: 6))
        app.buttons["关闭截图快捷发送"].tap()
        XCTAssertTrue(quick.waitForNonExistence(timeout: 4))
        XCTAssertFalse(app.buttons["remote-im-message-image"].exists)
        capture.tap()
        XCTAssertTrue(quick.waitForExistence(timeout: 6))
        let preview = XCTAttachment(screenshot: app.screenshot())
        preview.name = "creator-screenshot-preview"; preview.lifetime = .keepAlways; add(preview)
        quick.tap()
        let bubble = app.buttons["remote-im-message-image"].firstMatch
        XCTAssertTrue(bubble.waitForExistence(timeout: 8))
        XCTAssertTrue(quick.waitForNonExistence(timeout: 5))
        XCTAssertEqual(editor.value as? String, "draft 123")
        XCTAssertEqual(app.buttons.matching(identifier: "remote-im-message-image").count, 1)
        let sent = XCTAttachment(screenshot: app.screenshot())
        sent.name = "creator-screenshot-sent"; sent.lifetime = .keepAlways; add(sent)
    }

    @MainActor func testIMPreviewOpensAtLatestPage() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test", "--owned-preview-only",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(peer.waitForExistence(timeout: 8))
        peer.tap()
        let last = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED LOCAL HISTORY 19")).firstMatch
        let previous = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED LOCAL HISTORY 18")).firstMatch
        XCTAssertTrue(previous.waitForExistence(timeout: 3))
        XCTAssertTrue(previous.isHittable && last.isHittable)
        XCTAssertEqual(app.staticTexts["owned-history-sdk-reads"].value as? String, "0")
    }

    @MainActor func testLocalConversationOpensWithoutAnySDKHistoryRead() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer {
            let release = app.buttons["owned-history-release"]
            if release.exists { release.tap() }
            app.terminate()
        }
        let peer = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(peer.waitForExistence(timeout: 8)); peer.tap()
        let title = app.staticTexts["im-conversation-title"]
        XCTAssertTrue(title.waitForExistence(timeout: 1), "Local first screen must not wait for a held SDK response")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED LOCAL HISTORY 19")).firstMatch.exists)
        XCTAssertEqual(app.staticTexts["owned-history-sdk-reads"].value as? String, "0")
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "local-only-first-screen"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testCreatorAcceptedDeliveryHasNoTransientLabelButFailuresRemain() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-creator-delivery-ui-test"]
        app.launch(); defer { app.terminate() }
        XCTAssertTrue(app.staticTexts["OWNED ACCEPTED BODY"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["OWNED UNKNOWN BODY"].exists); XCTAssertTrue(app.staticTexts["OWNED FAILED BODY"].exists)
        XCTAssertTrue(app.staticTexts["OWNED QUEUED BODY"].exists); XCTAssertTrue(app.staticTexts["OWNED DISPATCHING BODY"].exists)
        XCTAssertFalse(app.staticTexts["已送达"].exists)
        XCTAssertFalse(app.staticTexts["正在发送"].exists)
        XCTAssertFalse(app.staticTexts["排队中"].exists)
        XCTAssertFalse(app.staticTexts["送达待确认"].exists)
        XCTAssertFalse(app.staticTexts["发送失败，内容已保留"].exists)
        XCTAssertFalse(app.buttons["重试确认"].exists)
        let indicators = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-"))
        XCTAssertEqual(indicators.count, 2)
        XCTAssertEqual(Set(indicators.allElementsBoundByIndex.map(\.label)), ["送达待确认", "发送失败"])
        for button in indicators.allElementsBoundByIndex {
            XCTAssertTrue(button.isHittable)
            XCTAssertGreaterThanOrEqual(button.frame.width, 44)
            XCTAssertGreaterThanOrEqual(button.frame.height, 44)
        }
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "delivery-success-no-label-failure-kept"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testTypedReconnectAndThinkingAreMutuallyExclusive() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-creator-retry-ui-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer { app.terminate() }
        let retry = app.descendants(matching: .any)["conversation-model-retry-status"].firstMatch
        XCTAssertTrue(retry.waitForExistence(timeout: 5))
        XCTAssertTrue(retry.label.contains("重新连接模型"))
        let thinking = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "正在思考"))
        XCTAssertFalse(thinking.allElementsBoundByIndex.contains(where: { $0.isHittable }))
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "retry-only-no-thinking"; shot.lifetime = .keepAlways; add(shot)
        app.buttons["owned-clear-retry"].tap()
        let progress = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@ AND label CONTAINS %@", "正在执行", "任务总耗时")).firstMatch
        XCTAssertTrue(progress.waitForExistence(timeout: 5))
        XCTAssertFalse(thinking.firstMatch.exists)
        XCTAssertFalse(retry.exists)
        let first = progress.label
        let updated = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label != %@", first), object: progress)
        XCTAssertEqual(XCTWaiter.wait(for: [updated], timeout: 4), .completed)
        let active = XCTAttachment(screenshot: app.screenshot())
        active.name = "creator-running-time"; active.lifetime = .keepAlways; add(active)
    }

    @MainActor func testFirstHistoryPanBrowsesWithoutLiftingFinger() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-prepend-gesture-ui-test"]
        app.launch(); defer { app.terminate() }
        let place = app.buttons["owned-prepend-place-A"], count = app.staticTexts["owned-prepend-loaded"]
        XCTAssertTrue(place.waitForExistence(timeout: 8))
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "20"), object: count)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 8), .completed)
        place.tap()
        let a = app.staticTexts["ANCHOR MESSAGE 040"]
        let timeline = app.scrollViews["owned-prepend-timeline"]
        let y = a.frame.minY
        var heldY: CGFloat = .nan, heldCount = ""
        let sampled = expectation(description: "Data loaded while first finger remains held")
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) {
            heldY = a.frame.minY; heldCount = count.value as? String ?? ""
            sampled.fulfill()
        }
        let start = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.2))
        let end = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.55))
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 2)
        XCTAssertEqual(XCTWaiter.wait(for: [sampled], timeout: 3), .completed)
        XCTAssertEqual(heldCount, "40")
        XCTAssertGreaterThan(heldY, y + 40, "The first finger must already be browsing the prepended rows")
        let moved = a.frame.minY - y
        XCTAssertEqual(moved, end.screenPoint.y - start.screenPoint.y, accuracy: 30)
        XCTAssertEqual(count.value as? String, "40")
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "first-history-pan-browses"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testHistoryDataArrivingAfterReleaseKeepsOriginalA() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-prepend-gesture-ui-test"]
        app.launchEnvironment["MAICHAT_OWNED_PREPEND_DELAY_MS"] = "2000"
        app.launch(); defer { app.terminate() }
        let count = app.staticTexts["owned-prepend-loaded"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "20"), object: count)], timeout: 8), .completed)
        app.buttons["owned-prepend-place-A"].tap()
        let a = app.staticTexts["ANCHOR MESSAGE 040"]
        let timeline = app.scrollViews["owned-prepend-timeline"]
        timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.2)).press(forDuration: 0.05,
            thenDragTo: timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.55)), withVelocity: .fast,
            thenHoldForDuration: 0)
        // The first pan can now consume the 16pt top padding. A later page
        // must preserve the release position, never replay a finished drag.
        let y = a.frame.minY
        XCTAssertEqual(y, timeline.frame.minY + 16, accuracy: 1)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "40"), object: count)], timeout: 6), .completed)
        XCTAssertEqual(a.frame.minY, y, accuracy: 1)
    }

    @MainActor func testSlowHistoryPrefetchDoesNotFreezeThePanAndCompensatesItsLatePage() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-prepend-gesture-ui-test"]
        app.launchEnvironment["MAICHAT_OWNED_PREFETCH"] = "1"
        app.launchEnvironment["MAICHAT_OWNED_PREPEND_DELAY_MS"] = "2500"
        app.launch(); defer { app.terminate() }
        let count = app.staticTexts["owned-prepend-loaded"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "20"), object: count)], timeout: 8), .completed)
        app.buttons["owned-prepend-before-edge"].tap()
        let a = app.staticTexts["ANCHOR MESSAGE 044"], y = a.frame.minY
        let timeline = app.scrollViews["owned-prepend-timeline"]
        timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.25)).press(forDuration: 0.05,
            thenDragTo: timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.40)), withVelocity: .slow,
            thenHoldForDuration: 0.2)
        XCTAssertGreaterThan(a.frame.minY, y + 40, "An in-flight prefetch before the edge must not pin the active pan")
        XCTAssertEqual(count.value as? String, "20")
        let beforePage = a.frame.minY
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "40"), object: count)], timeout: 6), .completed)
        XCTAssertEqual(a.frame.minY, beforePage, accuracy: 1, "The late prepend compensates layout only, retaining the user's final pixel")
    }

    @MainActor func testFoldedTailFillsViewportWithoutFirstSwipe() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_IM_FOLDED_TAIL"] = "1"
        app.launch()
        defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        app.buttons["im-conversation-im-test-peer"].tap()
        let composer = app.textViews["message-composer-text-view"]
        XCTAssertTrue(composer.waitForExistence(timeout: 8))
        let last = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "Shell 执行 25 次")).firstMatch
        let filled = XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "IM 已加载 20 条"), object: count
        )], timeout: 5) == .completed
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "folded-tail-with-activity"
        shot.lifetime = .keepAlways
        add(shot)
        XCTAssertTrue(filled, count.label)
        XCTAssertEqual(count.value as? String, "57", "Two groups and 18 ordinary messages")
        XCTAssertTrue(last.isHittable)
        let gap = composer.frame.minY - last.frame.maxY
        XCTAssertGreaterThan(gap, 0)
        XCTAssertLessThan(gap, 150, "Folded history left a gap before the composer")
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "Shell 执行 14 次")).firstMatch.exists)
    }

    @MainActor func testPrivateHistoryReservesEightyAndRefillsAtForty() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_OWNED_HISTORY_RESERVE"] = "1"
        app.launch()
        defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        let reads = app.staticTexts["owned-history-read-limits"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        func expectReads(_ expected: String) {
            let match = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", expected), object: reads)
            XCTAssertEqual(XCTWaiter.wait(for: [match], timeout: 4), .completed,
                           "Expected SQL limits \(expected), observed \(reads.value ?? "none")")
        }
        expectReads("80")
        XCTAssertEqual(count.label, "IM 已加载 20 条")
        for page in 2...4 {
            for _ in 0..<8 where count.label == "IM 已加载 \((page - 1) * 20) 条" {
                timeline.swipeDown(velocity: .fast)
            }
            XCTAssertEqual(count.label, "IM 已加载 \(page * 20) 条")
            expectReads(page == 2 ? "80" : "80,40")
            let shot = XCTAttachment(screenshot: app.screenshot())
            shot.name = "rolling-page-\(page)"; shot.lifetime = .keepAlways; add(shot)
        }
    }

    @MainActor func testPrivateHistoryPrefetchLoadsBeforeTheVisibleBoundaryAndKeepsThePanMoving() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launch(); defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20));app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        let newest = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543\n")).firstMatch
        XCTAssertTrue(newest.waitForExistence(timeout: 10));let y = newest.frame.minY
        let firstOld = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2524\n")).firstMatch
        let distance = timeline.frame.minY - firstOld.frame.minY
        let drag = min(timeline.frame.height * 0.65, max(80, distance - timeline.frame.height * 0.7))
        let start = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.1))
        start.press(forDuration: 0.05,
            thenDragTo: start.withOffset(.init(dx: 0, dy: drag)), withVelocity: .slow,
            thenHoldForDuration: 1)
        XCTAssertEqual(count.label, "IM 已加载 40 条", "A page must be prepared before the actual old boundary")
        XCTAssertGreaterThan(newest.frame.minY, y + 60, "The first pan must continue rather than waiting for a second gesture")
        XCTAssertLessThan(firstOld.frame.maxY, timeline.frame.minY, "The trigger happens while the old first row is still above the viewport")
        let shot = XCTAttachment(screenshot: app.screenshot());shot.name = "private-history-prefetch-before-edge"
        shot.lifetime = .keepAlways;add(shot)
    }

    @MainActor func testUnreadyPrefetchAtTheTrueEdgeHoldsAWithoutKeepingItsBounce() {
        continueAfterFailure = false
        let app = XCUIApplication();app.launchArguments = ["--ai-ui-test", "--owned-prepend-gesture-ui-test"]
        app.launchEnvironment["MAICHAT_OWNED_PREFETCH"] = "1"
        app.launchEnvironment["MAICHAT_OWNED_PREPEND_HELD"] = "1"
        app.launch();defer { app.terminate() }
        let count = app.staticTexts["owned-prepend-loaded"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "20"), object: count)], timeout: 8), .completed)
        app.buttons["owned-prepend-before-edge"].tap()
        let timeline = app.scrollViews["owned-prepend-timeline"], a = app.staticTexts["ANCHOR MESSAGE 040"]
        timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.15)).press(forDuration: 0.05,
            thenDragTo: timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.85)), withVelocity: .slow,
            thenHoldForDuration: 0.6)
        XCTAssertEqual(count.value as? String, "20")
        XCTAssertEqual(a.frame.minY, timeline.frame.minY + 16, accuracy: 1, "The real boundary holds A at its normal top, not at an overscrolled bounce")
        app.buttons["owned-prepend-release"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "40"), object: count)], timeout: 6), .completed)
        XCTAssertEqual(a.frame.minY, timeline.frame.minY + 16, accuracy: 1)
    }

    @MainActor func testHistoryFlingHoldsTheUnreadyEdgeAfterFingerRelease() {
        continueAfterFailure = false
        let app = XCUIApplication();app.launchArguments = ["--ai-ui-test", "--owned-prepend-gesture-ui-test"]
        app.launchEnvironment["MAICHAT_OWNED_PREFETCH"] = "1";app.launchEnvironment["MAICHAT_OWNED_PREPEND_HELD"] = "1"
        app.launch();defer { app.terminate() }
        let count = app.staticTexts["owned-prepend-loaded"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "20"), object: count)], timeout: 8), .completed)
        app.buttons["owned-prepend-fling"].tap()
        let timeline = app.scrollViews["owned-prepend-timeline"]
        timeline.swipeDown(velocity: .fast)
        app.buttons["owned-scroll-inspect"].tap()
        let values = app.staticTexts["owned-scroll-probe"].label.components(separatedBy: "|")
        XCTAssertEqual(values.count, 8);XCTAssertEqual(values[3], "true", "Probe must attach to the actual UIScrollView")
        let observed = XCTAttachment(string: values.joined(separator: "|"));observed.name = "fling-native-probe";observed.lifetime = .keepAlways;add(observed)
        XCTAssertGreaterThan(Int(values[0]) ?? 0, 0, "Must exercise actual deceleration")
        XCTAssertGreaterThan(Double(values[1]) ?? -1, 20, "Finger must leave before reaching the boundary")
        XCTAssertGreaterThanOrEqual(Double(values[2]) ?? -999, -1, "Unready history must remain at A during post-release deceleration")
        XCTAssertEqual(count.value as? String, "20")
        let heldShot = XCTAttachment(screenshot: app.screenshot());heldShot.name = "native-fling-unready-edge-held"
        heldShot.lifetime = .keepAlways;add(heldShot)
        app.buttons["owned-prepend-release"].tap()
    }

    func testInspectOwnedTouchPathDriverAvailability() {
        var result: [String: [String]] = [:]
        for name in ["XCPointerEventPath", "XCSynthesizedEventRecord", "XCUIEventGenerator", "XCTRunnerDaemonSession", "XCTestDriver"] {
            guard let type = NSClassFromString(name) else { result[name] = ["unavailable"];continue }
            var names: [String] = []
            for cls in [type, object_getClass(type)].compactMap({ $0 }) {
                var count: UInt32 = 0
                if let methods = class_copyMethodList(cls, &count) {
                    for i in 0..<Int(count) { names.append(NSStringFromSelector(method_getName(methods[i]))) };free(methods)
                }
            }
            result[name] = names
        }
        let data = try! JSONSerialization.data(withJSONObject: result, options: [.prettyPrinted, .sortedKeys])
        let a = XCTAttachment(data: data, uniformTypeIdentifier: "public.json");a.name = "owned-touch-driver-selectors";a.lifetime = .keepAlways;add(a)
        XCTAssertNotNil(NSClassFromString("XCPointerEventPath"));XCTAssertNotNil(NSClassFromString("XCSynthesizedEventRecord"))
    }

    // XCTest's public coordinate drag has only one segment. These selectors
    // were inspected on the current Apple test runtime; they drive one actual
    // native touch through the simulator daemon, never product code/UI state.
    @MainActor private func performOwnedContinuousTouch(_ points: [(CGPoint, Double)]) {
        let recordClass = NSClassFromString("XCSynthesizedEventRecord")!
        let pathClass = NSClassFromString("XCPointerEventPath")!
        let sessionClass = NSClassFromString("XCTRunnerDaemonSession")!
        typealias ObjCall = @convention(c) (AnyObject, Selector) -> Unmanaged<AnyObject>
        typealias NameInit = @convention(c) (AnyObject, Selector, NSString, Int) -> Unmanaged<AnyObject>
        typealias PathInit = @convention(c) (AnyObject, Selector, CGPoint, Double) -> Unmanaged<AnyObject>
        typealias Move = @convention(c) (AnyObject, Selector, CGPoint, Double) -> Void
        typealias Lift = @convention(c) (AnyObject, Selector, Double) -> Void
        func imp(_ receiver: AnyObject, _ name: String) -> IMP {
            class_getMethodImplementation(object_getClass(receiver), NSSelectorFromString(name))!
        }
        let rawRecord = class_createInstance(recordClass, 0)! as AnyObject
        let record = unsafeBitCast(imp(rawRecord, "initWithName:interfaceOrientation:"), to: NameInit.self)(
            rawRecord, NSSelectorFromString("initWithName:interfaceOrientation:"), "Owned single continuous reverse", 1).takeUnretainedValue()
        let rawPath = class_createInstance(pathClass, 0)! as AnyObject
        let path = unsafeBitCast(imp(rawPath, "initForTouchAtPoint:offset:"), to: PathInit.self)(
            rawPath, NSSelectorFromString("initForTouchAtPoint:offset:"), points[0].0, points[0].1).takeUnretainedValue()
        let move = unsafeBitCast(imp(path, "moveToPoint:atOffset:"), to: Move.self)
        // Touch events have timestamps, not an interpolated duration. Supply
        // the actual intermediate samples so the first leg is a pan rather
        // than a stationary long press followed by a jump.
        for (a, b) in zip(points, points.dropFirst()) {
            let steps = max(1, Int(ceil((b.1 - a.1) * 60)))
            for step in 1...steps {
                let f = Double(step) / Double(steps)
                let point = CGPoint(x: a.0.x + (b.0.x - a.0.x) * f, y: a.0.y + (b.0.y - a.0.y) * f)
                move(path, NSSelectorFromString("moveToPoint:atOffset:"), point, a.1 + (b.1 - a.1) * f)
            }
        }
        unsafeBitCast(imp(path, "liftUpAtOffset:"), to: Lift.self)(path, NSSelectorFromString("liftUpAtOffset:"), points.last!.1 + 0.15)
        (record as! NSObject).perform(NSSelectorFromString("addPointerEventPath:"), with: path)
        let session = unsafeBitCast(imp(sessionClass as AnyObject, "sharedSession"), to: ObjCall.self)(
            sessionClass as AnyObject, NSSelectorFromString("sharedSession")).takeUnretainedValue() as! NSObject
        let done = expectation(description: "Owned one-touch HID path delivered")
        var success = false
        let completion: @convention(block) (Bool, NSError?) -> Void = { ok, _ in success = ok;done.fulfill() }
        session.perform(NSSelectorFromString("synthesizeEvent:completion:"), with: record, with: completion as AnyObject)
        XCTAssertEqual(XCTWaiter.wait(for: [done], timeout: 10), .completed);XCTAssertTrue(success)
    }

    @MainActor func testContinuousPanInstallsHistoryWithoutStoppingMovement() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_IM_PAN_SAMPLE"] = "1"
        app.launch()
        defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 10))
        let newest = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543\n")).firstMatch
        XCTAssertTrue(newest.waitForExistence(timeout: 8))
        let y = newest.frame.minY
        let start = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.15))
        let end = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.80))
        let target = end.screenPoint.y - start.screenPoint.y
        // Hold the finger before release to prevent deceleration contaminating
        // the position check. Do not issue AX queries during the gesture.
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0.8)
        XCTAssertEqual(count.label, "IM 已加载 40 条")
        let delta = newest.frame.minY - y
        let measurement = app.staticTexts["owned-pan-metrics"]
        XCTAssertTrue(measurement.waitForExistence(timeout: 3))
        let metrics = measurement.label
        print("Owned pan metrics", metrics, "delta", delta, "target", target)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "continuous-pan-history"
        shot.lifetime = .keepAlways
        add(shot)
        XCTAssertEqual(delta, target, accuracy: 28)
        XCTAssertTrue(metrics.contains("movingCommits=0"), metrics)
        XCTAssertTrue(metrics.contains("pages=1"), metrics)
    }

    @MainActor func testSamePanReverseToLatestStillFollowsRealIncoming() {
        continueAfterFailure = false
        let app = XCUIApplication();app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_IM_HISTORY_COLLAPSED_TOOLS"] = "1"
        app.launchEnvironment["MAICHAT_IM_REVERSE_INCOMING"] = "1"
        app.launchEnvironment["MAICHAT_HISTORY_TRACE"] = "1"
        app.launch();defer { app.terminate() }
        XCTAssertTrue(app.staticTexts["im-history-page-count"].waitForExistence(timeout: 20))
        app.buttons["im-conversation-im-test-peer"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "ready"),
            object: app.staticTexts["owned-private-arrival"])], timeout: 8), .completed,
            "Initial navigation correction must finish before this steady-state gesture control")
        let timeline = app.scrollViews["im-message-timeline"]
        let start = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.55)).screenPoint
        let mid = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.85)).screenPoint
        let end = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.12)).screenPoint
        performOwnedContinuousTouch([(start, 0), (mid, 0.45), (mid, 0.8), (end, 1.45), (end, 1.8)])
        XCTAssertEqual(app.staticTexts["im-history-page-count"].label, "IM 已加载 40 条", "The same touch must really have initiated prefetch")
        app.buttons["owned-history-incoming"].tap()
        let incoming = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED AFTER REVERSE INCOMING")).firstMatch
        XCTAssertTrue(incoming.waitForExistence(timeout: 8))
        XCTAssertEqual(app.staticTexts["owned-private-reading-mode"].label, "latest",
                       "One continuous reversal must restore the ordinary private IM follow state")
        XCTAssertLessThanOrEqual(incoming.frame.maxY, app.textViews["message-composer-text-view"].frame.minY - 10,
            "Returning to latest in the same touch must restore auto-follow without an explicit send/cancel")
        let shot = XCTAttachment(screenshot: app.screenshot());shot.name = "same-native-pan-reverse-real-incoming-latest"
        shot.lifetime = .keepAlways;add(shot)
    }

    @MainActor func testLocalGroupCachedFortyCanExpandAgainAfterReentry() {
        continueAfterFailure = false
        let app = XCUIApplication(); app.launchArguments = ["--ai-ui-test", "--owned-group-cache-reentry-ui-test"]
        app.launch(); defer { app.terminate() }
        let result = app.staticTexts["owned-group-reentry-result"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "true"), object: result)], timeout: 8), .completed,
                       "40 actual local rows must re-open as20 and expand to40 without SDK fallback: \(result.value ?? "nil")")
    }

    @MainActor private func assertRemoteImagePixels(_ bubble: XCUIElement,
                                                   file: StaticString = #filePath, line: UInt = #line) {
        // The fixture is an opaque, uniform #2d638d PNG. Read displayed pixels,
        // not a cached filename or a test-only success label.
        let deadline = Date().addingTimeInterval(2)
        var rgb = [Int]()
        repeat {
            if let image = bubble.screenshot().image.cgImage,
               let context = CGContext(data: nil, width: image.width, height: image.height,
                    bitsPerComponent: 8, bytesPerRow: image.width * 4,
                    space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) {
                context.draw(image, in: CGRect(x: 0, y: 0, width: image.width, height: image.height))
                if let data = context.data {
                    let pixel = data.assumingMemoryBound(to: UInt8.self) + (image.height / 2 * image.width + image.width / 2) * 4
                    rgb = (0..<3).map { Int(pixel[$0]) }
                    if zip(rgb, [45, 99, 141]).allSatisfy({ pair in abs(pair.0 - pair.1) <= 3 }) { return }
                }
            }
            Thread.sleep(forTimeInterval: 0.05)
        } while Date() < deadline
        XCTFail("Remote image pixels did not match the fixture: \(rgb)", file: file, line: line)
    }

    @MainActor private func launchRemoteImageFixture(_ mode: String) -> XCUIApplication {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-steering-ui-test", "--ai-remote-image-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_REMOTE_IMAGE_MODE"] = mode
        app.launch()
        return app
    }

    @MainActor func testRemoteUserImageKeepsItsPartOrder() {
        continueAfterFailure = false
        let app = launchRemoteImageFixture("user")
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        let bubble = app.buttons["remote-im-message-image"]
        if !bubble.waitForExistence(timeout: 10) { print(app.debugDescription) }
        XCTAssertTrue(bubble.exists)
        assertRemoteImagePixels(bubble)
        let before = app.staticTexts["截图前的说明"]
        let after = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "截图后的说明")).firstMatch
        XCTAssertLessThan(before.frame.maxY, bubble.frame.minY)
        XCTAssertLessThan(bubble.frame.maxY, after.frame.minY)
        XCTAssertEqual(app.staticTexts["remote-image-download-count"].value as? String, "1")
        let evidence = XCTAttachment(screenshot: app.screenshot())
        evidence.name = "remote-user-image-part-order"; evidence.lifetime = .keepAlways; add(evidence)
    }

    @MainActor func testRemoteImagePendingFailureExpiryAndInvalidBindingStayDistinct() {
        continueAfterFailure = false
        for (mode, expected) in [("pending", "图片正在同步"), ("failed", "图片同步失败"),
                                  ("expired", "图片已过期"), ("malformed", "图片暂不可用")] {
            let app = launchRemoteImageFixture(mode)
            XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
            app.buttons["创作中心"].tap()
            XCTAssertTrue(app.staticTexts[expected].waitForExistence(timeout: 8), mode)
            XCTAssertEqual(app.staticTexts["remote-image-download-count"].value as? String, "0", mode)
            XCTAssertFalse(app.buttons["重新加载图片"].exists, mode)
            let evidence = XCTAttachment(screenshot: app.screenshot())
            evidence.name = "remote-image-state-" + mode; evidence.lifetime = .keepAlways; add(evidence)
            app.terminate()
        }
    }

    @MainActor func testRemoteImageNetworkFailureRetriesTheSameTemporaryObject() {
        continueAfterFailure = false
        let app = launchRemoteImageFixture("network-failure")
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.staticTexts["图片加载失败"].waitForExistence(timeout: 8))
        XCTAssertFalse(app.staticTexts["图片已过期"].exists)
        XCTAssertEqual(app.staticTexts["remote-image-download-count"].value as? String, "1")
        app.buttons["重新加载图片"].tap()
        XCTAssertTrue(app.buttons["remote-im-message-image"].waitForExistence(timeout: 8))
        XCTAssertEqual(app.staticTexts["remote-image-download-count"].value as? String, "2")
        let ids = (app.staticTexts["remote-image-request-identities"].value as? String ?? "").split(separator: ",")
        XCTAssertEqual(ids.count, 2)
        XCTAssertEqual(Set(ids).count, 1, "Retry must not allocate or upload another image")
    }

    @MainActor func testRemoteImageCompleteCacheExpiryIdentityAndLateResults() {
        continueAfterFailure = false
        let app = launchRemoteImageFixture("policy")
        defer { app.terminate() }
        let run = app.buttons["remote-image-policy-check"]
        XCTAssertTrue(run.waitForExistence(timeout: 15))
        run.tap()
        let result = app.staticTexts["remote-image-policy-result"]
        let finished = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label BEGINSWITH %@", "PASS"), object: result)
        XCTAssertEqual(XCTWaiter.wait(for: [finished], timeout: 15), .completed, result.label)
        XCTAssertEqual(result.label, "PASS 20")
        let evidence = XCTAttachment(screenshot: app.screenshot())
        evidence.name = "remote-image-cache-expiry-and-cancellation"; evidence.lifetime = .keepAlways; add(evidence)
    }

    /// A remote screenshot stays between its original text parts and opens the
    /// normal preview, even while its owner is offline. No provider is called.
    @MainActor func testRemoteAssistantImageUsesTemporaryAttachmentAndNormalPreview() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-steering-ui-test", "--ai-remote-image-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let creator = app.buttons["创作中心"]
        XCTAssertTrue(creator.waitForExistence(timeout: 15))
        creator.tap()
        let before = app.staticTexts["截图前的说明"]
        // The last fragment shares its accessibility label with the timestamp.
        let after = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "截图后的说明")).firstMatch
        XCTAssertTrue(before.waitForExistence(timeout: 10))
        let bubble = app.buttons["remote-im-message-image"]
        let rendered = bubble.waitForExistence(timeout: 8)
        let evidence = XCTAttachment(screenshot: app.screenshot())
        evidence.name = "remote-assistant-image-between-text-parts"
        evidence.lifetime = .keepAlways; add(evidence)
        XCTAssertTrue(rendered, "远端图片应显示为普通图片，不能只留下跨设备不可预览提示")
        assertRemoteImagePixels(bubble)
        XCTAssertTrue(after.exists)
        XCTAssertLessThan(before.frame.maxY, bubble.frame.minY)
        XCTAssertLessThan(bubble.frame.maxY, after.frame.minY)
        XCTAssertFalse(app.staticTexts["[图片在所属设备，暂不可跨设备预览]"].exists)
        bubble.tap()
        XCTAssertTrue(app.images["agent-image-preview"].waitForExistence(timeout: 10))
        app.images["agent-image-preview"].tap()
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 5))
    }

    /// Explicit, connected-phone diagnostic only. Open the normal installed
    /// account UI without answering a real question or starting a model request.
    @MainActor func testInstalledQuestionUsesOnlyNormalComposerOnConnectedPhone() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("Connected-phone inspection is opt-in and does not use simulator fixtures")
        #else
        guard ProcessInfo.processInfo.environment["MAICHAT_CONNECTED_QUESTION_VERIFY"] == "1",
              let prompt = ProcessInfo.processInfo.environment["MAICHAT_CONNECTED_QUESTION_TEXT"],
              !prompt.isEmpty else {
            throw XCTSkip("Requires an explicitly selected connected phone and existing question")
        }
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = []
        app.launchEnvironment = [:]
        app.launch()
        let creator = app.buttons["创作中心"]
        XCTAssertTrue(creator.waitForExistence(timeout: 15))
        creator.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", prompt)).firstMatch.waitForExistence(timeout: 20))
        XCTAssertEqual(app.textViews.matching(identifier: "ai-composer").count, 1)
        XCTAssertFalse(app.textFields["你的回答"].exists)
        XCTAssertFalse(app.buttons["回复"].exists)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "connected-phone-existing-question-normal-composer"
        screenshot.lifetime = .keepAlways; add(screenshot)
        #endif
    }

    /// A pending question is normal transcript text. The sole composer submits
    /// its answer through the production durable queue with the original IDs.
    @MainActor func testQuestionUsesTranscriptAndOnlyTheNormalComposer() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-steering-ui-test",
            "--ai-question-conversation-ui-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 15))
        tab.tap()
        let question = app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "复现测试问题：选择哪份素材？")).firstMatch
        XCTAssertTrue(question.waitForExistence(timeout: 10))
        XCTAssertFalse(app.textFields["你的回答"].exists)
        XCTAssertFalse(app.buttons["回复"].exists)
        XCTAssertFalse(app.buttons["第一份本地素材"].exists)
        XCTAssertFalse(app.buttons["第二份本地素材"].exists)
        XCTAssertEqual(app.alerts.count, 0)
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.exists)
        XCTAssertEqual(app.textViews.matching(identifier: "ai-composer").count, 1)
        let pending = XCTAttachment(screenshot: app.screenshot())
        pending.name = "question-normal-transcript-one-composer"
        pending.lifetime = .keepAlways; add(pending)
        composer.tap()
        composer.typeText("Use first local fixture\n")
        let receipt = app.staticTexts["steering-receipt"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@",
                "已回答 question-fixture · Use first local fixture"), object: receipt)], timeout: 10), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: composer)], timeout: 5), .completed)
        // The shared IM row appends an inline timestamp. Match only the
        // transcript bubble and reject duplicate echoes or a receipt-only pass.
        let answers = app.scrollViews["ai-message-timeline"].staticTexts.matching(
            NSPredicate(format: "label BEGINSWITH %@", "Use first local fixture"))
        XCTAssertTrue(answers.firstMatch.waitForExistence(timeout: 5))
        XCTAssertEqual(answers.count, 1)
        XCTAssertEqual(answers.firstMatch.label.components(separatedBy: "·").first?
            .trimmingCharacters(in: .whitespacesAndNewlines), "Use first local fixture")
        XCTAssertFalse(app.textFields["你的回答"].exists)
        let answered = XCTAttachment(screenshot: app.screenshot())
        answered.name = "question-answer-from-normal-composer"
        answered.lifetime = .keepAlways; add(answered)
    }

    /// An answer ACK identifies a question, not a new user-message row. A later
    /// owner history update must replace the accepted echo without resurrecting it.
    @MainActor func testRemoteQuestionAnswerStaysSingleAfterCanonicalHistory() {
        checkRemoteQuestionAnswerEcho(missingOwner: false)
    }

    @MainActor func testRemoteQuestionAnswerRemainsVisibleBeforeOwnerMessageArrives() {
        checkRemoteQuestionAnswerEcho(missingOwner: true)
    }

    @MainActor private func checkRemoteQuestionAnswerEcho(missingOwner: Bool) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-steering-ui-test", "--ai-question-remote-echo-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        if missingOwner { app.launchArguments.append("--ai-question-missing-owner-ui-test") }
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch(); defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@",
            "复现测试问题：选择哪份素材？")).firstMatch.waitForExistence(timeout: 10))
        let answer = "Same owned answer"
        let composer = app.textViews["ai-composer"]
        composer.tap(); composer.typeText(answer + "\n")
        let receipt = app.staticTexts["steering-receipt"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate:
            NSPredicate(format: "label == %@", "已回答 question-fixture · " + answer), object: receipt)],
            timeout: 10), .completed)
        // The shared renderer appends the message timestamp to the accessible label.
        // Match only the actual answer bubble, excluding the debug receipt above it.
        let echoes = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", answer))
        let answerVisible = echoes.firstMatch.waitForExistence(timeout: 5)
        XCTAssertEqual(echoes.count, 1, "An accepted answer remains visible while its owner message is outside history")
        XCTAssertTrue(answerVisible)
        // Use the ordinary input-mode control to close the keyboard without requesting recording.
        app.buttons["切换到按住转文字"].tap()
        app.buttons["question-publish-completed"].tap()
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "remote-question-after-canonical-history"; shot.lifetime = .keepAlways; add(shot)
        XCTAssertEqual(echoes.count, 1, "A question receipt must not reappear as a second delivered message")
        XCTAssertEqual(app.staticTexts.matching(NSPredicate(format:
            "identifier BEGINSWITH %@", "outgoing-status-")).count, 0)
        // Repeated canonical pages are idempotent; no text-based deduplication is involved.
        app.buttons["question-publish-completed"].tap()
        XCTAssertEqual(echoes.count, 1)
    }

    @MainActor private func launchRemoteToolDetailFixture(checks: Bool = false, busy: Bool = false, fixtureOverride: String? = nil) throws -> XCUIApplication {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test"]
        if checks { app.launchArguments.append("--ai-tool-detail-state-checks") }
        if busy { app.launchArguments.append("--ai-tool-detail-busy-ui-test") }
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        guard let fixture = ProcessInfo.processInfo.environment["MAICHAT_TOOL_DETAIL_FIXTURE_DIR"] else {
            throw XCTSkip("需要普通 C++ Store 创建的自有详情记录目录")
        }
        app.launchEnvironment["MAICHAT_TOOL_DETAIL_FIXTURE_DIR"] = fixtureOverride ?? fixture
        app.launch()
        return app
    }

    @MainActor func testLocalAndRemoteCreatorUseSameHistoryWindow() {
        for local in [false, true] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test", "--native-tool-run-test",
                                   "--creator-page-window"] + (local ? ["--creator-local-window"] : [])
            app.launch()
            defer { app.terminate() }
            let visible = app.staticTexts["creator-visible-window"].firstMatch
            XCTAssertTrue(visible.waitForExistence(timeout: 12))
            func waitForWindow(_ value: String) -> Bool {
                let match = XCTNSPredicateExpectation(predicate: NSPredicate(format:"label == %@", value), object:visible)
                return XCTWaiter.wait(for:[match], timeout:5) == .completed
            }
            guard waitForWindow("20 cx_28 cx_47") else {
                XCTFail("local=\(local) initial window \(visible.label)")
                continue
            }
            let timeline = app.scrollViews["ai-message-timeline"].firstMatch
            for _ in 0..<5 {
                timeline.swipeDown(velocity:.slow)
                if visible.label != "20 cx_28 cx_47" { break }
            }
            XCTAssertTrue(waitForWindow("40 cx_08 cx_47"), "local=\(local) older window \(visible.label)")
        }
    }

    @MainActor func testRemoteCreatorFillsFoldedHistoryWithoutGesture() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test", "--native-tool-run-test",
                               "--connector-layout-test", "--folded-remote-history"]
        app.launch()
        defer { app.terminate() }
        let middle = app.buttons["agent-tool-group-cx_13"]
        XCTAssertTrue(middle.waitForExistence(timeout: 15))
        let first = app.buttons["agent-tool-group-cx_02"]
        let earliest = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "历史开头")).firstMatch
        let filled = earliest.waitForExistence(timeout: 5)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "creator-remote-folded"; shot.lifetime = .keepAlways; add(shot)
        XCTAssertTrue(filled)
        XCTAssertTrue(first.exists && first.label.contains("Shell 执行 10 次"))
        XCTAssertTrue(middle.isHittable && middle.label.contains("Shell 执行 3 次"))
        XCTAssertTrue(app.buttons["agent-tool-group-cx_17"].isHittable)
    }

    @MainActor func testRemoteNativeToolRun() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test", "--native-tool-run-test"]
        app.launch()
        defer { app.terminate() }
        let header = app.buttons["agent-tool-group-cx_1"]
        XCTAssertTrue(header.waitForExistence(timeout: 15))
        XCTAssertTrue(header.label.contains("Shell 执行 2 次"))
        XCTAssertFalse(app.buttons["agent-tool-group-cx_2"].exists)
        // 整个工具组仍折叠时，缺失的参数、输出和错误首屏应已请求。
        let loaded = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "只读请求 3"),
                                               object: app.staticTexts["tool-detail-request-count"])
        XCTAssertEqual(XCTWaiter.wait(for: [loaded], timeout: 5), .completed)
        header.tap()
        let member = app.buttons["conversation-tool-cx_4"]
        XCTAssertTrue(member.waitForExistence(timeout: 6))
        // Both the tool name and disclosure arrow follow the group title's
        // content margins, including after an orientation change.
        func assertAligned() {
            XCTAssertEqual(member.frame.minX, header.frame.minX, accuracy: 1)
            XCTAssertEqual(member.frame.maxX, header.frame.maxX, accuracy: 1)
            XCTAssertGreaterThanOrEqual(member.frame.height, 44)
        }
        let rows = XCTAttachment(screenshot: app.screenshot())
        rows.name = "remote-tool-row-margins"; rows.lifetime = .keepAlways; add(rows)
        let shell = app.buttons["conversation-tool-cx_1"]
        XCTAssertTrue(shell.waitForExistence(timeout: 3))
        XCTAssertEqual(shell.label, "Shell，已完成")
        shell.tap()
        XCTAssertTrue(app.staticTexts["tool-detail-text-output-cx_1"].waitForExistence(timeout: 4))
        XCTAssertEqual(app.staticTexts["tool-detail-text-output-cx_1"].label, "inline output")
        XCTAssertFalse(app.buttons["tool-detail-restart-cx_1"].exists)
        shell.tap()
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 3")
        XCTAssertEqual(app.buttons["conversation-tool-cx_2"].label, "Shell，已完成")
        XCTAssertEqual(app.buttons["conversation-tool-cx_3"].label, "maichat_get_messages，已完成")
        XCTAssertEqual(shell.frame.minX, header.frame.minX, accuracy: 1)
        XCTAssertEqual(shell.frame.maxX, header.frame.maxX, accuracy: 1)
        assertAligned()
        member.tap()
        let output = app.staticTexts["tool-detail-text-output-cx_4"]
        XCTAssertTrue(output.waitForExistence(timeout: 8))
        XCTAssertTrue(output.label.contains("已返回 1 个任务"))
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 3")
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "remote-native-details"; shot.lifetime = .keepAlways; add(shot)
        let field = app.staticTexts["tool-detail-text-input-cx_4"]
        let portrait = field.frame
        defer { XCUIDevice.shared.orientation = .portrait }
        app.buttons["tool-layout-rotate"].tap()
        let wider = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            app.frame.width > app.frame.height && field.frame.width > portrait.width
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [wider], timeout: 8), .completed)
        assertAligned()
        XCTAssertLessThan(field.frame.height, portrait.height)
        XCTAssertLessThanOrEqual(member.frame.height, 60)
        XCTAssertTrue(field.label.hasSuffix("limit=10"))
        // The accessibility tree may be in landscape a frame earlier
        // than the screen capture. Verify the settled layout as well.
        let rotated = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            let size = XCUIScreen.main.screenshot().image.size
            return size.width > size.height
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [rotated], timeout: 6), .completed)
        assertAligned()
        let wide = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        wide.name = "remote-native-wide"; wide.lifetime = .keepAlways; add(wide)
        app.buttons["tool-layout-rotate"].tap()
        let restored = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            app.frame.width < app.frame.height && abs(field.frame.height - portrait.height) < 2
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [restored], timeout: 8), .completed)
    }

    // Use the owned desktop sync test's actual wire row and field replies.
    @MainActor func testConnectorCommandAndDeviceActions() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test", "--connector-command-test"]
        app.launch()
        defer { app.terminate() }
        let policy = app.staticTexts["tool-detail-policy"]
        XCTAssertTrue(policy.waitForExistence(timeout: 15))
        if policy.label == "缺少桌面样本" { throw XCTSkip("请先放入 connector-command.json") }
        continueAfterFailure = false
        let group = app.buttons.matching(NSPredicate(format: "label == %@", "Shell 执行 1 次 · 已完成")).firstMatch
        XCTAssertTrue(group.waitForExistence(timeout: 6))
        XCTAssertFalse(app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "git branch")).firstMatch.exists)
        // 整个工具组仍折叠时，缺失的参数、输出和错误首屏应已请求。
        let loaded = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "只读请求 3"),
                                               object: app.staticTexts["tool-detail-request-count"])
        XCTAssertEqual(XCTWaiter.wait(for: [loaded], timeout: 5), .completed)
        group.tap()
        let command = app.buttons["Shell，已完成"]
        XCTAssertTrue(command.waitForExistence(timeout: 10), policy.label)
        command.tap()
        let directory = app.staticTexts.matching(NSPredicate(format: "label == %@", "/work/project")).firstMatch
        XCTAssertTrue(directory.waitForExistence(timeout: 8))
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "/work/project\nmain")).firstMatch.waitForExistence(timeout: 5))
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 3")
        let expanded = XCTAttachment(screenshot: app.screenshot())
        expanded.name = "connector-details"; expanded.lifetime = .keepAlways; add(expanded)
        app.buttons["对话列表"].tap()
        let create = app.buttons["ai-remote-connector-create-mac:owned-detail-device"]
        XCTAssertTrue(create.waitForExistence(timeout: 6))
        let enabled = XCTNSPredicateExpectation(predicate: NSPredicate(format: "hittable == YES AND enabled == YES"), object: create)
        XCTAssertEqual(XCTWaiter.wait(for: [enabled], timeout: 6), .completed)
        XCTAssertTrue(app.buttons["ai-remote-create-mac:owned-detail-device"].exists)
        let list = XCTAttachment(screenshot: app.screenshot())
        list.name = "connector-device"; list.lifetime = .keepAlways; add(list)
        create.tap()
        XCTAssertTrue(app.navigationBars["新建 Codex 对话"].waitForExistence(timeout: 5))
        let submit = app.buttons["ai-connector-submit"]
        XCTAssertTrue(submit.isEnabled)
        app.buttons["指定目录"].tap()
        let path = app.textFields["ai-connector-path"]
        XCTAssertTrue(path.waitForExistence(timeout: 5))
        XCTAssertFalse(submit.isEnabled)
        path.tap()
        path.typeText("relative")
        XCTAssertFalse(submit.isEnabled)
        app.buttons["默认目录"].tap()
        XCTAssertTrue(submit.isEnabled)
        app.buttons["取消"].tap()
    }

    @MainActor func testConnectorDrawerSeparatesSessionsAndTargets() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-remote-tool-details-ui-test",
                               "--connector-command-test", "--connector-layout-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 15))
        if app.staticTexts["tool-detail-policy"].exists { throw XCTSkip("请先放入 connector-command.json") }
        let owner = app.descendants(matching: .any)["ai-connector-owner"]
        XCTAssertFalse(owner.exists)
        XCTAssertTrue(app.buttons["ai-session-tasks-entry"].isHittable)
        XCTAssertTrue(app.buttons["更多"].isHittable)
        let group = app.buttons.matching(NSPredicate(format: "label == %@", "Shell 执行 1 次 · 已完成")).firstMatch
        XCTAssertTrue(group.waitForExistence(timeout: 6))
        XCTAssertFalse(app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "git branch")).firstMatch.exists)
        group.tap()
        let command = app.buttons["Shell，已完成"]
        command.tap()
        XCTAssertTrue(app.staticTexts["/work/project"].waitForExistence(timeout: 6))
        let chat = XCTAttachment(screenshot: app.screenshot())
        chat.name = "session-owner"; chat.lifetime = .keepAlways; add(chat)
        app.buttons["对话列表"].tap()
        let device = "mac:owned-detail-device"
        let section = app.buttons["ai-session-device-connector:\(device)"]
        let agent = app.buttons["ai-session-device-native:\(device)"]
        let computer = app.buttons["ai-session-device-\(device)"]
        let native = app.buttons["ai-remote-conversation-\(device):native-room"]
        let addNative = app.buttons["ai-remote-create-\(device)"]
        let addConnector = app.buttons["ai-remote-connector-create-\(device)"]
        let second = app.buttons["ai-remote-conversation-\(device):hcx_second"]
        let current = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "查看当前分支")).firstMatch
        XCTAssertTrue(section.waitForExistence(timeout: 8))
        XCTAssertTrue(computer.label.contains("3 个对话"))
        XCTAssertTrue(agent.label.contains("MaiChat Agent，1 个对话"))
        XCTAssertTrue(section.label.contains("Codex，2 个对话"))
        XCTAssertEqual(agent.frame.minX, section.frame.minX, accuracy: 1)
        XCTAssertEqual(agent.frame.midY, addNative.frame.midY, accuracy: 1)
        XCTAssertEqual(section.frame.midY, addConnector.frame.midY, accuracy: 1)
        XCTAssertTrue(current.isSelected)
        XCTAssertFalse(current.label.contains("Codex · "))
        XCTAssertTrue(native.exists && second.exists)
        XCTAssertTrue(addConnector.isHittable && addNative.isHittable)
        XCTAssertGreaterThanOrEqual(addConnector.frame.minY, addNative.frame.maxY)
        XCTAssertFalse(app.buttons["ai-remote-delete-\(device):hcx_second"].exists)
        XCTAssertTrue(app.buttons["ai-remote-delete-\(device):native-room"].exists)
        let offline = app.buttons["ai-remote-connector-create-windows:offline-pc"]
        XCTAssertTrue(offline.exists && !offline.isEnabled)
        let firstAgent = app.buttons["ai-remote-create-windows:offline-pc"]
        XCTAssertTrue(firstAgent.exists && !firstAgent.isEnabled)
        XCTAssertFalse(app.buttons["ai-session-device-native:windows:offline-pc"].exists)
        let list = XCTAttachment(screenshot: app.screenshot())
        list.name = "session-groups"; list.lifetime = .keepAlways; add(list)
        agent.tap()
        XCTAssertEqual(waitUntilNotHittable(native), .completed)
        XCTAssertTrue(current.isSelected && second.isHittable && addNative.isHittable)
        computer.tap()
        XCTAssertEqual(waitUntilNotHittable(section), .completed)
        XCTAssertFalse(addNative.isHittable || addConnector.isHittable)
        computer.tap()
        XCTAssertTrue(second.waitForExistence(timeout: 5))
        XCTAssertFalse(native.exists)
        agent.tap()
        XCTAssertTrue(native.waitForExistence(timeout: 5))
        section.tap()
        XCTAssertEqual(waitUntilNotHittable(second), .completed)
        XCTAssertTrue(native.isHittable && addConnector.isHittable)
        addConnector.tap()
        XCTAssertTrue(app.navigationBars["新建 Codex 对话"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["ai-connector-device"].label.contains("MacBook Pro"))
        app.buttons["指定目录"].tap()
        let path = app.textFields["ai-connector-path"]
        XCTAssertTrue(path.waitForExistence(timeout: 5))
        path.tap()
        path.typeText("/work/project")
        XCTAssertTrue(app.buttons["ai-connector-submit"].isEnabled)
        let workspace = XCTAttachment(screenshot: app.screenshot())
        workspace.name = "connector-workspace"; workspace.lifetime = .keepAlways; add(workspace)
        app.buttons["取消"].tap()
        section.tap()
        XCTAssertTrue(second.waitForExistence(timeout: 5))
        XCTAssertTrue(current.isSelected)
        app.buttons["ai-session-return"].tap()
        XCTAssertTrue(app.staticTexts["/work/project"].waitForExistence(timeout: 5))
        XCTAssertFalse(owner.exists)
    }

    @MainActor func testRemoteToolDetailsReadStoredFieldsWhenExpanded() throws {
        let app = try launchRemoteToolDetailFixture()
        defer { app.terminate() }
        let ready = app.staticTexts["tool-detail-policy"]
        XCTAssertTrue(ready.waitForExistence(timeout: 15))
        let prepared = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "准备完成"), object: ready)
        XCTAssertEqual(XCTWaiter.wait(for: [prepared], timeout: 15), .completed, ready.label)
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 0")
        let disclosure = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "owned_recorded_tool")).firstMatch
        XCTAssertTrue(disclosure.waitForExistence(timeout: 5))
        disclosure.tap()
        let detail = app.buttons["conversation-tool-prt_owned_detail_A"]
        XCTAssertTrue(detail.waitForExistence(timeout: 3))
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 0")
        detail.tap()
        let input = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "owned recorded command; never execute")).firstMatch
        XCTAssertTrue(input.waitForExistence(timeout: 5), "实际展开必须按需读取原参数，不能只显示完成状态")
        XCTAssertTrue(app.staticTexts["tool-detail-text-output-prt_owned_detail_A"].label.contains("OWNED OUTPUT FIRST"))
        XCTAssertTrue(app.staticTexts["tool-detail-text-error-prt_owned_detail_A"].label.contains("OWNED ERROR ORIGINAL"))
        XCTAssertEqual(app.staticTexts["tool-detail-request-count"].label, "只读请求 3")
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "remote-tool-details-first-pages"; screenshot.lifetime = .keepAlways; add(screenshot)
        let more = app.buttons["tool-detail-more-output-prt_owned_detail_A"]
        XCTAssertTrue(more.exists)
        if !more.isHittable { app.swipeUp() }
        XCTAssertTrue(more.isHittable); more.tap()
        XCTAssertTrue(app.staticTexts["tool-detail-text-output-prt_owned_detail_A"].label.contains("OWNED OUTPUT SECOND"))
        let restart = app.buttons["tool-detail-restart-prt_owned_detail_A"]
        if !restart.isHittable { app.swipeUp() }
        XCTAssertTrue(restart.isHittable); restart.tap()
        let count = app.staticTexts["tool-detail-request-count"]
        XCTAssertTrue(NSPredicate(format: "label == %@", "只读请求 7").evaluate(with: count))
        disclosure.tap()
        disclosure.tap()
        XCTAssertEqual(count.label, "只读请求 7", "收起再展开应复用同版本缓存")
        app.terminate()
        let recovering = try launchRemoteToolDetailFixture(busy: true)
        defer { recovering.terminate() }
        let running = recovering.buttons.matching(NSPredicate(format: "label CONTAINS %@", "owned_recorded_tool")).firstMatch
        XCTAssertTrue(running.waitForExistence(timeout: 10)); running.tap()
        let recoveryDetail = recovering.buttons["conversation-tool-prt_owned_detail_B"]
        XCTAssertTrue(recoveryDetail.waitForExistence(timeout: 3)); recoveryDetail.tap()
        let recoveredOutput = recovering.staticTexts["tool-detail-text-output-prt_owned_detail_B"]
        XCTAssertTrue(recoveredOutput.waitForExistence(timeout: 5))
        let completed = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS %@", "已完成"), object: running)
        XCTAssertEqual(XCTWaiter.wait(for: [completed], timeout: 5), .completed,
                       "Busy首0重读已读到Completed时，不能仍显示旧Running")
    }

    @MainActor func testRemoteToolDetailsLoadedAsciiPageIsVisuallyReadable() throws {
        guard let fixture = ProcessInfo.processInfo.environment["MAICHAT_TOOL_DETAIL_ASCII_FIXTURE_DIR"] else {
            throw XCTSkip("需要带可见 ASCII 页尾的自有详情记录")
        }
        let app = try launchRemoteToolDetailFixture(fixtureOverride: fixture)
        defer { app.terminate() }
        let disclosure = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "owned_recorded_tool")).firstMatch
        XCTAssertTrue(disclosure.waitForExistence(timeout: 15)); disclosure.tap()
        let output = app.staticTexts["tool-detail-text-output-prt_owned_detail_A"]
        XCTAssertTrue(output.waitForExistence(timeout: 5))
        XCTAssertTrue(output.label.contains("VISIBLE PAGE TAIL"))
        print("ASCII_PAGE_LAYOUT frame=\(output.frame), loadedLabelBytes=\(output.label.utf8.count)")
        // Verify actual layout and scrolling, then retain the original pixels
        // for human review of the visible page tail. AX text alone is insufficient.
        XCTAssertGreaterThan(output.frame.height, 1000, "4096字节的多行页不能压成单行预览")
        let startY = output.frame.minY
        app.swipeDown()
        XCTAssertGreaterThan(output.frame.minY, startY, "已加载的多行正文必须随正常消息列表滚动")
        app.swipeUp()
        let more = app.buttons["tool-detail-more-output-prt_owned_detail_A"]
        let restart = app.buttons["tool-detail-restart-prt_owned_detail_A"]
        for _ in 0..<4 {
            if more.isHittable && restart.isHittable { break }
            app.swipeUp()
        }
        XCTAssertTrue(more.isHittable && restart.isHittable)
        XCTAssertLessThanOrEqual(output.frame.maxY, more.frame.minY + 2,
                                 "继续加载应位于已加载正文实际末尾之后")
        let attachment = XCTAttachment(screenshot: app.screenshot())
        attachment.name = "remote-tool-details-loaded-ascii-page-tail"; attachment.lifetime = .keepAlways; add(attachment)
    }

    @MainActor func testRemoteToolDetailsScopeRevisionAndBoundedOwnerFailures() throws {
        let app = try launchRemoteToolDetailFixture(checks: true)
        defer { app.terminate() }
        let status = app.staticTexts["tool-detail-policy"]
        XCTAssertTrue(status.waitForExistence(timeout: 15))
        let done = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label BEGINSWITH 'PASS ' OR label BEGINSWITH 'FAIL '"), object: status)
        XCTAssertEqual(XCTWaiter.wait(for: [done], timeout: 15), .completed)
        XCTAssertTrue(status.label.hasPrefix("PASS "), status.label)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "remote-tool-details-state-contract"; screenshot.lifetime = .keepAlways; add(screenshot)
    }

    /// The owned tool-order conversation skips model/bootstrap I/O. Opening and
    /// closing ordinary management must leave its existing transcript intact.
    /// An unavailable task backend must produce an error in that sheet, never a
    /// synthetic empty list or a model request to discover the current tasks.
    @MainActor func testSessionTaskCancelDoesNotOpenTheEditor() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test", "--tool-order-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_SESSION_TASK_UI_FIXTURE"] = "1"
        app.launch(); defer { app.terminate() }
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "任务样本已准备"),
            object: app.staticTexts["ai-session-tasks-fixture-status"])
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 20), .completed)
        app.buttons["创作中心"].tap(); app.buttons["ai-session-tasks-entry"].tap()
        let seed = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "自有周期任务")).firstMatch
        XCTAssertTrue(seed.waitForExistence(timeout: 10))
        XCTAssertFalse(app.textFields["ai-task-title"].exists)
        let id = String(seed.identifier.dropFirst("ai-session-task-".count))
        app.buttons["ai-session-task-cancel-" + id].tap()
        let visible = XCTAttachment(screenshot: app.screenshot())
        visible.name = "ordinary-task-cancel-control"; visible.lifetime = .keepAlways; add(visible)
        XCTAssertFalse(app.textFields["ai-task-title"].exists, "取消动作不能同时打开编辑器")
        let confirm = app.alerts.buttons["取消任务"]
        XCTAssertTrue(confirm.waitForExistence(timeout: 5))
        app.alerts.buttons["保留"].tap()
    }

    @MainActor func testSessionTasksOrdinaryCreateEditCancelAndOwnerReceipts() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test", "--tool-order-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_SESSION_TASK_UI_FIXTURE"] = "1"
        app.launchEnvironment["MAICHAT_SESSION_TASK_RPC_CHECKS"] = "1"
        app.launch()
        defer { app.terminate() }
        let prepared = app.staticTexts["ai-session-tasks-fixture-status"]
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "任务样本已准备"), object: prepared)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 20), .completed, prepared.label)
        app.buttons["创作中心"].tap()
        app.buttons["ai-session-tasks-entry"].tap()
        let seed = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "自有周期任务")).firstMatch
        XCTAssertTrue(seed.waitForExistence(timeout: 10))
        let first = XCTAttachment(screenshot: app.screenshot())
        first.name = "ordinary-task-list"; first.lifetime = .keepAlways; add(first)
        seed.tap()
        let seedBody = app.textViews["ai-task-instruction"]
        XCTAssertTrue(seedBody.waitForExistence(timeout: 5))
        XCTAssertTrue((seedBody.value as? String ?? "").contains("中🙂"), "跨4096字节的UTF8必须先完整拼接")
        app.buttons["返回"].firstMatch.tap()
        app.buttons["ai-session-tasks-create"].tap()
        let title = app.textFields["ai-task-title"]
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        title.tap(); title.typeText("Owned repeating task")
        let body = app.textViews["ai-task-instruction"]
        body.tap(); body.typeText("Owned UI task instruction.")
        let repeatSwitch = app.switches["ai-task-repeating"]
        XCTAssertTrue(repeatSwitch.exists)
        XCTAssertEqual(repeatSwitch.value as? String, "0")
        let form = app.collectionViews.containing(.switch, identifier: "ai-task-repeating").firstMatch
        XCTAssertTrue(form.exists)
        // Coordinate taps do not auto-scroll. Scroll the Form's outside margin,
        // not its nested TextEditor, until the toggle is above the keyboard.
        for _ in 0..<3 {
            let bottom = app.keyboards.firstMatch.exists ? app.keyboards.firstMatch.frame.minY : app.windows.firstMatch.frame.maxY
            if repeatSwitch.frame.maxY < bottom - 12 { break }
            form.coordinate(withNormalizedOffset: CGVector(dx: 0.02, dy: 0.55)).press(forDuration: 0.05,
                thenDragTo: form.coordinate(withNormalizedOffset: CGVector(dx: 0.02, dy: 0.15)))
        }
        let visibleBottom = app.keyboards.firstMatch.exists ? app.keyboards.firstMatch.frame.minY : app.windows.firstMatch.frame.maxY
        XCTAssertLessThan(repeatSwitch.frame.maxY, visibleBottom - 12)
        XCTAssertGreaterThan(repeatSwitch.frame.minY, 140)
        XCTAssertEqual(body.value as? String, "Owned UI task instruction.")
        // SwiftUI exposes the whole Form row as the switch element. Its center
        // is the label, so tap the visible trailing toggle rather than that row.
        repeatSwitch.coordinate(withNormalizedOffset: CGVector(dx: 0.9, dy: 0.5)).tap()
        let enabled = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "1"), object: repeatSwitch)
        XCTAssertEqual(XCTWaiter.wait(for: [enabled], timeout: 5), .completed)
        XCTAssertTrue(app.textFields["ai-task-repeat-seconds"].exists)
        let repeatingEditor = XCTAttachment(screenshot: app.screenshot())
        repeatingEditor.name = "ordinary-task-repeating-enabled"; repeatingEditor.lifetime = .keepAlways; add(repeatingEditor)
        app.buttons["ai-task-save"].tap()
        let created = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "Owned repeating task")).firstMatch
        XCTAssertTrue(created.waitForExistence(timeout: 10))
        let taskRowID = created.identifier
        created.tap()
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        title.tap()
        title.typeText(String(repeating: XCUIKeyboardKey.delete.rawValue, count: "Owned repeating task".count))
        title.typeText("Owned edited task")
        app.buttons["ai-task-save"].tap()
        let edited = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "Owned edited task")).firstMatch
        XCTAssertTrue(edited.waitForExistence(timeout: 10))
        XCTAssertTrue(edited.label.contains("每 1 小时"))
        let taskID = String(taskRowID.dropFirst("ai-session-task-".count))
        let cancel = app.buttons["ai-session-task-cancel-" + taskID]
        XCTAssertTrue(cancel.exists)
        cancel.tap()
        let confirm = app.alerts.buttons["取消任务"]
        XCTAssertTrue(confirm.waitForExistence(timeout: 5)); confirm.tap()
        let canceled = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label CONTAINS %@", "已取消"), object: edited)
        XCTAssertEqual(XCTWaiter.wait(for: [canceled], timeout: 10), .completed)
        let end = XCTAttachment(screenshot: app.screenshot())
        end.name = "ordinary-task-created-edited-canceled"; end.lifetime = .keepAlways; add(end)
        app.buttons["ai-session-tasks-close"].tap()
        XCTAssertTrue(app.staticTexts["先检查文件，再执行处理。"].exists)
    }

    @MainActor func testSessionTasksHaveAnOrdinaryConversationEntry() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test",
                               "--app-bars-layout-ui-test", "--tool-order-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.staticTexts["先检查文件，再执行处理。"].waitForExistence(timeout: 10))
        let entry = app.buttons["ai-session-tasks-entry"]
        XCTAssertTrue(entry.waitForExistence(timeout: 5), "当前会话必须有普通任务管理入口")
        XCTAssertTrue(entry.isHittable)
        entry.tap()
        let close = app.buttons["ai-session-tasks-close"]
        XCTAssertTrue(close.waitForExistence(timeout: 5))
        let notice = app.staticTexts["ai-session-tasks-runtime-notice"]
        XCTAssertFalse(notice.exists)
        let info = app.buttons["ai-session-tasks-info"]
        info.tap()
        XCTAssertTrue(notice.waitForExistence(timeout: 3))
        info.tap()
        XCTAssertFalse(notice.exists)
        XCTAssertTrue(app.staticTexts["ai-session-tasks-error"].waitForExistence(timeout: 5),
                      "自有未配置后端必须显式报错，不得伪造空任务列表")
        close.tap()
        XCTAssertFalse(close.exists)
        XCTAssertTrue(app.staticTexts["先检查文件，再执行处理。"].exists)
    }

    @MainActor func testToolRunsStayBetweenTheirOwnTextDuringStreaming() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--tool-order-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
        app.buttons["创作中心"].tap()
        let first = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "file_read ×1")).firstMatch
        let intro = app.staticTexts["先检查文件，再执行处理。"]
        let answerA = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "A 段说明：文件检查已经完成。")).firstMatch
        XCTAssertTrue(first.waitForExistence(timeout: 10))
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "tool-order-initial"; before.lifetime = .keepAlways; add(before)
        XCTAssertLessThan(intro.frame.maxY, first.frame.minY)
        XCTAssertLessThan(first.frame.maxY, answerA.frame.minY)
        first.tap()
        app.buttons["conversation-tool-tool-a1"].tap()
        XCTAssertTrue(app.staticTexts["A1 执行结果"].waitForExistence(timeout: 3))
        app.buttons["tool-order-advance"].tap()
        let second = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "工具调用 1 次，运行中")).firstMatch
        XCTAssertTrue(second.waitForExistence(timeout: 5))
        XCTAssertTrue(first.label.contains("工具调用 2 次"))
        XCTAssertLessThan(answerA.frame.maxY, second.frame.minY)
        XCTAssertTrue(app.staticTexts["A1 执行结果"].exists, "新增工具不能关闭原组")
        let streaming = XCTAttachment(screenshot: app.screenshot())
        streaming.name = "tool-order-next-run-streaming"; streaming.lifetime = .keepAlways; add(streaming)
        app.buttons["tool-order-advance"].tap()
        let answerB = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "B 段说明：处理结果已经核对。")).firstMatch
        let third = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "file_write ×1")).firstMatch
        let completedSecond = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "工具调用 1 次，已完成")).firstMatch
        XCTAssertTrue(third.waitForExistence(timeout: 5))
        XCTAssertLessThan(completedSecond.frame.maxY, answerB.frame.minY)
        XCTAssertLessThan(answerB.frame.maxY, third.frame.minY)
        XCTAssertLessThan(third.frame.maxY, app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "C 段说明：全部完成。")).firstMatch.frame.minY)
        XCTAssertTrue(app.staticTexts["A1 执行结果"].exists)
        completedSecond.tap()
        app.buttons["conversation-tool-tool-b1"].tap()
        XCTAssertTrue(app.staticTexts["B1 执行结果"].waitForExistence(timeout: 3))
        // Opening B can move A's summary behind the translucent navigation bar.
        // AX still calls it hittable; scroll its full rectangle back into the canvas.
        guard let timeline = app.scrollViews.allElementsBoundByIndex.first(where: {
            $0.isHittable && $0.identifier != "ai-session-drawer" &&
                $0.frame.width > app.frame.width * 0.8
        }) else { XCTFail("实际创作中心消息视口不可用"); return }
        for _ in 0..<8 where first.frame.minY < timeline.frame.minY + 16 {
            timeline.swipeDown()
        }
        XCTAssertGreaterThanOrEqual(first.frame.minY, timeline.frame.minY + 16)
        first.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: app.staticTexts["A1 执行结果"])],
            timeout: 3), .completed)
        XCTAssertTrue(app.staticTexts["B1 执行结果"].exists, "折叠第一组不能折叠第二组")
        let complete = XCTAttachment(screenshot: app.screenshot())
        complete.name = "tool-order-complete-independent-groups"; complete.lifetime = .keepAlways; add(complete)
    }

    @MainActor private func launchSteeringFixture(archive: Bool = false, acknowledgementDelay: Int? = nil,
                                                 holdsFirstAcknowledgement: Bool = false) -> XCUIApplication {
        continueAfterFailure = false
        let app = XCUIApplication()
        // Root's first-launch notification preprompt can cover a tab that still
        // exists in AX. Override only this launch's argument domain: these tests
        // exercise steering, independently of the simulator's saved onboarding.
        app.launchArguments = ["--ai-ui-test", "--ai-steering-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        if archive { app.launchArguments.append("--ai-steering-archive-ui-test") }
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        if let acknowledgementDelay { app.launchEnvironment["MAICHAT_STEERING_ACK_DELAY_MS"] = String(acknowledgementDelay) }
        if holdsFirstAcknowledgement { app.launchEnvironment["MAICHAT_STEERING_HOLD_FIRST_ACK"] = "1" }
        app.launch()
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: tab)], timeout: 8), .completed,
            "创作中心必须能实际命中，不能把AX存在当作已进入页面")
        tab.tap()
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 8))
        return app
    }

    /// 空稿、有稿和等待回执时右侧都只保留附件加号；发送统一由真实键盘回车触发。
    @MainActor private func assertComposerShowsOnlyPlus(_ app: XCUIApplication,
                                                       file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertFalse(app.buttons["停止"].exists, file: file, line: line)
        XCTAssertFalse(app.buttons["ai-send-draft"].exists, file: file, line: line)
        XCTAssertFalse(app.buttons["发送给 AI"].exists, file: file, line: line)
        XCTAssertFalse(app.buttons["补充当前任务"].exists, file: file, line: line)
        let attachments = app.buttons["展开更多功能"]
        XCTAssertTrue(attachments.exists, file: file, line: line)
        XCTAssertTrue(attachments.isEnabled, file: file, line: line)
        XCTAssertTrue(attachments.isHittable, file: file, line: line)
    }

    @MainActor func testSteeringArchivePinsSurviveRejectionAndReleaseWithHistory() {
        let app = launchSteeringFixture(archive: true)
        defer { app.terminate() }
        app.buttons["steering-archive-check"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "归档引用与幂等通过"),
            object: app.staticTexts["steering-archive-result"])], timeout: 40), .completed,
            "必须用真实C++归档验证拒绝恢复草稿、未知回执幂等及接受后会话清理")
    }

    @MainActor func testBusyComposerSupplementsCapturedTurnAfterReceipt() {
        let app = launchSteeringFixture()
        defer { app.terminate() }
        assertComposerShowsOnlyPlus(app)
        assertSteeringTaskRemainsBusy(app)
        let editor = app.textViews["ai-composer"]
        editor.tap()
        editor.typeText("保留原图细节")
        assertComposerShowsOnlyPlus(app)
        editor.typeText("\n")
        let receipt = app.staticTexts["steering-receipt"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 1 · msg_fixture_turn_A"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 5), .completed)
        assertComposerShowsOnlyPlus(app)
        assertSteeringTaskRemainsBusy(app)
    }

    @MainActor func testBusyComposerOmitsStopAndKeepsAttachmentsAndSending() {
        let app = launchSteeringFixture()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        let emptyBefore = XCTAttachment(screenshot: app.screenshot())
        emptyBefore.name = "busy-composer-empty-only-plus"
        emptyBefore.lifetime = .keepAlways
        add(emptyBefore)
        assertComposerShowsOnlyPlus(app)
        let attachments = app.buttons["展开更多功能"]
        XCTAssertTrue(attachments.exists)
        XCTAssertTrue(attachments.isEnabled)
        attachments.tap()
        XCTAssertTrue(app.buttons["拍摄"].waitForExistence(timeout: 3), "忙碌时仍能打开相册/拍摄面板")
        XCTAssertTrue(app.buttons["相册"].exists)
        app.buttons["收起更多功能"].tap()
        assertSteeringTaskRemainsBusy(app)
        assertComposerShowsOnlyPlus(app)
        editor.tap()
        editor.typeText("补充细节")
        assertComposerShowsOnlyPlus(app)
        let draftScreenshot = XCTAttachment(screenshot: app.screenshot())
        draftScreenshot.name = "busy-composer-nonempty-draft-only-plus"
        draftScreenshot.lifetime = .keepAlways
        add(draftScreenshot)
        // 以真实 Root 的 AX 和非空草稿截图验证右侧只保留加号。
        XCTAssertEqual(editor.value as? String, "补充细节")
        editor.tap()
        for remaining in ["补充细", "补充", "补", ""] {
            editor.typeText(XCUIKeyboardKey.delete.rawValue)
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value == %@", remaining), object: editor)], timeout: 3), .completed,
                "每次删除必须真实减少一个字，不能按预期字数盲发聚合退格")
            XCTAssertEqual(editor.value as? String, remaining)
        }
        XCTAssertEqual(editor.value as? String, "")
        assertComposerShowsOnlyPlus(app)
        assertSteeringTaskRemainsBusy(app)
        let emptyScreenshot = XCTAttachment(screenshot: app.screenshot())
        emptyScreenshot.name = "busy-composer-cleared-draft-only-plus"
        emptyScreenshot.lifetime = .keepAlways
        add(emptyScreenshot)
    }

    /// 复用真实手动快门导入；空文字仍须开放键盘发送，并把照片交给普通持久队列。
    @MainActor func testAttachmentOnlyDraftEnqueuesUsingKeyboardSend() throws {
        #if DEBUG && targetEnvironment(simulator)
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-manual-camera-ui-test", "--owned-attachment-remote",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 12))
        tab.tap()
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 8))
        let plus = app.buttons["展开更多功能"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true"), object: plus)], timeout: 8), .completed)
        plus.tap()
        let camera = app.buttons["拍摄"]
        XCTAssertTrue(camera.waitForExistence(timeout: 3))
        camera.tap()
        let shutter = app.buttons["ai-manual-camera-shutter"]
        XCTAssertTrue(shutter.waitForExistence(timeout: 4))
        shutter.tap()
        let pending = app.scrollViews["ai-pending-attachments"]
        XCTAssertTrue(pending.waitForExistence(timeout: 8))
        XCTAssertTrue(pending.buttons.matching(NSPredicate(
            format: "label BEGINSWITH %@", "预览图片")).firstMatch.exists)
        let removals = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "ai-remove-attachment-"))
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "count == 1"), object: removals)], timeout: 8), .completed)
        let relativePath = String(removals.firstMatch.identifier.dropFirst("ai-remove-attachment-".count))
        let filename = (relativePath as NSString).lastPathComponent
        XCTAssertFalse(filename.isEmpty)
        XCTAssertEqual(editor.value as? String, "", "只有实际导入的照片，不填写说明文字")
        assertComposerShowsOnlyPlus(app)

        editor.tap()
        let keyboardSend = app.keyboards.buttons.matching(NSPredicate(
            format: "label ==[c] %@ OR label == %@ OR identifier ==[c] %@", "send", "发送", "send")).firstMatch
        XCTAssertTrue(keyboardSend.waitForExistence(timeout: 5))
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true"), object: keyboardSend)], timeout: 5), .completed,
            "空文字但有附件时，系统键盘发送键必须可用")
        let draft = XCTAttachment(screenshot: app.screenshot())
        draft.name = "attachment-only-draft-enabled-keyboard-send"
        draft.lifetime = .keepAlways
        add(draft)
        keyboardSend.tap()

        // 模拟 OSS 仍在上传，此时尚无远端回执。
        let outgoing = app.descendants(matching: .any).matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "outgoing-message-")).firstMatch
        XCTAssertTrue(outgoing.waitForExistence(timeout: 8), "键盘发送必须生成真实持久队列消息")
        // No remote ACK or model is available. A local image bubble must
        // already exist while the durable queue still owns this request.
        XCTAssertTrue(app.buttons["remote-im-message-image"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertFalse(outgoing.staticTexts["[附件] " + filename].exists)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: pending)], timeout: 8), .completed,
            "本地持久入队后，照片应从输入草稿转移到队列消息")
        XCTAssertEqual(editor.value as? String, "")
        assertComposerShowsOnlyPlus(app)
        let queued = XCTAttachment(screenshot: app.screenshot())
        queued.name = "attachment-only-keyboard-send-persisted-queue"
        queued.lifetime = .keepAlways
        add(queued)
        let image = app.buttons["remote-im-message-image"].firstMatch
        image.tap()
        let fullScreen = app.images["agent-image-preview"]
        XCTAssertTrue(fullScreen.waitForExistence(timeout: 5))
        XCTAssertTrue(app.keyboards.firstMatch.waitForNonExistence(timeout: 3))
        fullScreen.tap()
        XCTAssertTrue(outgoing.waitForNonExistence(timeout: 12))
        XCTAssertTrue(app.buttons["remote-im-message-image"].firstMatch.waitForExistence(timeout: 5))
        let echo = XCTAttachment(screenshot: app.screenshot())
        echo.name = "creator-image-echo"; echo.lifetime = .keepAlways; add(echo)
        #else
        throw XCTSkip("仅在 Debug 模拟器使用现有合成快门、真实导入和本地持久队列")
        #endif
    }

    @MainActor private func assertSteeringTaskRemainsBusy(_ app: XCUIApplication) {
        let state = app.staticTexts["steering-task-state"]
        XCTAssertTrue(state.waitForExistence(timeout: 3))
        XCTAssertEqual(state.value as? String,
                       "busy:true;session:switch-A;turn:msg_fixture_turn_A",
                       "任务/轮次必须保持原状态，不能以是否显示停止图标判断 busy")
    }

    @MainActor func testOutgoingQueueAcceptsFiveMessagesBeforeAcknowledgementsAndKeepsFIFO() throws {
        let app = launchSteeringFixture(holdsFirstAcknowledgement: true)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        let texts = ["第一条", "第二条", "第三条", "重复", "重复"]
        for (index, text) in texts.enumerated() {
            editor.tap()
            editor.typeText(text)
            assertComposerShowsOnlyPlus(app)
            XCTAssertTrue(editor.isEnabled, "前一条等待回执不能阻止键盘再次发送")
            editor.typeText("\n")
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 1.5), .completed,
                "持久入队后即清稿，不能等待尚未放行的native回执")
            if index == 1 {
                let ledger = try steeringLedger(app)
                XCTAssertEqual(ledger["accepted"] as? Int, 0, "第二条必须在第一条确认前已经本地收纳")
                XCTAssertEqual(ledger["ack_gate_waiting"] as? Bool, true)
            }
        }
        let held = try steeringLedger(app)
        XCTAssertEqual(held["accepted"] as? Int, 0, "明确放行前不应有接收确认")
        XCTAssertEqual(held["attempts"] as? Int, 1, "首条等待确认时不能越序投递后四条")
        XCTAssertEqual(held["pending_entries"] as? Int, 5, "五条都必须已经真实持久入队")
        XCTAssertEqual(held["ack_gate_waiting"] as? Bool, true)
        XCTAssertTrue(app.staticTexts["排队中"].exists)
        assertComposerShowsOnlyPlus(app)
        let queued = XCTAttachment(screenshot: app.screenshot())
        queued.name = "five-outgoing-messages-queued-during-native-ack"
        queued.lifetime = .keepAlways
        add(queued)
        let release = app.buttons["steering-release-first-ack"]
        XCTAssertTrue(release.isEnabled)
        release.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 5 · msg_fixture_turn_A"),
            object: app.staticTexts["steering-receipt"])], timeout: 25), .completed)
        let ledger = try steeringLedger(app)
        XCTAssertEqual(ledger["texts"] as? [String], texts)
        XCTAssertEqual(ledger["accepted"] as? Int, 5)
        XCTAssertEqual(Set(try XCTUnwrap(ledger["request_ids"] as? [String])).count, 5,
                       "同文两次键盘发送必须是两个独立消息")
        XCTAssertEqual(Set(try XCTUnwrap(ledger["turn_ids"] as? [String])), ["msg_fixture_turn_A"])
        assertSteeringTaskRemainsBusy(app)
        assertComposerShowsOnlyPlus(app)
    }

    /// 使用正常输入栏、真实持久队列和生产 Pump；仅宿主回执注入明确失败。
    /// 不触发供应商请求，原失败项保留，后续三项各派发一次且不需要额外 wake。
    @MainActor func testDefinitiveFailureAutomaticallyRetriesAndPreservesOnlyOneAcceptedMessage() throws {
        let app = launchSteeringFixture(acknowledgementDelay: 200)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        editor.tap(); editor.typeText("自动恢复样本\n")
        let accepted = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 3 · msg_fixture_turn_A"),
            object: app.staticTexts["steering-receipt"])
        XCTAssertEqual(XCTWaiter.wait(for: [accepted], timeout: 15), .completed)
        let ledger = try steeringLedger(app)
        XCTAssertEqual(ledger["attempts"] as? Int, 3)
        XCTAssertEqual(ledger["accepted"] as? Int, 1)
        XCTAssertEqual(Set(try XCTUnwrap(ledger["request_ids"] as? [String])).count, 1)
        XCTAssertFalse(app.buttons["ai-unsent-messages-entry"].exists)
        let proof = XCTAttachment(screenshot: app.screenshot())
        proof.name = "automatic-retry-one-accepted-message"; proof.lifetime = .keepAlways; add(proof)
    }

    @MainActor func testNewDraftDuringAutomaticRetrySurvivesFinalFailure() throws {
        let app = launchSteeringFixture(acknowledgementDelay: 200)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        editor.tap(); editor.typeText("收尾拒绝\n")
        // Inspect the fixture ledger without exposing transport progress in the bubble.
        let retrying = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value CONTAINS %@", "\"attempts\":1"),
            object: app.staticTexts["steering-ledger"])
        XCTAssertEqual(XCTWaiter.wait(for: [retrying], timeout: 8), .completed)
        XCTAssertFalse(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.exists)
        editor.tap(); editor.typeText("重试期间的新草稿")
        let failed = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "value CONTAINS %@ AND value CONTAINS %@", "\"attempts\":3", "\"failed\""),
            object: app.staticTexts["steering-ledger"])
        XCTAssertEqual(XCTWaiter.wait(for: [failed], timeout: 15), .completed)
        XCTAssertEqual(editor.value as? String, "重试期间的新草稿")
        XCTAssertTrue(app.staticTexts["收尾拒绝"].exists)
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.waitForExistence(timeout: 3))
        XCTAssertFalse(app.staticTexts["本次未发送成功，内容已保留，下次发送时会按顺序补发。"].exists)
        let ledger = try steeringLedger(app)
        XCTAssertEqual(ledger["attempts"] as? Int, 3)
        let proof = XCTAttachment(screenshot: app.screenshot())
        proof.name = "draft-entered-during-retry-is-retained"; proof.lifetime = .keepAlways; add(proof)
    }

    @MainActor func testFailedMessageIsResentBeforeTheNextNewMessageWithoutExtraOperations() throws {
        let app = launchSteeringFixture(acknowledgementDelay: 200)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        editor.tap(); editor.typeText("随下条补发样本\n")
        let failed = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "value CONTAINS %@ AND value CONTAINS %@", "\"attempts\":3", "\"failed\""),
            object: app.staticTexts["steering-ledger"])
        XCTAssertEqual(XCTWaiter.wait(for: [failed], timeout: 15), .completed)
        let original = try steeringLedger(app)
        let firstID = try XCTUnwrap((original["request_ids"] as? [String])?.first)
        XCTAssertTrue(app.staticTexts["随下条补发样本"].exists)
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.waitForExistence(timeout: 3))
        editor.tap(); editor.typeText("新的独立消息")
        XCTAssertEqual(editor.value as? String, "新的独立消息")
        XCTAssertTrue(app.staticTexts["随下条补发样本"].exists)
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.waitForExistence(timeout: 3))
        XCTAssertFalse(app.buttons["ai-unsent-messages-entry"].exists)
        XCTAssertFalse(app.staticTexts["本次未发送成功，内容已保留，下次发送时会按顺序补发。"].exists)
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "new-input-with-original-failure-indicator"; before.lifetime = .keepAlways; add(before)
        editor.typeText("\n")
        let complete = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "value CONTAINS %@ AND value CONTAINS %@", "\"accepted\":2", "\"pending_entries\":0"),
            object: app.staticTexts["steering-ledger"])
        XCTAssertEqual(XCTWaiter.wait(for: [complete], timeout: 15), .completed)
        let ledger = try steeringLedger(app)
        XCTAssertEqual(ledger["texts"] as? [String], Array(repeating: "随下条补发样本", count: 4) + ["新的独立消息"])
        let ids = try XCTUnwrap(ledger["request_ids"] as? [String])
        XCTAssertEqual(Array(ids.prefix(4)), Array(repeating: firstID, count: 4))
        XCTAssertEqual(Set(ids).count, 2)
        XCTAssertFalse(app.staticTexts["发送失败，内容已保留"].exists)
        let after = XCTAttachment(screenshot: app.screenshot())
        after.name = "old-and-new-messages-delivered-in-order"; after.lifetime = .keepAlways; add(after)
    }

    @MainActor func testOutgoingQueueDefinitiveFailureRetainsOriginalAndContinuesThreeInputs() throws {
        let app = launchSteeringFixture(holdsFirstAcknowledgement: true)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        let texts = ["收尾拒绝", "后续第二条", "后续第三条", "后续第四条"]
        for text in texts {
            editor.tap()
            editor.typeText(text + "\n")
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 3), .completed)
        }
        let held = try steeringLedger(app)
        XCTAssertEqual(held["attempts"] as? Int, 1)
        XCTAssertEqual(held["pending_entries"] as? Int, 4)
        XCTAssertFalse(app.staticTexts["排队中"].exists)
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "ios-outbox-first-held-and-three-queued"
        before.lifetime = .keepAlways
        add(before)
        app.buttons["steering-release-first-ack"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 6 · msg_fixture_turn_A"),
            object: app.staticTexts["steering-receipt"])], timeout: 20), .completed)
        let final = try steeringLedger(app)
        XCTAssertEqual(final["texts"] as? [String], [texts[0], texts[0]] + texts)
        XCTAssertEqual(final["attempts"] as? Int, 6)
        XCTAssertEqual(final["accepted"] as? Int, 3)
        XCTAssertEqual(final["pending_entries"] as? Int, 1)
        XCTAssertEqual(Set(try XCTUnwrap(final["request_ids"] as? [String])).count, 4)
        XCTAssertFalse(app.staticTexts["发送失败，内容已保留"].exists)
        XCTAssertTrue(app.staticTexts["收尾拒绝"].exists)
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.waitForExistence(timeout: 3))
        XCTAssertFalse(app.buttons["ai-unsent-messages-entry"].exists)
        XCTAssertFalse(app.staticTexts["排队中"].exists)
        let after = XCTAttachment(screenshot: app.screenshot())
        after.name = "ios-outbox-failure-retained-and-three-accepted"
        after.lifetime = .keepAlways
        add(after)
    }

    @MainActor private func steeringLedger(_ app: XCUIApplication) throws -> [String: Any] {
        let raw = try XCTUnwrap(app.staticTexts["steering-ledger"].value as? String)
        return try XCTUnwrap(JSONSerialization.jsonObject(with: Data(raw.utf8)) as? [String: Any])
    }

    @MainActor func testOutgoingQueueUnknownReceiptRetriesSameIDAndKeepsRejectedMessage() throws {
        let app = launchSteeringFixture()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        editor.tap()
        editor.typeText("重试补充")
        assertComposerShowsOnlyPlus(app)
        editor.typeText("\n")
        let receipt = app.staticTexts["steering-receipt"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "送达未知，队列保留"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(editor.value as? String, "")
        let retry = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch
        XCTAssertTrue(retry.waitForExistence(timeout: 5))
        retry.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 2 · msg_fixture_turn_A"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 5), .completed)
        assertComposerShowsOnlyPlus(app)
        let ledger = try steeringLedger(app)
        let ids = try XCTUnwrap(ledger["request_ids"] as? [String])
        XCTAssertEqual(ids.count, 2)
        XCTAssertEqual(ids.first, ids.last)
        XCTAssertEqual(ledger["accepted"] as? Int, 1, "未知回执重试不能产生第二条用户消息")
        XCTAssertTrue(editor.waitForExistence(timeout: 2))
        editor.tap()
        editor.typeText("收尾拒绝")
        assertComposerShowsOnlyPlus(app)
        editor.typeText("\n")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "收尾拒绝，未启动新任务"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(editor.value as? String, "")
        let failed = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "value CONTAINS %@ AND value CONTAINS %@", "\"attempts\":5", "\"failed\""),
            object: app.staticTexts["steering-ledger"])
        XCTAssertEqual(XCTWaiter.wait(for: [failed], timeout: 15), .completed)
        XCTAssertFalse(app.staticTexts["发送失败，内容已保留"].exists)
        XCTAssertTrue(app.staticTexts["收尾拒绝"].exists)
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).firstMatch.waitForExistence(timeout: 3))
    }

    @MainActor func testOutgoingQueueKeepsNewDraftAndAccountIsolatedAfterSelectionChanges() {
        let app = launchSteeringFixture(acknowledgementDelay: 1800)
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        editor.tap()
        editor.typeText("切会话保留")
        assertComposerShowsOnlyPlus(app)
        editor.typeText("\n")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 1.5), .completed)
        app.buttons["steering-other"].tap()
        editor.tap()
        editor.typeText("另一个会话的新草稿")
        let receipt = app.staticTexts["steering-receipt"]
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 1 · msg_fixture_turn_A"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(editor.value as? String, "另一个会话的新草稿")
        app.buttons["steering-current"].tap()
        XCTAssertEqual(editor.value as? String, "")
        XCTAssertEqual(receipt.label, "已落库 1 · msg_fixture_turn_A")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 5), .completed)
        assertComposerShowsOnlyPlus(app)
        editor.tap()
        editor.typeText("切账号保留")
        assertComposerShowsOnlyPlus(app)
        editor.typeText("\n")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", ""), object: editor)], timeout: 1.5), .completed)
        app.buttons["steering-account"].tap()
        editor.tap()
        editor.typeText("新账号的新草稿")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "已落库 2 · msg_fixture_turn_A"),
            object: receipt)], timeout: 5), .completed)
        XCTAssertEqual(editor.value as? String, "新账号的新草稿")
        XCTAssertFalse(app.staticTexts["切账号保留"].exists)
    }

    // 依靠真实媒体视图的无障碍身份确认切换，不再为测试往画面添加文件名标题。
    private func waitForPreview(_ preview: XCUIElement, named name: String,
                                timeout: TimeInterval = 8,
                                file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == true AND value == %@", name),
            object: preview)], timeout: timeout), .completed, file: file, line: line)
    }

    private func assertMediaHasNoTitle(_ app: XCUIApplication,
                                       file: StaticString = #filePath, line: UInt = #line) {
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(
            format: "label MATCHES %@", "^[0-9]+/[0-9]+ · .+")).firstMatch.exists,
            "初次打开和左右切换后均不能重新绘制文件名/序号标题", file: file, line: line)
        XCTAssertFalse(app.buttons["关闭图片预览"].exists, file: file, line: line)
    }

    @MainActor func testSessionRenameToolKeepsCurrentDraftAndPersistsTitle() async throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let base = "http://127.0.0.1:18390"
        let statusURL = URL(string: base + "/test/status")!
        guard let (_, response) = try? await URLSession.shared.data(from: statusURL),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机无付费 Session/Responses 模型 fixture")
        }
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: base + "/test/cert")!)
        let app = XCUIApplication()
        // 固定本用例的独立数据库目录，重启仍读同一 SQLite；不采用 standalone 人造会话列表。
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18390"
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL_PORT"] = "18389"
        app.launchEnvironment["MAICHAT_LOCAL_UI_SOCKET_PORT"] = "18391"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 35))
        app.buttons["创作中心"].tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 25))
        // 本用例验证改名/刷新，不重复审批 UI；通过正常设置切换本机测试会话的权限模式。
        app.buttons["更多"].tap()
        app.buttons["操作权限"].tap()
        XCTAssertTrue(app.buttons["完全访问"].waitForExistence(timeout: 5))
        app.buttons["完全访问"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", "完全访问"),
            object: app.buttons["操作权限"])], timeout: 10), .completed,
            "必须等待普通设置保存成功，不能把点击选项当成已切换权限模式")
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.65)).tap()
        let drawer = app.scrollViews["ai-session-drawer"]
        func openDrawer() {
            // The drawer remains mounted offscreen. Wait for the closing transition
            // and its input lock to finish before tapping the toolbar again.
            let toggle = app.buttons["对话列表"]
            let interactive = NSPredicate(format: "exists == true AND enabled == true AND hittable == true")
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: interactive, object: toggle)], timeout: 5), .completed)
            toggle.tap()
            XCTAssertTrue(drawer.waitForExistence(timeout: 5))
        }
        func capture(_ name: String) {
            let image = XCTAttachment(screenshot: app.screenshot())
            image.name = name
            image.lifetime = .keepAlways
            add(image)
        }
        openDrawer()
        let rows = app.buttons.matching(NSPredicate(
            format: "identifier BEGINSWITH 'ai-conversation-' AND identifier != 'ai-conversation-empty-draft'"))
        XCTAssertEqual(rows.count, 1, "全新隔离目录应只有初始会话，防止把其他会话当作当前会话")
        let originalIdentifier = try XCTUnwrap(rows.allElementsBoundByIndex.first?.identifier)
        let originalID = String(originalIdentifier.dropFirst("ai-conversation-".count))
        app.buttons[originalIdentifier].tap()
        let token = "rename-" + UUID().uuidString.prefix(8).lowercased()
        let marker = "session-rename-tool:" + token
        let title = "Pinned " + token
        let draft = "unsent draft " + token
        composer.tap()
        composer.typeText(draft)

        // 假 Mac 使用既有远端 prompt 协议触发当前本地 Agent，保留用户尚未发送的输入草稿。
        var delivered = false
        for _ in 0..<60 {
            var components = URLComponents(string: base + "/test/phone-prompt")!
            components.queryItems = [URLQueryItem(name: "text", value: marker)]
            var request = URLRequest(url: try XCTUnwrap(components.url))
            request.httpMethod = "POST"
            let (_, response) = try await URLSession.shared.data(for: request)
            if (response as? HTTPURLResponse)?.statusCode == 200 { delivered = true; break }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertTrue(delivered, "应在已有15秒presence周期内找到测试会话")
        let done = app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS 'SESSION_RENAME_TOOL_DONE'")).firstMatch
        XCTAssertTrue(done.waitForExistence(timeout: 30))
        XCTAssertEqual(composer.value as? String, draft, "远端改名不能清空当前未发送草稿或切走页面")
        let (statusData, _) = try await URLSession.shared.data(from: statusURL)
        let status = try XCTUnwrap(JSONSerialization.jsonObject(with: statusData) as? [String: Any])
        XCTAssertEqual(status["phoneSession"] as? String, originalID)
        let modelRequests = status["modelRequests"] as? [[String: Any]] ?? []
        let resultText = try XCTUnwrap(modelRequests.last(where: {
            ($0["latestText"] as? String)?.contains(marker) == true && $0["toolOutput"] as? Bool == true
        })?["toolOutputText"] as? String)
        let result = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(resultText.utf8)) as? [String: Any])
        XCTAssertEqual(result["session_id"] as? String, originalID, "工具必须修改执行上下文对应的当前 ID")
        XCTAssertEqual(result["title"] as? String, title)

        openDrawer()
        let renamed = app.buttons[originalIdentifier]
        XCTAssertTrue(renamed.waitForExistence(timeout: 10))
        XCTAssertTrue(renamed.label.contains(title), "列表必须读到同一 ID 的持久化新标题")
        capture("session-rename-current-id-and-title")
        renamed.tap()
        XCTAssertEqual(composer.value as? String, draft)
        openDrawer()
        app.buttons["新对话"].tap()
        composer.tap()
        composer.typeText("second-session " + token)
        composer.typeText("\n")
        // 正文和时间戳在同一个无障碍标签中。只允许精确的夹具回复和可选的当日时间。
        let received = app.staticTexts.matching(NSPredicate(
            format: "label MATCHES %@", #"收到(?:\s*·\s*[0-9]{1,2}:[0-9]{2})?"#)).firstMatch
        XCTAssertTrue(received.waitForExistence(timeout: 25))
        openDrawer()
        XCTAssertTrue(app.buttons[originalIdentifier].label.contains(title))
        app.buttons[originalIdentifier].tap()
        XCTAssertEqual(composer.value as? String, draft, "切换其他会话后原草稿仍应归属原 ID")

        app.terminate()
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 35))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 25))
        openDrawer()
        XCTAssertTrue(app.buttons[originalIdentifier].waitForExistence(timeout: 10))
        XCTAssertTrue(app.buttons[originalIdentifier].label.contains(title), "重启必须恢复原 ID 的手动标题")
        capture("session-rename-title-after-restart")
        app.buttons[originalIdentifier].tap()
        XCTAssertTrue(done.waitForExistence(timeout: 15), "重命名不得替换或清空原会话历史")
        // 当前产品草稿驻内存；本用例只要求切换不丢草稿，重启断言针对标题和历史持久化。
        #else
        throw XCTSkip("只使用模拟器独立数据库和本机模型 fixture")
        #endif
    }

    @MainActor func testPdfSecurityUsesNativeRenderAndPrivatePasswordForm() async throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let base = "http://127.0.0.1:18390"
        var health = URLRequest(url: URL(string: base + "/test/status")!)
        health.timeoutInterval = 3
        guard let (_, response) = try? await URLSession.shared.data(for: health),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要独立 18390 内存账号 fixture")
        }
        // 同轮账号改密测试可能先执行。只尝试两个明确的虚构口令，绝不修改共享账号或生产账号。
        var fixturePassword: String?
        for candidate in ["local sync UI test passphrase", "isolated password UI replacement"] {
            var request = URLRequest(url: URL(string: base + "/v1/auth/password/login")!)
            request.httpMethod = "POST"
            request.setValue("application/json", forHTTPHeaderField: "Content-Type")
            request.httpBody = try JSONSerialization.data(withJSONObject: ["account_id": "sync-ui-test",
                "password": candidate, "age_confirmed_14_plus": true, "device_slot": "ios_phone"])
            let (_, response) = try await URLSession.shared.data(for: request)
            if (response as? HTTPURLResponse)?.statusCode == 200 { fixturePassword = candidate; break }
        }
        let password = try XCTUnwrap(fixturePassword, "独立测试账号应能登录")
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: base + "/test/cert")!)
        let app = XCUIApplication()
        app.launchArguments = ["--pdf-security-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = password
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18390"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 35))
        app.buttons["创作中心"].tap()
        let run = app.buttons["pdf-security-run"]
        XCTAssertTrue(run.waitForExistence(timeout: 15))
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true"), object: run)], timeout: 35), .completed)
        func result(_ status: String) throws -> [String: Any] {
            let element = app.staticTexts["pdf-security-output"]
            let compact = "\"status\":\"\(status)\"", spaced = "\"status\": \"\(status)\""
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value CONTAINS %@ OR value CONTAINS %@", compact, spaced),
                object: element)], timeout: 30), .completed)
            let raw = try XCTUnwrap(element.value as? String)
            return try XCTUnwrap(JSONSerialization.jsonObject(with: Data(raw.utf8)) as? [String: Any])
        }
        run.tap()
        let field = app.secureTextFields["pdf-password-new"]
        XCTAssertTrue(field.waitForExistence(timeout: 10))
        app.buttons["pdf-password-cancel"].tap()
        XCTAssertEqual(try result("canceled")["output_exists"] as? Bool, false,
                       "取消原生密码输入不能生成输出 PDF")
        run.tap()
        XCTAssertTrue(field.waitForExistence(timeout: 10))
        let fakePassword = "PDF private fixture secret"
        field.tap()
        field.typeText(fakePassword)
        let confirmation = app.secureTextFields["pdf-password-confirm"]
        confirmation.tap()
        confirmation.typeText(fakePassword)
        XCTAssertTrue(app.keyboards.firstMatch.exists)
        let form = XCTAttachment(screenshot: app.screenshot())
        form.name = "pdf-private-native-form-keyboard-ready"
        form.lifetime = .keepAlways
        add(form)
        app.buttons["pdf-password-submit"].tap()
        let proof = try result("passed")
        XCTAssertEqual(proof["locked_without_password"] as? Bool, true)
        XCTAssertEqual(proof["wrong_password_rejected"] as? Bool, true)
        XCTAssertEqual(proof["content_readable"] as? Bool, true)
        // UIKit 的实际分页受系统版本/打印排版影响；保护只重写 PDF 对象，页数必须保持原样。
        let sourcePages = try XCTUnwrap(proof["source_pages"] as? Int)
        XCTAssertGreaterThan(sourcePages, 0)
        XCTAssertEqual(try XCTUnwrap(proof["encrypted_pages"] as? Int), sourcePages)
        XCTAssertFalse((app.staticTexts["pdf-security-output"].value as? String ?? "").contains(fakePassword))
        let encrypted = XCTAttachment(screenshot: app.screenshot())
        encrypted.name = "pdf-native-render-encrypted-independent-reader-proof"
        encrypted.lifetime = .keepAlways
        add(encrypted)
        #else
        throw XCTSkip("仅独立模拟器 fixture，不操作用户设备")
        #endif
    }

    @MainActor func testPasswordToolUsesSecureFormAndConfirmsServerChange() async throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        // 独立端口的内存账号可被本用例改密；绝不触碰共享 18190 或任何生产账号。
        let base = "http://127.0.0.1:18390"
        var health = URLRequest(url: URL(string: base + "/test/status")!)
        health.timeoutInterval = 3
        guard let (_, response) = try? await URLSession.shared.data(for: health),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要独立 18390 密码工具内存账号 fixture")
        }
        let (certificate, _) = try await URLSession.shared.data(
            from: URL(string: base + "/test/cert")!)
        let app = XCUIApplication()
        app.launchArguments = ["--password-tool-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18390"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        let open = app.buttons["password-tool-open"]
        XCTAssertTrue(open.waitForExistence(timeout: 30))
        let enabled = NSPredicate(format: "enabled == true")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(predicate: enabled, object: open)],
                                     timeout: 30), .completed)

        func safeOutput() throws -> [String: Any] {
            let element = app.staticTexts["password-tool-output"]
            let raw = element.value as? String ?? ""
            let object = try JSONSerialization.jsonObject(with: Data(raw.utf8))
            return try XCTUnwrap(object as? [String: Any])
        }
        func capture(_ name: String) {
            let attachment = XCTAttachment(screenshot: app.screenshot())
            attachment.name = name
            attachment.lifetime = .keepAlways
            add(attachment)
        }
        func queryStatus(_ expected: String) throws -> [String: Any] {
            app.buttons["password-tool-status"].tap()
            // execute 为异步入口；等待新状态写回，不能把按钮点击结束当作查询完成。
            let value = app.staticTexts["password-tool-output"]
            let compact = "\"status\":\"\(expected)\""
            let spaced = "\"status\": \"\(expected)\""
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value CONTAINS %@ OR value CONTAINS %@", compact, spaced),
                object: value)], timeout: 10), .completed)
            return try safeOutput()
        }
        open.tap()
        let firstPassword = app.secureTextFields["account-password-new"]
        XCTAssertTrue(firstPassword.waitForExistence(timeout: 10))
        app.buttons["account-password-close"].tap()
        XCTAssertTrue(open.waitForExistence(timeout: 10))
        let canceled = try queryStatus("canceled")
        XCTAssertEqual(canceled["status"] as? String, "canceled")
        XCTAssertEqual(canceled["opened"] as? Bool, true)
        XCTAssertEqual(canceled["changed"] as? Bool, false)
        let firstID = try XCTUnwrap(canceled["request_id"] as? String)

        open.tap()
        XCTAssertTrue(firstPassword.waitForExistence(timeout: 10))
        // 虚构口令仅输入正常安全控件；open/status 的请求和探针从不接收这个值。
        let replacement = "isolated password UI replacement"
        firstPassword.tap()
        firstPassword.typeText(replacement)
        let confirmation = app.secureTextFields["account-password-confirm"]
        confirmation.tap()
        confirmation.typeText(replacement)
        XCTAssertTrue(app.keyboards.firstMatch.exists)
        capture("password-tool-real-root-secure-form-keyboard-ready")
        app.buttons["account-password-save"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: firstPassword)], timeout: 20), .completed)
        let changed = try queryStatus("changed")
        XCTAssertEqual(changed["status"] as? String, "changed")
        XCTAssertEqual(changed["opened"] as? Bool, true)
        XCTAssertEqual(changed["changed"] as? Bool, true)
        XCTAssertNotEqual(changed["request_id"] as? String, firstID)
        let output = app.staticTexts["password-tool-output"].value as? String ?? ""
        XCTAssertFalse(output.contains(replacement), "密码不能进入工具输出或探针状态")
        XCTAssertFalse(output.contains("new_password"))
        capture("password-tool-changed-no-password-output")

        // 停 App 后独立登录验证真实 POST 已改密；不让新登录影响正在检查的 UI 状态。
        app.terminate()
        var login = URLRequest(url: URL(string: base + "/v1/auth/password/login")!)
        login.httpMethod = "POST"
        login.setValue("application/json", forHTTPHeaderField: "Content-Type")
        login.httpBody = try JSONSerialization.data(withJSONObject: [
            "account_id": "sync-ui-test", "password": replacement,
            "age_confirmed_14_plus": true, "device_slot": "ios_phone"])
        let (_, loginResponse) = try await URLSession.shared.data(for: login)
        XCTAssertEqual((loginResponse as? HTTPURLResponse)?.statusCode, 200,
                       "服务端必须接受新密码，不能仅验证页面显示成功")
        #else
        throw XCTSkip("只运行独立模拟器账号，不修改真机或生产密码")
        #endif
    }

    @MainActor func testConversationBarsCoverBottomSafeAreaWithLongContent() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        func capture(_ name: String) {
            let image = XCTAttachment(screenshot: app.screenshot())
            image.name = name
            image.lifetime = .keepAlways
            add(image)
        }
        func assertBottomCoverage(_ list: XCUIElement) {
            XCTAssertTrue(list.waitForExistence(timeout: 10))
            XCTAssertEqual(list.frame.maxY, app.frame.maxY, accuracy: 2,
                           "Scrolling content must reach behind the home indicator area")
        }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        let list = app.collectionViews.firstMatch
        assertBottomCoverage(list)
        list.swipeUp()
        list.swipeUp()
        XCTAssertLessThan(app.buttons["我的"].frame.maxY, app.frame.maxY - 20,
                          "Tab controls must remain above the home indicator")
        capture("real-root-message-list-bottom-safe-area")
        for _ in 0..<8 where !peer.isHittable { list.swipeDown() }
        peer.tap()
        let timeline = app.scrollViews["im-message-timeline"]
        assertBottomCoverage(timeline)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "边缘聊天消息 79")).firstMatch.waitForExistence(timeout: 10))
        timeline.swipeDown()
        capture("real-root-chat-composer-bottom-safe-area")
        app.buttons["返回会话列表"].tap()
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "历史消息 79")).firstMatch.waitForExistence(timeout: 15))
        // The retained offscreen drawer can be first in the accessibility tree.
        // Keep all safe-area/gesture assertions on the exposed conversation.
        let assistant = try XCTUnwrap(app.scrollViews.allElementsBoundByIndex.first {
            $0.isHittable && $0.identifier != "ai-session-drawer" &&
                $0.frame.width > app.frame.width * 0.8
        }, "The visible conversation scroll view must remain reachable")
        assertBottomCoverage(assistant)
        assistant.swipeDown()
        capture("real-root-assistant-composer-and-tab-safe-area")
        XCTAssertTrue(app.textViews["ai-composer"].isHittable)
        XCTAssertTrue(app.buttons["我的"].isHittable)
        #else
        throw XCTSkip("Uses isolated simulator state and the production RootView")
        #endif
    }

    @MainActor func testCurrentAppScreenshotUsesWindowWithoutScreenSharing() throws {
#if targetEnvironment(simulator)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--current-app-screen-capture-test"]
        app.launchEnvironment["MAICHAT_CURRENT_APP_CAPTURE_SMOKE"] = "YES"
        app.launch()
        XCTAssertTrue(app.buttons["current-app-capture-run"].waitForExistence(timeout: 15))
        app.buttons["current-app-capture-run"].tap()
        let status = app.staticTexts["current-app-capture-result"]
        XCTAssertTrue(status.waitForExistence(timeout: 5))
        let completed = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "label BEGINSWITH %@", "PASS source=current_app sharing=false"), object: status)
        XCTAssertEqual(XCTWaiter.wait(for: [completed], timeout: 15), .completed, status.label)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "current-app-capture-ordinary-and-host-contract"
        shot.lifetime = .keepAlways
        add(shot)
#else
        throw XCTSkip("隔离当前窗口截图验证仅使用模拟器")
#endif
    }

    @MainActor func testWelcomeMobileCapabilitiesRemainScrollAccessible() throws {
        #if targetEnvironment(simulator)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-welcome-ui-test"]
        app.launch()
        XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 15))
        XCTAssertFalse(app.staticTexts["AI 问答"].exists)
        XCTAssertFalse(app.staticTexts["图片创作"].exists)
        XCTAssertFalse(app.staticTexts["视频创作"].exists)
        XCTAssertTrue(app.textViews["ai-composer"].exists)
        XCTAssertTrue(app.staticTexts["会话定时任务"].exists)
        XCTAssertTrue(app.staticTexts["二维码生成"].exists)
        XCTAssertFalse(app.staticTexts["整屏截屏"].exists)
        let first = XCTAttachment(screenshot: app.screenshot())
        first.name = "ios-welcome-mobile-tools-top"
        first.lifetime = .keepAlways
        add(first)
        app.swipeUp()
        XCTAssertTrue(app.staticTexts["跨设备会话"].waitForExistence(timeout: 5))
        let last = XCTAttachment(screenshot: app.screenshot())
        last.name = "ios-welcome-mobile-tools-bottom"
        last.lifetime = .keepAlways
        add(last)
        #else
        throw XCTSkip("欢迎页测试使用隔离模拟器数据")
        #endif
    }

    @MainActor func testIOS27WelcomeShowsDeviceCapabilities() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("整屏截屏卡片仅在 iOS 27 真机出现")
        #else
        guard #available(iOS 27.0, *) else { throw XCTSkip("需要 iOS 27 真机") }
        let app = XCUIApplication()
        app.launch()
        guard app.buttons["创作中心"].waitForExistence(timeout: 20) else {
            throw XCTSkip("需要已登录的测试账号")
        }
        app.buttons["创作中心"].tap()
        if !app.staticTexts["从这里开始创作"].exists {
            app.buttons["对话列表"].tap()
            let empty = app.buttons.matching(
                NSPredicate(format: "identifier BEGINSWITH %@", "ai-conversation-")
            ).allElementsBoundByIndex.first(where: { $0.label == "新对话" })
            guard let empty else { throw XCTSkip("当前账号没有可复用的空对话") }
            empty.tap()
        }
        XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 12))
        XCTAssertTrue(app.staticTexts["整屏截屏"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["会话定时任务"].exists)
        let first = XCTAttachment(screenshot: app.screenshot())
        first.name = "ios27-welcome-platform-features-top"
        first.lifetime = .keepAlways
        add(first)
        app.swipeUp()
        XCTAssertTrue(app.staticTexts["拨号与发短信"].waitForExistence(timeout: 5))
        let last = XCTAttachment(screenshot: app.screenshot())
        last.name = "ios27-welcome-platform-features-bottom"
        last.lifetime = .keepAlways
        add(last)
        #endif
    }

    @MainActor func testScreenShareEntryOnIOS27Device() throws {
        #if MAICHAT_IOS_SCREEN_CAPTURE_TEST
        #if targetEnvironment(simulator)
        throw XCTSkip("模拟器 SDK 不提供 iOS ScreenCaptureKit")
        #else
        guard #available(iOS 27.0, *) else {
            throw XCTSkip("整屏共享从 iOS 27 开始提供")
        }
        let app = XCUIApplication()
        app.launch()
        guard app.buttons["创作中心"].waitForExistence(timeout: 20) else {
            throw XCTSkip("需要已登录的测试账号")
        }
        app.buttons["创作中心"].tap()
        let more = app.buttons["展开更多功能"]
        XCTAssertTrue(more.waitForExistence(timeout: 25))
        more.tap()
        XCTAssertTrue(app.buttons["共享屏幕"].waitForExistence(timeout: 8))
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "ios27-screen-share-entry"
        screenshot.lifetime = .keepAlways
        add(screenshot)
        app.buttons["共享屏幕"].tap()
        sleep(2)
        let systemPicker = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        systemPicker.name = "ios27-system-screen-picker"
        systemPicker.lifetime = .keepAlways
        add(systemPicker)
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        let fullDisplay = springboard.buttons["共享整个屏幕"]
        XCTAssertTrue(fullDisplay.waitForExistence(timeout: 8))
        fullDisplay.tap()
        XCTAssertTrue(app.staticTexts["正在共享整台设备屏幕"]
            .waitForExistence(timeout: 15))
        let settings = XCUIApplication(bundleIdentifier: "com.apple.Preferences")
        settings.activate()
        sleep(3)
        app.activate()
        let capture = app.buttons["截屏"]
        XCTAssertTrue(capture.waitForExistence(timeout: 12))
        capture.tap()
        XCTAssertTrue(app.staticTexts["待发送附件"]
            .waitForExistence(timeout: 8))
        let attached = XCTAttachment(screenshot: app.screenshot())
        attached.name = "ios27-captured-other-app-frame"
        attached.lifetime = .keepAlways
        add(attached)
        let remove = app.buttons.matching(
            NSPredicate(format: "label BEGINSWITH %@", "移除附件 mobile_screen_")
        ).firstMatch
        XCTAssertTrue(remove.waitForExistence(timeout: 8))
        remove.tap()
        app.buttons["停止共享"].tap()
        let stopped = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"),
            object: app.staticTexts["正在共享整台设备屏幕"]
        )
        XCTAssertEqual(XCTWaiter.wait(for: [stopped], timeout: 8), .completed)
        let finished = XCTAttachment(screenshot: app.screenshot())
        finished.name = "ios27-screen-share-stopped"
        finished.lifetime = .keepAlways
        add(finished)
        #endif
        #else
        throw XCTSkip("真机整屏测试需显式开启 MAICHAT_IOS_SCREEN_CAPTURE_TEST 编译条件")
        #endif
    }

    @MainActor func testSystemCalendarEventCreatesOnIsolatedSimulator() throws {
        guard ProcessInfo.processInfo.environment["MAICHAT_ISOLATED_CALENDAR_TEST"] == "1" else {
            throw XCTSkip("只在可删除的隔离模拟器上写入系统日历")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-calendar-ui-test"]
        app.launch()
        let create = app.buttons["ai-calendar-create-sample"]
        XCTAssertTrue(create.waitForExistence(timeout: 15))
        create.tap()
        let result = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "\"state\":\"created\"")
        ).firstMatch
        XCTAssertTrue(result.waitForExistence(timeout: 15),
                      "系统日历没有确认事件写入")
        let verified = XCTAttachment(screenshot: app.screenshot())
        verified.name = "isolated-system-calendar-created"
        verified.lifetime = .keepAlways
        add(verified)
    }

    @MainActor func testCloudDriveAgentPlaybackCacheLifecycle() throws {
        #if targetEnvironment(simulator)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launch()
        let lifecycle = app.buttons["cloud-drive-agent-cache-lifecycle"]
        XCTAssertTrue(lifecycle.waitForExistence(timeout: 25))
        lifecycle.tap()
        XCTAssertTrue(app.staticTexts["云盘播放关闭与切号通过"]
            .waitForExistence(timeout: 10))
        app.terminate()
        app.launch()
        let relaunch = app.buttons["cloud-drive-agent-cache-relaunch"]
        XCTAssertTrue(relaunch.waitForExistence(timeout: 20))
        relaunch.tap()
        XCTAssertTrue(app.staticTexts["云盘孤儿清理通过"].waitForExistence(timeout: 10))
        app.terminate()
        #else
        throw XCTSkip("云盘 Agent 播放缓存只在模拟器验证")
        #endif
    }

    @MainActor func testCloudDriveHostDisabledCode() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 disabled TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let trigger = app.buttons["cloud-drive-tool-smoke"]
        XCTAssertTrue(trigger.waitForExistence(timeout: 30))
        trigger.tap()
        XCTAssertTrue(app.staticTexts["工具列表错误: not_configured"]
            .waitForExistence(timeout: 15))
        app.terminate()
        #else
        throw XCTSkip("云盘错误码用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveHostPlayDelete() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let directStart = app.buttons["cloud-drive-upload-sample"]
        if !directStart.exists {
            let more = app.buttons["OverflowBarButtonItem"]
            if more.waitForExistence(timeout: 10) { more.tap() }
        }
        let start = directStart.exists ? directStart : app.buttons["上传样本"]
        XCTAssertTrue(start.waitForExistence(timeout: 30))
        start.tap()
        XCTAssertTrue(app.buttons[
            "cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
            .waitForExistence(timeout: 60))
        app.buttons["cloud-drive-tool-play-delete"].tap()
        let success = app.staticTexts["云盘工具已播放并删除"]
        let status = app.staticTexts.matching(
            NSPredicate(format: "label BEGINSWITH %@", "云盘工具")).firstMatch
        XCTAssertTrue(success.waitForExistence(timeout: 30),
                      "工具状态：\(status.exists ? status.label : "缺失")")
        let (rangeData, _) = try await URLSession.shared.data(
            from: URL(string: "http://127.0.0.1:18449/test/state")!)
        let rangeState = try XCTUnwrap(JSONSerialization.jsonObject(
            with: rangeData) as? [String: Any])
        XCTAssertGreaterThan(rangeState["range_requests"] as? Int ?? 0, 0,
                             "Agent 云盘视频应通过 HTTP Range 点播")
        XCTAssertTrue(app.staticTexts["还没有图片或视频"].waitForExistence(timeout: 15))
        app.terminate()
        #else
        throw XCTSkip("云盘工具宿主用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveHostImageOpenDelete() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        var reset = URLRequest(url: URL(string: "http://127.0.0.1:18449/test/reset")!)
        reset.httpMethod = "POST"
        let (_, resetResponse) = try await URLSession.shared.data(for: reset)
        XCTAssertEqual((resetResponse as? HTTPURLResponse)?.statusCode, 204)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        let run = app.buttons["cloud-drive-tool-image-open-delete"]
        XCTAssertTrue(run.waitForExistence(timeout: 30))
        run.tap()
        XCTAssertTrue(app.staticTexts["云盘图片工具已打开并删除"]
            .waitForExistence(timeout: 120))
        XCTAssertTrue(app.staticTexts["还没有图片或视频"].waitForExistence(timeout: 20))
        #else
        throw XCTSkip("云盘 Agent 图片用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveHostTools() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let trigger = app.buttons["cloud-drive-tool-smoke"]
        XCTAssertTrue(trigger.waitForExistence(timeout: 30))
        trigger.tap()
        XCTAssertTrue(app.staticTexts["云盘工具已受理上传"].waitForExistence(timeout: 30))
        app.terminate()
        #else
        throw XCTSkip("云盘工具宿主用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveHostPauseAndAbort() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449")!
        guard let (certificate, response) = try? await URLSession.shared.data(
            from: control.appendingPathComponent("test/cert")),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        var reset = URLRequest(url: control.appendingPathComponent("test/reset"))
        reset.httpMethod = "POST"
        let (_, resetResponse) = try await URLSession.shared.data(for: reset)
        XCTAssertEqual((resetResponse as? HTTPURLResponse)?.statusCode, 204)

        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let start = app.buttons["cloud-drive-upload-large-sample"]
        XCTAssertTrue(start.waitForExistence(timeout: 30))
        start.tap()
        let action = app.buttons["cloud-drive-tool-pause-abort"]
        XCTAssertTrue(action.waitForExistence(timeout: 20))
        var firstPartStored = false
        for _ in 0..<100 {
            let (data, _) = try await URLSession.shared.data(
                from: control.appendingPathComponent("test/state"))
            let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            if (state["parts"] as? [Int] ?? []).contains(1) {
                firstPartStored = true
                break
            }
            try await Task.sleep(for: .milliseconds(100))
        }
        XCTAssertTrue(firstPartStored, "服务器应收到首个分片")
        action.tap()
        XCTAssertTrue(app.staticTexts["云盘工具暂停并取消通过"].waitForExistence(timeout: 30))
        let (data, _) = try await URLSession.shared.data(
            from: control.appendingPathComponent("test/state"))
        let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(state["status"] as? String, "deleted",
                       "Agent 取消应同时删除 OSS 上传会话")
        app.terminate()
        #else
        throw XCTSkip("云盘工具宿主用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveDisabledShowsUnavailableState() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 disabled TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let me = app.buttons["我的"]
        XCTAssertTrue(me.waitForExistence(timeout: 35))
        me.tap()
        XCTAssertTrue(app.buttons["personal-profile-entry"].waitForExistence(timeout: 10))
        try await Task.sleep(for: .seconds(2))
        let cloud = app.buttons["云盘"]
        XCTAssertTrue(cloud.waitForExistence(timeout: 10))
        cloud.tap()
        XCTAssertTrue(app.staticTexts["云盘暂不可用"].waitForExistence(timeout: 15),
                      "云盘服务明确关闭时应显示不可用状态")
        app.terminate()
        #else
        throw XCTSkip("门控用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDrivePhotoKeepsOriginalName() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let trigger = app.buttons["cloud-drive-photo-original-name"]
        XCTAssertTrue(trigger.waitForExistence(timeout: 30))
        trigger.tap()
        XCTAssertTrue(app.staticTexts["IMG_0042.mp4"].waitForExistence(timeout: 60),
                      "相册源名称应写入云盘列表，而非 staging UUID")
        app.terminate()
        #else
        throw XCTSkip("相册命名用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveCrashCleanupKeepsResumableSource() async throws {
        #if targetEnvironment(simulator)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launch()
        let trigger = app.buttons["cloud-drive-cleanup-recovery"]
        XCTAssertTrue(trigger.waitForExistence(timeout: 30))
        trigger.tap()
        XCTAssertTrue(app.staticTexts["云盘缓存恢复通过"].waitForExistence(timeout: 10))
        app.terminate()
        #else
        throw XCTSkip("云盘缓存恢复用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveSlowPhotoImportRejectsAccountSwitch() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449")!
        guard let (certificate, response) = try? await URLSession.shared.data(
            from: control.appendingPathComponent("test/cert")),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        func sessions() async throws -> Int {
            let (data, _) = try await URLSession.shared.data(
                from: control.appendingPathComponent("test/state"))
            let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            return try XCTUnwrap(state["sessions"] as? Int)
        }
        let before = try await sessions()
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let trigger = app.buttons["cloud-drive-simulate-account-switch"]
        XCTAssertTrue(trigger.waitForExistence(timeout: 30))
        trigger.tap()
        XCTAssertTrue(app.staticTexts["已阻止跨账号上传"].waitForExistence(timeout: 10))
        let after = try await sessions()
        XCTAssertEqual(after, before,
                       "慢导入后切号不得向旧或新账号发起上传")
        app.terminate()
        #else
        throw XCTSkip("云盘切号用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDrivePauseRelaunchResumeReusesParts() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449")!
        guard let (certificate, response) = try? await URLSession.shared.data(
            from: control.appendingPathComponent("test/cert")),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let (initialData, _) = try await URLSession.shared.data(
            from: control.appendingPathComponent("test/state"))
        let initialState = try XCTUnwrap(
            JSONSerialization.jsonObject(with: initialData) as? [String: Any])
        let initialSessions = try XCTUnwrap(initialState["sessions"] as? Int)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let start = app.buttons["cloud-drive-upload-large-sample"]
        XCTAssertTrue(start.waitForExistence(timeout: 30))
        start.tap()
        let pause = app.buttons["暂停"].firstMatch
        XCTAssertTrue(pause.waitForExistence(timeout: 20))
        var firstPartStored = false
        for _ in 0..<100 {
            let (data, _) = try await URLSession.shared.data(
                from: control.appendingPathComponent("test/state"))
            let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            let parts = state["parts"] as? [Int] ?? []
            if parts.contains(1) { firstPartStored = true; break }
            try await Task.sleep(for: .milliseconds(100))
        }
        XCTAssertTrue(firstPartStored, "服务器应先收到第一分片")
        pause.tap()
        XCTAssertTrue(app.buttons["继续"].firstMatch.waitForExistence(timeout: 30))
        app.terminate()
        app.launch()
        let resume = app.buttons["继续"].firstMatch
        XCTAssertTrue(resume.waitForExistence(timeout: 30), "重启后应恢复未完成任务")
        let paused = XCTAttachment(screenshot: app.screenshot())
        paused.name = "cloud-drive-paused-after-relaunch"
        paused.lifetime = .keepAlways
        add(paused)
        app.buttons["cloud-drive-tool-resume"].tap()
        XCTAssertTrue(app.staticTexts["云盘工具已继续"].waitForExistence(timeout: 10))
        let video = app.buttons["cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
        XCTAssertTrue(video.waitForExistence(timeout: 120))
        let (data, _) = try await URLSession.shared.data(
            from: control.appendingPathComponent("test/state"))
        let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual(state["sessions"] as? Int, initialSessions + 1,
                       "续传应复用原上传会话和已完成分片")
        XCTAssertEqual(state["parts"] as? [Int], [1, 2, 3])
        app.terminate()
        #else
        throw XCTSkip("云盘续传用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveLocalUploadPlayDelete() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        addUIInterruptionMonitor(withDescription: "允许保存云盘视频") { alert in
            let allow = alert.buttons.matching(NSPredicate(
                format: "label CONTAINS[c] %@ OR label CONTAINS %@", "Allow", "允许")).firstMatch
            if allow.exists { allow.tap(); return true }
            return false
        }
        app.launch()
        let directUpload = app.buttons["cloud-drive-upload-sample"]
        if !directUpload.exists {
            let more = app.buttons["OverflowBarButtonItem"]
            if more.waitForExistence(timeout: 10) { more.tap() }
        }
        let upload = directUpload.exists ? directUpload : app.buttons["上传样本"]
        XCTAssertTrue(upload.waitForExistence(timeout: 30))
        upload.tap()
        let item = app.buttons["cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
        XCTAssertTrue(item.waitForExistence(timeout: 90))
        let uploaded = XCTAttachment(screenshot: app.screenshot())
        uploaded.name = "cloud-drive-local-uploaded"
        uploaded.lifetime = .keepAlways
        add(uploaded)
        item.tap()
        XCTAssertTrue(app.buttons["cloud-drive-image-close"].waitForExistence(timeout: 60))
        waitForMixedMedia(app, label: "1/1", state: "video:ready", active: true)
        let (rangeData, _) = try await URLSession.shared.data(
            from: URL(string: "http://127.0.0.1:18449/test/state")!)
        let rangeState = try XCTUnwrap(JSONSerialization.jsonObject(
            with: rangeData) as? [String: Any])
        XCTAssertGreaterThan(rangeState["range_requests"] as? Int ?? 0, 0,
                             "云盘视频应通过 HTTP Range 分片点播")
        let streaming = XCTAttachment(screenshot: app.screenshot())
        streaming.name = "cloud-drive-local-range-playback"
        streaming.lifetime = .keepAlways
        add(streaming)
        app.buttons["cloud-drive-image-close"].tap()
        let save = app.buttons["cloud-drive-video-menu-123e4567-e89b-42d3-a456-426614174000"]
        XCTAssertTrue(save.waitForExistence(timeout: 10))
        save.tap()
        let saveMenu = XCTAttachment(screenshot: app.screenshot())
        saveMenu.name = "cloud-drive-direct-save-progress"
        saveMenu.lifetime = .keepAlways
        add(saveMenu)
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        if springboard.alerts.firstMatch.waitForExistence(timeout: 2) {
            app.tap() // Trigger the first-use Photos interruption monitor.
        }
        XCTAssertTrue(app.staticTexts["已保存到相册"].waitForExistence(timeout: 60))
        let row = app.otherElements["cloud-drive-row-123e4567-e89b-42d3-a456-426614174000"]
        let remove = app.buttons["cloud-drive-delete-123e4567-e89b-42d3-a456-426614174000"]
        row.swipeRight()
        XCTAssertFalse(remove.exists, "右滑不能显示删除按钮")
        row.swipeLeft()
        XCTAssertTrue(remove.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(remove.frame.midX, row.frame.midX, "左滑后删除按钮应出现在右侧")
        XCTAssertTrue(item.exists, "完整左滑只能显示按钮，不能直接删除")
        let trailing = XCTAttachment(screenshot: app.screenshot())
        trailing.name = "cloud-drive-video-left-swipe-delete"
        trailing.lifetime = .keepAlways
        add(trailing)
        remove.tap()
        app.buttons["删除文件"].tap()
        XCTAssertTrue(app.staticTexts["还没有图片或视频"].waitForExistence(timeout: 30))
        app.terminate()
        #else
        throw XCTSkip("云盘 UI 用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveLocalHlgVodPlayback() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        let (certificate, response) = try await URLSession.shared.data(from: control)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
        let (initialStateData, _) = try await URLSession.shared.data(
            from: URL(string: "http://127.0.0.1:18449/test/state")!)
        let initialState = try XCTUnwrap(JSONSerialization.jsonObject(
            with: initialStateData) as? [String: Any])
        guard initialState["status"] as? String == "ready",
              (initialState["size"] as? Int ?? 0) > 10_000_000 else {
            throw XCTSkip("仅在本地 TLS fixture 显式加载 HLG 原片时运行")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        let item = app.buttons["cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
        XCTAssertTrue(item.waitForExistence(timeout: 30))
        item.tap()
        let close = app.buttons["cloud-drive-image-close"]
        XCTAssertTrue(close.waitForExistence(timeout: 30))
        try await Task.sleep(for: .seconds(3))
        XCTAssertTrue(app.buttons["ffplay-pause"].exists)
        let speed = app.buttons["ffplay-speed"]
        speed.tap()
        app.buttons["ffplay-speed-1.5"].tap()
        XCTAssertEqual(speed.label, "播放倍速 1.5×")
        try await Task.sleep(for: .seconds(2))
        let playing = XCTAttachment(screenshot: app.screenshot())
        playing.name = "cloud-drive-local-hlg-vod-frame"
        playing.lifetime = .keepAlways
        add(playing)
        close.tap()
        let (stateData, _) = try await URLSession.shared.data(
            from: URL(string: "http://127.0.0.1:18449/test/state")!)
        let state = try XCTUnwrap(JSONSerialization.jsonObject(
            with: stateData) as? [String: Any])
        XCTAssertGreaterThan(state["range_requests"] as? Int ?? 0, 0)
        #else
        throw XCTSkip("HLG VOD 用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveImageUploadPreviewDelete() async throws {
        continueAfterFailure = false
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        var reset = URLRequest(url: URL(string: "http://127.0.0.1:18449/test/reset")!)
        reset.httpMethod = "POST"
        _ = try await URLSession.shared.data(for: reset)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        let directUpload = app.buttons["cloud-drive-upload-image-sample"]
        if !directUpload.exists {
            let more = app.buttons["OverflowBarButtonItem"]
            if more.waitForExistence(timeout: 10) { more.tap() }
        }
        let upload = directUpload.exists ? directUpload : app.buttons["上传图片样本"]
        XCTAssertTrue(upload.waitForExistence(timeout: 30))
        upload.tap()
        let id = "123e4567-e89b-42d3-a456-426614174000"
        let image = app.buttons["cloud-drive-play-\(id)"]
        XCTAssertTrue(image.waitForExistence(timeout: 90))
        XCTAssertEqual(image.label, "查看图片")
        let uploaded = XCTAttachment(screenshot: app.screenshot())
        uploaded.name = "cloud-drive-image-uploaded"
        uploaded.lifetime = .keepAlways
        add(uploaded)
        image.tap()
        let close = app.buttons["cloud-drive-image-close"]
        XCTAssertTrue(close.waitForExistence(timeout: 60))
        let fullImage = XCTAttachment(screenshot: app.screenshot())
        fullImage.name = "cloud-drive-image-preview"
        fullImage.lifetime = .keepAlways
        add(fullImage)
        close.tap()
        XCTAssertFalse(app.buttons["cloud-drive-video-menu-\(id)"].exists,
                       "图片可直接点开，不应再有重复的查看菜单")
        let row = app.otherElements["cloud-drive-row-\(id)"]
        XCTAssertTrue(row.waitForExistence(timeout: 10))
        XCTAssertFalse(app.buttons["cloud-drive-delete-\(id)"].exists)
        row.swipeRight()
        let remove = app.buttons["cloud-drive-delete-\(id)"]
        XCTAssertFalse(remove.exists, "右滑不能显示删除按钮")
        row.swipeLeft()
        XCTAssertTrue(remove.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(remove.frame.midX, row.frame.midX, "左滑后删除按钮应出现在右侧")
        XCTAssertTrue(image.exists, "完整左滑只能显示删除按钮，不能直接删除文件")
        let revealed = XCTAttachment(screenshot: app.screenshot())
        revealed.name = "cloud-drive-image-left-swipe-delete"
        revealed.lifetime = .keepAlways
        add(revealed)
        remove.tap()
        let confirmation = app.alerts["从我的云盘删除这个文件？"]
        XCTAssertTrue(confirmation.waitForExistence(timeout: 5))
        XCTAssertEqual(confirmation.frame.midY, app.frame.midY,
                       accuracy: app.frame.height * 0.1,
                       "删除确认必须居中，不能锚到滚动页面顶部")
        let centered = XCTAttachment(screenshot: app.screenshot())
        centered.name = "cloud-drive-centered-delete-confirmation"
        centered.lifetime = .keepAlways
        add(centered)
        confirmation.buttons["取消"].tap()
        XCTAssertTrue(image.exists, "取消删除后文件应保留")
        remove.tap()
        app.buttons["删除文件"].tap()
        XCTAssertTrue(app.staticTexts["还没有图片或视频"].waitForExistence(timeout: 30))
        #else
        throw XCTSkip("云盘图片 UI 用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testCloudDriveImagesPageContinuouslyAndKeepZoomGesture() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-image-pager-test"]
        app.launch()
        app.buttons["cloud-drive-pager-fixture-open"].tap()
        let counter = app.staticTexts["cloud-drive-image-counter"]
        XCTAssertTrue(counter.waitForExistence(timeout: 10))
        XCTAssertTrue(counter.label.hasPrefix("1/3"))
        let image = app.images["cloud-drive-image-preview"].firstMatch
        XCTAssertTrue(image.waitForExistence(timeout: 10))
        image.swipeRight()
        XCTAssertTrue(counter.label.hasPrefix("1/3"), "第一张不能循环到末尾")
        image.swipeLeft()
        XCTAssertTrue(counter.label.hasPrefix("2/3"))
        let retry = app.buttons["cloud-drive-image-retry"]
        XCTAssertTrue(retry.waitForExistence(timeout: 5), "加载失败应保留当前页并提供重试")
        retry.tap()
        XCTAssertTrue(image.waitForExistence(timeout: 10))
        image.doubleTap()
        image.swipeLeft()
        XCTAssertTrue(counter.label.hasPrefix("2/3"), "放大图片时横拖应只平移图片")
        image.doubleTap()
        image.swipeLeft()
        XCTAssertTrue(counter.label.hasPrefix("3/3"))
        image.swipeLeft()
        XCTAssertTrue(counter.label.hasPrefix("3/3"), "最后一张不能循环到开头")
        image.swipeRight()
        XCTAssertTrue(counter.label.hasPrefix("2/3"))
        let middle = XCTAttachment(screenshot: app.screenshot())
        middle.name = "cloud-drive-image-pager-middle"
        middle.lifetime = .keepAlways
        add(middle)
        image.swipeRight()
        XCTAssertTrue(counter.label.hasPrefix("1/3"))
        app.buttons["cloud-drive-image-close"].tap()
        XCTAssertTrue(app.staticTexts["云盘图片缓存已清理"].waitForExistence(timeout: 5))
        #else
        throw XCTSkip("连续图片手势测试使用隔离模拟器素材")
        #endif
    }

    @MainActor private func launchCloudMixedMediaFixture() async throws -> XCUIApplication {
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        var reset = URLRequest(url: URL(string: "http://127.0.0.1:18449/test/reset")!)
        reset.httpMethod = "POST"
        _ = try await URLSession.shared.data(for: reset)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-mixed-media-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] = "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        XCTAssertTrue(app.buttons["cloud-mixed-open-image"].waitForExistence(timeout: 90),
                      "普通 Swift 云盘上传未准备好混合媒体")
        return app
    }

    @MainActor private func waitForMixedMedia(_ app: XCUIApplication,
                                              label: String, state: String,
                                              active: Bool) {
        let counter = app.staticTexts["cloud-drive-image-counter"]
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "label BEGINSWITH %@ AND value CONTAINS %@ AND value CONTAINS %@ AND value CONTAINS %@",
            label, state, active ? ";active=1;" : ";active=0;",
            active ? ";owned_active=1" : ";owned_active=0"), object: counter)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 30), .completed)
    }

    @MainActor func testCloudDriveMixedImagesAndVodKeepOnePagerAndStopOldVideo() async throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let app = try await launchCloudMixedMediaFixture()
        defer { app.terminate() }
        app.buttons["cloud-mixed-open-image"].tap()
        waitForMixedMedia(app, label: "1/3", state: "image:ready", active: false)
        app.images["cloud-drive-image-preview"].firstMatch.swipeLeft()
        waitForMixedMedia(app, label: "2/3", state: "video:ready", active: true)
        let pause = app.buttons["ffplay-pause"]
        XCTAssertTrue(pause.waitForExistence(timeout: 5))
        pause.tap()
        XCTAssertEqual(pause.label, "播放视频")
        let slider = app.sliders["ffplay-seek"]
        XCTAssertTrue(slider.exists)
        slider.coordinate(withNormalizedOffset: CGVector(dx: 0.15, dy: 0.5))
            .press(forDuration: 0.1, thenDragTo: slider.coordinate(
                withNormalizedOffset: CGVector(dx: 0.65, dy: 0.5)))
        XCTAssertTrue(app.staticTexts["cloud-drive-image-counter"].label.hasPrefix("2/3"),
                      "拖动视频进度条不能切换媒体")
        let videoFrame = XCTAttachment(screenshot: app.screenshot())
        videoFrame.name = "cloud-mixed-vod-paused-first-frame"
        videoFrame.lifetime = .keepAlways
        add(videoFrame)
        app.swipeLeft()
        waitForMixedMedia(app, label: "3/3", state: "image:ready", active: false)
        app.swipeRight()
        waitForMixedMedia(app, label: "2/3", state: "video:ready", active: true)
        let returned = XCTAttachment(screenshot: app.screenshot())
        returned.name = "cloud-mixed-vod-reopened"
        returned.lifetime = .keepAlways
        add(returned)
        app.buttons["cloud-drive-image-close"].tap()
        XCTAssertTrue(app.staticTexts["混合预览已停止且缓存已清理；视频打开2次"]
            .waitForExistence(timeout: 5))
        let (data, _) = try await URLSession.shared.data(
            from: URL(string: "http://127.0.0.1:18449/test/state")!)
        let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertGreaterThan(state["range_requests"] as? Int ?? 0, 0,
                             "混合预览的视频必须使用真实共享 VOD Range 请求")
        #else
        throw XCTSkip("混合媒体预览使用隔离模拟器服务")
        #endif
    }

    @MainActor func testCloudDriveMixedPagerStartsFromVideoAndNavigatesBothWays() async throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let app = try await launchCloudMixedMediaFixture()
        defer { app.terminate() }
        app.buttons["cloud-mixed-open-video"].tap()
        waitForMixedMedia(app, label: "2/3", state: "video:ready", active: true)
        app.swipeRight()
        waitForMixedMedia(app, label: "1/3", state: "image:ready", active: false)
        app.swipeLeft()
        waitForMixedMedia(app, label: "2/3", state: "video:ready", active: true)
        app.swipeLeft()
        waitForMixedMedia(app, label: "3/3", state: "image:ready", active: false)
        app.buttons["cloud-drive-image-close"].tap()
        XCTAssertTrue(app.staticTexts["混合预览已停止且缓存已清理；视频打开2次"]
            .waitForExistence(timeout: 5))
        #else
        throw XCTSkip("混合媒体预览使用隔离模拟器服务")
        #endif
    }

    @MainActor func testCloudDriveImagesAppendMetadataWithoutReplacingCurrentPage() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-image-pager-test"]
        app.launchEnvironment["MAICHAT_CLOUD_PAGER_APPEND_TEST"] = "YES"
        app.launch()
        app.buttons["cloud-drive-pager-fixture-open"].tap()
        let counter = app.staticTexts["cloud-drive-image-counter"]
        XCTAssertTrue(counter.waitForExistence(timeout: 10))
        XCTAssertTrue(counter.label.contains("已加载2"))
        let expanded = XCTNSPredicateExpectation(predicate: NSPredicate(
            format: "label BEGINSWITH %@", "1/3"), object: counter)
        XCTAssertEqual(XCTWaiter.wait(for: [expanded], timeout: 10), .completed)
        let image = app.images["cloud-drive-image-preview"].firstMatch
        image.swipeLeft()
        app.buttons["cloud-drive-image-retry"].tap()
        image.swipeLeft()
        XCTAssertTrue(counter.label.hasPrefix("3/3"), "追加页应能继续左滑进入")
        app.buttons["cloud-drive-image-close"].tap()
        XCTAssertTrue(app.staticTexts["云盘图片缓存已清理"].waitForExistence(timeout: 5))
        #else
        throw XCTSkip("分页元数据使用隔离模拟器素材")
        #endif
    }

    @MainActor func testCloudDriveFolderAgentTools() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        var reset = URLRequest(url: URL(string: "http://127.0.0.1:18449/test/reset")!)
        reset.httpMethod = "POST"
        _ = try await URLSession.shared.data(for: reset)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--cloud-drive-ui-test", "--cloud-drive-folder-tool-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] = "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        defer { app.terminate() }
        let direct = app.buttons["cloud-drive-upload-sample"]
        if !direct.exists {
            let more = app.buttons["OverflowBarButtonItem"]
            if more.waitForExistence(timeout: 10) { more.tap() }
        }
        let upload = direct.exists ? direct : app.buttons["上传样本"]
        XCTAssertTrue(upload.waitForExistence(timeout: 20))
        upload.tap()
        XCTAssertTrue(app.buttons["cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
            .waitForExistence(timeout: 60))
        app.buttons["cloud-drive-folder-tools-test"].tap()
        XCTAssertTrue(app.staticTexts["云盘分组工具全链路通过"].waitForExistence(timeout: 60))
        #else
        throw XCTSkip("云盘工具链路使用隔离模拟器服务")
        #endif
    }

    @MainActor func testCloudDriveNormalAppTabAndEmptyState() async throws {
        #if targetEnvironment(simulator)
        let control = URL(string: "http://127.0.0.1:18449/test/cert")!
        guard let (certificate, response) = try? await URLSession.shared.data(from: control),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机云盘 TLS 测试服务")
        }
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] =
            "https://localhost:18448"
        app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        let tabs = ["消息", "云盘", "创作中心", "好友列表", "我的"]
            .map { app.buttons[$0] }
        for tab in tabs { XCTAssertTrue(tab.waitForExistence(timeout: 35)) }
        for index in 1..<tabs.count {
            XCTAssertLessThan(tabs[index - 1].frame.midX, tabs[index].frame.midX,
                              "底栏顺序应为消息、云盘、创作中心、好友列表、我的")
        }
        let cloud = tabs[1]
        XCTAssertTrue(cloud.waitForExistence(timeout: 35))
        cloud.tap()
        XCTAssertFalse(app.staticTexts["我的云盘"].exists)
        XCTAssertTrue(app.staticTexts["云盘空间"].waitForExistence(timeout: 15))
        let ownVideo = app.buttons[
            "cloud-drive-play-123e4567-e89b-42d3-a456-426614174000"]
        XCTAssertTrue(app.staticTexts["还没有图片或视频"].waitForExistence(timeout: 3) ||
                      ownVideo.waitForExistence(timeout: 3))
        let fakeIMError = app.staticTexts.matching(
            NSPredicate(format: "label BEGINSWITH %@", "IM 操作失败")).firstMatch
        if fakeIMError.exists { fakeIMError.tap() }
        tabs[4].tap()
        XCTAssertTrue(app.buttons["personal-profile-entry"].waitForExistence(timeout: 10))
        XCTAssertFalse(app.buttons["my-cloud-drive-entry"].exists,
                       "云盘只应保留底栏入口")
        cloud.tap()
        XCTAssertTrue(app.staticTexts["云盘空间"].waitForExistence(timeout: 15))
        let attachment = XCTAttachment(screenshot: app.screenshot())
        attachment.name = "cloud-drive-normal-app-empty"
        attachment.lifetime = .keepAlways
        add(attachment)
        app.terminate()
        #else
        throw XCTSkip("云盘 UI 用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testVideoCircleNormalAppOpensPlaysAndReturns() async throws {
        #if targetEnvironment(simulator)
        let fixture = URL(string: "http://127.0.0.1:18290")!
        let (statusData, statusResponse) = try await URLSession.shared.data(
            from: fixture.appendingPathComponent("test/video-circle/status"))
        guard (statusResponse as? HTTPURLResponse)?.statusCode == 200,
              let object = try JSONSerialization.jsonObject(with: statusData) as? [String: Any],
              let posts = object["posts"] as? [[String: Any]],
              let postID = posts.first(where: { $0["status"] as? String == "approved" })?["id"]
                as? String else { throw XCTSkip("需要本机已审核测试视频") }
        let (certificate, _) = try await URLSession.shared.data(
            from: fixture.appendingPathComponent("test/cert"))
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-viewer"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18290"
        app.launchEnvironment["MAICHAT_LOCAL_VIDEO_CIRCLE_URL"] = "https://localhost:18445"
        app.launchEnvironment["MAICHAT_LOCAL_VIDEO_CIRCLE_CA_BASE64"] =
            certificate.base64EncodedString()
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 35))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        let entry = app.buttons["ai-video-circle-entry"]
        XCTAssertTrue(entry.waitForExistence(timeout: 35))
        let beforeTap = XCTAttachment(screenshot: app.screenshot())
        beforeTap.name = "video-circle-before-first-tap"
        beforeTap.lifetime = .keepAlways
        add(beforeTap)
        try await Task.sleep(for: .seconds(1))
        // The visible header control responds at this screen point; XCUITest's
        // synthesized element-center tap misses it despite reporting a 64pt frame.
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.82, dy: 0.10)).tap()
        guard app.otherElements["video-circle-screen"].waitForExistence(timeout: 5) else {
            let afterTap = XCTAttachment(screenshot: app.screenshot())
            afterTap.name = "video-circle-after-first-tap"
            afterTap.lifetime = .keepAlways
            add(afterTap)
            XCTFail("正常 App 首次点击后视频圈未打开；frame=\(entry.frame)")
            app.terminate()
            return
        }
        let play = app.buttons["video-circle-play-\(postID)"]
        XCTAssertTrue(play.waitForExistence(timeout: 15))
        let entered = XCTAttachment(screenshot: app.screenshot())
        entered.name = "video-circle-normal-app-opened"
        entered.lifetime = .keepAlways
        add(entered)
        play.tap()
        let closePlayer = app.buttons["ffplay-close"]
        XCTAssertTrue(closePlayer.waitForExistence(timeout: 120))
        let playback = XCTAttachment(screenshot: app.screenshot())
        playback.name = "video-circle-normal-app-playback"
        playback.lifetime = .keepAlways
        add(playback)
        closePlayer.tap()
        app.buttons["video-circle-close"].tap()
        XCTAssertTrue(entry.waitForExistence(timeout: 10))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.82, dy: 0.10)).tap()
        XCTAssertTrue(play.waitForExistence(timeout: 15))
        app.buttons["video-circle-close"].tap()
        XCTAssertTrue(entry.waitForExistence(timeout: 10))
        app.terminate()
        #else
        throw XCTSkip("正常 App 视频圈 UI 用例只运行于隔离模拟器")
        #endif
    }

    @MainActor func testVideoCircleLocalTwoAccountPublishReviewPlaybackWithdraw() async throws {
        #if targetEnvironment(simulator)
        executionTimeAllowance = 600
        let fixture = URL(string: "http://127.0.0.1:18290")!
        let source = try XCTUnwrap(Bundle(for: Self.self).url(
            forResource: "video-circle-source", withExtension: "mp4"))
        XCTAssertGreaterThan(try Data(contentsOf: source).count, 0)
        let (certificate, certificateResponse) = try await URLSession.shared.data(
            from: fixture.appendingPathComponent("test/cert"))
        guard (certificateResponse as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机视频圈假 auth/OSS 服务")
        }

        func launch(account: String, normalApp: Bool = false) -> XCUIApplication {
            let app = XCUIApplication()
            if !normalApp {
                app.launchArguments = ["--ai-ui-test", "--video-circle-ui-test"]
            }
            app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = account
            app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
                "local sync UI test passphrase"
            app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18290"
            app.launchEnvironment["MAICHAT_LOCAL_VIDEO_CIRCLE_URL"] =
                "https://localhost:18445"
            app.launchEnvironment["MAICHAT_LOCAL_VIDEO_CIRCLE_CA_BASE64"] =
                certificate.base64EncodedString()
            app.launch()
            return app
        }
        func capture(_ app: XCUIApplication, _ name: String) {
            let attachment = XCTAttachment(screenshot: app.screenshot())
            attachment.name = name
            attachment.lifetime = .keepAlways
            add(attachment)
        }
        func fixtureStatus() async throws -> [String: Any] {
            let (data, response) = try await URLSession.shared.data(
                from: fixture.appendingPathComponent("test/video-circle/status"))
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            return try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        }

        let baseline = try await fixtureStatus()
        let baselineIDs = Set(((baseline["posts"] as? [[String: Any]]) ?? [])
            .compactMap { $0["id"] as? String })
        let baselineObjects = baseline["objects"] as? Int ?? 0

        let author = launch(account: "sync-ui-test")
        let publish = author.buttons["ai-video-circle-publish-circle-sourced"]
        XCTAssertTrue(publish.waitForExistence(timeout: 40))
        XCTAssertFalse(author.buttons["ai-video-circle-publish-circle-legacy"].exists)
        capture(author, "circle-author-sourced-and-legacy-cards")
        publish.tap()
        let submit = author.buttons["video-circle-submit"]
        XCTAssertTrue(submit.waitForExistence(timeout: 10))
        XCTAssertTrue(author.staticTexts["AI 生成"].exists)
        capture(author, "circle-publication-confirmation")
        submit.tap()
        let mine = author.buttons["video-circle-mine-tab"]
        XCTAssertTrue(mine.waitForExistence(timeout: 180))
        mine.tap()
        XCTAssertTrue(author.staticTexts["待审核"].waitForExistence(timeout: 15))
        capture(author, "circle-author-pending")
        let pendingStatus = try await fixtureStatus()
        let pendingPosts = try XCTUnwrap(pendingStatus["posts"] as? [[String: Any]])
        let createdPost = try XCTUnwrap(pendingPosts.first {
            guard let id = $0["id"] as? String else { return false }
            return !baselineIDs.contains(id)
        })
        XCTAssertEqual(createdPost["status"] as? String, "pending")
        XCTAssertEqual(pendingStatus["objects"] as? Int, baselineObjects + 1)
        let postID = try XCTUnwrap(createdPost["id"] as? String)
        author.terminate()

        // A second logged-in account must not see a pending video.
        let viewer = launch(account: "sync-ui-viewer")
        let circleEntry = viewer.buttons["ai-video-circle-entry"]
        XCTAssertTrue(circleEntry.waitForExistence(timeout: 35))
        circleEntry.tap()
        XCTAssertTrue(viewer.staticTexts["还没有公开视频"].waitForExistence(timeout: 12))
        capture(viewer, "circle-viewer-pending-is-private")
        viewer.terminate()

        let approvalURL = fixture.appendingPathComponent("test/video-circle/approve")
        var approval = URLComponents(url: approvalURL, resolvingAgainstBaseURL: false)!
        approval.queryItems = [URLQueryItem(name: "post_id", value: postID)]
        let (_, approvalResponse) = try await URLSession.shared.data(from: try XCTUnwrap(approval.url))
        XCTAssertEqual((approvalResponse as? HTTPURLResponse)?.statusCode, 200)

        let approvedViewer = launch(account: "sync-ui-viewer")
        XCTAssertTrue(approvedViewer.buttons["ai-video-circle-entry"].waitForExistence(timeout: 35))
        approvedViewer.buttons["ai-video-circle-entry"].tap()
        let play = approvedViewer.buttons["video-circle-play-\(postID)"]
        XCTAssertTrue(play.waitForExistence(timeout: 20))
        capture(approvedViewer, "circle-viewer-approved-feed")
        play.tap()
        let closePlayer = approvedViewer.buttons["ffplay-close"]
        XCTAssertTrue(closePlayer.waitForExistence(timeout: 120))
        capture(approvedViewer, "circle-viewer-ffplay")
        closePlayer.tap()
        approvedViewer.terminate()

        // Exercise the same approved post from the normal, logged-in App shell.
        let normalViewer = launch(account: "sync-ui-viewer", normalApp: true)
        let creationCenter = normalViewer.buttons["创作中心"]
        XCTAssertTrue(creationCenter.waitForExistence(timeout: 35))
        normalViewer.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        let normalCircle = normalViewer.buttons["ai-video-circle-entry"]
        XCTAssertTrue(normalCircle.waitForExistence(timeout: 35))
        capture(normalViewer, "circle-normal-app-entry")
        normalViewer.coordinate(withNormalizedOffset: CGVector(dx: 0.82, dy: 0.10)).tap()
        let normalPlay = normalViewer.buttons["video-circle-play-\(postID)"]
        XCTAssertTrue(normalPlay.waitForExistence(timeout: 20))
        capture(normalViewer, "circle-normal-app-feed")
        normalPlay.tap()
        let normalClosePlayer = normalViewer.buttons["ffplay-close"]
        XCTAssertTrue(normalClosePlayer.waitForExistence(timeout: 120))
        capture(normalViewer, "circle-normal-app-playing")
        normalClosePlayer.tap()
        normalViewer.buttons["video-circle-close"].tap()
        XCTAssertTrue(normalViewer.buttons["ai-video-circle-entry"].waitForExistence(timeout: 10))
        normalViewer.coordinate(withNormalizedOffset: CGVector(dx: 0.82, dy: 0.10)).tap()
        XCTAssertTrue(normalViewer.buttons["video-circle-play-\(postID)"].waitForExistence(timeout: 15))
        normalViewer.buttons["video-circle-close"].tap()
        XCTAssertTrue(normalViewer.buttons["ai-video-circle-entry"].waitForExistence(timeout: 10))
        capture(normalViewer, "circle-normal-app-returned")
        normalViewer.terminate()

        let returningAuthor = launch(account: "sync-ui-test")
        XCTAssertTrue(returningAuthor.buttons["ai-video-circle-entry"].waitForExistence(timeout: 35))
        returningAuthor.buttons["ai-video-circle-entry"].tap()
        returningAuthor.buttons["video-circle-mine-tab"].tap()
        XCTAssertTrue(returningAuthor.staticTexts["已公开"].waitForExistence(timeout: 15))
        returningAuthor.buttons["管理作品"].tap()
        returningAuthor.buttons["撤回作品"].tap()
        returningAuthor.buttons["撤回作品"].tap()
        XCTAssertTrue(returningAuthor.staticTexts["已撤回"].waitForExistence(timeout: 20))
        XCTAssertFalse(returningAuthor.staticTexts["null"].exists)
        capture(returningAuthor, "circle-author-withdrawn")
        let withdrawnStatus = try await fixtureStatus()
        let withdrawnPosts = try XCTUnwrap(withdrawnStatus["posts"] as? [[String: Any]])
        XCTAssertEqual(withdrawnPosts.first { $0["id"] as? String == postID }?["status"] as? String,
                       "withdrawn")
        XCTAssertEqual(withdrawnStatus["objects"] as? Int, baselineObjects)
        returningAuthor.terminate()
        #else
        throw XCTSkip("视频圈双账号 UI 测试只运行于隔离模拟器")
        #endif
    }

    @MainActor func testIMCurlAttachmentDownloadLocalTLS() async throws {
        #if targetEnvironment(simulator)
        let certificateURL = try XCTUnwrap(URL(string: "http://127.0.0.1:18441/cert"))
        let (certificate, _) = try await URLSession.shared.data(from: certificateURL)
        XCTAssertFalse(certificate.isEmpty)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-curl-download-ui-test"]
        app.launchEnvironment["MAICHAT_MEDIA_TEST_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        let passed = app.staticTexts["im-media-all-ok"].waitForExistence(timeout: 45)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "ios-shared-curl-image-file-account-cancel-\(passed ? "passed" : "failed")"
        capture.lifetime = .keepAlways
        add(capture)
        XCTAssertTrue(passed, "iOS shared-curl transfer failed: \(app.staticTexts["im-media-result"].label)")
        #else
        throw XCTSkip("Local TLS attachment fixture runs in the iOS simulator")
        #endif
    }

    @MainActor func testRealDeviceDeepSeekReasoningEfforts() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("此用例只在已登录的真机上调用真实 DeepSeek")
        #else
        guard ProcessInfo.processInfo.environment["MAICHAT_REAL_DEEPSEEK_EFFORT_TEST"] == "1" else {
            throw XCTSkip("真实模型调用需显式启用")
        }
        executionTimeAllowance = 600
        let app = XCUIApplication()
        app.launch()
        guard app.buttons["创作中心"].waitForExistence(timeout: 30) else {
            let capture = XCTAttachment(screenshot: app.screenshot())
            capture.name = "real-deepseek-login-required"
            capture.lifetime = .keepAlways
            add(capture)
            XCTFail("真机尚未登录 MaiChat")
            return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        app.buttons["对话列表"].tap()
        let create = app.buttons["ai-session-drawer"]
        XCTAssertTrue(create.waitForExistence(timeout: 10))
        create.tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 15))

        for (title, marker) in [("简单", "LOWOK"), ("标准", "HIGHOK"), ("深度", "MAXOK")] {
            app.buttons["更多"].tap()
            let effort = app.buttons["思考强度"]
            XCTAssertTrue(effort.waitForExistence(timeout: 5))
            effort.tap()
            app.buttons[title].tap()
            let saved = XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "value == %@", title), object: effort)
            XCTAssertEqual(XCTWaiter.wait(for: [saved], timeout: 10), .completed)

            // The first tap outside the actions menu dismisses its full-screen backdrop.
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.7)).tap()
            composer.tap()
            composer.typeText("请只回复这个字符串：\(marker)")
            assertComposerShowsOnlyPlus(app)
            composer.typeText("\n")
            let answer = app.staticTexts[marker]
            let responded = answer.waitForExistence(timeout: 150)
            let capture = XCTAttachment(screenshot: app.screenshot())
            capture.name = "real-deepseek-\(title)-\(responded ? "success" : "failure")"
            capture.lifetime = .keepAlways
            add(capture)
            XCTAssertTrue(responded, "真实 DeepSeek 未返回预期的 \(marker)；请查看截图中的错误")
        }
        #endif
    }

    @MainActor func testConnectedDeviceShowsProductionSessionDirectory() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("此用例只验收已连接 iPhone 的正式账号路径")
        #else
        let app = XCUIApplication()
        app.launch()
        let launch = XCTAttachment(screenshot: app.screenshot())
        launch.name = "production-iphone-launch"
        launch.lifetime = .keepAlways
        add(launch)
        guard app.buttons["创作中心"].waitForExistence(timeout: 30) else {
            XCTFail("iPhone 尚未进入登录后的 MaiChat 主页面")
            return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        // A single flick stays within the first twenty rows. Repeated quick
        // flicks reach the page boundary while previous momentum is active.
        for _ in 0..<6 {
            start.press(forDuration: 0.05, thenDragTo: end)
        }
        XCTAssertTrue(app.staticTexts["对话"].waitForExistence(timeout: 5))
        let catalog = XCTAttachment(screenshot: app.screenshot())
        catalog.name = "production-iphone-session-directory"
        catalog.lifetime = .keepAlways
        add(catalog)
        XCTAssertTrue(app.buttons["ai-session-device-local"].exists)
        let drawer = app.scrollViews["ai-session-drawer"]
        let macGroup = app.buttons.matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "ai-session-device-mac:"
        )).firstMatch
        for _ in 0..<8 where !macGroup.isHittable { drawer.swipeUp() }
        XCTAssertTrue(macGroup.waitForExistence(timeout: 10))
        let grouped = XCTAttachment(screenshot: app.screenshot())
        grouped.name = "production-iphone-device-groups"
        grouped.lifetime = .keepAlways
        add(grouped)
        #endif
    }

    @MainActor func testRemoteInputsPipelineWhileOwnerBusyAndReceiptHeld() async throws {
        try await verifyRemoteInputPipeline(maiim: false)
    }

    @MainActor func testMaiIMInputsPipelineWhileOwnerBusyAndReceiptHeld() async throws {
        try await verifyRemoteInputPipeline(maiim: true)
    }

    @MainActor func testNotificationSelectsTheExactRemoteRoomOnColdLaunch() async throws {
        continueAfterFailure = false
        let base = "http://127.0.0.1:18190/test/"
        guard let probe = try? await URLSession.shared.data(from: URL(string: base + "status")!),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else { throw XCTSkip("需要本地同步测试服务") }
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: base + "cert")!)
        let (key, _) = try await URLSession.shared.data(from: URL(string: base + "mac-notification-target")!)
        XCTAssertEqual(key.count, 64)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_TEST_SESSION_ROUTE"] = String(decoding: key, as: UTF8.self)
        app.launchArguments = ["-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        if app.buttons["稍后"].waitForExistence(timeout: 3) { app.buttons["稍后"].tap() }
        // No tap on Creator, the drawer or the desired room. Only this
        // room receives the unique live message over the actual socket.
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 30))
        let (data, _) = try await URLSession.shared.data(from: URL(string: base + "mac-reconnect-step")!)
        let marker = String(decoding: data, as: UTF8.self)
        XCTAssertNotNil(UUID(uuidString: marker))
        let matched = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", marker))
        XCTAssertTrue(matched.firstMatch.waitForExistence(timeout: 15))
        XCTAssertEqual(matched.count, 1)
    }

    @MainActor func testSessionUnreadAfterTabSwitch() async throws {
        continueAfterFailure = false
        let base = "http://127.0.0.1:18190"
        guard let probe = try? await URLSession.shared.data(from: URL(string: base + "/test/status")!),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else { throw XCTSkip("需要本地同步测试服务") }
        _ = try await URLSession.shared.data(from: URL(string: base + "/test/mac-input-control?maiim=1&hold=0&busy=0")!)
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: base + "/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        guard app.buttons["创作中心"].waitForExistence(timeout: 30) else { XCTFail("测试账号未进入主界面"); return }
        defer { app.terminate() }
        // 仅专用模拟器允许通知。默认运行不改变系统权限。
        #if targetEnvironment(simulator)
        let checkIcon = ProcessInfo.processInfo.environment["MAICHAT_TEST_SPRINGBOARD_BADGE"] == "1"
        #else
        let checkIcon = false
        #endif
        if checkIcon {
            if app.buttons["开启通知"].waitForExistence(timeout: 5) {
                app.buttons["开启通知"].tap()
                let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
                let allow = springboard.alerts.buttons.matching(NSPredicate(
                    format: "label IN %@", ["Allow", "允许"])).firstMatch
                XCTAssertTrue(allow.waitForExistence(timeout: 6))
                allow.tap()
            }
        } else if app.buttons["稍后"].waitForExistence(timeout: 3) {
            app.buttons["稍后"].tap()
        }
        let loaded = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            !app.staticTexts["正在加载"].exists && app.buttons["创作中心"].isHittable
        }, object: nil)
        guard await XCTWaiter.fulfillment(of: [loaded], timeout: 20) == .completed else {
            XCTFail("主界面仍被加载遮罩覆盖"); return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
        guard app.buttons["对话列表"].waitForExistence(timeout: 20) else {
            XCTFail("未进入创作中心"); return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5)))
        let remote = app.buttons["ai-remote-conversation-mac:localmacfixture:ses_mock_mac"]
        guard remote.waitForExistence(timeout: 30) else { XCTFail("测试 Mac 会话未同步"); return }
        remote.tap()
        let composer = app.textViews["ai-composer"]
        guard composer.waitForExistence(timeout: 20) else { XCTFail("未找到远端输入框"); return }
        app.buttons["消息"].tap()
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 10))
        try await Task.sleep(for: .milliseconds(500))
        let (payload, response) = try await URLSession.shared.data(from: URL(string: base + "/test/mac-reconnect-step")!)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
        let marker = String(decoding: payload, as: UTF8.self)
        XCTAssertNotNil(UUID(uuidString: marker))
        let unread = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value CONTAINS '1 条未读'"), object: tab)
        let result = await XCTWaiter.fulfillment(of: [unread], timeout: 10)
        XCTAssertEqual(result, .completed)
        let badge = XCTAttachment(screenshot: app.screenshot())
        badge.name = "session-unread"
        badge.lifetime = .keepAlways
        add(badge)
        if checkIcon { try await verifyHomeScreenBadge(app, unread: true) }
        tab.tap()
        let reply = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", marker)).firstMatch
        XCTAssertTrue(reply.waitForExistence(timeout: 10))
        XCTAssertFalse((tab.value as? String ?? "").contains("未读"))
        if checkIcon { try await verifyHomeScreenBadge(app, unread: false) }
    }

    @MainActor private func verifyHomeScreenBadge(_ app: XCUIApplication, unread: Bool) async throws {
        XCUIDevice.shared.press(.home)
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        let icon = springboard.icons.matching(NSPredicate(format: "label IN %@", ["麦作", "MaiChat"])).firstMatch
        if !icon.waitForExistence(timeout: 2) { springboard.swipeLeft() }
        XCTAssertTrue(icon.waitForExistence(timeout: 5))
        let updated = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            let digits = (icon.value as? String ?? "").filter(\.isNumber)
            return unread ? digits == "1" : digits.isEmpty
        }, object: nil)
        let result = await XCTWaiter.fulfillment(of: [updated], timeout: 8)
        let proof = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        proof.name = unread ? "session-badge-before-read" : "session-badge-after-read"
        proof.lifetime = .keepAlways
        add(proof)
        XCTAssertEqual(result, .completed, "Icon badge \(icon.value as? String ?? "empty")")
        // 直接点击桌面图标并等待前台布局。激活动画期间标签存在但不一定能点击。
        icon.tap()
        XCTAssertTrue(app.wait(for: .runningForeground, timeout: 6))
        let visible = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            app.buttons["创作中心"].isHittable
        }, object: nil)
        let ready = await XCTWaiter.fulfillment(of: [visible], timeout: 8)
        XCTAssertEqual(ready, .completed)
    }

    @MainActor private func verifyRemoteInputPipeline(maiim: Bool) async throws {
        let base = "http://127.0.0.1:18190"
        guard let probe = try? await URLSession.shared.data(from: URL(string: base + "/test/status")!),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else { throw XCTSkip("需要本地同步测试服务") }
        _ = try await URLSession.shared.data(from: URL(string: base + "/test/mac-input-control?maiim=\(maiim ? 1 : 0)&hold=1&busy=1")!)
        let (certificate, _) = try await URLSession.shared.data(from: URL(string: base + "/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        guard app.buttons["创作中心"].waitForExistence(timeout: 30) else { XCTFail("测试账号未进入主界面"); return }
        // An empty simulator shows the optional notification primer on first launch.
        if app.buttons["稍后"].waitForExistence(timeout: 3) { app.buttons["稍后"].tap() }
        let loaded = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            !app.staticTexts["正在加载"].exists && app.buttons["创作中心"].isHittable
        }, object: nil)
        guard await XCTWaiter.fulfillment(of: [loaded], timeout: 20) == .completed else {
            XCTFail("主界面仍被加载遮罩覆盖"); return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
        guard app.buttons["对话列表"].waitForExistence(timeout: 20) else {
            XCTFail("未进入创作中心"); return
        }
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5)))
        let remote = app.buttons["ai-remote-conversation-mac:localmacfixture:ses_mock_mac"]
        guard remote.waitForExistence(timeout: 30) else { XCTFail("测试 Mac 会话未同步"); return }
        remote.tap()
        let composer = app.textViews["ai-composer"]
        guard composer.waitForExistence(timeout: 20) else { XCTFail("未找到远端输入框"); return }
        // The fixture announces busy before sending an input. There must
        // be no standalone activity row preceding the first visible prompt.
        if maiim {
            XCTAssertFalse(app.descendants(matching: .any)["ai-execution-progress"].exists)
        }
        let texts = ["queue-pipeline-A", "queue-pipeline-B", "queue-pipeline-A"]
        for text in texts { composer.tap(); composer.typeText(text + "\n") }
        var received: [[String: Any]] = []
        for _ in 0..<40 {
            let (data, _) = try await URLSession.shared.data(from: URL(string: base + "/test/status")!)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            received = (status["receivedInputs"] as? [[String: Any]] ?? [])
                .filter { ($0["text"] as? String)?.hasPrefix("queue-pipeline-") == true }
            if received.count >= 3 { break }
            try await Task.sleep(for: .milliseconds(250))
        }
        XCTAssertTrue(received.allSatisfy { $0["kind"] as? String == (maiim ? "session.input" : "command") })
        XCTAssertEqual(received.map { $0["text"] as? String }, texts)
        XCTAssertEqual(Set(received.compactMap { $0["request_id"] as? String }).count, 3)
        XCTAssertTrue(received.allSatisfy { $0["has_turn_id"] as? Bool == false })
        let before = XCTAttachment(screenshot: app.screenshot()); before.name = "remote-three-inputs-before-owner-receipts"
        before.lifetime = .keepAlways; add(before)
        _ = try await URLSession.shared.data(from: URL(string: base + "/test/mac-input-control?maiim=\(maiim ? 1 : 0)&hold=0&busy=0")!)
        try await Task.sleep(for: .seconds(2))
        if maiim {
            let (data, _) = try await URLSession.shared.data(from: URL(string: base + "/test/status")!)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            let envelopes = try XCTUnwrap(status["envelopes"] as? [[String: Any]])
            let receipts = envelopes.filter { $0["kind"] as? String == "session.receipt" }
            // The seven-day mailbox can seed a new login. It must not reopen
            // an owner page or add duplicate bubbles to the local timeline.
            XCTAssertEqual(status["pages"] as? Int, 0)
            let restored = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "这条历史来自本机假 Mac"))
            XCTAssertEqual(restored.count, 1)
            XCTAssertGreaterThanOrEqual(status["deltas"] as? Int ?? 0, 1)
            XCTAssertEqual(receipts.count, 3)
            XCTAssertTrue(receipts.allSatisfy { $0["acked_at"] as? Int64 != nil })
        }
        let after = XCTAttachment(screenshot: app.screenshot()); after.name = "remote-three-inputs-owner-confirmed"
        after.lifetime = .keepAlways; add(after)
        XCTAssertFalse(app.staticTexts["所属设备需更新后才能接收补充"].exists)
        if maiim {
            // Relaunch the actual app. The fixture has no history endpoint
            // for this room and never rebroadcasts previously delivered rows.
            app.terminate()
            app.launch()
            guard app.buttons["创作中心"].waitForExistence(timeout: 20) else { XCTFail("重启后未登录"); return }
            if app.buttons["稍后"].waitForExistence(timeout: 2) { app.buttons["稍后"].tap() }
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
            guard app.buttons["对话列表"].waitForExistence(timeout: 20) else { XCTFail("重启后未进入创作中心"); return }
            app.buttons["对话列表"].tap()
            guard remote.waitForExistence(timeout: 20) else { XCTFail("重启后目录未就绪"); return }
            remote.tap()
            let saved = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "queue-pipeline-B")).firstMatch
            XCTAssertTrue(saved.waitForExistence(timeout: 10))
            let (last, _) = try await URLSession.shared.data(from: URL(string: base + "/test/status")!)
            let report = try XCTUnwrap(JSONSerialization.jsonObject(with: last) as? [String: Any])
            XCTAssertEqual(report["pages"] as? Int, 0)
            XCTAssertEqual(report["deltas"] as? Int, 3)
        }
    }

    @MainActor func testNormalAppReadsAndControlsLocalFakeMacSession() async throws {
        let fixture = URL(string: "http://127.0.0.1:18190/v1/session-sync/sessions")!
        let probe = try? await URLSession.shared.data(from: fixture)
        guard (probe?.1 as? HTTPURLResponse)?.statusCode == 401 else {
            throw XCTSkip("需要本机无付费 Session 同步服务")
        }
        let certificateURL = URL(string: "http://127.0.0.1:18190/test/cert")!
        let (certificate, certificateResponse) = try await URLSession.shared.data(from: certificateURL)
        XCTAssertEqual((certificateResponse as? HTTPURLResponse)?.statusCode, 200)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launch()
        let creationCenter = app.buttons["创作中心"]
        guard creationCenter.waitForExistence(timeout: 30) else {
            XCTFail("测试账号未进入 MaiChat 主页面")
            return
        }
        // iOS 26 的底栏图标偶尔给出 {-1,-1} 的辅助功能命中点；点真实底栏位置。
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
        let conversations = app.buttons["对话列表"]
        guard conversations.waitForExistence(timeout: 20) else {
            XCTFail("未打开创作中心")
            return
        }
        let swipeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let swipeEnd = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        swipeStart.press(forDuration: 0.05, thenDragTo: swipeEnd)
        XCTAssertTrue(app.staticTexts["对话"].waitForExistence(timeout: 5))
        let remote = app.buttons["ai-remote-conversation-mac:localmacfixture:ses_mock_mac"]
        let remoteDevice = app.buttons["ai-session-device-mac:localmacfixture"]
        XCTAssertTrue(remoteDevice.waitForExistence(timeout: 30))
        XCTAssertTrue(remoteDevice.label.contains("测试 Mac"))
        XCTAssertTrue(remoteDevice.label.contains("在线"))
        guard remote.waitForExistence(timeout: 30) else {
            XCTFail("本机假 Mac 会话未出现在列表")
            return
        }
        XCTAssertTrue(app.buttons["ai-session-device-local"].exists)
        let grouped = XCTAttachment(screenshot: app.screenshot())
        grouped.name = "normal-app-device-grouped-drawer"
        grouped.lifetime = .keepAlways
        add(grouped)
        remoteDevice.tap()
        XCTAssertFalse(remote.waitForExistence(timeout: 1))
        remoteDevice.tap()
        XCTAssertTrue(remote.waitForExistence(timeout: 5))
        remote.tap()
        let loading = XCTAttachment(screenshot: app.screenshot())
        loading.name = "normal-app-remote-mac-opening"
        loading.lifetime = .keepAlways
        add(loading)
        let history = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "这条历史来自本机假 Mac Session")
        ).firstMatch
        guard history.waitForExistence(timeout: 30) else {
            XCTFail("所属设备历史未返回")
            return
        }
        let opened = XCTAttachment(screenshot: app.screenshot())
        opened.name = "normal-app-remote-mac-history"
        opened.lifetime = .keepAlways
        add(opened)

        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 10))
        composer.tap()
        composer.typeText("从 iPhone 请求本机假 Mac")
        assertComposerShowsOnlyPlus(app)
        composer.typeText("\n")
        let echoed = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "从 iPhone 请求本机假 Mac")
        ).firstMatch
        XCTAssertTrue(echoed.waitForExistence(timeout: 1), "发送端应先显示自己的消息")

        composer.tap()
        composer.typeText("请拒绝此操作")
        assertComposerShowsOnlyPlus(app)
        composer.typeText("\n")
        XCTAssertTrue(app.staticTexts["所属设备拒绝了操作"].waitForExistence(timeout: 30))
        XCTAssertEqual(composer.value as? String, "请拒绝此操作")
        let rejected = XCTAttachment(screenshot: app.screenshot())
        rejected.name = "normal-app-remote-rejection-restores-draft"
        rejected.lifetime = .keepAlways
        add(rejected)
    }

    @MainActor func testRemoteHistoryReannouncesPhoneAfterSocketReconnect() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        let swipeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let swipeEnd = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        swipeStart.press(forDuration: 0.05, thenDragTo: swipeEnd)
        let drawer = app.scrollViews["ai-session-drawer"]
        let remote = app.buttons["ai-remote-conversation-mac:localmacfixture:ses_mock_mac"]
        for _ in 0..<8 where !remote.isHittable { drawer.swipeUp() }
        XCTAssertTrue(remote.waitForExistence(timeout: 30))

        func fixtureStatus() async throws -> [String: Any] {
            let (data, response) = try await URLSession.shared.data(from: statusURL)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            return try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        }
        // Live room history belongs to the viewer. First receive an owned
        // step here, then check both retained history and a new live update.
        func sendStep() async throws -> String {
            let (data, response) = try await URLSession.shared.data(from:
                URL(string: "http://127.0.0.1:18190/test/mac-reconnect-step")!)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            let marker = try XCTUnwrap(String(data: data, encoding: .utf8))
            XCTAssertNotNil(UUID(uuidString: marker))
            return marker
        }
        func verifyStep(_ marker: String) {
            let rows = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", marker))
            XCTAssertTrue(rows.firstMatch.waitForExistence(timeout: 12))
            XCTAssertEqual(rows.count, 1)
        }
        remote.tap()
        XCTAssertTrue(app.textViews["ai-composer"].waitForExistence(timeout: 15))
        let first = try await sendStep()
        verifyStep(first)
        app.buttons["对话列表"].tap()
        XCTAssertTrue(remote.waitForExistence(timeout: 10))

        var before = try await fixtureStatus()
        let freshDeadline = Date().addingTimeInterval(20)
        while Date() < freshDeadline &&
            Date().timeIntervalSince1970 * 1_000 -
                Double(before["phonePresenceMs"] as? Int64 ?? 0) > 2_000 {
            try await Task.sleep(for: .milliseconds(200))
            before = try await fixtureStatus()
        }
        let initialSocket = try XCTUnwrap(before["phoneSocketGeneration"] as? Int)
        XCTAssertGreaterThan(initialSocket, 0)
        let disconnectURL = URL(string:
            "http://127.0.0.1:18190/test/disconnect-phone-socket")!
        let (_, disconnected) = try await URLSession.shared.data(from: disconnectURL)
        XCTAssertEqual((disconnected as? HTTPURLResponse)?.statusCode, 200)
        let reconnectDeadline = Date().addingTimeInterval(10)
        var after = try await fixtureStatus()
        while Date() < reconnectDeadline &&
            (after["phoneSocketGeneration"] as? Int ?? 0) <= initialSocket {
            try await Task.sleep(for: .milliseconds(200))
            after = try await fixtureStatus()
        }
        XCTAssertGreaterThan(after["phoneSocketGeneration"] as? Int ?? 0, initialSocket)

        remote.tap()
        verifyStep(first)
        verifyStep(try await sendStep())
        XCTAssertFalse(app.staticTexts["Device presence is required"].exists)
        let recovered = XCTAttachment(screenshot: app.screenshot())
        recovered.name = "remote-history-after-phone-websocket-reconnect"
        recovered.lifetime = .keepAlways
        add(recovered)
    }

    @MainActor func testDesktopCodexSessionAcrossDevices() async throws {
        continueAfterFailure = false
        guard let reply = try? await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18190/test/desktop-owner")!),
              (reply.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("Requires the paired native desktop fixture")
        }
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.93)).tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        let swipeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let swipeEnd = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        swipeStart.press(forDuration: 0.05, thenDragTo: swipeEnd)
        let drawer = app.scrollViews["ai-session-drawer"]
        let create = app.buttons["ai-remote-create-mac:localmacfixture"]
        for _ in 0..<8 where !create.isHittable { drawer.swipeUp() }
        XCTAssertTrue(create.waitForExistence(timeout: 30),
                      "在线 Mac 的 MaiChat Agent 分组应提供远端新建入口")
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "remote-session-create-entry"
        before.lifetime = .keepAlways
        add(before)
        create.tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 15))
        composer.tap()
        composer.typeText("perform the owned tool\n")
        let approve = app.buttons["允许一次"]
        XCTAssertTrue(approve.waitForExistence(timeout: 25))
        app.buttons["更多"].firstMatch.tap()
        let stop = app.buttons["ai-stop-remote-turn"]
        XCTAssertTrue(stop.waitForExistence(timeout: 5))
        let menu = XCTAttachment(screenshot: app.screenshot())
        menu.name = "remote-codex-approval-menu"
        menu.lifetime = .keepAlways
        add(menu)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.08, dy: 0.44)).tap()
        approve.tap()
        let answer = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "owned-host-finished")).firstMatch
        XCTAssertTrue(answer.waitForExistence(timeout: 20))
        let result = XCTAttachment(screenshot: app.screenshot())
        result.name = "remote-codex-answer"
        result.lifetime = .keepAlways
        add(result)

        // A second protected call lets us exercise Stop without granting it.
        XCTAssertTrue(approve.waitForNonExistence(timeout: 5))
        composer.tap()
        composer.typeText("second owned request\n")
        XCTAssertTrue(approve.waitForExistence(timeout: 15))
        app.buttons["更多"].firstMatch.tap()
        XCTAssertTrue(stop.waitForExistence(timeout: 5))
        stop.tap()
        XCTAssertTrue(approve.waitForNonExistence(timeout: 10))
        // The approval disappearing alone also passed when the Mac reported
        // the interrupted tool as a failure. Verify both turns independently.
        let stopped = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "内置工具调用 1 次 · 已取消")).firstMatch
        XCTAssertTrue(stopped.waitForExistence(timeout: 10))
        XCTAssertTrue(app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "内置工具调用 1 次 · 已完成")).firstMatch.exists)
        XCTAssertTrue(answer.exists)
        app.buttons["对话列表"].tap()
        let menuButton = app.buttons.matching(NSPredicate(format:
            "identifier BEGINSWITH %@", "ai-remote-delete-mac:localmacfixture:")).firstMatch
        XCTAssertTrue(menuButton.waitForExistence(timeout: 10))
        menuButton.tap()
        app.buttons["重命名对话"].tap()
        let edit = app.alerts.firstMatch.textFields.firstMatch
        XCTAssertTrue(edit.waitForExistence(timeout: 5))
        edit.tap()
        edit.typeText(" edited")
        app.alerts.buttons["保存"].tap()
        let renamed = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "edited")).firstMatch
        XCTAssertTrue(renamed.waitForExistence(timeout: 10))
        menuButton.tap()
        app.buttons["更换工作目录"].tap()
        XCTAssertTrue(edit.waitForExistence(timeout: 5))
        edit.tap()
        // The simulator and paired owner run on this same Mac. Use an
        // existing disposable path, never an actual user's project.
        edit.typeText("/private/tmp")
        app.alerts.buttons["保存"].tap()
        XCTAssertTrue(app.alerts.firstMatch.waitForNonExistence(timeout: 5))
        let drawerProof = XCTAttachment(screenshot: app.screenshot())
        drawerProof.name = "remote-codex-renamed"
        drawerProof.lifetime = .keepAlways
        add(drawerProof)
        menuButton.tap()
        app.buttons["删除对话"].tap()
        app.alerts.buttons["删除"].tap()
        XCTAssertTrue(menuButton.waitForNonExistence(timeout: 12))
    }

    @MainActor private func launchFakeMacDrawer() async throws -> XCUIApplication {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchArguments = ["-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        XCTAssertTrue(app.buttons["创作中心"].wait(for: \.isHittable, toEqual: true, timeout: 15))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        app.buttons["对话列表"].tap()
        return app
    }

    @MainActor func testConnectorSlashCommandsOnFakeMac() async throws {
        continueAfterFailure = false
        let app = try await launchFakeMacDrawer()
        defer { app.terminate() }
        let plus = app.buttons["ai-remote-connector-create-mac:localmacfixture"]
        XCTAssertTrue(plus.waitForExistence(timeout: 10))
        plus.tap()
        app.buttons["ai-connector-submit"].tap()
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        editor.tap()
        editor.typeText("/sta")
        let status = app.buttons["slash-command-status"]
        XCTAssertTrue(status.waitForExistence(timeout: 4))
        status.tap()
        XCTAssertEqual(editor.value as? String, "/status")
        editor.typeText("\n")
        let report = app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "owned-connector-status")).firstMatch
        XCTAssertTrue(report.waitForExistence(timeout: 12))
        XCTAssertFalse(app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "wrong-request")).firstMatch.exists)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "connector-status"; shot.lifetime = .keepAlways; add(shot)
        editor.tap()
        editor.typeText("/goal status\n")
        XCTAssertTrue(app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "owned-goal")).firstMatch.waitForExistence(timeout: 10))
        editor.tap()
        editor.typeText("/clear\n")
        XCTAssertTrue(app.buttons["取消"].waitForExistence(timeout: 4))
        app.buttons["取消"].tap()
        XCTAssertEqual(editor.value as? String, "/clear")
        editor.tap()
        editor.typeText("\n")
        app.alerts.buttons["确认"].tap()
        XCTAssertTrue(app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "owned-cleared")).firstMatch.waitForExistence(timeout: 8))
        XCTAssertFalse(report.exists)
        editor.tap()
        editor.typeText("/help\n")
        XCTAssertTrue(app.descendants(matching: .any).matching(NSPredicate(format: "label CONTAINS %@", "命令帮助")).firstMatch.waitForExistence(timeout: 6))
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18190/test/status")!)
        let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertEqual((state["invocations"] as? [String])?.filter { $0 == "connector_command" }.count, 3)
        XCTAssertEqual(state["connectorCommands"] as? [String], ["status", "goal status", "clear"])
        XCTAssertEqual((state["receivedInputs"] as? [Any])?.count, 0)
    }

    @MainActor func testConnectorWorkspaceOnFakeMac() async throws {
        continueAfterFailure = false
        let app = try await launchFakeMacDrawer()
        defer { app.terminate() }
        let plus = app.buttons["ai-remote-connector-create-mac:localmacfixture"]
        let submit = app.buttons["ai-connector-submit"]
        let directory = app.textFields["ai-connector-path"]
        let ready = NSPredicate(format: "enabled == YES AND hittable == YES")
        func waitForButton(_ button: XCUIElement) {
            let check = XCTNSPredicateExpectation(predicate: ready, object: button)
            XCTAssertEqual(XCTWaiter.wait(for: [check], timeout: 20), .completed)
        }
        // Test the first-session action, then the section plus. A missing
        // directory must not dismiss the sheet or switch to the default.
        waitForButton(plus)
        plus.tap()
        app.buttons["指定目录"].tap()
        directory.tap()
        directory.typeText("/work")
        submit.tap()
        XCTAssertTrue(app.staticTexts["请选择所属电脑上已有的工作目录"].waitForExistence(timeout: 10))
        XCTAssertEqual(directory.value as? String, "/work")
        directory.tap()
        directory.typeText("/project")
        submit.tap()
        let open = app.buttons["对话列表"]
        waitForButton(open)
        XCTAssertFalse(app.staticTexts["请选择所属电脑上已有的工作目录"].exists)
        XCTAssertFalse(app.descendants(matching: .any)["ai-connector-owner"].exists)
        open.tap()
        waitForButton(plus)
        plus.tap()
        XCTAssertTrue(app.buttons["默认目录"].isSelected)
        submit.tap()
        waitForButton(open)
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18190/test/status")!)
        let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        let folders = try XCTUnwrap(status["connectorWorkspaces"] as? [Any])
        XCTAssertEqual(folders.count, 2)
        XCTAssertEqual(folders.first as? String, "/work/project")
        XCTAssertTrue(folders.last is NSNull)
    }

    @MainActor func testRemoteSessionCanBeCreatedAndDeletedOnFakeMac() async throws {
        let app = try await launchFakeMacDrawer()
        defer { app.terminate() }
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        let drawer = app.scrollViews["ai-session-drawer"]
        let create = app.buttons["ai-remote-create-mac:localmacfixture"]
        for _ in 0..<8 where !create.isHittable { drawer.swipeUp() }
        XCTAssertTrue(create.waitForExistence(timeout: 30),
                      "在线 Mac 的 MaiChat Agent 分组应提供远端新建入口")
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "remote-session-create-entry"
        before.lifetime = .keepAlways
        add(before)
        create.tap()
        let createdID = "mac:localmacfixture:ses_remote_created_1"
        let remote = app.buttons["ai-remote-conversation-\(createdID)"]
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == YES AND hittable == YES"), object: app.buttons["对话列表"])
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 30), .completed)
        app.buttons["对话列表"].tap()
        XCTAssertTrue(remote.waitForExistence(timeout: 30),
                      "Mac 已创建的对话没有同步回 iPhone 目录")
        let remove = app.buttons["ai-remote-delete-\(createdID)"]
        XCTAssertTrue(remove.exists)
        remove.tap()
        app.buttons["删除对话"].tap()
        let alert = app.alerts["删除远端对话"]
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        let confirmation = XCTAttachment(screenshot: app.screenshot())
        confirmation.name = "remote-session-delete-confirmation"
        confirmation.lifetime = .keepAlways
        add(confirmation)
        alert.buttons["取消"].tap()
        XCTAssertTrue(remote.exists, "取消删除必须保留对话")
        remove.tap()
        app.buttons["删除对话"].tap()
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons["删除"].tap()
        let removed = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: remote)
        XCTAssertEqual(XCTWaiter.wait(for: [removed], timeout: 30), .completed)
        let (statusData, _) = try await URLSession.shared.data(from: statusURL)
        let status = try XCTUnwrap(JSONSerialization.jsonObject(with: statusData) as? [String: Any])
        let invoked = try XCTUnwrap(status["invocations"] as? [String])
        XCTAssertTrue(invoked.contains("session_create") && invoked.contains("session_delete"))
        XCTAssertFalse((status["macSessions"] as? [String] ?? [])
            .contains("ses_remote_created_1"))
    }

    @MainActor func testRemoteCreateToolOnMac() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        start.press(forDuration: 0.05, thenDragTo: end)
        XCTAssertTrue(app.buttons["ai-remote-create-mac:localmacfixture"]
            .waitForExistence(timeout: 30))
        app.scrollViews["ai-session-drawer"].swipeLeft()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 10))
        composer.tap()
        composer.typeText("remote-session-create-tool")
        composer.typeText("\n")
        let completed = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "REMOTE_CREATE_TOOL_DONE"))
        XCTAssertTrue(completed.firstMatch.waitForExistence(timeout: 30))
        let (data, _) = try await URLSession.shared.data(from: statusURL)
        let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        XCTAssertTrue((status["modelCalls"] as? [String] ?? [])
            .contains("remote_session_create"))
        let requests = status["modelRequests"] as? [[String: Any]] ?? []
        XCTAssertTrue(requests.contains(where: {
            ($0["toolOutputText"] as? String ?? "").contains("session_id")
        }), "Agent 工具未返回所属设备创建的 Session ID")
        XCTAssertTrue((status["macSessions"] as? [String] ?? [])
            .contains(where: { $0.hasPrefix("ses_remote_created_") }))
    }

    @MainActor func testMaiIMPhoneOwnerRejectsRemoteApproval() async throws {
        try await verifyOwnerControl("permission")
    }

    @MainActor func testMaiIMPhoneOwnerStopsBoundTurn() async throws {
        try await verifyOwnerControl("stop")
    }

    @MainActor private func verifyOwnerControl(_ action: String) async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20))
        composer.tap()
        composer.typeText("maiim-approval-fixture")
        composer.typeText("\n")
        let approve = app.buttons["允许一次"]
        guard approve.waitForExistence(timeout: 20) else { return XCTFail("未出现本机审批") }
        let request = UUID().uuidString
        let endpoint = URL(string: "http://127.0.0.1:18190/test/phone-control?action=\(action)&request=\(request)")!
        for _ in 0..<60 {
            var command = URLRequest(url: endpoint)
            command.httpMethod = "POST"
            let (bytes, _) = try await URLSession.shared.data(for: command)
            let receipt = try XCTUnwrap(JSONSerialization.jsonObject(with: bytes) as? [String: Any])
            if receipt["state"] as? String == "applied" {
                let result = try XCTUnwrap(receipt["result"] as? [String: Any])
                XCTAssertEqual(result["action"] as? String, action)
                XCTAssertEqual(receipt["request_id"] as? String, request)
                XCTAssertTrue(approve.waitForNonExistence(timeout: 5))
                let (status, _) = try await URLSession.shared.data(from: statusURL)
                let body = try XCTUnwrap(JSONSerialization.jsonObject(with: status) as? [String: Any])
                XCTAssertTrue((body["macSessions"] as? [String] ?? []).contains("ses_mock_mac"))
                return
            }
            try await Task.sleep(for: .milliseconds(250))
        }
        XCTFail("手机未确认 MaiIM 操作")
    }

    @MainActor func testRemoteDeleteToolRequiresApprovalOnIPhone() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20))
        composer.tap()
        composer.typeText("remote-session-delete-tool")
        composer.typeText("\n")
        let approve = app.buttons["允许一次"]
        XCTAssertTrue(approve.waitForExistence(timeout: 30),
                      "远端删除工具应要求本次批准")
        XCTAssertFalse(app.buttons["本会话允许"].exists,
                       "删除远端对话不得整会话放行")
        let (beforeData, _) = try await URLSession.shared.data(from: statusURL)
        let before = try XCTUnwrap(
            JSONSerialization.jsonObject(with: beforeData) as? [String: Any])
        XCTAssertTrue((before["macSessions"] as? [String] ?? [])
            .contains("ses_mock_mac"), "批准前不得删除所属设备的对话")
        approve.tap()
        XCTAssertTrue(app.staticTexts["REMOTE_DELETE_TOOL_DONE"]
            .waitForExistence(timeout: 30))
        let (afterData, _) = try await URLSession.shared.data(from: statusURL)
        let after = try XCTUnwrap(
            JSONSerialization.jsonObject(with: afterData) as? [String: Any])
        XCTAssertFalse((after["macSessions"] as? [String] ?? [])
            .contains("ses_mock_mac"))
        XCTAssertTrue((after["modelCalls"] as? [String] ?? [])
            .contains("remote_session_delete"))
        let requests = after["modelRequests"] as? [[String: Any]] ?? []
        XCTAssertTrue(requests.contains(where: {
            ($0["toolOutputText"] as? String ?? "").contains("session_id")
        }), "Agent 删除工具未返回所属设备的确认结果")
    }

    @MainActor func testRemoteWorkspaceToolOnMac() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20))
        composer.tap()
        composer.typeText("remote-session-workspace-tool")
        composer.typeText("\n")
        // The mobile tool contract does not require a per-call approval
        // here. Verify the actual typed invocation and its returned path.
        let completed = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "REMOTE_WORKSPACE_TOOL_DONE"))
        XCTAssertTrue(completed.firstMatch.waitForExistence(timeout: 30))
        let (afterData, _) = try await URLSession.shared.data(from: statusURL)
        let after = try XCTUnwrap(
            JSONSerialization.jsonObject(with: afterData) as? [String: Any])
        XCTAssertTrue((after["modelCalls"] as? [String] ?? [])
            .contains("remote_session_set_workspace"))
        XCTAssertEqual((after["invocations"] as? [String])?.filter { $0 == "session_set_workspace" }.count, 1)
        XCTAssertTrue((after["workspaceSwitches"] as? [[String: String]] ?? [])
            .contains { $0["session_id"] == "ses_mock_mac" &&
                $0["workspace_path"] == "/tmp" })
        let requests = after["modelRequests"] as? [[String: Any]] ?? []
        XCTAssertTrue(requests.contains(where: {
            ($0["toolOutputText"] as? String ?? "").contains("workspace_path")
        }), "Agent 工具未返回目标设备的 Workspace")
    }

    @MainActor func testRemoteMacPermissionCanBeApprovedOnIPhone() async throws {
        let base = "http://127.0.0.1:18190"
        let statusURL = URL(string: base + "/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: base + "/test/cert")!)
        let (_, setupResponse) = try await URLSession.shared.data(from:
            URL(string: base + "/test/mac-permission")!)
        XCTAssertEqual((setupResponse as? HTTPURLResponse)?.statusCode, 200)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        start.press(forDuration: 0.05, thenDragTo: end)
        let remote = app.buttons["ai-remote-conversation-mac:localmacfixture:ses_mock_mac"]
        XCTAssertTrue(remote.waitForExistence(timeout: 30))
        remote.tap()
        let approve = app.buttons["允许一次"]
        XCTAssertTrue(approve.waitForExistence(timeout: 30),
                      "Mac Agent 的审批应在远端 iPhone 会话中显示")
        XCTAssertFalse(app.buttons["本会话允许"].exists,
                       "删除远端 Session 只能逐次批准")
        approve.tap()
        // Wait for a committed and acknowledged outcome, not just mailbox acceptance.
        func controls(_ count: Int) async throws -> [[String: Any]] {
            for _ in 0..<40 {
                let (data, _) = try await URLSession.shared.data(from: statusURL)
                let state = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
                let results = state["controlReceipts"] as? [[String: Any]] ?? []
                let items = state["envelopes"] as? [[String: Any]] ?? []
                if results.count == count && items.filter({
                    $0["kind"] as? String == "session.receipt" && $0["acked_at"] as? Int64 != nil
                }).count >= count {
                    XCTAssertEqual(state["macPermissionDecisions"] as? [String], ["approved"])
                    XCTAssertTrue(results.allSatisfy { $0["state"] as? String == "applied" })
                    return results
                }
                try await Task.sleep(for: .milliseconds(250))
            }
            XCTFail("缺少 MaiIM 控制操作的宿主确认")
            return []
        }
        let approval = try await controls(1)
        XCTAssertEqual(approval.first?["target"] as? String, "permission_delete_remote_session")
        app.buttons["更多"].firstMatch.tap()
        let stop = app.buttons["ai-stop-remote-turn"]
        guard stop.waitForExistence(timeout: 5) else { return XCTFail("未显示当前远程任务停止入口") }
        stop.tap()
        let actions = try await controls(2)
        XCTAssertEqual(actions.compactMap { $0["action"] as? String }, ["permission","stop"])
        XCTAssertEqual(actions.last?["target"] as? String, "control_turn")
    }

    @MainActor func testLiveIPhoneCreatesAndDeletesMacSession() async throws {
        guard ProcessInfo.processInfo.environment["MAICHAT_LIVE_SESSION_LIFECYCLE_TEST"] == "1" else {
            throw XCTSkip("仅在用户授权真实双端验收时运行")
        }
        let app = XCUIApplication()
        app.launch()
        let creationCenter = app.buttons["创作中心"]
        guard creationCenter.waitForExistence(timeout: 30) else {
            let capture = XCTAttachment(screenshot: app.screenshot())
            capture.name = "live-session-lifecycle-login-required"
            capture.lifetime = .keepAlways
            add(capture)
            XCTFail("iPhone 必须已登录真实 MaiChat 账号")
            return
        }
        creationCenter.tap()
        let conversations = app.buttons["对话列表"]
        guard conversations.waitForExistence(timeout: 20) else {
            XCTFail("打开创作中心后未出现对话列表")
            return
        }
        let drawer = app.descendants(matching: .any)
            .matching(identifier: "ai-session-drawer").firstMatch
        if !drawer.exists { conversations.tap() }
        guard drawer.waitForExistence(timeout: 5) else {
            XCTFail("会话侧栏或抽屉未打开")
            return
        }
        let list = drawer.scrollViews.firstMatch
        guard list.waitForExistence(timeout: 5) else {
            XCTFail("会话列表未出现")
            return
        }
        let create = app.buttons.matching(NSPredicate(
            format: "identifier BEGINSWITH %@", "ai-remote-create-mac:"
        )).firstMatch
        for _ in 0..<12 {
            if create.isHittable { break }
            list.swipeUp()
        }
        guard create.isHittable, create.isEnabled else {
            XCTFail("在线 Mac 的新建对话入口未出现在会话列表")
            return
        }
        let deviceID = String(create.identifier.dropFirst("ai-remote-create-".count))
        let macHeader = app.buttons["ai-session-device-\(deviceID)"]
        let prefix = "ai-remote-conversation-\(deviceID):"
        let rows = app.buttons.matching(NSPredicate(
            format: "identifier BEGINSWITH %@", prefix
        ))
        func macSessionCount() -> Int? {
            let countLabel = macHeader.label.components(separatedBy: "，").last ?? ""
            return Int(countLabel.components(separatedBy: " ").first ?? "")
        }
        guard macHeader.exists, let originalCount = macSessionCount() else {
            XCTFail("无法读取 Mac 会话数量；停止以免误删已有对话")
            return
        }
        var before = Set<String>()
        for _ in 0..<12 {
            before.formUnion(rows.allElementsBoundByIndex.map(\.identifier))
            if before.count == originalCount { break }
            list.swipeUp()
        }
        guard before.count == originalCount else {
            XCTFail("没有读全 Mac 原有会话；停止以免误删已有对话")
            return
        }
        for _ in 0..<12 {
            if create.isHittable { break }
            list.swipeDown()
        }
        guard create.isHittable else {
            XCTFail("无法重新定位 Mac 新建入口")
            return
        }
        create.tap()
        // 竖屏创建成功会关闭抽屉；横屏侧栏始终可见，点标题按钮反会将其收起。
        let wideLayout = app.frame.width >= 700 && app.frame.width > app.frame.height
        if !wideLayout {
            for _ in 0..<120 {
                if !drawer.exists { break }
                try await Task.sleep(for: .milliseconds(300))
            }
            guard !drawer.exists else {
                XCTFail("远端新建未完成或抽屉未关闭；停止删除操作")
                return
            }
            conversations.tap()
        }
        guard drawer.waitForExistence(timeout: 5) else {
            XCTFail("创建后会话列表未出现")
            return
        }
        for _ in 0..<50 {
            if macSessionCount() == originalCount + 1 { break }
            try await Task.sleep(for: .milliseconds(300))
        }
        guard macSessionCount() == originalCount + 1 else {
            XCTFail("Mac 创建后会话数量未增加一条；停止删除操作")
            return
        }
        var added = Set<String>()
        for _ in 0..<12 {
            added.formUnion(rows.allElementsBoundByIndex.map(\.identifier).filter {
                !before.contains($0)
            })
            if added.count == 1 { break }
            list.swipeUp()
        }
        guard added.count == 1, let created = added.first else {
            XCTFail("无法唯一确定刚创建的 Mac 会话；停止删除操作")
            return
        }
        let createdCapture = XCTAttachment(screenshot: app.screenshot())
        createdCapture.name = "live-iphone-created-mac-session"
        createdCapture.lifetime = .keepAlways
        add(createdCapture)
        let target = String(created.dropFirst("ai-remote-conversation-".count))
        let remove = app.buttons["ai-remote-delete-\(target)"]
        XCTAssertTrue(remove.waitForExistence(timeout: 5))
        remove.tap()
        app.buttons["删除对话"].tap()
        let alert = app.alerts["删除远端对话"]
        XCTAssertTrue(alert.waitForExistence(timeout: 5))
        alert.buttons["删除"].tap()
        let deleted = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"),
            object: app.buttons[created])
        XCTAssertEqual(XCTWaiter.wait(for: [deleted], timeout: 30), .completed,
                       "Mac 没有删除刚才创建的测试 Session")
    }

    @MainActor func testFakeMacCreatesAndDeletesIPhoneSession() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机 Session 同步测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))

        func issue(_ action: String, target: String = "") async throws -> String {
            var components = URLComponents(string: "http://127.0.0.1:18190/test/phone-lifecycle")!
            components.queryItems = [URLQueryItem(name: "action", value: action)]
            if !target.isEmpty {
                components.queryItems?.append(URLQueryItem(name: "target", value: target))
            }
            var request = URLRequest(url: try XCTUnwrap(components.url))
            request.httpMethod = "POST"
            let (data, response) = try await URLSession.shared.data(for: request)
            XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 200)
            let object = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            return try XCTUnwrap(object["command_id"] as? String)
        }

        func awaitResult(_ commandID: String) async throws -> [String: Any] {
            for _ in 0..<60 {
                let (data, _) = try await URLSession.shared.data(from: statusURL)
                let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
                let results = status["phoneLifecycleResults"] as? [[String: Any]] ?? []
                if let result = results.first(where: { $0["command_id"] as? String == commandID }) {
                    return try XCTUnwrap(result["result"] as? [String: Any])
                }
                try await Task.sleep(for: .milliseconds(500))
            }
            XCTFail("iPhone 没有返回 Session 操作结果")
            return [:]
        }

        var createID = ""
        for _ in 0..<40 {
            let (data, _) = try await URLSession.shared.data(from: statusURL)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            if (status["slots"] as? [String] ?? []).contains("ios_phone") {
                createID = try await issue("session_create")
                break
            }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertFalse(createID.isEmpty, "iPhone 没有上线")
        let createResult = try await awaitResult(createID)
        XCTAssertEqual(createResult["ok"] as? Bool, true)
        let sessionID = try XCTUnwrap(createResult["session_id"] as? String)
        XCTAssertFalse(sessionID.isEmpty)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
            .press(forDuration: 0.05,
                   thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5)))
        XCTAssertTrue(app.buttons["ai-conversation-\(sessionID)"].waitForExistence(timeout: 10))
        let temporaryIMError = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 操作失败")
        ).firstMatch
        if temporaryIMError.exists { temporaryIMError.tap() }
        let created = XCTAttachment(screenshot: app.screenshot())
        created.name = "phone-owner-session-created-remotely"
        created.lifetime = .keepAlways
        add(created)

        var advertised = false
        for _ in 0..<30 {
            let (data, _) = try await URLSession.shared.data(from: statusURL)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            if (status["phoneSessions"] as? [String] ?? []).contains(sessionID) {
                advertised = true
                break
            }
            try await Task.sleep(for: .milliseconds(300))
        }
        XCTAssertTrue(advertised, "iPhone 创建后没有更新设备目录")
        let deleteID = try await issue("session_delete", target: sessionID)
        let deleteResult = try await awaitResult(deleteID)
        XCTAssertEqual(deleteResult["ok"] as? Bool, true)
        XCTAssertEqual(deleteResult["session_id"] as? String, sessionID)
        var removed = false
        for _ in 0..<30 {
            let (data, _) = try await URLSession.shared.data(from: statusURL)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            if !(status["phoneSessions"] as? [String] ?? []).contains(sessionID) {
                removed = true
                break
            }
            try await Task.sleep(for: .milliseconds(300))
        }
        XCTAssertTrue(removed, "iPhone 删除后目录仍包含原 Session")
    }

    @MainActor func testPhoneSessionPublishesSharedRoomMessages() async throws {
        try await verifyPhoneOwner(maiim: false)
    }

    @MainActor func testMaiIMPhoneOwnerResumesCommitAfterDisconnect() async throws {
        try await verifyPhoneOwner(maiim: true)
    }

    @MainActor private func verifyPhoneOwner(maiim: Bool) async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机无付费 Session 同步服务")
        }
        let certificateURL = URL(string: "http://127.0.0.1:18190/test/cert")!
        let (certificate, _) = try await URLSession.shared.data(from: certificateURL)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.buttons["创作中心"].tap()
        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 20))

        func sendFixture(_ path: String) async throws -> Int {
            var request = URLRequest(url: URL(string: "http://127.0.0.1:18190/test/\(path)")!)
            request.httpMethod = "POST"
            let (_, response) = try await URLSession.shared.data(for: request)
            return (response as? HTTPURLResponse)?.statusCode ?? 0
        }
        var subscribed = false
        for _ in 0..<40 {
            if try await sendFixture("phone-subscribe") == 200 {
                subscribed = true
                break
            }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertTrue(subscribed, "iPhone 未上报本地会话")
        if maiim {
            let admission = try await sendFixture("phone-maiim")
            guard admission == 200 else { return XCTFail("手机未启用 MaiIM，返回 \(admission)") }
            let lookup = URL(string: "http://127.0.0.1:18190/test/phone-receipt")!
            for _ in 0..<80 {
                let (bytes, _) = try await URLSession.shared.data(from: lookup)
                let state = try XCTUnwrap(JSONSerialization.jsonObject(with: bytes) as? [String: Any])
                let receipt = state["receipt"] as? [String: Any]
                let rows = state["prompts"] as? [[String: Any]] ?? []
                if receipt?["state"] as? String == "received", !rows.isEmpty, state["calls"] as? Int == 1 {
                    let result = try XCTUnwrap(receipt?["result"] as? [String: Any])
                    XCTAssertEqual(try XCTUnwrap(result["user_message_id"] as? String), rows[0]["message_id"] as? String)
                    XCTAssertEqual(rows.count, 1)
                    XCTAssertEqual(state["duplicate"] as? Bool, true)
                    XCTAssertEqual(state["deliveries"] as? Int, 1)
                    XCTAssertEqual(state["genericInputAcks"] as? Int, 0)
                    XCTAssertEqual(state["reconnected"] as? Bool, true)
                    XCTAssertGreaterThanOrEqual(state["commitAttempts"] as? Int ?? 0, 2)
                    return
                }
                try await Task.sleep(for: .milliseconds(500))
            }
            return XCTFail("手机重连后未找回对应正式消息的接收确认")
        }
        let promptStatus = try await sendFixture("phone-prompt")
        XCTAssertEqual(promptStatus, 200)

        var receivedReply = false
        var receivedCanonicalPrompt = false
        for _ in 0..<60 {
            let (data, _) = try await URLSession.shared.data(from: statusURL)
            let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
            let events = status["phoneEvents"] as? [[String: Any]] ?? []
            for event in events where event["kind"] as? String == "event" {
                let body = event["body"] as? [String: Any] ?? [:]
                guard let messages = body["messages"] as? [[String: Any]] else { continue }
                for message in messages {
                    let parts = message["parts"] as? [[String: Any]] ?? []
                    let text = parts.compactMap { $0["text"] as? String }.joined()
                    if message["role"] as? String == "assistant", text.contains("收到") {
                        receivedReply = true
                    }
                    if message["role"] as? String == "user", text == "你好" {
                        receivedCanonicalPrompt = true
                    }
                }
            }
            if receivedReply && receivedCanonicalPrompt { break }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertTrue(receivedReply, "iPhone 未通过 WebSocket 推送 AI 回复")
        XCTAssertTrue(receivedCanonicalPrompt, "共享群消息中缺少用户的正式消息")
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "phone-session-remote-prompt-and-reply"
        capture.lifetime = .keepAlways
        add(capture)
    }

    @MainActor func testCameraAgentCommandsReturnWithoutWaitingForShutter() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let probe = try? await URLSession.shared.data(from: statusURL),
              (probe.1 as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机无付费模型测试服务")
        }
        let (certificate, _) = try await URLSession.shared.data(from:
            URL(string: "http://127.0.0.1:18190/test/cert")!)
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launchEnvironment["MAICHAT_LOCAL_UI_CA_BASE64"] = certificate.base64EncodedString()
        app.launchEnvironment["MAICHAT_LOCAL_UI_MODEL"] = "1"
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 30))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.375, dy: 0.93)).tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 20))
        for (command, answer) in [("camera-open", "CAMERA_OPEN_DONE")] {
            composer.tap()
            composer.typeText(command)
            assertComposerShowsOnlyPlus(app)
            composer.typeText("\n")
            XCTAssertTrue(app.staticTexts[answer].waitForExistence(timeout: 15),
                          "相机工具 \(command) 阻塞了后续 Agent 回答")
        }
        let cameraDismiss = app.buttons["DismissImagePickerButton"]
        XCTAssertTrue(cameraDismiss.waitForExistence(timeout: 10), "相机预览没有保持打开")
        let opened = XCTAttachment(screenshot: app.screenshot())
        opened.name = "agent-camera-open-before-remote-close"
        opened.lifetime = .keepAlways
        add(opened)
        var closeDelivered = false
        for _ in 0..<20 {
            var request = URLRequest(url: URL(string:
                "http://127.0.0.1:18190/test/phone-prompt?text=camera-close")!)
            request.httpMethod = "POST"
            let (_, response) = try await URLSession.shared.data(for: request)
            if (response as? HTTPURLResponse)?.statusCode == 200 {
                closeDelivered = true
                break
            }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertTrue(closeDelivered, "远端设备未找到 iPhone 的 Session")
        for _ in 0..<30 {
            if composer.isHittable { break }
            try await Task.sleep(for: .milliseconds(500))
        }
        XCTAssertTrue(composer.isHittable, "Agent 的 close 没有关闭相机预览")
        XCTAssertFalse(cameraDismiss.exists)
        XCTAssertTrue(app.staticTexts["CAMERA_CLOSE_DONE"].waitForExistence(timeout: 15))
        let closed = XCTAttachment(screenshot: app.screenshot())
        closed.name = "agent-camera-closed-after-remote-command"
        closed.lifetime = .keepAlways
        add(closed)
        composer.tap()
        composer.typeText("camera-status")
        assertComposerShowsOnlyPlus(app)
        composer.typeText("\n")
        XCTAssertTrue(app.staticTexts["CAMERA_STATUS_DONE"].waitForExistence(timeout: 15))
        let (data, _) = try await URLSession.shared.data(from: statusURL)
        let status = try XCTUnwrap(JSONSerialization.jsonObject(with: data) as? [String: Any])
        let calls = status["modelCalls"] as? [String] ?? []
        XCTAssertTrue(calls.suffix(3).elementsEqual(["open", "close", "status"]))
    }

    @MainActor func testProductionWebSocketReadsFakeMacHistory() throws {
        let environment = ProcessInfo.processInfo.environment
        guard let account = environment["MAICHAT_PROD_SYNC_TEST_ACCOUNT"],
              let password = environment["MAICHAT_PROD_SYNC_TEST_PASSWORD"] else {
            throw XCTSkip("需要无付费生产测试账号和假 Mac Session")
        }
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_PROD_SYNC_TEST_ACCOUNT"] = account
        app.launch()
        let accountField = app.textFields["account-phone"]
        XCTAssertTrue(accountField.waitForExistence(timeout: 20), "请用隔离模拟器运行生产账号测试")
        app.buttons["密码登录"].tap()
        accountField.tap()
        accountField.typeText(account)
        let passwordField = app.secureTextFields["输入登录密码"]
        passwordField.tap()
        passwordField.typeText(password)
        app.buttons["account-minimum-age"].tap()
        app.buttons["account-agreement"].tap()
        app.buttons["account-submit"].tap()
        let creationCenter = app.buttons["创作中心"]
        guard creationCenter.waitForExistence(timeout: 30) else {
            XCTFail("生产测试账号未进入 MaiChat 主页面")
            return
        }
        let temporaryIMError = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 操作失败")
        ).firstMatch
        if temporaryIMError.exists { temporaryIMError.tap() }
        creationCenter.tap()
        let entered = XCTAttachment(screenshot: app.screenshot())
        entered.name = "production-wss-iphone-simulator-after-tab"
        entered.lifetime = .keepAlways
        add(entered)
        guard app.buttons["对话列表"].waitForExistence(timeout: 20) else {
            XCTFail("生产账号未进入创作中心")
            return
        }
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        start.press(forDuration: 0.05, thenDragTo: end)
        let remote = app.buttons["ai-remote-conversation-mac:prodwsfakemac:ses_prod_ws_qa"]
        let remoteDevice = app.buttons["ai-session-device-mac:prodwsfakemac"]
        XCTAssertTrue(remoteDevice.waitForExistence(timeout: 30))
        XCTAssertTrue(remoteDevice.label.contains("生产验收假 Mac"))
        XCTAssertTrue(remoteDevice.label.contains("在线"))
        guard remote.waitForExistence(timeout: 30) else {
            XCTFail("生产假 Mac Session 未出现在目录")
            return
        }
        let directory = XCTAttachment(screenshot: app.screenshot())
        directory.name = "production-wss-iphone-simulator-directory"
        directory.lifetime = .keepAlways
        add(directory)
        remote.tap()
        let history = app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "这条历史来自生产 WebSocket 的无付费假 Mac"
        )).firstMatch
        XCTAssertTrue(history.waitForExistence(timeout: 30))
        let opened = XCTAttachment(screenshot: app.screenshot())
        opened.name = "production-wss-iphone-simulator-history"
        opened.lifetime = .keepAlways
        add(opened)

        XCTAssertFalse(app.buttons["返回主页面"].exists)
        app.buttons["我的"].tap()
        let logout = app.buttons["my-logout"]
        for _ in 0..<4 where !logout.isHittable { app.swipeUp() }
        logout.tap()
        XCTAssertTrue(app.buttons["my-logout-confirm"].waitForExistence(timeout: 5))
        app.buttons["my-logout-confirm"].tap()
        XCTAssertTrue(accountField.waitForExistence(timeout: 15))
    }

    @MainActor func testAssistantMainTabsKeepDraftAcrossNavigation() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let (_, response) = try? await URLSession.shared.data(from: statusURL),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机无付费测试账号服务")
        }
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launch()

        func capture(_ name: String) {
            let attachment = XCTAttachment(screenshot: app.screenshot())
            attachment.name = name
            attachment.lifetime = .keepAlways
            add(attachment)
        }

        let titles = ["消息", "云盘", "创作中心", "好友列表", "我的"]
        let tabs = titles.map { app.buttons[$0] }
        for tab in tabs { XCTAssertTrue(tab.waitForExistence(timeout: 35)) }
        // The top bar now shows the selected conversation. Wait for the
        // actual shared editor rather than the old static page title.
        let fixtureIMError = app.staticTexts.matching(
            NSPredicate(format: "label BEGINSWITH %@", "IM 操作失败")).firstMatch
        if fixtureIMError.exists { fixtureIMError.tap() }
        XCTAssertTrue(tabs[2].wait(for: \.isHittable, toEqual: true, timeout: 15))
        tabs[2].tap()
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 20))
        XCTAssertFalse(app.buttons["返回主页面"].exists)
        for tab in tabs { XCTAssertTrue(tab.isHittable) }
        for index in 1..<tabs.count {
            XCTAssertLessThan(tabs[index - 1].frame.midX, tabs[index].frame.midX)
        }
        let opened = XCTAttachment(screenshot: app.screenshot())
        opened.name = "assistant-five-main-tabs"
        opened.lifetime = .keepAlways
        add(opened)

        // The first scroll view can be the closed, offscreen session drawer.
        // Exercise the visible transcript without dragging the drawer edge.
        let upper = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3))
        let lower = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.65))
        lower.press(forDuration: 0.05, thenDragTo: upper)
        capture("normal-root-assistant-scroll-under-bars")
        upper.press(forDuration: 0.05, thenDragTo: lower)

        XCTAssertTrue(editor.isHittable)
        editor.tap()
        editor.typeText("切页后保留的草稿")
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        for tab in tabs { XCTAssertTrue(tab.isHittable, "键盘弹出时应保留主标签栏") }
        let typing = XCTAttachment(screenshot: app.screenshot())
        typing.name = "assistant-five-main-tabs-keyboard"
        typing.lifetime = .keepAlways
        add(typing)

        tabs[1].tap()
        XCTAssertTrue(app.descendants(matching: .any)["cloud-drive-screen"].waitForExistence(timeout: 10))
        XCTAssertFalse(app.staticTexts["我的文件"].exists)
        capture("normal-root-cloud-navigation-and-tab-bars")
        tabs[0].tap()
        capture("normal-root-message-list-bars")
        tabs[3].tap()
        capture("normal-root-contacts-navigation-and-tab-bars")
        tabs[4].tap()
        capture("normal-root-settings-navigation-and-tab-bars")
        let settings = app.collectionViews.firstMatch
        if settings.exists {
            settings.swipeUp()
        } else if app.tables.firstMatch.exists {
            app.tables.firstMatch.swipeUp()
        }
        capture("normal-root-settings-scroll-under-bars")
        tabs[2].tap()
        XCTAssertTrue(editor.waitForExistence(timeout: 20))
        XCTAssertEqual(editor.value as? String, "切页后保留的草稿")
        XCTAssertFalse(app.buttons["返回主页面"].exists)
        let returned = XCTAttachment(screenshot: app.screenshot())
        returned.name = "assistant-draft-after-five-tabs"
        returned.lifetime = .keepAlways
        add(returned)
    }

    @MainActor func testAssistantVideoCoversThePageAndRestoresTheOriginalTabsWhenClosed() async throws {
        let statusURL = URL(string: "http://127.0.0.1:18190/test/status")!
        guard let (_, response) = try? await URLSession.shared.data(from: statusURL),
              (response as? HTTPURLResponse)?.statusCode == 200 else {
            throw XCTSkip("需要本机无付费测试账号服务")
        }
        let app = XCUIApplication()
        app.launchArguments = ["--assistant-main-tab-video-layout-test"]
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] =
            "local sync UI test passphrase"
        app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
        app.launch()
        let assistant = app.buttons["创作中心"]
        XCTAssertTrue(assistant.waitForExistence(timeout: 35))
        let titles = ["消息", "云盘", "创作中心", "好友列表", "我的"]
        let tabTops = Dictionary(uniqueKeysWithValues: titles.map { ($0, app.buttons[$0].frame.minY) })
        assistant.tap()
        let video = app.images["ffplay-video-surface"]
        let close = app.buttons["ffplay-close"]
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(video.waitForExistence(timeout: 20))
        XCTAssertTrue(close.isHittable)
        XCTAssertFalse(editor.isHittable, "视频模态不能把下面的输入栏留作另一块可操作区域")
        XCTAssertFalse(app.buttons["ffplay-expand"].exists)
        for title in titles {
            XCTAssertFalse(app.buttons[title].isHittable, "播放时主标签不应穿透全屏模态：\(title)")
        }
        let modal = XCTAttachment(screenshot: app.screenshot())
        modal.name = "assistant-video-fullscreen-modal"
        modal.lifetime = .keepAlways
        add(modal)
        close.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: video)], timeout: 5), .completed)
        XCTAssertTrue(editor.waitForExistence(timeout: 10))
        XCTAssertTrue(editor.isHittable)
        for title in titles {
            let tab = app.buttons[title]
            XCTAssertTrue(tab.isHittable, "关闭视频后须恢复原主标签：\(title)")
            XCTAssertEqual(tab.frame.minY, tabTops[title]!, accuracy: 1,
                           "播放器不能给主页面遗留顶部或侧边占位")
        }
        XCTAssertFalse(app.buttons["返回主页面"].exists)
        let fixtureIMError = app.staticTexts.matching(
            NSPredicate(format: "label BEGINSWITH %@", "IM 操作失败")).firstMatch
        if fixtureIMError.exists { fixtureIMError.tap() }
        let restored = XCTAttachment(screenshot: app.screenshot())
        restored.name = "assistant-five-main-tabs-after-video-close"
        restored.lifetime = .keepAlways
        add(restored)
    }

    func testNormalAppKeepsConversationPageVisibleAcrossNavigation() throws {
        let environment = ProcessInfo.processInfo.environment
        guard let phone = environment["MAICHAT_LOCAL_UI_PHONE"],
              let password = environment["MAICHAT_LOCAL_UI_PASSWORD"] else {
            throw XCTSkip("需要本机测试账号，不能使用真实用户或付费模型")
        }
        let app = XCUIApplication()
        app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = phone
        app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = password
        app.launch()

        let creationCenter = app.buttons["创作中心"]
        XCTAssertTrue(creationCenter.waitForExistence(timeout: 30))
        creationCenter.tap()
        XCTAssertTrue(app.staticTexts["创作中心"].waitForExistence(timeout: 20))
        let opened = XCTAttachment(screenshot: app.screenshot())
        opened.name = "normal-app-creation-center-opened"
        opened.lifetime = .keepAlways
        add(opened)

        let conversations = app.buttons["对话列表"]
        XCTAssertTrue(conversations.waitForExistence(timeout: 10))
        let temporaryIMError = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 操作失败")).firstMatch
        if temporaryIMError.exists {
            temporaryIMError.tap()
        }
        conversations.tap()
        let drawerScrollView = app.scrollViews["ai-session-drawer"]
        let drawerVisible = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: drawerScrollView)
        XCTAssertEqual(XCTWaiter.wait(for: [drawerVisible], timeout: 10), .completed)
        let drawer = XCTAttachment(screenshot: app.screenshot())
        drawer.name = "normal-app-conversation-drawer"
        drawer.lifetime = .keepAlways
        add(drawer)

        let existingConversation = app.buttons.matching(
            NSPredicate(format: "identifier BEGINSWITH %@", "ai-conversation-"))
            .element(boundBy: 1)
        XCTAssertTrue(existingConversation.waitForExistence(timeout: 5))
        existingConversation.tap()
        let composer = app.descendants(matching: .any)
            .matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(composer.waitForExistence(timeout: 10))
        let switched = XCTAttachment(screenshot: app.screenshot())
        switched.name = "normal-app-after-conversation-switch"
        switched.lifetime = .keepAlways
        add(switched)
    }

    func testVoiceOverlayInVideoAndConversationPreview() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--voice-conversation-preview"]
        app.launchEnvironment["MAICHAT_VOICE_DESIGN_VIDEO"] =
            "/tmp/maichat-voice-design-video.mov"
        app.launch()
        let transcript = app.staticTexts["voice-transcript"]
        XCTAssertTrue(transcript.waitForExistence(timeout: 15))
        RunLoop.current.run(until: Date().addingTimeInterval(2))
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "voice-overlay-real-conversation-preview"
        screenshot.lifetime = .keepAlways
        add(screenshot)
    }

    func testCreationCenterGallerySwipesImageAndVideo() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let image = app.images["agent-image-preview"]
        waitForPreview(image, named: "ai-image-mixed-ui-test.png", timeout: 15)
        assertMediaHasNoTitle(app)
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.78, dy: 0.35))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.22, dy: 0.35))
        for index in 0..<2 {
            left.press(forDuration: 0.05, thenDragTo: right)
            waitForPreview(app.images["ffplay-video-surface"], named: "ffplay-seek-sample.mp4")
            XCTAssertTrue(app.buttons["ffplay-pause"].exists)
            assertMediaHasNoTitle(app)
            // 从全屏图片进入视频保持同一全屏容器，不改换宿主或重新打开文件。
            XCTAssertFalse(app.statusBars.firstMatch.exists)
            right.press(forDuration: 0.05, thenDragTo: left)
            let returned = app.images["agent-image-preview"]
            waitForPreview(returned, named: "ai-image-mixed-ui-test.png")
            assertMediaHasNoTitle(app)
            XCTAssertFalse(app.statusBars.firstMatch.exists)
            for title in ["消息", "云盘", "创作中心", "好友列表", "我的"] {
                XCTAssertFalse(app.buttons[title].isHittable)
            }
            let capture = XCTAttachment(screenshot: app.screenshot())
            capture.name = "normal-root-image-after-video-\(index)"
            capture.lifetime = .keepAlways
            add(capture)
        }
        app.images["agent-image-preview"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: app.images["agent-image-preview"])],
            timeout: 5), .completed, "单击等待双击识别和回缩动画结束后再检查主导航恢复")
        XCTAssertTrue(app.buttons["创作中心"].isHittable)
    }

    func testVideoGallerySwipesIntoImageAndBack() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--mixed-gallery-ui-test"]
        app.launch()
        let video = app.images["ffplay-video-surface"]
        waitForPreview(video, named: "ffplay-seek-sample.mp4", timeout: 15)
        assertMediaHasNoTitle(app)
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.78, dy: 0.48))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.22, dy: 0.48))
        left.press(forDuration: 0.05, thenDragTo: right)
        let image = app.images["gallery-image-preview"]
        waitForPreview(image, named: "mixed-gallery-sample.png")
        assertMediaHasNoTitle(app)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "video-to-image-gallery"
        capture.lifetime = .keepAlways
        add(capture)
        left.press(forDuration: 0.05, thenDragTo: right)
        waitForPreview(video, named: "ffplay-sample.mp4")
        assertMediaHasNoTitle(app)
        XCTAssertTrue(app.buttons["ffplay-pause"].exists)
        right.press(forDuration: 0.05, thenDragTo: left)
        waitForPreview(image, named: "mixed-gallery-sample.png")
        assertMediaHasNoTitle(app)
    }

    func testPlayerManualLandscapeKeepsPausedPositionAndRestoresOrientation() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_MEDIA_VIDEO_FIRST"] = "1"
        app.launch()
        defer { app.terminate(); XCUIDevice.shared.orientation = .portrait }
        let video = app.images["ffplay-video-surface"]
        waitForPreview(video, named: "ffplay-seek-sample.mp4", timeout: 20)
        app.buttons["ffplay-pause"].tap()
        RunLoop.current.run(until: Date().addingTimeInterval(0.7))
        let time = app.staticTexts["ffplay-time"].label
        let rotate = app.buttons["ffplay-orientation"]
        XCTAssertTrue(rotate.waitForExistence(timeout: 5), "竖屏握持时也要有横屏播放入口")
        rotate.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in app.frame.width > app.frame.height }, object: app)], timeout: 8), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in rotate.isEnabled && video.frame.width > video.frame.height &&
                abs(video.frame.width - app.frame.width) < 2 }, object: video)], timeout: 8), .completed)
        RunLoop.current.run(until: Date().addingTimeInterval(0.5))
        XCTAssertEqual(app.buttons["ffplay-pause"].label, "播放视频")
        XCTAssertEqual(app.staticTexts["ffplay-time"].label, time)
        let image = XCTAttachment(screenshot: app.screenshot())
        image.name = "player-manual-landscape-paused"
        image.lifetime = .keepAlways
        add(image)
        let whole = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        whole.name = "player-manual-landscape-whole-display"
        whole.lifetime = .keepAlways
        add(whole)
        let metrics = XCTAttachment(string: "app=\(app.frame) video=\(video.frame) rotate=\(rotate.frame) screen=\(XCUIScreen.main.screenshot().image.size) orientation=\(XCUIScreen.main.screenshot().image.imageOrientation.rawValue)")
        metrics.name = "player-landscape-geometry"
        metrics.lifetime = .keepAlways
        add(metrics)
        RunLoop.current.run(until: Date().addingTimeInterval(3)) // 留给独立simctl整屏采集同一稳定帧。
        rotate.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in app.frame.height > app.frame.width }, object: app)], timeout: 8), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true"), object: rotate)], timeout: 8), .completed)
        XCTAssertEqual(app.staticTexts["ffplay-time"].label, time)
        rotate.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in app.frame.width > app.frame.height }, object: app)], timeout: 8), .completed)
        app.buttons["ffplay-close"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in app.frame.height > app.frame.width }, object: app)], timeout: 8), .completed)
        XCTAssertTrue(app.buttons["创作中心"].isHittable)
    }

    func testFullScreenMediaPagerRotatesAndBrowsesWithoutReplayingCurrentVideo() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_MEDIA_VIDEO_FIRST"] = "1"
        app.launch()
        defer { app.terminate(); XCUIDevice.shared.orientation = .portrait }
        let video = app.images["ffplay-video-surface"]
        waitForPreview(video, named: "ffplay-seek-sample.mp4", timeout: 20)
        let tabs = ["消息", "云盘", "创作中心", "好友列表", "我的"].map { app.buttons[$0] }
        for tab in tabs { XCTAssertFalse(tab.isHittable) }
        XCTAssertFalse(app.textViews["ai-composer"].isHittable)
        XCTAssertFalse(app.buttons["ffplay-expand"].exists)
        let pause = app.buttons["ffplay-pause"]
        pause.tap()
        Thread.sleep(forTimeInterval: 0.6) // 等播放线程确认暂停，避免读取上一轮定时进度。
        let time = app.staticTexts["ffplay-time"].label
        XCUIDevice.shared.orientation = .landscapeLeft
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in XCUIScreen.main.screenshot().image.size.width > XCUIScreen.main.screenshot().image.size.height }, object: app)],
            timeout: 8), .completed)
        let whole = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        whole.name = "player-device-landscape-whole-display"
        whole.lifetime = .keepAlways
        add(whole)
        XCTAssertEqual(pause.label, "播放视频")
        XCTAssertEqual(app.staticTexts["ffplay-time"].label, time,
                       "旋转必须保持同一全屏容器，不能重播当前视频")
        XCUIDevice.shared.orientation = .portrait
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in XCUIScreen.main.screenshot().image.size.height > XCUIScreen.main.screenshot().image.size.width }, object: app)],
            timeout: 8), .completed)
        for tab in tabs { XCTAssertFalse(tab.isHittable) }
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.80, dy: 0.40))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.20, dy: 0.40))
        right.press(forDuration: 0.05, thenDragTo: left)
        waitForPreview(app.images["gallery-image-preview"], named: "ai-image-mixed-ui-test.png")
        assertMediaHasNoTitle(app)
        for tab in tabs { XCTAssertFalse(tab.isHittable) }
        left.press(forDuration: 0.05, thenDragTo: right)
        waitForPreview(video, named: "ffplay-seek-sample.mp4")
        for tab in tabs { XCTAssertFalse(tab.isHittable) }
        app.buttons["ffplay-close"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: video)],
            timeout: 5), .completed)
        for tab in tabs { XCTAssertTrue(tab.isHittable) }
        XCTAssertTrue(app.textViews["ai-composer"].isHittable)
    }

    func testFullScreenPlayerSpeedChoicesRemainFullyVisible() throws {
        try checkFullScreenPlayerSpeedChoices(video: "speed-menu-widescreen-sdr.mp4")
    }

    func testFullScreenHDRPlayerSpeedChoicesRemainFullyVisible() throws {
        try checkFullScreenPlayerSpeedChoices(video: "speed-menu-widescreen-hlg.mp4")
    }

    private func checkFullScreenPlayerSpeedChoices(video: String) throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_MEDIA_VIDEO_FIRST"] = "1"
        let fixtureKey = video.contains("hlg") ? "MAICHAT_SPEED_MENU_HLG_B64" : "MAICHAT_SPEED_MENU_SDR_B64"
        guard let fixture = ProcessInfo.processInfo.environment[fixtureKey] else {
            throw XCTSkip("需要通过测试运行环境提供 16:9 SDR/HLG 免费素材")
        }
        app.launchEnvironment["MAICHAT_MEDIA_TEST_VIDEO_B64"] = fixture
        app.launchEnvironment["MAICHAT_MEDIA_TEST_VIDEO_NAME"] = video
        app.launch()
        defer { app.terminate(); XCUIDevice.shared.orientation = .portrait }
        waitForPreview(app.images["ffplay-video-surface"], named: video, timeout: 20)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", " / 0:20"),
            object: app.staticTexts["ffplay-time"])], timeout: 10), .completed)
        app.sliders["ffplay-seek"].adjust(toNormalizedSliderPosition: 1)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "0:20 / 0:20"),
            object: app.staticTexts["ffplay-time"])], timeout: 10), .completed)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "播放视频"),
            object: app.buttons["ffplay-pause"])], timeout: 10), .completed)
        func checkMenu(_ mode: String, select rate: String) {
            app.buttons["ffplay-speed"].tap()
            XCTAssertTrue(app.buttons["ffplay-speed-0.25"].waitForExistence(timeout: 5))
            var choicesFrame = CGRect.null
            let player = app.images["ffplay-video-surface"].frame
            for value in ["0.25", "0.5", "1.0", "1.5", "2.0"] {
                let choice = app.buttons["ffplay-speed-\(value)"]
                XCTAssertTrue(choice.isHittable)
                XCTAssertGreaterThanOrEqual(min(choice.frame.width, choice.frame.height), 44,
                    "菜单选项不能被布局压成只显示半行的高度")
                XCTAssertTrue(player.insetBy(dx: -1, dy: -1).contains(choice.frame))
                choicesFrame = choicesFrame.union(choice.frame)
            }
            let screenshot = XCUIScreen.main.screenshot()
            let capture = XCTAttachment(screenshot: screenshot)
            capture.name = "speed-menu-\(video)-\(mode)"
            capture.lifetime = .keepAlways
            add(capture)
            let layout = XCTAttachment(string: "mode=\(mode) app=\(app.frame) player=\(player) choices=\(choicesFrame) image=\(screenshot.image.size) orientation=\(screenshot.image.imageOrientation.rawValue)")
            layout.name = "speed-menu-layout-\(mode)"
            layout.lifetime = .keepAlways
            add(layout)
            if mode == "landscape-fullscreen" && video.contains("sdr") &&
                ProcessInfo.processInfo.environment["MAICHAT_SPEED_MENU_CAPTURE_HOLD"] == "1" {
                XCTContext.runActivity(named: "SPEED_MENU_HOLD_LANDSCAPE") { _ in
                    Thread.sleep(forTimeInterval: 8) // 为宿主 simctl 独立截取实际屏幕保留窗口。
                }
            }
            // 菜单底部在黑边中也应有可辨认的背景；仅检查文字边界会漏掉这个现场问题。
            // 横屏 XCTest 的坐标和截图方向并不使用同一原点，像素断言限定现场的竖屏。
            if mode.hasPrefix("portrait") {
                let format = UIGraphicsImageRendererFormat()
                let scale = CGFloat(screenshot.image.cgImage!.width) / app.frame.width
                format.scale = scale
                format.preferredRange = .standard
                let normalized = UIGraphicsImageRenderer(size: app.frame.size, format: format).image { _ in
                    screenshot.image.draw(in: CGRect(origin: .zero, size: app.frame.size))
                }
                if let image = normalized.cgImage, let raw = image.dataProvider?.data {
                    let data = raw as Data
                    let x = Int((choicesFrame.midX - app.frame.minX) * scale)
                    let y = Int((choicesFrame.maxY + 3 - app.frame.minY) * scale)
                    let offset = y * image.bytesPerRow + x * image.bitsPerPixel / 8
                    XCTAssertGreaterThanOrEqual(offset, 0)
                    XCTAssertLessThan(offset + 2, data.count)
                    if offset >= 0 && offset + 2 < data.count {
                        XCTAssertGreaterThan(min(data[offset], data[offset + 1], data[offset + 2]), 8,
                            "菜单下缘不能与播放器黑边融成同一黑色区域")
                    }
                }
            }
            app.buttons["ffplay-speed-\(rate)"].tap()
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "label CONTAINS %@", rate),
                object: app.buttons["ffplay-speed"])], timeout: 5), .completed)
        }
        XCTAssertFalse(app.buttons["ffplay-expand"].exists)
        checkMenu("portrait-fullscreen-ended", select: "0.5")
        XCUIDevice.shared.orientation = .landscapeLeft
        var previousSpeedFrame = CGRect.null
        var stableLayoutSince = Date()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in
                guard app.frame.width > app.frame.height else { return false }
                let frame = app.buttons["ffplay-speed"].frame
                if frame != previousSpeedFrame {
                    previousSpeedFrame = frame
                    stableLayoutSince = Date()
                    return false
                }
                return Date().timeIntervalSince(stableLayoutSince) >= 0.5
            }, object: app)], timeout: 8), .completed,
            "等待旋转后的控件位置稳定，不能按动画前的坐标点击")
        checkMenu("landscape-fullscreen", select: "2.0")
        XCUIDevice.shared.orientation = .portrait
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in app.frame.height > app.frame.width }, object: app)],
            timeout: 8), .completed)
        checkMenu("portrait-fullscreen-returned", select: "1.0")
    }

    func testMediaPagerCancelledDragPreservesPausedVideoAndSpeed() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--mixed-gallery-ui-test"]
        app.launch()
        defer { app.terminate() }
        let video = app.images["ffplay-video-surface"]
        waitForPreview(video, named: "ffplay-seek-sample.mp4", timeout: 15)
        let speed = app.buttons["ffplay-speed"]
        speed.tap()
        app.buttons["ffplay-speed-0.5"].tap()
        let pause = app.buttons["ffplay-pause"]
        pause.tap()
        XCTAssertEqual(pause.label, "播放视频")
        let time = app.staticTexts["ffplay-time"].label
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.74, dy: 0.40))
        let nearby = app.coordinate(withNormalizedOffset: CGVector(dx: 0.68, dy: 0.40))
        start.press(forDuration: 0.05, thenDragTo: nearby, withVelocity: .slow,
                    thenHoldForDuration: 0.2)
        waitForPreview(video, named: "ffplay-seek-sample.mp4")
        XCTAssertEqual(pause.label, "播放视频", "取消浏览不能重播或恢复暂停的视频")
        XCTAssertEqual(app.staticTexts["ffplay-time"].label, time)
        XCTAssertTrue(speed.label.contains("0.5"))
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.80, dy: 0.40))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.20, dy: 0.40))
        left.press(forDuration: 0.05, thenDragTo: right, withVelocity: .slow, thenHoldForDuration: 0.1)
        waitForPreview(app.images["gallery-image-preview"], named: "mixed-gallery-sample.png")
        left.press(forDuration: 0.05, thenDragTo: right, withVelocity: .slow, thenHoldForDuration: 0.1)
        waitForPreview(video, named: "ffplay-sample.mp4")
        XCTAssertTrue(speed.label.contains("0.5"), "连续浏览保持用户设置的倍速")
    }

    func testMediaPagerMissingVideoShowsFailureAndCanBrowseNextImage() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--mixed-gallery-ui-test"]
        app.launchEnvironment["MAICHAT_MEDIA_MISSING_VIDEO"] = "1"
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.staticTexts["ffplay-error"].waitForExistence(timeout: 20),
                       "封面层不能遮住播放器的失败提示")
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.80, dy: 0.40))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.20, dy: 0.40))
        left.press(forDuration: 0.05, thenDragTo: right)
        let image = app.images["gallery-image-preview"]
        waitForPreview(image, named: "mixed-gallery-sample.png")
        image.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: image)], timeout: 5), .completed)
    }

    func testIMMediaPagerZoomedImageDragDoesNotTurnPage() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-image-fullscreen-ui-test"]
        app.launch()
        defer { app.terminate() }
        let bubble = app.buttons["remote-im-message-image"]
        XCTAssertTrue(bubble.waitForExistence(timeout: 15))
        for _ in 0..<3 where !bubble.isHittable { app.swipeUp() }
        bubble.tap()
        let image = app.images["remote-im-image-preview"]
        waitForPreview(image, named: "im-image-fullscreen-ui-test.png", timeout: 10)
        image.pinch(withScale: 2, velocity: 1)
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.78, dy: 0.48))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.22, dy: 0.48))
        left.press(forDuration: 0.05, thenDragTo: right)
        waitForPreview(image, named: "im-image-fullscreen-ui-test.png")
        // 使用正常双击复位再翻页，避免 XCTest 在已平移的放大图片上捏合锚点漂移。
        image.doubleTap()
        left.press(forDuration: 0.05, thenDragTo: right, withVelocity: .slow, thenHoldForDuration: 0.1)
        waitForPreview(image, named: "im-image-fullscreen-ui-test-second.png")
        assertMediaHasNoTitle(app)
    }

    func testIMGallerySwipesAcrossImagesAndVideo() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-image-fullscreen-ui-test"]
        app.launch()
        let bubble = app.buttons["remote-im-message-image"]
        XCTAssertTrue(bubble.waitForExistence(timeout: 15))
        for _ in 0..<3 where !bubble.isHittable { app.swipeUp() }
        bubble.tap()
        let image = app.images["remote-im-image-preview"]
        waitForPreview(image, named: "im-image-fullscreen-ui-test.png", timeout: 10)
        assertMediaHasNoTitle(app)
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.78, dy: 0.48))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.22, dy: 0.48))
        left.press(forDuration: 0.05, thenDragTo: right)
        waitForPreview(image, named: "im-image-fullscreen-ui-test-second.png")
        assertMediaHasNoTitle(app)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "im-image-after-left-swipe-without-title"
        capture.lifetime = .keepAlways
        add(capture)
        left.press(forDuration: 0.05, thenDragTo: right)
        waitForPreview(app.images["ffplay-video-surface"], named: "ffplay-seek-sample.mp4")
        assertMediaHasNoTitle(app)
        XCTAssertTrue(app.buttons["ffplay-pause"].waitForExistence(timeout: 8))
        right.press(forDuration: 0.05, thenDragTo: left)
        waitForPreview(image, named: "im-image-fullscreen-ui-test-second.png")
        assertMediaHasNoTitle(app)
    }

    func testVideoPlayerSwipesBetweenConversationFiles() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-swipe-ui-test"]
        app.launch()
        let current = app.images["ffplay-video-surface"]
        waitForPreview(current, named: "ffplay-sample.mp4", timeout: 15)
        assertMediaHasNoTitle(app)
        let left = app.coordinate(withNormalizedOffset: CGVector(dx: 0.8, dy: 0.45))
        let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.2, dy: 0.45))
        left.press(forDuration: 0.05, thenDragTo: right)
        let next = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", "ffplay-seek-sample.mp4"),
            object: current)
        XCTAssertEqual(XCTWaiter.wait(for: [next], timeout: 8), .completed)
        assertMediaHasNoTitle(app)
        XCTAssertTrue(app.buttons["ffplay-pause"].exists)
        let secondFrame = XCTAttachment(screenshot: app.screenshot())
        secondFrame.name = "video-after-left-swipe"
        secondFrame.lifetime = .keepAlways
        add(secondFrame)
        right.press(forDuration: 0.05, thenDragTo: left)
        let previous = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", "ffplay-sample.mp4"),
            object: current)
        XCTAssertEqual(XCTWaiter.wait(for: [previous], timeout: 8), .completed)
        assertMediaHasNoTitle(app)
        let firstFrame = XCTAttachment(screenshot: app.screenshot())
        firstFrame.name = "video-after-right-swipe"
        firstFrame.lifetime = .keepAlways
        add(firstFrame)
    }

    func testTypingWhileAssistantStreamsRemainsResponsive() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-stream-typing-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let editor = app.descendants(matching: .any)
            .matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        editor.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        let started = Date()
        editor.typeText("typing during streaming")
        XCTAssertLessThan(Date().timeIntervalSince(started), 15)
        XCTAssertTrue((editor.value as? String)?.contains("typing during streaming") == true)
    }

    func testEnteringLongAIConversationShowsLatestMessage() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "历史消息 79")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 15))
        let timeline = app.scrollViews.element(boundBy: 0)
        XCTAssertGreaterThanOrEqual(latest.frame.minY, timeline.frame.minY - 2,
                                    "The latest message must be inside the visible timeline")
        XCTAssertLessThanOrEqual(latest.frame.maxY, timeline.frame.maxY + 2)
        let editor = app.descendants(matching: .any)
            .matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        editor.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        XCTAssertGreaterThanOrEqual(latest.frame.minY, timeline.frame.minY - 2)
        XCTAssertLessThanOrEqual(latest.frame.maxY, timeline.frame.maxY + 2,
                                 "Opening the keyboard must keep the latest message visible")
        XCTAssertLessThanOrEqual(latest.frame.maxY, editor.frame.minY,
                                 "The latest message must remain above the translucent composer")
        let typing = XCTAttachment(screenshot: app.screenshot())
        typing.name = "assistant-latest-above-material-composer-and-keyboard"
        typing.lifetime = .keepAlways
        add(typing)
        timeline.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.2)).tap()
        let keyboardHidden = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"),
            object: app.keyboards.firstMatch
        )
        XCTAssertEqual(XCTWaiter.wait(for: [keyboardHidden], timeout: 3), .completed)
        XCTAssertGreaterThanOrEqual(latest.frame.minY, timeline.frame.minY - 2)
        XCTAssertLessThanOrEqual(latest.frame.maxY, timeline.frame.maxY + 2,
                                 "Closing the keyboard must keep the latest message visible")
    }

    func testFastHistoryFlingsStopAtRenderedMessages() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let timeline = app.scrollViews["ai-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 15))
        let first = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "历史消息 0")).firstMatch
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "历史消息 79")).firstMatch
        for _ in 0..<16 where !first.isHittable { timeline.swipeDown() }
        XCTAssertTrue(first.isHittable, "快速上滑到已加载首页应停在真实消息")
        let top = XCTAttachment(screenshot: app.screenshot())
        top.name = "history-fast-fling-top"
        top.lifetime = .keepAlways
        add(top)
        for _ in 0..<16 where !latest.isHittable { timeline.swipeUp() }
        XCTAssertTrue(latest.isHittable, "快速下滑到底部应停在最新消息")
        let bottom = XCTAttachment(screenshot: app.screenshot())
        bottom.name = "history-fast-fling-bottom"
        bottom.lifetime = .keepAlways
        add(bottom)
    }

    func testSwitchingConversationsOpensAtLatestMessage() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-switch-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        for title in ["B", "C"] {
            app.buttons["对话列表"].tap()
            let session = app.buttons["ai-conversation-switch-\(title)"]
            XCTAssertTrue(session.waitForExistence(timeout: 5))
            session.tap()
            let latest = app.staticTexts.matching(
                NSPredicate(format: "label CONTAINS %@", "\(title) 历史消息 79")).firstMatch
            XCTAssertTrue(latest.waitForExistence(timeout: 10))
            let hittable = XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "hittable == true"), object: latest)
            XCTAssertEqual(XCTWaiter.wait(for: [hittable], timeout: 5), .completed)
            let timeline = app.scrollViews.element(boundBy: 0)
            XCTAssertGreaterThanOrEqual(latest.frame.minY, timeline.frame.minY - 2)
            XCTAssertLessThanOrEqual(latest.frame.maxY, timeline.frame.maxY + 2)
        }
    }

    @MainActor func testDevicePresenceDotsKeepAccessibleStatus() throws {
        let cases: [(arguments: [String], device: String, status: String)] = [
            (["--ai-ui-test", "--ai-session-switch-ui-test"], "mac:fixturemac", "离线"),
            (["--ai-ui-test", "--ai-steering-ui-test", "--ai-question-remote-echo-ui-test"],
             "mac:owned-question-peer", "在线"),
        ]
        for fixture in cases {
            let app = XCUIApplication()
            app.launchArguments = fixture.arguments + ["-maichat.notification-preprompt-dismissed", "YES"]
            app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
            app.launch()
            defer { app.terminate() }
            if !app.buttons["对话列表"].exists {
                XCTAssertTrue(app.buttons["创作中心"].waitForExistence(timeout: 15))
                app.buttons["创作中心"].tap()
            }
            let drawer = app.buttons["对话列表"]
            XCTAssertTrue(drawer.waitForExistence(timeout: 10))
            drawer.tap()
            let device = app.buttons["ai-session-device-\(fixture.device)"]
            XCTAssertTrue(device.waitForExistence(timeout: 10))
            XCTAssertTrue(device.label.contains(fixture.status))
            let image = XCTAttachment(screenshot: device.screenshot())
            image.name = "device-presence-dot-\(fixture.status)"
            image.lifetime = .keepAlways
            add(image)
        }
    }

    func testRemoteSessionShowsOwnerAndPreservesCurrentConversationWhenOffline() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-switch-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        app.buttons["对话列表"].tap()
        let remote = app.buttons["ai-remote-conversation-mac:fixturemac:remote-demo"]
        XCTAssertTrue(remote.waitForExistence(timeout: 10))
        XCTAssertTrue(app.buttons["ai-session-device-mac:fixturemac"].label.contains("离线"))
        let firstConnector = app.buttons["ai-remote-connector-create-mac:fixturemac"]
        XCTAssertTrue(firstConnector.exists && !firstConnector.isEnabled)
        XCTAssertFalse(app.buttons["ai-session-device-connector:mac:fixturemac"].exists)
        let list = XCTAttachment(screenshot: app.screenshot())
        list.name = "remote-session-device-and-offline-state"
        list.lifetime = .keepAlways
        add(list)
        remote.tap()
        // Offline rooms still try the synchronized history. With this signed-out
        // fixture authentication fails before any request can leave the device.
        XCTAssertTrue(app.staticTexts["登录已过期，请重新用手机号登录"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "A 历史消息 79")
        ).firstMatch.exists)
    }

    func testMediaDraftStaysTogetherAcrossConversationSwitches() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-media-draft-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        let image = app.buttons.matching(
            NSPredicate(format: "label BEGINSWITH %@", "预览图片")
        ).firstMatch
        let video = app.buttons.matching(
            NSPredicate(format: "label BEGINSWITH %@", "预览视频")
        ).firstMatch
        let attachments = app.buttons["展开更多功能"]
        XCTAssertTrue(image.waitForExistence(timeout: 10))
        XCTAssertTrue(video.exists)
        XCTAssertFalse(app.buttons["ai-send-draft"].exists, "只有媒体、未写说明时也只保留加号")
        XCTAssertTrue(attachments.isEnabled)
        XCTAssertFalse(app.buttons["关闭设置"].exists, "导入媒体不应自动发消息")

        let composer = app.textViews["ai-composer"]
        composer.tap()
        composer.typeText("请分析这张图片和视频")
        XCTAssertFalse(app.buttons["ai-send-draft"].exists, "媒体附带非空文字也不能恢复发送箭头")
        XCTAssertTrue(attachments.isEnabled)
        XCTAssertTrue(image.exists)
        XCTAssertTrue(video.exists)
        let draft = XCTAttachment(screenshot: app.screenshot())
        draft.name = "media-draft-with-optional-description"
        draft.lifetime = .keepAlways
        add(draft)

        // Wait for the drawer motion lock before tapping the next control.
        func selectDraft(_ identifier: String) {
            let target = app.buttons[identifier]
            func waitForAction(_ action: XCUIElement) {
                let ready = XCTNSPredicateExpectation(
                    predicate: NSPredicate(format: "hittable == YES AND enabled == YES"), object: action)
                XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 5), .completed)
            }
            app.buttons["对话列表"].tap()
            waitForAction(target)
            target.tap()
            waitForAction(attachments)
        }
        selectDraft("ai-conversation-switch-B")
        XCTAssertFalse(image.exists, "其他会话不应显示原附件")
        XCTAssertFalse(app.buttons["ai-send-draft"].exists)
        XCTAssertTrue(attachments.isEnabled, "切换到空草稿后仍保留可用加号")
        selectDraft("ai-conversation-empty-draft")
        XCTAssertTrue(app.buttons["预览图片 empty-draft-image.png"].waitForExistence(timeout: 5))
        XCTAssertFalse(video.exists, "空会话草稿与已有会话隔离")
        composer.tap()
        composer.typeText("空白草稿说明")
        XCTAssertTrue(composer.value as? String == "空白草稿说明")
        selectDraft("ai-conversation-switch-A")
        XCTAssertTrue(image.waitForExistence(timeout: 5))
        XCTAssertTrue(video.exists)
        XCTAssertTrue(composer.value as? String == "请分析这张图片和视频")

        image.tap()
        let expandedImage = app.images["agent-image-preview"]
        XCTAssertTrue(expandedImage.waitForExistence(timeout: 5))
        expandedImage.tap()
        XCTAssertTrue(image.waitForExistence(timeout: 5))
        app.buttons["ai-remove-attachment-draft-image.png"].tap()
        XCTAssertFalse(image.exists)
        XCTAssertTrue(video.exists, "移除图片后视频仍在草稿中")
        video.tap()
        XCTAssertTrue(app.buttons["关闭视频"].waitForExistence(timeout: 10))
        app.buttons["关闭视频"].tap()
        XCTAssertTrue(video.waitForExistence(timeout: 5))
        XCTAssertTrue(video.isHittable)
    }

    func testLandscapeAssistantKeepsSessionSidebarBesideLatestMessage() throws {
        defer { XCUIDevice.shared.orientation = .portrait }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        XCUIDevice.shared.orientation = .landscapeLeft
        let sidebar = app.descendants(matching: .any)
            .matching(identifier: "ai-session-drawer").firstMatch
        XCTAssertTrue(sidebar.waitForExistence(timeout: 15))
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "历史消息 79")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 15))
        XCTAssertLessThan(sidebar.frame.maxX, latest.frame.minX)
        XCTAssertTrue(latest.isHittable)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "ai-landscape-layout"
        capture.lifetime = .keepAlways
        add(capture)
    }

    func testLandscapeIMKeepsConversationListBesideChat() throws {
        defer { XCUIDevice.shared.orientation = .portrait }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-landscape-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_FIXTURE_ORIENTATION"] = "right"
        XCUIDevice.shared.orientation = .landscapeLeft
        app.launch()
        defer { app.terminate() }
        let landscape = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            app.frame.width > app.frame.height
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [landscape], timeout: 8), .completed)
        let conversation = app.buttons["im-conversation-im-test-peer"]
        let placeholder = app.descendants(matching: .any)
            .matching(identifier: "im-landscape-placeholder").firstMatch
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        XCTAssertTrue(placeholder.waitForExistence(timeout: 15))
        conversation.tap()
        let remoteDesktop = app.buttons["chatRemoteDesktop"]
        XCTAssertTrue(remoteDesktop.waitForExistence(timeout: 15))
        XCTAssertTrue(conversation.isHittable)
        XCTAssertLessThan(conversation.frame.maxX, remoteDesktop.frame.minX)
        let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        shot.name = "im-landscape-chat"; shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testIMGroupReadingKeepsPositionAcrossAppendAndReturn() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test",
            "--typography-ui-test", "--im-list-font-ui-test", "--im-group-navigation-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let group = app.buttons["im-group-conversation-font-group"]
        XCTAssertTrue(group.waitForExistence(timeout: 15))
        group.tap()
        let last = app.staticTexts["群历史样本 59"]
        XCTAssertTrue(last.waitForExistence(timeout: 10))
        let scroll = app.scrollViews.firstMatch
        scroll.swipeDown()
        scroll.swipeDown()
        let visible = app.staticTexts.matching(NSPredicate(
            format: "label BEGINSWITH %@", "群历史样本 ")).allElementsBoundByIndex.filter(\.isHittable)
        let anchor = try XCTUnwrap(visible.dropFirst().first)
        let beforeY = anchor.frame.midY
        app.buttons["fixture-append-group-message"].tap()
        XCTAssertFalse(app.staticTexts["群追加消息样本"].isHittable)
        XCTAssertEqual(anchor.frame.midY, beforeY, accuracy: 3,
                       "阅读旧群消息时，追加不能把位置拉回底部")
        let latest = app.buttons["回到最新群消息"]
        XCTAssertTrue(latest.isHittable)
        latest.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"),
            object: app.staticTexts["群追加消息样本"])], timeout: 5), .completed)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
            .press(forDuration: 0.05, thenDragTo: app.coordinate(
                withNormalizedOffset: CGVector(dx: 0.85, dy: 0.45)),
                withVelocity: .slow, thenHoldForDuration: 0)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: group)],
            timeout: 5), .completed)
        group.tap()
        XCTAssertTrue(app.staticTexts["群追加消息样本"].waitForExistence(timeout: 5))
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "im-group-reading-append-and-reentry"; shot.lifetime = .keepAlways; add(shot)
        #else
        throw XCTSkip("仅模拟器内存群消息，不操作用户会话")
        #endif
    }

    @MainActor func testIMListRightSwipeDoesNotOpenChat() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test", "--typography-ui-test", "--im-list-font-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let conversation = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        // 滑动从好友行内部开始，整个路径停留在同一行，而不是点击行。
        let start = conversation.coordinate(withNormalizedOffset: CGVector(dx: 0.1, dy: 0.5))
        let end = conversation.coordinate(withNormalizedOffset: CGVector(dx: 0.9, dy: 0.5))
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow,
                    thenHoldForDuration: 0)
        XCTAssertTrue(conversation.isHittable, "消息列表右滑不能打开好友聊天")
        XCTAssertFalse(app.buttons["chatRemoteDesktop"].exists)
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "im-list-after-right-swipe"; shot.lifetime = .keepAlways; add(shot)
        // 保留原左滑清空入口；这里只取消确认，不清除任何样本消息。
        conversation.swipeLeft()
        let clear = app.buttons["清空消息"]
        XCTAssertTrue(clear.waitForExistence(timeout: 5))
        clear.tap()
        XCTAssertTrue(app.staticTexts["清空聊天记录？"].waitForExistence(timeout: 5))
        app.buttons["取消"].tap()
        let group = app.buttons["im-group-conversation-font-group"]
        XCTAssertTrue(group.waitForExistence(timeout: 5))
        group.coordinate(withNormalizedOffset: CGVector(dx: 0.1, dy: 0.5))
            .press(forDuration: 0.05, thenDragTo: group.coordinate(
                withNormalizedOffset: CGVector(dx: 0.9, dy: 0.5)),
                withVelocity: .slow, thenHoldForDuration: 0)
        XCTAssertFalse(app.otherElements["im-group-header"].exists)
        group.tap()
        XCTAssertTrue(app.descendants(matching: .any).matching(
            identifier: "im-group-header").firstMatch.waitForExistence(timeout: 5))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
            .press(forDuration: 0.05, thenDragTo: app.coordinate(
                withNormalizedOffset: CGVector(dx: 0.85, dy: 0.45)),
                withVelocity: .slow, thenHoldForDuration: 0)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: conversation)],
            timeout: 5), .completed)
        conversation.tap()
        XCTAssertTrue(app.buttons["chatRemoteDesktop"].waitForExistence(timeout: 10),
                      "真正点击好友仍应进入聊天")
        #else
        throw XCTSkip("仅使用模拟器自有消息，不操作用户会话")
        #endif
    }

    @MainActor func testIMRightSwipeReturnsToList() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let conversation = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        let initialY = conversation.frame.minY
        app.swipeUp()
        XCTAssertTrue(!conversation.isHittable || abs(conversation.frame.minY - initialY) > 20,
                      "消息列表上下滚动不能被轻点识别器拦住")
        app.swipeDown()
        XCTAssertTrue(conversation.isHittable)
        conversation.tap()
        let remoteDesktop = app.buttons["chatRemoteDesktop"]
        XCTAssertTrue(remoteDesktop.waitForExistence(timeout: 10))
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "im-before-real-right-swipe"; before.lifetime = .keepAlways; add(before)
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.45))
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow,
                    thenHoldForDuration: 0)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: conversation)],
            timeout: 5), .completed, "右滑完成后必须回到消息列表")
        let after = XCTAttachment(screenshot: app.screenshot())
        after.name = "im-after-real-right-swipe"; after.lifetime = .keepAlways; add(after)
        // 再进入缓存聊天页，从正文中间滑动，并覆盖带输入草稿的返回。
        for withKeyboard in [false, true] {
            conversation.tap()
            XCTAssertTrue(remoteDesktop.waitForExistence(timeout: 10))
            let composer = app.textViews["message-composer-text-view"]
            if withKeyboard {
                composer.tap()
                composer.typeText("Keep swipe draft")
            }
            let middle = app.coordinate(withNormalizedOffset: CGVector(dx: 0.2, dy: 0.35))
            let right = app.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.35))
            middle.press(forDuration: 0.05, thenDragTo: right, withVelocity: .slow,
                         thenHoldForDuration: 0)
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "hittable == true"), object: conversation)],
                timeout: 5), .completed)
            if withKeyboard {
                conversation.tap()
                XCTAssertTrue(remoteDesktop.waitForExistence(timeout: 10))
                XCTAssertEqual(composer.value as? String, "Keep swipe draft")
            }
        }
        #else
        throw XCTSkip("仅使用模拟器自有消息，不操作用户会话")
        #endif
    }

    func testPortraitIMStillNavigatesIntoChat() throws {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-landscape-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let conversation = app.buttons["im-conversation-im-test-peer"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        // 自己的入口无需进入私聊，好友页的按钮在消息列表中不应存在。
        let mine = app.buttons["im-my-computer"]
        XCTAssertTrue(mine.isHittable)
        XCTAssertEqual(mine.label, "我的电脑")
        XCTAssertFalse(app.buttons["chatRemoteDesktop"].exists)
        conversation.tap()
        XCTAssertTrue(app.buttons["chatRemoteDesktop"].waitForExistence(timeout: 15))
        XCTAssertFalse(mine.isHittable)
        XCTAssertEqual(app.buttons["chatRemoteDesktop"].label, "远程控制 横屏测试联系人")
        XCTAssertFalse(app.buttons["chatMoreMenu"].exists, "移除唯一排障项后收起更多菜单")
        XCTAssertFalse(conversation.isHittable)
        let detail = XCTAttachment(screenshot: app.screenshot())
        detail.name = "im-detail-status-and-header-background"
        detail.lifetime = .keepAlways
        add(detail)
    }

    @MainActor func testHistoryKeepsVisibleMessageDuringIMDelivery() { checkReadingPosition(studio: false) }
    @MainActor func testHistoryKeepsVisibleMessageDuringStudioDelivery() { checkReadingPosition(studio: true) }

    // A full suffix must not evict its first row while the reader is away from the bottom.
    @MainActor private func checkReadingPosition(studio: Bool) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        if studio { app.launchArguments += ["--owned-studio-contacts", "--studio-large-history", "--studio-disk-history"] }
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_REVERSE_INCOMING"] = "1"
        app.launch()
        defer { app.terminate() }
        let chat = app.buttons[studio ? "im-recent-studio/fixture-mac/owned" : "im-conversation-im-test-peer"]
        XCTAssertTrue(chat.waitForExistence(timeout: 12))
        chat.tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 8))
        let from = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.35))
        let to = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.66))
        from.press(forDuration: 0.2, thenDragTo: to, withVelocity: .slow, thenHoldForDuration: 0.5)
        // The accessibility snapshot can lag behind the pan callback by one turn.
        // Wait for the actual reading state before capturing the reference frame.
        let reading = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "history"),
            object: app.staticTexts["owned-private-reading-mode"])
        XCTAssertEqual(XCTWaiter.wait(for: [reading], timeout: 4), .completed)
        let label = studio ? "工作站消息 2993" : "IM 历史消息 2537"
        let row = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@",label)).firstMatch
        XCTAssertTrue(row.isHittable)
        let y = row.frame.midY
        app.buttons["owned-history-incoming"].tap()
        let latest = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "OWNED AFTER REVERSE INCOMING")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 6))
        XCTAssertEqual(row.frame.midY, y, accuracy: 3, "Incoming message moved the reading position")
        timeline.swipeUp()
        XCTAssertTrue(latest.isHittable)
    }

    @MainActor func testIMTypingWithStudioDelivery() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test", "--owned-studio-contacts",
                               "--studio-large-history", "--studio-disk-history"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_REVERSE_INCOMING"] = "1"
        app.launch()
        defer { app.terminate() }
        let recent = app.buttons["im-recent-studio/fixture-mac/owned"]
        XCTAssertTrue(recent.waitForExistence(timeout: 12))
        let chat = app.buttons["im-conversation-im-test-peer"]
        XCTAssertTrue(chat.waitForExistence(timeout: 10))
        chat.tap()
        let editor = app.textViews["message-composer-text-view"]
        XCTAssertTrue(editor.waitForExistence(timeout: 6))
        editor.tap()
        // A new reply arrives while the portrait list is covered. Keep the
        // editor live and show the latest preview immediately on return.
        editor.typeText("Keep typing")
        app.buttons["owned-history-incoming"].tap()
        editor.typeText(" while Studio syncs")
        XCTAssertEqual(editor.value as? String, "Keep typing while Studio syncs")
        app.buttons["返回会话列表"].firstMatch.tap()
        XCTAssertTrue(chat.waitForExistence(timeout: 6))
        let updated = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", "OWNED AFTER REVERSE INCOMING"), object: recent)
        XCTAssertEqual(XCTWaiter.wait(for: [updated], timeout: 4), .completed)
    }

    func testLargeIMConversationShowsOnlyRenderedRecentPage() throws {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let conversation = app.buttons["im-conversation-im-test-peer"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        conversation.tap()

        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 15))
        XCTAssertTrue(latest.isHittable)
        let renderedRows = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息"))
        XCTAssertLessThanOrEqual(renderedRows.count, 20,
                                 "未翻页的 IM 时间线只能排版最近一页")
        let editor = app.textViews["message-composer-text-view"]
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        editor.tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        let latestAboveComposer = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            latest.frame.maxY <= editor.frame.minY && latest.isHittable
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [latestAboveComposer], timeout: 5), .completed,
                       "键盘弹出后最新消息不能被半透明输入栏挡住")
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "im-latest-above-material-composer-and-keyboard"
        capture.lifetime = .keepAlways
        add(capture)

        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 5))
        // Use the timeline's trailing padding, outside text, dates and media controls.
        timeline.coordinate(withNormalizedOffset: CGVector(dx: 0.98, dy: 0.2)).tap()
        let keyboardHidden = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: app.keyboards.firstMatch)
        XCTAssertEqual(XCTWaiter.wait(for: [keyboardHidden], timeout: 5), .completed)
        let earlier = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2504")).firstMatch
        for _ in 0..<8 where !earlier.exists { timeline.swipeDown() }
        let paged = XCTAttachment(screenshot: app.screenshot())
        paged.name = "im-older-page-loaded-without-empty-viewport"
        paged.lifetime = .keepAlways
        add(paged)
        XCTAssertTrue(earlier.waitForExistence(timeout: 5),
                      "到达已加载页顶部后应开放上一页")
        app.buttons["返回会话列表"].tap()
        XCTAssertTrue(conversation.waitForExistence(timeout: 5))
        XCTAssertTrue(conversation.isHittable, "返回后会话列表应恢复交互")
    }

    @MainActor func testFastHistorySwipeWithExpandedHistory() throws {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_EXPANDED_PAGES"] = "1"
        app.launch()
        let conversation = app.buttons["im-conversation-im-test-peer"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        conversation.tap()
        XCTAssertTrue(app.staticTexts["im-history-expanded-ready"]
            .waitForExistence(timeout: 15))

        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 15))
        let timeline = app.scrollViews["im-message-timeline"]
        let laidOutRows = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 "))
        XCTAssertGreaterThanOrEqual(laidOutRows.count, 160,
                                    "长列表手势测试需要先打开足够多的历史页")
        timeline.swipeDown(velocity: .fast)
        let afterSwipe = XCTAttachment(screenshot: app.screenshot())
        afterSwipe.name = "im-fast-history-swipe-after-gesture"
        afterSwipe.lifetime = .keepAlways
        add(afterSwipe)
        Thread.sleep(forTimeInterval: 1.5)
        let inFlightShot = XCTAttachment(screenshot: app.screenshot())
        inFlightShot.name = "im-fast-history-swipe-after-1p5s"
        inFlightShot.lifetime = .keepAlways
        add(inFlightShot)
        Thread.sleep(forTimeInterval: 2.0)
        let afterSettling = XCTAttachment(screenshot: app.screenshot())
        afterSettling.name = "im-fast-history-swipe-after-3p5s"
        afterSettling.lifetime = .keepAlways
        add(afterSettling)
        timeline.swipeUp(velocity: .slow)
        timeline.swipeDown(velocity: .slow)
        let afterBothDirections = XCTAttachment(screenshot: app.screenshot())
        afterBothDirections.name = "im-history-after-slow-up-and-down"
        afterBothDirections.lifetime = .keepAlways
        add(afterBothDirections)
        XCTAssertTrue(timeline.exists)
    }

    @MainActor func testCollapsedPrivateToolRunDoesNotTrapFurtherHistoryGestures() {
        assertCollapsedPrivateHistoryCanBeBrowsed(shortPage: false)
    }

    @MainActor func testProfileOwnedPrivateHistoryScrolling() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_IM_HISTORY_COLLAPSED_TOOLS"] = "1"
        app.launchEnvironment["MAICHAT_IM_HISTORY_PROFILE"] = "1"
        app.launch(); defer { app.terminate() }
        XCTAssertTrue(app.staticTexts["im-history-page-count"].waitForExistence(timeout: 20))
        Thread.sleep(forTimeInterval: 8) // Let the targeted CLI profiler attach to this process.
        app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 10))
        for _ in 0..<12 { timeline.swipeDown(velocity: .fast) }
        for _ in 0..<4 { timeline.swipeUp(velocity: .fast); timeline.swipeDown(velocity: .fast) }
        let shot = XCTAttachment(screenshot: app.screenshot()); shot.name = "owned-private-history-profile"
        shot.lifetime = .keepAlways; add(shot)
    }

    @MainActor func testShortPreparedPrivatePageDoesNotRelockTheBrowseGesture() {
        assertCollapsedPrivateHistoryCanBeBrowsed(shortPage: true)
    }

    @MainActor func testOnePanCrossesSeveralFoldedPages() {
        assertCollapsedPrivateHistoryCanBeBrowsed(shortPage: false, longRun: true)
    }

    @MainActor private func assertCollapsedPrivateHistoryCanBeBrowsed(shortPage: Bool, longRun: Bool = false) {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launchEnvironment["MAICHAT_IM_HISTORY_COLLAPSED_TOOLS"] = "1"
        app.launchEnvironment["MAICHAT_HISTORY_TRACE"] = "1"
        if shortPage { app.launchEnvironment["MAICHAT_IM_HISTORY_SHORT_PREPEND"] = "1" }
        if longRun { app.launchEnvironment["MAICHAT_IM_LONG_FOLDED_RUN"] = "1" }
        app.launch(); defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        XCTAssertEqual(count.label, "IM 已加载 20 条")
        XCTAssertEqual(count.value as? String, longRun ? "86" : shortPage ? "64" : "46",
                       "The whole run must occupy just one slot in the first page")
        app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 10))
        // Keep the first finger down through the actual SQL completion. Polling
        // count between fast flicks can inadvertently consume the browse pan.
        timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.08)).press(forDuration: 0.05,
            thenDragTo: timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.95)),
            withVelocity: .slow, thenHoldForDuration: 1.5)
        // One gesture must pass the whole run and expose older text.
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = "collapsed-first-pan"; shot.lifetime = .keepAlways; add(shot)
        XCTAssertEqual(count.label, "IM 已加载 40 条")
        let header = app.buttons.matching(NSPredicate(format: "label CONTAINS %@",
            longRun ? "Shell 执行 67 次" : "Shell 执行 27 次")).firstMatch
        XCTAssertTrue(header.isHittable)
        XCTAssertGreaterThan(header.frame.minY, timeline.frame.minY + 40)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@",
            longRun ? "IM 历史消息 2463\n" : "IM 历史消息 2503\n")).firstMatch.isHittable,
                      "The first drag must expose ordinary content above the folded run")
    }

    @MainActor func testPrivateDatabaseHistoryCanActuallyBrowseThePreparedPage() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launch(); defer { app.terminate() }
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        app.buttons["im-conversation-im-test-peer"].tap()
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertTrue(timeline.waitForExistence(timeout: 10))
        for _ in 0..<16 where count.label == "IM 已加载 20 条" { timeline.swipeDown(velocity: .fast) }
        XCTAssertEqual(count.label, "IM 已加载 40 条")
        let original = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2524\n")).firstMatch
        XCTAssertTrue(original.exists)
        let y = original.frame.minY
        let start = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.25))
        let end = timeline.coordinate(withNormalizedOffset: .init(dx: 0.5, dy: 0.65))
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow, thenHoldForDuration: 0)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "actual-private-second-pan"; screenshot.lifetime = .keepAlways; add(screenshot)
        XCTAssertGreaterThan(original.frame.minY, y + 30,
                             "The actual private IM row must move on the next pan, not only the standalone reader fixture")
        XCTAssertEqual(count.label, "IM 已加载 40 条", "Browsing a prepared page cannot immediately fetch another")
    }

    @MainActor func testDatabaseHistoryLoadsOnePageAtTop() throws {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-large-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_HISTORY_DATABASE"] = "1"
        app.launch()
        let count = app.staticTexts["im-history-page-count"]
        XCTAssertTrue(count.waitForExistence(timeout: 20))
        let conversation = app.buttons["im-conversation-im-test-peer"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 15))
        conversation.tap()
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 15))
        XCTAssertEqual(count.label, "IM 已加载 20 条")

        let timeline = app.scrollViews.element(boundBy: 0)
        for _ in 0..<12 where count.label == "IM 已加载 20 条" {
            timeline.swipeDown(velocity: .fast)
        }
        Thread.sleep(forTimeInterval: 2.0)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "im-database-history-one-page-trigger-\(count.label)"
        capture.lifetime = .keepAlways
        add(capture)
        guard let number = Int(count.label.split(separator: " ").dropLast().last ?? "") else {
            XCTFail("历史页数未显示：\(count.label)")
            return
        }
        XCTAssertGreaterThan(number, 20, "必须至少到达顶部并读取一页数据库消息")
        XCTAssertLessThanOrEqual(number, 40,
                                 "只触发一次顶部翻页后不能由行 onAppear 连锁翻完数据库")
        XCTAssertFalse(app.buttons["im-load-earlier"].exists)
        XCTAssertFalse(app.buttons["加载更早消息"].exists)

    }

    func testSearchHitKeepsIMHistoryWindowBoundedAndReturnsToLatest() throws {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-search-focus-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        let target = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 100")).firstMatch
        XCTAssertTrue(target.waitForExistence(timeout: 15))
        let renderedRows = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息"))
        XCTAssertLessThanOrEqual(renderedRows.count, 10,
                                 "搜索旧消息不能把之后的数千条历史同时交给列表")
        let focused = XCTAttachment(screenshot: app.screenshot())
        focused.name = "im-search-hit-bounded-window"
        focused.lifetime = .keepAlways
        add(focused)

        let latestButton = app.buttons["回到最新消息"]
        XCTAssertTrue(latestButton.waitForExistence(timeout: 5))
        latestButton.tap()
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "IM 历史消息 2543")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 10))
        XCTAssertTrue(latest.isHittable)
    }

    func testToolCallsDoNotExposeReasoningContent() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--transcript-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let tools = app.buttons.matching(
            NSPredicate(format: "label CONTAINS %@", "工具调用 8 次"))
        XCTAssertFalse(app.buttons.matching(
            NSPredicate(format: "label CONTAINS %@", "思考过程")).firstMatch.exists)
        XCTAssertTrue(tools.firstMatch.waitForExistence(timeout: 15))
        XCTAssertEqual(tools.count, 1)
        XCTAssertFalse(app.staticTexts["检查视频"].exists)
        let answer = app.staticTexts["处理完成，结果已经准备好。"]
        XCTAssertTrue(answer.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(answer.frame.minY, tools.firstMatch.frame.maxY)
    }

    func testVideoAttachmentAppearsAsPlayableMessageCard() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--video-bubble-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let bubble = app.buttons["agent-video-bubble"]
        XCTAssertTrue(bubble.waitForExistence(timeout: 15))
        XCTAssertTrue(app.staticTexts["ffplay-sample.mp4"].exists)
        bubble.tap()
        XCTAssertTrue(app.buttons["ffplay-close"].waitForExistence(timeout: 15))
        app.buttons["ffplay-close"].tap()
        XCTAssertTrue(bubble.waitForExistence(timeout: 3))
    }

    func testMentionedVideoFileOpensFromMessageBubble() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--text-media-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let bubble = app.buttons["agent-text-video-bubble"]
        XCTAssertTrue(bubble.waitForExistence(timeout: 15))
        XCTAssertTrue(bubble.label.contains("ffplay-sample.mp4"))
        XCTAssertGreaterThan(bubble.frame.height, 140,
                             "正文中的视频也应显示缩略图卡片，而不是一行文件名")
        bubble.tap()
        XCTAssertTrue(app.buttons["ffplay-close"].waitForExistence(timeout: 15))
        app.buttons["ffplay-close"].tap()
    }

    @MainActor func testSessionSwipeStartingOnImageDoesNotOpenPreview() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-fullscreen-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IMAGE_ZOOM_ANCHOR_TEST"] = "1"
        app.launch()
        defer { app.terminate() }
        let bubble = app.buttons["remote-im-message-image"].firstMatch
        let preview = app.images["agent-image-preview"]
        XCTAssertTrue(bubble.waitForExistence(timeout: 20))
        func waitForImageToBeReady() {
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "enabled == true AND hittable == true"),
                object: bubble)], timeout: 6), .completed)
        }
        func imageEdge() -> XCUICoordinate {
            // 正常消息缩略图从 x=24 开始；在其内部、侧滑有效的左侧 32 pt 内起拖。
            XCTAssertLessThan(bubble.frame.minX, 30)
            return app.coordinate(withNormalizedOffset: .zero).withOffset(
                CGVector(dx: 28, dy: bubble.frame.midY))
        }
        for index in 0..<6 {
            waitForImageToBeReady()
            let to = app.coordinate(withNormalizedOffset: .zero).withOffset(
                CGVector(dx: 110, dy: bubble.frame.midY))
            imageEdge().press(forDuration: 0.05, thenDragTo: to, withVelocity: .slow,
                              thenHoldForDuration: 0.6)
            XCTAssertFalse(preview.exists,
                           "第 \(index + 1) 次从图片上短拖回弹，不能把松手当作打开图片")
            XCTAssertFalse(app.buttons["ai-session-return"].exists)
        }
        waitForImageToBeReady()
        let to = app.coordinate(withNormalizedOffset: .zero).withOffset(
            CGVector(dx: app.frame.width * 0.88, dy: bubble.frame.midY))
        imageEdge().press(forDuration: 0.05, thenDragTo: to, withVelocity: .slow,
                          thenHoldForDuration: 0.6)
        let back = app.buttons["ai-session-return"]
        XCTAssertTrue(back.waitForExistence(timeout: 5))
        XCTAssertFalse(preview.exists, "从图片上长拖打开目录，也不能打开预览")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "enabled == true AND hittable == true"),
            object: app.buttons["新对话"])], timeout: 6), .completed)
        back.tap()
        waitForImageToBeReady()
        let closed = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        closed.name = "image-origin-session-swipe-no-preview"
        closed.lifetime = .keepAlways
        add(closed)
        bubble.tap()
        XCTAssertTrue(preview.waitForExistence(timeout: 5), "停稳后的明确点击必须恢复")
        preview.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: preview)], timeout: 5), .completed)
        waitForImageToBeReady()
        #else
        throw XCTSkip("仅模拟器内存图片，不改变用户消息或媒体")
        #endif
    }

    func testImageZoomReturnsToTheCurrentThumbnail() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-fullscreen-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IMAGE_ZOOM_ANCHOR_TEST"] = "1"
        app.launch()
        defer { app.terminate() }
        let bubble = app.buttons["remote-im-message-image"].firstMatch
        XCTAssertTrue(bubble.waitForExistence(timeout: 20))
        let tabs = ["消息", "云盘", "创作中心", "好友列表", "我的"].map { app.buttons[$0] }
        for tab in tabs { XCTAssertTrue(tab.isHittable) }
        Thread.sleep(forTimeInterval: 0.5) // 等图片固有尺寸完成正常布局。
        for index in 0..<2 {
            let source = bubble.frame
            bubble.tap()
            let preview = app.images["agent-image-preview"]
            XCTAssertTrue(preview.waitForExistence(timeout: 5))
            XCTAssertFalse(app.buttons["关闭图片预览"].exists)
            XCTAssertFalse(app.statusBars.firstMatch.exists)
            for tab in tabs { XCTAssertFalse(tab.isHittable, "全屏图片必须覆盖主界面导航") }
            let expanded = XCTAttachment(screenshot: app.screenshot())
            expanded.name = "ios-image-expanded-\(index)"
            expanded.lifetime = .keepAlways
            add(expanded)
            preview.tap()
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "exists == false"), object: preview)], timeout: 5), .completed)
            XCTAssertTrue(bubble.isHittable)
            let closedSnapshot = XCTAttachment(screenshot: app.screenshot())
            closedSnapshot.name = "root-after-image-close-before-navigation"
            closedSnapshot.lifetime = .keepAlways
            add(closedSnapshot)
            for tab in tabs {
                XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                    predicate: NSPredicate(format: "hittable == true"), object: tab)], timeout: 5), .completed,
                    "等待关闭动画和原生模态焦点释放后，主导航必须恢复")
            }
            XCTAssertEqual(bubble.frame.minX, source.minX, accuracy: 2)
            XCTAssertEqual(bubble.frame.minY, source.minY, accuracy: 2)
            XCTAssertEqual(bubble.frame.width, source.width, accuracy: 2)
            XCTAssertEqual(bubble.frame.height, source.height, accuracy: 2)
            let returned = XCTAttachment(screenshot: app.screenshot())
            returned.name = "ios-image-returned-\(index)"
            returned.lifetime = .keepAlways
            add(returned)
        }
    }

    @MainActor func testImagePreviewShowsThumbnailWhileFullImageDecodeIsDelayed() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-fullscreen-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IMAGE_ZOOM_ANCHOR_TEST"] = "1"
        app.launchEnvironment["MAICHAT_IMAGE_PREVIEW_DELAY_TEST"] = "1"
        app.launch()
        defer { app.terminate(); XCUIDevice.shared.orientation = .portrait }
        let bubble = app.buttons["remote-im-message-image"].firstMatch
        XCTAssertTrue(bubble.waitForExistence(timeout: 20))

        func attach(_ screenshot: XCUIScreenshot, _ name: String) {
            let attachment = XCTAttachment(screenshot: screenshot)
            attachment.name = name
            attachment.lifetime = .keepAlways
            add(attachment)
        }

        // 和现有播放器像素回归一样先按窗口点坐标归一化截图，再明确处理 RGBA/BGRA。
        // UIImageView 的 AX 元素即使没有 image 仍可 exists，不能把它当作图片已显示的证据。
        func coverage(_ screenshot: XCUIScreenshot, rect: CGRect) throws -> (blue: Double, yellow: Double) {
            let window = app.frame
            let format = UIGraphicsImageRendererFormat()
            format.scale = 1
            format.preferredRange = .standard
            let normalized = UIGraphicsImageRenderer(size: window.size, format: format).image { _ in
                screenshot.image.draw(in: CGRect(origin: .zero, size: window.size))
            }
            let image = try XCTUnwrap(normalized.cgImage)
            let raw = try XCTUnwrap(image.dataProvider?.data)
            XCTAssertEqual(image.bitsPerComponent, 8)
            XCTAssertEqual(image.bitsPerPixel, 32)
            let littleEndian = image.bitmapInfo.contains(.byteOrder32Little)
            let alphaFirst = image.alphaInfo == .premultipliedFirst || image.alphaInfo == .first ||
                image.alphaInfo == .noneSkipFirst
            let red = alphaFirst ? (littleEndian ? 2 : 1) : (littleEndian ? 3 : 0)
            let green = alphaFirst ? (littleEndian ? 1 : 2) : (littleEndian ? 2 : 1)
            let blue = alphaFirst ? (littleEndian ? 0 : 3) : (littleEndian ? 1 : 2)
            let pixels = raw as Data
            let left = max(0, Int((rect.minX - window.minX) * CGFloat(image.width) / window.width))
            let right = min(image.width, Int((rect.maxX - window.minX) * CGFloat(image.width) / window.width))
            let top = max(0, Int((rect.minY - window.minY) * CGFloat(image.height) / window.height))
            let bottom = min(image.height, Int((rect.maxY - window.minY) * CGFloat(image.height) / window.height))
            guard left < right, top < bottom else {
                XCTFail("像素采样区域必须位于窗口内"); return (0, 0)
            }
            var samples = 0, blueSamples = 0, yellowSamples = 0
            for y in stride(from: top, to: bottom, by: 3) {
                for x in stride(from: left, to: right, by: 3) {
                    let offset = y * image.bytesPerRow + x * 4
                    guard offset + 3 < pixels.count else { continue }
                    let r = Int(pixels[offset + red]), g = Int(pixels[offset + green])
                    let b = Int(pixels[offset + blue])
                    samples += 1
                    if b > 150, b - r > 80, b - g > 60 { blueSamples += 1 }
                    if r > 180, g > 130, b < 100 { yellowSamples += 1 }
                }
            }
            return (Double(blueSamples) / Double(max(samples, 1)),
                    Double(yellowSamples) / Double(max(samples, 1)))
        }

        // 只等待原消息缩略图，不等待全图 loader；否则无法覆盖首次冷读的黑屏窗口。
        let thumbnailDeadline = Date().addingTimeInterval(8)
        var thumbnailCapture = app.screenshot()
        var thumbnailPixels = try coverage(thumbnailCapture, rect: bubble.frame.insetBy(
            dx: bubble.frame.width * 0.12, dy: bubble.frame.height * 0.12))
        while thumbnailPixels.blue < 0.55 && Date() < thumbnailDeadline {
            Thread.sleep(forTimeInterval: 0.1)
            thumbnailCapture = app.screenshot()
            thumbnailPixels = try coverage(thumbnailCapture, rect: bubble.frame.insetBy(
                dx: bubble.frame.width * 0.12, dy: bubble.frame.height * 0.12))
        }
        attach(thumbnailCapture, "image-preview-source-thumbnail")
        XCTAssertGreaterThan(thumbnailPixels.blue, 0.55, "先确认消息里真实显示了蓝底缩略图")
        XCTAssertGreaterThan(thumbnailPixels.yellow, 0.05, "合成原图的黄色竖条应进入消息缩略图")

        let preview = app.images["agent-image-preview"]
        let pager = app.otherElements["local-media-pager"]
        for attempt in 1...2 {
            XCTAssertTrue(bubble.isHittable)
            let openingStarted = ProcessInfo.processInfo.systemUptime
            bubble.tap()
            // 等待容器而不是已解码图片；否则会跳过要检测的黑底冷加载窗口。
            XCTAssertTrue(pager.waitForExistence(timeout: 1))
            let cold = app.screenshot()
            let elapsed = ProcessInfo.processInfo.systemUptime - openingStarted
            attach(cold, "image-preview-cold-decode-\(attempt)")
            let timing = XCTAttachment(string: "attempt=\(attempt) captureSeconds=\(elapsed) window=\(app.frame)")
            timing.name = "image-preview-cold-timing-\(attempt)"
            timing.lifetime = .keepAlways
            add(timing)
            XCTAssertLessThan(elapsed, 2.8, "必须在三秒全图延迟结束前采样，不能等待清晰图掩盖黑屏")
            let center = CGRect(x: app.frame.minX + app.frame.width * 0.15,
                                y: app.frame.midY - app.frame.height * 0.08,
                                width: app.frame.width * 0.7, height: app.frame.height * 0.16)
            let pixels = try coverage(cold, rect: center)
            XCTAssertGreaterThan(pixels.blue, 0.55, "冷解码期间必须实际显示原消息缩略图，不能只有黑屏 UIImageView")
            XCTAssertGreaterThan(pixels.yellow, 0.05, "冷解码期间保留同一张合成图片的黄色竖条")
            XCTAssertFalse(app.activityIndicators.allElementsBoundByIndex.contains { $0.exists && $0.isHittable },
                           "已有缩略图时不应覆盖黑屏 spinner")
            XCTAssertTrue(preview.exists)
            preview.tap()
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "exists == false"), object: preview)], timeout: 5), .completed)
            XCTAssertTrue(bubble.isHittable)
            attach(app.screenshot(), "image-preview-returned-to-thumbnail-\(attempt)")
        }
        #else
        throw XCTSkip("仅模拟器合成图片和显式解码延迟，不读取真实图片或请求网络")
        #endif
    }

    func testImagePreviewUsesTheWholeScreen() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-fullscreen-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let preview = app.images["agent-image-preview"]
        XCTAssertTrue(preview.waitForExistence(timeout: 15))
        XCTAssertFalse(app.buttons["关闭图片预览"].exists,
                        "点击图片即可回缩，不再显示多余的关闭按钮")
        XCTAssertFalse(app.statusBars.firstMatch.exists,
                       "Full-screen image preview must hide the system status bar")
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "ios-image-fullscreen"
        capture.lifetime = .keepAlways
        add(capture)
    }

    func testIMImagePreviewCoversTheBottomOfTheWindow() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-image-fullscreen-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let open = app.buttons["remote-im-message-image"]
        XCTAssertTrue(open.waitForExistence(timeout: 15))
        for _ in 0..<3 where !open.isHittable { app.swipeUp() }
        XCTAssertTrue(open.isHittable)
        XCTAssertGreaterThan(open.frame.minY, app.frame.height * 0.1,
                             "The source bubble must be scrolled away from the top")
        let sourceCapture = XCTAttachment(screenshot: app.screenshot())
        sourceCapture.name = "im-image-source-after-scroll"
        sourceCapture.lifetime = .keepAlways
        add(sourceCapture)
        open.tap()
        let preview = app.images["remote-im-image-preview"]
        XCTAssertTrue(preview.waitForExistence(timeout: 15))
        assertMediaHasNoTitle(app)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "im-image-modal-covers-window"
        capture.lifetime = .keepAlways
        add(capture)
        // 会话页底部之外也应属于图片预览，点击此处能关闭预览。
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.1, dy: 0.93)).tap()
        let closed = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: preview)
        XCTAssertEqual(XCTWaiter.wait(for: [closed], timeout: 5), .completed)
        XCTAssertEqual(app.staticTexts["im-source-frame-state"].label, "有效",
                       "The real IM image bubble must supply its current window frame")
        open.tap()
        XCTAssertTrue(preview.waitForExistence(timeout: 5))
        // 顶部状态栏原本所在的位置也必须由图片预览接管。
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.1, dy: 0.03)).tap()
        let closedFromTop = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: preview)
        XCTAssertEqual(XCTWaiter.wait(for: [closedFromTop], timeout: 5), .completed)
    }

    func testFfplayVideoPopupCanPauseSeekAndClose() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let pause = app.buttons["ffplay-pause"]
        XCTAssertTrue(pause.waitForExistence(timeout: 20))
        XCTAssertTrue(app.buttons["ffplay-share"].exists)
        XCTAssertTrue(app.buttons["ffplay-save"].exists)
        let speed = app.buttons["ffplay-speed"]
        XCTAssertTrue(speed.exists)
        speed.tap()
        XCTAssertTrue(app.buttons["ffplay-speed-0.5"].isHittable)
        XCTAssertFalse(app.alerts.firstMatch.exists)
        app.buttons["ffplay-speed-0.5"].tap()
        XCTAssertTrue(speed.label.contains("0.5"))
        pause.tap()
        XCTAssertTrue(app.buttons["ffplay-close"].isHittable)
        app.sliders["ffplay-seek"].adjust(toNormalizedSliderPosition: 0.5)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "ios-ffplay-metal-video"
        capture.lifetime = .keepAlways
        add(capture)
        app.buttons["ffplay-close"].tap()
        XCTAssertFalse(app.buttons["ffplay-close"].waitForExistence(timeout: 3))
    }

    func testSeekSliderKeepsTargetWhilePlaybackClockIsPending() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-seek-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_FFPLAY_TEST_SEEK_DELAY_MS"] = "4000"
        app.launch()
        defer { app.terminate() }
        let time = app.staticTexts["ffplay-time"]
        let slider = app.sliders["ffplay-seek"]
        let pause = app.buttons["ffplay-pause"]
        XCTAssertTrue(time.waitForExistence(timeout: 25))
        // 自动收起后先轻点唤出再读时间；进度回归不能依赖控件始终覆盖画面。
        let metadataDeadline = Date().addingTimeInterval(15)
        while Date() < metadataDeadline {
            if !time.exists { app.images["ffplay-video-surface"].tap() }
            if time.exists && time.label.contains(" / 0:20") { break }
            Thread.sleep(forTimeInterval: 0.2)
        }
        XCTAssertTrue(time.exists && time.label.contains(" / 0:20"))
        func percent() throws -> Double {
            let text = try XCTUnwrap(slider.value as? String)
            return try XCTUnwrap(Double(text.filter { $0.isNumber || $0 == "." }))
        }
        func checkTarget(_ fraction: CGFloat, name: String, allowsPlaybackProgress: Bool = false) throws {
            slider.adjust(toNormalizedSliderPosition: fraction)
            let expected = Double(fraction) * 100
            for _ in 0..<3 {
                Thread.sleep(forTimeInterval: 0.25)
                if allowsPlaybackProgress {
                    XCTAssertGreaterThanOrEqual(try percent(), expected - 3,
                        "播放恢复后允许正常前进，禁止退回旧位置")
                } else {
                    XCTAssertEqual(try percent(), expected, accuracy: 3,
                                   "松手后旧时钟不得把滑块拉回旧位置")
                }
            }
            let capture = XCTAttachment(screenshot: app.screenshot())
            capture.name = name
            capture.lifetime = .keepAlways
            add(capture)
            Thread.sleep(forTimeInterval: 4.2)
        }
        pause.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "播放视频"),
            object: pause)], timeout: 5), .completed)
        try checkTarget(0.75, name: "ios-pending-forward-slider")
        try checkTarget(0.25, name: "ios-pending-backward-slider")
        pause.tap()
        try checkTarget(0.60, name: "ios-pending-playing-slider", allowsPlaybackProgress: true)
        XCTAssertGreaterThan(try percent(), 60,
                             "新时钟生效后必须继续跟随播放，不能永久钉住滑块")
    }

    func testAgentCanSeekPlayingVideoToAnAbsoluteSecond() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-seek-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let playbackTime = app.staticTexts["ffplay-time"]
        XCTAssertTrue(playbackTime.waitForExistence(timeout: 20))
        let ready = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", " / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 15), .completed)
        app.buttons["agent-seek-six-seconds"].tap()
        XCTAssertTrue(app.buttons["定位已受理"].waitForExistence(timeout: 5))
        let sought = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:0[6-8] / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [sought], timeout: 5), .completed,
                       "Agent seek must change the actual playback clock")
    }

    func testAgentCanOpenVideoFromAnAbsoluteSecond() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-start-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let playbackTime = app.staticTexts["ffplay-time"]
        XCTAssertTrue(playbackTime.waitForExistence(timeout: 20))
        func readSourceSecond() throws -> Int {
            if !playbackTime.exists {
                app.images["ffplay-video-surface"].tap()
                XCTAssertTrue(playbackTime.waitForExistence(timeout: 3))
            }
            let clock = playbackTime.label.components(separatedBy: " / ")[0]
            let parts = clock.split(separator: ":").compactMap { Int($0) }
            guard parts.count == 2 else {
                throw NSError(domain: "MaiChatPlaybackUITest", code: 1,
                              userInfo: [NSLocalizedDescriptionKey: "Unexpected playback time: \(clock)"])
            }
            return parts[0] * 60 + parts[1]
        }
        // 首帧正确不足以证明起播稳定；连续采样实际播放时间，覆盖随后几秒反复回起点。
        // XCTest 等待启动空闲时播放已在继续，不能要求首次 AX 查询仍恰好停在第 6–8 秒。
        let initial = try readSourceSecond()
        XCTAssertGreaterThanOrEqual(initial, 6, "不得从请求起点之前播放")
        var previous = initial
        let deadline = Date().addingTimeInterval(6)
        while Date() < deadline {
            let current = try readSourceSecond()
            XCTAssertGreaterThanOrEqual(current, previous, "起播后真实播放时间不能反复退回起点")
            previous = current
            Thread.sleep(forTimeInterval: 0.4)
        }
        XCTAssertGreaterThanOrEqual(previous - initial, 3, "指定起点后必须持续播放")
    }

    func testAgentOpenedDockedVideoCanReplayAndStartOver() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-agent-dock-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let result = app.staticTexts["agent-command-result"]
        XCTAssertTrue(result.waitForExistence(timeout: 20))
        let opened = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "Agent 已打开视频"), object: result)
        XCTAssertEqual(XCTWaiter.wait(for: [opened], timeout: 15), .completed)
        let playbackTime = app.staticTexts["ffplay-time"]
        let advanced = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:0[2-5] / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [advanced], timeout: 15), .completed)
        app.buttons["agent-replay"].tap()
        let replayed = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:0[0-1] / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [replayed], timeout: 5), .completed)
        let advancedAgain = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:0[2-5] / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [advancedAgain], timeout: 10), .completed)
        app.buttons["agent-start-over"].tap()
        let startedOver = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:0[0-1] / 0:20"),
            object: playbackTime)
        XCTAssertEqual(XCTWaiter.wait(for: [startedOver], timeout: 5), .completed)
    }

    func testAgentOpenedDockedVideoCanChangeSoundTouchTempo() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-agent-dock-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let opened = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label == %@", "Agent 已打开视频"),
            object: app.staticTexts["agent-command-result"])
        XCTAssertEqual(XCTWaiter.wait(for: [opened], timeout: 20), .completed)
        let speed = app.buttons["ffplay-speed"]
        XCTAssertTrue(speed.waitForExistence(timeout: 15))
        app.buttons["agent-speed-half"].tap()
        let half = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", "0.5"), object: speed)
        XCTAssertEqual(XCTWaiter.wait(for: [half], timeout: 10), .completed)
        app.buttons["agent-speed-double"].tap()
        let double = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", "2.0"), object: speed)
        XCTAssertEqual(XCTWaiter.wait(for: [double], timeout: 10), .completed)
    }

    func testVoiceTranscriptionFloatsAboveDockedVideo() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--voice-docked-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let transcript = app.staticTexts["voice-transcript"]
        let cancel = app.buttons["voice-cancel"]
        let edit = app.buttons["voice-edit"]
        XCTAssertTrue(transcript.waitForExistence(timeout: 15))
        XCTAssertTrue(cancel.waitForExistence(timeout: 5))
        XCTAssertTrue(edit.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(cancel.frame.minY, transcript.frame.maxY)
        XCTAssertGreaterThan(edit.frame.minY, transcript.frame.maxY)
        let input = app.buttons["voice-test-input"]
        XCTAssertTrue(input.exists)
        // 转写内容居中，操作目标独立靠近长按点；以实际控件坐标验收两块的间距。
        XCTAssertLessThan(abs(transcript.frame.midY - app.frame.midY), 100)
        let cancelGap = cancel.frame.minY - transcript.frame.maxY
        let editGap = edit.frame.minY - transcript.frame.maxY
        XCTAssertGreaterThan(cancelGap, 60)
        XCTAssertGreaterThan(editGap, 60)
        let inputToActions = input.frame.minY - max(cancel.frame.maxY, edit.frame.maxY)
        XCTAssertGreaterThan(inputToActions, 40)
        XCTAssertLessThan(inputToActions, 220,
                          "取消和编辑与输入框要留出空间，仍可向上拖到")
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "voice-transcription-actions-above-composer"
        capture.lifetime = .keepAlways
        add(capture)
        input.tap()
        XCTAssertTrue(app.buttons["输入已触达"].exists,
                      "Topmost voice overlay must leave the bottom input touchable")
        cancel.tap()
        XCTAssertTrue(app.staticTexts["已取消"].exists)
        XCTAssertFalse(transcript.exists)
    }

    func testVoiceOverlayDismissKeepsConversationVisibleWithDockedVideo() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--voice-conversation-preview"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        if let videoPath = ProcessInfo.processInfo.environment["MAICHAT_VOICE_DESIGN_VIDEO"] {
            app.launchEnvironment["MAICHAT_VOICE_DESIGN_VIDEO"] = videoPath
        }
        app.launch()

        let transcript = app.staticTexts["voice-transcript"]
        XCTAssertTrue(transcript.waitForExistence(timeout: 15))
        let before = XCTAttachment(screenshot: app.screenshot())
        before.name = "voice-above-playing-video-and-conversation"
        before.lifetime = .keepAlways
        add(before)

        app.buttons["voice-cancel"].tap()
        XCTAssertFalse(transcript.exists)
        let latest = app.staticTexts.matching(
            NSPredicate(format: "label CONTAINS %@", "历史消息 79")).firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 5))
        let after = XCTAttachment(screenshot: app.screenshot())
        after.name = "conversation-visible-after-voice-overlay-dismiss"
        after.lifetime = .keepAlways
        add(after)
    }

    func testFfplaySaveKeepsPlayerAlive() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let save = app.buttons["ffplay-save"]
        XCTAssertTrue(save.waitForExistence(timeout: 20))
        save.tap()
        let status = app.staticTexts["ffplay-save-status"]
        XCTAssertTrue(status.waitForExistence(timeout: 20))
        XCTAssertEqual(status.label, "已保存到相册")
        XCTAssertTrue(app.buttons["ffplay-close"].exists,
                      "Saving must report a result without terminating the player")
    }

    // Switching input modes is an explicit action. Dictation and marked text
    // must not disable the leading button or replace an existing draft.
    @MainActor func testVoiceButtonStableWhileTypingIM() {
        checkVoiceButtonTyping(creator: false)
    }

    @MainActor func testVoiceButtonStableWhileTypingCreator() {
        checkVoiceButtonTyping(creator: true)
    }

    @MainActor private func checkVoiceButtonTyping(creator: Bool) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = creator ? ["--ai-ui-test"] : ["--ai-ui-test", "--im-message-retry-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        if !creator {
            let row = app.buttons["im-conversation-retry-peer"]
            XCTAssertTrue(row.waitForExistence(timeout: 12))
            row.tap()
        }
        let editor = app.textViews[creator ? "ai-composer" : "message-composer-text-view"].firstMatch
        let voice = app.buttons[creator ? "切换到按住转文字" : "切换到语音"].firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 10))
        editor.tap()
        XCTAssertTrue(voice.waitForExistence(timeout: 4))
        XCTAssertTrue(voice.isEnabled)
        let start = voice.frame
        let initialHeight = editor.frame.height
        // Compare the actual stroke at the top centre, away from the
        // caret and prompt. Keyboard focus must not alter its contrast.
        func border() throws -> UInt8 {
            let frame = editor.frame
            let image = try XCTUnwrap(app.screenshot().image.cgImage)
            let scale = CGFloat(image.width) / app.frame.width
            let region = CGRect(x: (frame.midX - 5) * scale, y: (frame.minY - 3) * scale,
                                width: 10 * scale, height: 7 * scale).integral
            let crop = try XCTUnwrap(image.cropping(to: region))
            var gray = [UInt8](repeating: 0, count: crop.width * crop.height)
            try gray.withUnsafeMutableBytes { bytes in
                let context = try XCTUnwrap(CGContext(data: bytes.baseAddress, width: crop.width,
                    height: crop.height, bitsPerComponent: 8, bytesPerRow: crop.width,
                    space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue))
                context.draw(crop, in: CGRect(x: 0, y: 0, width: crop.width, height: crop.height))
            }
            return try XCTUnwrap(gray.min())
        }
        let emptyBorder = try? border()
        let empty = XCTAttachment(screenshot: app.screenshot())
        empty.name = creator ? "creator-empty-input" : "im-empty-input"
        empty.lifetime = .keepAlways
        add(empty)
        editor.typeText("a")
        editor.typeText(XCUIKeyboardKey.delete.rawValue)
        editor.typeText("typing nihao 123")
        let shot = XCTAttachment(screenshot: app.screenshot())
        shot.name = creator ? "creator-typing" : "im-typing"
        shot.lifetime = .keepAlways
        add(shot)
        XCTAssertTrue(voice.isEnabled)
        XCTAssertEqual(voice.frame.minX, start.minX, accuracy: 1)
        XCTAssertEqual(editor.value as? String, "typing nihao 123")
        guard let emptyBorder, let typingBorder = try? border() else { return XCTFail("未取到边框") }
        print("composer stroke empty=\(emptyBorder) typing=\(typingBorder)")
        XCTAssertEqual(Int(typingBorder), Int(emptyBorder), accuracy: 3)
        // A height change must still grow the native editor without scheduling
        // a measurement on every same-line key.
        let suffix = String(repeating: "abcdefgh", count: 7)
        editor.typeText(suffix)
        let grew = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            MainActor.assumeIsolated { editor.frame.height > initialHeight + 2 }
        }, object: editor)
        XCTAssertEqual(XCTWaiter.wait(for: [grew], timeout: 4), .completed)
        XCTAssertTrue(voice.isEnabled)
        voice.tap()
        let keyboard = app.buttons["切换到键盘"].firstMatch
        XCTAssertTrue(keyboard.waitForExistence(timeout: 3))
        keyboard.tap()
        XCTAssertTrue(editor.waitForExistence(timeout: 3))
        XCTAssertEqual(editor.value as? String, "typing nihao 123" + suffix)
    }

    func testComposerAcceptsTypingWithoutSendButton() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let editor = app.descendants(matching: .any).matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        XCTAssertFalse(app.buttons["发送"].exists)
        editor.tap()
        editor.typeText("UI composer check")
        XCTAssertFalse(app.buttons["ai-send-draft"].exists, "输入文字后也不显示发送箭头")
        XCTAssertTrue(app.buttons["展开更多功能"].isEnabled)
        app.buttons["对话列表"].tap()
        XCTAssertTrue(app.staticTexts["对话"].waitForExistence(timeout: 3))
        XCTAssertFalse(app.buttons["完成"].exists)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.5)).tap()
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "ios-ai-assistant"
        capture.lifetime = .keepAlways
        add(capture)
    }

    func testTappingConversationDismissesKeyboard() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        let editor = app.descendants(matching: .any).matching(identifier: "ai-composer").firstMatch
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        XCTAssertTrue(editor.label.contains("可按住转文字"))
        editor.tap()
        editor.typeText("dismiss keyboard")
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.3)).tap()

        let unfocused = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hasKeyboardFocus == false"),
            object: editor
        )
        XCTAssertEqual(XCTWaiter.wait(for: [unfocused], timeout: 3), .completed)
    }

    func testAttachmentPanelMatchesMessageComposerActions() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        let more = app.buttons["展开更多功能"]
        XCTAssertTrue(more.waitForExistence(timeout: 15))
        more.tap()
        XCTAssertTrue(app.buttons["相册"].waitForExistence(timeout: 3))
        XCTAssertTrue(app.buttons["拍摄"].isHittable)
        XCTAssertTrue(app.buttons["文件"].isHittable)
        XCTAssertTrue(app.buttons["音乐"].isHittable)
        XCTAssertFalse(app.buttons["语音输入"].exists)
        XCTAssertFalse(app.buttons["共享屏幕"].exists)
        let musicEntry = XCTAttachment(screenshot: app.screenshot())
        musicEntry.name = "creative-center-local-music-entry"
        musicEntry.lifetime = .keepAlways
        add(musicEntry)

        app.buttons["收起更多功能"].tap()
        XCTAssertEqual(waitUntilNotHittable(app.buttons["相册"]), .completed)

        more.tap()
        XCTAssertTrue(app.buttons["相册"].waitForExistence(timeout: 3))
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.88, dy: 0.42)).tap()
        XCTAssertEqual(waitUntilNotHittable(app.buttons["相册"]), .completed)
    }

    func testLocalMusicOpensSystemFilePicker() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let more = app.buttons["展开更多功能"]
        XCTAssertTrue(more.waitForExistence(timeout: 15))
        more.tap()
        let music = app.buttons["音乐"]
        XCTAssertTrue(music.waitForExistence(timeout: 3))
        music.tap()
        XCTAssertTrue(app.buttons["系统音乐库"].waitForExistence(timeout: 3))
        let chooseFile = app.buttons["选择文件"]
        XCTAssertTrue(chooseFile.waitForExistence(timeout: 3))
        chooseFile.tap()
        let englishCancel = app.buttons["Cancel"]
        let chineseCancel = app.buttons["取消"]
        XCTAssertTrue(englishCancel.waitForExistence(timeout: 8) ||
                      chineseCancel.waitForExistence(timeout: 2))
        let picker = XCTAttachment(screenshot: app.screenshot())
        picker.name = "creative-center-system-music-picker"
        picker.lifetime = .keepAlways
        add(picker)
        let cancel = englishCancel.isHittable ? englishCancel : chineseCancel
        XCTAssertTrue(cancel.isHittable)
        cancel.tap()
        XCTAssertTrue(more.waitForExistence(timeout: 5))
    }

    func testLocalMusicPlayerControlsSilentWav() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-local-music-ui-test"]
        app.launch()
        let start = app.buttons["测试本地音乐"]
        XCTAssertTrue(start.waitForExistence(timeout: 10))
        start.tap()
        XCTAssertTrue(app.staticTexts["测试静音音乐"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["暂停"].waitForExistence(timeout: 5))
        let playing = XCTAttachment(screenshot: app.screenshot())
        playing.name = "creative-center-local-music-playing"
        playing.lifetime = .keepAlways
        add(playing)
        app.buttons["暂停"].tap()
        XCTAssertTrue(app.buttons["播放"].waitForExistence(timeout: 3))
        app.buttons["停止"].tap()
        XCTAssertTrue(app.staticTexts["测试静音音乐"].exists)
    }

    func testMusicMiniPlayerKeepsChatAvailable() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-music-mini-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        let mini = app.descendants(matching: .any)
            .matching(identifier: "ai-music-mini-player").firstMatch
        XCTAssertTrue(mini.waitForExistence(timeout: 15))
        XCTAssertTrue(app.descendants(matching: .any)
            .matching(identifier: "ai-composer").firstMatch.exists)
        let screenshot = XCTAttachment(screenshot: app.screenshot())
        screenshot.name = "creative-center-music-mini-player"
        screenshot.lifetime = .keepAlways
        add(screenshot)
        app.buttons["播放器"].tap()
        XCTAssertTrue(app.staticTexts["测试音乐"].waitForExistence(timeout: 5))
    }

    @MainActor func testActionPanelStaysBelowMoreButtonAcrossKeyboardAndRotation() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_DRAWER_PERF_TRACE"] = "1"
        app.launch()
        defer {
            app.terminate()
            XCUIDevice.shared.orientation = .portrait
        }
        let more = app.buttons["更多"]
        let panel = app.descendants(matching: .any).matching(identifier: "ai-action-panel").firstMatch
        XCTAssertTrue(more.waitForExistence(timeout: 15))
        func checkAnchor(_ name: String) {
            XCTAssertTrue(panel.waitForExistence(timeout: 5))
            let attachment = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
            attachment.name = "action-panel-anchor-" + name
            attachment.lifetime = .keepAlways
            add(attachment)
            XCTAssertEqual(panel.frame.maxX, more.frame.maxX, accuracy: 20,
                           "菜单右边缘应贴近更多按钮，不能漂到页面中间")
            XCTAssertGreaterThanOrEqual(panel.frame.minY, more.frame.maxY - 2)
            XCTAssertLessThanOrEqual(panel.frame.minY, more.frame.maxY + 20,
                                     "菜单应紧挨标题栏下方")
            XCTAssertGreaterThanOrEqual(panel.frame.minX, 0)
            XCTAssertLessThanOrEqual(panel.frame.maxY, app.frame.maxY)
        }
        func dismissPanel() {
            // 横屏左侧有系统安全区；始终点当前创作页面中面板下方的实际遮罩。
            app.coordinate(withNormalizedOffset: .zero).withOffset(
                CGVector(dx: panel.frame.midX, dy: panel.frame.maxY + 20)).tap()
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "exists == false"), object: panel)], timeout: 5), .completed)
        }
        more.tap()
        checkAnchor("portrait")
        dismissPanel()
        let editor = app.textViews["ai-composer"]
        editor.tap()
        editor.typeText("Keep the draft while opening actions")
        XCTAssertTrue(app.keyboards.firstMatch.exists)
        more.tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: app.keyboards.firstMatch)], timeout: 5), .completed)
        checkAnchor("after-keyboard")
        XCUIDevice.shared.orientation = .landscapeLeft
        checkAnchor("landscape")
        dismissPanel()
        XCUIDevice.shared.orientation = .portrait
        // 旋转通知先于无障碍坐标稳定；只在按钮确实回到当前竖屏右上角后再模拟手指点按。
        var headerFrame = CGRect.null
        var headerStableSince = Date()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate { _, _ in
                let next = more.frame
                guard app.frame.width < app.frame.height,
                      next.minX > app.frame.width * 0.7,
                      next.maxX <= app.frame.maxX, more.isHittable else { return false }
                if next != headerFrame {
                    headerFrame = next
                    headerStableSince = Date()
                    return false
                }
                return Date().timeIntervalSince(headerStableSince) >= 0.2
            }, object: more)], timeout: 5), .completed)
        more.tap()
        checkAnchor("portrait-restored")
        dismissPanel()
        XCTAssertEqual(editor.value as? String, "Keep the draft while opening actions")
        #else
        throw XCTSkip("仅模拟器内存消息，不改变用户会话或设置")
        #endif
    }

    @MainActor func testActionPanelRestoresItsHeaderAnchorAfterClosingFullScreenVideo() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_MEDIA_VIDEO_FIRST"] = "1"
        app.launch()
        defer { app.terminate() }
        let video = app.images["ffplay-video-surface"]
        waitForPreview(video, named: "ffplay-seek-sample.mp4", timeout: 20)
        let more = app.buttons["更多"]
        XCTAssertFalse(more.isHittable, "视频模态不能留下可操作的底层创作菜单")
        app.buttons["ffplay-close"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: video)], timeout: 5), .completed)
        XCTAssertTrue(more.isHittable)
        more.tap()
        let panel = app.descendants(matching: .any).matching(identifier: "ai-action-panel").firstMatch
        XCTAssertTrue(panel.waitForExistence(timeout: 5))
        let attachment = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        attachment.name = "action-panel-anchor-after-video-modal-close"
        attachment.lifetime = .keepAlways
        add(attachment)
        XCTAssertEqual(panel.frame.maxX, more.frame.maxX, accuracy: 20)
        XCTAssertGreaterThanOrEqual(panel.frame.minY, more.frame.maxY - 2)
        XCTAssertLessThanOrEqual(panel.frame.minY, more.frame.maxY + 20)
        XCTAssertLessThanOrEqual(panel.frame.maxY, app.frame.maxY)
        app.coordinate(withNormalizedOffset: .zero).withOffset(
            CGVector(dx: 12, dy: panel.frame.midY)).tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: panel)], timeout: 5), .completed)
        XCTAssertFalse(video.exists)
        XCTAssertTrue(app.textViews["ai-composer"].isHittable)
        #else
        throw XCTSkip("仅模拟器本地视频，不改变用户会话")
        #endif
    }


    @MainActor func testLiveDeviceHistoryPageFinishes() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("仅显式启用的正常真机历史读取核对")
        #else
        guard ProcessInfo.processInfo.environment["MAICHAT_VERIFY_LIVE_DEVICE_HISTORY"] == "1" else {
            throw XCTSkip("默认不读取用户真机会话")
        }
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = []
        app.launch()
        let peer = app.buttons["im-conversation-whq-quarkpc"]
        XCTAssertTrue(peer.waitForExistence(timeout: 20))
        peer.tap()
        XCTAssertFalse(app.buttons["im-load-earlier"].exists)
        let timeline = app.scrollViews.firstMatch
        XCTAssertTrue(timeline.waitForExistence(timeout: 10))
        let started = Date()
        for _ in 0..<5 { timeline.swipeDown(velocity: .fast) }
        // Only timing/state numbers enter the receipt. No user text or screenshot attachments.
        XCTAssertTrue(timeline.isHittable)
        XCTAssertFalse(app.buttons["加载更早消息"].exists)
        print("live-device-auto-history gestures=5 elapsed_ms=\(Int(Date().timeIntervalSince(started) * 1000))")
        app.buttons["返回会话列表"].tap()
        #endif
    }

    @MainActor func testLiveDeviceActionPanelAnchor() throws {
        #if targetEnvironment(simulator)
        throw XCTSkip("本用例只用于显式启用的正常真机界面核对")
        #else
        guard ProcessInfo.processInfo.environment["MAICHAT_VERIFY_LIVE_DEVICE_MENU"] == "1" else {
            throw XCTSkip("需明确启用真机菜单位置检查；默认不进入用户 App")
        }
        continueAfterFailure = false
        let app = XCUIApplication()
        // 不传 fixture 参数，不输入消息，不改设置或会话；只展开、测量并关闭菜单。
        app.launch()
        let assistant = app.buttons["创作中心"]
        guard assistant.waitForExistence(timeout: 20) else {
            throw XCTSkip("当前真机没有可进入的正常创作中心")
        }
        assistant.tap()
        let more = app.buttons["更多"]
        XCTAssertTrue(more.waitForExistence(timeout: 15))
        more.tap()
        let panel = app.descendants(matching: .any).matching(identifier: "ai-action-panel").firstMatch
        XCTAssertTrue(panel.waitForExistence(timeout: 5))
        // 真机仅记录布局数字；运行配置禁止保留自动附件，避免把用户消息保存到测试产物。
        print("live-device-menu-geometry more=\(more.frame) panel=\(panel.frame)")
        XCTAssertEqual(panel.frame.maxX, more.frame.maxX, accuracy: 20)
        XCTAssertGreaterThanOrEqual(panel.frame.minY, more.frame.maxY - 2)
        XCTAssertLessThanOrEqual(panel.frame.minY, more.frame.maxY + 20)
        XCTAssertLessThanOrEqual(panel.frame.maxY, app.frame.maxY)
        app.coordinate(withNormalizedOffset: .zero).withOffset(
            CGVector(dx: panel.frame.midX, dy: panel.frame.maxY + 20)).tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: panel)], timeout: 5), .completed)
        #endif
    }

    func testThinkingEffortOffersThreeDeepSeekLevels() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        XCTAssertTrue(app.buttons["更多"].waitForExistence(timeout: 15))
        app.buttons["更多"].tap()
        let effort = app.buttons["思考强度"]
        XCTAssertTrue(effort.waitForExistence(timeout: 3))
        effort.tap()
        let menu = app.descendants(matching: .any)
            .matching(identifier: "ai-effort-menu").firstMatch
        XCTAssertTrue(menu.waitForExistence(timeout: 3))
        XCTAssertTrue(app.buttons["简单"].isHittable)
        XCTAssertTrue(app.buttons["标准"].isHittable)
        XCTAssertTrue(app.buttons["深度"].isHittable)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "deepseek-reasoning-effort-menu"
        capture.lifetime = .keepAlways
        add(capture)
        app.buttons["深度"].tap()
        let saved = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", "深度"), object: effort)
        XCTAssertEqual(XCTWaiter.wait(for: [saved], timeout: 5), .completed)
    }

    @MainActor func testDraggingAcrossSessionRowsKeepsCurrentSessionUntilDeliberateTap() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        let draft = "Keep the active session while dragging"
        editor.tap()
        editor.typeText(draft)
        app.buttons["对话列表"].tap()
        let row = app.buttons["ai-conversation-switch-B"]
        XCTAssertTrue(row.waitForExistence(timeout: 5))
        func waitForRowsToBeReady() {
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "enabled == true AND hittable == true"),
                object: row)], timeout: 6), .completed,
                "页面停稳后必须恢复 Session 控件")
        }
        for index in 0..<6 {
            waitForRowsToBeReady()
            let from = row.coordinate(withNormalizedOffset: CGVector(dx: 0.7, dy: 0.5))
            let to = row.coordinate(withNormalizedOffset: CGVector(dx: 0.4, dy: 0.5))
            // 手指从另一条 Session 上开始拖动，最终仍在该行内；短拖回弹后不得当成点选。
            from.press(forDuration: 0.05, thenDragTo: to, withVelocity: .slow,
                       thenHoldForDuration: 0.6)
            XCTAssertTrue(app.buttons["ai-session-return"].exists,
                          "第 \(index + 1) 次短拖不能触发 B 会话并关闭目录")
        }
        // 从 Session 行上长拖也须完整关闭；禁用行按钮不能把父级侧滑手势一并取消。
        waitForRowsToBeReady()
        let from = row.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.5))
        let to = app.coordinate(withNormalizedOffset: .zero).withOffset(
            CGVector(dx: 4, dy: row.frame.midY))
        from.press(forDuration: 0.05, thenDragTo: to, withVelocity: .slow,
                   thenHoldForDuration: 0.6)
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"),
            object: app.buttons["对话列表"])], timeout: 6), .completed)
        XCTAssertEqual(editor.value as? String, draft)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "A 历史消息 79")).firstMatch.exists)
        app.buttons["对话列表"].tap()
        waitForRowsToBeReady()
        row.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "B 历史消息 79")).firstMatch.waitForExistence(timeout: 8),
            "页面停稳后，明确点击仍应切换到 B")
        let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        shot.name = "session-drag-guard-deliberate-selection"
        shot.lifetime = .keepAlways
        add(shot)
        #else
        throw XCTSkip("仅模拟器内存会话，不改变用户的当前会话")
        #endif
    }

    @MainActor func testSessionHorizontalDragDoesNotScrollConversationVertically() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let message = app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "A 历史消息 75")).firstMatch
        let open = app.buttons["对话列表"]
        XCTAssertTrue(message.waitForExistence(timeout: 15))
        var previous = CGRect.null
        var stableSince = Date()
        func waitForStableMessage() {
            previous = .null
            stableSince = Date()
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate { _, _ in
                    let next = message.frame
                    if next != previous { previous = next; stableSince = Date(); return false }
                    return Date().timeIntervalSince(stableSince) >= 0.5
                }, object: message)], timeout: 8), .completed)
        }
        func capture(_ name: String) {
            let attachment = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
            attachment.name = "session-axis-" + name
            attachment.lifetime = .keepAlways
            add(attachment)
        }
        waitForStableMessage()
        let beforeY = message.frame.midY
        capture("before-diagonal-right-drag")
        // 模拟手指往右时略微向下偏移；横向分量为主，松手后取消侧滑。
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
        let finish = app.coordinate(withNormalizedOffset: CGVector(dx: 0.34, dy: 0.54))
        start.press(forDuration: 0.05, thenDragTo: finish, withVelocity: .slow,
                    thenHoldForDuration: 0.7)
        XCTAssertTrue(open.isHittable)
        XCTAssertFalse(app.buttons["ai-session-return"].exists)
        waitForStableMessage()
        capture("after-diagonal-right-drag")
        XCTAssertEqual(message.frame.midY, beforeY, accuracy: 2,
                       "横向侧滑的纵向手抖不能滚动消息或改变阅读位置")

        // 真正的上下阅读仍要工作，不能以禁用整页滚动来回避手势冲突。
        let verticalStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.4))
        let verticalEnd = app.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.58))
        verticalStart.press(forDuration: 0.05, thenDragTo: verticalEnd, withVelocity: .slow,
                            thenHoldForDuration: 0.3)
        waitForStableMessage()
        XCTAssertGreaterThan(abs(message.frame.midY - beforeY), 30)
        capture("vertical-reading-still-works")
        let readingY = message.frame.midY
        start.press(forDuration: 0.05, thenDragTo: finish, withVelocity: .slow,
                    thenHoldForDuration: 0.7)
        waitForStableMessage()
        XCTAssertEqual(message.frame.midY, readingY, accuracy: 2,
                       "离开底部阅读历史时，横向侧滑也必须保留原位置")
        capture("historical-reading-position-preserved")
        #else
        throw XCTSkip("仅使用模拟器内存会话，不操作用户消息")
        #endif
    }

    @MainActor func testSessionDrawerHandlesRepeatedFastSwipesWithoutChangingSession() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_DRAWER_PERF_TRACE"] = "1"
        app.launch()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        editor.tap()
        editor.typeText("Keep this draft across fast swipes")
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.79, dy: 0.45))
        let closeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.45))
        for index in 0..<3 {
            start.press(forDuration: 0.03, thenDragTo: end, withVelocity: .fast,
                        thenHoldForDuration: 0)
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "enabled == true AND hittable == true"),
                object: app.buttons["新对话"])], timeout: 5), .completed)
            XCTAssertTrue(app.buttons["ai-session-return"].exists)
            closeStart.press(forDuration: 0.03, thenDragTo: start, withVelocity: .fast,
                             thenHoldForDuration: 0)
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "enabled == true AND hittable == true"),
                object: app.buttons["对话列表"])], timeout: 5), .completed)
            XCTAssertFalse(app.buttons["ai-session-return"].exists)
            XCTAssertEqual(editor.value as? String, "Keep this draft across fast swipes")
            XCTAssertTrue(app.staticTexts.matching(NSPredicate(
                format: "label CONTAINS %@", "A 历史消息 79")).firstMatch.exists,
                "第 \(index + 1) 次快速开合后仍应是原会话")
        }
        let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        shot.name = "session-fast-swipes-preserved-conversation"
        shot.lifetime = .keepAlways
        add(shot)
        #else
        throw XCTSkip("仅模拟器本地历史与草稿，不改变用户会话")
        #endif
    }

    @MainActor func testSessionRevealMovesWholePageAndKeepsDraftAcrossGestures() throws {
        #if targetEnvironment(simulator)
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        defer { XCUIDevice.shared.orientation = .portrait }
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--session-rotation-probe"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_DRAWER_PERF_TRACE"] = "1"
        app.launch()
        defer { app.terminate() }
        let editor = app.textViews["ai-composer"]
        let open = app.buttons["对话列表"]
        let close = app.buttons["ai-session-return"]
        let drawer = app.scrollViews["ai-session-drawer"]
        func capture(_ name: String) {
            let attachment = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
            attachment.name = "session-reveal-" + name
            attachment.lifetime = .keepAlways
            add(attachment)
        }
        func settledClosed() {
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "hittable == true"), object: open)], timeout: 6), .completed)
            XCTAssertFalse(close.exists)
            for title in ["消息", "云盘", "创作中心", "好友列表", "我的"] {
                XCTAssertTrue(app.buttons[title].isHittable, "收起后主导航恢复：\(title)")
            }
        }
        func settledOpen() {
            XCTAssertTrue(close.waitForExistence(timeout: 5))
            XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                predicate: NSPredicate(format: "enabled == true AND hittable == true"),
                object: app.buttons["新对话"])], timeout: 6), .completed,
                "目录动画未结束时不能执行会话操作，正常点选须等待控件恢复")
            XCTAssertTrue(drawer.isHittable)
            XCTAssertGreaterThan(close.frame.minX, app.frame.width * 0.65,
                                 "移开的是聊天卡片，不能只用侧栏盖在原页面上")
            XCTAssertTrue(app.buttons["新对话"].isHittable)
        }
        XCTAssertTrue(editor.waitForExistence(timeout: 15))
        let originalEditorBottom = editor.frame.maxY
        let draft = "Keep this draft while revealing sessions"
        editor.tap()
        editor.typeText(draft)
        open.tap()
        settledOpen()
        XCTAssertFalse(app.keyboards.firstMatch.exists, "打开目录应收起键盘并保留草稿")
        capture("button-open-rounded-foreground")
        close.tap()
        settledClosed()
        XCTAssertEqual(editor.value as? String, draft)
        // 长草稿会让输入框向上增高；比对底边才能验证卡片还原，而非误判正常换行。
        XCTAssertEqual(editor.frame.maxY, originalEditorBottom, accuracy: 2)

        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.45))
        let short = app.coordinate(withNormalizedOffset: CGVector(dx: 0.09, dy: 0.45))
        start.press(forDuration: 0.05, thenDragTo: short, withVelocity: .slow,
                    thenHoldForDuration: 0.7)
        settledClosed()
        XCTAssertEqual(editor.value as? String, draft, "中途取消不能重建草稿")
        capture("short-drag-canceled")

        let end = app.coordinate(withNormalizedOffset: CGVector(dx: 0.79, dy: 0.45))
        start.press(forDuration: 0.05, thenDragTo: end, withVelocity: .slow,
                    thenHoldForDuration: 0.7)
        settledOpen()
        capture("slow-drag-open")
        let cardX = close.frame.minX
        drawer.swipeUp()
        XCTAssertTrue(close.isHittable)
        XCTAssertEqual(close.frame.minX, cardX, accuracy: 2, "目录纵向滚动不能横移卡片")
        let closeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.92, dy: 0.45))
        closeStart.press(forDuration: 0.05, thenDragTo: start, withVelocity: .slow,
                         thenHoldForDuration: 0.7)
        settledClosed()
        XCTAssertEqual(editor.value as? String, draft)
        capture("slow-drag-closed")

        open.tap()
        settledOpen()
        app.buttons["ai-conversation-switch-B"].tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "B 历史消息 79")).firstMatch.waitForExistence(timeout: 8))
        open.tap()
        settledOpen()
        app.buttons["ai-conversation-switch-A"].tap()
        settledClosed()
        XCTAssertEqual(editor.value as? String, draft, "切换会话后草稿仍归原会话")

        open.tap()
        settledOpen()
        app.buttons["session-rotate-test"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: editor)], timeout: 8), .completed)
        XCTAssertFalse(close.exists, "宽屏使用固定侧栏，不保留窄屏模态卡片")
        XCTAssertLessThan(drawer.frame.maxX, editor.frame.minX)
        capture("landscape-sidebar")
        app.buttons["session-rotate-test"].tap()
        settledClosed()
        XCTAssertEqual(editor.value as? String, draft)
        capture("portrait-restored")
        #else
        throw XCTSkip("独立内存历史只在模拟器启用，不操作用户会话")
        #endif
    }

    func testConversationDrawerContainsNewConversationAction() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        XCTAssertTrue(app.buttons["对话列表"].waitForExistence(timeout: 15))
        let swipeStart = app.coordinate(withNormalizedOffset: CGVector(dx: 0.01, dy: 0.5))
        let swipeEnd = app.coordinate(withNormalizedOffset: CGVector(dx: 0.72, dy: 0.5))
        swipeStart.press(forDuration: 0.05, thenDragTo: swipeEnd)
        XCTAssertTrue(app.staticTexts["对话"].waitForExistence(timeout: 3))
        XCTAssertTrue(app.buttons["新对话"].waitForExistence(timeout: 3))

        let drawer = app.descendants(matching: .any).matching(identifier: "ai-session-drawer").firstMatch
        XCTAssertTrue(drawer.waitForExistence(timeout: 3))
        let drawerCapture = XCTAttachment(screenshot: app.screenshot())
        drawerCapture.name = "conversation-drawer-without-done-button"
        drawerCapture.lifetime = .keepAlways
        add(drawerCapture)
        drawer.swipeLeft()
        XCTAssertEqual(waitUntilNotHittable(app.buttons["新对话"]), .completed)

        app.buttons["对话列表"].tap()
        let firstSession = app.buttons.matching(
            NSPredicate(format: "identifier BEGINSWITH 'ai-conversation-'")
        ).firstMatch
        XCTAssertTrue(firstSession.waitForExistence(timeout: 3))
        firstSession.coordinate(withNormalizedOffset: CGVector(dx: 0.75, dy: 0.5)).tap()
        XCTAssertEqual(waitUntilNotHittable(app.buttons["新对话"]), .completed)

        app.buttons["对话列表"].tap()
        XCTAssertFalse(app.buttons["完成"].exists)
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.5)).tap()
        XCTAssertEqual(waitUntilNotHittable(app.buttons["新对话"]), .completed)

        // New conversation opens the device's native MaiAgent composer directly.
        app.buttons["对话列表"].tap()
        XCTAssertTrue(app.buttons["新对话"].waitForExistence(timeout: 3))
        let create = app.buttons.matching(NSPredicate(
            format: "label == '新对话' AND NOT (identifier BEGINSWITH 'ai-conversation-')"
        )).firstMatch
        XCTAssertTrue(create.waitForExistence(timeout: 3))
        // SwiftUI exposes the entire inset as the button's accessibility frame.
        // Touch the visible pencil at the trailing edge of the header.
        let title = app.staticTexts["对话"]
        XCTAssertTrue(title.waitForExistence(timeout: 3))
        app.coordinate(withNormalizedOffset: .zero).withOffset(
            CGVector(dx: drawer.frame.maxX - 36, dy: title.frame.midY)
        ).tap()
        XCTAssertEqual(waitUntilNotHittable(create), .completed)
        XCTAssertFalse(app.buttons["Codex 对话"].exists)
        XCTAssertFalse(app.buttons["MaiAgent 对话"].exists)
        XCTAssertTrue(app.buttons["更多"].waitForExistence(timeout: 3))
    }

    func testPermissionUsesCompactMenuWithoutModelSettingsEntry() throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()

        XCTAssertTrue(app.buttons["更多"].waitForExistence(timeout: 15))
        app.buttons["更多"].tap()
        let permission = app.buttons["操作权限"]
        XCTAssertTrue(permission.waitForExistence(timeout: 3))
        permission.tap()

        let policyMenu = app.descendants(matching: .any)
            .matching(identifier: "ai-policy-menu").firstMatch
        XCTAssertTrue(policyMenu.waitForExistence(timeout: 3))
        XCTAssertLessThan(policyMenu.frame.width, app.frame.width * 0.75)
        XCTAssertTrue(app.staticTexts["完全访问免除一般操作确认；付费任务仍需批准。"].exists)
        let policyCapture = XCTAttachment(screenshot: app.screenshot())
        policyCapture.name = "agent-approval-policy-options"
        policyCapture.lifetime = .keepAlways
        add(policyCapture)
        app.buttons["完全访问"].tap()

        XCTAssertTrue(app.buttons["思考强度"].exists)
        XCTAssertTrue(app.buttons["清空当前对话"].exists)
        XCTAssertFalse(app.buttons["模型配置"].exists)
    }

    private func waitUntilNotHittable(_ element: XCUIElement) -> XCTWaiter.Result {
        let expectation = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == false"),
            object: element
        )
        return XCTWaiter.wait(for: [expectation], timeout: 3)
    }
}
