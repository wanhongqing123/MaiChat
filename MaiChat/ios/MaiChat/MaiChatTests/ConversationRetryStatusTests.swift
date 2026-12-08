import Foundation
import XCTest
@testable import MaiChatCore

final class ConversationRetryStatusTests: XCTestCase {
    func testTypedSnapshotPreservesActualRetryValues() throws {
        let data = Data(#"{"sessionId":"owned","turnId":"turn","attempt":2,"limit":5,"delayMs":500,"waitingForConnection":false}"#.utf8)
        let value = try JSONDecoder().decode(ConversationRetryStatus.self, from: data)
        XCTAssertEqual(value.attempt, 2)
        XCTAssertEqual(value.delayMs, 500)
        XCTAssertTrue(value.matches(sessionId: "owned", turnId: "turn", busy: true))
        XCTAssertEqual(try JSONDecoder().decode(ConversationRetryStatus.self, from: JSONEncoder().encode(value)), value)
    }
    func testForeignSessionTurnAndTerminalStateCannotDisplay() {
        let value = ConversationRetryStatus(sessionId: "owned", turnId: "turn", attempt: 1, limit: 5,
                                            delayMs: 250, waitingForConnection: false)
        XCTAssertFalse(value.matches(sessionId: "other", turnId: "turn", busy: true))
        XCTAssertFalse(value.matches(sessionId: "owned", turnId: "new-turn", busy: true))
        XCTAssertFalse(value.matches(sessionId: "owned", turnId: "turn", busy: false))
    }
    func testConnectionWaitingRequiresTheExplicitTypedFlag() {
        let waiting = ConversationRetryStatus(sessionId: "owned", turnId: "turn", attempt: 7, limit: 0,
                                              delayMs: 1000, waitingForConnection: true)
        XCTAssertTrue(waiting.matches(sessionId: "owned", turnId: "turn", busy: true))
        let invalid = ConversationRetryStatus(sessionId: "owned", turnId: "turn", attempt: 7, limit: 0,
                                              delayMs: 1000, waitingForConnection: false)
        XCTAssertFalse(invalid.matches(sessionId: "owned", turnId: "turn", busy: true))
    }
    func testInvalidCountsAndDelayCannotBecomeProgress() {
        for values in [(0, 5, 250), (6, 5, 250), (1, 5, -1), (1, -1, 250)] {
            let value = ConversationRetryStatus(sessionId: "owned", turnId: "turn", attempt: values.0,
                                                limit: values.1, delayMs: values.2, waitingForConnection: false)
            XCTAssertFalse(value.matches(sessionId: "owned", turnId: "turn", busy: true))
        }
    }
}
