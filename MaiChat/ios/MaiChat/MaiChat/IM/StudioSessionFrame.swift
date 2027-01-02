// 手机和 Electron 回环使用同一份协议。这里只解码手机方向的帧，
// SDK 发送者、所属设备和原始请求由收件箱在更新会话前核对。
import Foundation

struct StudioSessionFrame: Codable, Equatable, Sendable {
    struct Address: Codable, Equatable, Hashable, Sendable {
        let device: String
        let session: String
    }
    static let phone = Address(device: "owner", session: "inbox")
    static let namespace = "maistudio.session"
    let ns: String
    let v: Int
    let id: String
    let kind: String
    let from: Address
    let to: Address
    let text: String
    let replyTo: String?
    // Only the surrounding, authenticated frame is a delivery address.
    struct Event: Codable, Equatable, Sendable {
        let ns: String
        let v: Int
        let kind, sessionId, turnId, id: String
        var state: String?
        var seq: Int?
        struct Fragment: Codable, Equatable, Sendable { let index, count: Int }
        var fragment: Fragment?
    }
    var conversation: Event?
    // Optional display metadata on a session listing. Address and authorization
    // remain independent of the provider, including for unknown future values.
    var agent: String?
    // Independent of native request IDs and of the original chat input ID.
    var approvalId: String?

    static func list(device: String) -> Self {
        inputFrame(device, "catalog", "list", "sessions")
    }

    // An explicit retry must keep the envelope ID and both conversation IDs identical.
    static func input(device: String, session: String, text: String, id: String? = nil) -> Self {
        var frame = inputFrame(device, session, "input", text, id: id)
        frame.conversation = Event(ns:"mai.conversation", v:1, kind:"input", sessionId:session, turnId:frame.id, id:frame.id)
        return frame
    }

    private static func inputFrame(_ device: String, _ session: String, _ kind: String, _ text: String, id: String? = nil) -> Self {
        Self(ns: namespace, v: 1, id: id ?? UUID().uuidString.lowercased(), kind: kind, from: phone,
             to: Address(device: device, session: session), text: text, replyTo: nil)
    }

    static func validID(_ value: String) -> Bool {
        (1...96).contains(value.utf8.count) &&
            ![".", "..", "__proto__", "prototype", "constructor"].contains(value) &&
            value.utf8.allSatisfy { (48...57).contains($0) || (65...90).contains($0) ||
                (97...122).contains($0) || [95, 58, 64, 46, 45].contains($0) }
    }

    private func valid(attachment: StudioAttachment? = nil) -> Bool {
        let bare = kind == "input" && text.isEmpty && attachment != nil
        guard ns == Self.namespace, v == 1, Self.validID(id),
              text.utf8.count <= 8000, bare || !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              [from.device, from.session, to.device, to.session].allSatisfy(Self.validID)
        else { return false }
        let outgoing = from == Self.phone
        let remote = outgoing ? to : from
        guard !["owner", "inbox", "catalog"].contains(remote.device) else { return false }
        if kind == "approval_decision" {
            guard outgoing, remote.session != "catalog", attachment == nil, conversation == nil, agent == nil,
                  let replyTo, Self.validID(replyTo), !replyTo.hasPrefix("desktop-"),
                  let approvalId, UUID(uuidString:approvalId)?.uuidString.lowercased() == approvalId else { return false }
            return text == "allow_once" || text == "deny"
        }
        guard approvalId == nil else { return false }
        if let event = conversation {
            guard event.ns == "mai.conversation", event.v == 1, event.sessionId == remote.session,
                  event.turnId == (replyTo ?? id), Self.validID(event.id) else { return false }
            if kind == "progress" {
                guard let part = try? JSONSerialization.jsonObject(with: Data(text.utf8)) as? [String:Any]
                else { return false }
                if part["messageVersion"] != nil {
                    guard ["tool","message"].contains(event.kind), event.id == part["id"] as? String,
                          let seq = event.seq, seq == part["seq"] as? Int else { return false }
                } else if event.state != part["state"] as? String { return false }
            } else if event.kind != kind || event.id != id { return false }
        }
        if outgoing {
            return replyTo == nil && ((kind == "list" && remote.session == "catalog") ||
                (kind == "input" && remote.session != "catalog"))
        }
        guard to == Self.phone else { return false }
        if kind == "changed" { return remote.session == "catalog" && replyTo == nil }
        guard let replyTo, Self.validID(replyTo) else { return false }
        if kind == "end" { return remote.session == "catalog" }
        return remote.session != "catalog" && ["session", "receipt", "progress", "result", "error"].contains(kind)
    }

    // 只有通过校验的附件输入可以省略配文，纯文本解码仍然拒绝空消息。
    func encoded(attachment: StudioAttachment? = nil) throws -> Data {
        try attachment?.validate()
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.withoutEscapingSlashes]
        guard valid(attachment:attachment) else { throw InvalidFrame() }
        let bytes = try encoder.encode(self)
        guard bytes.count <= 10000 else { throw InvalidFrame() }
        return bytes
    }

    static func decode(_ data: Data) throws -> Self {
        guard data.count <= 10000, String(data: data, encoding: .utf8) != nil,
              let object = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              (object["from"] as? [String: Any])?.count == 2,
              (object["to"] as? [String: Any])?.count == 2,
              !(object["replyTo"] is NSNull)
        else { throw InvalidFrame() }
        let frame = try JSONDecoder().decode(Self.self, from: data)
        guard frame.valid() else { throw InvalidFrame() }
        return frame
    }

    struct InvalidFrame: LocalizedError {
        var errorDescription: String? { "MaiStudio 消息为空、过长或地址无效" }
    }
}

// IM v2 的可选附件描述。普通消息仍可没有这个字段。文件名只作显示，
// 接收方独立分配目录，并用真实 TIMFileElem 的长度、文件名复核。
struct StudioAttachment: Codable, Equatable, Sendable {
    static let imageVoiceLimit = 28 * 1024 * 1024
    static let fileLimit = 100 * 1024 * 1024
    let kind: String
    let name: String
    let size: Int

    func validate() throws {
        // Voice holds arrive as files. Do not apply the document limit to them.
        let recording = name.range(of: #"^studio-voice-[1-9][0-9]{0,3}s[.]m4a$"#, options: .regularExpression) != nil
        let maximum = kind == "image" || recording ? Self.imageVoiceLimit : Self.fileLimit
        guard (1...maximum).contains(size) else { throw StudioFileError.size }
        guard (1...180).contains(name.utf8.count), name != ".", name != "..",
              name == name.trimmingCharacters(in: .whitespacesAndNewlines),
              !name.hasSuffix("."), !name.contains(where: { "/\\:*?\"<>|".contains($0) }),
              !name.unicodeScalars.contains(where: { CharacterSet.controlCharacters.contains($0) ||
                  CharacterSet.newlines.contains($0) }),
              name.range(of: #"^(con|aux|nul|prn|com[1-9]|lpt[1-9])(\.|$)"#,
                         options: [.regularExpression, .caseInsensitive]) == nil
        else { throw StudioFileError.name }
        guard ["file", "image"].contains(kind) else { throw StudioFileError.invalid }
        if kind == "image", !["png", "jpg", "jpeg", "gif", "webp"].contains((name as NSString).pathExtension.lowercased()) {
            throw StudioFileError.image
        }
    }
}

enum StudioFileError: LocalizedError {
    case name, size, image, invalid, tooLong, download
    var errorDescription: String? {
        switch self {
        case .name: return "请使用安全的文件名，长度不超过 180 个 UTF-8 字节。"
        case .size: return "请选择非空附件。图片、语音上限 28 MB，文件、短视频上限 100 MB。"
        case .image: return "请选择 PNG、JPEG、GIF 或 WebP 原图，其他格式可以按文件发送。"
        case .invalid: return "附件信息无效或与文件不一致。"
        case .tooLong: return "附件信息超过 1000 字节，请缩短说明或文件名。"
        case .download: return "附件下载失败，请重试。"
        }
    }
}

// 文件元素只通过 cloudCustomData 寻址。附件不能伪装成自定义文本触发指令。
struct StudioFileEnvelope: Codable, Equatable, Sendable {
    let namespace: String
    let version: Int
    let origin: String
    let attachment: StudioAttachment
    let studio: StudioSessionFrame

    static func input(device: String, session: String, text: String, attachment: StudioAttachment, id: String? = nil) -> Self {
        return Self(namespace: "multi-ai-code", version: 2, origin: "human", attachment: attachment,
                    studio: .input(device: device, session: session,
                                   text: text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? "" : text, id: id))
    }

    private func validate() throws {
        try attachment.validate()
        guard namespace == "multi-ai-code", version == 2, studio.ns == StudioSessionFrame.namespace,
              studio.v == 1, StudioSessionFrame.validID(studio.id)
        else { throw StudioFileError.invalid }
        if origin == "human", studio.kind == "input" {
            _ = try studio.encoded(attachment:attachment)
        } else {
            guard origin == "machine", !studio.text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
                  studio.kind == "attachment", studio.to == .init(device: "owner", session: "inbox"),
                  StudioSessionFrame.validID(studio.from.device), StudioSessionFrame.validID(studio.from.session),
                  !["owner", "catalog", "inbox"].contains(studio.from.device), studio.from.session != "catalog",
                  studio.replyTo.map(StudioSessionFrame.validID) ?? true else { throw StudioFileError.invalid }
        }
    }

    func encoded() throws -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.withoutEscapingSlashes]
        let data = try encoder.encode(self)
        guard data.count <= 1000 else { throw StudioFileError.tooLong }
        try validate()
        return data
    }

    static func decode(_ data: Data) throws -> Self {
        guard data.count <= 1000, String(data: data, encoding: .utf8) != nil,
              let object = try JSONSerialization.jsonObject(with: data) as? [String: Any],
              let frame = object["studio"] as? [String: Any],
              (frame["from"] as? [String: Any])?.count == 2, (frame["to"] as? [String: Any])?.count == 2,
              !(frame["replyTo"] is NSNull) else { throw StudioFileError.invalid }
        let envelope = try JSONDecoder().decode(Self.self, from: data)
        try envelope.validate()
        return envelope
    }

    // 即使版本、地址或附件损坏，只要存在 studio 字段就由 Studio 独占。
    static func owns(_ data: Data) -> Bool {
        if let object = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
            return object.keys.contains("studio")
        }
        return data.range(of: Data("\"studio\"".utf8)) != nil
    }

    // 普通 v2 使用原来的 origin、引用、标题位置等字段，只增补可选的附件。
    static func adding(_ file: StudioAttachment, to metadata: Data) -> Data {
        guard (try? file.validate()) != nil,
              var value = try? JSONSerialization.jsonObject(with: metadata) as? [String: Any],
              value["studio"] == nil else { return metadata }
        value["attachment"] = ["kind": file.kind, "name": file.name, "size": file.size]
        guard let encoded = try? JSONSerialization.data(withJSONObject: value), encoded.count <= 1000 else { return metadata }
        return encoded
    }

    static func ordinary(_ data: Data?) -> StudioAttachment? {
        struct Metadata: Decodable {
            let namespace: String
            let version: Int
            let origin: String
            let attachment: StudioAttachment
        }
        guard let data, data.count <= 1000, !owns(data),
              let value = try? JSONDecoder().decode(Metadata.self, from: data),
              value.namespace == "multi-ai-code", value.version == 2,
              ["human", "machine"].contains(value.origin), (try? value.attachment.validate()) != nil else { return nil }
        return value.attachment
    }
}
