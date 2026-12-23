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

    static func list(device: String) -> Self {
        inputFrame(device, "catalog", "list", "sessions")
    }

    static func input(device: String, session: String, text: String) -> Self {
        inputFrame(device, session, "input", text)
    }

    private static func inputFrame(_ device: String, _ session: String, _ kind: String, _ text: String) -> Self {
        Self(ns: namespace, v: 1, id: UUID().uuidString.lowercased(), kind: kind, from: phone,
             to: Address(device: device, session: session), text: text, replyTo: nil)
    }

    static func validID(_ value: String) -> Bool {
        (1...96).contains(value.utf8.count) &&
            ![".", "..", "__proto__", "prototype", "constructor"].contains(value) &&
            value.utf8.allSatisfy { (48...57).contains($0) || (65...90).contains($0) ||
                (97...122).contains($0) || [95, 58, 64, 46, 45].contains($0) }
    }

    private var valid: Bool {
        guard ns == Self.namespace, v == 1, Self.validID(id),
              text.utf8.count <= 8000, !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              [from.device, from.session, to.device, to.session].allSatisfy(Self.validID)
        else { return false }
        let outgoing = from == Self.phone
        let remote = outgoing ? to : from
        guard !["owner", "inbox", "catalog"].contains(remote.device) else { return false }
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

    func encoded() throws -> Data {
        let encoder = JSONEncoder()
        encoder.outputFormatting = [.withoutEscapingSlashes]
        guard valid else { throw InvalidFrame() }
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
        guard frame.valid else { throw InvalidFrame() }
        return frame
    }

    struct InvalidFrame: LocalizedError {
        var errorDescription: String? { "MaiStudio 消息为空、过长或地址无效" }
    }
}
