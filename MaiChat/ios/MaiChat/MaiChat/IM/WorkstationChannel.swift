// 工作站和普通消息独立装配。收件箱沿用原来的目录、回执和附件持久化规则。
import Foundation
import UIKit
import OSLog

struct WorkstationAccount: Equatable {
    let owner: String
    let login: String
    let generation: UInt64
}

@MainActor
protocol WorkstationChannel: AnyObject {
    func subscribe(identity: @escaping () -> WorkstationAccount?, connected: @escaping () -> Bool)
    func start()
    func stop()
    func refresh() async throws
    // list、input、带配文附件均使用原帧，禁止在失败后切换线路。
    func send(login: String, peer: String, frame: Data, file: StudioFile?) async throws
}

@MainActor
final class InstalledWorkstationChannel: WorkstationChannel {
    private let client: RemoteIMClient
    private let accountAuth: MaiChatAuthClient
    private let studioInbox: StudioInbox
    private let pin: String?
    private var identity: () -> WorkstationAccount? = { nil }
    private var connected: () -> Bool = { false }
    private var studioPollTask: Task<Void, Never>?
    private var historyTask: Task<Void,Never>?
    // File work can span multiple native polls. The receipt stays owned
    // through persistence and ACK, including a duplicate page after reconnect.
    private var fileDeliveries: [String: Task<Void,Never>] = [:]
    private var refreshID: UInt64 = 0

    init(client: RemoteIMClient, account: MaiChatAuthClient, inbox: StudioInbox,
         pin: String? = ProcessInfo.processInfo.environment["MAICHAT_STUDIO_TRANSPORT"]) {
        self.client = client
        accountAuth = account
        studioInbox = inbox
        self.pin = pin == "auto" || pin == "" ? nil : pin
    }

    func subscribe(identity: @escaping () -> WorkstationAccount?, connected: @escaping () -> Bool) {
        self.identity = identity
        self.connected = connected
        studioInbox.revokeLogin = { [weak self] source in
            guard let self, let context = self.identity(), self.studioInbox.sources[source.deviceId] == source
            else { throw CancellationError() }
            try await self.accountAuth.revokeStudio(owner: context.owner, source: source)
            guard self.identity() == context else { throw CancellationError() }
            self.historyTask?.cancel()
            self.studioInbox.clearPublicHistory()
            self.startHistory(context)
            try? await self.refresh()
        }
        studioInbox.readCommand = { [weak self] target in
            guard let self, let context = self.identity(), self.pin != "tencent" else { throw CancellationError() }
            let result = try await self.accountAuth.studioCommandDetail(target)
            guard self.identity() == context else { throw CancellationError() }
            return result
        }
        studioInbox.refreshDirectory = { [weak self] in
            guard let self else { throw CancellationError() }
            try await self.refreshDirectory()
        }
        studioInbox.enqueue = { [weak self] login, installation, frame, file in
            guard let self, let context = self.identity(), context.login == login,
                  self.pin != "tencent" else { throw CancellationError() }
            let expiry = try await self.accountAuth.queueStudioInput(frame, installation: installation, file: file)
            guard self.identity() == context else { throw CancellationError() }
            return expiry
        }
        studioInbox.send = { [weak self] login, peer, frame in
            guard let self else { throw CancellationError() }
            try await self.send(login: login, peer: peer, frame: frame, file: nil)
        }
        studioInbox.sendFile = { [weak self] login, peer, frame, file in
            guard let self else { throw CancellationError() }
            try await self.send(login: login, peer: peer, frame: frame, file: file)
        }
        client.onStudioFile = { [weak self] login, sender, envelope, download in
            self?.legacy(login, sender) { inbox in
                inbox.receiveFile(login: login, sender: sender, envelope: envelope, download: download)
            }
        }
        client.onStudioFrame = { [weak self] login, sender, frame in
            self?.legacy(login, sender) { inbox in
                inbox.receive(login: login, sender: sender, frame: frame)
            }
        }
    }

    // 首次主动分享可能早于名录。只刷新未知设备，不能把已知设备改投另一条线路。
    private func legacy(_ login: String, _ sender: String, deliver: @escaping (StudioInbox) -> Void) {
        guard let context = identity(), context.login == login, pin == nil || pin == "tencent" else { return }
        if let device = studioInbox.devices.first(where: { $0.imUserId == sender && $0.active }) {
            if device.transport == "tencent" { deliver(studioInbox) }
        } else if sender.hasPrefix("ms_") {
            Task { [weak self] in
                guard let self, self.identity() == context, (try? await self.refresh()) != nil,
                      self.identity() == context, self.studioInbox.devices.contains(where: {
                          $0.imUserId == sender && $0.active && $0.transport == "tencent"
                      }) else { return }
                deliver(self.studioInbox)
            }
        }
    }

    func send(login: String, peer: String, frame: Data, file: StudioFile?) async throws {
        guard identity()?.login == login,
              let device = studioInbox.devices.first(where: { $0.active && $0.imUserId == peer }),
              pin == nil || pin == device.transport else { throw MaiChatAuthError.sessionExpired }
        let route = maiim_resolve_route("studio", device.transport ?? "", file == nil ? "custom" : "file", 0)
        if route == MaiIMNative {
            return try await accountAuth.studioSend(frame, file: file, expectedGrant: device.grantId)
        }
        guard route == MaiIMTencent, connected() else { throw MaiChatAuthError.sessionExpired }
        if let file {
            try await client.sendStudioFile(login: login, to: device.imUserId, data: frame, file: file)
        } else {
            try await client.sendStudio(login: login, to: device.imUserId, data: frame)
        }
    }

    func stop() {
        refreshID &+= 1
        historyTask?.cancel()
        historyTask = nil
        studioInbox.clearPublicHistory()
        studioPollTask?.cancel()
        studioPollTask = nil
        for delivery in fileDeliveries.values { delivery.cancel() }
        fileDeliveries.removeAll()
    }

    // Independent from the active roster: an owner may have no online hosts.
    private func startHistory(_ context: WorkstationAccount) {
        guard pin != "tencent" else { return }
        historyTask = Task { @MainActor [weak self] in
            var retryAfter = [String:Date]()
            var failures = 0
            var nextPreview = Date.distantPast
            var smallPage = false
            while !Task.isCancelled {
                var delay = 5
                if let self, self.identity() == context, UIApplication.shared.applicationState == .active {
                    var stage = "history_fetch"
                    let after = self.studioInbox.nextHistoryCursor
                    let recent = after != self.studioInbox.historyCursor
                    do {
                        // While catching up, periodically include desktop-only replies
                        // that have no live mailbox copy. Always drain the original cursor.
                        let started = Date()
                        let preview = started >= nextPreview
                        let page = try await self.accountAuth.studioHistory(after: after, recentDesktop: preview, batch: !smallPage)
                        guard !Task.isCancelled, self.identity() == context else { return }
                        stage = "history_validate"
                        let worker = Task.detached(priority: .utility) { try StudioInbox.prepareHistory(page) }
                        let prepared = try await withTaskCancellationHandler {
                            try await worker.value
                        } onCancel: { worker.cancel() }
                        guard !Task.isCancelled, self.identity() == context else { return }
                        // Only postpone ordinary history insertions, never a
                        // grant change, a live receipt, a send or an ACK.
                        if !page.rows.isEmpty, self.studioInbox.sources == prepared.sources {
                            try await ComposerInteraction.yieldForInput()
                        }
                        guard !Task.isCancelled, self.identity() == context else { return }
                        let commitStart = ProcessInfo.processInfo.systemUptime
                        try self.studioInbox.applyHistory(prepared, after: after)
                        AppDiagnosticLog.shared.recordDuration(.historyApply, since: commitStart)
                        failures = 0
                        smallPage = false
                        if preview { nextPreview = started.addingTimeInterval(15) }
                        if page.more || !page.rows.isEmpty {
                            let elapsed = Int(Date().timeIntervalSince(started) * 1000)
                            studioLog.notice("history_page rows=\(page.rows.count) more=\(page.more) preview_requested=\(preview) ms=\(elapsed)")
                        }
                        // A recent page is only a preview. Resume the old gap immediately.
                        if recent || page.more { continue }
                        // Limit downloads per refresh. Each completion is checked against
                        // the current account and retained history metadata before display.
                        let now = Date()
                        retryAfter = retryAfter.filter { $0.value > now }
                        let files = self.studioInbox.missingHistoryFiles().filter { retryAfter[$0.0] == nil }
                        for (id,info) in files.prefix(4) {
                            guard !Task.isCancelled, self.identity() == context else { return }
                            if let file = try? await self.accountAuth.studioHistoryFile(id,info:info),
                               !Task.isCancelled, self.identity() == context {
                                self.studioInbox.acceptHistoryFile(file,id:id)
                            } else {
                                studioLog.error("history_download failed retry_s=60 file=\(studioTag(id), privacy: .public)")
                                retryAfter[id] = Date().addingTimeInterval(60)
                            }
                        }
                        if page.sources.isEmpty { delay = 30 }
                    } catch {
                        if Task.isCancelled { return }
                        // A size or transport failure never acknowledges a page.
                        // Retry with the old budget before abandoning a resume hint.
                        if !smallPage, error is MaiChatAuthClient.HistoryTransferInterrupted {
                            smallPage = true
                            try? await Task.sleep(for: .seconds(1))
                            continue
                        }
                        // A stale/unsupported hint must never block the regular cursor.
                        if recent, self.identity() == context {
                            self.studioInbox.abandonRecentPage()
                            studioLog.notice("history_resume skipped")
                            continue
                        }
                        // Keep the last validated page on a transient read failure.
                        // Bound retries even on a persistent transport or schema error.
                        let backoff = [2, 5, 10, 30]
                        delay = backoff[min(failures, backoff.count - 1)]
                        failures += 1
                        studioLog.error("\(stage, privacy: .public) failed retry_s=\(delay) code=\((error as NSError).code)")
                    }
                }
                try? await Task.sleep(for: .seconds(delay))
            }
        }
    }

    // 一个账号只用一个轮询器。文字按页落库确认，附件独立下载和确认。
    func start() {
        guard studioPollTask == nil, let context = identity() else { return }
        studioInbox.openHistory(owner: context.owner, login: context.login)
        startHistory(context)
        // Let the negotiated session channel deliver the first directory. Only
        // fall back to HTTP when it did not arrive, without blocking the roster.
        Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(1500))
            guard let self, self.identity() == context, !self.studioInbox.receivedDirectory else { return }
            try? await self.refreshDirectory()
        }
        studioPollTask = Task { @MainActor [weak self] in
            var refresh = Date.distantPast
            while !Task.isCancelled {
                var delay = 2
                var stage = "roster"
                do {
                    guard let self, self.identity() == context else { return }
                    if Date() >= refresh {
                        try await self.refresh()
                        refresh = Date().addingTimeInterval(30)
                    }
                    // Suspend polling on lock so the phone does not consume its own APNs alert.
                    if UIApplication.shared.applicationState == .active,
                       self.studioInbox.devices.contains(where: { $0.active && $0.transport == "maiim" }) {
                        stage = "poll"
                        if try await self.receiveStudioMail(context, stage: &stage) { delay = 0 }
                    } else { delay = 5 }
                } catch {
                    if Task.isCancelled { return }
                    studioLog.error("\(stage, privacy: .public) failed retry_s=5 code=\((error as NSError).code)")
                    delay = 5
                }
                try? await Task.sleep(for: .seconds(delay))
            }
        }
    }

    private func receiveStudioMail(_ context: WorkstationAccount, stage: inout String) async throws -> Bool {
        let login = context.login
        let page = try await accountAuth.studioPoll()
        var received: [String] = [], retry: [String] = []
        for item in page.messages {
            try Task.checkCancellation()
            guard identity() == context else { throw CancellationError() }
            if item.attachment != nil {
                if fileDeliveries[item.id] != nil { continue }
                if fileDeliveries.count < 4 {
                    startFileDelivery(item, context: context, canDefer: (page.deliveryVersion ?? 1) >= 2)
                } else { retry.append(item.id) }
                continue
            }
            do {
                if try await storeStudioItem(item, login: login, context: context) {
                    received.append(item.id)
                } else { retry.append(item.id) }
            } catch {
                // 单项下载被取消也可能只是这一台设备换了授权，仍需处理其余设备。
                try Task.checkCancellation()
                guard identity() == context else { throw CancellationError() }
                studioLog.error("store_failed receipt=\(studioTag(item.id), privacy: .public) code=\((error as NSError).code)")
                retry.append(item.id)
            }
        }
        guard identity() == context else { throw CancellationError() }
        // The app may have entered the background while a batch was in flight.
        // Replays are deduplicated by StudioInbox when the app becomes active again.
        guard UIApplication.shared.applicationState == .active else {
            if !page.messages.isEmpty { studioLog.notice("background_unconfirmed count=\(page.messages.count)") }
            return false
        }
        if !received.isEmpty {
            stage = "ack"
            try await accountAuth.studioAck(received)
            studioLog.notice("ack_ok count=\(received.count)")
        }
        // An ACK can suspend through logout. Never defer items on the next account.
        guard identity() == context else { throw CancellationError() }
        if !retry.isEmpty {
            stage = "defer"
            let supported = (page.deliveryVersion ?? 1) >= 2
            studioLog.notice("retry count=\(retry.count) defer_supported=\(supported)")
            if supported { try await accountAuth.postponeStudio(retry) }
        }
        guard identity() == context else { throw CancellationError() }
        if page.needsRoster { stage = "roster_refresh"; try await refresh() }
        return page.more && (!received.isEmpty || (page.deliveryVersion ?? 1) >= 2)
    }

    // Do not hold later text behind an OSS transfer. Failed local storage
    // defers only this file. An ambiguous ACK must never become a defer.
    private func startFileDelivery(_ item: MaiChatAuthClient.StudioDelivery,
                                   context: WorkstationAccount, canDefer: Bool) {
        fileDeliveries[item.id] = Task { @MainActor [weak self] in
            guard let self else { return }
            defer {
                // stop() has already cleared cancelled tasks. A new login
                // may have started another task for the same receipt.
                if !Task.isCancelled { self.fileDeliveries[item.id] = nil }
            }
            guard !Task.isCancelled, self.identity() == context else { return }
            let stored = (try? await self.storeStudioItem(item, login: context.login, context: context)) == true
            guard !Task.isCancelled, self.identity() == context,
                  UIApplication.shared.applicationState == .active else { return }
            do {
                if stored { try await self.accountAuth.studioAck([item.id]) }
                else if canDefer { try await self.accountAuth.postponeStudio([item.id]) }
            } catch {
                studioLog.error("file_confirmation_failed stored=\(stored) code=\((error as NSError).code)")
            }
        }
    }

    // 接收端仅负责持久化。服务分页和跨设备副本由共享核心校验。
    private func storeStudioItem(_ item: MaiChatAuthClient.StudioDelivery, login: String,
                                 context: WorkstationAccount) async throws -> Bool {
        func retry(_ reason: String) -> Bool {
            studioLog.notice("store_retry reason=\(reason, privacy: .public) receipt=\(studioTag(item.id), privacy: .public)")
            return false
        }
        let frame = item.frame
        let copy = item.projection == true
        let address = copy ? frame.to : frame.from
        guard let peer = studioInbox.devices.first(where: { $0.id == address.device && $0.active && $0.transport == "maiim" }),
              copy ? (login == item.sender && peer.grantId != nil && peer.grantId == item.targetGrant)
                   : (peer.imUserId == item.sender && (item.sourceGrant == nil || peer.grantId == item.sourceGrant))
        else { return retry("peer_grant") }
        // 旧腾讯文件信封有独立的校验规则。原生 attachment 不属于普通文字帧，
        // 已由共享 SDK 校验地址与附件，避免按文字帧拒绝工作站返回的文件。
        if item.attachment == nil || copy { _ = try frame.encoded(attachment:item.attachment) }
        if !copy && !studioInbox.canAssociate(frame) { return retry("missing_origin") }
        var cached: StudioFile?
        if let info = item.attachment {
            cached = try await accountAuth.studioDownload(item, info: info)
            guard !Task.isCancelled, identity() == context,
                  studioInbox.devices.contains(where: { $0.active && $0.sameAuthorization(peer) }), peer.active else { throw CancellationError() }
        }
        let stored = await studioInbox.storeDelivery(for: peer) {
            if copy { return studioInbox.mirror(frame, file: cached) || retry("mirror") }
            if let info = item.attachment, let cached {
                let envelope = StudioFileEnvelope(namespace: "multi-ai-code", version: 2, origin: "machine",
                                                  attachment: info, studio: frame)
                studioInbox.receiveFile(login: login, sender: item.sender, envelope: envelope, cached: cached)
                return true
            }
            studioInbox.receive(login: login, sender: item.sender, frame: frame)
            return studioInbox.acceptedProgress(frame) || retry("progress")
        }
        return stored || retry("persistence")
    }

    private func refreshDirectory() async throws {
        guard let context = identity(), pin != "tencent" else { return }
        let directory = try await accountAuth.studioDirectory()
        guard context == identity(), context.owner == directory.ownerId else { throw CancellationError() }
        for entry in directory.studios { studioInbox.applyDirectory(entry, owner: context.owner) }
    }

    func refresh() async throws {
        guard let context = identity() else { throw MaiChatAuthError.sessionExpired }
        refreshID &+= 1
        let request = refreshID
        var roster = try await accountAuth.studioDevices()
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--studio-maiim-test"), roster.mock == true {
            roster = StudioRoster(appId: roster.appId, ownerId: roster.ownerId, human: roster.human,
                                  devices: roster.devices, mock: nil)
        }
        #endif
        guard request == refreshID, context == identity() else { throw CancellationError() }
        // A diagnostic pin can narrow an authorized roster, never rewrite its route.
        if let pin {
            let active = roster.devices.filter(\.active)
            guard Set(active.map(\.id)).count == active.count,
                  Set(active.map(\.imUserId)).count == active.count else {
                studioInbox.reset()
                throw StudioSessionFrame.InvalidFrame()
            }
            roster.devices.removeAll { $0.transport != pin }
        }
        try studioInbox.install(roster, owner: context.owner, login: context.login)
    }
}
