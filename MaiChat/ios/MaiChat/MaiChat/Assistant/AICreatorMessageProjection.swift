// Source preparation for the shared message row. All workspace/receipt/stat
// inspection runs on preparation I/O, never from a SwiftUI rendering callback.
import AVFoundation
import Foundation
import MaiChatCore
import UniformTypeIdentifiers

struct AICreatorDisplayFragment: Identifiable, Sendable {
    var value: ConversationMessagePresentation
    var part: AIPart?
    var artifact: AIAgentMediaArtifact?
    var file: AIAssistantFileArtifact?
    var downloadedFile: RemoteIMFileAttachment? = nil
    var group: Group? = nil
    struct Group: Equatable, Sendable {
        let id: String
        let summary: String
        let firstID: String
    }
    var id: String { value.id }
}

enum AICreatorMessageProjection {
    static func prepare(_ message: AIMessage, workspace: String,
                        downloaded: [String: URL], answers: [String: String] = [:],
                        details: [String: AIRemoteToolDetailsState] = [:],
                        downloadErrors: [String: String] = [:], states: [String: String] = [:]) -> [AICreatorDisplayFragment] {
        let sourceParts = message.sourceParts ?? message.parts
        var artifacts: [String: AIAgentMediaArtifact] = [:]
        var imageOwners: [String: String] = [:]
        for part in sourceParts {
            guard let artifact = mediaArtifact(part, workspace: workspace) else { continue }
            if artifact.type == "image", let previous = imageOwners[artifact.filePath] {
                if part.tool == "agent_send_media" { artifacts.removeValue(forKey: previous) }
                else { continue }
            }
            if artifact.type == "image" { imageOwners[artifact.filePath] = part.id }
            artifacts[part.id] = artifact
        }
        var result: [AICreatorDisplayFragment] = []
        var quote: ConversationMessagePresentation.Quote?
        let raw = message.copyText // exact Markdown source, never a re-encoded Core envelope
        func value(_ id: String, text: String = "", outgoing: Bool? = nil,
                   content: ConversationMessagePresentation.Content = .text) -> ConversationMessagePresentation {
            ConversationMessagePresentation(id: id, messageID: message.isAtomicToolRun ? id : message.id,
                outgoing: outgoing ?? (message.role == "user"), text: text, originalText: raw, content: content, selectionText: text)
        }
        func appendMedia(_ id: String, part: AIPart?, path: String, type: String,
                         caption: String = "", artifact: AIAgentMediaArtifact? = nil,
                         file: AIAssistantFileArtifact? = nil) {
            let media = prepareMedia(path: path, type: type, name: file?.name ?? part?.name,
                                     mime: file?.mimeType ?? part?.mimeType)
            var fragment = AICreatorDisplayFragment(value: value(id, text: caption, content: .media(media)),
                part: part, artifact: artifact, file: file)
            if media.kind == .file, file == nil, media.state == .ready {
                fragment.downloadedFile = .init(localFilePath: media.path, fileName: media.name,
                    mimeType: media.mimeType, sizeBytes: media.bytes.flatMap { Int(exactly: $0) })
            }
            result.append(fragment)
        }
        for part in message.parts {
            if part.kind == "reasoning" { continue }
            if part.kind == "quote" {
                quote = .init(targetID: part.messageId ?? "", sender: "", digest: part.preview ?? part.text ?? "已引用消息")
                continue
            }
            if let question = part.questionText {
                result.append(.init(value: value(part.id, text: question), part: part))
                if let answer = part.questionAnswer ?? answers[part.id] {
                    result.append(.init(value: value(part.id + "-answer", text: answer, outgoing: true), part: part))
                }
                continue
            }
            if part.kind == "text", let text = part.text, !text.isEmpty,
               message.role == "user" || !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                if let failure = specialistFailureText(text) {
                    result.append(.init(value: value(part.id, content: .activity(.init(text: failure, failed: true))), part: part))
                } else {
                    result.append(.init(value: value(part.id, text: text), part: part))
                }
            } else if part.kind == "tool" {
                var displayed = part
                if let state = states[part.id] { displayed.state = state }
                if let stage = seedanceStage(in: [displayed]) {
                    result.append(.init(value: value(part.id + "-stage", content: .activity(.init(
                        text: stage.title + "\n" + stage.detail, failed: stage.failed))), part: part))
                }
                let artifact = artifacts[part.id]
                if part.tool != "agent_send_media" || artifact == nil {
                    result.append(.init(value: value(part.id, content: .tool(tool(displayed, details: details[part.id]))), part: part))
                }
                if let artifact {
                    appendMedia(part.id + "-media", part: part, path: artifact.filePath,
                                type: artifact.type, caption: artifact.caption, artifact: artifact)
                }
                if let file = AIAssistantFileArtifactPolicy.artifact(tool: part.tool, state: part.state,
                        output: part.output, workspacePath: workspace) {
                    appendMedia(part.id + "-file", part: part, path: file.url.path, type: "file", caption: file.caption, file: file)
                } else if part.tool == "generate_pdf", let file = generatedPDF(part, workspace: workspace) {
                    appendMedia(part.id + "-pdf", part: part, path: file.url.path, type: "file", file: file)
                }
                if let log = diagnosticFile(part, workspace: workspace) {
                    appendMedia(part.id + "-diagnostic", part: part, path: log.url.path, type: "file", file: log)
                }
            } else if part.remoteImage != nil || part.attachmentID != nil {
                // 本地已发送的副本被清理时，仍可用原 OSS 附件引用走正常下载。
                if let path = downloaded[part.id], FileManager.default.fileExists(atPath: path.path) {
                    appendMedia(part.id + "-media", part: part, path: path.path, type: part.kind)
                } else {
                    let kind = ConversationMessagePresentation.Media.Kind(rawValue: part.kind) ?? .file
                    let media = ConversationMessagePresentation.Media(kind: kind, state: downloadErrors[part.id] == nil ? .pending : .failed,
                        name: part.name ?? part.filename ?? "附件", mimeType: part.mimeType ?? "", error: downloadErrors[part.id] ??
                            (part.remoteImage?.state == "pending" ? "图片正在同步" : nil))
                    result.append(.init(value: value(part.id + "-media", content: .media(media)), part: part))
                }
            } else if ["image", "video", "audio", "file"].contains(part.kind), let path = part.path,
                      let url = AIAssistantPathPolicy.resolve(path, workspacePath: workspace) {
                appendMedia(part.id + "-media", part: part, path: url.path, type: part.kind)
            }
        }
        if message.role == "user", !workspace.isEmpty {
            let shown = Set(result.compactMap { fragment -> String? in
                if case .media(let media) = fragment.value.content { return media.path }; return nil
            })
            let prefixes = ["图片附件（工作区相对路径）：", "请查看文件："]
            var seen = shown
            for (index, line) in message.text.split(whereSeparator: \.isNewline).enumerated() {
                let text = line.trimmingCharacters(in: .whitespacesAndNewlines)
                guard let prefix = prefixes.first(where: text.hasPrefix) else { continue }
                let path = String(text.dropFirst(prefix.count)).trimmingCharacters(in: .whitespacesAndNewlines)
                guard !(path as NSString).isAbsolutePath,
                      let url = AIAssistantPathPolicy.resolve(path, workspacePath: workspace, appRootPath: workspace),
                      UTType(filenameExtension: url.pathExtension)?.conforms(to: .image) == true,
                      seen.insert(url.path).inserted else { continue }
                appendMedia(message.id + "-legacy-image-" + String(index), part: nil, path: url.path, type: "image")
            }
        }
        // A single desktop item has the same part/message ID. Use the desktop
        // summary even before a second tool arrives in the same turn.
        let standalone = message.parts.count == 1 && message.parts.first?.id == message.id &&
            message.parts.first?.kind == "tool" && message.turnId?.isEmpty == false
        groupConsecutiveTools(&result, atomicRun: message.isAtomicToolRun || standalone,
                              connector: message.sessionId?.hasPrefix("hcx_") == true)
        if message.isLastDisplayFragment && (message.role != "assistant" || (!message.active && message.completed > 0)) {
            let shown = Set(result.compactMap { fragment -> String? in
                if case .media(let media) = fragment.value.content { return media.path }; return nil
            })
            for mention in AIAssistantMediaMentionPolicy.cards(in: message.copyText, workspacePath: workspace)
                where !shown.contains(mention.url.path) {
                appendMedia(message.id + "-mention-" + mention.id, part: nil, path: mention.url.path,
                            type: mention.kind == .video ? "video" : "audio")
            }
        }
        let emptyCompletion = !message.active && message.completed > 0 && message.isLastDisplayFragment &&
            message.questionProjection != true && sourceParts.allSatisfy { part in
                guard part.attachmentID == nil, part.remoteImage == nil, part.path == nil else { return false }
                return part.kind == "reasoning" || (part.kind == "text" && (part.text ?? "").trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            }
        if message.role == "assistant", !message.active, message.completed == 0, message.isLastDisplayFragment {
            result.append(.init(value: value(message.id + "-interrupted", content: .activity(.init(text: "已中断"))), part: nil))
        }
        // The session owns the single running status, including tool-only segments.
        if result.isEmpty && message.role == "assistant" && emptyCompletion {
            result.append(.init(value: value(message.id + "-activity", content: .activity(.init(
                text: "本次未生成可显示的回复"))), part: nil))
        }
        if !result.isEmpty {
            result[0].value.quote = quote
            // 工具组展开后也不单独占用时间行。普通正文与媒体继续显示消息时间。
            if message.isLastDisplayFragment && result.last?.group == nil {
                result[result.count - 1].value.timestamp = RemoteIMTimestampTextPolicy.displayText(
                    for: Date(timeIntervalSince1970: Double(message.created) / 1000))
            }
        }
        return result
    }

    // Match the desktop classification, including display-only historical names.
    private static let desktopShellTools: Set<String> = [
        "commandExecution", "exec_command", "write_stdin", "shell", "shell_input",
        "desktop_process_start", "desktop_process_read", "desktop_process_write", "desktop_process_stop"
    ]

    // One grouping policy for both native sources. Live permission cards
    // remain visible; a different original turn or intervening text ends a run.
    static func groupConsecutiveTools(_ result: inout [AICreatorDisplayFragment], scopes: [String: String] = [:],
                                      atomicRun: Bool = false, connector: Bool = false) {
        // Group only consecutive tool records. Text, media and activity retain
        // their original positions; expanding a run does not mount every detail.
        for index in result.indices { result[index].group = nil }
        var run: [Int] = []
        var previousScope: String?
        func finishRun() {
            guard let first = run.first else { return }
            let tools = run.compactMap { index -> ConversationMessagePresentation.Tool? in
                if case .tool(let tool) = result[index].value.content { return tool }; return nil
            }
            // Keep the raw part (including tool and revision) for detail reads.
            // Only the desktop row label and its accessibility text use Shell.
            let title: String
            if atomicRun || connector || run.contains(where: { result[$0].part?.tool == "commandExecution" }) {
                let cards = zip(run, tools).map { index, tool in
                    let shell = desktopShellTools.contains(result[index].part?.tool ?? "")
                    if shell {
                        var displayed = tool
                        displayed.name = "Shell"
                        result[index].value.content = .tool(displayed)
                    }
                    let phase = tool.completed ? "completed" : tool.pending ? "pending"
                        : tool.status == "已拒绝" ? "declined" : tool.status == "已取消" ? "canceled" : "unknown"
                    return (shell: shell, phase: phase, running: tool.running, failed: tool.failed)
                }
                title = ConversationToolSummary.title(cards, external: connector)
            } else {
                let state = tools.contains { $0.running } ? "运行中" : tools.contains { $0.pending } ? "等待授权"
                    : tools.contains { $0.failed } ? "有失败"
                    : tools.allSatisfy { $0.status == "已拒绝" } ? "已拒绝"
                    : tools.contains { $0.status == "已拒绝" } ? "有拒绝"
                    : tools.allSatisfy { $0.status == "已取消" } ? "已取消"
                    : tools.contains { $0.status == "已取消" } ? "部分取消"
                    : tools.allSatisfy { $0.completed } ? "已完成" : "状态未知"
                var names: [(String, Int)] = []
                for tool in tools {
                    if let index = names.firstIndex(where: { $0.0 == tool.name }) { names[index].1 += 1 }
                    else { names.append((tool.name, 1)) }
                }
                let summary = names.map { "\($0.0) ×\($0.1)" }.joined(separator: " · ")
                title = "工具调用 \(tools.count) 次，" + state + " · " + summary
            }
            let group = AICreatorDisplayFragment.Group(id: "agent-tool-group-" + result[first].id,
                summary: title,
                firstID: result[first].id)
            for index in run { result[index].group = group }
            run.removeAll(keepingCapacity: true)
        }
        for index in result.indices {
            if case .tool = result[index].value.content, result[index].value.permission == nil {
                let scope = scopes[result[index].id] ?? ""
                if previousScope != scope { finishRun() }
                run.append(index); previousScope = scope
            } else { finishRun(); previousScope = nil }
        }
        finishRun()
    }

    static func tool(_ part: AIPart, details: AIRemoteToolDetailsState? = nil) -> ConversationMessagePresentation.Tool {
        let completeInput = details?.fields[.input].flatMap { value in
            value.loaded && !value.hasMore && value.retainedFromOffset == 0 && !value.containsInvalidUtf8 ? value.text : nil
        }
        let completeOutput = details?.fields[.output].flatMap { value in
            value.loaded && !value.hasMore && value.retainedFromOffset == 0 && !value.containsInvalidUtf8 ? value.text : nil
        }
        // 桌面命令摘要可先显示，但只有完整参数可以解析成工作目录。
        let preview = part.tool == "commandExecution" ? part.text : nil
        let fields = ToolCallDisplayFields(toolName: part.tool ?? "", input: completeInput ?? part.input,
                                          output: completeOutput ?? part.output)
        // An exit code can disprove success, but cannot override a denied
        // request, interruption or an operation still in progress.
        let raw = details?.state ?? part.state ?? "unknown"
        let state = ["interrupted", "cancelled"].contains(raw) ? "canceled" : raw
        let failed = state == "error" || state == "failed" ||
            ((part.exitCode ?? 0) != 0 && !["declined", "canceled", "running", "pending"].contains(state))
        let running = state == "running"
        var prepared: [ConversationMessagePresentation.Tool.FieldKind: ConversationMessagePresentation.Tool.Field] = [
            .input: .init(text: part.input == nil ? (preview ?? "") : fields.parameters, loaded: part.input != nil || preview?.isEmpty == false),
            .workingDirectory: .init(text: fields.workingDirectory ?? (completeInput == nil && part.input == nil ? "尚未读取完整参数" : "未提供")),
            .output: .init(text: displayOutput(part), loaded: part.output != nil), .error: .init(text: part.error ?? "")]
        if let details {
            for source in AIRemoteToolDetailField.allCases {
                let kind: ConversationMessagePresentation.Tool.FieldKind = source == .input ? .input : source == .output ? .output : .error
                let field = details.fields[source] ?? AIRemoteToolDetailFieldState()
                if !field.loaded, var inline = prepared[kind], inline.loaded, !inline.text.isEmpty {
                    // 网络慢或所属设备离线时，已到达的字段仍然可读。
                    inline.loading = field.loading
                    inline.error = field.error
                    prepared[kind] = inline
                    continue
                }
                var text = source == .input && completeInput != nil ? fields.parameters : field.text
                if source == .output, let completeOutput {
                    var copy = part; copy.output = completeOutput; text = displayOutput(copy)
                }
                prepared[kind] = .init(text: text, loading: field.loading, hasMore: field.hasMore,
                    loaded: field.loaded, error: field.error, sourceBytesRead: Int(clamping: field.sourceBytesRead),
                    totalBytes: Int(clamping: field.totalBytes), retainedFromOffset: Int(clamping: field.retainedFromOffset),
                    invalidUTF8: field.containsInvalidUtf8, rawBase64Pages: field.rawBase64Pages)
            }
        }
        let name = part.tool == "commandExecution" ? "shell" : (part.tool ?? "工具")
        // Only complete arguments can be copied. Never copy a bounded preview
        // or append workdir and execution options to the shell command.
        var command: String?
        if ["shell","exec_command","commandExecution"].contains(part.tool ?? ""),
           let original = completeInput ?? part.input, !original.isEmpty {
            if let args = try? JSONSerialization.jsonObject(with: Data(original.utf8)) as? [String:Any] {
                command = args["cmd"] as? String ?? args["command"] as? String
            } else { command = original }
        }
        return ConversationMessagePresentation.Tool(partID: part.id, name: name,
            status: failed ? "失败" : state == "completed" ? "已完成" : running ? "运行中"
                : state == "declined" ? "已拒绝"
                : state == "pending" ? "等待授权" : ["canceled", "cancelled"].contains(state) ? "已取消" : "状态未知",
            running: running, failed: failed, pending: state == "pending", completed: state == "completed" && !failed,
            directoryIsRequested: fields.directoryIsRequested, fields: prepared, sourceRevision: part.toolDetailIdentity, command: command)
    }

    static func prepareMedia(path: String, type: String, name: String? = nil,
                             mime: String? = nil) -> ConversationMessagePresentation.Media {
        let file = URL(fileURLWithPath: path)
        let info = try? file.resourceValues(forKeys: [.isRegularFileKey, .fileSizeKey])
        return .init(kind: .init(rawValue: type) ?? .file,
            state: info?.isRegularFile == true && (info?.fileSize ?? 0) > 0 ? .ready : .failed,
            path: file.path, name: name ?? file.lastPathComponent, mimeType: mime ?? "",
            bytes: info?.fileSize.map(Int64.init), error: info?.isRegularFile == true ? nil : "文件已移动或不可读取")
    }

    static func mediaArtifact(_ part: AIPart, workspace: String) -> AIAgentMediaArtifact? {
        if part.kind == "tool", let url = AIAssistantPhotoArtifactPolicy.photoURL(
            tool: part.tool, state: part.state, output: part.output, workspacePath: workspace) {
            return .init(id: part.id, filePath: url.path, type: "image", caption: "",
                         sourceTaskID: nil, sourceTool: nil, outputJSON: part.output ?? "")
        }
        guard part.kind == "tool", part.tool == "agent_send_media", part.state == "completed",
              let output = part.output?.data(using: .utf8),
              let object = (try? JSONSerialization.jsonObject(with: output)) as? [String: Any],
              object["delivery"] as? String == "current_ai_session", let path = object["path"] as? String,
              let type = object["type"] as? String, ["image", "video", "audio"].contains(type),
              let mime = object["mime_type"] as? String, mime.hasPrefix(type + "/"),
              let url = AIAssistantPathPolicy.resolve(path, workspacePath: workspace) else { return nil }
        let provenance = type == "video" ? MaiVideoCircleClient.inspectCompletedCard(outputJSON: part.output ?? "") : nil
        return .init(id: part.id, filePath: url.path, type: type, caption: object["caption"] as? String ?? "",
                     sourceTaskID: provenance?.sourceTaskId, sourceTool: provenance?.sourceTool, outputJSON: part.output ?? "")
    }

    private static func displayOutput(_ part: AIPart) -> String {
        guard ["exec_command", "write_stdin", "shell"].contains(part.tool ?? ""),
              let data = part.output?.data(using: .utf8),
              let value = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              let output = value["output"] as? String else { return part.output ?? "" }
        return output
    }

    private static func generatedPDF(_ part: AIPart, workspace: String) -> AIAssistantFileArtifact? {
        guard part.tool == "generate_pdf", part.state == "completed", let output = part.output else { return nil }
        var path: String?
        if let data = output.data(using: .utf8),
           let value = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
           value["mime_type"] as? String == "application/pdf",
           let candidate = value["path"] as? String, candidate.lowercased().hasSuffix(".pdf") { path = candidate }
        if path == nil, output.hasPrefix("Created "), output.hasSuffix(" bytes)."),
           let end = output.range(of: " (", options: .backwards)?.lowerBound {
            let start = output.index(output.startIndex, offsetBy: 8)
            if end > start {
                let candidate = String(output[start..<end])
                if candidate.lowercased().hasSuffix(".pdf") { path = candidate }
            }
        }
        guard let path, let url = AIAssistantPathPolicy.resolve(path, workspacePath: workspace),
              let handle = try? FileHandle(forReadingFrom: url) else { return nil }
        defer { try? handle.close() }
        guard (try? handle.read(upToCount: 5)) == Data("%PDF-".utf8),
              let size = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize, size >= 8,
              size <= 100 * 1024 * 1024 else { return nil }
        return .init(url: url, name: url.lastPathComponent, mimeType: "application/pdf", bytes: Int64(size), caption: "")
    }

    private static func diagnosticFile(_ part: AIPart, workspace: String) -> AIAssistantFileArtifact? {
        guard part.tool == "mobile_export_diagnostics", part.state == "completed",
              let data = part.output?.data(using: .utf8),
              let value = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              value["mime_type"] as? String == "text/plain", let path = value["path"] as? String,
              path == (path as NSString).lastPathComponent, path.hasPrefix("maichat-diagnostics-"),
              path.lowercased().hasSuffix(".txt"),
              let url = AIAssistantPathPolicy.resolve(path, workspacePath: workspace),
              let size = (try? url.resourceValues(forKeys: [.fileSizeKey]))?.fileSize,
              size > 0, size <= 20 * 1024 * 1024 else { return nil }
        return .init(url: url, name: url.lastPathComponent, mimeType: "text/plain", bytes: Int64(size), caption: "")
    }
    private static func seedanceStage(in toolParts: [AIPart]) -> (title: String, detail: String, failed: Bool)? {
        guard let part = toolParts.last(where: { $0.tool == "seedance_video" }),
              let inputText = part.input, let inputData = inputText.data(using: .utf8),
              let input = try? JSONSerialization.jsonObject(with: inputData) as? [String: Any]
        else { return nil }
        let action = input["action"] as? String ?? ""
        if part.state == "error" {
            return ("人物替换 · 当前阶段失败", part.error ?? "请查看工具详情后重试当前阶段", true)
        }
        var output: [String: Any] = [:]
        if let outputText = part.output, let data = outputText.data(using: .utf8) {
            output = (try? JSONSerialization.jsonObject(with: data) as? [String: Any]) ?? [:]
        }
        if action == "prepare" {
            if part.state == "running" {
                return ("人物替换 · 正在准备素材", "上传 OSS、登记 Ark 并等待 Active", false)
            }
            if output["status"] as? String == "processing" {
                let count = (output["pending_asset_ids"] as? [String])?.count ?? 0
                return ("人物替换 · 素材处理中", count > 0 ? "还有 \(count) 个素材等待 Active" :
                        "等待 Ark 完成素材预处理", false)
            }
            if output["status"] as? String == "ready" {
                return ("人物替换 · 素材已 Active", "下一步仅提交资产 ID，并等待付费确认", false)
            }
        }
        if action == "delegate" || action == "revise" {
            if part.state == "pending" {
                return ("人物替换 · 等待付费确认", "确认后才会提交 Seedance 生成任务", false)
            }
            let status = output["status"] as? String ?? ""
            if status == "queued" { return ("人物替换 · 云端排队中", "已保存任务 ID，不会重复提交", false) }
            if status == "running" { return ("人物替换 · 云端生成中", "生成完成后会自动下载", false) }
            if status == "succeeded" { return ("人物替换 · 已完成", "成片已下载到工作区", false) }
            return ("人物替换 · 正在提交", "使用已 Active 的资产 ID", false)
        }
        if action == "continue" {
            let status = output["status"] as? String ?? ""
            if status == "queued" { return ("人物替换 · 云端排队中", "正在等待供应商调度", false) }
            if status == "running" { return ("人物替换 · 云端生成中", "正在生成视频", false) }
            if status == "succeeded" { return ("人物替换 · 已完成", "成片已下载到工作区", false) }
        }
        return nil
    }

    private static func specialistFailureText(_ text: String) -> String? {
        if text.hasPrefix("Video task failed. ") {
            return "视频任务失败：" + String(text.dropFirst("Video task failed. ".count))
        }
        if text.hasPrefix("Image task failed. ") {
            return "图片任务失败：" + String(text.dropFirst("Image task failed. ".count))
        }
        if text.hasPrefix("Video task status unavailable. ") {
            return "视频状态查询失败，云端结果未确认：" +
                String(text.dropFirst("Video task status unavailable. ".count))
        }
        if text.hasPrefix("Image task status unavailable. ") {
            return "图片状态查询失败，云端结果未确认：" +
                String(text.dropFirst("Image task status unavailable. ".count))
        }
        if text.hasPrefix("Video output unavailable. ") {
            return "视频产物获取失败：" + String(text.dropFirst("Video output unavailable. ".count))
        }
        if text.hasPrefix("Image output unavailable. ") {
            return "图片产物获取失败：" + String(text.dropFirst("Image output unavailable. ".count))
        }
        return nil
    }

}

// Only seed the first layout of an older row. A later live update, downloaded
// file or answer still goes through the ordinary per-row preparation path.
struct AICreatorHistoryRows: Sendable {
    let owner: String
    let workspace: String
    private let rows: [String: (AIMessage, [AICreatorDisplayFragment])]

    func fragments(for message: AIMessage, owner: String, workspace: String) -> [AICreatorDisplayFragment]? {
        guard owner == self.owner, workspace == self.workspace,
              let row = rows[message.displayIdentity], row.0 == message else { return nil }
        return row.1
    }

    static func prepare(_ messages: [AIMessage], owner: String, workspace: String) async throws -> Self {
        let batch = try await RemoteIMBackgroundWork.metadata {
            var rows: [String: (AIMessage, [AICreatorDisplayFragment])] = [:]
            let timeline = AIAssistantModel.questionDisplayTimeline(messages)
            for message in timeline {
                let fragments = AICreatorMessageProjection.prepare(message, workspace: workspace, downloaded: [:])
                rows[message.displayIdentity] = (message, fragments)
            }
            return Self(owner: owner, workspace: workspace, rows: rows)
        }
        // Prime the same cache that MarkdownLikeText consults on its first pass.
        let texts = batch.rows.values.flatMap { $0.1.map(\.value.text) }.filter { !$0.isEmpty }
        if !texts.isEmpty { try await MarkdownPreparation.prepare(texts) }
        return batch
    }
}
