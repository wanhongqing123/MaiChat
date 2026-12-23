// swiftc -swift-version 6 MaiChat/IM/Studio{SessionFrame,Inbox}.swift scripts/test-studio-inbox.swift -o <temporary binary>
// No SDK or account network is started. Test exactly the same phone reducer as the App.
import Foundation

@main
@MainActor
struct StudioInboxTest {
    static func main() async throws {
        typealias Frame = StudioSessionFrame
        let inbox = StudioInbox()
        let peers = ["a", "b"].map {
            StudioRoster.Device(deviceId: $0, deviceName: "测试设备", platform: "mac",
                                imUserId: "im-" + $0, expires: 4_000_000_000_000)
        }
        let roster = StudioRoster(appId: "maistudio", ownerId: "account", human: "phone", devices: peers, mock: nil)
        try inbox.install(roster, owner: "account", login: "phone")
        var outgoing: [Frame] = []
        inbox.send = { login, peer, bytes in
            let p = try Frame.decode(bytes)
            precondition(login == "phone" && peer == "im-" + p.to.device && p.from == Frame.phone)
            outgoing.append(p)
        }
        func reply(_ f: Frame, _ kind: String, _ text: String, _ session: String,
                   sender: String? = nil, key: String? = nil) throws {
            let p = Frame(ns: Frame.namespace, v: 1, id: UUID().uuidString, kind: kind,
                          from: .init(device: f.to.device, session: session), to: Frame.phone,
                          text: text, replyTo: key ?? f.id)
            let wire = try p.encoded()
            inbox.receive(login: "phone", sender: sender ?? "im-" + f.to.device, frame: try Frame.decode(wire))
        }
        for device in peers {
            inbox.list(device.id)
            await Task.yield()
            let request = try require(outgoing.last)
            precondition(request.to.session == "catalog" && request.to.device == device.id)
            try reply(request, "session", "旧目录", "stale", key: "unrelated")
            try reply(request, "session", "测试", "s1")
            precondition(inbox.sessions[device.id] == nil)
            try reply(request, "end", "sessions", "catalog")
            precondition(inbox.sessions[device.id] == ["s1":"测试"])
        }
        let text = "第一行\n第二行 🇨🇳\n\n原样保留"
        let a = Frame.Address(device: "a", session: "s1")
        let b = Frame.Address(device: "b", session: "s1")
        try await inbox.input(a, text: text)
        let input = try require(outgoing.last)
        precondition(input.text == text)
        try await inbox.input(b, text: "另一台")
        try reply(input, "result", "错误身份", "s1", sender: "im-b")
        try reply(input, "error", "错误会话", "s2")
        try reply(input, "error", "未知请求", "s1", key: "other")
        precondition(inbox.turns[a]?.first?.response == nil)
        try reply(input, "receipt", "ok", "s1")
        precondition(inbox.turns[a]?.first?.status == "已接收")
        try reply(input, "progress", #"{"state":"approval"}"#, "s1")
        precondition(inbox.turns[a]?.first?.status == "请在电脑上审批")
        try reply(input, "result", text, "s1")
        try reply(input, "progress", #"{"state":"running"}"#, "s1")
        try reply(input, "error", "重复", "s1")
        precondition(inbox.turns[a]?.first?.response == text && inbox.turns[a]?.first?.status == "已完成")
        precondition(inbox.unread[a] == 1 && inbox.unread[b] == nil && inbox.turns[b]?.first?.response == nil)
        inbox.reading(a)
        precondition(inbox.unread.isEmpty)
        let invalid = Frame.input(device: "a", session: "s1", text: String(repeating: "测", count: 2700))
        precondition((try? invalid.encoded()) == nil)
        precondition((try? Frame.list(device: "owner").encoded()) == nil)
        precondition((try? Frame.decode(Data(repeating: 0, count: 10001))) == nil)
        inbox.reset()
        precondition(inbox.turns.isEmpty && inbox.devices.isEmpty && inbox.sessions.isEmpty)
        print("Studio inbox routing and wire checks passed")
    }
    static func require<T>(_ value: T?) throws -> T {
        guard let value else { throw StudioSessionFrame.InvalidFrame() }
        return value
    }
}
