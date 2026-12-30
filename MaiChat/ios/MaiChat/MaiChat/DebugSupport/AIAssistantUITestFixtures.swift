// 测试宿主与素材仅供 Debug 使用，正式页面不在本文件实现。
#if DEBUG
import AVFoundation
import CoreTransferable
import CryptoKit
import MaiChatCore
import MediaPlayer
import Photos
import PhotosUI
import QuickLook
import StoreKit
import SwiftUI
import UIKit
import UniformTypeIdentifiers

#if targetEnvironment(simulator)
enum AIImagePreviewUITestSupport {
    static var isRequested: Bool {
        ProcessInfo.processInfo.arguments.contains("--ai-ui-test") &&
            ProcessInfo.processInfo.environment["MAICHAT_IMAGE_PREVIEW_DELAY_TEST"] == "1"
    }

    // 只延迟显式要求的模拟器回归，放大冷全图解码窗口，不影响缩略图管线和普通 App。
    static func waitForFullImageIfRequested() async {
        guard isRequested else { return }
        try? await Task.sleep(for: .seconds(3))
    }
}

/// Explicit Simulator-only staging for real native Agent output. Inputs live
/// under a test UUID in this App's tmp directory; no user Session or photo is read.
enum AINativePhotoReplyUITestSupport {
    static var isRequested: Bool {
        let arguments = ProcessInfo.processInfo.arguments
        return arguments.contains("--ai-ui-test") &&
            arguments.contains("--ai-image-fullscreen-ui-test") &&
            arguments.contains("--ai-native-photo-reply-ui-test")
    }

    private struct Manifest: Decodable {
        let testID: UUID
        let sessionID: String
        let photoPath: String
        let snapshotSHA256: String
        let imageSHA256: String

        enum CodingKeys: String, CodingKey {
            case testID = "test_id", sessionID = "session_id", photoPath = "photo_path"
            case snapshotSHA256 = "snapshot_sha256", imageSHA256 = "image_sha256"
        }
    }

    @MainActor static func install(appState: RemoteIMAppState) -> Bool {
        guard isRequested,
              let rawID = ProcessInfo.processInfo.environment["MAICHAT_AI_TEST_ID"],
              let token = UUID(uuidString: rawID) else { return false }
        let home = URL(fileURLWithPath: NSHomeDirectory(), isDirectory: true)
            .resolvingSymlinksInPath().standardizedFileURL
        let directory = home.appendingPathComponent("tmp", isDirectory: true)
            .appendingPathComponent("maichat-native-photo-reply-" + token.uuidString, isDirectory: true)
        guard directory.resolvingSymlinksInPath().standardizedFileURL == directory else { return false }
        func read(_ name: String, maximum: Int) -> Data? {
            let url = directory.appendingPathComponent(name)
            guard url.resolvingSymlinksInPath().standardizedFileURL == url,
                  let values = try? url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey]),
                  values.isRegularFile == true, let size = values.fileSize,
                  size > 0, size <= maximum else { return nil }
            return try? Data(contentsOf: url)
        }
        func hash(_ data: Data) -> String {
            SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
        }
        guard let manifestData = read("manifest.json", maximum: 8_192),
              let manifest = try? JSONDecoder().decode(Manifest.self, from: manifestData),
              manifest.testID == token,
              let snapshot = read("snapshot.json", maximum: 2 * 1024 * 1024),
              let jpeg = read("source.jpg", maximum: 20 * 1024 * 1024),
              hash(snapshot) == manifest.snapshotSHA256, hash(jpeg) == manifest.imageSHA256,
              UIImage(data: jpeg) != nil,
              let response = try? JSONDecoder().decode(AIResponse.self, from: snapshot), response.ok,
              let messages = response.messages, !messages.isEmpty else { return false }
        let workspace = directory.appendingPathComponent("Workspace", isDirectory: true)
        do { try FileManager.default.createDirectory(at: workspace, withIntermediateDirectories: true) }
        catch { return false }
        func payload(_ part: AIPart) -> [String: Any]? {
            guard let data = part.output?.data(using: .utf8) else { return nil }
            return (try? JSONSerialization.jsonObject(with: data)) as? [String: Any]
        }
        let ordered = messages.sorted { $0.id < $1.id }
        guard let capture = ordered.first(where: { message in
            message.role == "assistant" && message.parts.contains {
                $0.kind == "tool" && $0.tool == "mobile_take_photo" && $0.state == "completed" &&
                    payload($0)?["path"] as? String == manifest.photoPath
            }
        }), let capturePart = capture.parts.first(where: { $0.tool == "mobile_take_photo" }),
              let target = AIAssistantPhotoArtifactPolicy.photoURL(
                tool: capturePart.tool, state: capturePart.state, output: capturePart.output,
                workspacePath: workspace.path),
              let current = ordered.last, current.role == "assistant", current.id != capture.id,
              current.parts.contains(where: { part in
                  guard part.kind == "tool", part.tool == "agent_send_media", part.state == "completed",
                        let receipt = payload(part) else { return false }
                  return receipt["delivery"] as? String == "current_ai_session" &&
                      receipt["path"] as? String == manifest.photoPath &&
                      receipt["type"] as? String == "image" && receipt["mime_type"] as? String == "image/jpeg"
              }) else { return false }
        do {
            try FileManager.default.createDirectory(at: target.deletingLastPathComponent(),
                                                    withIntermediateDirectories: true)
            try jpeg.write(to: target, options: .atomic)
        } catch { return false }
        let owner = "native-photo-reply-" + token.uuidString
        appState.masterUserID = owner
        appState.chatState = MasterChatState(ownerUserID: owner)
        appState.hasCompletedInitialLogin = true
        return AIAssistantModel.shared.installNativePhotoReplySnapshotForUITesting(
            snapshot, sessionID: manifest.sessionID, workspacePath: workspace.path)
    }
}

struct AIVideoCircleUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @ObservedObject private var circle = MaiVideoCircleModel.shared
    @State private var loginError = ""
    @State private var sampleURL: URL?

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    if !loginError.isEmpty { Text(loginError).foregroundStyle(.red) }
                    if let sample = sampleURL {
                        AIMessageRow(message: sampleMessage(sample, sourced: true),
                                     workspacePath: sample.deletingLastPathComponent().path,
                                     quote: {},
                                     canPublishVideo: circle.availability == .available &&
                                        circle.canPublishFromThisBuild)
                        AIMessageRow(message: sampleMessage(sample, sourced: false),
                                     workspacePath: sample.deletingLastPathComponent().path,
                                     quote: {},
                                     canPublishVideo: circle.availability == .available &&
                                        circle.canPublishFromThisBuild)
                    }
                }
                .padding(20)
            }
            .navigationTitle("创作中心")
            .toolbar {
                ToolbarItem(placement: .topBarTrailing) {
                    if circle.availability == .available {
                        Button("视频圈") { circle.presentation = .circle }
                            .accessibilityIdentifier("ai-video-circle-entry")
                    }
                }
            }
            .sheet(item: $circle.presentation) { presentation in
                switch presentation {
                case .circle:
                    MaiVideoCircleView { circle.presentation = nil }
                case let .publish(source):
                    MaiVideoCirclePublishView(source: source,
                                              close: { circle.presentation = nil },
                                              published: { circle.presentation = .circle })
                }
            }
            .task {
                let authPort = ProcessInfo.processInfo.environment[
                    "MAICHAT_LOCAL_UI_AUTH_PORT"] ?? "18190"
                guard let sourceEndpoint = URL(string: "http://127.0.0.1:\(authPort)/test/video-circle/source")
                else { loginError = "本机测试地址无效"; return }
                let localSample = FileManager.default.temporaryDirectory
                    .appendingPathComponent("video-circle-ui-sample.mp4")
                do {
                    let (data, response) = try await URLSession.shared.data(from: sourceEndpoint)
                    guard (response as? HTTPURLResponse)?.statusCode == 200,
                          !data.isEmpty else { throw URLError(.badServerResponse) }
                    try data.write(to: localSample, options: .atomic)
                    sampleURL = localSample
                }
                catch { loginError = "本机测试视频无法打开"; return }
                guard let account = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_PHONE"],
                      let password = ProcessInfo.processInfo.environment["MAICHAT_LOCAL_UI_PASSWORD"]
                else { loginError = "本机测试账号未提供"; return }
                do {
                    let session = try await MaiChatAuthClient.shared.loginWithPassword(
                        account: account, password: password, ageConfirmed: true)
                    appState.maiChatAccountID = session.user.id
                    appState.maiChatNickname = session.user.nickname ?? ""
                    await circle.probe()
                } catch { loginError = error.localizedDescription }
            }
        }
        .environmentObject(appState)
    }

    private func sampleMessage(_ sample: URL, sourced: Bool) -> AIMessage {
        var output: [String: Any] = [
            "delivery": "current_ai_session", "path": sample.lastPathComponent,
            "type": "video", "mime_type": "video/mp4", "caption": "本机测试视频"
        ]
        if sourced {
            output["source_task_id"] = "fixture-video-task"
            output["source_tool"] = "wan_video"
        }
        let json = (try? JSONSerialization.data(withJSONObject: output))
            .flatMap { String(data: $0, encoding: .utf8) } ?? "{}"
        let part = AIPart(id: sourced ? "circle-sourced" : "circle-legacy",
                          kind: "tool", text: nil, tool: "agent_send_media",
                          input: nil, output: json, error: nil, state: "completed",
                          path: nil, mimeType: nil)
        return AIMessage(id: part.id, role: "assistant", created: 1,
                         completed: 2, active: false, parts: [part])
    }
}

struct AIImageFullscreenUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    var body: some View {
        Group {
            if ProcessInfo.processInfo.environment["MAICHAT_IMAGE_ZOOM_ANCHOR_TEST"] == "1" ||
                AINativePhotoReplyUITestSupport.isRequested {
                RootView()
            } else {
                AIAssistantView()
            }
        }
            .environmentObject(appState)
            .onAppear {
                if AINativePhotoReplyUITestSupport.isRequested {
                    if !AINativePhotoReplyUITestSupport.install(appState: appState) {
                        AIAssistantModel.shared.showTransientError("真实照片回复测试输入不可用")
                    }
                    return
                }
                let anchorTest = ProcessInfo.processInfo.environment["MAICHAT_IMAGE_ZOOM_ANCHOR_TEST"] == "1"
                let delayedDecode = anchorTest && AIImagePreviewUITestSupport.isRequested
                let imageSize = delayedDecode ? CGSize(width: 4032, height: 3024) :
                    anchorTest ? CGSize(width: 600, height: 240) : CGSize(width: 300, height: 500)
                let renderer: UIGraphicsImageRenderer
                if delayedDecode {
                    let format = UIGraphicsImageRendererFormat()
                    format.scale = 1
                    renderer = UIGraphicsImageRenderer(size: imageSize, format: format)
                } else {
                    renderer = UIGraphicsImageRenderer(size: imageSize)
                }
                let image = renderer
                    .image { context in
                        if delayedDecode {
                            UIColor(red: 0.04, green: 0.30, blue: 0.94, alpha: 1).setFill()
                        } else { UIColor.systemBlue.setFill() }
                        context.fill(CGRect(origin: .zero, size: imageSize))
                        if delayedDecode {
                            UIColor(red: 1, green: 0.84, blue: 0.02, alpha: 1).setFill()
                            context.fill(CGRect(x: imageSize.width * 0.43, y: 0,
                                                width: imageSize.width * 0.14, height: imageSize.height))
                        }
                    }
                let file = FileManager.default.temporaryDirectory
                    .appendingPathComponent("image-fullscreen-ui-test.png")
                guard let data = image.pngData(),
                      (try? data.write(to: file)) != nil else { return }
                if anchorTest {
                    // 使用正常 RootView 的五个底部入口，覆盖真实父层级和状态栏优先级。
                    let owner = "image-zoom-ui-test"
                    appState.masterUserID = owner
                    appState.chatState = MasterChatState(ownerUserID: owner)
                    appState.hasCompletedInitialLogin = true
                    AIAssistantModel.shared.installImageZoomUITestFixture(file.path)
                } else {
                    AIAssistantModel.shared.previewImage = AIImagePreview(
                        filePath: file.path, imageSize: image.size)
                }
            }
    }
}

struct AIImageMixedUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)

    var body: some View {
        // 使用正式 Root 的分屏播放器和视频回图片路径，避免测试宿主漏掉切换后的标题。
        RootView()
        .environmentObject(appState)
        .task {
            let owner = "image-mixed-ui-test"
            appState.masterUserID = owner
            appState.chatState = MasterChatState(ownerUserID: owner)
            appState.hasCompletedInitialLogin = true
            AIMobileHostToolProvider.shared.appState = appState
            // 测试素材通过环境输入写入当前 App 容器，不依赖每次安装会变化的容器路径。
            var customVideo: URL?
            if let bytes = ProcessInfo.processInfo.environment["MAICHAT_MEDIA_TEST_VIDEO_B64"],
               let data = Data(base64Encoded: bytes),
               let name = ProcessInfo.processInfo.environment["MAICHAT_MEDIA_TEST_VIDEO_NAME"] {
                let file = FileManager.default.temporaryDirectory.appendingPathComponent(
                    URL(fileURLWithPath: name).lastPathComponent)
                guard (try? data.write(to: file)) != nil else { return }
                customVideo = file
            }
            guard let video = customVideo ?? Bundle.main.url(forResource: "ffplay-seek-sample",
                                                               withExtension: "mp4") else { return }
            let image = UIGraphicsImageRenderer(size: CGSize(width: 300, height: 500))
                .image { context in
                    UIColor.systemBlue.setFill()
                    context.fill(CGRect(x: 0, y: 0, width: 300, height: 500))
                }
            let file = FileManager.default.temporaryDirectory
                .appendingPathComponent("ai-image-mixed-ui-test.png")
            guard let data = image.pngData(),
                  (try? data.write(to: file)) != nil else { return }
            let first = MaiMediaItem(kind: .image, path: file.path)
            let sequence = MaiMediaSequence(selected: first, items: [
                first, MaiMediaItem(kind: .video, path: video.path)
            ])
            if ProcessInfo.processInfo.environment["MAICHAT_MEDIA_VIDEO_FIRST"] == "1",
               let videoSequence = sequence.adjacent(1) {
                appState.agentVideoPresentation = MaiFfplayPresentation(sequence: videoSequence)
            } else {
                AIAssistantModel.shared.previewImage = AIImagePreview(
                    filePath: file.path, imageSize: image.size, sequence: sequence)
            }
        }
    }
}

struct AITextMediaUITestRoot: View {
    var body: some View {
        if let video = Bundle.main.url(forResource: "ffplay-sample", withExtension: "mp4") {
            let part = AIPart(id: "mention", kind: "text",
                              text: "视频文件：`ffplay-sample.mp4`", tool: nil,
                              input: nil, output: nil, error: nil, state: nil,
                              path: nil, mimeType: nil)
            let message = AIMessage(id: "text-media", role: "assistant", created: 0,
                                    completed: 1, active: false, parts: [part])
            AIMessageRow(message: message,
                         workspacePath: video.deletingLastPathComponent().path, quote: {})
                .padding(20)
        }
    }
}

struct AIVideoBubbleUITestRoot: View {
    var body: some View {
        if let video = Bundle.main.url(forResource: "ffplay-sample", withExtension: "mp4") {
            let part = AIPart(id: "video", kind: "video", text: nil, tool: nil,
                              input: nil, output: nil, error: nil, state: nil,
                              path: video.lastPathComponent, mimeType: "video/mp4")
            let message = AIMessage(id: "video-message", role: "user", created: 0,
                                    completed: 1, active: false, parts: [part])
            AIMessageRow(message: message,
                         workspacePath: video.deletingLastPathComponent().path, quote: {})
                .padding(20)
        }
    }
}

struct AITranscriptUITestRoot: View {
    private func makeTestPart(_ id: String, kind: String, text: String? = nil,
                      tool: String? = nil) -> AIPart {
        AIPart(id: id, kind: kind, text: text, tool: tool,
               input: tool == nil ? nil : "{}", output: tool == nil ? nil : "done",
               error: nil, state: tool == nil ? nil : "completed",
               path: nil, mimeType: nil)
    }

    var body: some View {
        let parts = [makeTestPart("reasoning-1", kind: "reasoning", text: "检查视频"),
                     makeTestPart("reasoning-2", kind: "reasoning", text: "检查视频")]
            + (0..<4).map { makeTestPart("ffmpeg-\($0)", kind: "tool", tool: "ffmpeg") }
            + (0..<4).map { makeTestPart("view-image-\($0)", kind: "tool", tool: "view_image") }
            + [makeTestPart("answer", kind: "text", text: "处理完成，结果已经准备好。")]
        let message = AIMessage(id: "transcript", role: "assistant", created: 0,
                                completed: 1, active: false, parts: parts)
        AIMessageRow(message: message, workspacePath: "", quote: {})
            .padding(20)
    }
}

struct AIHistoryUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    var body: some View {
        Group {
            if ProcessInfo.processInfo.arguments.contains("--ai-empty-completion-boundaries") {
                AIEmptyCompletionBoundaryUITestRows()
            } else {
                AIAssistantView()
            }
        }
            .environmentObject(appState)
            .onAppear {
                if ProcessInfo.processInfo.arguments.contains("--ai-empty-completion-ui-test") {
                    AIAssistantModel.shared.installEmptyCompletionUITestFixture()
                } else {
                    AIAssistantModel.shared.installHistoryUITestFixture()
                }
            }
    }
}

// 直接驱动普通消息行，保留 timeline 通常会重新计算的 fragment/sourceParts 边界。
private struct AIEmptyCompletionBoundaryUITestRows: View {
    @ObservedObject private var model = AIAssistantModel.shared
    var body: some View {
        ScrollView {
            VStack(spacing: 20) {
                ForEach(model.messages) { message in
                    AIMessageRow(message: message, workspacePath: "", quote: {})
                }
            }.padding(20)
        }
    }
}

struct AIWelcomeUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)

    var body: some View {
        AIAssistantView()
            .environmentObject(appState)
            .onAppear { AIAssistantModel.shared.installWelcomeUITestFixture() }
    }
}

/// Normal Root/composer, isolated owner and deterministic backend receipt. No
/// paid provider is contacted; native tool-batch ordering has separate C ABI tests.
@MainActor
private final class AISteeringUITestProbe: ObservableObject {
    @Published var status = "尚未补充"
    @Published var archiveStatus = "归档未检查"
    @Published private(set) var acceptedByRequestID: [String: String] = [:]
    @Published private(set) var acknowledgementGateWaiting = false
    @Published private(set) var acknowledgementGateReleased = false
    private var acknowledgementGate: CheckedContinuation<Void, Never>?
    private var requests: [AISteeringRequest] = []
    private var archiveUnknownRequests: Set<String> = []

    var holdsFirstAcknowledgement: Bool {
        ProcessInfo.processInfo.environment["MAICHAT_STEERING_HOLD_FIRST_ACK"] == "1"
    }

    func releaseAcknowledgementGate() {
        acknowledgementGateReleased = true
        acknowledgementGateWaiting = false
        let waiting = acknowledgementGate
        acknowledgementGate = nil
        waiting?.resume()
    }

    var ledger: String {
        let fields: [String: Any] = ["attempts": requests.count, "accepted": acceptedByRequestID.count,
            "texts": requests.map(\.text), "request_ids": requests.map(\.requestId),
            "turn_ids": requests.map(\.turnId),
            "pending_entries": AIAssistantModel.shared.outgoingEntries.count,
            "pending_states": AIAssistantModel.shared.outgoingEntries.map { $0.state.rawValue },
            "ack_gate_waiting": acknowledgementGateWaiting,
            "ack_gate_released": acknowledgementGateReleased]
        return (try? JSONSerialization.data(withJSONObject: fields, options: .sortedKeys))
            .map { String(decoding: $0, as: UTF8.self) } ?? "invalid-fixture-ledger"
    }

    func answerQuestion(_ request: AIQuestionAnswerUITestRequest) async throws -> String {
        guard request.sessionID == "switch-A", request.questionID == "question-fixture",
              !request.requestID.isEmpty else {
            throw AIBackendError(message: "回答没有绑定原问题和原会话")
        }
        status = "已回答 \(request.questionID) · \(request.text)"
        return request.questionID
    }

    func submit(_ request: AISteeringRequest) async throws -> String {
        let capturedAccount = AIAssistantModel.shared.screenFrameCurrentAccountID
        requests.append(request)
        let previous = requests.dropLast().last
        status = "已提交 \(requests.count) · \(request.turnId)"
        if holdsFirstAcknowledgement && requests.count == 1 && !acknowledgementGateReleased {
            // 只控制合成宿主回执，不改生产队列时序；XCTest 明确放行前不会产生首条 ACK。
            acknowledgementGateWaiting = true
            await withTaskCancellationHandler {
                await withCheckedContinuation { continuation in
                    if acknowledgementGateReleased { continuation.resume() }
                    else { acknowledgementGate = continuation }
                }
            } onCancel: {
                Task { @MainActor in self.releaseAcknowledgementGate() }
            }
            try Task.checkCancellation()
        } else {
            let requested = Int(ProcessInfo.processInfo.environment["MAICHAT_STEERING_ACK_DELAY_MS"] ?? "") ?? 900
            try await Task.sleep(for: .milliseconds(max(200, min(3000, requested))))
        }
        if request.text == "自动恢复样本", requests.filter({ $0.requestId == request.requestId }).count <= 2 {
            status = "明确未接受，等待自动重试"
            throw AIBackendError(message: "自有首次投递未接受")
        }
        if request.text == "随下条补发样本", requests.filter({ $0.requestId == request.requestId }).count <= 3 {
            status = "本次投递明确未接受"
            throw AIBackendError(message: "自有短暂投递失败")
        }
        if request.text.contains("收尾拒绝") {
            status = "收尾拒绝，未启动新任务"
            throw AIBackendError(message: "当前任务正在收尾，补充内容未发送")
        }
        let messageID = acceptedByRequestID[request.requestId] ?? "msg_fixture_user_\(acceptedByRequestID.count + 1)"
        acceptedByRequestID[request.requestId] = messageID
        if request.text.contains("归档未知"), archiveUnknownRequests.insert(request.requestId).inserted {
            status = "归档回执未知"
            throw AIBackendError(message: "模拟归档回执丢失", definitive: false)
        }
        if request.text.contains("重试") && previous == nil {
            status = "送达未知，队列保留"
            throw AIBackendError(message: "模拟回执丢失", definitive: false)
        }
        if request.text.contains("重试") {
            guard previous?.requestId == request.requestId,
                  previous?.turnId == request.turnId else {
                status = "重试编号错误"
                throw AIBackendError(message: "重试编号错误")
            }
        }
        status = "已落库 \(requests.count) · \(request.turnId)"
        let model = AIAssistantModel.shared
        if model.screenFrameCurrentAccountID == capturedAccount && model.selected == request.session &&
            !model.messages.contains(where: { $0.id == messageID }) {
            let now = Int64(Date().timeIntervalSince1970 * 1000)
            model.messages.append(AIMessage(id: messageID, role: "user", created: now, completed: now,
                active: false, parts: [AIPart(id: "part_" + messageID, kind: "text", text: request.text)]))
        }
        return messageID
    }

    func checkArchiveLifecycle() async {
        archiveStatus = "归档检查中"
        let model = AIAssistantModel.shared
        let archive = AIMobileScreenFrameArchive.shared
        let session = model.selected
        let workspace = FileManager.default.temporaryDirectory
            .appendingPathComponent("steering-archive-" + UUID().uuidString, isDirectory: true)
        do {
            try checkImportCachePolicy()
            let context = try await archive.prepareScreenArchiveUITest(workspace: workspace, sessionID: session)
            let listing = try await archive.list(workspace: workspace, sessionID: session, batchID: context.batchID)
            guard let frame = listing.frames.first else { throw AIBackendError(message: "真实采样帧缺失") }
            let references = try await archive.retainSelected(frameIDs: [frame.id], context: context,
                usageSessionID: "draft:" + UUID().uuidString)
            guard let reference = references.first else { throw AIBackendError(message: "原图引用缺失") }
            model.applyUITestMutation(.workspace(workspace.path))
            model.applyUITestMutation(.attachments([session: [AIImportedFile(
                relativePath: reference.relativePath, mimeType: "image/png", isImage: true,
                archiveReference: reference)]], firstMessageSessionID: session))
            guard await model.sendMessage("归档收尾拒绝", expectedSession: session) else {
                throw AIBackendError(message: "拒绝测试未保存到本地队列")
            }
            _ = try await waitForOutgoingState(.failed, text: "归档收尾拒绝")
            try await archive.discard(context: context)
            _ = try await archive.releaseSession(workspace: workspace, sessionID: session)
            guard FileManager.default.fileExists(atPath: reference.fileURL.path) else {
                throw AIBackendError(message: "拒绝后仍在本地队列的原图被清理")
            }
            let nextReferences = try await archive.retainSelected(frameIDs: [frame.id], context: context,
                usageSessionID: "draft:" + UUID().uuidString)
            guard let next = nextReferences.first else { throw AIBackendError(message: "下一条截图引用缺失") }
            model.applyUITestMutation(.attachments([session: [AIImportedFile(
                relativePath: next.relativePath, mimeType: "image/png", isImage: true,
                archiveReference: next)]], firstMessageSessionID: session))
            try await model.discardOutgoingMessages(for: session)
            guard await model.sendMessage("归档未知", expectedSession: session) else {
                throw AIBackendError(message: "未知回执测试未保存到本地队列")
            }
            let unknown = try await waitForOutgoingState(.unknown, text: "归档未知")
            let manifest = reference.fileURL.deletingLastPathComponent().appendingPathComponent("manifest.json")
            let retained = try Data(contentsOf: manifest)
            model.retryOutgoingMessage(unknown.id)
            let deadline = Date().addingTimeInterval(5)
            while Date() < deadline && (model.outgoingEntries.contains(where: { $0.id == unknown.id }) ||
                !status.hasPrefix("已落库")) {
                try await Task.sleep(for: .milliseconds(50))
            }
            guard !model.outgoingEntries.contains(where: { $0.id == unknown.id }) else {
                throw AIBackendError(message: "原队列操作未确认接受")
            }
            guard try Data(contentsOf: manifest) == retained,
                  requests.suffix(2).allSatisfy({ $0.images.first?.relativePath == reference.relativePath }),
                  requests.suffix(2).first?.requestId == requests.last?.requestId else {
                throw AIBackendError(message: "幂等重试改了引用、导入路径或操作编号")
            }
            _ = try await archive.releaseSession(workspace: workspace, sessionID: session)
            guard !FileManager.default.fileExists(atPath: reference.fileURL.path) else {
                throw AIBackendError(message: "接受后原图未归属正式会话，清理漏释放")
            }
            archiveStatus = "归档引用与幂等通过"
        } catch { archiveStatus = "归档失败：" + error.localizedDescription }
    }

    private func waitForOutgoingState(_ state: AIOutgoingMessageQueueState,
                                      text: String) async throws -> AIOutgoingMessageQueueEntry {
        let deadline = Date().addingTimeInterval(6)
        while Date() < deadline {
            if let entry = AIAssistantModel.shared.outgoingEntries.first(where: {
                $0.state == state && (try? JSONDecoder().decode(AIOutgoingMessagePayload.self,
                    from: $0.payloadData).text) == text
            }) { return entry }
            try await Task.sleep(for: .milliseconds(50))
        }
        throw AIBackendError(message: "实际队列未进入预期状态")
    }

    /// Exercise the production policy at capacity, including unavailable owner
    /// state. The native snapshot/identity checks stay in the ordinary model path.
    private func checkImportCachePolicy() throws {
        let entries = (0..<AISteeringImportCachePolicy.capacity).map {
            AISteeringImportCacheIdentity(key: "fixture_\($0)", session: "session_\($0 % 4)",
                turnId: "turn_\($0 % 4)", order: UInt64($0), acceptedOrder: UInt64($0))
        }
        var states = Dictionary(uniqueKeysWithValues: (0..<4).map {
            ("session_\($0)", AISteeringImportRuntimeState(busy: true, turnId: "turn_\($0)"))
        })
        guard AISteeringImportCachePolicy.evictableKey(entries, states: states) == nil,
              AISteeringImportCachePolicy.evictableKey(entries, states: [:]) == nil else {
            throw AIBackendError(message: "活动或未知轮次的导入收据被淘汰")
        }
        states["session_1"] = AISteeringImportRuntimeState(busy: false, turnId: "")
        guard AISteeringImportCachePolicy.evictableKey(entries, states: states) == "fixture_1" else {
            throw AIBackendError(message: "未选择最旧的已结束附件轮次")
        }
        states["session_0"] = AISteeringImportRuntimeState(busy: true, turnId: "replacement_turn")
        guard AISteeringImportCachePolicy.evictableKey(entries, states: states) == "fixture_0" else {
            throw AIBackendError(message: "未区分同会话的新旧轮次")
        }
        states["session_0"] = AISteeringImportRuntimeState(busy: true, turnId: "")
        guard AISteeringImportCachePolicy.evictableKey(entries, states: states) == "fixture_1" else {
            throw AIBackendError(message: "未确认轮次的忙会话丢失导入收据")
        }
        let recent = (0..<128).map {
            AISteeringImportCacheIdentity(key: "receipt_\($0)", session: "ended", turnId: "ended_turn",
                order: UInt64($0), acceptedOrder: UInt64($0))
        }
        let ended = ["ended": AISteeringImportRuntimeState(busy: false, turnId: "")]
        guard AISteeringImportCachePolicy.evictableKey(recent, states: ended) == nil else {
            throw AIBackendError(message: "新请求尚未接受就淘汰了最近128条收据")
        }
        let unknown = AISteeringImportCacheIdentity(key: "unknown", session: "ended", turnId: "ended_turn",
            order: 128)
        guard AISteeringImportCachePolicy.evictableKey(recent + [unknown], states: ended) == nil else {
            throw AIBackendError(message: "未确认的新请求挤掉已接受收据")
        }
        let accepted = AISteeringImportCacheIdentity(key: "accepted", session: "ended", turnId: "ended_turn",
            order: 128, acceptedOrder: 128)
        guard AISteeringImportCachePolicy.evictableKey(recent + [accepted], states: ended) == "receipt_0" else {
            throw AIBackendError(message: "新接受请求后未保留最近128条窗口")
        }
        let activeOld = AISteeringImportCacheIdentity(key: "active_old", session: "running", turnId: "running_turn",
            order: 0, acceptedOrder: 0)
        let later = (1...128).map {
            AISteeringImportCacheIdentity(key: "later_\($0)", session: "ended", turnId: "ended_turn",
                order: UInt64($0), acceptedOrder: UInt64($0))
        }
        var combined = ended
        combined["running"] = AISteeringImportRuntimeState(busy: true, turnId: "running_turn")
        guard AISteeringImportCachePolicy.evictableKey([activeOld] + later, states: combined) == nil else {
            throw AIBackendError(message: "旧活动轮或最近128收据丢失")
        }
    }
}

private struct AIRemoteImageUITestControls: View {
    @ObservedObject private var support = AIAssistantModel.shared.uiTestSupport
    var body: some View {
        VStack(spacing: 2) {
            Text("下载次数").accessibilityIdentifier("remote-image-download-count")
                .accessibilityValue(String(support.remoteImageDownloadCount))
            Text("图片请求").accessibilityIdentifier("remote-image-request-identities")
                .accessibilityValue(support.remoteImageRequestedIDs.joined(separator: ","))
            Button("验证图片边界") { Task { await AIAssistantModel.shared.runRemoteImagePolicyUITestChecks() } }
                .accessibilityIdentifier("remote-image-policy-check")
            Text(support.remoteImagePolicyResult).accessibilityIdentifier("remote-image-policy-result")
        }.font(.caption).padding(4).frame(maxWidth: .infinity).background(.regularMaterial)
    }
}

struct AISteeringUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @StateObject private var probe = AISteeringUITestProbe()
    @ObservedObject private var model = AIAssistantModel.shared

    var body: some View {
        RootView()
            .environmentObject(appState)
            .safeAreaInset(edge: .top, spacing: 0) {
                if ProcessInfo.processInfo.arguments.contains("--ai-remote-image-ui-test") {
                    AIRemoteImageUITestControls()
                } else {
                VStack(spacing: 2) {
                    Text(probe.status).font(.caption)
                        .accessibilityIdentifier("steering-receipt")
                    Text("任务状态").font(.caption)
                        .accessibilityIdentifier("steering-task-state")
                        .accessibilityValue("busy:\(model.busy);session:\(model.selected);turn:" +
                            (model.sessions.first { $0.id == model.selected }?.turnId ?? ""))
                    Text("发送记录").font(.caption)
                        .accessibilityIdentifier("steering-ledger")
                        .accessibilityValue(probe.ledger)
                    if ProcessInfo.processInfo.arguments.contains("--ai-question-remote-echo-ui-test") {
                        Button("同步已完成问题") { model.publishRemoteQuestionEchoUITestHistory(completed: true) }
                            .accessibilityIdentifier("question-publish-completed")
                    }
                    if probe.holdsFirstAcknowledgement {
                        Button("放行首条回执") { probe.releaseAcknowledgementGate() }
                            .accessibilityIdentifier("steering-release-first-ack")
                            .disabled(!probe.acknowledgementGateWaiting)
                    }
                    HStack {
                        Button("原会话") {
                            Task { await AIAssistantModel.shared.selectConversation("switch-A") }
                        }.accessibilityIdentifier("steering-current")
                        Button("切会话") {
                            Task { await AIAssistantModel.shared.selectConversation("switch-B") }
                        }.accessibilityIdentifier("steering-other")
                        Button("切测试账号") {
                            AIAssistantModel.shared.uiTestSupport.screenFrameAccountID = "fixture-other-owner"
                        }.accessibilityIdentifier("steering-account")
                    }.font(.caption)
                    if ProcessInfo.processInfo.arguments.contains("--ai-steering-archive-ui-test") {
                        Button("验证归档补充") { Task { await probe.checkArchiveLifecycle() } }
                            .accessibilityIdentifier("steering-archive-check")
                        Text(probe.archiveStatus).font(.caption)
                            .accessibilityIdentifier("steering-archive-result")
                    }
                }.padding(4).frame(maxWidth: .infinity).background(.regularMaterial)
                }
            }
            .onAppear {
                appState.masterUserID = "steering-fixture-owner"
                appState.chatState = MasterChatState(ownerUserID: "steering-fixture-owner")
                appState.hasCompletedInitialLogin = true
                if ProcessInfo.processInfo.arguments.contains("--ai-remote-image-ui-test") {
                    AIAssistantModel.shared.installRemoteImageUITestFixture()
                } else if ProcessInfo.processInfo.arguments.contains("--ai-question-remote-echo-ui-test") {
                    AIAssistantModel.shared.installRemoteQuestionEchoUITestFixture { request in
                        try await probe.answerQuestion(request)
                    }
                } else if ProcessInfo.processInfo.arguments.contains("--ai-question-conversation-ui-test") {
                    AIAssistantModel.shared.installQuestionConversationUITestFixture { request in
                        try await probe.answerQuestion(request)
                    }
                } else {
                    AIAssistantModel.shared.installSteeringUITestFixture { request in
                        try await probe.submit(request)
                    }
                }
            }
    }
}

struct AISessionSwitchUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    var body: some View {
        AIAssistantView()
            .environmentObject(appState)
            .onAppear { AIAssistantModel.shared.installSessionSwitchUITestFixture() }
    }
}

/// 正常 Root 的会话侧滑验收使用内存历史与独立 App 数据，不登录或请求付费模型。
struct AISessionRevealUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @State private var started = false
    @State private var modelChecksComplete = false
    private var runsModelChecks: Bool {
        ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test")
    }

    var body: some View {
        Group {
            if runsModelChecks && !modelChecksComplete {
                // Protocol/state checks seed stored drafts directly. Mount the
                // actual editor afterwards so its independent local text binding
                // cannot act as a second writer during a model-layer scenario.
                ProgressView("正在检查所属设备协议")
            } else { RootView() }
        }
            .environmentObject(appState)
            #if targetEnvironment(simulator)
            // Use the same scene-level rotation fixture as the app bar tests.
            .background(OwnedSceneOrientationFixture())
            // 模拟器没有可靠的重力传感器。用实际窗口请求旋转，保留原页面和正在编辑的草稿。
            .overlay(alignment: .top) {
                if ProcessInfo.processInfo.arguments.contains("--session-rotation-probe") {
                    Button("切换方向") {
                        guard let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
                            .first(where: { $0.activationState == .foregroundActive }) else { return }
                        let mask: UIInterfaceOrientationMask = scene.interfaceOrientation.isLandscape ? .portrait : .landscapeLeft
                        scene.requestGeometryUpdate(.iOS(interfaceOrientations: mask))
                    }
                    .accessibilityIdentifier("session-rotate-test")
                }
            }
            #endif
            .safeAreaInset(edge: .top, spacing: 0) {
                if AIPrimaryModelUITestSupport.isRequested { AIPrimaryModelUITestStatus() }
            }
            .onAppear {
                guard !started else { return }
                started = true
                let owner = "session-reveal-ui-test"
                appState.masterUserID = owner
                appState.chatState = MasterChatState(ownerUserID: owner)
                appState.hasCompletedInitialLogin = true
                AIMobileHostToolProvider.shared.appState = appState
                if AIPrimaryModelUITestSupport.isRequested {
                    // session-reveal 路由会跳过普通页面 appear；这里显式进入真实准备与轮询链。
                    // 不安装内存会话或生成替身，open/configure/send 仍由正式后端完成。
                    AIAssistantModel.shared.uiTestSupport.screenFrameAccountID = owner
                    AIAssistantModel.shared.appear()
                    if ProcessInfo.processInfo.arguments.contains("--ai-remote-session-model-ui-test") {
                        Task { @MainActor in
                            await AIAssistantModel.shared.prepareFirstPage()
                            AIAssistantModel.shared.disappear()
                            await AIAssistantModel.shared.runSessionModelRemoteUITestChecks()
                            modelChecksComplete = true
                            AIAssistantModel.shared.appear()
                        }
                    }
                } else { AIAssistantModel.shared.installSessionSwitchUITestFixture() }
            }
    }
}

#if DEBUG && targetEnvironment(simulator)
struct AIBrowserUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @ObservedObject private var browser = AIMobileBrowserTools.shared
    @State private var prepared = false
    @State private var verification = ""

    var body: some View {
        RootView()
            .environmentObject(appState)
            .onAppear {
                guard !prepared else { return }
                prepared = true
                appState.masterUserID = "browser-ui-test"
                appState.chatState = MasterChatState(ownerUserID: "browser-ui-test")
                appState.hasCompletedInitialLogin = true
                AIAssistantModel.shared.installSessionSwitchUITestFixture()
                Task {
                    if ProcessInfo.processInfo.environment["MAICHAT_BROWSER_ORDER_TEST"] == "1" {
                        await AIMobileBrowserTools.shared.prepareOrderUITestPage()
                    } else if ProcessInfo.processInfo.environment["MAICHAT_BROWSER_PRESENTATION_TEST"] == "1" {
                        await AIMobileBrowserTools.shared.preparePresentationUITestPage()
                    } else {
                        if ProcessInfo.processInfo.environment["MAICHAT_BROWSER_FORM_TEST"] == "1" {
                            await AIMobileBrowserTools.shared.runFormUITestFixture()
                        } else {
                            await AIMobileBrowserTools.shared.runUITestFixture()
                        }
                        let file = FileManager.default.temporaryDirectory
                            .appendingPathComponent("maichat-browser-ui-test/result.txt")
                        verification = (try? String(contentsOf: file, encoding: .utf8)) ?? "missing result"
                    }
                }
            }
            .overlay(alignment: .top) {
                if !verification.isEmpty {
                    Text(verification).font(.caption2)
                        .accessibilityIdentifier("browser-fixture-verification-result")
                        .padding(4).background(.regularMaterial)
                }
            }
            .overlay(alignment: .bottomTrailing) {
                if ProcessInfo.processInfo.environment["MAICHAT_BROWSER_ORDER_TEST"] == "1" {
                    VStack(alignment: .trailing) {
                        Button("追加测试消息") {
                            AIAssistantModel.shared.appendBrowserOrderUITestReply()
                            Task { _ = await browser.observePage(sessionID: "switch-A") }
                        }
                        Button("推进测试分页") {
                            for _ in 0..<9 { AIAssistantModel.shared.appendBrowserOrderUITestReply() }
                        }
                        Button("加载测试历史") {
                            Task { await AIAssistantModel.shared.loadOlderMessages() }
                        }
                    }
                    .font(.caption).padding(8).background(.regularMaterial)
                    .padding(.trailing, 12).padding(.bottom, 110)
                }
            }
            .onChange(of: browser.isPresented) { presented in
                if presented && ProcessInfo.processInfo.environment["MAICHAT_BROWSER_TEST_APPROVAL"] == "1" {
                    AIAssistantModel.shared.permissions = [AIPermission(
                        id: "browser-approval", tool: "mobile_browser", input: "{\"action\":\"click\"}")]
                }
            }
    }
}
#endif

struct AIMediaDraftUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    var body: some View {
        AIAssistantView()
            .environmentObject(appState)
            .onAppear { AIAssistantModel.shared.installMediaDraftUITestFixture() }
    }
}

struct AIStreamTypingUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    var body: some View {
        AIAssistantView()
            .environmentObject(appState)
            .onAppear { AIAssistantModel.shared.installStreamingTypingUITestFixture() }
    }
}
#endif

#if targetEnvironment(simulator)
struct AIPermissionUITestRoot: View {
    private let permission = AIPermission(
        id: "preview", tool: "maichat_send_text",
        input: "{\"peer_id\":\"demo-contact\",\"text\":\"" +
            String(repeating: "A paragraph for approval.\\n", count: 60) + "\"}",
        allowForSession: false, rememberOnApproval: false, fileCount: nil
    )

    var body: some View {
        ScrollView {
            AIPermissionCard(permission: permission, model: .shared)
                .padding(16)
        }
        .background(Color(uiColor: .systemBackground))
    }
}
#endif

#if targetEnvironment(simulator)
struct AILocalMusicUITestRoot: View {
    @ObservedObject private var music = MaiLocalMusicPlayer.shared
    @State private var showing = false

    var body: some View {
        Button("测试本地音乐") {
            do {
                let file = try makeSilentWav()
                try music.openLocalFile(file, title: "测试静音音乐")
                showing = true
            } catch { assertionFailure(error.localizedDescription) }
        }
        .sheet(isPresented: $showing) { MaiLocalMusicPlayerView(music: music) }
    }

    private func makeSilentWav() throws -> URL {
        let file = FileManager.default.temporaryDirectory
            .appendingPathComponent("maichat-local-music-ui-test.wav")
        let sampleBytes = 160_000
        var data = Data("RIFF".utf8)
        func append<T: FixedWidthInteger>(_ value: T) {
            var littleEndian = value.littleEndian
            withUnsafeBytes(of: &littleEndian) { data.append(contentsOf: $0) }
        }
        append(UInt32(36 + sampleBytes))
        data.append(contentsOf: "WAVEfmt ".utf8)
        append(UInt32(16)); append(UInt16(1)); append(UInt16(1))
        append(UInt32(8_000)); append(UInt32(16_000))
        append(UInt16(2)); append(UInt16(16))
        data.append(contentsOf: "data".utf8)
        append(UInt32(sampleBytes))
        data.append(Data(repeating: 0, count: sampleBytes))
        try data.write(to: file, options: .atomic)
        return file
    }
}
#endif

#if targetEnvironment(simulator)
struct AIRemoteToolDetailsUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @ObservedObject private var model = AIAssistantModel.shared
    @ObservedObject private var support = AIAssistantModel.shared.uiTestSupport
    @State private var prepared = false
    @State private var started = false

    var body: some View {
        Group {
            if prepared { AIAssistantView() }
            else { ProgressView("正在准备自有详情记录") }
        }
        .environmentObject(appState)
        .safeAreaInset(edge: .top, spacing: 0) {
            // Layout checks need the product safe area, without the diagnostic strip.
            if !ProcessInfo.processInfo.arguments.contains("--connector-layout-test") ||
                support.toolDetailPolicyResult == "缺少桌面样本" {
                VStack(spacing: 3) {
                    if ProcessInfo.processInfo.arguments.contains("--native-tool-run-test") {
                        // Headless simulators have no physical orientation sensor.
                        Button("切换方向") {
                            guard let scene = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
                                .first(where: { $0.activationState == .foregroundActive }) else { return }
                            scene.keyWindow?.rootViewController?.setNeedsUpdateOfSupportedInterfaceOrientations()
                            scene.requestGeometryUpdate(.iOS(interfaceOrientations:
                                scene.interfaceOrientation.isLandscape ? .portrait : .landscapeLeft))
                        }.accessibilityIdentifier("tool-layout-rotate")
                    }
                    if ProcessInfo.processInfo.arguments.contains("--creator-page-window") {
                        let visible = model.visibleMessages
                        Text("\(visible.count) \(visible.first?.id ?? "-") \(visible.last?.id ?? "-")")
                            .accessibilityIdentifier("creator-visible-window")
                    }
                    Text(support.toolDetailPolicyResult).font(.caption)
                        .accessibilityIdentifier("tool-detail-policy")
                    Text("只读请求 \(support.toolDetailCommandCount)").font(.caption)
                        .accessibilityIdentifier("tool-detail-request-count")
                }.padding(.vertical, 4)
            }
        }
        .task {
            guard !started else { return }; started = true
            appState.masterUserID = "owned-tool-detail-account"
            appState.chatState = MasterChatState(ownerUserID: "owned-tool-detail-account")
            appState.hasCompletedInitialLogin = true
            await model.installRemoteToolDetailUITestFixture(runChecks:
                ProcessInfo.processInfo.arguments.contains("--ai-tool-detail-state-checks"))
            prepared = true
        }
    }
}

// An owned silent WAV exercises the ordinary shared row and AVAudioPlayer.
// This fixture does not construct SDK/Core envelopes or touch account history.
enum ConversationAudioUITestAsset {
    static func makeFile(seconds: Int = 10) throws -> URL {
        let url = FileManager.default.temporaryDirectory.appendingPathComponent(
            seconds == 10 ? "maichat-common-audio-owned.wav" : "maichat-common-audio-tabs-owned.wav")
        let bytes = seconds * 16000
        var wav = Data("RIFF".utf8)
        func append<T: FixedWidthInteger>(_ value: T) {
            var little = value.littleEndian
            withUnsafeBytes(of: &little) { wav.append(contentsOf: $0) }
        }
        append(UInt32(bytes + 36)); wav.append(Data("WAVEfmt ".utf8)); append(UInt32(16))
        append(UInt16(1)); append(UInt16(1)); append(UInt32(8000)); append(UInt32(16000))
        append(UInt16(2)); append(UInt16(16)); wav.append(Data("data".utf8)); append(UInt32(bytes))
        wav.append(Data(repeating: 0, count: bytes)); try wav.write(to: url, options: .atomic)
        return url
    }
}

// Simulate only the approval state transition. No SDK command is emitted.
struct ApprovalLayoutUITestRoot: View {
    @State private var resolved = false
    @State private var tool = ConversationToolCardState()
    var body: some View {
        let body = """
        请求执行一条命令

        工作目录：/Users/test/MaiChat

        申请原因：核对本次构建产生的临时文件，检查测试样本和构建结果。

        ```
        echo check-build .cache/host-connector-test/output .cache/host-connector-test/temporary FINAL_MARKER
        ```
        """
        let permission = ConversationMessagePresentation.Permission(targetID: "fixture", choices: [
            .init(id: "once", title: "同意", kind: .approve),
            .init(id: "remember", title: "同意并记住", kind: .remember),
            .init(id: "reject", title: "拒绝", kind: .reject)
        ], state: resolved ? .resolved : .available)
        var actions = ConversationMessageActions(bindingID: "fixture", isCurrent: { true })
        actions.decidePermission = { target, choice in
            resolved = target == "fixture" && choice == "remember"
            return resolved
        }
        return ScrollView {
            ConversationMessageView(value: .init(id: "approval", messageID: "fixture", outgoing: false,
                text: body, timestamp: "22:20", content: .permission(permission)), actions: actions, toolState: $tool)
                .padding(.horizontal, MessageBubbleMetrics.horizontalInset)
        }
    }
}

struct ConversationAudioUITestRoot: View {
    @State private var owner = "A"
    @State private var epoch = 0
    @State private var warm = 0
    @State private var file: URL?
    @State private var tool = ConversationToolCardState()
    @ObservedObject private var voice = ConversationVoicePlayback.shared
    var body: some View {
        let scope = owner, generation = epoch
        var actions = ConversationMessageActions(bindingID: scope + "|" + String(generation),
            isCurrent: { owner == scope && epoch == generation })
        actions.mediaOwnerID = "owned-audio-" + scope
        return VStack(spacing: 20) {
            HStack {
                Button("A") { epoch += 1; owner = "A" }.accessibilityIdentifier("owned-audio-A")
                Button("B") { epoch += 1; owner = "B" }.accessibilityIdentifier("owned-audio-B")
                Button("刷新说明") { warm += 1 }.accessibilityIdentifier("owned-audio-warm")
            }
            if scope == "A", let file {
                ConversationMessageView(value: .init(id: "owned-audio-part", messageID: "owned-audio-message",
                    outgoing: false, timestamp: "revision " + String(warm),
                    content: .media(.init(kind: .audio, state: .ready, path: file.path, durationSeconds: 10))),
                    actions: actions, toolState: $tool)
            } else { Text("另一个会话") }
            ConversationMessageView(value: .init(id: "owned-code-part", messageID: "owned-code-message", outgoing: false,
                text: "```text\nOWNED START " + String(repeating: "0123456789 ", count: 80) + " OWNED END\n```"),
                actions: actions, toolState: $tool)
            Text("Native playback").accessibilityIdentifier("owned-audio-state")
                .accessibilityValue("\(voice.isPlaying)|\(voice.position)|\(voice.duration)|\(owner)")
        }.padding(24).task {
            guard file == nil else { return }
            file = try? ConversationAudioUITestAsset.makeFile()
        }.onDisappear {
            voice.stop()
            if let file { try? FileManager.default.removeItem(at: file) }
        }
    }
}

struct OwnedCreatorStatusUITestRoot: View {
    @StateObject private var appState = RemoteIMAppState(loadedSettings: .empty)
    @State private var rows: [AIOutgoingMessageRow] = []
    @State private var directory: URL?
    private var retryMode: Bool { ProcessInfo.processInfo.arguments.contains("--owned-creator-retry-ui-test") }
    var body: some View {
        Group {
            if retryMode {
                AIAssistantView().safeAreaInset(edge: .top) {
                    Button("Clear owned retry") { AIAssistantModel.shared.applyUITestMutation(.retryProgress(nil)) }
                        .accessibilityIdentifier("owned-clear-retry")
                }
            } else {
                ScrollView { VStack { ForEach(rows) { row in AIOutgoingMessageRowView(row: row, retry: {}) } }.padding(20) }
            }
        }.environmentObject(appState).task {
            if retryMode { AIAssistantModel.shared.installOwnedRetryProgressUITestFixture(); return }
            do {
                let root = FileManager.default.temporaryDirectory.appendingPathComponent("OwnedDelivery-" + UUID().uuidString)
                try FileManager.default.createDirectory(at: root, withIntermediateDirectories: true); directory = root
                let queue = try AIOutgoingMessageQueue(fileURL: root.appendingPathComponent("outbox.json"),
                    accountID: "owned-account", workspaceID: "owned-workspace", hostEpoch: "owned-epoch")
                let owner = AIOutgoingMessageQueueOwner(accountID: "owned-account", workspaceID: "owned-workspace", conversationID: "owned-session")
                for (name, change) in [("ACCEPTED", AIOutgoingMessageQueueChange.accepted(messageID: "owned-message")),
                                       ("UNKNOWN", .unknown), ("FAILED", .failed)] {
                    let payload = AIOutgoingMessagePayload(text: "OWNED " + name + " BODY", quotedMessageID: "", files: [],
                        localSession: "owned-session", emptyDraftToken: nil, remote: nil)
                    let entry = try await queue.enqueue(owner: owner, payloadData: JSONEncoder().encode(payload))
                    let sent = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                        to: .dispatch(.init(mode: .enqueue, hostEpoch: "owned-epoch")))
                    let result = try await queue.transition(id: sent.id, expectedRevision: sent.revision, to: change)
                    rows.append(.init(entry: result, payload: payload, allowsRetry: result.allowsExplicitRetry(hostEpoch: "owned-epoch")))
                }
                for name in ["DISPATCHING", "QUEUED"] {
                    let payload = AIOutgoingMessagePayload(text: "OWNED " + name + " BODY", quotedMessageID: "", files: [],
                        localSession: "owned-session", emptyDraftToken: nil, remote: nil)
                    var entry = try await queue.enqueue(owner: owner, payloadData: JSONEncoder().encode(payload))
                    if name == "DISPATCHING" {
                        entry = try await queue.transition(id: entry.id, expectedRevision: entry.revision,
                            to: .dispatch(.init(mode: .enqueue, hostEpoch: "owned-epoch")))
                    }
                    rows.append(.init(entry: entry, payload: payload, allowsRetry: false))
                }
            } catch { rows = [] }
        }.onDisappear { if let directory { try? FileManager.default.removeItem(at: directory) } }
    }
}

enum AIAssistantUITestRouting {
    static var usesStandaloneFixture: Bool {
        let arguments = ProcessInfo.processInfo.arguments
        return arguments.contains("--owned-creator-retry-ui-test") ||
            arguments.contains("--owned-creator-delivery-ui-test") || arguments.contains("--common-message-audio-ui-test") ||
            arguments.contains("--ai-remote-tool-details-ui-test") ||
            arguments.contains("--ai-file-artifact-ui-test") ||
            arguments.contains("--app-bars-layout-ui-test") ||
            arguments.contains("--markdown-breaks-ui-test") ||
            arguments.contains("--my-settings-ui-test") ||
            arguments.contains("--ai-history-ui-test") ||
            arguments.contains("--ai-welcome-ui-test") ||
            arguments.contains("--ai-steering-ui-test") ||
            arguments.contains("--ai-session-reveal-ui-test") ||
            arguments.contains("--ai-session-switch-ui-test") ||
            arguments.contains("--ai-browser-ui-test") ||
            arguments.contains("--ai-portrait-ui-test") ||
            arguments.contains("--ai-media-draft-ui-test") ||
            arguments.contains("--ai-stream-typing-ui-test") ||
            arguments.contains("--voice-conversation-preview") ||
            arguments.contains("--ai-image-fullscreen-ui-test") ||
            arguments.contains("--ai-image-mixed-ui-test")
    }
}
#endif
#endif
