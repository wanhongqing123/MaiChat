// 文件作用：在模拟器正常 Root 中验收跨页面字体、字号、“我的”、Markdown 表格、IM 工具摘要及确认浮层取消。
import XCTest
import UIKit

final class MySettingsUITests: XCTestCase {
    @MainActor func testBlueLinksWithoutUnderlinesRemainTappableInBothEntries() {
        continueAfterFailure = false
        let app = XCUIApplication()
        for theme in ["light", "dark"] {
            app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-links-ui-test",
                                   "-maichat.preferences.theme", theme]
            app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
            app.launch()
            XCTAssertTrue(app.buttons["im-conversation-bars-peer-34"].waitForExistence(timeout: 15))
            app.buttons["im-conversation-bars-peer-34"].tap()
            let link = app.links["Wine 公开实现"].firstMatch
            XCTAssertTrue(link.waitForExistence(timeout: 10))
            capture(app, "links-\(theme)-im-blue-no-underline")
            link.tap()
            XCTAssertEqual(app.staticTexts["markdown-link-open-result"].label, "https://example.invalid/owned-link")
            app.buttons["返回会话列表"].tap(); app.buttons["创作中心"].tap()
            XCTAssertTrue(link.waitForExistence(timeout: 10))
            capture(app, "links-\(theme)-creator-blue-no-underline")
            link.tap()
            XCTAssertEqual(app.staticTexts["markdown-link-open-result"].label, "https://example.invalid/owned-link")
            app.terminate()
        }
    }
    // The shared row identifies fields by original tool key, independently of
    // the UI message UUID. Match the fixture item within that key.
    @MainActor private func toolField(_ app: XCUIApplication, _ kind: String, _ number: Int) -> XCUIElement {
        app.staticTexts.matching(NSPredicate(format: "identifier BEGINSWITH %@ AND identifier CONTAINS %@",
            "tool-detail-text-" + kind + "-", "\"owned-item-\(number)\"")).firstMatch
    }

    @MainActor func testIMEditedFilesExpandIndependently() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture(edits: true)
        defer { app.terminate() }
        let id = "6D672901-0000-4000-8000-000000000001"
        let group = app.buttons["im-tool-group-" + id]
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        bringIMToolElementIntoView(group, app: app, towardTop: true)
        group.tap()
        let card = app.buttons["conversation-tool-" + id]
        XCTAssertTrue(card.waitForExistence(timeout: 5))
        bringIMToolElementIntoView(card, app: app, towardTop: true)
        card.tap()
        let first = app.buttons["edited-file-0"]
        XCTAssertTrue(first.waitForExistence(timeout: 5))
        XCTAssertTrue(app.buttons["edited-file-1"].exists)
        XCTAssertTrue(app.staticTexts["+new"].exists)
        capture(app,"im-file-changes")
        first.tap()
        XCTAssertFalse(app.staticTexts["+new"].exists)
        XCTAssertTrue(app.staticTexts["+owned"].exists)
    }

    @MainActor func testIMStructuredToolParametersWorkingDirectoryAndOutput() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture(structuredArguments: true)
        defer { app.terminate() }
        let id = "6D672901-0000-4000-8000-000000000001"
        let group = app.buttons["im-tool-group-" + id]
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        bringIMToolElementIntoView(group, app: app, towardTop: true)
        group.tap()
        let card = app.buttons["conversation-tool-" + id]
        XCTAssertTrue(card.waitForExistence(timeout: 5))
        XCTAssertEqual(card.label, "file_read，已完成")
        bringIMToolElementIntoView(card, app: app, towardTop: true)
        card.tap()
        let input = toolField(app, "input", 1)
        XCTAssertTrue(input.waitForExistence(timeout: 5))
        XCTAssertTrue(input.label.contains("/owned/input.txt"))
        XCTAssertTrue(input.label.contains("false"))
        XCTAssertTrue(input.label.contains("owned-b"))
        XCTAssertEqual(toolField(app, "workingDirectory", 1).label, "/owned/workspace")
        XCTAssertTrue(toolField(app, "output", 1).exists)
        capture(app, "im-structured-parameters-cwd-output")
    }

    @MainActor func testIMLongCommandUsesToolNameAndShowsOriginalOnlyOnce() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture(longCommand: true)
        defer { app.terminate() }
        let id = "6D672901-0000-4000-8000-000000000001"
        let group = app.buttons["im-tool-group-" + id]
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        bringIMToolElementIntoView(group, app: app, towardTop: true)
        group.tap()
        let header = app.buttons["conversation-tool-" + id]
        XCTAssertTrue(header.waitForExistence(timeout: 5))
        capture(app, "im-long-command-compact-tool-heading")
        XCTAssertEqual(header.label, "shell，已完成", "卡片标题只能是工具名和状态，不能重复命令原文")
        // Accessibility converts screen coordinates to doubles (44 may be 43.99999999999997).
        XCTAssertGreaterThanOrEqual(header.frame.height + 1e-9, 44)
        XCTAssertLessThanOrEqual(header.frame.height, 60, "长脚本不能撑高标题")
        XCTAssertFalse(toolField(app, "input", 1).exists)
        bringIMToolElementIntoView(header, app: app, towardTop: true)
        header.tap()
        let command = toolField(app, "input", 1)
        XCTAssertTrue(command.waitForExistence(timeout: 5))
        XCTAssertTrue(command.label.contains("OWNED_LONG_COMMAND_START"))
        XCTAssertTrue(command.label.contains("OWNED_LONG_COMMAND_END"), "详情必须保留完整命令")
        XCTAssertEqual(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED_LONG_COMMAND_START")).count, 1)
        XCTAssertFalse(app.staticTexts["命令原文"].exists)
        XCTAssertEqual(header.label, "shell，已完成")
        XCTAssertLessThanOrEqual(header.frame.height, 60)
        capture(app, "im-long-command-single-original-in-details")
    }

    @MainActor func testIMToolSummaryRevealsFortyRecordRunAcrossNormalHistoryWindow() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture(largeRun: true)
        defer { app.terminate() }
        let firstID = "6D672901-0000-4000-8000-000000000101"
        let quotedID = "6D672901-0000-4000-8000-000000000105"
        // Shared conversation rows use the same button ID in IM and Creator.
        let firstCard = app.buttons["conversation-tool-" + firstID]
        // 只有折叠标题且不满一屏时应自动补齐较早记录，但不展开各张卡片。
        let completeGroup = app.buttons["im-tool-group-" + firstID]
        XCTAssertTrue(completeGroup.waitForExistence(timeout: 10))
        XCTAssertEqual(completeGroup.value as? String, "collapsed")
        XCTAssertFalse(firstCard.exists)
        XCTAssertTrue(completeGroup.isHittable)
        let previousFrame = completeGroup.frame
        capture(app, "im-tools-forty-records-before-expansion")
        completeGroup.tap()

        waitIMToolValue(completeGroup, equals: "expanded")
        let allForty = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label CONTAINS %@", "40"), object: completeGroup)
        XCTAssertEqual(XCTWaiter.wait(for: [allForty], timeout: 5), .completed)
        XCTAssertTrue(firstCard.waitForExistence(timeout: 5))
        let headerVisible = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: completeGroup)
        XCTAssertEqual(XCTWaiter.wait(for: [headerVisible], timeout: 5), .completed,
                       "展开 40 条记录后应保持摘要阅读位置，不能自动跳到列表底部")
        XCTAssertEqual(previousFrame.minY, completeGroup.frame.minY, accuracy: 1,
                       "展开跨页工具组后，原来的标题应留在点击位置")
        let metrics = XCTAttachment(string: "before=\(previousFrame); after=\(completeGroup.frame); first=\(firstCard.frame)")
        metrics.name = "im-tools-forty-records-expansion-anchor"
        metrics.lifetime = .keepAlways
        add(metrics)
        capture(app, "im-tools-forty-records-complete-run")

        let quote = app.buttons.matching(NSPredicate(
            format: "label CONTAINS %@", "OWNED TOOL QUOTE TARGET")).firstMatch
        XCTAssertTrue(quote.waitForExistence(timeout: 5))
        bringIMToolElementIntoView(quote, app: app, towardTop: false)
        quote.tap()
        let target = app.buttons["conversation-tool-" + quotedID]
        XCTAssertTrue(target.waitForExistence(timeout: 5))
        let positioned = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: target)
        XCTAssertEqual(XCTWaiter.wait(for: [positioned], timeout: 5), .completed)
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertGreaterThan(target.frame.midY, timeline.frame.minY)
        XCTAssertLessThan(target.frame.midY, timeline.frame.maxY)
        capture(app, "im-tools-forty-records-quote-original-105")
    }

    @MainActor func testIMToolSummaryKeepsDetailsAndOutputPageAcrossCollapseAndAppend() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture()
        defer { app.terminate() }
        let firstID = "6D672901-0000-4000-8000-000000000001"
        let secondID = "6D672901-0000-4000-8000-000000000002"
        let fourthID = "6D672901-0000-4000-8000-000000000004"
        let singleID = "6D672901-0000-4000-8000-000000000010"
        let group = app.buttons["im-tool-group-" + firstID]
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        bringIMToolElementIntoView(group, app: app, towardTop: true)
        XCTAssertEqual(group.value as? String, "collapsed")
        XCTAssertGreaterThanOrEqual(group.frame.width, 44)
        XCTAssertGreaterThanOrEqual(group.frame.height, 44)
        XCTAssertFalse(app.buttons["conversation-tool-" + secondID].exists)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED TOOL BODY BOUNDARY")).firstMatch.exists)
        XCTAssertTrue(app.buttons["im-tool-group-" + singleID].exists,
                      "普通正文切断run，单次工具仍使用独立摘要")
        let bodyBoundary = app.staticTexts.matching(NSPredicate(
            format: "label CONTAINS %@", "OWNED TOOL BODY BOUNDARY")).firstMatch
        capture(app, "im-tools-default-collapsed")
        let frame = app.screenshot().image
        guard let summaryLeading = renderedTextLeading(frame, in: group.frame, viewport: app.frame, firstLine: true),
              let bodyLeading = renderedTextLeading(frame, in: bodyBoundary.frame, viewport: app.frame, firstLine: false)
        else { return XCTFail("需要实际文字像素才能验收摘要与正文对齐") }
        XCTAssertEqual(summaryLeading, bodyLeading, accuracy: 1,
                       "工具摘要必须与普通正文共用文字左边距")
        let chevron = app.images["im-tool-group-chevron-" + firstID]
        let foldedChevronOffset: CGPoint? = chevron.exists
            ? CGPoint(x: chevron.frame.midX - group.frame.minX,
                      y: chevron.frame.midY - group.frame.midY) : nil
        group.tap()
        waitIMToolValue(group, equals: "expanded")
        if let offset = foldedChevronOffset, chevron.exists {
            XCTAssertEqual(chevron.frame.midX - group.frame.minX, offset.x, accuracy: 1)
            XCTAssertEqual(chevron.frame.midY - group.frame.midY, offset.y, accuracy: 1)
        }
        let firstCard = app.buttons["conversation-tool-" + firstID]
        XCTAssertTrue(firstCard.waitForExistence(timeout: 5))
        bringIMToolElementIntoView(firstCard, app: app, towardTop: true)
        XCTAssertEqual(firstCard.value as? String, "collapsed")
        firstCard.tap()
        let command = toolField(app, "input", 1)
        XCTAssertTrue(command.waitForExistence(timeout: 5))
        XCTAssertEqual(command.label, "printf 'owned command 1\\n'")
        let output = toolField(app, "output", 1)
        XCTAssertTrue(output.exists)
        let firstPage = output.label
        let nextPage = app.buttons["下一页"]
        bringIMToolElementIntoView(nextPage, app: app, towardTop: false)
        XCTAssertTrue(nextPage.isHittable)
        nextPage.tap()
        let page = app.staticTexts.matching(NSPredicate(format: "label BEGINSWITH %@", "第 2 /")).firstMatch
        let secondPage = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label BEGINSWITH %@", "第 2 /"), object: page)
        XCTAssertEqual(XCTWaiter.wait(for: [secondPage], timeout: 5), .completed)
        let secondPageText = output.label
        XCTAssertNotEqual(firstPage, secondPageText)
        capture(app, "im-tools-second-output-page")

        // 父消息列表持有详情和分页，收起整个摘要不能把原卡片的阅读状态销毁。
        bringIMToolElementIntoView(group, app: app, towardTop: true)
        group.tap()
        XCTAssertEqual(group.value as? String, "collapsed")
        XCTAssertFalse(firstCard.exists)
        group.tap()
        waitIMToolValue(group, equals: "expanded")
        waitIMToolValue(firstCard, equals: "expanded")
        XCTAssertTrue(page.label.hasPrefix("第 2 /"))
        XCTAssertEqual(output.label, secondPageText)

        let append = app.buttons["fixture-im-tool-append"]
        XCTAssertTrue(append.isHittable)
        append.tap()
        let fourthCard = app.buttons["conversation-tool-" + fourthID]
        XCTAssertTrue(fourthCard.waitForExistence(timeout: 5))
        XCTAssertEqual(group.value as? String, "expanded")
        XCTAssertTrue(group.label.contains("4"), "增量第四条必须更新原摘要而不是新增摘要")
        XCTAssertEqual(firstCard.value as? String, "expanded")
        XCTAssertEqual(output.label, secondPageText)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED TOOL BODY BOUNDARY")).firstMatch.exists)
        capture(app, "im-tools-append-keeps-open-details")

        let secondCard = app.buttons["conversation-tool-" + secondID]
        bringIMToolElementIntoView(secondCard, app: app, towardTop: false)
        secondCard.tap()
        XCTAssertTrue(app.staticTexts["记录不完整，部分事件可能尚未送达"].waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["输出已截断，仅显示已保留内容"].exists)
        let singleGroup = app.buttons["im-tool-group-" + singleID]
        bringIMToolElementIntoView(singleGroup, app: app, towardTop: false)
        XCTAssertTrue(singleGroup.label.contains("Shell 执行 1 次"))
        XCTAssertEqual(singleGroup.value as? String, "collapsed")
        singleGroup.tap()
        let single = app.buttons["conversation-tool-" + singleID]
        XCTAssertTrue(single.waitForExistence(timeout: 5))
        bringIMToolElementIntoView(single, app: app, towardTop: false)
        XCTAssertTrue(single.isHittable)
        XCTAssertEqual(single.value as? String, "collapsed")
        single.tap()
        XCTAssertTrue(toolField(app, "input", 10).waitForExistence(timeout: 5))
        XCTAssertEqual(toolField(app, "input", 10).label,
                       "printf 'owned command 10\\n'")
        XCTAssertEqual(toolField(app, "workingDirectory", 10).label, "/owned/workspace")
        XCTAssertTrue(app.buttons["复制命令"].firstMatch.exists)
        XCTAssertFalse(app.staticTexts["工作目录"].exists)
        capture(app, "im-tools-body-boundary-and-standalone-card")
    }

    @MainActor func testIMToolQuoteRevealsOriginalRecordAndPeerStateStaysSeparate() {
        continueAfterFailure = false
        let app = launchIMToolTimelineFixture()
        defer { app.terminate() }
        let firstID = "6D672901-0000-4000-8000-000000000001"
        let secondID = "6D672901-0000-4000-8000-000000000002"
        let otherID = "6D672901-0000-4000-8000-000000000031"
        let group = app.buttons["im-tool-group-" + firstID]
        XCTAssertTrue(group.waitForExistence(timeout: 10))
        XCTAssertEqual(group.value as? String, "collapsed")
        let quote = app.buttons.matching(NSPredicate(
            format: "label CONTAINS %@", "OWNED TOOL QUOTE TARGET")).firstMatch
        XCTAssertTrue(quote.waitForExistence(timeout: 5))
        bringIMToolElementIntoView(quote, app: app, towardTop: false)
        quote.tap()
        let target = app.buttons["conversation-tool-" + secondID]
        XCTAssertTrue(target.waitForExistence(timeout: 5))
        waitIMToolValue(group, equals: "expanded")
        let positioned = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "hittable == true"), object: target)
        XCTAssertEqual(XCTWaiter.wait(for: [positioned], timeout: 5), .completed)
        XCTAssertTrue(target.isHittable, "引用定位必须先展开摘要，再把原 UUID 对应记录滚入视口")
        let timeline = app.scrollViews["im-message-timeline"]
        XCTAssertGreaterThan(target.frame.midY, timeline.frame.minY)
        XCTAssertLessThan(target.frame.midY, timeline.frame.maxY)
        capture(app, "im-tools-quote-reveals-original-card")

        app.buttons["返回会话列表"].tap()
        let other = app.buttons["im-conversation-bars-peer-33"]
        XCTAssertTrue(other.waitForExistence(timeout: 5))
        other.tap()
        let otherGroup = app.buttons["im-tool-group-" + otherID]
        XCTAssertTrue(otherGroup.waitForExistence(timeout: 10))
        XCTAssertEqual(otherGroup.value as? String, "collapsed")
        XCTAssertFalse(group.exists)
        XCTAssertFalse(toolField(app, "input", 1).exists)
        otherGroup.tap()
        waitIMToolValue(otherGroup, equals: "expanded")
        let otherCard = app.buttons["conversation-tool-" + otherID]
        XCTAssertTrue(otherCard.waitForExistence(timeout: 5))
        XCTAssertEqual(otherCard.value as? String, "collapsed")
        otherCard.tap()
        XCTAssertTrue(toolField(app, "input", 31).waitForExistence(timeout: 5))
        XCTAssertEqual(toolField(app, "input", 31).label,
                       "printf 'owned command 31\\n'")
        XCTAssertFalse(toolField(app, "output", 1).exists)
        capture(app, "im-tools-other-peer-keeps-separate-state")
    }

    // 三种数据来源必须遵循同一视口契约。仅用合成会话，不发送消息或访问线上服务。
    @MainActor func testSharedConversationTimelineKeepsLatestThroughKeyboard() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        for (name, flags) in [
            ("im", ["--owned-local-history-navigation-ui-test"]),
            ("local", ["--ai-history-ui-test"]),
            ("remote", ["--ai-remote-tool-details-ui-test", "--native-tool-run-test",
                        "--connector-layout-test", "--folded-remote-history"])
        ] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "-maichat.notification-preprompt-dismissed", "YES"] + flags
            app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
            app.launch()
            defer { app.terminate() }
            let im = name == "im"
            if im {
                let peer = app.buttons["im-conversation-sim-friend-a"]
                XCTAssertTrue(peer.waitForExistence(timeout: 15))
                peer.tap()
            }
            let timeline = app.scrollViews[im ? "im-message-timeline" : "ai-message-timeline"].firstMatch
            let editor = app.textViews[im ? "message-composer-text-view" : "ai-composer"].firstMatch
            let latest = name == "remote" ? app.buttons["agent-tool-group-cx_17"].firstMatch :
                app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@",
                    im ? "OWNED LOCAL HISTORY 19" : "历史消息 79")).firstMatch
            XCTAssertTrue(timeline.waitForExistence(timeout: 15), name)
            XCTAssertTrue(latest.waitForExistence(timeout: 8), name)
            XCTAssertTrue(editor.waitForExistence(timeout: 6), name)
            func checkLatest(_ phase: String) {
                let visible = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
                    latest.isHittable && latest.frame.maxY <= editor.frame.minY + 1
                }, object: latest)
                XCTAssertEqual(XCTWaiter.wait(for: [visible], timeout: 5), .completed, "\(name) \(phase)")
                capture(app, "shared-timeline-\(name)-\(phase)")
            }
            checkLatest("open")
            editor.tap()
            XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5), name)
            editor.typeText("draft 123")
            checkLatest("typing")
            timeline.coordinate(withNormalizedOffset: CGVector(dx: 0.98, dy: 0.45)).tap()
            let hidden = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"),
                                                  object: app.keyboards.firstMatch)
            XCTAssertEqual(XCTWaiter.wait(for: [hidden], timeout: 5), .completed, name)
            XCTAssertEqual(editor.value as? String, "draft 123", name)
            checkLatest("dismissed")
        }
    }

    // 按实际软键盘的相邻键和连续重复键。只检查选词前的输入，选词结果由
    // 系统语言、个人词典和纠错设置决定，不能硬编码某个候选词。
    @MainActor func testComposersPreserveAdjacentAndRepeatedKeys() throws {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        for chat in [true, false] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test", "--typography-ui-test",
                                   "-maichat.notification-preprompt-dismissed", "YES"]
            app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
            app.launch()
            defer { app.terminate() }
            let entry = app.buttons[chat ? "im-conversation-bars-peer-34" : "创作中心"]
            XCTAssertTrue(entry.waitForExistence(timeout: 12))
            entry.tap()
            let editor = app.textViews[chat ? "message-composer-text-view" : "ai-composer"].firstMatch
            XCTAssertTrue(editor.waitForExistence(timeout: 6))
            editor.tap()
            let keyboard = app.keyboards.firstMatch
            XCTAssertTrue(keyboard.waitForExistence(timeout: 6))
            let anchor = keyboard.keys["g"].firstMatch
            try XCTSkipUnless(anchor.waitForExistence(timeout: 3), "需要带字母键的系统软键盘")
            let initial = anchor.frame
            var expected = ""
            for (key, x, y) in [("g", 0.74, 0.35), ("h", 0.23, 0.59), ("j", 0.72, 0.68), ("k", 0.25, 0.38)] {
                let touch = keyboard.keys[key].firstMatch.coordinate(withNormalizedOffset: CGVector(dx: x, dy: y))
                touch.doubleTap()
                expected += key + key
                // 拼音输入法可能在未确认的音节间插入 U+2006 分隔符。
                let value = (editor.value as? String)?.replacingOccurrences(of: "\u{2006}", with: "")
                XCTAssertEqual(value, expected)
                XCTAssertEqual(anchor.frame, initial)
            }
            capture(app, chat ? "im-repeated-keys" : "creator-repeated-keys")
        }
    }

    @MainActor func testIMBarsAlignAcrossInteractiveBackAndKeepDraft() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_BAR_ALIGNMENT_PROBES"] = "1"
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        let listHeader = app.otherElements["im-list-header-frame"]
        let listBottom = app.otherElements["im-list-bottom-bar-frame"]
        XCTAssertTrue(listHeader.waitForExistence(timeout: 5))
        XCTAssertTrue(listBottom.exists)
        let top = listHeader.frame.maxY, bottom = listBottom.frame.minY
        capture(app, "im-bars-list-boundaries")
        peer.tap()
        let chatHeader = app.otherElements["im-chat-header-frame"]
        let composer = app.otherElements["im-chat-composer-frame"]
        XCTAssertTrue(chatHeader.waitForExistence(timeout: 5))
        XCTAssertTrue(composer.exists)
        let metrics = XCTAttachment(string: "list_top=\(top) chat_top=\(chatHeader.frame.maxY) list_bottom=\(bottom) chat_bottom=\(composer.frame.minY)")
        metrics.name = "im-bar-separator-y-coordinates"; metrics.lifetime = .keepAlways; add(metrics)
        capture(app, "im-bars-chat-boundaries")
        XCTAssertEqual(chatHeader.frame.maxY, top, accuracy: 0.5)
        XCTAssertEqual(composer.frame.minY, bottom, accuracy: 0.5)
        let start = app.coordinate(withNormalizedOffset: CGVector(dx: 0.02, dy: 0.45))
        // 取消转场的UIKit生命周期由真实UIWindow测试覆盖；本槽核对真实页面
        // 几何、完成返回及缓存草稿。手势中分隔线另保留录屏逐帧核对。
        let editor = app.textViews["message-composer-text-view"]
        editor.tap(); editor.typeText("Keep separator draft")
        let timeline = app.scrollViews["im-message-timeline"]
        timeline.coordinate(withNormalizedOffset: CGVector(dx: 0.98, dy: 0.3)).tap()
        let keyboardHidden = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: app.keyboards.firstMatch)
        XCTAssertEqual(XCTWaiter.wait(for: [keyboardHidden], timeout: 5), .completed)
        XCTAssertEqual(composer.frame.minY, bottom, accuracy: 0.5)
        start.press(forDuration: 0.05, thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.85, dy: 0.45)),
                    withVelocity: .slow, thenHoldForDuration: 0.3)
        let returned = XCTNSPredicateExpectation(predicate: NSPredicate(format: "hittable == true"), object: peer)
        XCTAssertEqual(XCTWaiter.wait(for: [returned], timeout: 5), .completed)
        XCTAssertEqual(listHeader.frame.maxY, top, accuracy: 0.5)
        XCTAssertEqual(listBottom.frame.minY, bottom, accuracy: 0.5)
        peer.tap()
        XCTAssertTrue(editor.waitForExistence(timeout: 5))
        XCTAssertEqual(editor.value as? String, "Keep separator draft")
        capture(app, "im-bars-return-and-cached-draft")
    }

    @MainActor func testConversationListShowsTimeTodayAndOnlyDatesForHistory() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test", "--im-list-date-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let current = app.buttons["im-conversation-date-peer-0"]
        XCTAssertTrue(current.waitForExistence(timeout: 15))
        XCTAssertTrue(current.label.contains("12:34"))
        XCTAssertFalse(current.label.contains("12:34:56"))
        let calendar = Calendar.current
        for index in 1...3 {
            let row = app.buttons["im-conversation-date-peer-\(index)"]
            XCTAssertTrue(row.exists)
            XCTAssertFalse(row.label.contains(":"), "非当天列表时间只显示日期")
            let date = index == 3 ? calendar.date(byAdding: .year, value: -1, to: Date())!
                                  : calendar.date(byAdding: .day, value: index == 1 ? -1 : -3, to: Date())!
            let parts = calendar.dateComponents([.year, .month, .day], from: date)
            let expected = index == 3 ? "\(parts.year!)/\(parts.month!)/\(parts.day!)"
                                      : "\(parts.month!)月\(parts.day!)日"
            XCTAssertTrue(row.label.contains(expected), row.label)
        }
        capture(app, "conversation-list-today-time-and-history-dates")
    }

    @MainActor func testIMThumbnailsAlignWithBodyAndKeepTheirPreviewAnchor() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-media-alignment-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        let body = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "MEDIA ALIGN BODY")).firstMatch
        XCTAssertTrue(body.waitForExistence(timeout: 5))
        let thumbnails = app.buttons.matching(identifier: "remote-im-message-image")
        XCTAssertEqual(thumbnails.count, 2)
        let incoming = thumbnails.element(boundBy: 0)
        let outgoing = thumbnails.element(boundBy: 1)
        XCTAssertTrue(incoming.isHittable && outgoing.isHittable)
        capture(app, "im-media-body-and-thumbnails")
        guard let textX = renderedTextLeading(app.screenshot().image, in: body.frame,
                                             viewport: app.frame, firstLine: false)
        else { return XCTFail("需要正文真实文字像素作为对齐基准") }
        XCTAssertEqual(incoming.frame.minX, textX, accuracy: 1.5,
                       "接收缩略图边沿应与正文文字共用边距")
        // The date may grow across days, but the outgoing image must always
        // end at the same 12-point timeline inset as a sent text bubble.
        let timestamp = app.staticTexts.matching(NSPredicate(format: "identifier BEGINSWITH %@", "image-time-"))
            .firstMatch
        XCTAssertTrue(timestamp.waitForExistence(timeout: 3))
        XCTAssertLessThan(timestamp.frame.maxX, outgoing.frame.minX)
        XCTAssertEqual(outgoing.frame.maxX, app.scrollViews["im-message-timeline"].frame.maxX - 12, accuracy: 1)
        XCTAssertEqual(incoming.frame.width, outgoing.frame.width, accuracy: 0.1)
        XCTAssertEqual(incoming.frame.height, outgoing.frame.height, accuracy: 0.1)
        for (index, thumbnail) in [incoming, outgoing, incoming].enumerated() {
            let source = thumbnail.frame
            thumbnail.tap()
            let preview = app.images["remote-im-image-preview"]
            XCTAssertTrue(preview.waitForExistence(timeout: 5))
            capture(app, "im-media-aligned-preview-\(index)")
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.1, dy: 0.93)).tap()
            let closed = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: preview)
            XCTAssertEqual(XCTWaiter.wait(for: [closed], timeout: 5), .completed)
            let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "hittable == true"), object: thumbnail)
            XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 5), .completed)
            XCTAssertEqual(thumbnail.frame.minX, source.minX, accuracy: 1)
            XCTAssertEqual(thumbnail.frame.minY, source.minY, accuracy: 1)
            XCTAssertEqual(thumbnail.frame.width, source.width, accuracy: 0.1)
            XCTAssertEqual(thumbnail.frame.height, source.height, accuracy: 0.1)
        }
        capture(app, "im-media-preview-returned-to-aligned-thumbnail")
    }

    @MainActor func testFailedIMReceiptDirectlyRetriesTheOriginalMessage() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-message-retry-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-retry-peer"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        let title = app.staticTexts["im-conversation-title"]
        XCTAssertTrue(title.waitForExistence(timeout: 5))
        XCTAssertEqual(title.frame.midX, app.frame.midX, accuracy: 1)
        let text = app.buttons["im-message-retry-D6224110-0000-4000-8000-000000000001"]
        let file = app.buttons["im-message-retry-D6224110-0000-4000-8000-000000000002"]
        let receipt = app.staticTexts["im-retry-receipt"]
        XCTAssertTrue(text.waitForExistence(timeout: 5))
        XCTAssertTrue(file.exists)
        XCTAssertGreaterThanOrEqual(text.frame.width, 44)
        XCTAssertGreaterThanOrEqual(text.frame.height, 44)
        text.doubleTap()
        let rejected = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label BEGINSWITH %@", "1|2|text:retry-peer:"), object: receipt)
        XCTAssertEqual(XCTWaiter.wait(for: [rejected], timeout: 5), .completed)
        XCTAssertTrue(text.waitForExistence(timeout: 5))
        XCTAssertFalse(app.images["im-message-status-pending"].exists)
        XCTAssertEqual(app.alerts.count, 0)
        capture(app, "retry-original-failed-again")
        text.tap()
        let accepted = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label BEGINSWITH %@", "2|2|"), object: receipt)
        XCTAssertEqual(XCTWaiter.wait(for: [accepted], timeout: 5), .completed)
        let gone = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: text)
        XCTAssertEqual(XCTWaiter.wait(for: [gone], timeout: 5), .completed)
        XCTAssertTrue(receipt.label.contains("原条重发，不改草稿:原引用"))
        file.tap()
        let sentFile = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label BEGINSWITH %@", "3|2|"), object: receipt)
        XCTAssertEqual(XCTWaiter.wait(for: [sentFile], timeout: 5), .completed)
        let noFileError = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: file)
        XCTAssertEqual(XCTWaiter.wait(for: [noFileError], timeout: 5), .completed)
        XCTAssertTrue(receipt.label.contains(Data("owned retry file\n原文".utf8).base64EncodedString() + ":原附件说明:true"))
        XCTAssertFalse(app.images["im-message-status-pending"].exists)
        XCTAssertEqual(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).count, 0)
        capture(app, "retry-text-and-file-same-two-rows")
    }

    @MainActor func testTrailingCodeBlockUsesConversationWidth() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-code-width-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        let copy = app.buttons["markdown-code-copy"].firstMatch
        XCTAssertTrue(copy.waitForExistence(timeout: 10))
        let scroll = app.scrollViews["markdown-code-scroll"].firstMatch
        XCTAssertTrue(scroll.waitForExistence(timeout: 5))
        capture(app, "im-code-width-nine-lines")
        // A trailing time must not reserve its full width beside the card.
        XCTAssertGreaterThanOrEqual(scroll.frame.width, app.frame.width * 0.82)
        XCTAssertLessThanOrEqual(app.frame.maxX - copy.frame.maxX, 40)
        let stamp = app.staticTexts["markdown-code-timestamp"].firstMatch
        XCTAssertTrue(stamp.exists)
        XCTAssertGreaterThanOrEqual(stamp.frame.minY, scroll.frame.maxY - 1)
        XCTAssertEqual(stamp.frame.maxX, scroll.frame.maxX, accuracy: 2)
        scroll.swipeLeft(velocity: .slow)
        copy.tap()
        XCTAssertEqual(copy.label, "代码已复制")
        capture(app, "im-code-width-scrolled")
    }

    @MainActor func testMarkdownCodeCopyAndSuccessfulMessageStatusInNormalTabs() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-copy-status-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED STATUS received"))
            .firstMatch.waitForExistence(timeout: 10))
        XCTAssertFalse(app.images["im-message-status-pending"].exists)
        XCTAssertEqual(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "im-message-retry-")).count, 1)
        XCTAssertFalse(app.images["im-message-status-sent"].exists)
        XCTAssertFalse(app.images["im-message-status-received"].exists)
        let title = app.staticTexts["im-conversation-title"]
        XCTAssertEqual(title.frame.midX, app.frame.midX, accuracy: 1)
        capture(app, "copy-status-im-states")
        let copies = app.buttons.matching(identifier: "markdown-code-copy")
        XCTAssertEqual(copies.count, 2)
        if !copies.element(boundBy: 0).isHittable { app.scrollViews["im-message-timeline"].swipeDown() }
        let first = copies.element(boundBy: 0)
        XCTAssertTrue(first.isHittable)
        XCTAssertGreaterThanOrEqual(first.frame.width, 44)
        XCTAssertGreaterThanOrEqual(first.frame.height, 44)
        first.tap()
        XCTAssertEqual(first.label, "代码已复制")
        XCTAssertEqual(copies.element(boundBy: 1).label, "复制代码")
        capture(app, "copy-status-im-copied")
        app.buttons["返回会话列表"].tap()
        app.buttons["创作中心"].tap()
        let composer = app.textViews["ai-composer"]
        XCTAssertTrue(composer.waitForExistence(timeout: 10))
        // 通过产品的受信任粘贴控件验证刚复制的自有代码，不读取主机/真实用户剪贴板。
        // 空输入框首次点击聚焦，再次点击才显示产品编辑条；长按用于语音输入。
        composer.tap()
        composer.tap()
        let paste = app.buttons["composer-custom-paste-control"]
        XCTAssertTrue(paste.waitForExistence(timeout: 5))
        paste.tap()
        // The shared Markdown parser preserves the final LF before the
        // closing fence as well as the blank line in the source fixture.
        let expected = "func greeting() {\n\tprint(\"Hello 你好\")\n\n    return\n}\n\n"
        XCTAssertEqual(composer.value as? String, expected)
        capture(app, "copy-status-creation-pasted-code")
        // 新启动仍使用同一份自有样本；另一个代码块应只复制自己的正文。
        app.terminate()
        app.launch()
        app.buttons["创作中心"].tap()
        XCTAssertTrue(composer.waitForExistence(timeout: 10))
        let creationCopies = app.buttons.matching(identifier: "markdown-code-copy")
        XCTAssertEqual(creationCopies.count, 2)
        creationCopies.element(boundBy: 1).tap()
        XCTAssertEqual(creationCopies.element(boundBy: 1).label, "代码已复制")
        XCTAssertEqual(creationCopies.element(boundBy: 0).label, "复制代码")
        capture(app, "copy-status-creation-copied")
        composer.tap()
        composer.tap()
        XCTAssertTrue(paste.waitForExistence(timeout: 5))
        paste.tap()
        XCTAssertEqual(composer.value as? String, "  second block only\n")
        let reset = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "复制代码"),
            object: creationCopies.element(boundBy: 1))
        XCTAssertEqual(XCTWaiter.wait(for: [reset], timeout: 4), .completed)
        capture(app, "copy-status-creation-second-pasted")
    }

    @MainActor func testCloudRootAndContactActionRemainReadableInBothThemes() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        for theme in ["light", "dark"] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test",
                "--typography-ui-test", "--contacts-profile-ui-test", "-maichat.preferences.theme", theme]
            app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
            app.launch(); defer { app.terminate() }
            XCTAssertTrue(app.buttons["云盘"].waitForExistence(timeout: 15))
            app.buttons["云盘"].tap()
            XCTAssertTrue(app.staticTexts["云盘空间"].waitForExistence(timeout: 10))
            XCTAssertFalse(app.staticTexts["我的云盘"].exists)
            app.buttons["cloud-drive-folder-typography-folder"].tap()
            let root = app.buttons["cloud-drive-folder-root"]
            XCTAssertTrue(root.waitForExistence(timeout: 5))
            root.tap()
            XCTAssertFalse(root.exists)
            app.buttons["好友列表"].tap()
            let row = app.buttons["friend-profile-bars-peer-0"]
            XCTAssertTrue(row.waitForExistence(timeout: 5))
            capture(app, "scoped-\(theme)-flat-contacts")
            row.tap()
            let action = app.buttons["friend-profile-message"]
            XCTAssertTrue(action.waitForExistence(timeout: 5))
            XCTAssertEqual(action.label, "发消息")
            XCTAssertTrue(action.isHittable)
            let screenshot = app.screenshot()
            capture(app, "scoped-\(theme)-readable-profile-action")
            guard let image = screenshot.image.cgImage else { XCTFail("缺少实际截图"); return }
            let ratioX = CGFloat(image.width) / app.frame.width
            let ratioY = CGFloat(image.height) / app.frame.height
            let inner = action.frame.insetBy(dx: action.frame.width * 0.3, dy: action.frame.height * 0.2)
            let pixels = CGRect(x: inner.minX * ratioX, y: inner.minY * ratioY,
                                width: inner.width * ratioX, height: inner.height * ratioY).integral
            guard let crop = image.cropping(to: pixels) else { XCTFail("无法检查操作文字"); return }
            var data = [UInt8](repeating: 0, count: crop.width * crop.height * 4)
            guard let context = CGContext(data: &data, width: crop.width, height: crop.height,
                bitsPerComponent: 8, bytesPerRow: crop.width * 4, space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue) else { XCTFail("无法读取操作截图"); return }
            context.draw(crop, in: CGRect(x: 0, y: 0, width: crop.width, height: crop.height))
            var darkest = 1.0, lightest = 0.0
            func linear(_ channel: UInt8) -> Double {
                let v = Double(channel) / 255
                return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4)
            }
            for i in stride(from: 0, to: data.count, by: 4) {
                let luminance = linear(data[i]) * 0.2126 + linear(data[i + 1]) * 0.7152 + linear(data[i + 2]) * 0.0722
                darkest = min(darkest, luminance); lightest = max(lightest, luminance)
            }
            XCTAssertGreaterThan((lightest + 0.05) / (darkest + 0.05), 4.5,
                "实际按钮内部必须看得到有对比度的文字，不能是同色空条")
            app.terminate()
        }
    }

    @MainActor func testMessageActionsFollowBubbleWhenKeyboardCloses() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-copy-status-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        let row = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "OWNED STATUS received")).firstMatch
        XCTAssertTrue(row.waitForExistence(timeout: 10))
        app.textViews["message-composer-text-view"].tap()
        XCTAssertTrue(app.keyboards.firstMatch.waitForExistence(timeout: 5))
        let before = row.frame
        row.press(forDuration: 0.65)
        let quote = app.buttons["引用"].firstMatch
        XCTAssertTrue(quote.waitForExistence(timeout: 3))
        let hidden = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"),
                                               object: app.keyboards.firstMatch)
        XCTAssertEqual(XCTWaiter.wait(for: [hidden], timeout: 4), .completed)
        // Compare against the live row, not the rectangle at touch-down.
        XCTAssertGreaterThan(row.frame.midY - before.midY, 80)
        XCTAssertLessThan(quote.frame.maxY, row.frame.minY)
        XCTAssertLessThan(row.frame.minY - quote.frame.maxY, 50)
        capture(app, "message-menu-after-keyboard")
    }

    @MainActor func testImageMessageActionsStayBesideTheVisibleImage() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test",
                               "--app-bars-layout-ui-test", "--im-message-menu-position-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["消息"].firstMatch.waitForExistence(timeout: 15))
        app.buttons["消息"].firstMatch.tap()
        let conversation = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(conversation.waitForExistence(timeout: 10))
        conversation.tap()
        let image = app.buttons["remote-im-message-image"].firstMatch
        XCTAssertTrue(image.waitForExistence(timeout: 10))
        XCTAssertTrue(image.isHittable)
        let header = app.buttons["chatRemoteDesktop"]
        XCTAssertTrue(header.exists)
        let visibleImage = image.frame.intersection(CGRect(
            x: app.frame.minX, y: header.frame.maxY + 8,
            width: app.frame.width, height: app.frame.maxY - header.frame.maxY - 160))
        XCTAssertFalse(visibleImage.isNull)
        XCTAssertGreaterThan(visibleImage.height, 32)
        let press = CGPoint(x: visibleImage.midX, y: visibleImage.midY)
        app.coordinate(withNormalizedOffset: .zero)
            .withOffset(CGVector(dx: press.x, dy: press.y)).press(forDuration: 0.65)
        let quote = app.buttons["引用"].firstMatch
        let copy = app.buttons["复制"].firstMatch
        XCTAssertTrue(quote.waitForExistence(timeout: 5))
        capture(app, "image-message-actions-visible-anchor")
        let metrics = XCTAttachment(string: "window=\(app.frame); header=\(header.frame); image=\(image.frame); press=\(press); quote=\(quote.frame); copy=\(copy.frame)")
        metrics.name = "image-message-actions-anchor-metrics"
        metrics.lifetime = .keepAlways
        add(metrics)
        XCTAssertTrue(quote.isHittable)
        XCTAssertTrue(copy.isHittable)
        XCTAssertGreaterThan(quote.frame.minY, header.frame.maxY)
        XCTAssertLessThan(abs(quote.frame.midY - press.y), max(160, visibleImage.height / 2 + 100))
        // Cancel by tapping outside the menu; never execute copy/forward/reply.
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.85)).tap()
        XCTAssertFalse(quote.exists)
    }

    /// Only opens/cancels confirmation in an owned fixture. A full-List popover
    /// anchor must not move the bottom logout action up beside the profile row.
    @MainActor func testLogoutConfirmationStaysNearTheVisibleLogoutAction() {
        continueAfterFailure = false
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test",
                               "--app-bars-layout-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["personal-profile-entry"].waitForExistence(timeout: 15))
        let logout = app.buttons["my-logout"]
        for _ in 0..<4 where !logout.isHittable { app.swipeUp() }
        XCTAssertTrue(logout.isHittable)
        XCTAssertGreaterThan(logout.frame.midY, app.frame.midY)
        let sourceFrame = logout.frame
        logout.tap()
        let confirm = app.buttons["my-logout-confirm"].firstMatch
        XCTAssertTrue(confirm.waitForExistence(timeout: 5))
        capture(app, "logout-confirmation-visible-anchor")
        let metrics = XCTAttachment(string: "window=\(app.frame); logout=\(sourceFrame); confirm=\(confirm.frame)")
        metrics.name = "logout-confirmation-anchor-metrics"
        metrics.lifetime = .keepAlways
        add(metrics)
        // Accept bottom action-sheet and source-anchored popover adaptation;
        // both must keep this action in the bottom half of the portrait page.
        XCTAssertGreaterThan(confirm.frame.midY, app.frame.midY)
        dismissSystemPrompt(app)
        XCTAssertTrue(app.buttons["personal-profile-entry"].exists)
    }

    @MainActor func testStudioHoldToTextUsesCurrentConversation() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer { app.terminate() }
        let contacts = app.buttons["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout: 10)); contacts.tap()
        for id in ["studio-friend-fixture-mac", "studio-session-owned"] {
            let item = app.descendants(matching: .any)[id].firstMatch
            XCTAssertTrue(item.waitForExistence(timeout: 6)); item.tap()
        }
        let input = app.textViews["studio-input"]
        XCTAssertTrue(input.waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["studio-send"].exists)
        // Changing the draft no longer rebuilds the editor. Deleting the
        // last character must immediately re-enable hold-to-transcribe.
        input.tap()
        input.typeText("1")
        XCTAssertEqual(input.value as? String, "1")
        input.typeText(XCUIKeyboardKey.delete.rawValue)
        XCTAssertEqual(input.value as? String ?? "", "")
        input.press(forDuration: 1.2)
        let echo = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "收到 工作站转写样本")).firstMatch
        XCTAssertTrue(echo.waitForExistence(timeout: 6))
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "已完成")).firstMatch.exists)
        XCTAssertFalse(app.descendants(matching: .any)["composer-custom-edit-action-bar"].exists)
        capture(app, "studio-long-press-sent")
        app.buttons["展开更多功能"].tap()
        for item in ["相册", "拍摄", "文件", "语音输入"] {
            XCTAssertTrue(app.buttons[item].firstMatch.waitForExistence(timeout: 3), item)
        }
        capture(app, "studio-common-composer-panel")
    }

    #if targetEnvironment(simulator)
    @MainActor func testStudioLargeHistoryScroll() { checkStudioHistory(disk: false) }
    @MainActor func testStudioVoiceAndDraftWithHistory() { checkStudioHistory(disk: true) }

    @MainActor private func checkStudioHistory(disk: Bool) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test","--my-settings-ui-test","--owned-studio-contacts",
                               "--studio-large-history","-maichat.notification-preprompt-dismissed","YES"]
        if disk { app.launchArguments.append("--studio-disk-history") }
        app.launch()
        defer { app.terminate() }
        let contacts = app.descendants(matching:.any)["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout:8))
        contacts.tap()
        XCTAssertTrue(app.descendants(matching:.any)["studio-friend-fixture-mac"].firstMatch.waitForExistence(timeout:8))
        let messages = app.buttons["消息"].firstMatch
        XCTAssertTrue(messages.waitForExistence(timeout:10))
        messages.tap()
        let recent = app.buttons["im-recent-studio/fixture-mac/owned"]
        XCTAssertTrue(recent.waitForExistence(timeout:10))
        capture(app,"studio-large-list")
        app.swipeUp()
        capture(app,"studio-large-scrolled")
        app.swipeDown()
        XCTAssertTrue(recent.isHittable)
        recent.tap()
        func row(_ index:Int) -> XCUIElement {
            app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "工作站消息 \(index)")).firstMatch
        }
        XCTAssertTrue(row(2999).waitForExistence(timeout:10))
        capture(app,"studio-large-latest")
        if disk {
            let input = app.textViews["studio-input"].firstMatch
            input.tap()
            input.typeText("Keep my draft")
            app.buttons["切换到语音"].firstMatch.tap()
            let hold = app.staticTexts["im-voice-hold"].firstMatch
            XCTAssertTrue(hold.waitForExistence(timeout: 4))
            let origin = hold.coordinate(withNormalizedOffset: CGVector(dx: 0.5, dy: 0.5))
            let cancel = app.coordinate(withNormalizedOffset: CGVector(dx: 0.2, dy: 0.80))
            origin.press(forDuration: 1.2, thenDragTo: cancel, withVelocity: .slow, thenHoldForDuration: 0.4)
            XCTAssertFalse(app.buttons["播放音频"].exists)
            app.buttons["切换到键盘"].firstMatch.tap()
            XCTAssertEqual(input.value as? String, "Keep my draft")
            app.buttons["切换到语音"].firstMatch.tap()
        }
        let timeline = app.descendants(matching:.any)["im-message-timeline"].firstMatch
        XCTAssertTrue(timeline.exists)
        for _ in 0..<6 {
            timeline.swipeDown(velocity:.slow)
            if row(2978).exists && row(2978).isHittable { break }
        }
        XCTAssertTrue(row(2978).exists)
        capture(app,"studio-large-older")
        for _ in 0..<6 {
            timeline.swipeUp()
            if row(2999).exists && row(2999).isHittable { break }
        }
        XCTAssertTrue(row(2999).isHittable)
        app.buttons["返回会话列表"].firstMatch.tap()
        XCTAssertTrue(recent.waitForExistence(timeout:5))
    }

    @MainActor func testStudioFileSharesStaySeparateFromChanges() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test","--my-settings-ui-test","--owned-studio-contacts",
                               "--studio-fc1","--studio-fc1-shares","-maichat.notification-preprompt-dismissed","YES"]
        app.launch()
        defer { app.terminate() }
        for id in ["好友列表","studio-friend-fixture-mac","studio-session-owned"] {
            let row = app.descendants(matching:.any)[id].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout:8))
            row.tap()
        }
        let update = app.buttons["studio-file-Login.swift"]
        XCTAssertTrue(update.waitForExistence(timeout:8))
        XCTAssertEqual(app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH 'studio-file-'")).count,1)
        update.tap()
        XCTAssertTrue(app.staticTexts["+let after = 2"].waitForExistence(timeout:5))
        capture(app,"studio-fc1-shares")
        for name in ["Existing.swift","Login.swift","remote-im-diff-report-"] {
            let files = app.buttons.matching(NSPredicate(
                format:"NOT (identifier BEGINSWITH 'studio-file-') AND label CONTAINS %@",name))
            XCTAssertEqual(files.count,1)
            let attachment = files.firstMatch
            XCTAssertGreaterThan(attachment.frame.minY,update.frame.minY)
            attachment.tap()
            let close = app.buttons["document-file-preview-close"]
            XCTAssertTrue(close.waitForExistence(timeout:6))
            XCTAssertFalse(app.staticTexts["代码 Diff"].exists)
            XCTAssertFalse(app.staticTexts["文件无法预览"].exists)
            close.tap()
            XCTAssertEqual(update.value as? String,"expanded")
        }
    }

    @MainActor func testStudioFileChanges() { checkStudioFiles(ready:false) }
    @MainActor func testStudioFileReadyBeforeTap() { checkStudioFiles(ready:true) }

    @MainActor private func checkStudioFiles(ready:Bool) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-fc1", "-maichat.notification-preprompt-dismissed", "YES"]
        if ready { app.launchArguments.append("--studio-fc1-ready") }
        app.launch()
        defer { app.terminate() }
        for id in ["好友列表", "studio-friend-fixture-mac", "studio-session-owned"] {
            let row = app.descendants(matching:.any)[id].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout:8))
            row.tap()
        }
        let update = app.buttons["studio-file-Login.swift"]
        let add = app.buttons["studio-file-Note.swift"]
        let delete = app.buttons["studio-file-Old.swift"]
        let rename = app.buttons["studio-file-New.swift"]
        XCTAssertTrue(update.waitForExistence(timeout:8))
        XCTAssertEqual(update.value as? String,"collapsed")
        XCTAssertTrue(update.label.contains("+2 −1"))
        XCTAssertTrue(app.buttons["studio-file-Denied.swift"].label.contains("已拒绝"))
        XCTAssertTrue(app.buttons["studio-file-Failed.swift"].label.contains("失败"))
        capture(app,"studio-fc1-collapsed")
        add.tap()
        XCTAssertTrue(app.staticTexts["struct Note {"].waitForExistence(timeout:4))
        if ready {
            // The fixture sends this marker only on its first detail read.
            XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS '已收到新消息'")).firstMatch.exists)
            update.tap()
            XCTAssertTrue(app.staticTexts["+    var ready = true"].exists)
            return
        }
        update.tap()
        XCTAssertTrue(app.staticTexts["详情暂不可用，重新展开可重试"].waitForExistence(timeout:4))
        update.tap()
        update.tap()
        XCTAssertTrue(app.staticTexts["+    var ready = true"].waitForExistence(timeout:5))
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS '已收到新消息'")).firstMatch.waitForExistence(timeout:5))
        XCTAssertEqual(add.value as? String,"expanded")
        XCTAssertEqual(update.value as? String,"expanded")
        // A new reply can scroll the first header under the navigation bar.
        add.swipeDown()
        capture(app,"studio-fc1-expanded")
        let source = app.scrollViews["studio-file-source-App/Login.swift"]
        source.swipeLeft()
        capture(app,"studio-fc1-scroll")
        source.swipeRight()
        XCTAssertEqual(update.value as? String,"expanded")
        update.tap()
        add.tap()
        delete.tap()
        XCTAssertTrue(app.staticTexts["let previous = true"].waitForExistence(timeout:4))
        XCTAssertTrue(app.staticTexts["内容已截断"].exists)
        rename.tap()
        XCTAssertTrue(app.staticTexts["App/Before.swift → App/New.swift"].waitForExistence(timeout:4))
        capture(app,"studio-fc1-rename")
        // The icon replaces the visible verb, but VoiceOver still identifies the action.
        XCTAssertTrue(add.label.contains("新增"))
        XCTAssertTrue(update.label.contains("修改"))
        XCTAssertTrue(delete.label.contains("已删除"))
        XCTAssertTrue(rename.label.contains("改名"))
        for button in [add, delete, rename, app.buttons["studio-file-Denied.swift"], app.buttons["studio-file-Failed.swift"]] {
            XCTAssertFalse(button.label.contains("+"))
            XCTAssertFalse(button.label.contains("−"))
        }
        // The navigation gesture remains available outside the scrolled source.
        app.swipeRight()
        XCTAssertTrue(app.buttons["studio-session-owned"].waitForExistence(timeout: 4))
    }

    @MainActor func testStudioSystemBanner() throws {
        try XCTSkipUnless(ProcessInfo.processInfo.environment["MAICHAT_STUDIO_PUSH_TEST"] == "1",
                          "需要从宿主机使用 simctl push 注入测试通知")
        continueAfterFailure = false
        let app = XCUIApplication()
        let springboard = XCUIApplication(bundleIdentifier: "com.apple.springboard")
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "-maichat.notification-preprompt-dismissed", "NO"]
        app.launchEnvironment["MAICHAT_TEST_STUDIO_ROUTE"] = "no-launch-target"
        app.launch()
        defer { app.terminate() }
        if app.buttons["开启通知"].waitForExistence(timeout: 4) {
            app.buttons["开启通知"].tap()
            let allow = springboard.buttons.matching(NSPredicate(format:"label IN {'Allow','允许'}")).firstMatch
            if allow.waitForExistence(timeout: 4) { allow.tap() }
        }
        XCTAssertTrue(app.buttons["好友列表"].firstMatch.waitForExistence(timeout: 5))
        XCUIDevice.shared.press(.home)
        XCTAssertTrue(app.wait(for: .runningBackground, timeout: 5))
        print("READY_FOR_STUDIO_BANNER")
        let banner = springboard.descendants(matching:.any).matching(NSPredicate(format:"label CONTAINS '工作站会话有新消息'")).firstMatch
        XCTAssertTrue(banner.waitForExistence(timeout: 18))
        let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        shot.name = "studio-springboard"; shot.lifetime = .keepAlways; add(shot)
        banner.tap()
        // Both previews can be visible during the list transition. Assert on the detail screen.
        XCTAssertTrue(app.descendants(matching: .any)["studio-input"].firstMatch.waitForExistence(timeout: 12))
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS 'result-owned'")).firstMatch.waitForExistence(timeout: 8))
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format:"label CONTAINS 'result-other'")).firstMatch.exists)
        capture(app, "studio-banner-open")
    }
    #endif

    @MainActor func testStudioDirectoryUnreadBadges() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-directory-badges", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        for key in ["好友列表", "studio-friend-fixture-win"] {
            let row = app.descendants(matching: .any)[key].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 8))
            if key == "studio-friend-fixture-win" {
                capture(app, "studio-directory-friend")
                XCTAssertTrue(row.label.contains("110 条未读消息"))
                XCTAssertTrue(row.label.contains("5 个会话"), row.label)
            }
            row.tap()
        }
        func session(_ id: String) -> XCUIElement {
            app.descendants(matching: .any)["studio-session-" + id].firstMatch
        }
        XCTAssertTrue(session("a").waitForExistence(timeout: 6))
        capture(app, "studio-directory-unread")
        XCTAssertFalse(app.buttons["刷新会话"].exists)
        XCTAssertTrue(session("a").label.contains("1 条未读消息"))
        XCTAssertTrue(session("b").label.contains("9 条未读消息"))
        XCTAssertFalse(session("c").label.contains("未读"))
        XCTAssertTrue(session("d").label.contains("100 条未读消息"))
        session("a").tap()
        XCTAssertTrue(app.textViews["studio-input"].waitForExistence(timeout: 6))
        XCTAssertEqual(app.images["studio-title-icon"].label, "windows")
        capture(app, "studio-title")
        app.buttons["返回会话列表"].tap()
        XCTAssertTrue(session("a").waitForExistence(timeout: 6))
        XCTAssertFalse(session("a").label.contains("未读"))
        XCTAssertTrue(session("b").label.contains("9 条未读消息"))
        capture(app, "studio-directory-read")
    }

    #if targetEnvironment(simulator)
    @MainActor func testStudioAlbumSendsWithoutSecondConfirmation() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-directory-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        for id in ["好友列表", "studio-friend-fixture-mac", "studio-session-owned"] {
            let row = app.descendants(matching: .any)[id].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 8))
            row.tap()
        }
        let input = app.textViews["studio-input"]
        XCTAssertTrue(input.waitForExistence(timeout: 6))
        input.tap()
        input.typeText("keep-draft")
        app.buttons["展开更多功能"].tap()
        app.buttons["相册"].firstMatch.tap()
        let photos = app.images.matching(NSPredicate(format: "label CONTAINS '照片' OR label CONTAINS 'Photo'"))
        XCTAssertTrue(photos.firstMatch.waitForExistence(timeout: 8))
        capture(app, "studio-picker")
        let cancel = app.buttons.matching(NSPredicate(format: "label IN %@", ["取消","关闭","Cancel","Close"])).firstMatch
        XCTAssertTrue(cancel.waitForExistence(timeout: 3))
        cancel.tap()
        XCTAssertTrue(app.buttons["展开更多功能"].waitForExistence(timeout: 4))
        XCTAssertEqual(input.value as? String, "keep-draft")
        XCTAssertFalse(app.buttons["studio-send"].exists)
        app.buttons["展开更多功能"].tap()
        app.buttons["相册"].firstMatch.tap()
        XCTAssertTrue(photos.element(boundBy: 1).waitForExistence(timeout: 8))
        // PHPicker exposes the image inside a remote cell as non-hittable.
        for index in 0..<2 {
            let frame = photos.element(boundBy: index).frame
            app.coordinate(withNormalizedOffset: .zero).withOffset(CGVector(dx: frame.midX, dy: frame.midY)).tap()
        }
        capture(app, "studio-selected")
        let add = app.buttons.matching(NSPredicate(format: "label BEGINSWITH '添加' OR label BEGINSWITH 'Add' OR label BEGINSWITH '完成' OR label BEGINSWITH 'Done'")).firstMatch
        XCTAssertTrue(add.waitForExistence(timeout: 3))
        add.tap()
        let images = app.buttons.matching(identifier: "remote-im-message-image")
        XCTAssertTrue(images.element(boundBy: 1).waitForExistence(timeout: 8))
        capture(app, "studio-after-picker")
        XCTAssertFalse(app.buttons["studio-send"].exists)
        assertStudioAccepted(app)
        XCTAssertEqual(input.value as? String, "keep-draft")
    }
    #endif

    // Server acceptance is enough, even before this fixture grants a workstation login.
    @MainActor private func assertStudioAccepted(_ app: XCUIApplication) {
        let banner = NSPredicate(format:"label CONTAINS '消息已排队' OR label CONTAINS '未确认送达' OR label CONTAINS '等待回执'")
        XCTAssertFalse(app.staticTexts.matching(banner).firstMatch.exists)
        XCTAssertFalse(app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH 'im-message-retry-'")).firstMatch.exists)
    }

    @MainActor func testOfflineStudioDirectoryAndDeferredReply() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-directory-test", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let contacts = app.buttons["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout: 10))
        contacts.tap()
        for id in ["studio-friend-fixture-mac", "studio-session-owned"] {
            let row = app.descendants(matching: .any)[id].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 6))
            row.tap()
        }
        let input = app.textViews["studio-input"]
        XCTAssertTrue(input.waitForExistence(timeout: 6))
        input.tap()
        input.typeText("offline-input\n")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS 'offline-input'")).firstMatch.waitForExistence(timeout: 3))
        assertStudioAccepted(app)
        capture(app, "studio-deferred")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS '已补发至原会话'")).firstMatch.waitForExistence(timeout: 9))
        XCTAssertEqual(app.staticTexts.matching(NSPredicate(format:"label CONTAINS 'offline-input'")).count, 1)
        capture(app, "studio-rejoined")
    }

    @MainActor func testStudioNotificationOpensOnlyItsRoom() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        // Same account, grant and session as the server-side Studio delivery test.
        app.launchEnvironment["MAICHAT_TEST_STUDIO_ROUTE"] = "ede71f2f2c491762893b498245b585a89abdb4de03a2399f36f828e4e5bca028"
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.descendants(matching: .any)["studio-input"].firstMatch.waitForExistence(timeout: 12))
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'result-owned'")).firstMatch.waitForExistence(timeout: 4))
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'result-other'")).firstMatch.exists)
        capture(app, "studio-notification-target")
    }

    @MainActor func testStudioNotificationReturnsToEarlierReply() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-notice-backlog", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_TEST_STUDIO_ROUTE"] = "ede71f2f2c491762893b498245b585a89abdb4de03a2399f36f828e4e5bca028"
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.descendants(matching: .any)["studio-input"].firstMatch.waitForExistence(timeout: 12))
        let target = app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'result-owned'")).firstMatch
        let visible = XCTNSPredicateExpectation(predicate: NSPredicate(format: "hittable == true"), object: target)
        XCTAssertEqual(XCTWaiter.wait(for: [visible], timeout: 5), .completed)
        capture(app, "studio-notification-earlier-reply")
        let latest = app.buttons["回到最新消息"].firstMatch
        XCTAssertTrue(latest.waitForExistence(timeout: 3))
        latest.tap()
        let last = app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'newer-18'")).firstMatch
        XCTAssertTrue(last.waitForExistence(timeout: 5))
        XCTAssertFalse(latest.exists)
    }

    @MainActor func testStudioProgressFollowsMessageLikeIM() {
        continueAfterFailure = false
        let app = XCUIApplication()
        var reference: [CGRect] = []
        for studio in [false, true] {
            app.launchArguments = ["--ai-ui-test", "--compare-im-progress", "-maichat.notification-preprompt-dismissed", "YES"]
                + (studio ? ["--my-settings-ui-test", "--owned-studio-contacts"] : ["--im-landscape-ui-test"])
            app.launch()
            defer { app.terminate() }
            if studio {
                for key in ["好友列表", "studio-friend-fixture-mac", "studio-session-MaiChat"] {
                    let row = app.descendants(matching: .any)[key].firstMatch
                    XCTAssertTrue(row.waitForExistence(timeout: 8))
                    row.tap()
                }
            }
            let progress = app.staticTexts.matching(NSPredicate(format:"label CONTAINS '正在执行'")).firstMatch
            XCTAssertTrue(progress.waitForExistence(timeout: 8))
            let message = app.staticTexts.matching(NSPredicate(format:"label CONTAINS '你好'")).firstMatch
            XCTAssertTrue(message.waitForExistence(timeout: 4))
            let title = app.staticTexts["im-conversation-title"].firstMatch
            capture(app, studio ? "studio-progress" : "ordinary-progress")
            let frames = [title.frame,message.frame,progress.frame]
            let mark = app.images["studio-title-icon"]
            if !studio {
                XCTAssertFalse(mark.exists)
                reference = frames
                continue
            }
            // The title identifies the host, independently of the room robot. Its full
            // footprint, including the six-point gap, stays centered like IM.
            XCTAssertTrue(mark.exists)
            XCTAssertEqual(mark.label, "mac")
            XCTAssertEqual(title.frame.minX - mark.frame.maxX, 6, accuracy: 1)
            XCTAssertEqual(mark.frame.midY, title.frame.midY, accuracy: 2)
            XCTAssertEqual(title.frame.union(mark.frame).midX, reference[0].midX, accuracy: 2)
            XCTAssertEqual(title.frame.midY, reference[0].midY, accuracy: 2)
            for (actual, expected) in zip(frames.dropFirst(), reference.dropFirst()) {
                XCTAssertEqual(actual.minX, expected.minX, accuracy: 2)
                XCTAssertEqual(actual.midY, expected.midY, accuracy: 2)
            }
            XCTAssertGreaterThan(progress.frame.minY, message.frame.maxY)
            app.textViews["studio-input"].tap()
            XCTAssertEqual(progress.frame.midY, reference[2].midY, accuracy: 2)
        }
    }

    @MainActor func openStudioProgressFixture(_ argument: String) -> XCUIApplication {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--compare-im-progress", argument, "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        for key in ["好友列表", "studio-friend-fixture-mac", "studio-session-MaiChat"] {
            let row = app.descendants(matching: .any)[key].firstMatch
            XCTAssertTrue(row.waitForExistence(timeout: 8))
            row.tap()
        }
        return app
    }

    @MainActor func testStudioJoinedInputsStopOnRecoveredResult() {
        let app = openStudioProgressFixture("--studio-joined-final")
        defer { app.terminate() }
        let reply = app.staticTexts.matching(NSPredicate(format: "label CONTAINS '任务已完成'")).firstMatch
        XCTAssertTrue(reply.waitForExistence(timeout: 8))
        let lastInput = app.staticTexts.matching(NSPredicate(format: "label CONTAINS '追加 3'")).firstMatch
        XCTAssertTrue(lastInput.exists)
        XCTAssertGreaterThan(reply.frame.minY, lastInput.frame.maxY)
        let activity = app.staticTexts.matching(NSPredicate(format: "label CONTAINS '任务总耗时'")).firstMatch
        capture(app, "studio-joined-final")
        XCTAssertFalse(activity.waitForExistence(timeout: 2))
    }

    @MainActor func testStudioFollowUpKeepsEarlierTaskVisible() {
        let app = openStudioProgressFixture("--studio-follow-up")
        defer { app.terminate() }
        func line(_ text: String) -> XCUIElement {
            app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
        }
        let input = line("补充要求"), step = line("较早任务的新进度"), activity = line("正在执行")
        XCTAssertTrue(input.waitForExistence(timeout: 8))
        XCTAssertTrue(step.waitForExistence(timeout: 8))
        XCTAssertGreaterThan(step.frame.minY, input.frame.maxY)
        capture(app, "studio-follow-up")
        XCTAssertTrue(activity.waitForExistence(timeout: 5))
        XCTAssertGreaterThan(activity.frame.minY, step.frame.maxY)
    }

    @MainActor func testStudioVoiceRetryKeepsOriginalAndDraft() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "--studio-voice-retry", "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer { app.terminate() }
        let contacts = app.buttons["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout: 10)); contacts.tap()
        for id in ["studio-friend-fixture-mac", "studio-session-owned"] {
            let item = app.descendants(matching: .any)[id].firstMatch
            XCTAssertTrue(item.waitForExistence(timeout: 6)); item.tap()
        }
        let input = app.textViews["studio-input"].firstMatch
        XCTAssertTrue(input.waitForExistence(timeout: 6))
        input.tap(); input.typeText("Keep my draft")
        app.buttons["切换到语音"].firstMatch.tap()
        let hold = app.staticTexts["im-voice-hold"].firstMatch
        XCTAssertTrue(hold.waitForExistence(timeout: 4))
        hold.press(forDuration: 2)
        let retry = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH 'im-message-retry-'")).firstMatch
        let appeared = retry.waitForExistence(timeout: 5)
        capture(app, "studio-voice-failed")
        XCTAssertTrue(appeared && retry.isHittable)
        XCTAssertGreaterThan(retry.frame.midX, app.frame.width * 0.85)
        XCTAssertFalse(app.staticTexts["未确认送达"].exists)
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS 'curl 56'")).firstMatch.exists)
        retry.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS '收到原录音'")).firstMatch.waitForExistence(timeout: 6))
        XCTAssertFalse(retry.exists)
        capture(app, "studio-voice-retried")
        app.buttons["切换到键盘"].firstMatch.tap()
        XCTAssertEqual(input.value as? String, "Keep my draft")
    }

    @MainActor func testStudioComposerFromContactsOwnsBottomEdge() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--owned-studio-contacts",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer { app.terminate() }
        let contacts = app.buttons["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout: 10)); contacts.tap()
        for id in ["studio-friend-fixture-mac", "studio-session-owned"] {
            let item = app.descendants(matching: .any)[id].firstMatch
            XCTAssertTrue(item.waitForExistence(timeout: 6)); item.tap()
        }
        let input = app.descendants(matching: .any)["studio-input"].firstMatch
        let send = app.buttons["studio-send"]
        XCTAssertTrue(input.waitForExistence(timeout: 5))
        capture(app, "studio-input-at-bottom")
        XCTAssertFalse(app.buttons["云盘"].exists)
        XCTAssertTrue(input.isHittable)
        XCTAssertTrue(app.staticTexts["可按住 转文字"].exists)
        XCTAssertFalse(send.exists)
        input.tap(); input.typeText("hello")
        XCTAssertFalse(send.exists)
        if app.keyboards.firstMatch.exists {
            XCTAssertLessThanOrEqual(input.frame.maxY, app.keyboards.firstMatch.frame.minY + 1)
        }
        capture(app, "studio-input-typing")
        input.typeText("\n")
        for title in ["正在执行", "正在使用工具"] {
            let status = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@ AND label CONTAINS %@", title, "任务总耗时"))
            XCTAssertTrue(status.firstMatch.waitForExistence(timeout: 4))
        }
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "收到 hello")).firstMatch.waitForExistence(timeout: 6))
        for line in ["我先只读检查磁盘剩余空间。", "正在检查缓存。"] {
            let matches = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@",line))
            XCTAssertTrue(matches.firstMatch.waitForExistence(timeout: 4))
            XCTAssertEqual(matches.count, 1)
        }
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "不可展示工具原文")).firstMatch.exists)
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS '任务总耗时'")).firstMatch.exists)
        capture(app,"studio-commentary")
        // A tool may show completion. Delivery acknowledgements must stay hidden.
        XCTAssertFalse(app.staticTexts["已完成"].exists)
        let shell = app.descendants(matching: .any).matching(NSPredicate(format:"label CONTAINS %@", "Shell")).firstMatch
        XCTAssertTrue(shell.waitForExistence(timeout: 4))
        let first = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "我先只读检查")).firstMatch
        let next = app.staticTexts.matching(NSPredicate(format:"label CONTAINS %@", "正在检查缓存")).firstMatch
        XCTAssertLessThan(first.frame.midY, shell.frame.midY)
        XCTAssertLessThan(shell.frame.midY, next.frame.midY)
        // The summary carries only timing. The authenticated command is stored before disclosure.
        shell.tap()
        let step = app.buttons.matching(NSPredicate(format:"identifier BEGINSWITH 'conversation-tool-' AND label CONTAINS '已完成'")).firstMatch
        XCTAssertTrue(step.waitForExistence(timeout: 4))
        step.tap()
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format:"label CONTAINS '0.05 秒' AND label CONTAINS '退出码 0'")).firstMatch.waitForExistence(timeout: 4))
        for placeholder in ["53", "未提供", "（空）", "commandExecution"] {
            XCTAssertFalse(app.staticTexts[placeholder].exists)
        }
        XCTAssertTrue(app.buttons["复制命令"].waitForExistence(timeout: 4))
        XCTAssertTrue(app.staticTexts["echo owned-detail"].firstMatch.exists)
        XCTAssertFalse(app.staticTexts["读取中…"].exists)
        capture(app, "studio-on-receipt")
        step.tap()
        step.tap()
        XCTAssertTrue(app.staticTexts["owned-output"].firstMatch.waitForExistence(timeout: 5))
        XCTAssertTrue(app.staticTexts["echo owned-detail"].firstMatch.exists)
        XCTAssertTrue(app.buttons["复制命令"].exists)
        capture(app, "studio-private-detail")
        shell.tap()
        next.press(forDuration:0.7)
        for name in ["引用","选择","转发","复制"] {
            XCTAssertTrue(app.buttons[name].firstMatch.waitForExistence(timeout:3))
        }
        XCTAssertFalse(app.buttons["选择文本"].exists)
        capture(app,"studio-im-menu")
        app.buttons["复制"].firstMatch.tap()
        // 从好友进入也应支持在消息列表中间起手的右滑。
        app.coordinate(withNormalizedOffset: CGVector(dx: 0.24, dy: 0.4)).press(forDuration: 0.05,
            thenDragTo: app.coordinate(withNormalizedOffset: CGVector(dx: 0.92, dy: 0.4)))
        XCTAssertTrue(app.descendants(matching: .any)["studio-session-owned"].firstMatch.waitForExistence(timeout: 4))
        XCTAssertFalse(app.descendants(matching: .any)["studio-loading"].firstMatch.exists)
        capture(app, "studio-cached-no-spinner")
        // The full-height directory owns its header and hides the system bar.
        app.buttons["返回好友列表"].firstMatch.tap()
        XCTAssertTrue(app.buttons["云盘"].firstMatch.waitForExistence(timeout: 4))
        XCTAssertTrue(app.buttons["云盘"].firstMatch.isHittable)
        capture(app, "studio-return-contacts")
        app.buttons["消息"].firstMatch.tap()
        let recent = app.buttons["im-recent-studio/fixture-mac/owned"]
        XCTAssertTrue(recent.waitForExistence(timeout: 5))
        XCTAssertTrue(recent.label.contains("收到 hello"), recent.label)
        XCTAssertTrue(recent.label.contains("2 个会话"), recent.label)
        XCTAssertFalse(app.buttons["im-recent-studio/fixture-mac/unused"].exists)
        capture(app, "studio-recent-in-messages")
        recent.tap()
        XCTAssertTrue(input.waitForExistence(timeout: 5)); XCTAssertTrue(input.isHittable)
        XCTAssertFalse(app.buttons["云盘"].exists)
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "收到 hello")).firstMatch.exists)
        input.tap(); input.typeText("again")
        input.typeText("\n")
        XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "收到 again")).firstMatch.waitForExistence(timeout: 4))
        capture(app, "studio-recent-thread")
        app.buttons["返回会话列表"].tap()
        XCTAssertTrue(recent.waitForExistence(timeout: 4))
        XCTAssertTrue(recent.label.contains("收到 again"), recent.label)
        XCTAssertEqual(app.buttons.matching(identifier: "im-recent-studio/fixture-mac/owned").count, 1)
    }

    @MainActor func testRapidTabSwitchDoesNotReportCanceledFriendRefresh() {
        for phase in ["friends", "requests"] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "--friend-refresh-ui-test", "--im-group-ui-test"]
            app.launchEnvironment["MAICHAT_FRIEND_REFRESH_PHASE"] = phase
            app.launch()
            defer { app.terminate() }
            if app.buttons["稍后"].waitForExistence(timeout: 3) { app.buttons["稍后"].tap() }
            app.buttons["好友列表"].tap()
            let status = app.staticTexts["friend-refresh-phase"]
            let started = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "started-" + phase), object: status)
            XCTAssertEqual(XCTWaiter.wait(for: [started], timeout: 8), .completed)
            app.buttons["云盘"].tap()
            let cancelled = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == %@", "cancelled-" + phase), object: status)
            XCTAssertEqual(XCTWaiter.wait(for: [cancelled], timeout: 8), .completed)
            app.buttons["消息"].firstMatch.tap()
            XCTAssertEqual(app.staticTexts["friend-refresh-errors"].label, "0", "正常切页取消不能弹出好友请求错误")
            app.terminate()
        }
    }

    @MainActor func testVisibleFriendRequestFailureStillShowsError() {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--friend-refresh-ui-test", "--im-group-ui-test"]
        app.launchEnvironment["MAICHAT_FRIEND_REFRESH_PHASE"] = "requests"
        app.launch()
        defer { app.terminate() }
        if app.buttons["稍后"].waitForExistence(timeout: 3) { app.buttons["稍后"].tap() }
        app.buttons["好友列表"].tap()
        let started = XCTNSPredicateExpectation(predicate: NSPredicate(format: "label == 'started-requests'"), object: app.staticTexts["friend-refresh-phase"])
        XCTAssertEqual(XCTWaiter.wait(for: [started], timeout: 8), .completed)
        app.buttons["friend-refresh-fail"].tap()
        XCTAssertTrue(app.staticTexts["获取好友申请失败，请稍后重试"].waitForExistence(timeout: 5))
    }

    @MainActor func testNotificationStalePermitCannotRegressBadge() {
        runNotificationContract("stale-permit")
    }

    @MainActor func testNotificationReorderedPreviewsUseAuthoritativeBadge() {
        runNotificationContract("reordered-previews")
    }

    @MainActor func testNotificationReadCanDecreaseBadgeDuringAsyncAdd() {
        runNotificationContract("read-decrease")
    }

    @MainActor func testDoNotDisturbControlledDeliveryInterleavings() {
        runNotificationContract("interleavings")
    }

    @MainActor func testSessionPushRegistrationFollowsAuthorizationTokenAndMute() {
        runNotificationContract("push-registration")
    }

    @MainActor func testNotificationTapBeforeRootViewOpensRequestedTabOnce() {
        continueAfterFailure = false
        for target in ["session", "chat"] {
            let app = XCUIApplication()
            app.launchArguments = ["--ai-ui-test", "--app-bars-layout-ui-test", "--my-settings-ui-test"]
            app.launchEnvironment["MAICHAT_NOTIFICATION_LAUNCH"] = target
            app.launch()
            defer { app.terminate() }
            let destination = target == "session" ? app.textViews["ai-composer"] : app.buttons["im-conversation-bars-peer-34"]
            let selected = app.buttons[target == "session" ? "创作中心" : "消息"].firstMatch
            XCTAssertTrue(destination.waitForExistence(timeout: 12), target)
            XCTAssertTrue(destination.isHittable)
            XCTAssertTrue((selected.value as? String)?.contains("已选择") == true)
            capture(app, "notification-cold-\(target)")
            app.buttons["我的"].firstMatch.tap()
            let settings = app.buttons["my-preferences-entry"]
            XCTAssertTrue(settings.waitForExistence(timeout: 5))
            XCUIDevice.shared.press(.home)
            app.activate()
            // 创作中心切页后仍挂载，直接核对回前台后可操作的页面。
            XCTAssertTrue(settings.waitForExistence(timeout: 5) && settings.isHittable)
            XCTAssertTrue((app.buttons["我的"].firstMatch.value as? String)?.contains("已选择") == true)
            XCTAssertFalse((selected.value as? String)?.contains("已选择") == true)
            capture(app, "notification-resumed-\(target)")
        }
    }

    @MainActor private func runNotificationContract(_ scenario: String) {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test",
                               "--notification-dnd-contract-ui-test"]
        app.launchEnvironment["MAICHAT_DND_SCENARIO"] = scenario
        app.launch()
        defer { app.terminate() }
        let run = app.buttons["notification-dnd-contract-run"]
        XCTAssertTrue(run.waitForExistence(timeout: 15))
        run.tap()
        let result = app.staticTexts["notification-dnd-contract-result"]
        let finished = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == 'passed' OR value BEGINSWITH 'failed:'"),
            object: result
        )
        XCTAssertEqual(XCTWaiter.wait(for: [finished], timeout: 10), .completed)
        capture(app, "notification-\(scenario)")
        XCTAssertEqual(result.value as? String, "passed")
    }

    @MainActor func testDoNotDisturbPersistsAndCanBeDisabledFromNotificationSettings() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--app-bars-layout-ui-test"]
        app.launch()
        defer { app.terminate() }
        func openNotifications() {
            XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
            app.buttons["my-preferences-entry"].tap()
            app.buttons["preferences-notifications"].tap()
        }
        openNotifications()
        let toggle = app.switches["notification-do-not-disturb"]
        capture(app, "notifications-before-do-not-disturb")
        XCTAssertTrue(toggle.waitForExistence(timeout: 5))
        XCTAssertEqual(toggle.value as? String, "0")
        // SwiftUI 的 switch AX 框包含整行标签；中心点落在空白区域。
        // 点截图中右侧实际可见的开关，保留同一真实 Toggle 及值断言。
        XCTAssertTrue(toggle.isHittable)
        toggle.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.5)).tap()
        XCTAssertEqual(toggle.value as? String, "1")
        capture(app, "notifications-do-not-disturb-enabled")
        app.terminate()
        app.launch()
        openNotifications()
        XCTAssertEqual(toggle.value as? String, "1")
        toggle.coordinate(withNormalizedOffset: CGVector(dx: 0.94, dy: 0.5)).tap()
        XCTAssertEqual(toggle.value as? String, "0")
        capture(app, "notifications-do-not-disturb-disabled")
    }

    // 对照真实列表 Button 内的同文标题、摘要与菜单，避免只检查字号常量。
    @MainActor func testIMConversationListUsesSelectedFontAndRelativeSizes() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--typography-ui-test", "--im-list-font-ui-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
        for family in ["notoSerif", "system", "notoSans"] {
            app.buttons["my-theme-entry"].tap()
            app.buttons[family == "notoSerif" ? "theme-dark" : "theme-light"].tap()
            app.navigationBars.buttons.firstMatch.tap()
            app.buttons["my-preferences-entry"].tap()
            app.buttons["preferences-font-family"].tap()
            app.buttons["font-family-\(family)"].tap()
            app.navigationBars.buttons.firstMatch.tap()
            app.navigationBars.buttons.firstMatch.tap()
            for preset in ["standard", "extraLarge"] {
                app.buttons["my-preferences-entry"].tap()
                app.buttons["preferences-font-size"].tap()
                app.buttons["font-size-\(preset)"].tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.navigationBars.buttons.firstMatch.tap()
                let menuHeight = app.staticTexts["偏好设置"].firstMatch.frame.height
                capture(app, "im-menu-\(family)-\(preset)")
                app.buttons["消息"].firstMatch.tap()
                let row = app.buttons["im-conversation-bars-peer-34"]
                let group = app.buttons["im-group-conversation-font-group"]
                XCTAssertTrue(row.waitForExistence(timeout: 10))
                XCTAssertTrue(group.waitForExistence(timeout: 5))
                let sameText = NSPredicate(format: "label == %@", "偏好设置")
                let title = row.staticTexts.matching(sameText).element(boundBy: 0)
                let preview = row.staticTexts.matching(sameText).element(boundBy: 1)
                let groupTitle = group.staticTexts.matching(sameText).element(boundBy: 0)
                let groupPreview = group.staticTexts.matching(sameText).element(boundBy: 1)
                XCTAssertTrue(preview.waitForExistence(timeout: 5))
                capture(app, "im-list-\(family)-\(preset)")
                let metrics = XCTAttachment(string: "\(family)/\(preset): menu=\(menuHeight), title=\(title.frame.height), preview=\(preview.frame.height), group=\(groupTitle.frame.height), groupPreview=\(groupPreview.frame.height)")
                metrics.name = "im-list-font-metrics-\(family)-\(preset)"; metrics.lifetime = .keepAlways; add(metrics)
                XCTAssertEqual(title.frame.height, menuHeight, accuracy: 0.4, "会话名应与菜单使用同一正文基准")
                XCTAssertEqual(groupTitle.frame.height, menuHeight, accuracy: 0.4, "群聊名应与菜单使用同一正文基准")
                XCTAssertEqual(preview.frame.height, menuHeight * 0.875, accuracy: 0.5, "摘要按正文的统一比例缩小")
                XCTAssertEqual(groupPreview.frame.height, preview.frame.height, accuracy: 0.4)
                app.buttons["我的"].firstMatch.tap()
            }
        }
        app.buttons["my-preferences-entry"].tap()
        app.buttons["preferences-font-size"].tap()
        app.buttons["font-size-standard"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["preferences-font-family"].tap()
        app.buttons["font-family-system"].tap()
    }

    @MainActor func testConversationDrawerUsesTheSelectedBodyFontAndSize() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--drawer-font-ui-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
        for family in ["system", "notoSans", "notoSerif"] {
            app.buttons["my-preferences-entry"].tap()
            app.buttons["preferences-font-family"].tap()
            app.buttons["font-family-\(family)"].tap()
            app.navigationBars.buttons.firstMatch.tap()
            app.navigationBars.buttons.firstMatch.tap()
            for preset in ["standard", "extraLarge"] {
                app.buttons["my-preferences-entry"].tap()
                app.buttons["preferences-font-size"].tap()
                app.buttons["font-size-\(preset)"].tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.buttons["创作中心"].firstMatch.tap()
                let body = app.staticTexts["偏好设置"].firstMatch
                XCTAssertTrue(body.waitForExistence(timeout: 10))
                let bodyHeight = body.frame.height
                capture(app, "drawer-body-\(family)-\(preset)")
                app.buttons["对话列表"].tap()
                let local = app.buttons["ai-conversation-history-ui-test"].staticTexts["偏好设置"]
                let remote = app.buttons["ai-remote-conversation-mac:drawer-font-mac:drawer-remote"].staticTexts["偏好设置"]
                XCTAssertTrue(local.waitForExistence(timeout: 5))
                XCTAssertTrue(remote.waitForExistence(timeout: 5))
                capture(app, "drawer-\(family)-\(preset)")
                XCTAssertEqual(local.frame.height, bodyHeight, accuracy: 0.4, "本机会话标题应使用正文基准")
                XCTAssertEqual(remote.frame.height, bodyHeight, accuracy: 0.4, "远端会话标题应使用正文基准")
                // 抽屉展开时，返回遮罩的大部分区域在屏幕外；点可见聊天卡片，
                // 再等待实际收回，避免把遮罩点击误当成底栏“我的”点击。
                app.coordinate(withNormalizedOffset: CGVector(dx: 0.96, dy: 0.5)).tap()
                XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
                    predicate: NSPredicate(format: "hittable == true"), object: app.buttons["对话列表"])],
                    timeout: 6), .completed)
                XCTAssertFalse(app.buttons["ai-session-return"].exists)
                app.buttons["我的"].firstMatch.tap()
                XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 5))
            }
        }
        app.buttons["my-preferences-entry"].tap()
        app.buttons["preferences-font-size"].tap()
        app.buttons["font-size-standard"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["preferences-font-family"].tap()
        app.buttons["font-family-system"].tap()
    }

    // 删除和屏蔽共用好友资料页。只触发确认与取消，不修改测试账号关系。
    @MainActor func testFriendProfileDestructiveActionsCanBeCancelled() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--typography-ui-test", "--contacts-profile-ui-test", "--legacy-contact-groups-ui-test"]
        app.launch()
        defer {
            XCUIDevice.shared.orientation = .portrait
            app.terminate()
        }
        XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
        let contacts = app.buttons["好友列表"].firstMatch
        XCTAssertTrue(contacts.waitForExistence(timeout: 6))
        if contacts.isHittable {
            contacts.tap()
        } else {
            // iOS 26 can publish an offscreen accessibility duplicate of the tab.
            app.coordinate(withNormalizedOffset: CGVector(dx: 0.69, dy: 0.933)).tap()
        }
        let first = app.buttons["friend-profile-bars-peer-0"]
        let second = app.buttons["friend-profile-bars-peer-1"]
        XCTAssertTrue(first.waitForExistence(timeout: 8))
        XCTAssertTrue(second.waitForExistence(timeout: 8))
        XCTAssertLessThan(first.frame.minY, second.frame.minY)
        XCTAssertEqual(first.frame.minX, second.frame.minX, accuracy: 1)
        XCTAssertFalse(app.staticTexts["历史分组"].exists)
        XCTAssertFalse(app.staticTexts["空分组"].exists)
        capture(app, "flat-contacts")
        for peer in ["0", "1"] {
            let row = app.buttons["friend-profile-bars-peer-" + peer]
            XCTAssertTrue(row.waitForExistence(timeout: 8))
            row.tap()
            let nickname = app.staticTexts["friend-profile-nickname"]
            XCTAssertTrue(nickname.waitForExistence(timeout: 8))
            let name = nickname.label
            for action in ["delete", "block"] {
                let deleting = action == "delete"
                XCUIDevice.shared.orientation = peer == "1" && !deleting ? .landscapeLeft : .portrait
                let trigger = app.buttons["friend-profile-" + action]
                XCTAssertTrue(trigger.waitForExistence(timeout: 5))
                if !trigger.isHittable { app.swipeUp() }
                trigger.tap()
                let alert = app.alerts.firstMatch
                XCTAssertTrue(alert.waitForExistence(timeout: 3))
                XCTAssertTrue(alert.staticTexts[deleting ? "删除好友？" : "屏蔽此用户？"].exists)
                XCTAssertTrue(alert.staticTexts.matching(NSPredicate(format: "label CONTAINS %@",name)).firstMatch.exists)
                XCTAssertTrue(alert.buttons[deleting ? "删除好友" : "屏蔽"].exists)
                XCTAssertTrue(alert.buttons["取消"].isHittable)
                capture(app,"profile-confirm-" + action + "-" + peer)
                alert.buttons["取消"].tap()
                XCTAssertTrue(trigger.waitForExistence(timeout: 3))
                XCTAssertTrue(app.buttons["friend-profile-message"].exists)
                XCTAssertEqual(nickname.label,name)
            }
            XCUIDevice.shared.orientation = .portrait
            app.navigationBars.buttons.firstMatch.tap()
        }
    }

    // 从正常联系人卡片进入资料页，对照同一个昵称，补上字体统一验收遗漏的导航路径。
    @MainActor func testContactProfileUsesTheSameBodyAsNicknameRow() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--typography-ui-test", "--contacts-profile-ui-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
        for family in ["system", "notoSans", "notoSerif"] {
            app.buttons["my-theme-entry"].tap()
            app.buttons[family == "notoSerif" ? "theme-dark" : "theme-light"].tap()
            app.navigationBars.buttons.firstMatch.tap()
            app.buttons["my-preferences-entry"].tap()
            app.buttons["preferences-font-family"].tap()
            app.buttons["font-family-\(family)"].tap()
            app.navigationBars.buttons.firstMatch.tap()
            app.navigationBars.buttons.firstMatch.tap()
            for preset in ["standard", "extraLarge"] {
                app.buttons["my-preferences-entry"].tap()
                app.buttons["preferences-font-size"].tap()
                app.buttons["font-size-\(preset)"].tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.buttons["好友列表"].firstMatch.tap()
                let row = app.buttons["friend-profile-bars-peer-0"]
                XCTAssertTrue(row.waitForExistence(timeout: 10))
                let rowHeight = app.staticTexts["边缘测试联系人 0"].firstMatch.frame.height
                XCTAssertFalse(app.staticTexts["sample-account-bars-peer-0"].exists)
                capture(app, "contacts-\(family)-\(preset)")
                row.tap()
                let nickname = app.staticTexts["friend-profile-nickname"]
                XCTAssertTrue(nickname.waitForExistence(timeout: 10))
                capture(app, "contact-profile-\(family)-\(preset)")
                XCTAssertEqual(nickname.frame.height, rowHeight, accuracy: 0.4,
                               "资料页昵称与联系人昵称应使用同一正文基准")
                XCTAssertEqual(app.staticTexts["friend-profile-account-id"].label, "sample-account-bars-peer-0")
                XCTAssertTrue(app.buttons["friend-profile-copy"].exists)
                XCTAssertTrue(app.buttons["friend-profile-message"].exists)
                app.navigationBars.buttons.firstMatch.tap()
                app.buttons["我的"].firstMatch.tap()
            }
        }
        app.buttons["好友列表"].firstMatch.tap()
        app.buttons["friend-profile-bars-peer-1"].tap()
        let longNickname = app.staticTexts["friend-profile-nickname"]
        XCTAssertTrue(longNickname.waitForExistence(timeout: 10))
        XCTAssertEqual(longNickname.label, "测试-Nickname-中英混合的很长昵称-LongContactName-完整资料")
        capture(app, "contact-profile-long-nickname-dark")
        app.buttons["friend-profile-copy"].tap()
        app.buttons["friend-profile-message"].tap()
        XCTAssertTrue(app.textViews["message-composer-text-view"].waitForExistence(timeout: 10))
        capture(app, "contact-profile-open-message")
        app.buttons["返回会话列表"].tap()
        app.buttons["我的"].firstMatch.tap()
        app.buttons["my-preferences-entry"].tap()
        app.buttons["preferences-font-size"].tap()
        app.buttons["font-size-standard"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["preferences-font-family"].tap()
        app.buttons["font-family-system"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["my-theme-entry"].tap()
        app.buttons["theme-light"].tap()
    }

    @MainActor func testMenuUsesTheSameBodyMetricsAsCreationText() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--menu-font-ui-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["my-preferences-entry"].waitForExistence(timeout: 15))
        for family in ["system", "notoSans", "notoSerif"] {
            app.buttons["my-preferences-entry"].tap()
            app.buttons["preferences-font-family"].tap()
            let choice = app.buttons["font-family-\(family)"]
            XCTAssertTrue(choice.waitForExistence(timeout: 5))
            choice.tap()
            XCTAssertTrue(choice.isSelected)
            capture(app, "family-\(family)")
            app.navigationBars.buttons.firstMatch.tap()
            app.navigationBars.buttons.firstMatch.tap()
            for preset in ["standard", "extraLarge"] {
                app.buttons["my-preferences-entry"].tap()
                app.buttons["preferences-font-size"].tap()
                app.buttons["font-size-\(preset)"].tap()
                app.navigationBars.buttons.firstMatch.tap()
                app.navigationBars.buttons.firstMatch.tap()
                let menu = app.staticTexts["偏好设置"].firstMatch
                XCTAssertTrue(menu.exists)
                let menuFrame = menu.frame
                capture(app, "menu-\(family)-\(preset)")
                app.buttons["创作中心"].firstMatch.tap()
                let body = app.staticTexts["偏好设置"].firstMatch
                XCTAssertTrue(body.waitForExistence(timeout: 10))
                let bodyFrame = body.frame
                capture(app, "body-\(family)-\(preset)")
                let metrics = XCTAttachment(string: "\(family)/\(preset): menu=\(menuFrame), body=\(bodyFrame)")
                metrics.name = "menu-body-font-metrics-\(family)-\(preset)"; metrics.lifetime = .keepAlways; add(metrics)
                XCTAssertEqual(menuFrame.height, bodyFrame.height, accuracy: 0.4, "同一字体正文不能因 List/NavigationLink 改变字号")
                app.buttons["我的"].firstMatch.tap()
            }
        }
        app.buttons["my-preferences-entry"].tap()
        app.buttons["preferences-font-size"].tap()
        app.buttons["font-size-standard"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["preferences-font-family"].tap()
        app.buttons["font-family-system"].tap()
    }

    @MainActor func testUnifiedFontsAndDarkThemeAcrossNormalTabs() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--markdown-breaks-ui-test", "--typography-ui-test"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["my-theme-entry"].waitForExistence(timeout: 15))
        app.buttons["my-theme-entry"].tap()
        app.buttons["theme-dark"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        capture(app, "dark-my-profile")
        for tab in ["消息", "好友列表", "云盘", "创作中心"] {
            app.buttons[tab].firstMatch.tap()
            if tab == "消息" {
                let peer = app.buttons["im-conversation-bars-peer-34"]
                XCTAssertTrue(peer.waitForExistence(timeout: 10))
                capture(app, "dark-messages")
                peer.tap()
                XCTAssertTrue(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "Expected:")).firstMatch.waitForExistence(timeout: 10))
                capture(app, "dark-im-markdown")
                app.buttons["返回会话列表"].tap()
            } else {
                if tab == "好友列表" {
                    XCTAssertTrue(app.staticTexts["边缘测试联系人 0"].waitForExistence(timeout: 5))
                } else if tab == "云盘" {
                    XCTAssertTrue(app.staticTexts["示例文件夹 Typography"].waitForExistence(timeout: 5))
                }
                capture(app, "dark-\(tab)")
            }
        }
        app.buttons["我的"].firstMatch.tap()
        app.buttons["my-preferences-entry"].tap()
        app.buttons["preferences-font-size"].tap()
        let preview = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "你好，Hello 麦作")).firstMatch
        var heights: [CGFloat] = []
        for preset in ["standard", "large", "extraLarge"] {
            app.buttons["font-size-\(preset)"].tap()
            XCTAssertTrue(preview.waitForExistence(timeout: 5))
            heights.append(preview.frame.height)
            capture(app, "font-\(preset)-markdown")
        }
        XCTAssertGreaterThan(heights[1], heights[0])
        XCTAssertGreaterThan(heights[2], heights[1])
        app.buttons["font-size-standard"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["my-theme-entry"].tap()
        app.buttons["theme-light"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        capture(app, "light-my-profile")
        app.buttons["创作中心"].firstMatch.tap()
        capture(app, "light-creation-markdown")
    }

    @MainActor func testReportTablesInIMAndCreationCenter() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-report-table-ui-test"]
        app.launch()
        defer { app.terminate() }
        func check(_ label: String) {
            for cell in ["场景", "MP4", "MSE", "序号", "平台", "Win"] {
                XCTAssertTrue(app.staticTexts[cell].firstMatch.waitForExistence(timeout: 8), cell)
            }
            capture(app, label)
        }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        check("im-report-table")
        app.buttons["返回会话列表"].tap()
        app.buttons["创作中心"].tap()
        check("creator-report-table")
    }

    @MainActor func testMarkdownTableBreaksInIMAndCreationCenter() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test"]
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        let cell = app.staticTexts.matching(NSPredicate(format: "label == %@",
            "Expected:\n320x180\n\ndetails")).firstMatch
        XCTAssertTrue(cell.waitForExistence(timeout: 15))
        let literal = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "literal <br>")).firstMatch
        XCTAssertTrue(literal.exists)
        capture(app, "markdown-im-table-breaks")
        app.buttons["返回会话列表"].tap()
        app.buttons["创作中心"].tap()
        XCTAssertTrue(cell.waitForExistence(timeout: 15))
        XCTAssertTrue(literal.exists)
        capture(app, "markdown-creation-table-breaks")
    }

    @MainActor func testCjkStrongLabelsInIMAndCreationCenter() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--markdown-breaks-ui-test", "--markdown-cjk-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch()
        defer { app.terminate() }
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15)); peer.tap()
        let label = app.staticTexts.matching(NSPredicate(format: "label == %@", "软解：强制关闭 NV12 上传优化。")).firstMatch
        let second = app.staticTexts.matching(NSPredicate(format: "label == %@", "硬解 NT：保留补 RENDER_TARGET 标志的候选改动。")).firstMatch
        XCTAssertTrue(label.waitForExistence(timeout: 10)); XCTAssertTrue(second.exists)
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "**软解：**")).firstMatch.exists)
        capture(app, "cjk-strong-im-original-message")
        app.buttons["返回会话列表"].tap(); app.buttons["创作中心"].tap()
        XCTAssertTrue(label.waitForExistence(timeout: 10)); XCTAssertTrue(second.exists)
        XCTAssertFalse(app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "**软解：**")).firstMatch.exists)
        capture(app, "cjk-strong-creation-original-message")
    }

    @MainActor func testStorageOverviewAndPreviewStayOnFirstScreen() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        let entry = app.buttons["my-storage-entry"]
        XCTAssertTrue(entry.waitForExistence(timeout: 10))
        entry.tap()
        let preview = app.buttons["storage-preview-all"]
        XCTAssertTrue(preview.waitForExistence(timeout: 10))
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == true"), object: preview)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 15), .completed)
        capture(app, "storage-overview")
        XCTAssertTrue(app.staticTexts["storage-total-size"].isHittable)
        XCTAssertTrue(app.staticTexts["storage-eligible-size"].isHittable)
        XCTAssertFalse(app.buttons["storage-clean-workspace"].exists)
        XCTAssertTrue(app.staticTexts["创作工作区"].isHittable)
        let rules = app.buttons["storage-rules"]
        XCTAssertTrue(rules.isHittable)
        // DisclosureGroup can propagate its identifier to the expanded row.
        // Assert the user-visible rule, both before and after expansion.
        let detail = app.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", "24 小时")).firstMatch
        XCTAssertFalse(detail.exists)
        rules.tap()
        XCTAssertTrue(detail.waitForExistence(timeout: 4))
        capture(app, "storage-rules-visible")
        rules.tap()
        if !preview.isHittable { app.swipeDown() }
        preview.tap()
        XCTAssertTrue(app.alerts.firstMatch.waitForExistence(timeout: 10))
        capture(app, "storage-review-only")
        let cancel = app.buttons["取消"].firstMatch
        let none = app.buttons["好"]
        if cancel.waitForExistence(timeout: 3) { cancel.tap() }
        else { XCTAssertTrue(none.waitForExistence(timeout: 3)); none.tap() }
        XCTAssertTrue(preview.waitForExistence(timeout: 3))
    }

    @MainActor func testMyPagesKeepWorkingPreferencesAndSafeCleanupConfirmation() {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch()
        defer { app.terminate() }
        XCTAssertTrue(app.buttons["personal-profile-entry"].waitForExistence(timeout: 15))
        capture(app, "my-page")
        app.buttons["my-account-entry"].tap()
        capture(app, "my-account-connection")
        app.navigationBars.buttons.firstMatch.tap()
        XCTAssertFalse(app.staticTexts["500"].exists)
        XCTAssertFalse(app.buttons["升级套餐"].exists)
        app.buttons["my-theme-entry"].tap()
        XCTAssertTrue(app.buttons["theme-system"].waitForExistence(timeout: 5))
        let previousTheme = ["system", "light", "dark"].first { app.buttons["theme-\($0)"].isSelected } ?? "system"
        app.buttons["theme-dark"].tap()
        XCTAssertTrue(app.buttons["theme-dark"].isSelected)
        capture(app, "my-theme-dark")
        app.buttons["theme-system"].tap()
        app.buttons["theme-\(previousTheme)"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.buttons["my-preferences-entry"].tap()
        XCTAssertTrue(app.buttons["preferences-font-size"].waitForExistence(timeout: 5))
        capture(app, "my-preferences")
        app.buttons["preferences-font-size"].tap()
        let previousSize = ["system", "standard", "large", "extraLarge"].first {
            app.buttons["font-size-\($0)"].isSelected
        } ?? "system"
        app.buttons["font-size-large"].tap()
        XCTAssertTrue(app.staticTexts["font-size-preview"].exists)
        capture(app, "my-font-large")
        app.buttons["font-size-\(previousSize)"].tap()
        app.navigationBars.buttons.firstMatch.tap()
        app.navigationBars.buttons.firstMatch.tap()

        app.buttons["my-storage-entry"].tap()
        XCTAssertTrue(app.staticTexts["storage-total-size"].waitForExistence(timeout: 15))
        capture(app, "my-storage")
        let preview = app.buttons["storage-preview-all"]
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == true"), object: preview)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 15), .completed)
        preview.tap()
        // QA 只查看精确预览并取消，不执行共享临时目录清理。
        let noFiles = app.buttons["好"]
        XCTAssertTrue(app.alerts.firstMatch.waitForExistence(timeout: 10))
        capture(app, "my-storage-preview-or-empty")
        if noFiles.exists { noFiles.tap() } else { dismissSystemPrompt(app) }
        app.navigationBars.buttons.firstMatch.tap()

        let about = app.buttons["my-about-entry"]
        if !about.isHittable { app.swipeUp() }
        about.tap()
        XCTAssertTrue(app.buttons["about-export-logs"].waitForExistence(timeout: 5))
        // App 内的版本信息应显示用户安装时看到的中文名。
        XCTAssertTrue(app.staticTexts["麦作"].waitForExistence(timeout: 5))
        capture(app, "my-about")
        app.buttons["about-export-logs"].tap()
        XCTAssertTrue(app.buttons["最近 1 小时"].waitForExistence(timeout: 5))
        dismissSystemPrompt(app)
        app.buttons["about-clear-logs"].tap()
        XCTAssertTrue(app.sheets.firstMatch.waitForExistence(timeout: 5))
        capture(app, "my-clear-logs-confirmation")
        dismissSystemPrompt(app)
        app.navigationBars.buttons.firstMatch.tap()
        let logout = app.buttons["my-logout"]
        if !logout.isHittable { app.swipeUp() }
        logout.tap()
        XCTAssertTrue(app.sheets.firstMatch.waitForExistence(timeout: 5))
        capture(app, "my-logout-confirmation")
        dismissSystemPrompt(app)
        XCTAssertTrue(app.navigationBars["我的"].exists)
    }

    @MainActor private func launchIMToolTimelineFixture(largeRun: Bool = false, longCommand: Bool = false, structuredArguments: Bool = false, edits: Bool = false) -> XCUIApplication {
        XCUIDevice.shared.orientation = .portrait
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--im-tool-timeline-ui-test",
            "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launchEnvironment["MAICHAT_IM_TOOL_LARGE_RUN"] = largeRun ? "1" : "0"
        app.launchEnvironment["MAICHAT_IM_TOOL_LONG_COMMAND"] = longCommand ? "1" : "0"
        app.launchEnvironment["MAICHAT_IM_TOOL_ARGUMENTS"] = structuredArguments ? "1" : "0"
        app.launchEnvironment["MAICHAT_IM_FILE_CHANGE"] = edits ? "1" : "0"
        app.launch()
        let peer = app.buttons["im-conversation-bars-peer-34"]
        XCTAssertTrue(peer.waitForExistence(timeout: 15))
        peer.tap()
        return app
    }

    /// AX的Markdown外框包含内部留白；从同一张截图比较实际字形，避免把容器边缘当文字起点。
    private func renderedTextLeading(_ image: UIImage, in frame: CGRect, viewport: CGRect, firstLine: Bool) -> CGFloat? {
        guard let cg = image.cgImage, viewport.width > 0 else { return nil }
        let scale = CGFloat(cg.width) / viewport.width
        let region = CGRect(x: (frame.minX - viewport.minX) * scale,
                            y: (frame.minY - viewport.minY) * scale,
                            width: min(frame.width, 200) * scale,
                            height: (firstLine ? min(frame.height, 44) : frame.height) * scale).integral
        guard let crop = cg.cropping(to: region), crop.width > 0, crop.height > 0 else { return nil }
        let width = crop.width, height = crop.height
        var pixels = [UInt8](repeating: 0, count: width * height * 4)
        return pixels.withUnsafeMutableBytes { raw -> CGFloat? in
            guard let context = CGContext(data: raw.baseAddress, width: width, height: height,
                bitsPerComponent: 8, bytesPerRow: width * 4, space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue | CGBitmapInfo.byteOrder32Big.rawValue),
                  let data = raw.bindMemory(to: UInt8.self).baseAddress else { return nil }
            context.draw(crop, in: CGRect(x: 0, y: 0, width: CGFloat(width), height: CGFloat(height)))
            for x in 0..<width {
                for y in 0..<height {
                    let offset = (y * width + x) * 4
                    if data[offset] < 180 && data[offset + 1] < 180 && data[offset + 2] < 180 && data[offset + 3] > 200 {
                        return viewport.minX + (region.minX + CGFloat(x)) / scale
                    }
                }
            }
            return nil
        }
    }

    @MainActor private func bringIMToolElementIntoView(_ element: XCUIElement,
                                                     app: XCUIApplication, towardTop: Bool) {
        let timeline = app.scrollViews["im-message-timeline"]
        let composer = app.textViews["message-composer-text-view"]
        // AX can report an element behind a translucent navigation/composer bar
        // as hittable. Require its actual button rectangle inside the visible canvas.
        for _ in 0..<14 {
            let top = max(timeline.frame.minY, app.buttons["chatRemoteDesktop"].frame.maxY) + 12
            let bottom = min(timeline.frame.maxY, composer.frame.minY) - 12
            if element.exists, element.isHittable,
               element.frame.minY >= top, element.frame.maxY <= bottom { return }
            if element.exists, element.frame.minY < top { timeline.swipeDown() }
            else if element.exists, element.frame.maxY > bottom { timeline.swipeUp() }
            else if towardTop { timeline.swipeDown() }
            else { timeline.swipeUp() }
        }
        XCTFail("工具控件必须实际滚到导航栏和输入栏之间，不能点击遮挡区域")
    }

    @MainActor private func waitIMToolValue(_ element: XCUIElement, equals value: String) {
        let updated = XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "value == %@", value), object: element)
        XCTAssertEqual(XCTWaiter.wait(for: [updated], timeout: 5), .completed)
    }

    @MainActor private func dismissSystemPrompt(_ app: XCUIApplication) {
        if app.buttons["取消"].exists { app.buttons["取消"].tap(); return }
        // 当前系统会把确认框适配成 popover，取消由点击外部完成，不渲染取消行。
        let dismiss = app.otherElements["PopoverDismissRegion"]
        XCTAssertTrue(dismiss.exists)
        dismiss.coordinate(withNormalizedOffset: CGVector(dx: 0.03, dy: 0.5)).tap()
    }

    @MainActor private func capture(_ app: XCUIApplication, _ name: String) {
        let image = XCTAttachment(screenshot: app.screenshot())
        image.name = name
        image.lifetime = .keepAlways
        add(image)
    }
}
