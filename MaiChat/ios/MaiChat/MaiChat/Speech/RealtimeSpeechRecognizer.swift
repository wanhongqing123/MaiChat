// 文件作用：为两个输入入口选择语音识别服务，并统一管理一轮识别的生命周期。
import AVFoundation
import Combine
import Foundation

enum SpeechRecognitionProvider: String, CaseIterable {
    case tencent
    case aliyun

    static let defaultsKey = "maichat.speech.provider"

    var title: String {
        switch self {
        case .tencent: return "腾讯云"
        case .aliyun: return "阿里云"
        }
    }

    static func selected(defaults: UserDefaults = .standard) -> Self {
        defaults.string(forKey: defaultsKey).flatMap(Self.init(rawValue:)) ?? .tencent
    }
}

/// 每次长按固定服务商，设置变更从下一次识别开始生效。
@MainActor
final class RealtimeSpeechRecognizer: ObservableObject {
    @MainActor private enum Session {
        case tencent(TencentRealtimeSpeechRecognizer)
        case aliyun(AliyunRealtimeSpeechRecognizer)
        #if DEBUG && targetEnvironment(simulator)
        case localStudio
        #endif

        var isRecognizing: Bool {
            switch self {
            case .tencent(let recognizer): return recognizer.isRecognizing
            case .aliyun(let recognizer): return recognizer.isRecognizing
            #if DEBUG && targetEnvironment(simulator)
            case .localStudio: return true
            #endif
            }
        }

        func stop() async throws -> String {
            switch self {
            case .tencent(let recognizer): return try await recognizer.stop()
            case .aliyun(let recognizer): return try await recognizer.stop()
            #if DEBUG && targetEnvironment(simulator)
            case .localStudio: return "工作站转写样本"
            #endif
            }
        }

        func cancel() {
            switch self {
            case .tencent(let recognizer): recognizer.cancel()
            case .aliyun(let recognizer): recognizer.cancel()
            #if DEBUG && targetEnvironment(simulator)
            case .localStudio: break
            #endif
            }
        }
    }

    @Published private(set) var isRecognizing = false
    var onLiveTextUpdate: (@MainActor (String, UInt64) -> Void)?
    var onFailure: (@MainActor (Error, UInt64) -> Void)?

    private var session: Session?
    private var sequence: UInt64 = 0
    private var recordingError: Error?

    // The release gesture is the consent boundary. No file audio reaches a
    // provider while holding, cancelling or sending the original voice message.
    func transcribeRecording(_ url: URL,
                             sentenceCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
                             tencentCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
                             aliyunCredentialProvider: @MainActor () async throws -> MaiChatAliyunASRCredential
    ) async throws -> String {
        let provider = SpeechRecognitionProvider.selected()
        let generation = sequence
        let pcm = try await RemoteIMBackgroundWork.file {
            // VoiceRecordingFormat writes 16 kHz mono AAC. Give the SDKs
            // decoded PCM, never the M4A container or a second microphone.
            let file = try AVAudioFile(forReading: url, commonFormat: .pcmFormatInt16, interleaved: true)
            let format = file.processingFormat
            guard format.sampleRate == 16_000, format.channelCount == 1,
                  file.length > 0, file.length <= 16_000 * 1201,
                  let buffer = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(file.length))
            else { throw SpeechRecognitionError.service("录音为空、过长或格式不支持") }
            try file.read(into: buffer)
            guard buffer.frameLength > 0, let samples = buffer.int16ChannelData?[0]
            else { throw SpeechRecognitionError.service("未能读取录音") }
            return Data(bytes: samples, count: Int(buffer.frameLength) * 2)
        }
        try Task.checkCancellation()
        guard generation == sequence else { throw CancellationError() }

        #if DEBUG && targetEnvironment(simulator)
        if VoiceHoldFixture.enabled {
            if ProcessInfo.processInfo.arguments.contains("--sentence-request-ui-test") {
                return try await VoiceHoldFixture.batch(pcm, provider: provider)
            }
            if provider == .tencent {
                return try await VoiceHoldFixture.recognize(MCRecordedSpeechSource(pcm: pcm), provider: provider)
            }
            return try await transcribeStream(pcm, provider: provider,
                tencentCredentialProvider: tencentCredentialProvider, aliyunCredentialProvider: aliyunCredentialProvider)
        }
        #endif
        return try await transcribePCM(pcm, provider: provider,
            sentenceCredentialProvider: sentenceCredentialProvider,
            tencentCredentialProvider: tencentCredentialProvider,
            aliyunCredentialProvider: aliyunCredentialProvider)
    }

    // A released hold with no remote reader is already a complete recording.
    // Reuse the recorded-speech route without opening a second microphone.
    func transcribePCM(_ pcm: Data, provider: SpeechRecognitionProvider,
                       sentenceCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
                       tencentCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
                       aliyunCredentialProvider: @MainActor () async throws -> MaiChatAliyunASRCredential
    ) async throws -> String {
        try Task.checkCancellation()
        let generation = sequence
        let destination: RecordedSpeechRequest.Provider
        switch provider {
        case .aliyun:
            destination = .aliyun(try await aliyunCredentialProvider())
        case .tencent:
            // Only request sentence-scoped STS when the account service offers it.
            // Preserve existing realtime support on older deployments.
            let existing = try await tencentCredentialProvider()
            try Task.checkCancellation()
            guard generation == sequence else { throw CancellationError() }
            guard existing.sentenceEnabled == true else {
                return try await transcribeStream(pcm, provider: provider,
                    tencentCredentialProvider: { existing }, aliyunCredentialProvider: aliyunCredentialProvider)
            }
            destination = .tencent(try await sentenceCredentialProvider())
        }
        try Task.checkCancellation()
        guard generation == sequence else { throw CancellationError() }
        let result = try await RecordedSpeechRequest.recognize(pcm, provider: destination)
        guard generation == sequence, !Task.isCancelled else { throw CancellationError() }
        return result
    }

    private func transcribeStream(_ pcm: Data, provider: SpeechRecognitionProvider,
                                  tencentCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
                                  aliyunCredentialProvider: @MainActor () async throws -> MaiChatAliyunASRCredential
    ) async throws -> String {
        let source = MCRecordedSpeechSource(pcm: pcm)
        try await start(diagnosticFields: ["mode": "recorded"], provider: provider, recording: source,
                        tencentCredentialProvider: tencentCredentialProvider,
                        aliyunCredentialProvider: aliyunCredentialProvider)
        return try await finishStream(source)
    }

    func finishStream(_ source: MCRecordedSpeechSource) async throws -> String {
        let current = sequence
        defer {
            source.stop()
            if current == sequence { cancel() }
        }
        // Both native SDKs pull frames on their own worker. Wait for actual
        // consumption before requesting the provider's final result.
        let deadline = ContinuousClock.now.advanced(by: .seconds(30 + source.durationSeconds * 2))
        while !source.exhausted {
            try Task.checkCancellation()
            guard current == sequence else { throw CancellationError() }
            if let error = recordingError { throw error }
            guard isRecognizing, ContinuousClock.now < deadline else {
                throw SpeechRecognitionError.service("语音转文字未完成，请重试")
            }
            try await Task.sleep(for: .milliseconds(50))
        }
        // The last read may still be returning to the native sender.
        try await Task.sleep(for: .milliseconds(150))
        guard current == sequence else { throw CancellationError() }
        if let error = recordingError { throw error }
        return try await stop()
    }

    func start(
        diagnosticFields: [String: String],
        provider: SpeechRecognitionProvider = .selected(),
        recording: MCRecordedSpeechSource? = nil,
        tencentCredentialProvider: @MainActor () async throws -> MaiChatASRCredential,
        aliyunCredentialProvider: @MainActor () async throws -> MaiChatAliyunASRCredential
    ) async throws {
        cancel()
        let current = sequence
        let onText: @MainActor (String, UInt64) -> Void = { [weak self] text, _ in
            guard let self, self.sequence == current else { return }
            self.onLiveTextUpdate?(text, current)
        }
        let onError: @MainActor (Error, UInt64) -> Void = { [weak self] error, _ in
            guard let self, self.sequence == current else { return }
            self.isRecognizing = false
            if recording != nil { self.recordingError = error }
            else { self.onFailure?(error, current) }
        }

        #if DEBUG && targetEnvironment(simulator)
        // Exercise the shared live gesture in the isolated Studio navigation
        // fixture, without microphone access or a billable transcript.
        if StudioContactUITest.enabled, recording == nil {
            session = .localStudio
            isRecognizing = true
            onText("工作站转写样本", current)
            return
        }
        #endif
        do {
            switch provider {
            case .tencent:
                let recognizer = TencentRealtimeSpeechRecognizer()
                recognizer.onLiveTextUpdate = onText
                recognizer.onFailure = onError
                session = .tencent(recognizer)
                try await recognizer.start(diagnosticFields: diagnosticFields, recording: recording,
                                           credentialProvider: tencentCredentialProvider)
            case .aliyun:
                let recognizer = AliyunRealtimeSpeechRecognizer()
                recognizer.onLiveTextUpdate = onText
                recognizer.onFailure = onError
                session = .aliyun(recognizer)
                try await recognizer.start(diagnosticFields: diagnosticFields, recording: recording,
                                           credentialProvider: aliyunCredentialProvider)
            }
            // 凭据领取或系统授权期间可能已取消或开始新一轮，旧结果不能覆盖新状态。
            guard sequence == current, !Task.isCancelled else { throw CancellationError() }
            isRecognizing = session?.isRecognizing ?? false
        } catch {
            if sequence == current {
                session?.cancel()
                session = nil
                isRecognizing = false
            }
            throw error
        }
    }

    func stop() async throws -> String {
        guard let session, isRecognizing else {
            throw SpeechRecognitionError.service("实时语音识别尚未启动")
        }
        let current = sequence
        defer {
            if sequence == current {
                // 停止后迟到的 SDK 回调不能影响已结束的输入手势。
                sequence &+= 1
                self.session = nil
                isRecognizing = false
            }
        }
        let text = try await session.stop()
        // 异步完成可能晚于账号切换或下一轮录音，不允许提交旧结果。
        guard sequence == current, !Task.isCancelled else { throw CancellationError() }
        return text
    }

    func cancel() {
        sequence &+= 1
        recordingError = nil
        session?.cancel()
        session = nil
        isRecognizing = false
    }
}
