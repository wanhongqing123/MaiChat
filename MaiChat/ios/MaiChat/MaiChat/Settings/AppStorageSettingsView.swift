// 文件作用：把普通共享存储服务的真实统计、精确预览及单次清理接到“存储空间”。
// Swift 不自行枚举或删除文件；工作区只读，不把聊天或成品伪装成可恢复缓存。
import Foundation
import SwiftUI

private struct AppStorageSummary: Decodable, Sendable {
    let target: String
    let bytes: UInt64
    let files: UInt64
    let eligible_bytes: UInt64
    let eligible_files: UInt64
    let truncated: Bool
}

private struct AppStoragePreview: Decodable, Sendable, Identifiable {
    let preview_id: String
    let summaries: [AppStorageSummary]
    let candidate_bytes: UInt64
    let candidate_files: UInt64
    let limited: Bool
    let min_age_hours: Int
    var id: String { preview_id }
}

private struct AppStorageCleanup: Decodable, Sendable {
    let removed_files: UInt64
    let reclaimed_bytes: UInt64
    let skipped_files: UInt64
}

private struct AppStorageCleanupPlan: Identifiable {
    struct Entry { let target: String; let preview: AppStoragePreview }
    let id = UUID()
    let entries: [Entry]
    var candidateFiles: UInt64 { entries.reduce(0) { $0 + $1.preview.candidate_files } }
    var candidateBytes: UInt64 { entries.reduce(0) { $0 + $1.preview.candidate_bytes } }
    var limited: Bool { entries.contains { $0.preview.limited } }
}

private struct AppStorageResponse<Value: Decodable>: Decodable {
    let ok: Bool
    let output: Value?
}

private enum AppStorageFailure: Error { case unavailable }

/// 句柄的创建、调用、销毁全部在同一后台串行队列；只向主线程返回值类型。
private final class AppStorageClient: @unchecked Sendable {
    private final class State: @unchecked Sendable { var handle: UnsafeMutableRawPointer? }
    private let queue = DispatchQueue(label: "MaiChat.Settings.Storage", qos: .utility)
    private let state = State()
    private let accountID: String

    init(accountID: String) { self.accountID = accountID }

    deinit {
        let state = state
        queue.async {
            if let handle = state.handle { maiMobileAppStorageDestroy(handle) }
            state.handle = nil
        }
    }

    func preview(target: String) async throws -> AppStoragePreview {
        try await perform(["action": "preview", "target": target])
    }

    func cleanup(previewID: String) async throws -> AppStorageCleanup {
        try await perform(["action": "cleanup", "preview_id": previewID])
    }

    private func perform<Value: Decodable & Sendable>(_ request: [String: String]) async throws -> Value {
        try await withCheckedThrowingContinuation { continuation in
            queue.async { [self] in
                do {
                    if state.handle == nil {
                        let manager = FileManager.default
                        let temporary = manager.temporaryDirectory
                        let cache = try manager.url(for: .cachesDirectory, in: .userDomainMask,
                                                    appropriateFor: nil, create: true)
                        // 仅定位当前账号普通工作区，不打开 Agent、不领凭据、不启动模型。
                        let workspace = try AIAssistantWorkspaceLocator.directory(for: accountID)
                            .appendingPathComponent("Workspace", isDirectory: true)
                        try manager.createDirectory(at: workspace, withIntermediateDirectories: true)
                        state.handle = temporary.path.withCString { temp in
                            cache.path.withCString { cache in
                                workspace.path.withCString { maiMobileAppStorageCreate(temp, cache, $0) }
                            }
                        }
                    }
                    guard let handle = state.handle,
                          let json = String(data: try JSONSerialization.data(withJSONObject: request), encoding: .utf8),
                          let raw = json.withCString({ maiMobileAppStorageRequest(handle, $0) }) else {
                        throw AppStorageFailure.unavailable
                    }
                    defer { maiMobileAppStorageFree(raw) }
                    let result = try JSONDecoder().decode(AppStorageResponse<Value>.self,
                        from: Data(String(cString: raw).utf8))
                    guard result.ok, let output = result.output else { throw AppStorageFailure.unavailable }
                    continuation.resume(returning: output)
                } catch { continuation.resume(throwing: error) }
            }
        }
    }
}

@MainActor
private final class AppStorageSettingsModel: ObservableObject {
    @Published private(set) var snapshot: AppStoragePreview?
    @Published private(set) var busy = false
    @Published var pending: AppStorageCleanupPlan?
    @Published var message: String?
    @Published private(set) var error: String?
    private var client: AppStorageClient?
    private var cleanupClients: [String: AppStorageClient] = [:]
    private var accountID = ""
    private var generation = 0

    func load(account: String) async {
        if accountID != account || client == nil {
            generation += 1
            accountID = account
            client = account.isEmpty ? nil : AppStorageClient(accountID: account)
            snapshot = nil
            pending = nil
            cleanupClients = [:]
            busy = false
        }
        guard !account.isEmpty else { return }
        await scan()
    }

    func scan() async {
        guard !busy, let client else { return }
        busy = true
        error = nil
        let revision = generation
        defer { if revision == generation { busy = false } }
        do {
            let result = try await client.preview(target: "app")
            guard revision == generation else { return }
            snapshot = result
        } catch {
            if revision == generation { self.error = "读取存储空间失败，请重试。" }
        }
    }

    func prepare(target: String) async {
        guard !busy, client != nil else { return }
        busy = true
        let revision = generation
        defer { if revision == generation { busy = false } }
        do {
            // app 统计 token 不能删除。组合清理也只使用两个独立普通服务句柄、
            // 各自明确的 temporary/cache 预览，互不覆盖十分钟单次 token。
            let targets = target == "app" ? ["temporary", "cache"] : [target]
            var clients: [String: AppStorageClient] = [:]
            var entries: [AppStorageCleanupPlan.Entry] = []
            for selected in targets {
                let scoped = AppStorageClient(accountID: accountID)
                clients[selected] = scoped
                let preview = try await scoped.preview(target: selected)
                guard revision == generation else { return }
                if preview.candidate_files > 0 { entries.append(.init(target: selected, preview: preview)) }
            }
            guard revision == generation else { return }
            cleanupClients = clients
            if entries.isEmpty { message = "当前没有符合清理条件的文件。" }
            else { pending = AppStorageCleanupPlan(entries: entries) }
        } catch {
            if revision == generation { message = "无法准备清理预览，请刷新后重试。" }
        }
    }

    func cleanup(_ plan: AppStorageCleanupPlan) async {
        guard !busy, let client else { return }
        busy = true
        pending = nil
        let revision = generation
        let scopedClients = cleanupClients
        var removed: UInt64 = 0
        var reclaimed: UInt64 = 0
        var skipped: UInt64 = 0
        do {
            for entry in plan.entries {
                guard revision == generation else { return }
                guard let scoped = scopedClients[entry.target] else { throw AppStorageFailure.unavailable }
                let result = try await scoped.cleanup(previewID: entry.preview.preview_id)
                removed += result.removed_files
                reclaimed += result.reclaimed_bytes
                skipped += result.skipped_files
            }
            guard revision == generation else { return }
            message = "已清理 \(removed) 个文件，释放 \(Self.size(reclaimed))。"
                + (skipped > 0 ? "另有 \(skipped) 个已变化或受保护的文件保留。" : "")
            let refreshed = try await client.preview(target: "app")
            if revision == generation { snapshot = refreshed }
        } catch {
            if revision == generation {
                message = "清理未完成或预览已过期。已清理 \(removed) 个文件（\(Self.size(reclaimed))），其余文件没有自动重试。请刷新后重新预览；已清理的文件无法恢复。"
            }
        }
        if revision == generation {
            cleanupClients = [:]
            busy = false
        }
    }

    static func size(_ bytes: UInt64) -> String {
        guard bytes > 0 else { return "0 KB" }
        return ByteCountFormatter.string(fromByteCount: Int64(min(bytes, UInt64(Int64.max))), countStyle: .file)
    }
}

struct AppStorageSettingsView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @StateObject private var model = AppStorageSettingsModel()

    var body: some View {
        List {
            Group {
                Section { overview }
                if let snapshot = model.snapshot {
                    let rows = snapshot.summaries.sorted { $0.bytes > $1.bytes }
                    Section {
                        usage(rows)
                        ForEach(rows, id: \.target) { category($0) }
                        if rows.contains(where: \.truncated) {
                            MySettingsText("仅显示已统计的文件").font(AppTypography.metadata)
                                .foregroundStyle(AppAppearance.danger)
                        }
                    }
                    Section { rules }
                } else if model.busy {
                    Section { ProgressView("正在统计…") }
                }
                if let error = model.error {
                    Section {
                        MySettingsText(error).foregroundStyle(AppAppearance.secondary)
                        Button("重新读取") { Task { await model.scan() } }
                    }
                }
            }
            .listRowBackground(AppAppearance.panel)
        }
        .scrollContentBackground(.hidden)
        .background(AppAppearance.groupedPage)
        .listStyle(.insetGrouped)
        .appNavigationTitle("存储空间")
        .navigationBarTitleDisplayMode(.inline)
        .toolbar {
            ToolbarItem(placement: .navigationBarTrailing) {
                if model.busy { ProgressView() }
                else { Button("刷新") { Task { await model.scan() } } }
            }
        }
        .task(id: appState.masterUserID) { await model.load(account: appState.masterUserID) }
        // Always show an explicit cancel action, including regular-width
        // devices where a confirmation popover may hide the cancel row.
        .alert("确认清理？", isPresented: Binding(
            get: { model.pending != nil }, set: { if !$0 { model.pending = nil } }),
            presenting: model.pending) { preview in
            Button("取消", role: .cancel) { model.pending = nil }
            Button("清理 \(preview.candidateFiles) 个文件", role: .destructive) {
                Task { await model.cleanup(preview) }
            }
        } message: { preview in
            MySettingsText("本次可释放 \(AppStorageSettingsModel.size(preview.candidateBytes))，删除后无法恢复。"
                + (preview.limited ? "每类本次最多清理 1000 项。" : ""))
        }
        .alert("存储空间", isPresented: Binding(get: { model.message != nil }, set: { if !$0 { model.message = nil } })) {
            Button("好", role: .cancel) {}
        } message: { MySettingsText(model.message ?? "") }
    }

    // Only these two targets have cleanup previews. Keep workspace statistics
    // out of both the estimate and the per-category actions.
    private func isCleanable(_ target: String) -> Bool {
        target == "temporary" || target == "cache"
    }

    private func total(_ rows: [AppStorageSummary], eligible: Bool = false) -> UInt64 {
        rows.reduce(0) { partial, row in
            if eligible && !isCleanable(row.target) { return partial }
            let (sum, overflow) = partial.addingReportingOverflow(eligible ? row.eligible_bytes : row.bytes)
            return overflow ? .max : sum
        }
    }

    private var overview: some View {
        VStack(alignment: .leading, spacing: 12) {
            MySettingsText("预计可清理").font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
            MySettingsText(model.snapshot.map {
                AppStorageSettingsModel.size(total($0.summaries, eligible: true))
            } ?? "—")
                .font(AppTypography.hero.weight(.semibold)).monospacedDigit()
                .lineLimit(1).minimumScaleFactor(0.65)
                .accessibilityIdentifier("storage-eligible-size")
            Button {
                Task { await model.prepare(target: "app") }
            } label: {
                MySettingsText("预览清理")
                    .font(AppTypography.emphasizedBody)
                    .frame(maxWidth: .infinity, minHeight: 44)
                    .foregroundStyle(AppAppearance.onAccent)
                    .background(AppAppearance.accent, in: RoundedRectangle(cornerRadius: 12))
            }
            .buttonStyle(.plain)
            .disabled(model.busy || model.snapshot == nil)
            .accessibilityIdentifier("storage-preview-all")
        }
        .padding(.vertical, 6)
    }

    private func color(_ target: String) -> Color {
        switch target {
        case "temporary": return .orange
        case "cache": return .teal
        default: return .blue
        }
    }

    private func usage(_ rows: [AppStorageSummary]) -> some View {
        let bytes = total(rows)
        return VStack(spacing: 12) {
            HStack {
                MySettingsText("分类占用").font(AppTypography.emphasizedBody)
                Spacer()
                MySettingsText(AppStorageSettingsModel.size(bytes))
                    .font(AppTypography.emphasizedBody).monospacedDigit()
                    .accessibilityIdentifier("storage-total-size")
            }
            // The bar is proportional to bytes, including protected files.
            GeometryReader { geometry in
                HStack(spacing: 0) {
                    ForEach(rows, id: \.target) { row in
                        color(row.target)
                            .frame(width: geometry.size.width * CGFloat(row.bytes) / CGFloat(max(1, bytes)))
                    }
                }
            }
            .frame(height: 10)
            .background(AppAppearance.accentSoft)
            .clipShape(Capsule())
            .accessibilityHidden(true)
        }
        .padding(.vertical, 6)
    }

    private func category(_ row: AppStorageSummary) -> some View {
        let available = isCleanable(row.target)
        let hint = available ? (row.eligible_files > 0
            ? "可清理 " + AppStorageSettingsModel.size(row.eligible_bytes) : "暂无可清理项") : "仅统计"
        return HStack(spacing: 10) {
            Circle().fill(color(row.target)).frame(width: 10, height: 10)
            VStack(alignment: .leading, spacing: 4) {
                MySettingsText(title(row.target)).font(AppTypography.body)
                MySettingsText(hint).font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
            }
            Spacer(minLength: 2)
            MySettingsText(AppStorageSettingsModel.size(row.bytes)).monospacedDigit()
                .font(AppTypography.body).lineLimit(1).minimumScaleFactor(0.75)
            if available {
                Button { Task { await model.prepare(target: row.target) } } label: {
                    MySettingsText("清理").font(AppTypography.detail.weight(.medium))
                        .frame(minWidth: 44, minHeight: 44)
                }
                .buttonStyle(.borderless)
                .tint(AppAppearance.cloudAction)
                .disabled(model.busy || row.eligible_files == 0)
                .accessibilityLabel("清理" + title(row.target))
                .accessibilityIdentifier("storage-clean-" + row.target)
            } else {
                Image(systemName: "lock").foregroundStyle(AppAppearance.secondary)
                    .frame(width: 44).accessibilityHidden(true)
            }
        }
        .padding(.vertical, 2)
    }

    private var rules: some View {
        DisclosureGroup {
            MySettingsText("仅清理至少 24 小时未修改的临时文件和缓存。部分内容可能需要重新下载。\n\n聊天记录、创作工作区、模型、云端文件和相册原件都会保留。统计范围仅限以上三类目录。")
                .font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
                .accessibilityIdentifier("storage-rules-detail")
        } label: {
            MySettingsText("清理规则").font(AppTypography.body)
        }
        .accessibilityIdentifier("storage-rules")
    }

    private func title(_ target: String) -> String {
        switch target {
        case "temporary": return "临时文件"
        case "cache": return "缓存"
        default: return "创作工作区"
        }
    }
}
