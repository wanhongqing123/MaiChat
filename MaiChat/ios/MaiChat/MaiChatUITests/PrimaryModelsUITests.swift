import XCTest

final class PrimaryModelsUITests: XCTestCase {
    /// The mobile C ABI additionally checks all five effort values per model.
    /// Here use the real menu and read back the provider and exact native ID.
    @MainActor
    func testAllOpenAIModelsCanBeSelectedInOneSession() throws {
        continueAfterFailure = false
        let openai = try SessionModelHTTPFixture(provider: .openai)
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-session-model-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        for name in ["GLM", "DEEPSEEK", "OPENROUTER"] {
            app.launchEnvironment["MAICHAT_SESSION_MODELS_" + name + "_PORT"] = "1"
        }
        app.launchEnvironment["MAICHAT_SESSION_MODELS_OPENAI_PORT"] = String(openai.port)
        app.launch()
        defer { app.terminate() }
        let config = app.staticTexts["primary-ui-session-configuration"]
        XCTAssertTrue(config.waitForExistence(timeout: 30))
        let session = try XCTUnwrap((config.value as? String)?.split(separator: ";").first)
        app.buttons["更多"].tap()
        app.buttons["ai-provider-settings"].tap()
        app.buttons["ai-provider-openai"].tap()
        let menu = app.descendants(matching: .any)["ai-primary-model-menu"]
        XCTAssertTrue(menu.waitForExistence(timeout: 5))
        XCTAssertEqual(menu.buttons.count, 6)
        let models = ["gpt-6.3-astra", "gpt-6.2-astra", "gpt-6.2-sol",
                      "gpt-6.1-sol", "gpt-6.1-terra", "gpt-6-luna"]
        for id in models {
            let choice = menu.buttons["ai-primary-model-" + id]
            XCTAssertTrue(choice.waitForExistence(timeout: 5))
            choice.tap()
            let accepted = XCTNSPredicateExpectation(predicate: NSPredicate(format:
                "value CONTAINS %@ AND value CONTAINS %@ AND value CONTAINS %@ AND value CONTAINS %@",
                "model:" + id + ";", "catalog-provider:openai", "supported:low,medium,high,xhigh,max;",
                String(session) + ";"), object: config)
            XCTAssertEqual(XCTWaiter.wait(for: [accepted], timeout: 10), .completed)
            XCTAssertEqual(app.buttons["ai-provider-settings"].value as? String, "OpenAI")
            XCTAssertEqual(app.buttons["ai-primary-model-settings"].value as? String, choice.label)
        }
        XCTAssertTrue(openai.requests().isEmpty)
        let capture = XCTAttachment(screenshot: app.screenshot())
        capture.name = "six-openai-choices"
        capture.lifetime = .keepAlways
        add(capture)
    }
}
