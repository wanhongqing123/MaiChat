// 文件作用：保存发送队列的文本、引用和媒体描述；文件仍在原工作区，不把媒体字节写进队列。
import Foundation
import MaiChatCore

struct AIOutgoingMessagePayload: Codable, Sendable {
    struct RemoteOwner: Codable, Sendable {
        let slot: String
        let login: String
        let session: String
        // Bind queued input to the room advertised at composition time.
        var sessionEpoch: String? = nil
    }

    struct File: Codable, Sendable {
        struct Archive: Codable, Sendable {
            let ownerSessionID: String
            let batchID: String
            let referenceID: String
            let frameID: String
            let capturedAtMS: Int64
            let elapsedMS: Int64
            let sizeBytes: Int64
            let width: Int
            let height: Int

            init(_ reference: AIMobileScreenArchiveReference) {
                ownerSessionID = reference.context.ownerSessionID
                batchID = reference.context.batchID
                referenceID = reference.referenceID
                frameID = reference.frame.id
                capturedAtMS = reference.frame.capturedAtMS
                elapsedMS = reference.frame.elapsedMS
                sizeBytes = reference.frame.sizeBytes
                width = reference.frame.width
                height = reference.frame.height
            }
        }

        let path: String
        let mimeType: String
        let isImage: Bool
        let archive: Archive?
        // Optional for existing queues and audio documents. Never forwarded
        // as a path or as metadata for a different remote attachment.
        let voiceSeconds: Int?

        init(_ file: AIImportedFile) {
            path = file.relativePath
            mimeType = file.mimeType
            isImage = file.isImage
            voiceSeconds = file.voiceSeconds
            archive = file.archiveReference.map(Archive.init)
        }

        func imported(workspace: String) throws -> AIImportedFile {
            guard !path.isEmpty, !(path as NSString).isAbsolutePath, !path.contains("\0"),
                  let source = AIAssistantPathPolicy.resolve(path, workspacePath: workspace) else {
                throw AIBackendError(message: "排队附件路径无效")
            }
            let reference: AIMobileScreenArchiveReference?
            if let archive {
                let context = AIMobileScreenArchiveContext(workspace: URL(fileURLWithPath: workspace),
                    ownerSessionID: archive.ownerSessionID, batchID: archive.batchID)
                let frame = AIMobileScreenArchiveFrame(id: archive.frameID, batchID: archive.batchID,
                    capturedAtMS: archive.capturedAtMS, elapsedMS: archive.elapsedMS,
                    sizeBytes: archive.sizeBytes, width: archive.width, height: archive.height, path: path)
                reference = AIMobileScreenArchiveReference(context: context, frame: frame,
                    referenceID: archive.referenceID, fileURL: source)
            } else { reference = nil }
            var file = AIImportedFile(relativePath: path, mimeType: mimeType,
                                      isImage: isImage, archiveReference: reference)
            file.voiceSeconds = voiceSeconds
            return file
        }
    }

    let text: String
    let quotedMessageID: String
    var files: [File]
    let localSession: String
    let emptyDraftToken: UUID?
    let remote: RemoteOwner?
    // 旧 outbox 无此可选字段仍可解码；问题编号在点击时固定，不在派发时重新选择问题。
    var questionID: String? = nil
    var question: AIQuestion? = nil
    // 派发前持久化稳定服务器附件引用；未知回执重试不重新上传或更改原请求。
    var remoteAttachmentIDs: [String] = []
    var archivePinsPrepared = false

    func importedFiles(workspace: String) throws -> [AIImportedFile] {
        try files.map { try $0.imported(workspace: workspace) }
    }
}

struct AIOutgoingMessageRow: Identifiable {
    let entry: AIOutgoingMessageQueueEntry
    let payload: AIOutgoingMessagePayload
    let allowsRetry: Bool
    var automaticRetryAttempt = 0
    // Only paths validated against this outbox's workspace, never peer paths.
    var localURLs: [String: URL] = [:]
    var id: UUID { entry.id }
    var sentMillis: Int64 { Int64(entry.createdAt.timeIntervalSince1970 * 1000) }
    // Automatic retries are still active sends. Only a settled exception
    // needs a user-visible retry affordance.
    var showsDeliveryIssue: Bool {
        automaticRetryAttempt == 0 && (entry.state == .failed || entry.state == .unknown)
    }
}

// One display sequence for the history window and all unconfirmed inputs.
// Preserve the server order at equal times and the durable outbox sequence.
enum AICreatorTimelineItem: Identifiable {
    case message(AIMessage)
    case outgoing(AIOutgoingMessageRow)

    var id: String {
        switch self {
        case .message(let value): value.displayIdentity
        case .outgoing(let row): "outgoing-" + row.entry.requestID
        }
    }

    static func merge(_ history: [AIMessage], with pending: [AIOutgoingMessageRow]) -> [Self] {
        var result = [Self]()
        result.reserveCapacity(history.count + pending.count)
        var cursor = 0
        for message in history {
            let time = message.displayTime ?? message.created
            while cursor < pending.count && pending[cursor].sentMillis < time {
                result.append(.outgoing(pending[cursor]))
                cursor += 1
            }
            result.append(.message(message))
        }
        result.append(contentsOf: pending.dropFirst(cursor).map(Self.outgoing))
        return result
    }
}
