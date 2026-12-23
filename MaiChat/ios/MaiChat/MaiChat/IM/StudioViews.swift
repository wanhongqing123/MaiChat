// 使用现有手机账号与腾讯 IM，设备目录和每个会话各自持有独立的导航与草稿。
import SwiftUI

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

    var body: some View {
        VStack(spacing: 0) {
            List(inbox.turns[address] ?? []) { turn in
                VStack(alignment: .leading, spacing: 10) {
                    Text(verbatim: turn.input).frame(maxWidth: .infinity, alignment: .trailing)
                    Text(turn.status).foregroundStyle(.secondary).font(.caption)
                    if let answer = turn.response { Text(verbatim: answer) }
                }.textSelection(.enabled)
            }.listStyle(.plain)
            if let failure { Text(failure).font(.caption).foregroundStyle(.red) }
            HStack(alignment: .bottom) {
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
                            try await inbox.input(address, text: text)
                            if draft == text { draft = "" }
                        } catch { failure = error.localizedDescription }
                    }
                } label: {
                    Image(systemName: "arrow.up.circle.fill").font(.title).accessibilityLabel("发送")
                }
                .accessibilityIdentifier("studio-send")
                .disabled(sending || draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
            }.padding()
        }
        .navigationTitle(inbox.sessions[address.device]?[address.session] ?? "MaiStudio")
        .onAppear { inbox.reading(address) }
        .onDisappear { inbox.reading(nil) }
    }
}
