// 使用现有手机账号与腾讯 IM，设备目录和每个会话各自持有独立的导航与草稿。
import SwiftUI
import PhotosUI
import QuickLook
import UniformTypeIdentifiers

struct StudioContactsLink: View {
    @ObservedObject var inbox: StudioInbox
    let reloadDevices: @MainActor () async throws -> Void
    var body: some View {
        NavigationLink {
            StudioDevicesView(inbox: inbox, reloadDevices: reloadDevices)
        } label: {
            Label("MaiStudio", systemImage: "desktopcomputer")
                .badge(inbox.unread.values.reduce(0, +))
        }
        .accessibilityIdentifier("studio-devices")
    }
}

private struct StudioDevicesView: View {
    @ObservedObject var inbox: StudioInbox
    let reloadDevices: @MainActor () async throws -> Void
    @State private var loading = true
    @State private var failed = false

    var body: some View {
        List {
            if loading { ProgressView("正在加载设备") }
            if failed {
                Button("设备列表加载失败，轻点重试") { Task { await reload() } }
            } else if !loading && inbox.devices.isEmpty {
                Text("请用扫一扫登录电脑上的 MaiStudio，登录后下拉刷新。")
            }
            ForEach(inbox.devices) { device in
                NavigationLink {
                    StudioSessionsView(inbox: inbox, device: device)
                } label: {
                    VStack(alignment: .leading) {
                        Text(device.deviceName)
                        Text(device.platform).font(.caption).foregroundStyle(.secondary)
                    }
                    .badge(inbox.unread.filter { $0.key.device == device.id }.values.reduce(0, +))
                }.accessibilityIdentifier("studio-device-" + device.id)
            }
        }
        .navigationTitle("MaiStudio")
        .task { await reload() }
        .refreshable { await reload() }
    }

    private func reload() async {
        defer { loading = false }
        do { try await reloadDevices(); failed = false }
        catch { if !Task.isCancelled { failed = true } }
    }
}

private struct StudioSessionsView: View {
    @ObservedObject var inbox: StudioInbox
    let device: StudioRoster.Device

    var body: some View {
        List {
            if !device.active {
                Text("设备授权已过期，请重新扫码。")
            } else if inbox.loading(device.id) {
                ProgressView("正在获取会话")
            } else if let error = inbox.errors[device.id] {
                Text(error)
            } else if inbox.sessions[device.id]?.isEmpty == true {
                Text("请先在电脑上新建会话。")
            }
            ForEach((inbox.sessions[device.id] ?? [:]).keys.sorted(), id: \.self) { key in
                let address = StudioSessionFrame.Address(device: device.id, session: key)
                NavigationLink {
                    StudioConversationView(inbox: inbox, address: address)
                } label: {
                    Text(inbox.sessions[device.id]?[key] ?? key).badge(inbox.unread[address] ?? 0)
                }.accessibilityIdentifier("studio-session-" + key)
            }
        }
        .navigationTitle(device.deviceName)
        .toolbar {
            Button { inbox.list(device.id) } label: { Label("刷新会话", systemImage: "arrow.clockwise") }
                .disabled(inbox.loading(device.id))
        }
        .onAppear { inbox.list(device.id) }
    }
}

private struct StudioConversationView: View {
    @ObservedObject var inbox: StudioInbox
    let address: StudioSessionFrame.Address
    @State private var draft = ""
    @State private var sending = false
    @State private var failure: String?
    @State private var pickedPhoto: PhotosPickerItem?
    @State private var choosingPhoto = false
    @State private var choosingFile = false
    @State private var preparing = false
    @State private var attachment: StudioFile?
    @State private var preview: URL?
    @State private var exporting: StudioFile?

    private func card(_ file: StudioFile) -> some View {
        HStack {
            Button { preview = file.url } label: {
                Label(file.info.name, systemImage: file.info.kind == "image" ? "photo" : "doc")
                    .lineLimit(2).multilineTextAlignment(.leading)
            }.accessibilityIdentifier("studio-preview")
            Spacer()
            Text(ByteCountFormatter.string(fromByteCount: Int64(file.info.size), countStyle: .file))
                .font(.caption).foregroundStyle(.secondary)
            Button { exporting = file } label: {
                Image(systemName: "square.and.arrow.down").accessibilityLabel("存储到文件")
            }.accessibilityIdentifier("studio-save")
        }.buttonStyle(.borderless)
            .padding(10).background(.quaternary, in: RoundedRectangle(cornerRadius: 12))
    }

    @ViewBuilder private func received(_ item: StudioInbox.SharedFile) -> some View {
        Text(verbatim: item.text)
        if let file = item.file {
            card(file)
        } else if let error = item.error {
            Button(error + " 重新下载") { inbox.fetch(address, id: item.id) }.buttonStyle(.borderless)
        } else {
            ProgressView("正在下载 " + item.info.name)
        }
    }

    var body: some View {
        VStack(spacing: 0) {
            List(inbox.turns[address] ?? []) { turn in
                VStack(alignment: .leading, spacing: 10) {
                    if !turn.standalone {
                        Text(verbatim: turn.input).frame(maxWidth: .infinity, alignment: .trailing)
                    }
                    if let file = turn.upload { card(file) }
                    Text(turn.status).foregroundStyle(.secondary).font(.caption)
                    ForEach(turn.attachments) { received($0) }
                    if let answer = turn.response { Text(verbatim: answer) }
                }.textSelection(.enabled)
            }.listStyle(.plain)
            if preparing { ProgressView("正在读取原件") }
            if let attachment {
                HStack {
                    card(attachment)
                    Button { self.attachment = nil; failure = nil } label: {
                        Image(systemName: "xmark.circle").accessibilityLabel("移除附件")
                    }.disabled(sending)
                }.padding(.horizontal)
            }
            if let failure { Text(failure).font(.caption).foregroundStyle(.red) }
            HStack(alignment: .bottom) {
                Menu {
                    Button { choosingPhoto = true } label: { Label("选择图片", systemImage: "photo") }
                    #if DEBUG && targetEnvironment(simulator)
                    if ProcessInfo.processInfo.arguments.contains("--studio-loopback-ui-test") {
                        Button("联调文件") {
                            do {
                                let bytes = Data("本地附件".utf8)
                                let file = try StudioFile(.init(kind: "file", name: "联调.txt", size: bytes.count))
                                try bytes.write(to: file.url)
                                attachment = file
                            } catch { failure = error.localizedDescription }
                        }
                    }
                    #endif
                    Button { choosingFile = true } label: { Label("选择文件", systemImage: "folder") }
                } label: {
                    Image(systemName: "plus.circle").font(.title2).frame(width: 36, height: 36)
                        .accessibilityLabel("添加附件")
                }.disabled(preparing || sending || attachment != nil)
                TextField("发送至电脑会话", text: $draft, axis: .vertical)
                    .textFieldStyle(.roundedBorder).lineLimit(1...6)
                    .accessibilityIdentifier("studio-input")
                Button {
                    let text = draft
                    sending = true
                    failure = nil
                    Task {
                        defer { sending = false }
                        do {
                            try await inbox.input(address, text: text, file: attachment)
                            attachment = nil
                            if draft == text { draft = "" }
                        } catch { failure = error.localizedDescription }
                    }
                } label: {
                    Image(systemName: "arrow.up.circle.fill").font(.title).accessibilityLabel("发送")
                }
                .accessibilityIdentifier("studio-send")
                .disabled(sending || preparing || (attachment == nil && draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty))
            }.padding()
        }
        .photosPicker(isPresented: $choosingPhoto, selection: $pickedPhoto, matching: .images,
                      preferredItemEncoding: .current)
        .quickLookPreview($preview)
        .sheet(item: $exporting) { StudioExport(file: $0) }
        .fileImporter(isPresented: $choosingFile, allowedContentTypes: [.data]) { result in
            guard case let .success(url) = result else {
                if case let .failure(error) = result { failure = error.localizedDescription }
                return
            }
            preparing = true
            Task {
                defer { preparing = false }
                do {
                    attachment = try await Task.detached(priority: .userInitiated) {
                        try StudioFile.importing(url, image: false)
                    }.value
                    failure = nil
                } catch { failure = error.localizedDescription }
            }
        }
        .onChange(of: pickedPhoto) { item in
            guard let item else { return }
            preparing = true
            Task {
                defer { preparing = false; pickedPhoto = nil }
                do {
                    guard let photo = try await item.loadTransferable(type: StudioOriginal.self)
                    else { throw StudioFileError.image }
                    attachment = photo.file
                    failure = nil
                } catch { failure = error.localizedDescription }
            }
        }
        .navigationTitle(inbox.sessions[address.device]?[address.session] ?? "MaiStudio")
        .onAppear { inbox.reading(address) }
        .onDisappear { inbox.reading(nil) }
    }
}

// 文件表示只在导入回调期间可用。先复制原件，再向界面交付引用，不经 UIImage 重编码。
private struct StudioOriginal: Transferable {
    let file: StudioFile
    static var transferRepresentation: some TransferRepresentation {
        FileRepresentation(importedContentType: .image) { received in
            StudioOriginal(file: try StudioFile.importing(received.file, image: true))
        }
    }
}

private struct StudioExport: UIViewControllerRepresentable {
    let file: StudioFile
    func makeUIViewController(context: Context) -> UIDocumentPickerViewController {
        UIDocumentPickerViewController(forExporting: [file.url], asCopy: true)
    }
    func updateUIViewController(_ controller: UIDocumentPickerViewController, context: Context) {}
}
