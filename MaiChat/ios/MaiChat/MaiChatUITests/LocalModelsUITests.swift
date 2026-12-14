import XCTest

final class LocalModelsUITests: XCTestCase {
    /// Opening the picker must neither prepare local weights nor change the
    /// selected session. The bundled model store has separate SDK tests.
    @MainActor
    func testRetiredLocalAndFreeModelsAreNotOffered() throws {
        continueAfterFailure = false
        let app = XCUIApplication()
        app.launchArguments = ["--ai-ui-test", "--ai-session-reveal-ui-test", "--ai-session-model-ui-test",
                               "-maichat.notification-preprompt-dismissed", "YES"]
        app.launchEnvironment["MAICHAT_AI_TEST_ID"] = UUID().uuidString
        for name in ["GLM", "DEEPSEEK", "OPENROUTER", "OPENAI"] {
            app.launchEnvironment["MAICHAT_SESSION_MODELS_" + name + "_PORT"] = "1"
        }
        app.launch()
        defer { app.terminate() }
        let config = app.staticTexts["primary-ui-session-configuration"]
        XCTAssertTrue(config.waitForExistence(timeout: 30))
        let initial = config.value as? String
        app.buttons["更多"].tap()
        let provider = app.buttons["ai-provider-settings"]
        XCTAssertTrue(provider.waitForExistence(timeout: 5))
        provider.tap()
        let group = app.descendants(matching: .any)["ai-provider-menu"]
        XCTAssertTrue(group.waitForExistence(timeout: 5))
        XCTAssertEqual(group.buttons.count, 4)
        XCTAssertFalse(app.buttons["ai-provider-local"].exists)
        XCTAssertFalse(app.buttons["ai-provider-particle"].exists)
        for name in ["openai", "deepseek", "glm", "claude"] {
            app.buttons["ai-provider-" + name].tap()
            let models = app.descendants(matching: .any)["ai-primary-model-menu"]
            XCTAssertTrue(models.waitForExistence(timeout: 5))
            XCTAssertFalse(models.buttons["ai-primary-model-local"].exists)
            XCTAssertFalse(models.buttons["ai-primary-model-particle-ai/particle-1:free"].exists)
            XCTAssertFalse(app.staticTexts["免费额度有限，可能限流；不会自动改用付费线路。"].exists)
            provider.tap()
        }
        XCTAssertEqual(config.value as? String, initial)
    }
}
