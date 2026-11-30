// 文件作用：以普通任务 API 管理当前会话；调度和持久状态仍由同一 C++ 核心维护。
import MaiChatCore
import SwiftUI

@MainActor
struct AISessionTaskManagementView: View {
    @ObservedObject var model: AIAssistantModel
    let owner: AISessionTaskOwner
    @Environment(\.dismiss) private var dismiss
    @State private var tasks: [AISessionTaskSummary] = []
    @State private var nextOffset = 0
    @State private var hasMore = false
    @State private var loaded = false
    @State private var loading = false
    @State private var error: String?
    @State private var operation: Task<Void, Never>?
    @State private var editor: EditorItem?
    @State private var cancelTarget: AISessionTaskSummary?
    @State private var cancelRetry = AISessionTaskRetryIdentity()
    @State private var showsDetails = false

    private struct EditorItem: Identifiable {
        let id = UUID()
        let task: AISessionTaskSummary?
        let instruction: String
    }

    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                HStack(spacing: 12) {
                    Text("定时任务").font(AppTypography.title.weight(.semibold))
                    Spacer()
                    Button { start { await load(reset: true) } } label: {
                        Image(systemName: "arrow.clockwise").frame(width: 36, height: 44)
                    }
                    .disabled(loading).accessibilityLabel("刷新任务")
                    Button { operation?.cancel(); dismiss() } label: {
                        Image(systemName: "xmark").frame(width: 36, height: 44)
                    }
                    .accessibilityLabel("关闭").accessibilityIdentifier("ai-session-tasks-close")
                }
                .buttonStyle(.plain).foregroundStyle(AppAppearance.text)
                .padding(.horizontal, 20).padding(.vertical, 6)
                Divider().overlay(AppAppearance.border.opacity(0.5))
                List {
                    Group {
                        Section {
                            HStack {
                                Text("执行设备").foregroundStyle(AppAppearance.secondary)
                                Spacer()
                                Text(owner.displayName)
                            }.font(AppTypography.detail)
                            Text("所属应用需保持运行、设备唤醒且在线，任务可能消耗模型额度。")
                                .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                                .accessibilityIdentifier("ai-session-tasks-runtime-notice")
                        }
                        if let error {
                            Section {
                                Text(error).foregroundStyle(AppAppearance.danger).font(AppTypography.detail)
                                    .accessibilityIdentifier("ai-session-tasks-error")
                                Button("重新读取") { start { await load(reset: true) } }.disabled(loading)
                            }
                        }
                        Section {
                            Button { editor = EditorItem(task: nil, instruction: "") } label: {
                                Label("新建定时任务", systemImage: "plus")
                                    .font(AppTypography.detail.weight(.medium))
                            }
                            .disabled(loading).accessibilityIdentifier("ai-session-tasks-create")
                            if loading { ProgressView("正在读取任务…") }
                            if loaded && tasks.isEmpty && error == nil {
                                Text("这个会话还没有定时任务").foregroundStyle(AppAppearance.secondary)
                                    .accessibilityIdentifier("ai-session-tasks-empty")
                            }
                            ForEach(tasks) { task in
                                VStack(alignment: .leading, spacing: 7) {
                                    Button { start { await open(task) } } label: {
                                        VStack(alignment: .leading, spacing: 6) {
                                            HStack(alignment: .firstTextBaseline) {
                                                Text(task.title).font(AppTypography.detail.weight(.medium))
                                                Spacer(minLength: 10)
                                                Text(task.statusText).font(AppTypography.metadata)
                                                    .foregroundStyle(AppAppearance.secondary)
                                            }
                                            Text("\(task.intervalText) · \(task.canEdit ? "下次执行" : "计划时间") \(dateText(task.executeAtMs))")
                                                .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                                            if task.lastFinishedMs > 0 {
                                                Text("最近结束：\(dateText(task.lastFinishedMs)) · \(task.lastOutcome == "completed" ? "成功" : "失败")")
                                                    .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                                            }
                                        }.frame(maxWidth: .infinity, alignment: .leading)
                                    }
                                    .buttonStyle(.plain).disabled(loading)
                                    .accessibilityIdentifier("ai-session-task-" + task.taskID)
                                    if !task.error.isEmpty {
                                        Text(task.error + (task.errorTruncated ? "（错误摘要已截断）" : ""))
                                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.danger)
                                    }
                                    if task.canEdit {
                                        // Preserve the independent hit target: cancel must not open the editor.
                                        Button("取消任务", role: .destructive) { cancelTarget = task }
                                            .buttonStyle(.borderless).foregroundStyle(AppAppearance.danger)
                                            .font(AppTypography.metadata).disabled(loading)
                                            .accessibilityIdentifier("ai-session-task-cancel-" + task.taskID)
                                    }
                                }.padding(.vertical, 8)
                            }
                            if hasMore {
                                Button("继续读取") { start { await load(reset: false) } }.disabled(loading)
                            }
                        } header: { Text("当前会话").font(AppTypography.metadata) }
                        Section {
                            DisclosureGroup("任务说明", isExpanded: $showsDetails) {
                                Text("最多展示 200 条任务记录，不会删除更早的历史。重复为固定间隔，不是日历或夏令时规则。运行中的任务请通过会话的停止操作处理。")
                                Text("手机被挂起或强制退出时不能保证准时；执行仍遵守会话的正常模型与权限。")
                            }
                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        }
                    }
                    .listRowBackground(AppAppearance.panel)
                }
                .listStyle(.plain).scrollContentBackground(.hidden)
                .background(AppAppearance.panel)
            }
            .background(AppAppearance.panel)
            .toolbar(.hidden, for: .navigationBar)
            .task { await load(reset: true) }
            .onDisappear { operation?.cancel() }
            .onChange(of: model.sessionTaskOwner?.id) { value in
                if value != owner.id { operation?.cancel(); dismiss() }
            }
            .sheet(item: $editor) { value in
                AppSheetSurface {
                    AISessionTaskEditor(model: model, owner: owner, task: value.task,
                        originalInstruction: value.instruction) {
                            editor = nil
                            start { await load(reset: true) }
                        }
                }
            }
            .alert("取消这个定时任务？", isPresented: Binding(
                get: { cancelTarget != nil }, set: { if !$0 { cancelTarget = nil } }
            )) {
                Button("保留", role: .cancel) { cancelTarget = nil }
                Button("取消任务", role: .destructive) {
                    if let task = cancelTarget { start { await cancel(task) } }
                    cancelTarget = nil
                }
            } message: { Text("只取消尚未启动的计划，不会中断已开始的会话任务。") }
        }
    }

    private func dateText(_ milliseconds: Int64) -> String {
        Date(timeIntervalSince1970: Double(milliseconds) / 1000)
            .formatted(date: .abbreviated, time: .standard)
    }
    private func start(_ action: @escaping @MainActor () async -> Void) {
        operation?.cancel(); operation = Task { await action() }
    }
    @MainActor private func load(reset: Bool) async {
        guard !loading, model.isCurrentSessionTaskOwner(owner) else { return }
        loading = true; error = nil
        defer { loading = false }
        do {
            let offset = reset ? 0 : nextOffset
            let request = try AISessionTaskRequest(action: .list,
                requestID: "ios-task-" + UUID().uuidString,
                fields: ["offset": .integer(Int64(offset)), "limit": .integer(10)])
            let result = try await model.manageSessionTasks(owner: owner, request: request)
            try Task.checkCancellation()
            guard model.isCurrentSessionTaskOwner(owner) else { return }
            if reset { tasks = result.tasks ?? [] }
            else {
                // 两页之间任务可能完成并重排；吸收同 ID 的新状态，同时避免旧 revision 回滚。
                for row in result.tasks ?? [] {
                    if let index = tasks.firstIndex(where: { $0.id == row.id }) {
                        if row.revision >= tasks[index].revision { tasks[index] = row }
                    } else { tasks.append(row) }
                }
            }
            nextOffset = result.nextOffset ?? 0; hasMore = result.hasMore ?? false; loaded = true
        } catch is CancellationError { }
        catch { self.error = error.localizedDescription }
    }
    @MainActor private func open(_ task: AISessionTaskSummary) async {
        guard !loading else { return }
        loading = true; error = nil
        defer { loading = false }
        do {
            var pages = AISessionTaskInstructionPages(taskID: task.taskID, revision: task.revision)
            while !pages.isComplete {
                let request = try AISessionTaskRequest(action: .get,
                    requestID: "ios-task-" + UUID().uuidString, fields: [
                        "task_id": .string(task.taskID), "expected_revision": .integer(task.revision),
                        "instruction_offset_bytes": .integer(Int64(pages.nextOffset)),
                        "instruction_limit_bytes": .integer(4096)])
                let response = try await model.manageSessionTasks(owner: owner, request: request)
                try Task.checkCancellation(); try pages.append(response)
            }
            guard model.isCurrentSessionTaskOwner(owner) else { return }
            editor = EditorItem(task: task, instruction: try pages.text())
        } catch is CancellationError { }
        catch { self.error = error.localizedDescription }
    }
    @MainActor private func cancel(_ task: AISessionTaskSummary) async {
        guard !loading else { return }
        loading = true; error = nil
        do {
            let fields: [String: AISessionTaskValue] = ["task_id": .string(task.taskID)]
            let id = cancelRetry.requestID(for: try AISessionTaskRequest.fingerprint(action: .cancel, fields: fields))
            _ = try await model.manageSessionTasks(owner: owner,
                request: AISessionTaskRequest(action: .cancel, requestID: id, fields: fields))
            loading = false; await load(reset: true)
        } catch is CancellationError { loading = false }
        catch { loading = false; self.error = error.localizedDescription }
    }
}

@MainActor
private struct AISessionTaskEditor: View {
    @ObservedObject var model: AIAssistantModel
    let owner: AISessionTaskOwner
    let task: AISessionTaskSummary?
    let originalInstruction: String
    let saved: () -> Void
    @Environment(\.dismiss) private var dismiss
    @State private var title: String
    @State private var instruction: String
    @State private var date: Date
    @State private var repeating: Bool
    @State private var seconds: String
    @State private var error: String?
    @State private var saving = false
    @State private var showsAdvanced = false
    @State private var operation: Task<Void, Never>?
    @State private var retry = AISessionTaskRetryIdentity()

    init(model: AIAssistantModel, owner: AISessionTaskOwner, task: AISessionTaskSummary?,
         originalInstruction: String, saved: @escaping () -> Void) {
        self.model = model; self.owner = owner; self.task = task
        self.originalInstruction = originalInstruction; self.saved = saved
        _title = State(initialValue: task?.title ?? "")
        _instruction = State(initialValue: originalInstruction)
        _date = State(initialValue: task.map { Date(timeIntervalSince1970: Double($0.executeAtMs) / 1000) }
            ?? Date().addingTimeInterval(3600))
        _repeating = State(initialValue: (task?.repeatSeconds ?? 0) != 0)
        _seconds = State(initialValue: String(task.flatMap { $0.repeatSeconds > 0 ? $0.repeatSeconds : nil } ?? 3600))
    }
    private var editable: Bool { task?.canEdit ?? true }
    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                HStack(spacing: 12) {
                    Button("返回") { operation?.cancel(); dismiss() }
                        .disabled(saving).frame(minWidth: 44, minHeight: 44)
                    Spacer(minLength: 8)
                    Text(task == nil ? "新建定时任务" : "任务详情")
                        .font(AppTypography.title.weight(.semibold))
                    Spacer(minLength: 8)
                    if editable {
                        Button(task == nil ? "创建" : "保存") { operation = Task { await save() } }
                            .font(AppTypography.detail.weight(.semibold))
                            .foregroundStyle(AppAppearance.onAccent)
                            .padding(.horizontal, 14).frame(height: 36)
                            .background(AppAppearance.accent, in: RoundedRectangle(cornerRadius: 8))
                            .disabled(saving).accessibilityIdentifier("ai-task-save")
                    }
                }
                .buttonStyle(.plain).foregroundStyle(AppAppearance.text)
                .padding(.horizontal, 20).padding(.vertical, 6)
                Divider().overlay(AppAppearance.border.opacity(0.5))
                // Keep the ordinary Form and native date picker; only its visual
                // grouping changes. Draft fields and their state identity stay here.
                Form {
                    Group {
                        Section {
                            TextField("任务名称", text: $title).font(AppTypography.detail.weight(.medium))
                                .disabled(!editable || saving).accessibilityIdentifier("ai-task-title")
                            TextEditor(text: $instruction).font(AppTypography.detail).frame(minHeight: 130)
                                .disabled(!editable || saving).accessibilityIdentifier("ai-task-instruction")
                            HStack {
                                Text("名称 \(title.utf8.count)/240 字节")
                                Spacer()
                                Text("内容 \(instruction.utf8.count)/16384 字节")
                            }.font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        }
                        Section {
                            DatePicker("执行时间", selection: $date).disabled(!editable || saving)
                            Toggle("按固定间隔重复", isOn: $repeating).disabled(!editable || saving)
                                .accessibilityIdentifier("ai-task-repeating")
                            if repeating {
                                TextField("间隔（秒）", text: $seconds).keyboardType(.numberPad)
                                    .disabled(!editable || saving).accessibilityIdentifier("ai-task-repeat-seconds")
                                Text("60–31622400 秒；3600 为每小时，86400 为每 1 天。")
                                    .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                            }
                        } header: { Text("执行安排").font(AppTypography.metadata) }
                        Section {
                            DisclosureGroup("高级", isExpanded: $showsAdvanced) {
                                LabeledContent("执行设备", value: owner.displayName)
                                LabeledContent("时区", value: TimeZone.current.identifier)
                                Text("执行时沿用当前会话的模型和权限。固定间隔不随日历或夏令时改变。")
                            }
                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                            Text("需所属应用运行、设备唤醒且在线 · 可能消耗模型额度")
                                .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        }
                        if !editable { Text("已开始或结束的任务仅供查看，不会修改或中断当前轮次。") }
                        if let error { Text(error).foregroundStyle(AppAppearance.danger).accessibilityIdentifier("ai-task-editor-error") }
                        if saving { ProgressView("正在保存…") }
                    }
                    .listRowBackground(AppAppearance.panel)
                }
                .scrollContentBackground(.hidden).background(AppAppearance.panel)
            }
            .background(AppAppearance.panel)
            .toolbar(.hidden, for: .navigationBar)
            .interactiveDismissDisabled(saving)
            .onDisappear { operation?.cancel() }
            .onChange(of: model.sessionTaskOwner?.id) { value in
                if value != owner.id { operation?.cancel(); dismiss() }
            }
        }
    }
    @MainActor private func save() async {
        guard !saving, editable else { return }
        saving = true; error = nil
        defer { saving = false }
        do {
            let interval: Int64
            if repeating {
                guard let value = Int64(seconds) else { throw AISessionTaskError.invalid("请输入整数秒数") }
                interval = value
            } else { interval = 0 }
            let fields = try AISessionTaskEditing.fields(original: task,
                originalInstruction: task == nil ? nil : originalInstruction,
                title: title, instruction: instruction,
                executeAtMs: Int64((date.timeIntervalSince1970 * 1000).rounded()), repeatSeconds: interval)
            if !AISessionTaskEditing.hasChanges(fields) { dismiss(); return }
            let action: AISessionTaskAction = task == nil ? .create : .update
            let id = retry.requestID(for: try AISessionTaskRequest.fingerprint(action: action, fields: fields))
            _ = try await model.manageSessionTasks(owner: owner,
                request: AISessionTaskRequest(action: action, requestID: id, fields: fields))
            try Task.checkCancellation()
            guard model.isCurrentSessionTaskOwner(owner) else { return }
            saved(); dismiss()
        } catch is CancellationError { }
        catch { self.error = error.localizedDescription }
    }
}
