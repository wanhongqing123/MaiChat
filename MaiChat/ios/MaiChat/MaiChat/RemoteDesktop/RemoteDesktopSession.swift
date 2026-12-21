// 文件作用：维护远程桌面连接、视频帧、输入事件和会话重连状态。
// 阅读边界：会话协议与网络时序在这里处理；可视化和手势位于 RemoteDesktopView。
// 维护 WebRTC 中继连接、授权、首帧和退出状态。
import Foundation
import MaiChatCore
import SwiftUI
import UIKit

@preconcurrency import WebRTC

enum RemoteDesktopViewerState: Equatable {
    case idle
    case inviting
    case connecting
    case viewing
    case failed(String)

    var isActive: Bool {
        switch self {
        case .inviting, .connecting, .viewing:
            return true
        case .idle, .failed:
            return false
        }
    }

    var statusText: String {
        switch self {
        case .idle:
            return "选择一台设备开始查看"
        case .inviting:
            return "等待对方确认..."
        case .connecting:
            return "正在连接对方屏幕..."
        case .viewing:
            return "远程画面已连接"
        case let .failed(reason):
            return reason
        }
    }

    var diagnosticName: String {
        switch self {
        case .idle:
            return "idle"
        case .inviting:
            return "inviting"
        case .connecting:
            return "connecting"
        case .viewing:
            return "viewing"
        case .failed:
            return "failed"
        }
    }
}

enum RemotePointerCaptureDropReason: String {
    case invalidGeometry = "invalid-geometry"
    case letterbox
}

struct RemotePointerCaptureDiagnostic {
    let location: CGPoint
    let viewportSize: CGSize
    let videoSize: CGSize
    let activeContentRect: CGRect?
    let normalizedPoint: CGPoint?
    let dropReason: RemotePointerCaptureDropReason?
}

@MainActor
final class RemoteDesktopSession: NSObject, ObservableObject {
    @Published private(set) var state: RemoteDesktopViewerState = .idle
    @Published private(set) var peerUserID = ""
    @Published private(set) var noticeText: String?
    @Published private(set) var inputPermissionMissing = false
    @Published private(set) var remoteVideoSize: CGSize = .zero
    @Published private(set) var captureGeometry: CaptureGeometry?
    @Published private(set) var isControlEnabled = false
    @Published private(set) var isLeftButtonHeld = false

    private let diagnosticLog: any DiagnosticLogSink
    private weak var renderView: UIView?
    private var credentials: MaiChatRemoteDesktopCredential?
    @Published private(set) var discoveredDevices: [RemoteDesktopSignal] = []
    @Published private(set) var isDiscoveringDevices = false
    @Published private(set) var discoveryError: String?
    private var discoveryPeerUserID = ""
    private var discoveryID = ""
    private var discoveryTask: Task<Void, Never>?
    private var targetDeviceID = ""
    var localDeviceID: String { AIAssistantModel.shared.syncDeviceID }
    private var peer: MCRemotePeer?
    private var surface: RTCMTLVideoView?
    private var sessionID = ""
    private var roomID = ""
    private var invitationTimeoutTask: Task<Void, Never>?
    private var pointerFlushTask: Task<Void, Never>?
    private var wheelFlushTask: Task<Void, Never>?
    private var textFlushTask: Task<Void, Never>?
    private var pendingPointerPath: [CGPoint] = []
    private var pendingWheelDelta = 0
    private var pendingWheelPoint = CGPoint(x: 0.5, y: 0.5)
    private var pendingTextInput = ""
    private var lastPointer = CGPoint(x: 0.5, y: 0.5)
    private var lastPointerSentAt: TimeInterval = 0
    private var unreliableInputSequence: UInt32 = 0
    private var reliableInputSequence: UInt32 = 0
    private var requestStartedUptime: TimeInterval?
    private var enterRoomStartedUptime: TimeInterval?
    private var inputDiagnostics = RemoteInputDiagnosticAccumulator()
    private var inputDiagnosticTask: Task<Void, Never>?
    private var viewerHeartbeatTask: Task<Void, Never>?
    private var quietInputWindows = 0
    private var lastPointerCaptureDiagnostic: RemotePointerCaptureDiagnostic?

    init(diagnosticLog: any DiagnosticLogSink = AppDiagnosticLog.shared) {
        self.diagnosticLog = diagnosticLog
        super.init()
    }

    var diagnosticTraceID: String {
        Self.traceTag(for: sessionID)
    }

    var canStart: Bool {
        switch state {
        case .idle, .failed:
            return true
        case .inviting, .connecting, .viewing:
            return false
        }
    }

    /// 发起远程桌面观看请求并记录会话协商状态。
    /// 请求、等待、接受与取消各阶段分开处理，避免旧回执接入新会话。
    func requestView(
        peerUserID: String,
        targetDeviceID: String,
        localUserID: String,
        credential: MaiChatRemoteDesktopCredential
    ) async {
        guard canStart, !targetDeviceID.isEmpty, credential.deviceId == localDeviceID,
              credential.ownerUserId == localUserID,
              credential.userId == RemoteDesktopSignal.mediaUserID(ownerUserID: localUserID, deviceID: localDeviceID)
        else {
            log(
                level: .warning,
                category: "remote-desktop",
                event: "request-blocked",
                fields: ["reason": "session-active"]
            )
            return
        }

        AIAssistantModel.shared.remoteDesktopViewer = self
        cleanupPeer()
        let identifier = Self.newIdentifier()
        let roomIdentifier = Self.newIdentifier()
        cancelDeviceDiscovery()
        self.targetDeviceID = targetDeviceID
        self.peerUserID = peerUserID
        self.sessionID = identifier
        self.roomID = "mc-\(localUserID)-\(roomIdentifier)"
        self.credentials = credential
        captureGeometry = nil
        requestStartedUptime = ProcessInfo.processInfo.systemUptime
        enterRoomStartedUptime = nil
        self.noticeText = nil
        transition(to: .inviting, cause: "user-request")
        scheduleInvitationTimeout(sessionID: identifier)

        let signal = RemoteDesktopSignal(
            kind: .invite,
            sessionID: identifier,
            roomID: roomID
        )
        do {
            try await send(signal, to: peerUserID)
        } catch {
            guard sessionID == identifier, state == .inviting else {
                log(
                    level: .warning,
                    category: "remote-desktop",
                    event: "invite-send-completion-ignored",
                    fields: ["reason": "stale-session"],
                    traceSource: identifier,
                    peerSource: peerUserID
                )
                return
            }
            invitationTimeoutTask?.cancel()
            invitationTimeoutTask = nil
            transition(to: .failed("远程请求发送失败：\(error.localizedDescription)"), cause: "invite-send-failed")
        }
    }

    /// 发现仅走已登录的 IM，不进入远控房间；刷新/关闭使旧 nonce 与回包失效。
    func discoverDevices(peerUserID: String) async {
        AIAssistantModel.shared.remoteDesktopViewer = self
        cancelDeviceDiscovery()
        guard canStart, !peerUserID.isEmpty else {
            discoveryError = "当前无法查找电脑，请检查登录和远控状态后刷新。"
            return
        }
        let id = Self.newIdentifier()
        discoveryID = id
        discoveryPeerUserID = peerUserID
        isDiscoveringDevices = true
        do {
            try await send(RemoteDesktopSignal(kind: .discover, sessionID: id), to: peerUserID)
        } catch {
            guard discoveryID == id else { return }
            finishDiscovery()
            // 可能先收到电脑的回复，随后才丢失发送回执，此时保留有效结果。
            guard discoveredDevices.isEmpty else { return }
            switch (error as? AIBackendError)?.statusCode {
            case 403: discoveryError = "无法确认好友关系，请确认双方已互加好友后刷新。"
            case 401, 409: discoveryError = "设备连接已失效，请重新连接后刷新。"
            default: discoveryError = "查找请求发送失败，请检查网络后刷新。"
            }
            return
        }
        // 发送成功后再给电脑留出应答时间。刷新或关闭后，旧请求不能覆盖新结果。
        guard discoveryID == id else { return }
        discoveryTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(5))
            guard !Task.isCancelled, let self, self.discoveryID == id else { return }
            self.finishDiscovery()
        }
    }

    func cancelDeviceDiscovery() {
        finishDiscovery()
        discoveredDevices = []
        discoveryError = nil
    }

    private func finishDiscovery() {
        discoveryTask?.cancel()
        discoveryTask = nil
        discoveryID = ""
        discoveryPeerUserID = ""
        isDiscoveringDevices = false
    }

    private var inboundSignalTail: Task<Void, Never>?

    func handleIncomingText(from userID: String, text: String,
                            shouldApply: @escaping @MainActor () -> Bool) async -> Bool {
        guard RemoteDesktopSignal.isSignalText(text) else { return false }
        let previous = inboundSignalTail
        let task = Task { [weak self] in
            await previous?.value
            let signal = try? await RemoteIMBackgroundWork.parse { RemoteDesktopSignal.decodeText(text) }
            guard let self, shouldApply() else { return }
            _ = self.applyIncomingSignal(from: userID, text: text, decoded: signal)
        }
        inboundSignalTail = task
        await task.value
        return true
    }

    @discardableResult
    /// 处理远端控制信令并推进当前会话状态机。
    /// 仅接受匹配会话标识的信令；过期或乱序消息不能回退已确认状态。
    private func applyIncomingSignal(from userID: String, text: String, decoded: RemoteDesktopSignal?) -> Bool {
        guard RemoteDesktopSignal.isSignalText(text) else { return false }
        guard let signal = decoded else {
            log(
                level: .warning,
                category: "remote-desktop",
                event: "signal-decode-failed",
                fields: [
                    "bytes": String(text.lengthOfBytes(using: .utf8)),
                    "from": Self.peerTag(for: userID),
                ]
            )
            return true
        }

        log(
            level: .info,
            category: "remote-desktop",
            event: "signal-received",
            fields: [
                "kind": signal.kind.rawValue,
                "from": Self.peerTag(for: userID),
                "incoming_trace": Self.traceTag(for: signal.sessionID),
            ]
        )

        // 仅发现消息按账号发送，其余帧必须绑定本机、所选电脑和当前会话。
        guard signal.version == RemoteDesktopSignal.protocolVersion,
              !signal.sourceDeviceID.isEmpty, signal.sourceDeviceID.count <= 128,
              !signal.sessionID.isEmpty else { return true }
        if signal.kind == .discover { return true } // iOS 不宣称可共享电脑，也不抢先拒绝广播。
        guard signal.targetDeviceID == localDeviceID else { return true }
        if signal.kind == .device {
            guard userID == discoveryPeerUserID, signal.sessionID == discoveryID,
                  signal.canShareScreen else { return true }
            isDiscoveringDevices = false
            if let index = discoveredDevices.firstIndex(where: { $0.sourceDeviceID == signal.sourceDeviceID }) {
                discoveredDevices[index] = signal
            } else if discoveredDevices.count < 64 {
                discoveredDevices.append(signal)
            }
            return true
        }
        if signal.kind != .invite {
            guard userID == peerUserID, signal.sourceDeviceID == targetDeviceID,
                  signal.sessionID == sessionID else { return true }
        }
        switch signal.kind {
        case .discover, .device:
            return true
        case .invite:
            var rejection = RemoteDesktopSignal(
                kind: .reject,
                sessionID: signal.sessionID,
                reason: "iOS 暂不支持共享本机屏幕"
            )
            rejection.targetDeviceID = signal.sourceDeviceID
            Task { [weak self] in
                try? await self?.send(rejection, to: userID)
            }
        case .accept:
            guard userID == peerUserID,
                  signal.sessionID == sessionID,
                  state == .inviting
            else {
                logIgnoredSignal(signal, from: userID)
                return true
            }
            if !signal.roomID.isEmpty {
                roomID = signal.roomID
            }
            applyCaptureGeometry(from: signal)
            transition(to: .connecting, cause: "peer-accepted")
            startViewing()
        case .reject:
            guard userID == peerUserID,
                  signal.sessionID == sessionID,
                  state == .inviting
            else {
                logIgnoredSignal(signal, from: userID)
                return true
            }
            invitationTimeoutTask?.cancel()
            invitationTimeoutTask = nil
            cleanupPeer()
            transition(
                to: .failed(signal.reason.isEmpty ? "对方拒绝了请求" : signal.reason),
                cause: "peer-rejected"
            )
        case .stop:
            guard userID == peerUserID, signal.sessionID == sessionID else {
                logIgnoredSignal(signal, from: userID)
                return true
            }
            resetSession(cause: "peer-stop")
        case .notice:
            guard userID == peerUserID, signal.sessionID == sessionID else {
                logIgnoredSignal(signal, from: userID)
                return true
            }
            if signal.noticeCode == "webrtc-answer", state == .connecting {
                peer?.receiveDescription(signal.sdp)
                return true
            }
            switch signal.noticeCode {
            case "mac-accessibility-denied":
                // 本机仅作提示，不代替 Mac 授权。撤权时丢弃尚未发出的输入。
                inputPermissionMissing = true
                clearPendingTextInput()
                disableControl(sendRelease: true, cause: "mac-accessibility-denied")
            case "mac-accessibility-restored":
                // 恢复权限后仍需用户主动开启控制。
                inputPermissionMissing = false
            case "secure-desktop-entered":
                noticeText = "对方进入了安全桌面，画面可能暂时不可用"
                log(
                    level: .warning,
                    category: "remote-desktop",
                    event: "secure-desktop-entered"
                )
            case "secure-desktop-left":
                noticeText = nil
                log(
                    level: .info,
                    category: "remote-desktop",
                    event: "secure-desktop-left"
                )
            default:
                log(
                    level: .debug,
                    category: "remote-desktop",
                    event: "notice-ignored",
                    fields: ["reason": "unknown-code"]
                )
                break
            }
        }
        return true
    }

    func bindRenderView(_ view: UIView?) {
        guard renderView !== view else { return }
        renderView = view
        log(
            level: .info,
            category: "remote-desktop",
            event: view == nil ? "render-unbound" : "render-bound",
            fields: ["remote_view_started": diagnosticBool(isRemoteViewStartedForDiagnostics)]
        )
        attachSurface()
    }

    private func attachSurface() {
        surface?.removeFromSuperview()
        guard let host = renderView, let surface else { return }
        surface.frame = host.bounds
        surface.autoresizingMask = [.flexibleWidth, .flexibleHeight]
        surface.isUserInteractionEnabled = false
        host.addSubview(surface)
    }

    func setControlEnabled(_ enabled: Bool) {
        guard enabled != isControlEnabled else { return }
        guard !enabled || (state == .viewing && !inputPermissionMissing) else {
            log(
                level: .warning,
                category: "remote-input",
                event: "control-blocked",
                fields: ["reason": inputPermissionMissing ? "mac-accessibility-denied" : "not-viewing"]
            )
            return
        }
        if enabled {
            isControlEnabled = true
            startInputDiagnostics()
            log(
                level: .info,
                category: "remote-input",
                event: "control-start",
                fields: ["entered_room": diagnosticBool(hasEnteredRoomForDiagnostics)]
            )
        } else {
            disableControl(sendRelease: true, cause: "user-disabled")
        }
    }

    func movePointer(x: Double, y: Double) {
        guard isControlEnabled else { return }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return
        }
        let point = normalizedPoint(x: x, y: y)
        inputDiagnostics.recordMove(x: point.x, y: point.y)
        lastPointer = point
        pendingPointerPath.append(point)
        if pendingPointerPath.count > 12 {
            pendingPointerPath.remove(at: pendingPointerPath.count / 2)
            inputDiagnostics.recordCoalescedMove()
        }
        flushPointerIfReady()
    }

    func recordPointerCapture(_ diagnostic: RemotePointerCaptureDiagnostic) {
        guard isControlEnabled else { return }
        inputDiagnostics.recordPointerSeen()
        switch diagnostic.dropReason {
        case .invalidGeometry:
            inputDiagnostics.recordPointerDroppedInvalidGeometry()
        case .letterbox:
            inputDiagnostics.recordPointerDroppedLetterbox()
        case nil:
            break
        }
        lastPointerCaptureDiagnostic = diagnostic
    }

    func clickMouse(
        button: RemoteMouseButton,
        x: Double,
        y: Double,
        clickCount: Int = 1
    ) {
        guard clickCount > 0 else { return }
        guard isControlEnabled else { return }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return
        }
        let point = normalizedPoint(x: x, y: y)
        inputDiagnostics.recordClick(x: point.x, y: point.y)
        lastPointer = point
        clearPendingPointer()
        flushPendingTextInput()

        var events: [RemoteInputEvent] = []
        for _ in 0..<min(clickCount, 2) {
            events.append(.mouseButton(button: button, pressed: true, x: point.x, y: point.y))
            events.append(.mouseButton(button: button, pressed: false, x: point.x, y: point.y))
        }
        _ = sendInputEvents(events, channel: .reliable)
    }

    func clickMouseAtCurrentPointer(button: RemoteMouseButton) {
        clickMouse(button: button, x: lastPointer.x, y: lastPointer.y)
    }

    func setLeftButtonHeld(_ held: Bool) {
        guard isControlEnabled else { return }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return
        }
        guard held != isLeftButtonHeld else { return }
        inputDiagnostics.recordClick(x: lastPointer.x, y: lastPointer.y)
        clearPendingPointer()
        flushPendingTextInput()
        let event = RemoteInputEvent.mouseButton(
            button: .left,
            pressed: held,
            x: lastPointer.x,
            y: lastPointer.y
        )
        if sendInputEvents([event], channel: .reliable) {
            isLeftButtonHeld = held
        }
    }

    func scrollPointer(delta: Int, x: Double, y: Double) {
        guard delta != 0 else { return }
        guard isControlEnabled else { return }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return
        }
        let point = normalizedPoint(x: x, y: y)
        inputDiagnostics.recordWheel(x: point.x, y: point.y)
        lastPointer = point
        pendingWheelDelta += delta
        pendingWheelPoint = point
        scheduleWheelFlush()
    }

    @discardableResult
    func sendTextInput(_ text: String) -> Bool {
        guard !text.isEmpty else { return false }
        guard isControlEnabled else { return false }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return false
        }
        inputDiagnostics.recordText(
            characterCount: text.count,
            utf8Bytes: text.lengthOfBytes(using: .utf8)
        )
        pendingTextInput.append(text)
        if pendingTextInput.lengthOfBytes(using: .utf8) >= 700 {
            flushPendingTextInput()
        } else {
            scheduleTextFlush()
        }
        return true
    }

    func sendKeyPress(_ keyCode: UInt32) {
        guard isControlEnabled else { return }
        guard state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return
        }
        flushPendingTextInput()
        inputDiagnostics.recordKey()
        _ = sendInputEvents(
            [.key(code: keyCode, pressed: true), .key(code: keyCode, pressed: false)],
            channel: .reliable
        )
    }

    func stop(cause: String = "user") async {
        let peer = peerUserID
        let currentSessionID = sessionID
        let stoppedDeviceID = targetDeviceID
        log(
            level: .info,
            category: "remote-desktop",
            event: "stop-requested",
            fields: ["source": cause]
        )
        resetSession(cause: cause == "user" ? "user-stop" : cause)
        guard !peer.isEmpty, !currentSessionID.isEmpty else { return }
        do {
            var stopped = RemoteDesktopSignal(kind: .stop, sessionID: currentSessionID)
            stopped.targetDeviceID = stoppedDeviceID
            try await send(stopped, to: peer)
        } catch {
            // send(_:to:) 已记录可公开的错误类型和数字代码。
        }
    }

    /// 在信令确认后启动媒体接收与画面渲染。
    /// 启动失败时结束本次会话并释放已占用的设备资源。
    private func startViewing() {
        guard let credentials, !roomID.isEmpty else {
            log(
                level: .error,
                category: "remote-desktop",
                event: "enter-room-blocked",
                fields: ["reason": "missing-parameters"]
            )
            fail("远程连接参数不完整")
            return
        }

        startViewerHeartbeat()

        let servers: [[String: Any]] = credentials.iceServers.map {
            ["urls": $0.urls, "username": $0.username, "credential": $0.credential]
        }
        guard credentials.iceTransportPolicy == "relay",
              let link = MCRemotePeer(servers: servers, sharing: false) else {
            fail("远程中继不可用")
            return
        }
        peer = link
        let id = sessionID
        let user = peerUserID
        surface = RTCMTLVideoView(frame: .zero)
        surface?.videoContentMode = .scaleAspectFit
        attachSurface()
        // The shared Apple peer marshals callbacks to the main queue. A callback
        // from a stopped connection must never affect the replacement session.
        link.sendDescription = { [weak self] sdp in
            Task { @MainActor in
                guard let self, self.sessionID == id, self.state == .connecting else { return }
                var offer = RemoteDesktopSignal(kind: .notice, sessionID: id, noticeCode: "webrtc-offer")
                offer.sdp = sdp
                do { try await self.send(offer, to: user) }
                catch { if self.sessionID == id { self.fail("远程协商失败，请重新连接") } }
            }
        }
        link.failed = { [weak self] _ in
            guard let self, self.sessionID == id else { return }
            self.fail("远程中继连接中断，请重新连接")
        }
        link.receivedFrame = { [weak self] frame in
            guard let self, self.sessionID == id, self.state == .viewing || self.state == .connecting else { return }
            let size = CGSize(width: Int(frame.width), height: Int(frame.height))
            if self.remoteVideoSize != size {
                self.remoteVideoSize = size
                self.surface?.setSize(size)
            }
            self.surface?.renderFrame(frame)
            if self.state == .connecting {
                self.invitationTimeoutTask?.cancel()
                self.invitationTimeoutTask = nil
                self.transition(to: .viewing, cause: "first-video-frame")
            }
        }
        enterRoomStartedUptime = ProcessInfo.processInfo.systemUptime
        link.startViewer()
    }

    private enum InputChannel {
        case unreliable
        case reliable
    }

    private func normalizedPoint(x: Double, y: Double) -> CGPoint {
        CGPoint(x: Self.clamped(x), y: Self.clamped(y))
    }

    private static func clamped(_ value: Double) -> Double {
        guard value.isFinite else { return 0 }
        return min(max(value, 0), 1)
    }

    private func flushPointerIfReady() {
        guard pointerFlushTask == nil, !pendingPointerPath.isEmpty else { return }
        let elapsed = ProcessInfo.processInfo.systemUptime - lastPointerSentAt
        // 合并连续指针移动，可靠的键盘和点击事件走独立数据通道。
        let delay = max(0, (1.0 / 15.0) - elapsed)
        if delay == 0 {
            flushPendingPointer()
            return
        }
        pointerFlushTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(delay))
            guard !Task.isCancelled, let self else { return }
            self.pointerFlushTask = nil
            self.flushPendingPointer()
        }
    }

    private func flushPendingPointer() {
        guard isControlEnabled, state == .viewing, !pendingPointerPath.isEmpty else {
            clearPendingPointer()
            return
        }
        let events = pendingPointerPath.map { point in
            RemoteInputEvent.mouseMove(x: point.x, y: point.y)
        }
        if sendInputEvents(events, channel: .unreliable) {
            pendingPointerPath.removeAll(keepingCapacity: true)
            lastPointerSentAt = ProcessInfo.processInfo.systemUptime
        } else {
            inputDiagnostics.recordRetry()
            pointerFlushTask = Task { [weak self] in
                try? await Task.sleep(for: .milliseconds(50))
                guard !Task.isCancelled, let self else { return }
                self.pointerFlushTask = nil
                self.flushPendingPointer()
            }
        }
    }

    private func clearPendingPointer() {
        pointerFlushTask?.cancel()
        pointerFlushTask = nil
        pendingPointerPath.removeAll(keepingCapacity: true)
    }

    private func scheduleWheelFlush() {
        guard wheelFlushTask == nil else { return }
        wheelFlushTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(40))
            guard !Task.isCancelled, let self else { return }
            self.wheelFlushTask = nil
            self.flushPendingWheel()
        }
    }

    private func flushPendingWheel() {
        guard isControlEnabled, state == .viewing, pendingWheelDelta != 0 else {
            clearPendingWheel()
            return
        }
        let delta = pendingWheelDelta
        let point = pendingWheelPoint
        if sendInputEvents(
            [.mouseWheel(delta: delta, x: point.x, y: point.y)],
            channel: .reliable
        ) {
            pendingWheelDelta = 0
        }
        if pendingWheelDelta != 0 {
            inputDiagnostics.recordRetry()
            scheduleWheelFlush()
        }
    }

    private func clearPendingWheel() {
        wheelFlushTask?.cancel()
        wheelFlushTask = nil
        pendingWheelDelta = 0
    }

    private func scheduleTextFlush() {
        guard textFlushTask == nil, !pendingTextInput.isEmpty else { return }
        textFlushTask = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(20))
            guard !Task.isCancelled, let self else { return }
            self.textFlushTask = nil
            self.flushPendingTextInput()
        }
    }

    private func flushPendingTextInput() {
        textFlushTask?.cancel()
        textFlushTask = nil
        guard !pendingTextInput.isEmpty else { return }
        guard isControlEnabled, state == .viewing else {
            pendingTextInput.removeAll(keepingCapacity: true)
            return
        }

        let text = pendingTextInput
        pendingTextInput.removeAll(keepingCapacity: true)
        for chunk in Self.textChunks(text, maximumUTF8Bytes: 700) {
            if !sendTextChunk(chunk) {
                break
            }
        }
    }

    private func clearPendingTextInput() {
        textFlushTask?.cancel()
        textFlushTask = nil
        pendingTextInput.removeAll(keepingCapacity: true)
    }

    private func sendTextChunk(_ text: String) -> Bool {
        guard !text.isEmpty else { return true }
        let events: [RemoteInputEvent] = [.text(text)]
        if inputPacketFits(events, channel: .reliable) {
            return sendInputEvents(events, channel: .reliable)
        }

        guard text.count > 1 else {
            inputDiagnostics.recordOversizedPacket()
            return false
        }
        let midpoint = text.index(text.startIndex, offsetBy: text.count / 2)
        let firstHalf = String(text[..<midpoint])
        let secondHalf = String(text[midpoint...])
        return sendTextChunk(firstHalf) && sendTextChunk(secondHalf)
    }

    private func inputPacketFits(_ events: [RemoteInputEvent], channel: InputChannel) -> Bool {
        let currentSequence = channel == .reliable
            ? reliableInputSequence
            : unreliableInputSequence
        return RemoteInputPacket(
            sessionID: sessionID,
            sequence: currentSequence &+ 1,
            events: events
        ).fitsInOnePacket()
    }

    @discardableResult
    /// 把触摸、鼠标和键盘输入批量发送到远端。
    /// 按顺序合并高频事件，保持按下与释放的完整配对。
    private func sendInputEvents(_ events: [RemoteInputEvent], channel: InputChannel) -> Bool {
        guard !events.isEmpty else {
            log(
                level: .warning,
                category: "remote-input",
                event: "packet-blocked",
                fields: ["reason": "events-empty"]
            )
            return false
        }
        guard !sessionID.isEmpty, state == .viewing else {
            inputDiagnostics.recordBlockedByState()
            return false
        }

        guard let peer, peer.inputReady else {
            inputDiagnostics.recordBlockedNotInRoom()
            return false
        }
        let currentSequence = channel == .reliable
            ? reliableInputSequence
            : unreliableInputSequence
        let nextSequence = currentSequence &+ 1
        let packet = RemoteInputPacket(
            sessionID: sessionID,
            sequence: nextSequence,
            events: events
        )
        let data: Data
        do {
            data = try packet.encodedData()
        } catch {
            inputDiagnostics.recordEncodingFailure()
            return false
        }
        guard data.count <= RemoteInputPacket.maximumPacketBytes else {
            inputDiagnostics.recordOversizedPacket()
            return false
        }

        let reliable = channel == .reliable
        let commandID = reliable
            ? RemoteInputPacket.reliableCommandID
            : RemoteInputPacket.unreliableCommandID
        guard peer.sendInput(data, command: Int32(commandID)) else {
            inputDiagnostics.recordSDKRejection()
            return false
        }
        if reliable {
            reliableInputSequence = nextSequence
        } else {
            unreliableInputSequence = nextSequence
        }
        inputDiagnostics.recordSent(
            reliable: reliable,
            eventCount: events.count,
            byteCount: data.count
        )
        return true
    }

    private func disableControl(sendRelease: Bool, cause: String) {
        let cancelledPendingMoves = pendingPointerPath.count
        let cancelledPendingWheel = pendingWheelDelta == 0 ? 0 : 1
        var cancelledPendingTextBytes = 0
        clearPendingPointer()
        clearPendingWheel()
        if isControlEnabled, state == .viewing {
            flushPendingTextInput()
        } else {
            cancelledPendingTextBytes = pendingTextInput.lengthOfBytes(using: .utf8)
            clearPendingTextInput()
        }
        var releaseSent = false
        if sendRelease, isControlEnabled, state == .viewing {
            releaseSent = sendInputEvents([.releaseAll], channel: .reliable)
        }
        let wasEnabled = isControlEnabled
        isControlEnabled = false
        isLeftButtonHeld = false
        if wasEnabled {
            flushInputDiagnostics(forceHeartbeat: false)
            stopInputDiagnostics()
            log(
                level: .info,
                category: "remote-input",
                event: "control-stop",
                fields: [
                    "cause": cause,
                    "release_requested": diagnosticBool(sendRelease),
                    "release_sent": diagnosticBool(releaseSent),
                    "cancelled_pending_move": String(cancelledPendingMoves),
                    "cancelled_pending_wheel": String(cancelledPendingWheel),
                    "cancelled_pending_text_bytes": String(cancelledPendingTextBytes),
                ]
            )
        }
    }

    private static func textChunks(_ text: String, maximumUTF8Bytes: Int) -> [String] {
        guard !text.isEmpty else { return [] }
        var chunks: [String] = []
        var current = ""
        var currentBytes = 0
        for character in text {
            let value = String(character)
            let byteCount = value.lengthOfBytes(using: .utf8)
            if !current.isEmpty, currentBytes + byteCount > maximumUTF8Bytes {
                chunks.append(current)
                current = ""
                currentBytes = 0
            }
            current.append(character)
            currentBytes += byteCount
        }
        if !current.isEmpty {
            chunks.append(current)
        }
        return chunks
    }

    private func scheduleInvitationTimeout(sessionID: String) {
        invitationTimeoutTask?.cancel()
        invitationTimeoutTask = Task { [weak self] in
            try? await Task.sleep(for: .seconds(30))
            guard !Task.isCancelled, let self,
                  self.sessionID == sessionID,
                  self.state == .inviting || self.state == .connecting
            else {
                return
            }
            let peer = self.peerUserID
            self.log(
                level: .error,
                category: "remote-desktop",
                event: "invitation-timeout",
                fields: ["elapsed_ms": self.elapsedMilliseconds(since: self.requestStartedUptime)]
            )
            self.cleanupPeer()
            self.transition(to: .failed("对方未在规定时间内响应"), cause: "invitation-timeout")
            do {
                try await self.send(
                    RemoteDesktopSignal(kind: .stop, sessionID: sessionID),
                    to: peer
                )
            } catch {
                // send(_:to:) 会记录不包含敏感内容的失败条目。
            }
        }
    }

    /// 通过当前远程桌面传输通道发送控制数据。
    /// 会话失效或传输失败时返回错误，不吞掉用户输入。
    private func send(_ signal: RemoteDesktopSignal, to userID: String) async throws {
        let startedAt = ProcessInfo.processInfo.systemUptime
        log(
            level: .info,
            category: "remote-desktop",
            event: "signal-send-start",
            fields: ["kind": signal.kind.rawValue],
            traceSource: signal.sessionID,
            peerSource: userID
        )
        var addressed = signal
        addressed.version = RemoteDesktopSignal.protocolVersion
        addressed.sourceDeviceID = localDeviceID
        if addressed.targetDeviceID.isEmpty && addressed.kind != .discover {
            guard addressed.sessionID == sessionID, userID == peerUserID else { return }
            addressed.targetDeviceID = targetDeviceID
        }
        guard addressed.kind == .discover || !addressed.targetDeviceID.isEmpty else { return }
        do {
            try await AIAssistantModel.shared.sendDesktopSignal(addressed, to: userID)
            log(
                level: .info,
                category: "remote-desktop",
                event: "signal-send-finished",
                fields: [
                    "kind": signal.kind.rawValue,
                    "result": "ok",
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ],
                traceSource: signal.sessionID,
                peerSource: userID
            )
        } catch {
            let errorValue = error as NSError
            log(
                level: .error,
                category: "remote-desktop",
                event: "signal-send-failed",
                fields: [
                    "kind": signal.kind.rawValue,
                    "error_domain": errorValue.domain,
                    "error_code": String(errorValue.code),
                    "duration_ms": elapsedMilliseconds(since: startedAt),
                ],
                traceSource: signal.sessionID,
                peerSource: userID
            )
            throw error
        }
    }

    private func fail(_ reason: String, cause: String = "session-failure", code: Int? = nil) {
        let peer = peerUserID
        let currentSessionID = sessionID
        let failedDeviceID = targetDeviceID
        invitationTimeoutTask?.cancel()
        invitationTimeoutTask = nil
        cleanupPeer()
        transition(to: .failed(reason), cause: cause, code: code)
        if !peer.isEmpty, !currentSessionID.isEmpty {
            Task { [weak self] in
                do {
                    var stopped = RemoteDesktopSignal(kind: .stop, sessionID: currentSessionID)
                    stopped.targetDeviceID = failedDeviceID
                    try await self?.send(stopped, to: peer)
                } catch {
                    // send(_:to:) 会记录不包含敏感内容的失败条目。
                }
            }
        }
    }

    private func resetSession(cause: String) {
        cancelDeviceDiscovery()
        invitationTimeoutTask?.cancel()
        invitationTimeoutTask = nil
        cleanupPeer()
        transition(to: .idle, cause: cause)
        peerUserID = ""
        targetDeviceID = ""
        sessionID = ""
        roomID = ""
        credentials = nil
        noticeText = nil
        remoteVideoSize = .zero
        captureGeometry = nil
        requestStartedUptime = nil
        enterRoomStartedUptime = nil
    }

    /// 停止 WebRTC 媒体流并释放当前远程桌面资源。
    /// 清理顺序避免旧连接回调重新激活已结束的页面。
    private func cleanupPeer() {
        inputPermissionMissing = false
        stopViewerHeartbeat()
        disableControl(sendRelease: true, cause: "session-cleanup")
        peer?.close()
        peer = nil
        surface?.removeFromSuperview()
        surface = nil
        credentials = nil
        unreliableInputSequence = 0
        reliableInputSequence = 0
        lastPointerSentAt = 0
        stopInputDiagnostics()
        lastPointerCaptureDiagnostic = nil
        quietInputWindows = 0
    }

    private func transition(
        to nextState: RemoteDesktopViewerState,
        cause: String,
        code: Int? = nil
    ) {
        var fields = [
            "from": state.diagnosticName,
            "to": nextState.diagnosticName,
            "cause": cause,
        ]
        if let code {
            fields["code"] = String(code)
        }
        log(
            level: nextState.diagnosticName == "failed" ? .error : .info,
            category: "remote-desktop",
            event: "state-transition",
            fields: fields
        )
        state = nextState
    }

    private func applyCaptureGeometry(from signal: RemoteDesktopSignal) {
        var fields: [String: String]
        switch signal.captureGeometryDisposition {
        case .absent:
            captureGeometry = nil
            fields = [
                "result": "absent",
                "reason": "missing",
                "fallback": "encoded-frame",
            ]
        case let .accepted(geometry):
            captureGeometry = geometry
            fields = captureGeometryDiagnosticFields(geometry)
            fields["result"] = "accepted"
            fields["fallback"] = "active-content"
        case let .ignored(candidate, reason):
            captureGeometry = nil
            fields = candidate.map(captureGeometryDiagnosticFields) ?? [:]
            fields["result"] = "ignored"
            fields["reason"] = reason
            fields["fallback"] = "encoded-frame"
        }
        log(
            level: fields["result"] == "ignored" ? .warning : .info,
            category: "remote-desktop",
            event: "capture-geometry",
            fields: fields
        )
    }

    private func logIgnoredSignal(_ signal: RemoteDesktopSignal, from userID: String) {
        let reason: String
        if userID != peerUserID {
            reason = "peer-mismatch"
        } else if signal.sessionID != sessionID {
            reason = "session-mismatch"
        } else {
            reason = "state-mismatch"
        }
        log(
            level: .warning,
            category: "remote-desktop",
            event: "signal-ignored",
            fields: [
                "kind": signal.kind.rawValue,
                "reason": reason,
                "from": Self.peerTag(for: userID),
                "incoming_trace": Self.traceTag(for: signal.sessionID),
            ]
        )
    }

    private func startInputDiagnostics() {
        stopInputDiagnostics()
        inputDiagnostics = RemoteInputDiagnosticAccumulator()
        quietInputWindows = 0
        inputDiagnosticTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .seconds(1))
                guard !Task.isCancelled, let self else { return }
                self.flushInputDiagnostics(forceHeartbeat: false)
            }
        }
    }

    private func startViewerHeartbeat() {
        stopViewerHeartbeat()
        let heartbeatSessionID = sessionID
        guard !heartbeatSessionID.isEmpty else { return }
        viewerHeartbeatTask = Task { [weak self] in
            while !Task.isCancelled {
                do {
                    try await Task.sleep(for: .seconds(5))
                } catch {
                    return
                }
                guard let self,
                      self.sessionID == heartbeatSessionID,
                      self.state == .connecting || self.state == .viewing
                else {
                    return
                }
                self.log(
                    level: .debug,
                    category: "remote-desktop",
                    event: "viewer-heartbeat",
                    fields: [
                        "entered_room": self.diagnosticBool(self.hasEnteredRoomForDiagnostics),
                        "enter_in_flight": self.diagnosticBool(self.isEnterRoomInFlightForDiagnostics),
                        "remote_view_started": self.diagnosticBool(self.isRemoteViewStartedForDiagnostics),
                        "render_bound": self.diagnosticBool(self.renderView != nil),
                        "video_size": "\(Int(self.remoteVideoSize.width))x\(Int(self.remoteVideoSize.height))",
                        "control_enabled": self.diagnosticBool(self.isControlEnabled),
                    ]
                )
            }
        }
    }

    private func stopViewerHeartbeat() {
        viewerHeartbeatTask?.cancel()
        viewerHeartbeatTask = nil
    }

    private func stopInputDiagnostics() {
        inputDiagnosticTask?.cancel()
        inputDiagnosticTask = nil
    }

    /// 汇总一段时间内的输入事件与延迟诊断。
    /// 日志记录聚合指标而非逐个高频事件，避免排查本身阻塞主线程。
    private func flushInputDiagnostics(forceHeartbeat: Bool) {
        let snapshot = inputDiagnostics.takeSnapshot()
        if snapshot.hasActivity {
            quietInputWindows = 0
            var fields: [String: String] = ["window_ms": "1000"]
            fields["pointer_seen"] = String(snapshot.pointerEventsSeen)
            fields["dropped_invalid_geometry"] = String(snapshot.droppedInvalidGeometry)
            fields["dropped_letterbox"] = String(snapshot.droppedLetterbox)
            fields["coalesced_move"] = String(snapshot.coalescedMoves)
            fields["captured_move"] = String(snapshot.capturedMoves)
            fields["captured_click"] = String(snapshot.capturedClicks)
            fields["captured_wheel"] = String(snapshot.capturedWheels)
            fields["captured_key"] = String(snapshot.capturedKeys)
            fields["captured_text_chars"] = String(snapshot.capturedTextCharacters)
            fields["captured_text_bytes"] = String(snapshot.capturedTextUTF8Bytes)
            fields["sent_reliable"] = String(snapshot.sentReliablePackets)
            fields["sent_unreliable"] = String(snapshot.sentUnreliablePackets)
            fields["sent_events"] = String(snapshot.sentEvents)
            fields["sent_bytes"] = String(snapshot.sentBytes)
            fields["sdk_rejected"] = String(snapshot.rejectedBySDK)
            fields["blocked_state"] = String(snapshot.blockedByState)
            fields["blocked_not_in_room"] = String(snapshot.blockedNotInRoom)
            fields["encode_failed"] = String(snapshot.encodingFailures)
            fields["oversized"] = String(snapshot.oversizedPackets)
            fields["retry"] = String(snapshot.retries)
            fields["pending_move"] = String(pendingPointerPath.count)
            fields["pending_wheel"] = String(pendingWheelDelta)
            fields["encoded_frame"] = sizeDiagnosticText(remoteVideoSize)
            fields["coordinate_space"] = captureGeometry == nil
                ? "encoded-frame-normalized"
                : "source-normalized"
            if let activeContentRect = RemoteDesktopCoordinateMapper.activeContentRect(
                encodedFrameRect: CGRect(origin: .zero, size: remoteVideoSize),
                captureGeometry: captureGeometry
            ) {
                fields["active_content_rect"] = rectDiagnosticText(activeContentRect)
            }
            if let captureGeometry {
                fields.merge(
                    captureGeometryDiagnosticFields(captureGeometry),
                    uniquingKeysWith: { _, new in new }
                )
                fields["geometry_fallback"] = "active-content"
            } else {
                fields["geometry_fallback"] = "encoded-frame"
            }
            let capturedPosition = snapshot.capturedMoves
                + snapshot.capturedClicks
                + snapshot.capturedWheels
            if capturedPosition > 0,
               let x = snapshot.lastKnownX,
               let y = snapshot.lastKnownY
            {
                fields["last_point"] = String(format: "%.4f,%.4f", x, y)
            }
            if snapshot.pointerEventsSeen > 0,
               let capture = lastPointerCaptureDiagnostic
            {
                fields["capture_raw"] = String(
                    format: "%.1f,%.1f",
                    capture.location.x,
                    capture.location.y
                )
                fields["capture_viewport"] = String(
                    format: "%.1fx%.1f",
                    capture.viewportSize.width,
                    capture.viewportSize.height
                )
                fields["capture_video"] = String(
                    format: "%.0fx%.0f",
                    capture.videoSize.width,
                    capture.videoSize.height
                )
                if let activeContentRect = capture.activeContentRect {
                    fields["capture_active_content_rect"] = rectDiagnosticText(activeContentRect)
                }
                if let point = capture.normalizedPoint {
                    fields["capture_normalized"] = String(
                        format: "%.4f,%.4f",
                        point.x,
                        point.y
                    )
                    fields["capture_result"] = "mapped"
                } else {
                    fields["capture_result"] = capture.dropReason?.rawValue ?? "dropped"
                }
            }
            let hasFailure = snapshot.rejectedBySDK > 0
                || snapshot.blockedByState > 0
                || snapshot.blockedNotInRoom > 0
                || snapshot.encodingFailures > 0
                || snapshot.oversizedPackets > 0
                || snapshot.droppedInvalidGeometry > 0
                || snapshot.droppedLetterbox > 0
            log(
                level: hasFailure ? .warning : .info,
                category: "remote-input",
                event: "summary",
                fields: fields
            )
            return
        }

        quietInputWindows += 1
        guard forceHeartbeat || quietInputWindows >= 5 else { return }
        quietInputWindows = 0
        log(
            level: .debug,
            category: "remote-input",
            event: "heartbeat",
            fields: [
                "control_enabled": diagnosticBool(isControlEnabled),
                "entered_room": diagnosticBool(hasEnteredRoomForDiagnostics),
                "pending_move": String(pendingPointerPath.count),
                "pending_wheel": String(pendingWheelDelta),
            ]
        )
    }

    private func log(
        level: DiagnosticLogLevel,
        category: String,
        event: String,
        fields: [String: String] = [:],
        traceSource: String? = nil,
        peerSource: String? = nil,
        roomSource: String? = nil
    ) {
        var context = fields
        context["state"] = state.diagnosticName
        context["trace"] = Self.traceTag(for: traceSource ?? sessionID)
        let peer = peerSource ?? peerUserID
        if !peer.isEmpty {
            context["peer"] = Self.peerTag(for: peer)
        }
        let room = roomSource ?? roomID
        if !room.isEmpty {
            context["room"] = Self.roomTag(for: room)
        }
        diagnosticLog.record(
            level: level,
            category: category,
            event: event,
            fields: context
        )
    }

    private func elapsedMilliseconds(since startedAt: TimeInterval?) -> String {
        guard let startedAt else { return "unknown" }
        let elapsed = max(ProcessInfo.processInfo.systemUptime - startedAt, 0)
        return String(Int((elapsed * 1_000).rounded()))
    }

    private func diagnosticBool(_ value: Bool) -> String {
        value ? "true" : "false"
    }

    private func captureGeometryDiagnosticFields(
        _ geometry: CaptureGeometry
    ) -> [String: String] {
        [
            "source_size": "\(geometry.sourceWidth)x\(geometry.sourceHeight)",
            "capture_rect":
                "\(geometry.captureX),\(geometry.captureY) \(geometry.captureWidth)x\(geometry.captureHeight)",
            "content_mode": geometry.contentMode,
            "geometry_revision": String(geometry.revision),
        ]
    }

    private func sizeDiagnosticText(_ size: CGSize) -> String {
        String(format: "%.0fx%.0f", size.width, size.height)
    }

    private func rectDiagnosticText(_ rect: CGRect) -> String {
        String(
            format: "%.1f,%.1f %.1fx%.1f",
            rect.origin.x,
            rect.origin.y,
            rect.width,
            rect.height
        )
    }

    private var hasEnteredRoomForDiagnostics: Bool { peer?.inputReady == true }
    private var isRemoteViewStartedForDiagnostics: Bool { state == .viewing }
    private var isEnterRoomInFlightForDiagnostics: Bool { state == .connecting }

    private static func traceTag(for sessionID: String) -> String {
        guard !sessionID.isEmpty else { return "none" }
        return DiagnosticLogPrivacy.stableTag(sessionID, prefix: "s")
    }

    private static func peerTag(for userID: String) -> String {
        guard !userID.isEmpty else { return "none" }
        return DiagnosticLogPrivacy.stableTag(userID, prefix: "u")
    }

    private static func roomTag(for roomID: String) -> String {
        guard !roomID.isEmpty else { return "none" }
        return DiagnosticLogPrivacy.stableTag(roomID, prefix: "r")
    }

    private static func newIdentifier() -> String {
        UUID().uuidString.replacingOccurrences(of: "-", with: "").lowercased()
    }
}
