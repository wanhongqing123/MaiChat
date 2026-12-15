// Display-only values shared by IM and Creator. No SDK envelope is synthesized,
// and none of these identities grants a backend or transport capability.
import Foundation

public struct ConversationMessagePresentation: Identifiable, Equatable, Sendable {
    public enum Content: Equatable, Sendable {
        case text
        case media(Media)
        case tool(Tool)
        case permission(Permission)
        case activity(Activity)
    }

    public struct Quote: Equatable, Sendable {
        public let targetID: String
        public let sender: String
        public let digest: String
        public init(targetID: String, sender: String, digest: String) {
            self.targetID = targetID; self.sender = sender; self.digest = digest
        }
    }

    public struct Media: Equatable, Sendable {
        public enum Kind: String, Equatable, Sendable { case image, video, audio, file }
        public enum State: String, Equatable, Sendable { case pending, ready, failed }
        public var kind: Kind
        public var state: State
        public var path: String
        public var name: String
        public var mimeType: String
        public var bytes: Int64?
        public var width: Int?
        public var height: Int?
        public var durationSeconds: Int?
        public var coverPath: String?
        public var captionAbove: Bool
        public var error: String?
        public init(kind: Kind, state: State, path: String = "", name: String = "", mimeType: String = "",
                    bytes: Int64? = nil, width: Int? = nil, height: Int? = nil,
                    durationSeconds: Int? = nil, coverPath: String? = nil,
                    captionAbove: Bool = false, error: String? = nil) {
            self.kind = kind; self.state = state; self.path = path; self.name = name; self.mimeType = mimeType
            self.bytes = bytes; self.width = width; self.height = height; self.durationSeconds = durationSeconds
            self.coverPath = coverPath; self.captionAbove = captionAbove; self.error = error
        }
    }

    public struct Tool: Equatable, Sendable {
        public enum FieldKind: String, CaseIterable, Equatable, Sendable {
            case input, workingDirectory, output, error
            public var title: String {
                switch self { case .input: "参数"; case .workingDirectory: "工作目录"; case .output: "输出"; case .error: "错误" }
            }
        }
        public struct Field: Equatable, Sendable {
            public var text: String
            public var loading: Bool
            public var hasMore: Bool
            public var loaded: Bool
            public var error: String?
            public var sourceBytesRead: Int
            public var totalBytes: Int
            public var retainedFromOffset: Int
            public var invalidUTF8: Bool
            public var rawBase64Pages: [String]
            public init(text: String = "", loading: Bool = false, hasMore: Bool = false, loaded: Bool = true,
                        error: String? = nil, sourceBytesRead: Int = 0, totalBytes: Int = 0,
                        retainedFromOffset: Int = 0, invalidUTF8: Bool = false, rawBase64Pages: [String] = []) {
                self.text = text; self.loading = loading; self.hasMore = hasMore; self.loaded = loaded
                self.error = error; self.sourceBytesRead = sourceBytesRead; self.totalBytes = totalBytes
                self.retainedFromOffset = retainedFromOffset; self.invalidUTF8 = invalidUTF8
                self.rawBase64Pages = rawBase64Pages
            }
        }
        public var partID: String
        public var name: String
        public var status: String
        public var running: Bool
        public var failed: Bool
        public var pending: Bool
        public var completed: Bool
        public var incomplete: Bool
        public var truncated: Bool
        public var metadata: String
        public var directoryIsRequested: Bool
        public var fields: [FieldKind: Field]
        // Only the captured IM source uses local display pages. Core field
        // continuation remains owned by its actual backend and revision cursor.
        public var capturedOutputPages: [String]
        // A short, owner-provided label. The full command is a paged field.
        public var commandPreview: String? = nil
        public var sourceRevision: String
        public init(partID: String, name: String, status: String, running: Bool = false,
                    failed: Bool = false, pending: Bool = false, completed: Bool = false,
                    incomplete: Bool = false, truncated: Bool = false, metadata: String = "",
                    directoryIsRequested: Bool = false, fields: [FieldKind: Field] = [:],
                    capturedOutputPages: [String] = [], sourceRevision: String = "") {
            self.partID = partID; self.name = name; self.status = status; self.running = running
            self.failed = failed; self.pending = pending; self.completed = completed
            self.incomplete = incomplete; self.truncated = truncated; self.metadata = metadata
            self.directoryIsRequested = directoryIsRequested; self.fields = fields
            self.capturedOutputPages = capturedOutputPages; self.sourceRevision = sourceRevision
        }
    }

    public struct Permission: Equatable, Sendable {
        public enum State: Equatable, Sendable { case available, sending, sent, resolved, declined }
        public struct Choice: Identifiable, Equatable, Sendable {
            public enum Kind: Equatable, Sendable { case approve, remember, reject }
            public let id: String
            public let title: String
            public let kind: Kind
            public init(id: String, title: String, kind: Kind) { self.id = id; self.title = title; self.kind = kind }
        }
        public let targetID: String
        public var choices: [Choice]
        public var state: State
        public var title: String
        public var summary: String
        public var request: String
        public var details: String
        public var rawInput: String
        public var rawTitle: String
        public init(targetID: String, choices: [Choice], state: State = .available,
                    title: String = "", summary: String = "", request: String = "", details: String = "",
                    rawInput: String = "", rawTitle: String = "查看完整参数") {
            self.targetID = targetID; self.choices = choices; self.state = state; self.title = title
            self.summary = summary; self.request = request; self.details = details
            self.rawInput = rawInput; self.rawTitle = rawTitle
        }
    }

    public struct Activity: Equatable, Sendable {
        public let text: String
        public let busy: Bool
        public let failed: Bool
        public init(text: String, busy: Bool = false, failed: Bool = false) {
            self.text = text; self.busy = busy; self.failed = failed
        }
    }

    public let id: String
    public let messageID: String
    public var outgoing: Bool
    public var text: String
    public var originalText: String
    public var selectionText: String?
    public var timestamp: String?
    public var quote: Quote?
    public var content: Content
    public var deliveryFailed: Bool
    public var permission: Permission?
    public init(id: String, messageID: String, outgoing: Bool, text: String = "", originalText: String = "",
                timestamp: String? = nil, quote: Quote? = nil, content: Content = .text,
                deliveryFailed: Bool = false, permission: Permission? = nil, selectionText: String? = nil) {
        self.id = id; self.messageID = messageID; self.outgoing = outgoing; self.text = text
        self.originalText = originalText; self.timestamp = timestamp; self.quote = quote
        self.selectionText = selectionText
        self.content = content; self.deliveryFailed = deliveryFailed; self.permission = permission
    }
}

// Captured IM output has no backend cursor. This display-only partition runs
// during source preparation; it neither truncates nor rewrites retained text.
public enum ConversationCapturedOutput {
    public static func pages(_ output: String) -> [String] {
        guard !output.isEmpty else { return [] }
        var pages: [String] = []
        var start = output.startIndex
        var cursor = start
        var characters = 0, lines = 0
        while cursor < output.endIndex {
            let character = output[cursor]
            cursor = output.index(after: cursor)
            characters += 1
            if character == "\n" || character == "\r\n" { lines += 1 }
            if characters >= 1200 || lines >= 12 {
                pages.append(String(output[start..<cursor]))
                start = cursor; characters = 0; lines = 0
            }
        }
        if start < output.endIndex { pages.append(String(output[start...])) }
        return pages
    }
}
