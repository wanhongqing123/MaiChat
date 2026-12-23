// 按手机账号、Studio 设备与会话隔离。目录只在对应 end 到达后整体替换，
// 多行正文不经过普通聊天、好友历史或工具执行通道。
import Foundation
import Combine

struct StudioRoster: Decodable, Sendable {
    struct Device: Decodable, Identifiable, Equatable, Sendable {
        let deviceId: String
        let deviceName: String
        let platform: String
        let imUserId: String
        let expires: Int64
        var id: String { deviceId }
        var active: Bool { expires > Int64(Date().timeIntervalSince1970 * 1000) }
    }
    let appId: String
    let ownerId: String
    let human: String
    let devices: [Device]
    let mock: Bool?
}

@MainActor
final class StudioInbox: ObservableObject {
    typealias Address = StudioSessionFrame.Address
    struct Turn: Identifiable {
        let id: String
        let input: String
        var status = "发送中"
        var response: String?
        var upload: StudioFile?
        var attachments: [SharedFile] = []
        var standalone = false
    }
    typealias Download = @Sendable (URL, @escaping @Sendable (Bool) -> Void) -> Void
    struct SharedFile: Identifiable {
        let id: String
        let text: String
        let info: StudioAttachment
        var file: StudioFile?
        var retry: Download?
        var error: String?
    }
    private struct Catalog {
        let id: String
        var entries: [String: String] = [:]
    }
    @Published private(set) var devices: [StudioRoster.Device] = []
    @Published private(set) var sessions: [String: [String: String]] = [:]
    @Published private(set) var turns: [Address: [Turn]] = [:]
    @Published private(set) var unread: [Address: Int] = [:]
    @Published private(set) var errors: [String: String] = [:]
    @Published private var catalogs: [String: Catalog] = [:]
    private var visible: Address?
    private var seen: [Address: Set<String>] = [:]
    private var generation = UUID()
    private var human = ""
    var send: (@MainActor (String, String, Data) async throws -> Void)?

    var sendFile: (@MainActor (String, String, Data, StudioFile) async throws -> Void)?

    func reset() {
        generation = UUID()
        human = ""
        devices = []
        sessions = [:]
        turns = [:]
        unread = [:]
        errors = [:]
        catalogs = [:]
        seen = [:]
        visible = nil
    }

    func install(_ roster: StudioRoster, owner: String, login: String) throws {
        let current = roster.devices.filter(\.active)
        guard roster.appId == "maistudio", !owner.isEmpty, roster.ownerId == owner,
              !login.isEmpty, roster.human == login, roster.mock != true,
              Set(current.map(\.deviceId)).count == current.count,
              Set(current.map(\.imUserId)).count == current.count,
              current.allSatisfy({ StudioSessionFrame.validID($0.deviceId) &&
                  StudioSessionFrame.validID($0.imUserId) && $0.imUserId != login })
        else { reset(); throw StudioSessionFrame.InvalidFrame() }
        if human != login { reset() }
        human = login
        // 设备名可改，IM 身份改变则旧请求不能移交给新设备。
        for old in devices where !current.contains(where: { $0.id == old.id && $0.imUserId == old.imUserId }) {
            sessions[old.id] = nil
            catalogs[old.id] = nil
            errors[old.id] = nil
            turns = turns.filter { $0.key.device != old.id }
            seen = seen.filter { $0.key.device != old.id }
            unread = unread.filter { $0.key.device != old.id }
        }
        devices = current
    }

    func reading(_ address: Address?) {
        visible = address
        if let address { unread[address] = nil }
    }

    func loading(_ device: String) -> Bool { catalogs[device] != nil }

    func list(_ device: String) {
        guard !loading(device), let peer = devices.first(where: { $0.id == device && $0.active }) else { return }
        let frame = StudioSessionFrame.list(device: device)
        catalogs[device] = Catalog(id: frame.id)
        errors[device] = nil
        Task {
            do {
                try await transmit(frame, to: peer)
                try await Task.sleep(nanoseconds: 12_000_000_000)
            } catch { /* 发送异常与超时都允许重新请求。 */ }
            guard catalogs[device]?.id == frame.id else { return }
            catalogs[device] = nil
            errors[device] = "未收到会话列表，请确认电脑在线后刷新。"
        }
    }

    func input(_ address: Address, text: String, file: StudioFile? = nil) async throws {
        guard let peer = devices.first(where: { $0.id == address.device && $0.active }),
              sessions[address.device]?[address.session] != nil else { throw StudioSessionFrame.InvalidFrame() }
        let envelope = file.map { StudioFileEnvelope.input(device: address.device, session: address.session,
                                                           text: text, attachment: $0.info) }
        let frame = envelope?.studio ?? StudioSessionFrame.input(device: address.device, session: address.session, text: text)
        let bytes = try envelope?.encoded() ?? frame.encoded()
        turns[address, default: []].append(Turn(id: frame.id, input: frame.text, upload: file))
        do {
            if let file {
                guard let sendFile else { throw StudioFileError.invalid }
                try await sendFile(human, peer.imUserId, bytes, file)
            } else {
                try await transmit(frame, to: peer)
            }
            if let index = indexOf(frame.id, address), turns[address]?[index].status == "发送中" {
                turns[address]?[index].status = "已发送，等待回执"
            }
        } catch {
            if let index = indexOf(frame.id, address), turns[address]?[index].status == "发送中" {
                turns[address]?[index].status = "未确认送达"
                throw error
            }
        }
    }

    // 先核对 SDK 身份与任务，再请求下载地址。独立分享用单独的行，
    // 同一任务的多份附件各自去重，不改变任务终态或阻止迟到的结果。
    func receiveFile(login: String, sender: String, envelope: StudioFileEnvelope, download: @escaping Download) {
        let f = envelope.studio, a = f.from
        guard login == human, envelope.origin == "machine", f.kind == "attachment", f.to == .init(device: "owner", session: "inbox"),
              devices.contains(where: { $0.id == a.device && $0.imUserId == sender && $0.active }),
              seen[a]?.contains(f.id) != true else { return }
        let index: Int
        if let key = f.replyTo {
            guard let row = turns[a]?.firstIndex(where: { !$0.standalone && $0.id == key }) else { return }
            index = row
        } else {
            index = turns[a]?.count ?? 0
            turns[a, default: []].append(Turn(id: UUID().uuidString, input: "", status: "电脑分享", standalone: true))
            if sessions[a.device]?[a.session] == nil { sessions[a.device, default: [:]][a.session] = a.session }
        }
        seen[a, default: []].insert(f.id)
        turns[a]?[index].attachments.append(SharedFile(id: f.id, text: f.text, info: envelope.attachment, retry: download))
        if visible != a { unread[a, default: 0] += 1 }
        fetch(a, id: f.id)
    }

    func fetch(_ a: Address, id: String) {
        guard let row = turns[a]?.firstIndex(where: { $0.attachments.contains { $0.id == id } }),
              let item = turns[a]?[row].attachments.firstIndex(where: { $0.id == id }),
              let entry = turns[a]?[row].attachments[item], let download = entry.retry else { return }
        guard devices.contains(where: { $0.id == a.device && $0.active }) else {
            turns[a]?[row].attachments[item].error = "授权已过期，请重新扫码。"
            return
        }
        let epoch = generation
        do {
            let target = try StudioFile(entry.info)
            turns[a]?[row].attachments[item].retry = nil
            turns[a]?[row].attachments[item].error = nil
            download(target.url) { [weak self] ok in
                let valid = ok && (try? target.verify()) != nil
                Task { @MainActor in
                    guard let self, self.generation == epoch, let rows = self.turns[a],
                          rows.indices.contains(row), rows[row].attachments.indices.contains(item),
                          rows[row].attachments[item].id == id else { return }
                    if valid {
                        self.turns[a]?[row].attachments[item].file = target
                    } else {
                        self.turns[a]?[row].attachments[item].error = StudioFileError.download.localizedDescription
                        self.turns[a]?[row].attachments[item].retry = download
                    }
                }
            }
        } catch {
            turns[a]?[row].attachments[item].error = error.localizedDescription
        }
    }

    private func transmit(_ frame: StudioSessionFrame, to peer: StudioRoster.Device) async throws {
        guard let send, peer.active, devices.contains(peer) else { throw StudioSessionFrame.InvalidFrame() }
        let epoch = generation
        try await send(human, peer.imUserId, frame.encoded())
        guard generation == epoch else { throw CancellationError() }
    }

    private func indexOf(_ id: String, _ addr: Address) -> Int? {
        turns[addr]?.firstIndex { $0.id == id && $0.response == nil }
    }

    func receive(login: String, sender: String, frame: StudioSessionFrame) {
        let a = frame.from
        guard frame.to == StudioSessionFrame.phone, login == human,
              devices.contains(where: { $0.id == a.device && $0.imUserId == sender && $0.active }),
              seen[a]?.contains(frame.id) != true else { return }
        switch frame.kind {
        case "changed":
            catalogs[a.device] = nil
            list(a.device)
        case "session", "end":
            guard let catalog = catalogs[a.device], catalog.id == frame.replyTo else { return }
            if frame.kind == "end" {
                sessions[a.device] = catalog.entries
                catalogs[a.device] = nil
            } else {
                catalogs[a.device]?.entries[a.session] = String(frame.text.prefix(100))
            }
        default:
            guard let key = frame.replyTo, let index = indexOf(key, a) else { return }
            switch frame.kind {
            case "receipt":
                if ["发送中", "已发送，等待回执", "未确认送达"].contains(turns[a]?[index].status ?? "") {
                    turns[a]?[index].status = "已接收"
                }
            case "progress":
                struct Progress: Decodable { let state: String }
                guard let p = try? JSONDecoder().decode(Progress.self, from: Data(frame.text.utf8)),
                      let status = ["running":"执行中", "item":"执行中", "approval":"请在电脑上审批",
                                    "question":"请在电脑上回答"][p.state] else { return }
                turns[a]?[index].status = status
            case "result", "error":
                turns[a]?[index].response = frame.text
                turns[a]?[index].status = frame.kind == "result" ? "已完成" : "失败"
                if visible != a { unread[a, default: 0] += 1 }
            default: return
            }
        }
        seen[a, default: []].insert(frame.id)
    }
}

import ImageIO

// 每份附件独占随机临时目录。文件选择器的安全访问权限只在复制期间持有，
// 预览、导出、SDK 发送和收件箱都引用同一份原始字节，最后一个引用释放时清理。
final class StudioFile: Sendable, Identifiable {
    let id = UUID()
    let info: StudioAttachment
    let url: URL
    private let directory: URL

    init(_ info: StudioAttachment) throws {
        try info.validate()
        self.info = info
        directory = FileManager.default.temporaryDirectory.appendingPathComponent("studio-" + id.uuidString)
        url = directory.appendingPathComponent(info.name)
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: false,
                                                attributes: [.posixPermissions: 0o700])
    }
    deinit { try? FileManager.default.removeItem(at: directory) }

    static func importing(_ source: URL, image: Bool) throws -> StudioFile {
        let scoped = source.startAccessingSecurityScopedResource()
        defer { if scoped { source.stopAccessingSecurityScopedResource() } }
        let size = try length(source)
        let file = try StudioFile(StudioAttachment(kind: image ? "image" : "file",
                                                  name: source.lastPathComponent, size: size))
        try FileManager.default.copyItem(at: source, to: file.url)
        try file.verify()
        return file
    }

    private static func length(_ url: URL) throws -> Int {
        let r = try url.resourceValues(forKeys: [.fileSizeKey, .isRegularFileKey, .isSymbolicLinkKey])
        guard url.isFileURL, r.isRegularFile == true, r.isSymbolicLink != true,
              let size = r.fileSize else { throw StudioFileError.invalid }
        return size
    }
    func verify() throws {
        guard try Self.length(url) == info.size else { throw StudioFileError.invalid }
        if info.kind == "image" {
            let types = ["png":"public.png", "jpg":"public.jpeg", "jpeg":"public.jpeg",
                         "gif":"com.compuserve.gif", "webp":"org.webmproject.webp"]
            guard let source = CGImageSourceCreateWithURL(url as CFURL, nil),
                  let actual = CGImageSourceGetType(source) as String?,
                  actual == types[url.pathExtension.lowercased()],
                  CGImageSourceGetCount(source) > 0, CGImageSourceGetStatus(source) == .statusComplete
            else { throw StudioFileError.image }
        }
    }
}
