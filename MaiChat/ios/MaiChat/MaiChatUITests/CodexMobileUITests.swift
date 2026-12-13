import XCTest

final class CodexMobileUITests: XCTestCase {
    @MainActor private func launch(_ scenario: String) async throws -> XCUIApplication {
        var request = URLRequest(url: URL(string: "http://127.0.0.1:18467/test/reset")!)
        request.httpMethod = "POST"; request.httpBody = try JSONSerialization.data(withJSONObject: ["case": scenario])
        let (_, response) = try await URLSession.shared.data(for: request)
        XCTAssertEqual((response as? HTTPURLResponse)?.statusCode, 204)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-codex-mobile-ui-test", "--im-group-ui-test"]
        app.launchEnvironment["MAICHAT_CODEX_TEST_PORT"] = "18467"
        app.launchEnvironment["MAICHAT_CODEX_TEST_RUN"] = UUID().uuidString
        if scenario == "file-cancel" { app.launchEnvironment["MAICHAT_CODEX_TEST_CANCEL_PREPARED_FILE"] = "1" }
        if scenario == "cloud" {
            let (certificate, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18449/test/cert")!)
            var reset = URLRequest(url: URL(string: "http://127.0.0.1:18449/test/reset")!); reset.httpMethod = "POST"
            _ = try await URLSession.shared.data(for: reset)
            app.launchArguments.append("--owned-codex-cloud-ui-test")
            app.launchEnvironment["MAICHAT_LOCAL_UI_PHONE"] = "sync-ui-test"
            app.launchEnvironment["MAICHAT_LOCAL_UI_PASSWORD"] = "local sync UI test passphrase"
            app.launchEnvironment["MAICHAT_LOCAL_UI_AUTH_PORT"] = "18190"
            app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_URL"] = "https://localhost:18448"
            app.launchEnvironment["MAICHAT_LOCAL_CLOUD_DRIVE_CA_BASE64"] = certificate.base64EncodedString()
        }
        app.launch()
        continueAfterFailure = false
        let creator = app.buttons["创作中心"]
        XCTAssertTrue(creator.waitForExistence(timeout: 20))
        creator.tap()
        let input = app.textViews["ai-composer"]
        XCTAssertTrue(input.waitForExistence(timeout: 15))
        let original = input.frame
        try newCodex(app)
        XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 35))
        XCTAssertTrue(creator.exists)
        XCTAssertTrue(app.buttons["展开更多功能"].exists)
        XCTAssertTrue(app.buttons["切换到按住转文字"].exists)
        XCTAssertFalse(app.textFields["codex-composer"].exists)
        XCTAssertEqual(input.frame.width, original.width, accuracy: 1)
        XCTAssertEqual(input.frame.minY, original.minY, accuracy: 2)
        if scenario == "text" {
            let proof = XCTAttachment(screenshot: app.screenshot())
            proof.name = "shared-creator-welcome"; proof.lifetime = .keepAlways; add(proof)
            app.buttons["展开更多功能"].tap()
            XCTAssertTrue(app.buttons["相册"].waitForExistence(timeout: 4))
            app.buttons["收起更多功能"].tap()
        }
        input.tap(); input.typeText("Owned mobile test\n")
        return app
    }
    @MainActor private func openDrawer(_ app: XCUIApplication) {
        app.buttons["对话列表"].tap()
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == true AND hittable == true"), object: app.buttons["新对话"])
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 8), .completed)
    }
    @MainActor private func newCodex(_ app: XCUIApplication) throws {
        openDrawer(app)
        app.buttons["新对话"].tap()
        XCTAssertTrue(app.buttons["Codex 对话"].waitForExistence(timeout: 5))
        app.buttons["Codex 对话"].tap()
    }
    // Look for an actual thin line across the canvas, not the edge of a
    // short bubble, a separator identifier or an invisible SwiftUI overlay.
    @MainActor private func checkDivider(_ app: XCUIApplication, above: String, below: String, name: String,
                                         separated: Bool = true) throws {
        // The drawer can contain the same prompt as a thread title. Only
        // measure labels in the ordinary visible transcript.
        let timeline = app.scrollViews[name == "im-divider" ? "im-message-timeline" : "ai-message-timeline"]
        func label(_ text: String) -> XCUIElement {
            timeline.staticTexts.matching(NSPredicate(format: "label CONTAINS %@", text)).firstMatch
        }
        let upper = label(above), lower = label(below)
        XCTAssertTrue(lower.waitForExistence(timeout: 30))
        XCTAssertTrue(upper.waitForExistence(timeout: 5))
        // Some inline timestamp accessibility frames include the bubble's
        // vertical padding. Sample between text centers in the same snapshot.
        // Wait for the native response's keyboard-follow animation to settle
        // before sampling separate AX frames against the rendered pixels.
        let ready = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            upper.isHittable && lower.isHittable
        }, object: nil)
        XCTAssertEqual(XCTWaiter.wait(for: [ready], timeout: 5), .completed)
        let top = upper.frame.midY, bottom = lower.frame.midY
        print("Owned divider centers", name, top, bottom)
        guard bottom > top + 10 else { return XCTFail("Message rows are not ordered") }
        let shot = app.screenshot()
        let proof = XCTAttachment(screenshot: shot)
        proof.name = name; proof.lifetime = .keepAlways; add(proof)
        let image = try XCTUnwrap(shot.image.cgImage)
        let scale = CGFloat(image.width) / app.frame.width
        let region = CGRect(x: 32 * scale, y: (top + 1) * scale,
                            width: CGFloat(image.width) - 64 * scale, height: (bottom - top - 2) * scale).integral
        let crop = try XCTUnwrap(image.cropping(to: region))
        let w = crop.width, h = crop.height
        guard h > 2 * Int(3 * scale) else { return XCTFail("Message boundary was clipped") }
        var bytes = [UInt8](repeating: 0, count: w * h)
        try bytes.withUnsafeMutableBytes { raw in
            let ctx = try XCTUnwrap(CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8,
                bytesPerRow: w, space: CGColorSpaceCreateDeviceGray(), bitmapInfo: CGImageAlphaInfo.none.rawValue))
            ctx.draw(crop, in: CGRect(x: 0, y: 0, width: w, height: h))
        }
        let step = Int(3 * scale)
        let stripes = (step..<(h - step)).filter { y in
            var contrasting = 0
            for x in 0..<w {
                let i = y * w + x
                let delta = Int(bytes[i]) - Int(bytes[i - step * w])
                let other = Int(bytes[i]) - Int(bytes[i + step * w])
                if abs(delta) >= 5 && abs(other) >= 5 && delta * other > 0 { contrasting += 1 }
            }
            return contrasting * 10 >= 9 * w
        }
        print("Owned message divider", name, stripes, "gap", bottom - top)
        if !separated {
            XCTAssertTrue(stripes.isEmpty, "One response must not acquire separators between its own fragments")
            return
        }
        XCTAssertFalse(stripes.isEmpty, "Missing full-width message separator")
        if let first = stripes.first, let last = stripes.last {
            XCTAssertLessThanOrEqual(last - first + 1, Int(ceil(0.5 * scale)) + 1)
        }
    }

    @MainActor func testIMMessageDividerReference() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-local-history-navigation-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launch(); defer { app.terminate() }
        let row = app.buttons["im-conversation-sim-friend-a"]
        XCTAssertTrue(row.waitForExistence(timeout: 10)); row.tap()
        try checkDivider(app, above: "OWNED LOCAL HISTORY 18", below: "OWNED LOCAL HISTORY 19", name: "im-divider")
    }

    @MainActor func testMaiCreatorMessageDivider() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-history-ui-test"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch(); defer { app.terminate() }
        try checkDivider(app, above: "历史消息 78", below: "历史消息 79", name: "mai-divider")
    }

    @MainActor func testToolDisclosureWithinOneCreatorMessageHasNoExtraDivider() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--my-settings-ui-test", "--tool-order-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        app.launch(); defer { app.terminate() }
        let tab = app.buttons["创作中心"]
        XCTAssertTrue(tab.waitForExistence(timeout: 10)); tab.tap()
        let summary = app.buttons.matching(NSPredicate(format: "label CONTAINS %@", "file_read ×1")).firstMatch
        XCTAssertTrue(summary.waitForExistence(timeout: 8))
        for state in ["collapsed", "expanded"] {
            if state == "expanded" { summary.tap() }
            try checkDivider(app, above: "先检查文件，再执行处理。", below: "A 段说明：文件检查已经完成。",
                             name: "same-owner-" + state, separated: false)
        }
    }

    @MainActor func testCodexCreatorMessageDivider() async throws {
        let app = try await launch("text")
        defer { app.terminate() }
        try checkDivider(app, above: "Owned mobile test", below: "OWNED CODEX MOBILE RESPONSE", name: "codex-divider")
    }

    @MainActor func testCreatorMenusHaveTheSameRowsAndFitContent() async throws {
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--owned-codex-mobile-ui-test", "--im-group-ui-test"]
        app.launchEnvironment["MAICHAT_CODEX_TEST_PORT"] = "18467"
        app.launchEnvironment["MAICHAT_CODEX_TEST_RUN"] = UUID().uuidString
        continueAfterFailure = false
        app.launch()
        defer { app.terminate() }
        let creator = app.buttons["创作中心"]
        XCTAssertTrue(creator.waitForExistence(timeout: 12))
        creator.tap()
        let panel = app.descendants(matching: .any).matching(identifier: "ai-action-panel").firstMatch
        var firstFrame: CGRect?
        for engine in ["Mai", "Codex"] {
            if engine == "Codex" {
                try newCodex(app)
                XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 15))
            }
            let more = app.buttons["更多"]
            XCTAssertTrue(more.waitForExistence(timeout: 6))
            more.tap()
            XCTAssertTrue(panel.waitForExistence(timeout: 4))
            let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
            shot.name = engine + "-actions"; shot.lifetime = .keepAlways; add(shot)
            let primary = app.buttons["ai-primary-model-settings"]
            let effort = app.buttons["思考强度"]
            let policy = app.buttons["操作权限"]
            let clear = app.buttons["清空当前对话"]
            XCTAssertTrue(primary.exists && effort.exists && policy.exists && clear.exists)
            XCTAssertLessThan(primary.frame.minY, effort.frame.minY)
            XCTAssertLessThan(effort.frame.minY, policy.frame.minY)
            XCTAssertLessThan(policy.frame.minY, clear.frame.minY)
            if let firstFrame {
                XCTAssertEqual(firstFrame.height, panel.frame.height, accuracy: 1)
                XCTAssertEqual(firstFrame.maxX, panel.frame.maxX, accuracy: 1)
                XCTAssertFalse(policy.isEnabled)
                XCTAssertFalse(clear.isEnabled)
            } else { firstFrame = panel.frame }
            XCTAssertEqual(panel.frame.maxY, clear.frame.maxY, accuracy: 2)
            if engine == "Codex" {
                primary.tap()
                XCTAssertTrue(app.buttons["ai-primary-model-gpt-6.1-sol"].waitForExistence(timeout: 4))
                XCTAssertFalse(app.buttons["ai-primary-model-local"].exists)
                XCTAssertFalse(app.buttons["ai-primary-model-deepseek-flash"].exists)
                primary.tap()
                XCTAssertTrue(app.buttons["ai-primary-model-gpt-6.1-sol"].waitForNonExistence(timeout: 4))
                XCTAssertEqual(panel.frame.height, firstFrame!.height, accuracy: 1)
            }
            app.coordinate(withNormalizedOffset: .zero).withOffset(.init(dx: panel.frame.midX, dy: panel.frame.maxY + 22)).tap()
            XCTAssertTrue(panel.waitForNonExistence(timeout: 4))
        }
    }

    @MainActor func testOriginalNativeResponseAndHistoryReopen() async throws {
        let app = try await launch("text")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE RESPONSE")).firstMatch.waitForExistence(timeout: 35))
        XCTAssertFalse(app.staticTexts["codex-error"].exists, app.staticTexts["codex-error"].debugDescription)
        let attachment = XCTAttachment(screenshot: app.screenshot()); attachment.name = "ios-codex-original-response"; attachment.lifetime = .keepAlways; add(attachment)
        try newCodex(app)
        XCTAssertTrue(app.staticTexts["从这里开始创作"].waitForExistence(timeout: 10))
        openDrawer(app)
        let conversations = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "codex-session-"))
        let conversation = conversations.element(boundBy: 1)
        XCTAssertTrue(conversation.waitForExistence(timeout: 10))
        conversation.tap()
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE RESPONSE")).firstMatch.waitForExistence(timeout: 15))
    }
    @MainActor func testBothEnginesShareTheSameDrawerComposerAndDraftBoundary() async throws {
        let app = try await launch("text")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE RESPONSE")).firstMatch.waitForExistence(timeout: 35))
        let input = app.textViews["ai-composer"]
        input.tap()
        input.typeText("Codex-only draft")
        openDrawer(app)
        let local = app.buttons["ai-conversation-switch-A"]
        XCTAssertTrue(local.waitForExistence(timeout: 5))
        local.tap()
        XCTAssertTrue(input.waitForExistence(timeout: 8))
        XCTAssertNotEqual(input.value as? String, "Codex-only draft")
        input.tap()
        input.typeText("Mai-only draft")
        openDrawer(app)
        let native = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "codex-session-")).firstMatch
        XCTAssertTrue(native.waitForExistence(timeout: 5))
        native.tap()
        let restored = XCTNSPredicateExpectation(predicate: NSPredicate(format: "value == %@", "Codex-only draft"), object: input)
        XCTAssertEqual(XCTWaiter.wait(for: [restored], timeout: 8), .completed)
        XCTAssertEqual(app.textViews.matching(identifier: "ai-composer").count, 1)
        app.buttons["更多"].tap()
        XCTAssertTrue(app.buttons["ai-primary-model-settings"].waitForExistence(timeout: 5))
        XCTAssertFalse(app.buttons["返回"].exists)
    }

    @MainActor func testProtectedSendWaitsForLiveApproval() async throws {
        let app = try await launch("send")
        let allow = app.buttons["Allow once"]
        XCTAssertTrue(allow.waitForExistence(timeout: 30))
        XCTAssertTrue(app.staticTexts["等待授权"].exists)
        var (before, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        var status = try JSONSerialization.jsonObject(with: before) as! [String: Any]
        XCTAssertEqual((status["outputs"] as? [Any])?.count, 0)
        let approval = XCTAttachment(screenshot: app.screenshot()); approval.name = "ios-codex-live-send-approval"; approval.lifetime = .keepAlways; add(approval)
        allow.tap()
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE TOOL RESULT")).firstMatch.waitForExistence(timeout: 30))
        (before, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        status = try JSONSerialization.jsonObject(with: before) as! [String: Any]
        let outputs = status["outputs"] as? [[String: Any]] ?? []
        XCTAssertEqual(outputs.count, 1)
        XCTAssertTrue(String(describing: outputs.first?["output"] ?? "").contains("sent"))
    }
    @MainActor func testSharedOrdinaryContactToolUsesOriginalCoreResult() async throws {
        let app = try await launch("contacts")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE TOOL RESULT")).firstMatch.waitForExistence(timeout: 35))
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        let status = try JSONSerialization.jsonObject(with: data) as! [String: Any]
        XCTAssertEqual((status["tools"] as? [String])?.count, 14)
        XCTAssertFalse((status["tools"] as? [String] ?? []).contains("maichat_broadcast_text"))
        let outputs = status["outputs"] as? [[String: Any]] ?? []
        XCTAssertEqual(outputs.count, 1)
        let text = outputs.first?["output"] as? String ?? ""
        let result = try JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String: Any]
        XCTAssertEqual((result?["contacts"] as? [Any])?.count, 2)
        let attachment = XCTAttachment(screenshot: app.screenshot()); attachment.name = "ios-codex-shared-tool-result"; attachment.lifetime = .keepAlways; add(attachment)
    }
    @MainActor func testSixOrdinaryIMQueries() async throws {
        let app = try await launch("queries")
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE TOOL RESULT")).firstMatch.waitForExistence(timeout: 40))
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        let status = try JSONSerialization.jsonObject(with: data) as! [String: Any]
        let outputs = status["outputs"] as? [[String: Any]] ?? []
        let unique = Dictionary(outputs.map { ($0["call_id"] as! String, $0) }, uniquingKeysWith: { _, last in last })
        XCTAssertEqual(unique.count, 6)
        let messages = unique["owned-mobile-call-4"]?["output"] as? String ?? ""
        let search = unique["owned-mobile-call-5"]?["output"] as? String ?? ""
        XCTAssertTrue(messages.contains("owned Codex reply source"), messages)
        XCTAssertTrue(search.contains("owned Codex reply source"), search)
        XCTAssertFalse(app.staticTexts["codex-error"].exists, app.staticTexts["codex-error"].debugDescription)
    }
    @MainActor func testApprovedAttachmentAndQuotedReply() async throws {
        for scenario in ["file", "reply"] {
            let app = try await launch(scenario)
            let allow = app.buttons["Allow once"]
            XCTAssertTrue(allow.waitForExistence(timeout: 30)); allow.tap()
            XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE TOOL RESULT")).firstMatch.waitForExistence(timeout: 30))
            let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
            let status = try JSONSerialization.jsonObject(with: data) as! [String: Any]
            let outputs = status["outputs"] as? [[String: Any]] ?? []
            XCTAssertEqual(outputs.count, 1)
            XCTAssertTrue(String(describing: outputs.first?["output"] ?? "").contains("sent"), String(describing: outputs))
            XCTAssertFalse(app.staticTexts["codex-error"].exists, app.staticTexts["codex-error"].debugDescription)
            app.terminate()
        }
    }
    @MainActor func testStopBeforeApprovalRetiresTheOriginalCall() async throws {
        let app = try await launch("send")
        XCTAssertTrue(app.buttons["Allow once"].waitForExistence(timeout: 30))
        app.buttons["停止"].tap()
        let retired = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: app.buttons["Allow once"])
        XCTAssertEqual(XCTWaiter.wait(for: [retired], timeout: 15), .completed)
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        let status = try JSONSerialization.jsonObject(with: data) as! [String: Any]
        XCTAssertEqual((status["outputs"] as? [Any])?.count, 0)
    }

    @MainActor func testStopAfterFilePreparationCannotDispatchQueuedSDKWork() async throws {
        let app = try await launch("file-cancel")
        let allow = app.buttons["Allow once"]
        XCTAssertTrue(allow.waitForExistence(timeout: 30)); allow.tap()
        let release = app.buttons["codex-release-file"]
        let prepared = XCTNSPredicateExpectation(predicate: NSPredicate(format: "enabled == true"), object: release)
        XCTAssertEqual(XCTWaiter.wait(for: [prepared], timeout: 20), .completed)
        app.buttons["停止"].tap(); release.tap()
        XCTAssertTrue(app.staticTexts["codex-prepared-discarded"].waitForExistence(timeout: 15))
        XCTAssertEqual(app.staticTexts["codex-owned-file-dispatches"].label, "0")
    }
    @MainActor func testFiveOrdinaryCloudToolsUseTheSharedTLSCore() async throws {
        let app = try await launch("cloud")
        // Follow the original shared policy: upload requires a live approval;
        // reads and a new download inside the authorized workspace do not.
        let allow = app.buttons["Allow once"]
        XCTAssertTrue(allow.waitForExistence(timeout: 50)); allow.tap()
        XCTAssertTrue(app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", "OWNED CODEX MOBILE TOOL RESULT")).firstMatch.waitForExistence(timeout: 30))
        let (data, _) = try await URLSession.shared.data(from: URL(string: "http://127.0.0.1:18467/test/status")!)
        let status = try JSONSerialization.jsonObject(with: data) as! [String: Any]
        let outputs = status["outputs"] as? [[String: Any]] ?? []
        let unique = Dictionary(outputs.map { ($0["call_id"] as! String, $0) }, uniquingKeysWith: { _, last in last })
        XCTAssertEqual(unique.count, 5)
        XCTAssertTrue(String(describing: unique["owned-mobile-call-0"]?["output"] ?? "").contains("accepted"))
        XCTAssertTrue(String(describing: unique["owned-mobile-call-1"]?["output"] ?? "").contains("owned-codex.png"))
        XCTAssertTrue(String(describing: unique["owned-mobile-call-2"]?["output"] ?? "").contains("owned-codex.png"))
        XCTAssertTrue(String(describing: unique["owned-mobile-call-3"]?["output"] ?? "").contains("folders"))
        XCTAssertTrue(String(describing: unique["owned-mobile-call-4"]?["output"] ?? "").contains("owned-downloaded.png"))
        XCTAssertFalse(app.staticTexts["codex-error"].exists, app.staticTexts["codex-error"].debugDescription)
        let groups = app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "agent-tool-group-"))
        XCTAssertEqual(groups.count, 1)
        let group = groups.firstMatch
        XCTAssertEqual(group.value as? String, "collapsed")
        group.tap()
        XCTAssertEqual(group.value as? String, "expanded")
        XCTAssertEqual(app.buttons.matching(NSPredicate(format: "identifier BEGINSWITH %@", "conversation-tool-")).count, 5)
        group.tap()
        XCTAssertEqual(group.value as? String, "collapsed")
        let proof = XCTAttachment(screenshot: app.screenshot()); proof.name = "ios-codex-cloud-five"; proof.lifetime = .keepAlways; add(proof)
    }

}
