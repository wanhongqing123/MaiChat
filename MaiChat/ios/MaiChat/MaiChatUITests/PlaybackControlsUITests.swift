import XCTest

final class PlaybackControlsUITests: XCTestCase {
    @MainActor func testPausedDragPreviewsFrameAndTimeBeforeRelease() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-seek-ui-test"]
        app.launch()
        defer { app.terminate() }

        let time = app.staticTexts["ffplay-time"]
        let slider = app.sliders["ffplay-seek"]
        let pause = app.buttons["ffplay-pause"]
        XCTAssertTrue(time.waitForExistence(timeout: 20))
        let video = app.images["ffplay-video-surface"]
        let readyBy = Date().addingTimeInterval(15)
        while Date() < readyBy {
            if !time.exists { video.tap() }
            if time.exists && time.label.hasSuffix("/ 0:20") { break }
            Thread.sleep(forTimeInterval: 0.2)
        }
        XCTAssertTrue(time.exists && time.label.hasSuffix("/ 0:20"))
        if pause.label != "播放视频" { pause.tap() }
        XCTAssertEqual(pause.label, "播放视频")
        app.buttons["agent-seek-six-seconds"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:06 / 0:20"), object: time)], timeout: 6), .completed)
        // Use screen pixels while the touch is still down. Polling the slider after release
        // would also pass with the old release-only behavior.
        let screen = XCUIScreen.main
        let original = screen.screenshot()
        let surface = app.images["ffplay-video-surface"].frame
        let picture = CGRect(x: surface.midX - surface.width * 0.15, y: surface.midY - 15,
                             width: surface.width * 0.3, height: 30)
        let clock = CGRect(x: time.frame.minX, y: time.frame.minY, width: min(35, time.frame.width), height: time.frame.height)
        let scale = original.image.scale
        func pixels(_ shot: XCUIScreenshot, _ rect: CGRect) throws -> Data {
            let area = rect.applying(CGAffineTransform(scaleX: scale, y: scale)).integral
            let cropped = try XCTUnwrap(shot.image.cgImage?.cropping(to: area))
            return try XCTUnwrap(UIImage(cgImage: cropped).pngData())
        }

        let sampled = expectation(description: "Screen sampled with thumb down")
        var held: XCUIScreenshot?
        var sampledAt = Date.distantPast
        DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) {
            held = screen.screenshot()
            sampledAt = Date()
            sampled.fulfill()
        }
        let start = slider.coordinate(withNormalizedOffset: CGVector(dx: 0.30, dy: 0.5))
        let end = slider.coordinate(withNormalizedOffset: CGVector(dx: 0.75, dy: 0.5))
        start.press(forDuration: 0.15, thenDragTo: end, withVelocity: .fast, thenHoldForDuration: 5)
        let releasedAt = Date()
        XCTAssertEqual(XCTWaiter.wait(for: [sampled], timeout: 3), .completed)
        let during = try XCTUnwrap(held)
        let attachment = XCTAttachment(screenshot: during)
        attachment.name = "paused-scrub-before-release"
        attachment.lifetime = .keepAlways
        add(attachment)
        XCTAssertGreaterThan(releasedAt.timeIntervalSince(sampledAt), 1)
        XCTAssertNotEqual(try pixels(original, clock), try pixels(during, clock), "时间必须在手指按住时更新")
        XCTAssertNotEqual(try pixels(original, picture), try pixels(during, picture), "视频帧必须在手指按住时更新")
        XCTAssertEqual(pause.label, "播放视频")
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "label MATCHES %@", "0:1[456] / 0:20"), object: time)], timeout: 5), .completed)

        // Repeat in the opposite direction while playing. The final seek must
        // take precedence over a pending preview and playback must then advance.
        pause.tap()
        let reverse = slider.coordinate(withNormalizedOffset: CGVector(dx: 0.20, dy: 0.5))
        end.press(forDuration: 0.1, thenDragTo: reverse, withVelocity: .fast, thenHoldForDuration: 0.5)
        XCTAssertEqual(pause.label, "暂停视频")
        let afterReverse = try XCTUnwrap(Int(time.label.dropFirst(2).prefix(2)))
        XCTAssertTrue((2...6).contains(afterReverse))
        let resume = XCTNSPredicateExpectation(predicate: NSPredicate { _, _ in
            guard time.exists, let seconds = Int(time.label.dropFirst(2).prefix(2)) else { return false }
            return seconds > afterReverse
        }, object: time)
        XCTAssertEqual(XCTWaiter.wait(for: [resume], timeout: 2.5), .completed)
    }

    @MainActor func testControlsHideWakeAndRemainDuringPauseAndSpeedChoice() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ffplay-seek-ui-test"]
        app.launch()
        defer { app.terminate() }
        let video = app.images["ffplay-video-surface"]
        XCTAssertTrue(video.waitForExistence(timeout: 20))
        let pause = app.buttons["ffplay-pause"]
        if !pause.exists || !pause.isHittable { video.tap() }
        app.buttons["ffplay-speed"].tap()
        app.buttons["ffplay-speed-0.5"].tap()
        waitForHidden(pause)
        capture(app, "ios-playback-controls-auto-hidden")
        video.tap()
        XCTAssertTrue(pause.waitForExistence(timeout: 3))
        pause.tap()
        XCTAssertEqual(pause.label, "播放视频")
        Thread.sleep(forTimeInterval: 3)
        XCTAssertTrue(pause.isHittable, "暂停时保留控制条")
        pause.tap()
        app.buttons["ffplay-speed"].tap()
        Thread.sleep(forTimeInterval: 3)
        XCTAssertTrue(app.buttons["ffplay-speed-0.5"].isHittable, "操作倍速时不能收起菜单")
        capture(app, "ios-playback-speed-keeps-controls")
        app.buttons["ffplay-speed-0.5"].tap()
        waitForHidden(pause)
        video.tap()
        XCTAssertTrue(pause.waitForExistence(timeout: 3))
        app.buttons["ffplay-close"].tap()
    }

    @MainActor func testFullScreenNormalAppPlayerHidesControlsAndWakesWithoutClosing() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-image-mixed-ui-test"]
        app.launchEnvironment["MAICHAT_MEDIA_VIDEO_FIRST"] = "1"
        app.launch()
        defer { app.terminate() }
        let video = app.images["ffplay-video-surface"]
        XCTAssertTrue(video.waitForExistence(timeout: 20))
        XCTAssertFalse(app.buttons["ffplay-expand"].exists)
        XCTAssertFalse(app.buttons["创作中心"].isHittable)
        waitForHidden(app.buttons["ffplay-pause"])
        XCTAssertTrue(video.exists, "隐藏控件不能关闭或替换当前视频")
        capture(app, "ios-normal-app-fullscreen-controls-hidden")
        video.tap()
        XCTAssertTrue(app.buttons["ffplay-pause"].waitForExistence(timeout: 3))
        XCTAssertTrue(video.exists)
        app.buttons["ffplay-close"].tap()
        XCTAssertEqual(XCTWaiter.wait(for: [XCTNSPredicateExpectation(
            predicate: NSPredicate(format: "exists == false"), object: video)], timeout: 5), .completed)
    }

    @MainActor private func waitForHidden(_ control: XCUIElement) {
        let hidden = XCTNSPredicateExpectation(predicate: NSPredicate(format: "exists == false"), object: control)
        XCTAssertEqual(XCTWaiter.wait(for: [hidden], timeout: 7), .completed)
    }

    @MainActor private func capture(_ app: XCUIApplication, _ name: String) {
        let attachment = XCTAttachment(screenshot: app.screenshot())
        attachment.name = name
        attachment.lifetime = .keepAlways
        add(attachment)
    }
}
