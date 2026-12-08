import Foundation

/// Transient typed Core progress. The identity is checked at presentation time;
/// this value is never appended to transcript/model input or used to issue a retry.
public struct ConversationRetryStatus: Codable, Sendable, Equatable {
    public let sessionId: String
    public let turnId: String
    public let attempt: Int
    public let limit: Int
    public let delayMs: Int
    public let waitingForConnection: Bool

    public init(sessionId: String, turnId: String, attempt: Int, limit: Int,
                delayMs: Int, waitingForConnection: Bool) {
        self.sessionId = sessionId; self.turnId = turnId; self.attempt = attempt
        self.limit = limit; self.delayMs = delayMs; self.waitingForConnection = waitingForConnection
    }

    public func matches(sessionId: String, turnId: String, busy: Bool) -> Bool {
        guard busy, !self.sessionId.isEmpty, !self.turnId.isEmpty,
              self.sessionId == sessionId, self.turnId == turnId,
              attempt >= 1, limit >= 0, delayMs >= 0 else { return false }
        return waitingForConnection ? limit == 0 : limit > 0 && attempt <= limit
    }
}
