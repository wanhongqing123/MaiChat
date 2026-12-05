// 文件作用：在 SDK 原到达处登记序列，以实际 DB 写入结果确认历史快照的持久化屏障。
// 不保存正文、不等待下载，不是路由/执行队列。失败债务只由同消息真实成功或显式代际切换解除。
// 未产生持久化义务的帧使用 cancel；成功清历史只轮换目标 peer，迟到完成不能改变新屏障。
import Foundation

final class IMIngressPersistenceFence: @unchecked Sendable {
    // Ticket 副本共享同一结算状态；仅所属 fence 的 lock 可读写。
    // overflow 不保留无界的票据表，也不能按聚合数量猜测某张票据是否已完成。
    fileprivate final class Settlement: @unchecked Sendable {
        enum State: Equatable { case pending, failed, succeeded, canceled }
        var state: State = .pending
    }
    struct Ticket: Sendable, Equatable {
        let generation: UUID
        let peerGeneration: UUID
        let accountTag: String
        let peerID: String
        let sourceID: String
        let sequence: UInt64
        let tracked: Bool
        fileprivate let fenceID: UUID
        fileprivate let settlement: Settlement

        static func == (lhs: Ticket, rhs: Ticket) -> Bool {
            lhs.fenceID == rhs.fenceID && lhs.settlement === rhs.settlement
        }
    }
    struct Capture: Sendable {
        fileprivate let generation: UUID
        fileprivate let peerGeneration: UUID
        fileprivate let accountTag: String
        fileprivate let peerID: String
        fileprivate let sequence: UInt64
    }
    private struct Pending {
        let peerID: String
        let sourceID: String
    }
    private struct Source: Hashable {
        let peerID: String
        let sourceID: String
    }
    private let lock = NSLock()
    private let fenceID = UUID()
    private var generation = UUID()
    private var peerGenerations: [String: UUID] = [:]
    private var accountTag: String?
    private var sequence: UInt64 = 0
    private var pending: [UInt64: Pending] = [:]
    private var overflow: [String: Int] = [:]
    private var debt: [Source: UInt64] = [:]
    private var debtOverflow = Set<String>()
    // 包括 overflow 在内，只有该来源仍有在途票据时才保留成功顺序。
    // 计数随实际在途来源存活，不持有 SDK 对象或消息正文。
    private var pendingBySource: [Source: Int] = [:]
    private var confirmed: [Source: UInt64] = [:]

    func activate(accountTag: String, generation: UUID) {
        lock.lock(); defer { lock.unlock() }
        guard self.accountTag != accountTag || self.generation != generation else { return }
        self.accountTag = accountTag; self.generation = generation
        sequence = 0; peerGenerations = [:]; pending = [:]; overflow = [:]
        debt = [:]; debtOverflow = []; pendingBySource = [:]; confirmed = [:]
    }
    func invalidate() {
        lock.lock(); defer { lock.unlock() }
        accountTag = nil; generation = UUID()
        sequence = 0; peerGenerations = [:]; pending = [:]; overflow = [:]
        debt = [:]; debtOverflow = []; pendingBySource = [:]; confirmed = [:]
    }

    private func peerGeneration(for peerID: String) -> UUID {
        if let value = peerGenerations[peerID] { return value }
        let value = UUID()
        peerGenerations[peerID] = value
        return value
    }

    /// 仅在匹配的账号/登录代际已成功清历史后调用，不让旧账号的迟到清理影响当前账号。
    func clearPeer(accountTag: String, generation: UUID, peerID: String) {
        lock.lock(); defer { lock.unlock() }
        guard self.accountTag == accountTag, self.generation == generation else { return }
        peerGenerations[peerID] = UUID()
        pending = pending.filter { $0.value.peerID != peerID }
        overflow.removeValue(forKey: peerID)
        debt = debt.filter { $0.key.peerID != peerID }
        debtOverflow.remove(peerID)
        pendingBySource = pendingBySource.filter { $0.key.peerID != peerID }
        confirmed = confirmed.filter { $0.key.peerID != peerID }
    }
    func begin(accountTag: String?, generation: UUID, peerID: String, sourceID: String? = nil) -> Ticket? {
        lock.lock(); defer { lock.unlock() }
        guard let accountTag, self.accountTag == accountTag, self.generation == generation,
              !peerID.isEmpty, sequence < UInt64.max else { return nil }
        sequence += 1
        let identity = sourceID ?? "ingress:\(sequence)"
        let tracked = pending.count < 4096
        if tracked { pending[sequence] = Pending(peerID: peerID, sourceID: identity) }
        else { overflow[peerID, default: 0] += 1 }
        pendingBySource[Source(peerID: peerID, sourceID: identity), default: 0] += 1
        return Ticket(generation: generation, peerGeneration: peerGeneration(for: peerID),
                      accountTag: accountTag, peerID: peerID, sourceID: identity,
                      sequence: sequence, tracked: tracked, fenceID: fenceID, settlement: Settlement())
    }

    private func isCurrent(_ ticket: Ticket) -> Bool {
        ticket.fenceID == fenceID && generation == ticket.generation && accountTag == ticket.accountTag &&
            peerGenerations[ticket.peerID] == ticket.peerGeneration
    }

    /// 每张票据只减少一次 pending/overflow；调用方必须先验证代际和 settlement.pending。
    private func removePending(_ ticket: Ticket, source: Source) {
        if ticket.tracked {
            pending.removeValue(forKey: ticket.sequence)
        } else if let count = overflow[ticket.peerID] {
            if count <= 1 { overflow.removeValue(forKey: ticket.peerID) }
            else { overflow[ticket.peerID] = count - 1 }
        }
        if let count = pendingBySource[source] {
            if count <= 1 { pendingBySource.removeValue(forKey: source) }
            else { pendingBySource[source] = count - 1 }
        }
    }

    /// 撤销本票据尚未完成的义务，不表示 DB 成功，也不清除该来源已有的真实失败债务。
    /// 票据撤销后所有迟到 finish 都无效，不能以它消除另一轮真实写入的债务。
    func cancel(_ ticket: Ticket) {
        lock.lock(); defer { lock.unlock() }
        guard isCurrent(ticket), ticket.settlement.state == .pending else { return }
        let source = Source(peerID: ticket.peerID, sourceID: ticket.sourceID)
        removePending(ticket, source: source)
        ticket.settlement.state = .canceled
        if pendingBySource[source] == nil { confirmed.removeValue(forKey: source) }
    }

    func finish(_ ticket: Ticket, persisted: Bool) {
        lock.lock(); defer { lock.unlock() }
        guard isCurrent(ticket) else { return }
        let source = Source(peerID: ticket.peerID, sourceID: ticket.sourceID)
        switch ticket.settlement.state {
        case .pending:
            removePending(ticket, source: source)
        case .failed:
            // 相同原始 receipt 只能在真实写入成功后修复它对应的消息债务。
            guard persisted, debt[source] != nil else { return }
        case .succeeded, .canceled:
            return
        }
        ticket.settlement.state = persisted ? .succeeded : .failed
        if persisted {
            debt.removeValue(forKey: source)
            confirmed[source] = max(confirmed[source] ?? 0, ticket.sequence)
        } else if ticket.sequence > (confirmed[source] ?? 0) {
            if debt[source] != nil || debt.count < 4096 {
                debt[source] = min(debt[source] ?? ticket.sequence, ticket.sequence)
            } else {
                // Do not forget an unrepresented failure when bounded bookkeeping is exhausted.
                debtOverflow.insert(ticket.peerID)
            }
        }
        if pendingBySource[source] == nil {
            confirmed.removeValue(forKey: source)
        }
    }
    private func checkDebt(peerID: String, through sequence: UInt64) throws {
        guard !debtOverflow.contains(peerID),
              !debt.contains(where: { $0.key.peerID == peerID && $0.value <= sequence }) else {
            throw LocalChatMessageQueryError(code: "history_persistence_failed", message: "有消息尚未保存，请重试")
        }
    }
    func capture(accountTag: String, peerID: String) throws -> Capture {
        lock.lock(); defer { lock.unlock() }
        guard self.accountTag == accountTag else { throw LocalChatMessageQueryError.changed }
        try checkDebt(peerID: peerID, through: sequence)
        guard overflow[peerID, default: 0] == 0 else {
            throw LocalChatMessageQueryError(code: "busy", message: "IM metadata persistence is busy.")
        }
        return Capture(generation: generation, peerGeneration: peerGeneration(for: peerID),
                       accountTag: accountTag, peerID: peerID, sequence: sequence)
    }
    private func isComplete(_ capture: Capture) throws -> Bool {
        lock.lock(); defer { lock.unlock() }
        guard generation == capture.generation, accountTag == capture.accountTag,
              peerGenerations[capture.peerID] == capture.peerGeneration else {
            throw LocalChatMessageQueryError.changed
        }
        try checkDebt(peerID: capture.peerID, through: capture.sequence)
        guard overflow[capture.peerID, default: 0] == 0 else {
            throw LocalChatMessageQueryError(code: "busy", message: "IM metadata persistence is busy.")
        }
        return !pending.contains { $0.key <= capture.sequence && $0.value.peerID == capture.peerID }
    }
    func wait(_ capture: Capture, deadline: UInt64) async throws {
        while true {
            try Task.checkCancellation()
            if try isComplete(capture) { return }
            guard DispatchTime.now().uptimeNanoseconds < deadline else {
                throw LocalChatMessageQueryError(code: "busy", message: "IM metadata persistence deadline elapsed.")
            }
            try await Task.sleep(for: .milliseconds(10))
        }
    }
}

/// SDK 完成、取消和超时共用一个终态；取消可能早于 continuation 注册。
/// 仅传递结果，不保存 SDK 身份或执行请求，便于用同一个 helper 验证竞态边界。
final class ToolHistoryCompletion<Value: Sendable>: @unchecked Sendable {
    private let lock = NSLock()
    private var continuation: CheckedContinuation<Value, Error>?
    private var earlyResult: Result<Value, Error>?
    private var attached = false
    private var finished = false

    var isPending: Bool {
        lock.lock(); defer { lock.unlock() }
        return !finished
    }

    func attach(_ continuation: CheckedContinuation<Value, Error>) {
        lock.lock()
        precondition(!attached, "Tool history continuation attached twice")
        attached = true
        let result = earlyResult
        earlyResult = nil
        if !finished { self.continuation = continuation }
        lock.unlock()
        if let result { continuation.resume(with: result) }
    }

    @discardableResult
    func finish(_ result: Result<Value, Error>) -> Bool {
        lock.lock()
        guard !finished else { lock.unlock(); return false }
        finished = true
        let pending = continuation
        continuation = nil
        if !attached { earlyResult = result }
        lock.unlock()
        pending?.resume(with: result)
        return true
    }

    func cancel() { finish(.failure(CancellationError())) }
}
