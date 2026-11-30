// 文件作用：查看一批屏幕共享截图，明确选择后以原图引用加入开始共享的会话草稿。
// 关闭界面保留原图；清理只删除未被会话或消息引用的图片。
import SwiftUI

struct AIMobileScreenFramesView: View {
    enum Kind { case screen, camera }
    @ObservedObject var model: AIAssistantModel
    @ObservedObject private var capture = AIMobileScreenCapture.shared
    @Environment(\.dismiss) private var dismiss
    @State private var binding: AIScreenFrameImportBinding
    @State private var batches: [AIMobileScreenArchiveBatch] = []
    @State private var frames: [AIMobileScreenArchiveFrame] = []
    @State private var selected = Set<String>()
    @State private var unavailable = Set<String>()
    @State private var loading = false
    @State private var importing = false
    @State private var error = ""
    @State private var archiveWarning = ""
    @State private var revision = 0
    @State private var preview: AIMobileScreenArchivePreview?
    private let kind: Kind

    init(model: AIAssistantModel, binding: AIScreenFrameImportBinding, kind: Kind = .screen) {
        self.model = model
        self.kind = kind
        _binding = State(initialValue: binding)
    }

    private var isRecording: Bool {
        batch?.status == "recording" ||
            (kind == .screen && (capture.isSharing || capture.isStarting) && capture.archiveContext == binding.context) ||
            (kind == .camera && AIMobileCameraCapture.shared.archiveContext == binding.context)
    }
    private var batch: AIMobileScreenArchiveBatch? { batches.first { $0.id == binding.id } }
    private var capacity: Int { model.screenFrameAttachmentCapacity(binding) }

    var body: some View {
        NavigationStack {
            ScrollView {
                VStack(spacing: 0) {
                    VStack(alignment: .leading, spacing: 8) {
                        Text(isRecording ? "每 2 秒截取一张，停止后选择" : "本次截取 \(frames.count) 张，选择需要的图片")
                            .font(AppTypography.heading)
                            .accessibilityIdentifier("ai-screen-frames-summary")
                        Text("只将选中的图片加入原会话草稿，不会自动发送。还可添加 \(capacity) 张。")
                            .font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
                        if batches.count > 1 {
                            Menu {
                                ForEach(batches) { saved in
                                    Button("\(Self.batchTime(saved)) · \(saved.frameCount) 张") { selectBatch(saved) }
                                }
                            } label: {
                                Label("\(batch.map(Self.batchTime) ?? "本次截图") · 切换批次", systemImage: "clock")
                                    .font(AppTypography.detail)
                            }
                            .accessibilityIdentifier("ai-screen-frames-batches")
                        }
                        if let reason = batch?.finishReason, let message = finishMessage(reason) {
                            Text(message).font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
                        }
                        if !archiveWarning.isEmpty {
                            Text(archiveWarning).font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
                                .accessibilityIdentifier("ai-screen-frames-archive-warning")
                        }
                        if !error.isEmpty {
                            HStack(alignment: .top) {
                                Text(error).font(AppTypography.detail).foregroundStyle(AppAppearance.danger)
                                Spacer(minLength: 4)
                                Button("重试") { revision += 1 }
                            }
                            .accessibilityIdentifier("ai-screen-frames-error")
                        }
                    }
                    .frame(maxWidth: .infinity, alignment: .leading).padding(16)
                    Divider()
                    if loading && frames.isEmpty {
                        ProgressView("正在读取截图…").frame(maxWidth: .infinity, minHeight: 200)
                    } else if frames.isEmpty {
                        VStack(spacing: 12) {
                            Image(systemName: "photo.on.rectangle.angled").font(AppTypography.hero)
                                .foregroundStyle(AppAppearance.accent)
                            Text(isRecording ? "尚未截取画面" : "本次没有截取到图片").font(AppTypography.heading)
                            Text(isRecording ? "每 2 秒保存可用的新画面。" :
                                (kind == .camera ? "可以关闭此页后重新开启相机。" : "可以关闭此页后重新开启屏幕共享。"))
                                .font(AppTypography.detail).foregroundStyle(AppAppearance.secondary)
                            Button("刷新") { revision += 1 }
                        }
                        .padding().frame(maxWidth: .infinity, minHeight: 240)
                        .accessibilityIdentifier("ai-screen-frames-empty")
                    } else {
                        LazyVGrid(columns: [GridItem(.adaptive(minimum: 140), spacing: 12)], spacing: 16) {
                            ForEach(Array(frames.enumerated()), id: \.element.id) { entry in
                                frameTile(entry.element, index: entry.offset)
                            }
                        }.padding(16)
                    }
                }
            }
            .accessibilityIdentifier("ai-screen-frames-grid")
            .safeAreaInset(edge: .bottom, spacing: 0) {
                HStack {
                    Text("已选 \(selected.count) 张").font(AppTypography.detail)
                        .accessibilityIdentifier("ai-screen-frames-selection-count")
                    Spacer()
                    Button {
                        Task { await addSelected() }
                    } label: {
                        if importing { ProgressView().tint(AppAppearance.onAccent) }
                        else { Text("加入原会话草稿").font(AppTypography.body.weight(.semibold)) }
                    }
                    .buttonStyle(.borderedProminent).tint(AppAppearance.accent)
                    .disabled(selected.isEmpty || selected.count > capacity || importing || isRecording)
                    .accessibilityIdentifier("ai-screen-frames-add")
                }
                .padding(16)
                .remoteIMBarBackground(edges: .bottom)
                .overlay(alignment: .top) { RemoteIMBarSeparator() }
            }
            .appNavigationTitle(kind == .camera ? "相机图片" : "屏幕截图").navigationBarTitleDisplayMode(.inline)
            .remoteIMNavigationBarMaterial()
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("关闭") { dismiss() }
                        .accessibilityIdentifier("ai-screen-frames-close")
                }
                ToolbarItem(placement: .primaryAction) {
                    Menu {
                        Button("清理未选图片", role: .destructive) { Task { await discard() } }
                            .disabled(isRecording || importing || !selected.isEmpty)
                        if !selected.isEmpty {
                            Text("请先把选图加入草稿，再清理未选图片")
                        }
                    } label: { Image(systemName: "ellipsis.circle") }
                    .accessibilityLabel("截图操作")
                    .accessibilityIdentifier("ai-screen-frames-actions")
                }
            }
        }
        .task(id: "\(binding.id)-\(revision)") { await reload() }
        .onChange(of: model.screenFrameCurrentAccountID) { _ in dismiss() }
        .fullScreenCover(item: $preview) { item in
            AIMobileScreenArchiveLargeImage(context: binding.context, frame: item.frame) { preview = nil }
        }
        .interactiveDismissDisabled(importing)
    }

    private func frameTile(_ frame: AIMobileScreenArchiveFrame, index: Int) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            ZStack(alignment: .topTrailing) {
                Button { preview = AIMobileScreenArchivePreview(frame: frame) } label: {
                    AIMobileScreenArchiveThumbnail(context: binding.context, frame: frame,
                        revision: revision, failed: {
                            unavailable.insert(frame.id)
                            selected.remove(frame.id)
                        })
                        .frame(height: 164).frame(maxWidth: .infinity)
                        .clipped().background(AppAppearance.panel)
                        .clipShape(RoundedRectangle(cornerRadius: 10))
                }
                .buttonStyle(.plain)
                .accessibilityLabel("预览第 \(index + 1) 张截图")
                .accessibilityIdentifier("ai-screen-frame-preview-\(index)")
                Button { toggle(frame.id) } label: {
                    Image(systemName: selected.contains(frame.id) ? "checkmark.circle.fill" : "circle")
                        .font(AppTypography.symbol(size: 25, weight: .semibold))
                        .foregroundStyle(selected.contains(frame.id) ? AppAppearance.accent : AppAppearance.text)
                        .padding(9).background(AppAppearance.panel, in: Circle()).padding(5)
                }
                .disabled(unavailable.contains(frame.id) || importing || isRecording)
                .accessibilityLabel("选择第 \(index + 1) 张截图")
                .accessibilityValue(selected.contains(frame.id) ? "已选择" : "未选择")
                .accessibilityIdentifier("ai-screen-frame-select-\(index)")
            }
            HStack {
                Text("第 \(index + 1) 张")
                Spacer()
                Text(Self.frameTime(frame)).monospacedDigit()
            }.font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
        }
    }

    private func toggle(_ id: String) {
        if selected.contains(id) { selected.remove(id) }
        else if selected.count < capacity { selected.insert(id); error = "" }
        else { error = capacity == 0 ? "原会话草稿已有 10 项附件，请先移除部分附件。" : "本次最多还可选择 \(capacity) 张。" }
    }

    @MainActor private func reload() async {
        loading = true
        defer { loading = false }
        do {
            guard model.screenFrameBinding(id: binding.id) != nil else {
                throw AIBackendError(message: "账号或原会话已变化，请返回原会话查看截图。")
            }
            let current = binding.context
            let listing = try await AIMobileScreenFrameArchive.shared.list(
                workspace: current.workspace, sessionID: current.ownerSessionID)
            try Task.checkCancellation()
            guard current == binding.context, model.screenFrameBinding(id: binding.id) != nil else { return }
            batches = listing.batches.sorted { $0.startedAtMS > $1.startedAtMS }
            frames = listing.frames.filter { $0.batchID == binding.id }.sorted { $0.elapsedMS < $1.elapsedMS }
            archiveWarning = (listing.unavailableBatches?.isEmpty ?? true) ? "" :
                "部分旧批次不可读取，原图片仍保留。"
            selected.formIntersection(Set(frames.map(\.id)))
            unavailable = []
            error = batches.contains { $0.id == binding.id } ? "" : "这批截图已清理，已加入会话的图片仍保留。"
        } catch is CancellationError { }
        catch { self.error = error.localizedDescription }
    }

    @MainActor private func selectBatch(_ batch: AIMobileScreenArchiveBatch) {
        do {
            let context = AIMobileScreenArchiveContext(workspace: binding.context.workspace,
                ownerSessionID: binding.context.ownerSessionID, batchID: batch.id)
            binding = try kind == .camera ?
                model.registerCameraFrameArchive(context: context, snapshot: binding.snapshot) :
                model.registerScreenFrameArchive(context: context, snapshot: binding.snapshot)
            selected = []; frames = []; error = ""; archiveWarning = ""
        } catch { self.error = error.localizedDescription }
    }

    @MainActor private func addSelected() async {
        importing = true
        defer { importing = false }
        do {
            let ids = frames.filter { selected.contains($0.id) }.map(\.id)
            let count = try await model.addScreenFrames(ids, binding: binding)
            guard count > 0 else { return }
            UIAccessibility.post(notification: .announcement,
                                 argument: "已将 \(count) 张图片加入原会话草稿，尚未发送")
            dismiss()
        } catch { self.error = "未加入草稿：\(error.localizedDescription)" }
    }

    @MainActor private func discard() async {
        importing = true
        defer { importing = false }
        do {
            try await model.discardScreenFrameArchive(binding)
            dismiss()
        } catch { self.error = error.localizedDescription }
    }

    private static func frameTime(_ frame: AIMobileScreenArchiveFrame) -> String {
        Date(timeIntervalSince1970: Double(frame.capturedAtMS) / 1000)
            .formatted(date: .omitted, time: .standard)
    }
    private static func batchTime(_ batch: AIMobileScreenArchiveBatch) -> String {
        Date(timeIntervalSince1970: Double(batch.startedAtMS) / 1000)
            .formatted(date: .abbreviated, time: .shortened)
    }
    private func finishMessage(_ reason: String) -> String? {
        switch reason {
        case "interrupted": return kind == .camera ? "上次拍摄意外中断，已保留图片。" : "上次共享意外中断，已保留截取的图片。"
        case "user", "stopped", "user_stopped": return nil
        case "batch_frames", "batch_bytes", "owner_bytes", "workspace_bytes", "limit":
            return kind == .camera ? "已达到存储上限并停止拍摄。将需要的图片加入草稿后，可清理未选图片。" :
                "已达到截图存储上限并停止共享。将需要的图片加入草稿后，可清理未选图片。"
        default: return kind == .camera ? "拍摄已停止，图片仍保留。" : "共享已停止，已截取的图片仍保留。"
        }
    }
}

private struct AIMobileScreenArchivePreview: Identifiable {
    let frame: AIMobileScreenArchiveFrame
    var id: String { frame.id }
}

// Core get 验证和图片解码都离开主线程；LazyVGrid 只加载当前可见缩略图。
private func aiScreenArchiveURL(context: AIMobileScreenArchiveContext,
                                frame: AIMobileScreenArchiveFrame) async throws -> URL {
    let worker = Task.detached(priority: .utility) {
        try Task.checkCancellation()
        return try AIMobileScreenFrameArchive.shared.fileURL(for: frame, context: context)
    }
    return try await withTaskCancellationHandler {
        let url = try await worker.value
        try Task.checkCancellation()
        return url
    } onCancel: { worker.cancel() }
}

private struct AIMobileScreenArchiveThumbnail: View {
    let context: AIMobileScreenArchiveContext
    let frame: AIMobileScreenArchiveFrame
    let revision: Int
    let failed: () -> Void
    @State private var url: URL?
    @State private var unavailable = false
    var body: some View {
        Group {
            if let url {
                RemoteIMAsyncImage(filePath: url.path, maximumPointSize: CGSize(width: 180, height: 180),
                    revision: UInt64(revision)) { image in
                    Image(uiImage: image).resizable().scaledToFit()
                } placeholder: { error in
                    if error { Text("图片不可用").font(AppTypography.detail).onAppear(perform: failed) }
                    else { ProgressView() }
                }
            } else if unavailable { Text("图片不可用").font(AppTypography.detail) }
            else { ProgressView() }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .onDisappear { url = nil }
        .task(id: "\(frame.id)-\(revision)") {
            unavailable = false
            do { url = try await aiScreenArchiveURL(context: context, frame: frame) }
            catch is CancellationError { }
            catch { unavailable = true; failed() }
        }
    }
}

private struct AIMobileScreenArchiveLargeImage: View {
    let context: AIMobileScreenArchiveContext
    let frame: AIMobileScreenArchiveFrame
    let close: () -> Void
    @State private var url: URL?
    @State private var failed = false
    @State private var revision = 0
    var body: some View {
        // Only the image canvas ignores safe areas. Its fit calculation must use
        // the full viewport; a screen-sized PNG already contains status/home bars.
        // Keep the close control in the outer, safe-area-aware container.
        GeometryReader { safeGeometry in
            ZStack(alignment: .topTrailing) {
                GeometryReader { viewport in
                    ZStack {
                        Color.black
                        if let url {
                            ImagePreviewBackdrop(filePath: url.path, viewportSize: viewport.size)
                        }
                        previewCanvas(viewport.size)
                    }.frame(width: viewport.size.width, height: viewport.size.height)
                }.ignoresSafeArea()
                Button(action: close) {
                    Image(systemName: "xmark").font(AppTypography.heading).padding(15)
                        .background(AppAppearance.panel, in: Circle())
                }
                .padding(16).accessibilityLabel("关闭大图")
                .accessibilityIdentifier("ai-screen-frame-large-close")
            }.frame(width: safeGeometry.size.width, height: safeGeometry.size.height)
        }
        .statusBarHidden()
        .task(id: revision) {
            failed = false
            do { url = try await aiScreenArchiveURL(context: context, frame: frame) }
            catch is CancellationError { }
            catch { failed = true }
        }
    }

    @ViewBuilder private func previewCanvas(_ viewport: CGSize) -> some View {
        Group {
            if let url {
                RemoteIMAsyncImage(filePath: url.path,
                    maximumPointSize: ImagePreviewZoomModifier.maximumDecodePointSize(for: viewport)) { image in
                    let scale = min(viewport.width / max(1, image.size.width),
                                    viewport.height / max(1, image.size.height))
                    let fitted = CGSize(width: image.size.width * scale, height: image.size.height * scale)
                    Image(uiImage: image).resizable().scaledToFit()
                        .frame(width: fitted.width, height: fitted.height)
                        .modifier(ImagePreviewZoomModifier(enabled: true,
                            imageSize: fitted, viewportSize: viewport))
                        .accessibilityLabel("截图大图")
                        .accessibilityIdentifier("ai-screen-frame-large-image")
                } placeholder: { decodeFailed in
                    if decodeFailed { Text("图片无法显示").foregroundStyle(.white) }
                    else { ProgressView().tint(.white) }
                }
            } else if failed {
                VStack(spacing: 12) {
                    Text("图片不可用或已删除").foregroundStyle(.white)
                    Button("重试") { revision += 1 }
                }
            } else { ProgressView().tint(.white) }
        }.frame(maxWidth: .infinity, maxHeight: .infinity)
    }

}
