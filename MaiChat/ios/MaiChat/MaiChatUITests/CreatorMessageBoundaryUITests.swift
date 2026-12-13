import XCTest

final class CreatorMessageBoundaryUITests: XCTestCase {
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
            XCTAssertEqual(last - first + 1, max(1, Int((0.5 * scale).rounded())))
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
}
