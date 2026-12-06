// 文件作用：在持久队列上按会话顺序派发；主线程只调度，I/O 与 native 调用由注入的普通接口执行。
import Foundation
import MaiChatCore

@MainActor
final class AIOutgoingMessagePump {
    enum FailureDecision { case unknown, failed, requeueRejected, wait }
    enum RetryResult { case queued, busy, unavailable, persistenceFailed }
    let queue: AIOutgoingMessageQueue
    private let prepare: (AIOutgoingMessageQueueEntry) async throws -> Data
    private let bind: (AIOutgoingMessageQueueEntry) async throws -> AIOutgoingMessageQueueBinding
    private let deliver: (AIOutgoingMessageQueueEntry) async throws -> String
    private let failure: (AIOutgoingMessageQueueEntry, Error) async -> FailureDecision
    private let changed: ([AIOutgoingMessageQueueEntry]) -> Void
    private let accepted: (AIOutgoingMessageQueueEntry) async -> Void
    private let forwardsWithoutWaiting: (AIOutgoingMessageQueueOwner) -> Bool
    private var tasks: [AIOutgoingMessageQueueOwner: Task<Void, Never>] = [:]
    private var laneIDs: [AIOutgoingMessageQueueOwner: UUID] = [:]
    private var entryLanes: [UUID: UUID] = [:]
    private var confirmations: [UUID: Task<Void, Never>] = [:]
    private var ownerVersions: [AIOutgoingMessageQueueOwner: UInt64] = [:]
    private var retryingOwners: Set<AIOutgoingMessageQueueOwner> = []
    private var unconfirmedDispatches: [AIOutgoingMessageQueueOwner: (id: UUID, revision: UInt64)] = [:]
    private var paused: Set<AIOutgoingMessageQueueOwner> = []
    private var deferredWakes: Set<AIOutgoingMessageQueueOwner> = []
    private var stopped = false
    private let maximumAutomaticRetries: Int
    private let retryDelay: (Int) -> Duration
    private let retryChanged: (UUID, Int) -> Void
    private let terminalFailure: (AIOutgoingMessageQueueEntry) -> Void
    private var automaticRetries: [UUID: Int] = [:]

    init(queue: AIOutgoingMessageQueue,
         prepare: @escaping (AIOutgoingMessageQueueEntry) async throws -> Data,
         bind: @escaping (AIOutgoingMessageQueueEntry) async throws -> AIOutgoingMessageQueueBinding,
         deliver: @escaping (AIOutgoingMessageQueueEntry) async throws -> String,
         failure: @escaping (AIOutgoingMessageQueueEntry, Error) async -> FailureDecision,
         changed: @escaping ([AIOutgoingMessageQueueEntry]) -> Void,
         accepted: @escaping (AIOutgoingMessageQueueEntry) async -> Void,
         forwardsWithoutWaiting: @escaping (AIOutgoingMessageQueueOwner) -> Bool = { _ in false },
         maximumAutomaticRetries: Int = 2,
         retryDelay: @escaping (Int) -> Duration = { .seconds($0) },
         retryChanged: @escaping (UUID, Int) -> Void = { _, _ in },
         terminalFailure: @escaping (AIOutgoingMessageQueueEntry) -> Void = { _ in }) {
        self.queue = queue
        self.prepare = prepare
        self.bind = bind
        self.deliver = deliver
        self.failure = failure
        self.changed = changed
        self.accepted = accepted
        self.forwardsWithoutWaiting = forwardsWithoutWaiting
        self.maximumAutomaticRetries = max(0, maximumAutomaticRetries)
        self.retryDelay = retryDelay
        self.retryChanged = retryChanged
        self.terminalFailure = terminalFailure
    }

    func publish() async {
        if let entries = try? await queue.allEntries() {
            let ids = Set(entries.map(\.id))
            automaticRetries = automaticRetries.filter { ids.contains($0.key) }
            changed(entries)
        }
    }

    /// 新的用户输入已经原子提交后，为被重新排队的旧失败恢复有限重试预算。
    func resetAutomaticRetryBudget(for ids: Set<UUID>) {
        for id in ids { automaticRetries.removeValue(forKey: id) }
    }

    func wake(_ owner: AIOutgoingMessageQueueOwner) {
        guard !stopped else { return }
        paused.remove(owner)
        guard tasks[owner] == nil, !retryingOwners.contains(owner) else { deferredWakes.insert(owner); return }
        let version = ownerVersions[owner, default: 0]
        let lane = UUID()
        laneIDs[owner] = lane
        tasks[owner] = Task { @MainActor [weak self] in await self?.run(owner, version: version, lane: lane) }
    }

    func pause(_ owner: AIOutgoingMessageQueueOwner) {
        ownerVersions[owner, default: 0] &+= 1
        paused.insert(owner)
        deferredWakes.remove(owner)
    }

    func stop() {
        stopped = true
        // native 请求已经派发后不因切页/换号强杀；旧回执只更新旧队列，不清新账号草稿。
        // 任务在每次 await 后检查 stopped，已派发任务仍完成收据持久化后退出。
    }

    func invalidateAndWait() async {
        stopped = true
        let active = Array(tasks.values) + Array(confirmations.values)
        active.forEach { $0.cancel() }
        for task in active { await task.value }
    }

    @discardableResult
    func retry(_ id: UUID) async -> RetryResult {
        guard !stopped, let entry = try? await queue.allEntries().first(where: { $0.id == id }),
              !dispatchIsUnconfirmed(entry), !paused.contains(entry.owner) else { return .unavailable }
        // 准备和等待重试都占用原owner，不能与后续派发并发改绑。
        guard tasks[entry.owner] == nil, retryingOwners.insert(entry.owner).inserted else { return .busy }
        defer {
            retryingOwners.remove(entry.owner)
            if deferredWakes.remove(entry.owner) != nil, !paused.contains(entry.owner), !stopped {
                wake(entry.owner)
            }
        }
        do {
            do { _ = try await queue.transition(id: id, expectedRevision: entry.revision, to: .retry) }
            catch AIOutgoingMessageQueueError.invalidTransition {
                guard entry.state == .failed, !entry.everUnknown, entry.binding?.mode != .answer else { return .unavailable }
                _ = try await queue.transition(id: id, expectedRevision: entry.revision, to: .restartFailed)
            }
            automaticRetries.removeValue(forKey: id)
            await publish()
            if !stopped, !paused.contains(entry.owner) { deferredWakes.insert(entry.owner) }
            return .queued
        } catch let error as AIOutgoingMessageQueueError {
            return [.invalidTransition, .missingEntry, .staleRevision].contains(error) ? .unavailable : .persistenceFailed
        } catch { return .persistenceFailed }
    }

    private func dispatchIsUnconfirmed(_ entry: AIOutgoingMessageQueueEntry) -> Bool {
        guard let pending = unconfirmedDispatches[entry.owner], pending.id == entry.id else { return false }
        if pending.revision == entry.revision, [.dispatching, .forwarded].contains(entry.state) { return true }
        // 新回执或显式状态转换已经改变这条记录；不能冻结新的 revision。
        unconfirmedDispatches.removeValue(forKey: entry.owner)
        return false
    }

    /// 只释放转发顺序，不伪造所属端的接收成功；各条的确认仍独立落盘。
    func forwarded(_ entry: AIOutgoingMessageQueueEntry) async {
        guard forwardsWithoutWaiting(entry.owner) else { return }
        do {
            let current = try await queue.allEntries().first(where: { $0.id == entry.id })
            if let current, current.state == .dispatching {
                _ = try await queue.transition(id: current.id, expectedRevision: current.revision, to: .forwarded)
                await publish()
            } else if let current, ![.accepted, .forwarded].contains(current.state) { return }
            // 业务回执可先于转发 RPC 返回，历史刷新也不能占住下一条的发送通道。
            guard let lane = entryLanes[entry.id], laneIDs[entry.owner] == lane,
                  let task = tasks.removeValue(forKey: entry.owner) else { return }
            confirmations[entry.id] = task
            laneIDs.removeValue(forKey: entry.owner)
            if !stopped, !paused.contains(entry.owner) { wake(entry.owner) }
        } catch { /* 写盘失败时保留 dispatching，不放行后续派发。 */ }
    }

    private func run(_ owner: AIOutgoingMessageQueueOwner, version: UInt64, lane: UUID) async {
        var currentID: UUID?
        var allowsDeferredWake = true
        defer {
            if let currentID {
                entryLanes.removeValue(forKey: currentID); confirmations.removeValue(forKey: currentID)
                retryChanged(currentID, 0)
            }
            if laneIDs[owner] == lane {
                tasks.removeValue(forKey: owner)
                laneIDs.removeValue(forKey: owner)
                if deferredWakes.remove(owner) != nil, allowsDeferredWake,
                   !paused.contains(owner), !stopped { wake(owner) }
            }
        }
        while !stopped && !paused.contains(owner) && ownerVersions[owner, default: 0] == version {
            guard var entry = try? await queue.head(for: owner, forwarding: forwardsWithoutWaiting(owner)) else { return }
            currentID = entry.id
            if dispatchIsUnconfirmed(entry) { return }
            if entry.state == .unknown || entry.state == .failed { return }
            do {
                if entry.state == .queued {
                    let data = try await prepare(entry)
                    guard !stopped, !paused.contains(owner), ownerVersions[owner, default: 0] == version else { return }
                    if let latest = try await queue.allEntries().first(where: { $0.id == entry.id }) {
                        entry = latest
                    }
                    if data != entry.payloadData {
                        entry = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                                                           to: .updatePayload(data))
                    }
                    let binding = try await bind(entry)
                    guard !stopped, !paused.contains(owner), ownerVersions[owner, default: 0] == version else { return }
                    entry = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                                                       to: .dispatch(binding))
                    await publish()
                }
                guard entry.state == .dispatching else { return }
                currentID = entry.id
                entryLanes[entry.id] = lane
                let message = try await deliver(entry)
                if let latest = try await queue.allEntries().first(where: { $0.id == entry.id }) { entry = latest }
                let confirmed = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                                                           to: .accepted(messageID: message))
                await publish()
                retryChanged(entry.id, 0)
                automaticRetries.removeValue(forKey: entry.id)
                await accepted(confirmed)
                entryLanes.removeValue(forKey: entry.id)
                if laneIDs[owner] != lane { return }
            } catch {
                if let latest = try? await queue.allEntries().first(where: { $0.id == entry.id }) { entry = latest }
                let decision = await failure(entry, error)
                var committedFailure: AIOutgoingMessageQueueEntry?
                do {
                    switch decision {
                    case .wait:
                        scheduleWake(owner, version: version)
                        return
                    case .unknown:
                        guard [.dispatching, .forwarded].contains(entry.state) else { return }
                        committedFailure = try await queue.transition(id: entry.id, expectedRevision: entry.revision, to: .unknown)
                    case .failed:
                        // 在等待落盘前声明活动重试意图，避免并发刷新把中间failed当作最终失败隐藏。
                        if !entry.everUnknown, automaticRetries[entry.id, default: 0] < maximumAutomaticRetries,
                           !stopped, !paused.contains(owner), ownerVersions[owner, default: 0] == version {
                            retryChanged(entry.id, automaticRetries[entry.id, default: 0] + 1)
                        }
                        committedFailure = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                            to: entry.everUnknown ? .unknown : .failed)
                    case .requeueRejected:
                        guard !entry.everUnknown else {
                            _ = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                                to: entry.everUnknown ? .unknown : .failed)
                            await publish()
                            return
                        }
                        _ = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                                                       to: .requeueRejected)
                        await publish()
                        scheduleWake(owner, version: version)
                        return
                    }
                } catch {
                    // 旧 revision/写盘失败保留原状态。连同本 lane 运行期间
                    // 已收到的 wake 一起冻结，不能重放仍为 dispatching 的请求。
                    allowsDeferredWake = false
                    if laneIDs[owner] == lane, [.dispatching, .forwarded].contains(entry.state) {
                        // 后续新 wake 同样不能重播未能持久确认的派发；只记住
                        // 本 lane 的精确 revision，不干扰新 lane 或迟到的新回执。
                        unconfirmedDispatches[owner] = (entry.id, entry.revision)
                    }
                }
                if let failed = committedFailure, failed.state == .failed,
                   automaticRetries[entry.id, default: 0] < maximumAutomaticRetries,
                   laneIDs[owner] == lane, !stopped, !paused.contains(owner),
                   ownerVersions[owner, default: 0] == version {
                    // 仅已落盘的明确未接受结果可自动重试；保留同一请求/绑定。
                    // unknown、写盘未确认及换运行代次都不得自动重发普通send。
                    let attempt = automaticRetries[entry.id, default: 0] + 1
                    automaticRetries[entry.id] = attempt
                    do {
                        try await Task.sleep(for: retryDelay(attempt))
                        guard !stopped, !paused.contains(owner), ownerVersions[owner, default: 0] == version else { return }
                        _ = try await queue.transition(id: entry.id, expectedRevision: failed.revision, to: .retry)
                        await publish()
                        continue
                    } catch { /* 不改绑、不绕过CAS；保留实际失败供用户恢复。 */ }
                }
                retryChanged(entry.id, 0)
                await publish()
                if let failed = committedFailure, failed.state == .failed, !stopped,
                   !paused.contains(owner), ownerVersions[owner, default: 0] == version {
                    terminalFailure(failed)
                }
                // 只有失败状态成功落盘后才释放 lane；下一次 head 会跳过明确失败
                // 的保留记录。写盘/CAS 失败不自唤醒，避免重复派发或持续空转。
                if let committedFailure, laneIDs[owner] == lane,
                   committedFailure.state == .failed || committedFailure.binding?.mode == .enqueue {
                    deferredWakes.insert(owner)
                }
                return
            }
        }
    }

    private func scheduleWake(_ owner: AIOutgoingMessageQueueOwner, version: UInt64) {
        Task { @MainActor [weak self] in
            try? await Task.sleep(for: .milliseconds(500))
            guard let self, !self.stopped, !self.paused.contains(owner),
                  self.ownerVersions[owner, default: 0] == version else { return }
            self.wake(owner)
        }
    }
}
