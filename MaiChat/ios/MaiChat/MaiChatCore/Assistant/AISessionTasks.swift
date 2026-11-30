// 文件作用：任务普通接口的有界类型、分页和编辑契约；不创建调度器、不调用模型。
import Foundation

public enum AISessionTaskError: LocalizedError, Sendable {
    case invalid(String)
    public var errorDescription: String? {
        switch self { case .invalid(let text): return text }
    }
}

public enum AISessionTaskAction: String, Codable, Sendable {
    case list = "session_task_list", get = "session_task_get"
    case create = "session_task_create", update = "session_task_update", cancel = "session_task_cancel"
}

// 保留 JSON 的布尔、字符串和数值类型；跨 actor 只传递 Data/这些 Sendable 值。
public indirect enum AISessionTaskValue: Codable, Sendable, Equatable {
    case string(String), integer(Int64), number(Double), bool(Bool)
    case array([AISessionTaskValue]), object([String: AISessionTaskValue]), null

    public init(from decoder: Decoder) throws {
        let c = try decoder.singleValueContainer()
        if c.decodeNil() { self = .null }
        else if let v = try? c.decode(Bool.self) { self = .bool(v) }
        else if let v = try? c.decode(Int64.self) { self = .integer(v) }
        else if let v = try? c.decode(Double.self) { self = .number(v) }
        else if let v = try? c.decode(String.self) { self = .string(v) }
        else if let v = try? c.decode([String: Self].self) { self = .object(v) }
        else { self = .array(try c.decode([Self].self)) }
    }
    public func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        switch self {
        case .string(let v): try c.encode(v)
        case .integer(let v): try c.encode(v)
        case .number(let v): try c.encode(v)
        case .bool(let v): try c.encode(v)
        case .array(let v): try c.encode(v)
        case .object(let v): try c.encode(v)
        case .null: try c.encodeNil()
        }
    }
    public var string: String? { if case .string(let v) = self { return v }; return nil }
    public var integer: Int64? { if case .integer(let v) = self { return v }; return nil }
}

public struct AISessionTaskRequest: Sendable, Equatable {
    public let action: AISessionTaskAction
    public let requestID: String
    public let fields: [String: AISessionTaskValue]
    public init(action: AISessionTaskAction, requestID: String,
                fields: [String: AISessionTaskValue] = [:]) throws {
        guard Self.validIdentity(requestID),
              Set(fields.keys).isDisjoint(with: ["op", "action", "session", "requestId"]) else {
            throw AISessionTaskError.invalid("任务请求编号或参数无效")
        }
        self.action = action; self.requestID = requestID; self.fields = fields
    }
    public static func validIdentity(_ value: String) -> Bool {
        !value.isEmpty && value.utf8.count <= 128 && value.utf8.allSatisfy {
            (48...57).contains($0) || (65...90).contains($0) || (97...122).contains($0) || $0 == 45 || $0 == 95
        }
    }
    public static func decodePayload(from decoder: Decoder) throws -> Self {
        var values = try [String: AISessionTaskValue](from: decoder)
        guard let name = values.removeValue(forKey: "action")?.string,
              let action = AISessionTaskAction(rawValue: name),
              let id = values.removeValue(forKey: "requestId")?.string else {
            throw AISessionTaskError.invalid("所属设备收到无效任务请求")
        }
        return try Self(action: action, requestID: id, fields: values)
    }
    private func encoded(_ values: [String: AISessionTaskValue]) throws -> Data {
        let encoder = JSONEncoder(); encoder.outputFormatting = [.sortedKeys]
        let data = try encoder.encode(values)
        guard data.count < 64 * 1024 else { throw AISessionTaskError.invalid("任务请求过长") }
        return data
    }
    public func payloadData() throws -> Data {
        var values = fields; values["action"] = .string(action.rawValue); values["requestId"] = .string(requestID)
        return try encoded(values)
    }
    public func nativeData(sessionID: String) throws -> Data {
        guard Self.validIdentity(sessionID) else { throw AISessionTaskError.invalid("请先选择有效会话") }
        var values = fields; values["op"] = .string(action.rawValue)
        values["session"] = .string(sessionID); values["requestId"] = .string(requestID)
        return try encoded(values)
    }
    // 用于稳定业务重试编号；字段排序固定，编号自身不参与 payload 身份。
    public static func fingerprint(action: AISessionTaskAction, fields: [String: AISessionTaskValue]) throws -> Data {
        try Self(action: action, requestID: "fingerprint", fields: fields).payloadData()
    }
}

public struct AISessionTaskOwner: Identifiable, Sendable, Equatable {
    public let accountID: String
    public let sessionID: String
    public let slot: String
    public let loginSessionID: String
    public let selectionGeneration: Int
    public let submissionGeneration: Int
    public let displayName: String
    public var isRemote: Bool { !slot.isEmpty }
    public var id: String {
        [accountID, sessionID, slot, loginSessionID, String(selectionGeneration), String(submissionGeneration)]
            .joined(separator: "|")
    }
    public init(accountID: String, sessionID: String, slot: String, loginSessionID: String,
                selectionGeneration: Int, submissionGeneration: Int, displayName: String) {
        self.accountID = accountID; self.sessionID = sessionID; self.slot = slot
        self.loginSessionID = loginSessionID; self.selectionGeneration = selectionGeneration
        self.submissionGeneration = submissionGeneration; self.displayName = displayName
    }
}

public struct AISessionTaskSummary: Codable, Sendable, Equatable, Identifiable {
    public var id: String { taskID }
    public let taskID: String
    public let title: String
    public let status: String
    public let revision: Int64
    public let executeAtMs: Int64
    public let repeatSeconds: Int64
    public let lastFinishedMs: Int64
    public let lastOutcome: String
    public let error: String
    public let errorTruncated: Bool
    public let messageID: String
    public var canEdit: Bool { status == "scheduled" }
    public var statusText: String {
        switch status {
        case "scheduled": return "等待执行"
        case "started": return "正在执行"
        case "completed": return "已完成"
        case "failed": return "失败"
        case "uncertain": return "执行结果待确认"
        case "missed": return "已错过"
        case "canceled": return "已取消"
        default: return "状态未知"
        }
    }
    public var intervalText: String {
        if repeatSeconds == 0 { return "一次性" }
        if repeatSeconds % 86400 == 0 { return "每 \(repeatSeconds / 86400) 天（固定间隔）" }
        if repeatSeconds % 3600 == 0 { return "每 \(repeatSeconds / 3600) 小时" }
        if repeatSeconds % 60 == 0 { return "每 \(repeatSeconds / 60) 分钟" }
        return "每 \(repeatSeconds) 秒"
    }
    public var isValid: Bool {
        AISessionTaskRequest.validIdentity(taskID) && !title.isEmpty && title.utf8.count <= 240 && revision > 0 &&
        revision <= 9_007_199_254_740_991 && executeAtMs > 0 && executeAtMs <= 9_007_199_254_740_991 &&
        (repeatSeconds == 0 || (60...31_622_400).contains(repeatSeconds)) && lastFinishedMs >= 0 &&
        lastFinishedMs <= 9_007_199_254_740_991 &&
        error.utf8.count <= 4096
    }
    enum CodingKeys: String, CodingKey {
        case taskID = "task_id", title, status, revision
        case executeAtMs = "execute_at_utc_ms", repeatSeconds = "repeat_interval_seconds"
        case lastFinishedMs = "last_finished_at_utc_ms", lastOutcome = "last_outcome"
        case error, errorTruncated = "error_truncated", messageID = "message_id"
    }
}

public struct AISessionTaskResponse: Codable, Sendable {
    public let ok: Bool
    public let sessionID: String
    public let requestID: String
    public let error: String?
    public let errorCode: String?
    public let task: AISessionTaskSummary?
    public let canceledTaskID: String?
    public let status: String?
    public let tasks: [AISessionTaskSummary]?
    public let total: Int?
    public let offset: Int?
    public let nextOffset: Int?
    public let hasMore: Bool?
    public let instructionBase64: String?
    public let instructionOffset: Int?
    public let instructionTotal: Int?
    public let nextInstructionOffset: Int?
    public let complete: Bool?
    public static func decode(_ data: Data, request: AISessionTaskRequest,
                              sessionID: String) throws -> Self {
        guard data.count < 48 * 1024 else { throw AISessionTaskError.invalid("任务回执过长") }
        return try JSONDecoder().decode(Self.self, from: data).validated(request: request, sessionID: sessionID)
    }
    public func validated(request: AISessionTaskRequest, sessionID: String) throws -> Self {
        let value = self
        guard value.sessionID == sessionID, value.requestID == request.requestID else {
            throw AISessionTaskError.invalid("任务回执不属于当前请求")
        }
        if !value.ok { throw AISessionTaskError.invalid(value.error ?? "所属设备未完成任务操作") }
        guard value.task?.isValid != false, value.tasks?.allSatisfy(\.isValid) != false else {
            throw AISessionTaskError.invalid("所属设备返回了无效任务信息")
        }
        switch request.action {
        case .list:
            let requestedOffset = Int(request.fields["offset"]?.integer ?? 0)
            // 普通 ABI 只有 tasks/has_more/next_offset；不要求它未声明的 total/offset 回显。
            guard let rows = value.tasks, rows.count <= Int(request.fields["limit"]?.integer ?? 10),
                  rows.count <= 50, let more = value.hasMore, let next = value.nextOffset,
                  more ? (!rows.isEmpty && next == requestedOffset + rows.count && next < 200) : next == 0 else {
                throw AISessionTaskError.invalid("任务列表分页信息无效")
            }
        case .get, .create, .update:
            guard value.task != nil else { throw AISessionTaskError.invalid("任务回执缺少详情") }
            if request.action != .create {
                guard value.task?.taskID == request.fields["task_id"]?.string else {
                    throw AISessionTaskError.invalid("任务回执编号不匹配")
                }
            }
            if request.action == .get {
                guard value.instructionOffset == Int(request.fields["instruction_offset_bytes"]?.integer ?? 0),
                      request.fields["expected_revision"]?.integer == nil ||
                        value.task?.revision == request.fields["expected_revision"]?.integer else {
                    throw AISessionTaskError.invalid("任务分页版本或位置不匹配")
                }
            }
        case .cancel:
            guard value.canceledTaskID == request.fields["task_id"]?.string, value.status == "canceled" else {
                throw AISessionTaskError.invalid("取消任务回执不匹配")
            }
        }
        return value
    }
    enum CodingKeys: String, CodingKey {
        case ok, error, errorCode, task, tasks, total, offset, complete
        case canceledTaskID = "task_id", status
        case sessionID = "session_id", requestID = "requestId", nextOffset = "next_offset", hasMore = "has_more"
        case instructionBase64 = "instruction_base64", instructionOffset = "instruction_offset_bytes"
        case instructionTotal = "instruction_total_bytes", nextInstructionOffset = "next_offset_bytes"
    }
}

// 单次详情读取只在完整且同 revision 时发布文本；每页可能把一个 UTF-8 字符切在中间。
public struct AISessionTaskInstructionPages: Sendable {
    public let taskID: String
    public let revision: Int64
    private var bytes = Data()
    private var total: Int?
    public private(set) var isComplete = false
    public var nextOffset: Int { bytes.count }
    public init(taskID: String, revision: Int64) { self.taskID = taskID; self.revision = revision }
    public mutating func append(_ page: AISessionTaskResponse) throws {
        guard page.ok, !isComplete, page.task?.taskID == taskID, page.task?.revision == revision,
              let offset = page.instructionOffset, offset == bytes.count,
              let expected = page.instructionTotal, (0...16384).contains(expected),
              total == nil || total == expected, let encoded = page.instructionBase64,
              let chunk = Data(base64Encoded: encoded), chunk.count <= 4096,
              bytes.count + chunk.count <= expected, let complete = page.complete,
              let next = page.nextInstructionOffset else { throw AISessionTaskError.invalid("任务内容已变化，请重新读取") }
        let count = bytes.count + chunk.count
        guard complete ? (next == 0 && count == expected) : (!chunk.isEmpty && next == count && count < expected)
        else { throw AISessionTaskError.invalid("任务内容分页不完整") }
        bytes.append(chunk); total = expected; isComplete = complete
    }
    public func text() throws -> String {
        guard isComplete, let text = String(data: bytes, encoding: .utf8) else {
            throw AISessionTaskError.invalid("任务内容尚未完整读取或不是有效 UTF-8")
        }
        return text
    }
}

public struct AISessionTaskRetryIdentity: Sendable {
    private var payload: Data?
    private var identifier = ""
    public init() {}
    public mutating func requestID(for fingerprint: Data) -> String {
        if payload != fingerprint { payload = fingerprint; identifier = "ios-task-" + UUID().uuidString }
        return identifier
    }
}

// 超时/transport error 绑定每次发送；有效的同业务请求回执可结算同 ID 的最新重试。
public struct AISessionTaskAttemptFence: Sendable {
    public let owner: AISessionTaskOwner
    public let requestID: String
    public let attempt: UUID
    public init(owner: AISessionTaskOwner, requestID: String, attempt: UUID = UUID()) {
        self.owner = owner; self.requestID = requestID; self.attempt = attempt
    }
    public func acceptsFailure(attempt: UUID) -> Bool { self.attempt == attempt }
    public func acceptsReceipt(currentOwner: AISessionTaskOwner?, slot: String, login: String,
                               session: String, requestID: String) -> Bool {
        currentOwner?.id == owner.id && owner.slot == slot && owner.loginSessionID == login &&
        owner.sessionID == session && self.requestID == requestID
    }
}

public enum AISessionTaskEditing {
    public static func fields(original: AISessionTaskSummary?, originalInstruction: String?,
                              title: String, instruction: String, executeAtMs: Int64,
                              repeatSeconds: Int64) throws -> [String: AISessionTaskValue] {
        guard !title.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty, title.utf8.count <= 240,
              !instruction.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              instruction.utf8.count <= 16384,
              repeatSeconds == 0 || (60...31_622_400).contains(repeatSeconds) else {
            throw AISessionTaskError.invalid("标题最多 240 字节，内容最多 16 KiB；重复间隔为 0 或 60–31622400 秒")
        }
        var result: [String: AISessionTaskValue] = [:]
        if let original { result["task_id"] = .string(original.taskID); result["expected_revision"] = .integer(original.revision) }
        if title != original?.title { result["title"] = .string(title) }
        let normalized = instruction.replacingOccurrences(of: "\r\n", with: "\n")
        if normalized != originalInstruction?.replacingOccurrences(of: "\r\n", with: "\n") {
            let usesCRLF = originalInstruction?.contains("\r\n") == true &&
                originalInstruction?.replacingOccurrences(of: "\r\n", with: "").contains("\n") == false
            result["instruction"] = .string(usesCRLF ? normalized.replacingOccurrences(of: "\n", with: "\r\n") : instruction)
        }
        if executeAtMs != original?.executeAtMs { result["execute_at_utc_ms"] = .integer(executeAtMs) }
        if repeatSeconds != original?.repeatSeconds { result["repeat_interval_seconds"] = .integer(repeatSeconds) }
        return result
    }
    public static func hasChanges(_ fields: [String: AISessionTaskValue]) -> Bool {
        !Set(fields.keys).subtracting(["task_id", "expected_revision"]).isEmpty
    }
}
