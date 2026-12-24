// 文件作用：输入栏手动拍照、长按录像与确认预览。独立的 Agent 定时取景只采样照片。
import AVFoundation
import AVKit
import CoreImage
import ImageIO
import SwiftUI
import UniformTypeIdentifiers

/// 同一串行队列处理摄像头帧、采样和写入；停止等待队列排空后才封存批次。
private final class AIMobileCameraStream: NSObject, AVCaptureVideoDataOutputSampleBufferDelegate,
    @unchecked Sendable {
    let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "maichat.ios.agent-camera", qos: .userInitiated)
    private let renderer = CIContext()
    private let context: AIMobileScreenArchiveContext
    private let changed: @Sendable (AIMobileScreenArchiveBatch) -> Void
    private let failed: @Sendable (String) -> Void
    private var latest: CVPixelBuffer?
    private var timer: DispatchSourceTimer?
    private var startedAt = 0.0
    private var ended = false
    private var observers: [NSObjectProtocol] = []
    private var output: AVCaptureVideoDataOutput?
    #if DEBUG && targetEnvironment(simulator)
    private let synthetic = ProcessInfo.processInfo.arguments.contains("--agent-camera-ui-test")
    #endif

    init(context: AIMobileScreenArchiveContext,
         changed: @escaping @Sendable (AIMobileScreenArchiveBatch) -> Void,
         failed: @escaping @Sendable (String) -> Void) {
        self.context = context
        self.changed = changed
        self.failed = failed
    }

    func start() async throws {
        try await withCheckedThrowingContinuation { (continuation: CheckedContinuation<Void, Error>) in
            queue.async { [self] in
                do {
                    guard !ended else { throw CancellationError() }
                    #if DEBUG && targetEnvironment(simulator)
                    if synthetic {
                        startedAt = ProcessInfo.processInfo.systemUptime
                        startTimer()
                        continuation.resume()
                        return
                    }
                    #endif
                    guard let camera = AVCaptureDevice.default(.builtInWideAngleCamera,
                                                               for: .video, position: .back)
                            ?? AVCaptureDevice.default(for: .video) else {
                        throw AIMobileLocalMediaRequestError.unavailable
                    }
                    let input = try AVCaptureDeviceInput(device: camera)
                    let output = AVCaptureVideoDataOutput()
                    output.alwaysDiscardsLateVideoFrames = true
                    output.videoSettings = [kCVPixelBufferPixelFormatTypeKey as String:
                        kCVPixelFormatType_32BGRA]
                    output.setSampleBufferDelegate(self, queue: queue)
                    session.beginConfiguration()
                    guard session.canAddInput(input), session.canAddOutput(output) else {
                        session.commitConfiguration()
                        throw AIMobileLocalMediaRequestError.unavailable
                    }
                    session.addInput(input)
                    session.addOutput(output)
                    self.output = output
                    session.sessionPreset = .high
                    // 保存帧和竖屏预览使用同一方向，避免相机画面进入附件后旋转。
                    if let connection = output.connection(with: .video),
                       connection.isVideoOrientationSupported { connection.videoOrientation = .portrait }
                    session.commitConfiguration()
                    let center = NotificationCenter.default
                    for name in [AVCaptureSession.wasInterruptedNotification,
                                 AVCaptureSession.runtimeErrorNotification] {
                        observers.append(center.addObserver(forName: name, object: session, queue: nil) {
                            [weak self] _ in self?.reportInterruption()
                        })
                    }
                    session.startRunning()
                    guard session.isRunning else { throw AIMobileLocalMediaRequestError.unavailable }
                    startedAt = ProcessInfo.processInfo.systemUptime
                    startTimer()
                    continuation.resume()
                } catch { continuation.resume(throwing: error) }
            }
        }
    }

    private func startTimer() {
        let source = DispatchSource.makeTimerSource(queue: queue)
        timer = source
        source.setEventHandler { [weak self] in self?.sample() }
        source.schedule(deadline: .now() + .seconds(2), leeway: .milliseconds(10))
        source.resume()
    }

    func captureOutput(_ output: AVCaptureOutput, didOutput sampleBuffer: CMSampleBuffer,
                       from connection: AVCaptureConnection) {
        guard !ended else { return }
        latest = CMSampleBufferGetImageBuffer(sampleBuffer)
    }

    private func sample() {
        guard !ended, timer != nil else { return }
        var nextDeadline = DispatchTime.now() + .milliseconds(2002)
        defer { timer?.schedule(deadline: nextDeadline, leeway: .milliseconds(5)) }
        #if DEBUG && targetEnvironment(simulator)
        if synthetic { latest = syntheticFrame() }
        #endif
        guard let latest else { return }
        // 以实际取得画面的时刻为基准，确保写入核心的 elapsed 也至少相隔两秒；
        // 单次 timer 和串行队列避免慢设备堆积旧画面。
        nextDeadline = DispatchTime.now() + .milliseconds(2002)
        let now = ProcessInfo.processInfo.systemUptime
        let capturedAt = Int64(Date().timeIntervalSince1970 * 1_000)
        let image = CIImage(cvPixelBuffer: latest)
        guard let bitmap = renderer.createCGImage(image, from: image.extent) else {
            terminate("相机图片处理失败"); return
        }
        let data = NSMutableData()
        guard let destination = CGImageDestinationCreateWithData(data, UTType.png.identifier as CFString, 1, nil)
        else { terminate("相机图片处理失败"); return }
        CGImageDestinationAddImage(destination, bitmap, nil)
        guard CGImageDestinationFinalize(destination), data.length > 0, data.length <= 20_000_000 else {
            terminate("相机图片保存失败"); return
        }
        let elapsed = Int64((now - startedAt) * 1_000)
        for attempt in 0..<201 {
            do {
                let (batch, limit, _) = try AIMobileScreenFrameArchive.shared.appendPNG(
                    data as Data, context: context, width: bitmap.width, height: bitmap.height,
                    capturedAtMS: capturedAt, elapsedMS: elapsed)
                changed(batch)
                if limit { terminate("已达到图片保存上限，已保留之前拍摄的图片") }
                return
            } catch let error as AIMobileScreenArchiveError where error.code == "rate_limited" {
                // 核心还按落盘时间限速；编码耗时变化时短暂重试同一帧，不积压新帧。
                if attempt == 200 { terminate("相机图片保存超时，已保留之前拍摄的图片"); return }
                Thread.sleep(forTimeInterval: 0.01)
            } catch { terminate(error.localizedDescription); return }
        }
    }

    private func terminate(_ message: String) {
        // 错误通知主线程前先停 timer，避免队列抢先再取一张。
        timer?.cancel()
        timer = nil
        failed(message)
    }

    #if DEBUG && targetEnvironment(simulator)
    /// 测试帧只在模拟器明确启用时生成，仍走正式采样、封存和选图流程。
    private func syntheticFrame() -> CVPixelBuffer? {
        var buffer: CVPixelBuffer?
        let attributes = [kCVPixelBufferCGImageCompatibilityKey: true,
                          kCVPixelBufferCGBitmapContextCompatibilityKey: true] as CFDictionary
        guard CVPixelBufferCreate(nil, 320, 480, kCVPixelFormatType_32BGRA,
                                  attributes, &buffer) == kCVReturnSuccess,
              let buffer else { return nil }
        CVPixelBufferLockBaseAddress(buffer, [])
        defer { CVPixelBufferUnlockBaseAddress(buffer, []) }
        guard let pixels = CVPixelBufferGetBaseAddress(buffer),
              let graphics = CGContext(data: pixels, width: 320, height: 480,
                bitsPerComponent: 8, bytesPerRow: CVPixelBufferGetBytesPerRow(buffer),
                space: CGColorSpaceCreateDeviceRGB(),
                bitmapInfo: CGBitmapInfo.byteOrder32Little.rawValue |
                    CGImageAlphaInfo.premultipliedFirst.rawValue) else { return nil }
        graphics.setFillColor(CGColor(red: 0.15, green: 0.55, blue: 0.85, alpha: 1))
        graphics.fill(CGRect(x: 0, y: 0, width: 320, height: 480))
        graphics.setFillColor(CGColor(red: 1, green: 1, blue: 1, alpha: 1))
        graphics.fill(CGRect(x: 50, y: 150, width: 220, height: 180))
        return buffer
    }
    #endif

    private func reportInterruption() {
        queue.async { [weak self] in
            guard let self, !self.ended else { return }
            self.terminate("相机已中断，已保留之前拍摄的图片")
        }
    }

    func setOrientation(_ orientation: AVCaptureVideoOrientation) {
        queue.async { [weak self] in
            guard let self, !self.ended, let connection = self.output?.connection(with: .video),
                  connection.isVideoOrientationSupported else { return }
            connection.videoOrientation = orientation
        }
    }

    func stop(reason: String) async throws -> AIMobileScreenArchiveBatch {
        try await withCheckedThrowingContinuation { continuation in
            queue.async { [self] in
                guard !ended else {
                    continuation.resume(throwing: CancellationError()); return
                }
                ended = true
                timer?.cancel(); timer = nil; latest = nil
                for observer in observers { NotificationCenter.default.removeObserver(observer) }
                observers.removeAll()
                if session.isRunning { session.stopRunning() }
                do { continuation.resume(returning: try AIMobileScreenFrameArchive.shared.finishBlocking(
                    context: context, reason: reason)) }
                catch { continuation.resume(throwing: error) }
            }
        }
    }
}

/// 只持有当前会话，所有回调都验证代次，避免旧相机写入新会话或更新新界面。
@MainActor
final class AIMobileCameraCapture: ObservableObject {
    static let shared = AIMobileCameraCapture()
    @Published private(set) var count = 0
    @Published private(set) var isRunning = false
    @Published private(set) var error = ""
    private(set) var archiveContext: AIMobileScreenArchiveContext?
    private var stream: AIMobileCameraStream?
    private var stoppingTask: Task<AIMobileScreenArchiveBatch, Error>?
    private var generation = UUID()
    var previewSession: AVCaptureSession? { stream?.session }

    func setOrientation(_ orientation: AVCaptureVideoOrientation) {
        stream?.setOrientation(orientation)
    }

    func start(context: AIMobileScreenArchiveContext) async throws {
        guard stream == nil, archiveContext == nil else { throw AIMobileLocalMediaRequestError.unavailable }
        stoppingTask = nil
        let id = UUID(); generation = id; count = 0; error = ""
        archiveContext = context
        let created = AIMobileCameraStream(context: context, changed: { [weak self] batch in
            Task { @MainActor in
                guard let self, self.generation == id else { return }
                self.count = batch.frameCount
            }
        }, failed: { [weak self] message in
            Task { @MainActor in
                guard let self, self.generation == id else { return }
                self.error = message
            }
        })
        stream = created
        do {
            try await created.start()
            guard generation == id, !Task.isCancelled else { throw CancellationError() }
            isRunning = true
        } catch {
            // 调用方统一收尾；若用户同时关闭，两个调用者等待同一封存任务。
            throw error
        }
    }

    func stop(reason: String) async throws -> AIMobileScreenArchiveBatch? {
        if let stoppingTask { return try await stoppingTask.value }
        let id = UUID(); generation = id; isRunning = false
        guard let current = stream else { return nil }
        stream = nil
        let task = Task { try await current.stop(reason: reason) }
        stoppingTask = task
        defer { if generation == id { archiveContext = nil } }
        return try await task.value
    }
}

struct AIMobileAgentCameraPreview: UIViewRepresentable {
    let session: AVCaptureSession
    let orientationChanged: (AVCaptureVideoOrientation) -> Void
    func makeUIView(context: Context) -> CameraPreviewView {
        let view = CameraPreviewView()
        view.orientationChanged = orientationChanged
        view.layerView.videoGravity = .resizeAspectFill
        view.layerView.session = session
        return view
    }
    func updateUIView(_ view: CameraPreviewView, context: Context) {
        view.layerView.session = session
        view.orientationChanged = orientationChanged
        view.updateOrientation()
    }

    final class CameraPreviewView: UIView {
        override class var layerClass: AnyClass { AVCaptureVideoPreviewLayer.self }
        var layerView: AVCaptureVideoPreviewLayer { layer as! AVCaptureVideoPreviewLayer }
        var orientationChanged: ((AVCaptureVideoOrientation) -> Void)?
        override func layoutSubviews() {
            super.layoutSubviews()
            updateOrientation()
        }
        func updateOrientation() {
            let orientation: AVCaptureVideoOrientation
            switch window?.windowScene?.interfaceOrientation {
            case .landscapeLeft: orientation = .landscapeLeft
            case .landscapeRight: orientation = .landscapeRight
            case .portraitUpsideDown: orientation = .portraitUpsideDown
            default: orientation = .portrait
            }
            if let connection = layerView.connection, connection.isVideoOrientationSupported {
                connection.videoOrientation = orientation
            }
            orientationChanged?(orientation)
        }
    }
}

/// 拍照工具沿用只返回照片的系统快门。输入栏手动拍摄使用下面的 ComposerCamera。
/// 此入口不创建 AIMobileCameraStream，也不启动任何定时采样。
struct AIMobileManualCameraPicker: View {
    let onCapture: (UIImage) -> Void
    let onCancel: () -> Void

    var body: some View {
        #if DEBUG && targetEnvironment(simulator)
        if AICameraUITestSupport.isManualRequested {
            AIManualCameraUITestPreview(onCapture: onCapture, onCancel: onCancel)
        } else {
            RemoteIMCameraPicker(onCapture: onCapture, onCancel: onCancel)
        }
        #else
        RemoteIMCameraPicker(onCapture: onCapture, onCancel: onCancel)
        #endif
    }
}

// Manual capture is shared by chat and the creator. Tool-requested photos
// keep their photo-only picker and never start an audio/video recording.
final class ComposerMovie: Sendable {
    let url: URL
    init(extension suffix: String = "mov") {
        url = FileManager.default.temporaryDirectory.appendingPathComponent("capture-\(UUID().uuidString).\(suffix)")
    }
    // A retake, cancellation or late delegate callback releases the staging file.
    // Each recipient copies an accepted movie into its own existing media store.
    deinit { try? FileManager.default.removeItem(at: url) }
}

private final class ComposerCaptureDevice: NSObject, AVCapturePhotoCaptureDelegate,
    AVCaptureFileOutputRecordingDelegate, @unchecked Sendable {
    enum Event: Sendable { case live, photo(Data), movie(ComposerMovie), retry(String), failed(String) }
    let session = AVCaptureSession()
    private let queue = DispatchQueue(label: "maichat.composer.capture", qos: .userInitiated)
    private let photos = AVCapturePhotoOutput()
    private let movies = AVCaptureMovieFileOutput()
    private var camera: AVCaptureDeviceInput?
    private var microphone: AVCaptureDeviceInput?
    private var movie: ComposerMovie?
    private var stopRequested = false
    private var closed = false
    private var handler: (@MainActor @Sendable (Event) -> Void)?
    private var observers: [NSObjectProtocol] = []
    static var simulated: Bool {
        #if DEBUG && targetEnvironment(simulator)
        let args = ProcessInfo.processInfo.arguments
        return args.contains("--ai-ui-test") && args.contains("--composer-camera-test")
        #else
        return false
        #endif
    }

    private func emit(_ event: Event) {
        if let handler { DispatchQueue.main.async { handler(event) } }
    }

    func open(handler: @escaping @MainActor @Sendable (Event) -> Void) {
        queue.async { [self] in
            guard !closed else { return }
            self.handler = handler
            if Self.simulated { emit(.live); return }
            for name in [AVCaptureSession.wasInterruptedNotification, AVCaptureSession.runtimeErrorNotification] {
                observers.append(NotificationCenter.default.addObserver(forName: name, object: session, queue: nil) {
                    [weak self] _ in self?.interrupt()
                })
            }
            do {
                try configure(.back)
                session.startRunning()
                emit(session.isRunning ? .live : .failed("无法启动相机，请关闭后重试"))
            } catch { emit(.failed("无法打开相机，请关闭后重试")) }
        }
    }

    private func configure(_ position: AVCaptureDevice.Position) throws {
        guard let device = AVCaptureDevice.default(.builtInWideAngleCamera, for: .video, position: position)
                ?? (camera == nil ? AVCaptureDevice.default(for: .video) : nil) else {
            throw AIMobileLocalMediaRequestError.unavailable
        }
        let input = try AVCaptureDeviceInput(device: device)
        session.beginConfiguration()
        defer { session.commitConfiguration() }
        if let camera { session.removeInput(camera) }
        guard session.canAddInput(input) else {
            if let camera, session.canAddInput(camera) { session.addInput(camera) }
            throw AIMobileLocalMediaRequestError.unavailable
        }
        session.addInput(input)
        camera = input
        if session.canSetSessionPreset(.hd1280x720) { session.sessionPreset = .hd1280x720 }
        if session.outputs.isEmpty {
            guard session.canAddOutput(photos) else { throw AIMobileLocalMediaRequestError.unavailable }
            session.addOutput(photos)
            guard session.canAddOutput(movies) else { throw AIMobileLocalMediaRequestError.unavailable }
            session.addOutput(movies)
        }
    }

    func flip() {
        queue.async { [self] in
            guard !closed, movie == nil else { return }
            if !Self.simulated { try? configure(camera?.device.position == .front ? .back : .front) }
            emit(.live)
        }
    }

    func snap(_ orientation: AVCaptureVideoOrientation) {
        queue.async { [self] in
            guard !closed else { return }
            #if DEBUG && targetEnvironment(simulator)
            if Self.simulated {
                let picture = UIGraphicsImageRenderer(size: CGSize(width: 300, height: 400)).jpegData(withCompressionQuality: 0.9) {
                    UIColor.systemTeal.setFill(); $0.fill(CGRect(x: 0, y: 0, width: 300, height: 400))
                }
                emit(.photo(picture)); return
            }
            #endif
            guard let connection = photos.connection(with: .video), connection.isActive else {
                emit(.failed("相机暂不可用")); return
            }
            if connection.isVideoOrientationSupported { connection.videoOrientation = orientation }
            photos.capturePhoto(with: AVCapturePhotoSettings(), delegate: self)
        }
    }

    func photoOutput(_ output: AVCapturePhotoOutput, didFinishProcessingPhoto photo: AVCapturePhoto,
                     error: Error?) {
        let data = error == nil ? photo.fileDataRepresentation() : nil
        queue.async { [self] in
            guard !closed else { return }
            guard let data else { emit(.failed("照片拍摄失败")); return }
            session.stopRunning()
            emit(.photo(data))
        }
    }

    func record(_ orientation: AVCaptureVideoOrientation) {
        queue.async { [self] in
            guard !closed, movie == nil else { return }
            stopRequested = false
            #if DEBUG && targetEnvironment(simulator)
            if Self.simulated { movie = ComposerMovie(extension: "mp4"); return }
            #endif
            guard let mic = AVCaptureDevice.default(for: .audio),
                  let input = try? AVCaptureDeviceInput(device: mic), session.canAddInput(input) else {
                emit(.retry("麦克风不可用，请检查权限后重试")); return
            }
            session.addInput(input)
            microphone = input
            guard let connection = movies.connection(with: .video), connection.isActive,
                  movies.connection(with: .audio) != nil else {
                removeMicrophone()
                emit(.retry("无法开始录像，请重试")); return
            }
            if connection.isVideoOrientationSupported { connection.videoOrientation = orientation }
            if movies.availableVideoCodecTypes.contains(.h264) {
                movies.setOutputSettings([AVVideoCodecKey: AVVideoCodecType.h264], for: connection)
            }
            let file = ComposerMovie()
            movie = file
            movies.startRecording(to: file.url, recordingDelegate: self)
        }
    }

    private func removeMicrophone() {
        if let microphone { session.removeInput(microphone); self.microphone = nil }
    }

    func stopRecording() {
        queue.async { [self] in
            guard !closed, let file = movie else { return }
            stopRequested = true
            #if DEBUG && targetEnvironment(simulator)
            if Self.simulated {
                movie = nil
                guard let sample = Bundle.main.url(forResource: "ffplay-seek-sample", withExtension: "mp4"),
                      (try? FileManager.default.copyItem(at: sample, to: file.url)) != nil else {
                    emit(.failed("测试视频不可用")); return
                }
                emit(.movie(file)); return
            }
            #endif
            if movies.isRecording { movies.stopRecording() }
        }
    }

    // Touch-up may precede the first encoded frame. Never lose that stop.
    func fileOutput(_ output: AVCaptureFileOutput, didStartRecordingTo fileURL: URL,
                    from connections: [AVCaptureConnection]) {
        queue.async { [self] in
            if (closed || stopRequested) && movies.isRecording { movies.stopRecording() }
        }
    }

    func fileOutput(_ output: AVCaptureFileOutput, didFinishRecordingTo fileURL: URL,
                    from connections: [AVCaptureConnection], error: Error?) {
        let success = error == nil || (error as NSError?)?.userInfo[AVErrorRecordingSuccessfullyFinishedKey] as? Bool == true
        queue.async { [self] in
            guard let file = movie, file.url == fileURL else { return }
            movie = nil
            removeMicrophone()
            guard !closed else { return }
            let bytes = try? file.url.resourceValues(forKeys: [.fileSizeKey]).fileSize
            guard success, (bytes ?? 0) > 0 else {
                emit(.retry("录像失败或时间过短，请重拍")); return
            }
            session.stopRunning()
            emit(.movie(file))
        }
    }

    func resume() {
        queue.async { [self] in
            guard !closed, movie == nil else { return }
            if !Self.simulated && !session.isRunning { session.startRunning() }
            emit(.live)
        }
    }

    private func interrupt() {
        queue.async { [self] in
            guard !closed else { return }
            if movies.isRecording { movies.stopRecording() }
            emit(.failed("拍摄被中断，请关闭后重试"))
        }
    }

    func close() {
        queue.async { [self] in
            guard !closed else { return }
            closed = true
            handler = nil
            observers.forEach { NotificationCenter.default.removeObserver($0) }
            observers.removeAll()
            if movies.isRecording { movies.stopRecording() }
            if session.isRunning { session.stopRunning() }
            removeMicrophone()
            movie = nil
        }
    }
}

@MainActor
private final class ComposerCameraState: ObservableObject {
    enum Phase { case preparing, live, recording, finishing, review, failed, closed }
    enum Media { case photo(UIImage), video(ComposerMovie, AVPlayer) }
    @Published private(set) var phase = Phase.preparing
    @Published private(set) var media: Media?
    @Published var hint = ""
    let device = ComposerCaptureDevice()
    var orientation = AVCaptureVideoOrientation.portrait
    private(set) var began = Date()

    func start() {
        device.open { [weak self] event in
            guard let self, self.phase != .closed, self.phase != .failed else { return }
            switch event {
            case .live: self.phase = .live
            case .photo(let bytes):
                guard let image = UIImage(data: bytes) else { self.fail("照片读取失败"); return }
                self.media = .photo(image)
                self.phase = .review
            case .movie(let file):
                let player = AVPlayer(url: file.url)
                self.media = .video(file, player)
                self.phase = .review
                player.play()
            case .retry(let message):
                self.hint = message
                self.phase = .live
            case .failed(let message): self.fail(message)
            }
        }
    }
    func fail(_ message: String) {
        phase = .failed
        hint = message
        device.close()
    }
    func snap() {
        guard phase == .live else { return }
        phase = .finishing
        device.snap(orientation)
    }
    func flip() {
        guard phase == .live else { return }
        phase = .preparing
        device.flip()
    }
    func begin() {
        guard phase == .live else { return }
        if !ComposerCaptureDevice.simulated {
            switch AVCaptureDevice.authorizationStatus(for: .audio) {
            case .notDetermined:
                // The system sheet consumes this touch. A subsequent explicit
                // hold is required so granting access cannot start a recording.
                AVCaptureDevice.requestAccess(for: .audio) { [weak self] allowed in
                    Task { @MainActor in self?.hint = allowed ? "麦克风已开启，请重新长按录像" : "请在设置中允许麦克风权限后录像" }
                }
                return
            case .authorized: break
            default: hint = "请在设置中允许麦克风权限后录像"; return
            }
        }
        hint = ""
        began = Date()
        phase = .recording
        device.record(orientation)
    }
    func end() {
        guard phase == .recording else { return }
        phase = .finishing
        device.stopRecording()
    }
    func retake() {
        guard phase == .review else { return }
        pause()
        media = nil
        hint = ""
        phase = .preparing
        device.resume()
    }
    func pause() {
        if case .video(_, let player) = media { player.pause() }
    }
    func close() {
        guard phase != .closed else { return }
        phase = .closed
        pause()
        // Keep the last frame visible through the dismissal animation.
        device.close()
    }
}

// Keep the same touch target mounted when the shutter turns red. Gesture
// cancellation can stop a recording, but must never dispatch a tap as well.
private struct ComposerShutter: UIViewRepresentable {
    let state: ComposerCameraState
    func makeUIView(context: Context) -> UIView {
        let view = UIView()
        let hold = UILongPressGestureRecognizer(target: context.coordinator, action: #selector(Handler.hold(_:)))
        hold.minimumPressDuration = 0.32
        hold.allowableMovement = 40
        let tap = UITapGestureRecognizer(target: context.coordinator, action: #selector(Handler.tap))
        tap.require(toFail: hold)
        view.addGestureRecognizer(hold)
        view.addGestureRecognizer(tap)
        view.isAccessibilityElement = true
        view.accessibilityIdentifier = "composer-shutter"
        view.accessibilityTraits = .button
        view.accessibilityLabel = "轻点拍照，长按录像"
        view.accessibilityCustomActions = [
            UIAccessibilityCustomAction(name: "拍照", target: context.coordinator, selector: #selector(Handler.photo)),
            UIAccessibilityCustomAction(name: "开始或停止录像", target: context.coordinator, selector: #selector(Handler.toggle))
        ]
        return view
    }
    func updateUIView(_ view: UIView, context: Context) {}
    func makeCoordinator() -> Handler { Handler(state) }
    @MainActor final class Handler: NSObject {
        let state: ComposerCameraState
        init(_ state: ComposerCameraState) { self.state = state }
        @objc func tap() { state.snap() }
        @objc func photo() -> Bool { state.snap(); return true }
        @objc func toggle() -> Bool {
            if state.phase == .recording { state.end() } else { state.begin() }
            return true
        }
        @objc func hold(_ gesture: UILongPressGestureRecognizer) {
            switch gesture.state {
            case .began: state.begin()
            case .ended, .cancelled, .failed: state.end()
            default: break
            }
        }
    }
}

struct ComposerCamera: View {
    let confirm: String
    let onPhoto: (UIImage) -> Void
    let onVideo: (ComposerMovie) -> Void
    let onCancel: () -> Void
    @StateObject private var state = ComposerCameraState()
    @Environment(\.scenePhase) private var scenePhase

    static var simulated: Bool { ComposerCaptureDevice.simulated }

    var body: some View {
        VStack(spacing: 0) {
            ZStack {
                switch state.media {
                case .photo(let image):
                    Image(uiImage: image).resizable().scaledToFit().accessibilityIdentifier("camera-photo-review")
                case .video(_, let player):
                    VideoPlayer(player: player).accessibilityIdentifier("camera-video-review")
                case nil:
                    if Self.simulated {
                        LinearGradient(colors: [.indigo, .teal], startPoint: .top, endPoint: .bottom)
                    } else {
                        AIMobileAgentCameraPreview(session: state.device.session) { state.orientation = $0 }
                    }
                }
                if state.phase == .preparing || state.phase == .finishing {
                    ProgressView().tint(.white)
                }
            }
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .clipped()
            controls.padding(.horizontal, 26).padding(.vertical, 12)
        }
        .foregroundStyle(.white)
        .background(Color.black.ignoresSafeArea())
        .preferredColorScheme(.dark)
        .interactiveDismissDisabled()
        .onAppear { state.start() }
        .onDisappear { state.close() }
        .onChange(of: scenePhase) { phase in
            if phase != .active { state.pause() }
            if phase == .background && state.phase != .review && state.phase != .closed { cancel() }
        }
    }

    private var controls: some View {
        VStack(spacing: 10) {
            if state.phase == .recording {
                TimelineView(.periodic(from: state.began, by: 1)) { tick in
                    let seconds = max(0, Int(tick.date.timeIntervalSince(state.began)))
                    Text(String(format: "●  %02d:%02d    松开结束", seconds / 60, seconds % 60))
                        .monospacedDigit().foregroundStyle(.red)
                        .accessibilityIdentifier("camera-recording")
                }
            } else if state.phase != .review {
                Text(state.hint.isEmpty ? "轻点拍照，长按录像" : state.hint)
                    .foregroundStyle(.white.opacity(0.85))
            }
            HStack {
                Button("取消", action: cancel).frame(minWidth: 56, minHeight: 48)
                    .accessibilityIdentifier("camera-cancel")
                Spacer()
                if state.phase == .review {
                    Button("重拍") { state.retake() }.frame(minHeight: 48)
                        .accessibilityIdentifier("camera-retake")
                    Spacer()
                    Button(confirm, action: accept)
                        .buttonStyle(.borderedProminent).tint(.blue)
                        .accessibilityIdentifier("camera-confirm")
                } else {
                    ZStack {
                        Circle().strokeBorder(.white, lineWidth: 4)
                        Circle().fill(state.phase == .recording ? Color.red : .white)
                            .padding(state.phase == .recording ? 14 : 7)
                        ComposerShutter(state: state)
                    }
                    .frame(width: 76, height: 76)
                    .opacity(state.phase == .live || state.phase == .recording ? 1 : 0.35)
                    Spacer()
                    Button { state.flip() } label: {
                        Image(systemName: "camera.rotate").font(.title2).frame(width: 56, height: 48)
                    }.disabled(state.phase != .live).accessibilityLabel("切换摄像头")
                }
            }.frame(height: 80)
        }.font(.body)
    }
    private func accept() {
        guard state.phase == .review, let media = state.media else { return }
        state.close()
        switch media {
        case .photo(let image): onPhoto(image)
        case .video(let file, _): onVideo(file)
        }
    }
    private func cancel() {
        guard state.phase != .closed else { return }
        state.close()
        onCancel()
    }
}
