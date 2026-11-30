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

    private struct EditorItem: Identifiable {
        let id = UUID()
        let task: AISessionTaskSummary?
        let instruction: String
    }

    var body: some View {
        NavigationStack {
            List {
                Group {
                    Section {
                        Text("执行设备：\(owner.displayName)")
                            .font(AppTypography.detail.weight(.semibold))
                        Text("所属应用须保持运行，设备唤醒且在线。手机被挂起或强制退出时不能保证准时。任务可能消耗模型额度，执行时仍遵守会话的正常权限。")
                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                            .accessibilityIdentifier("ai-session-tasks-runtime-notice")
                    }
                    if let error {
                        Section {
                            Text(error).foregroundStyle(AppAppearance.danger).font(AppTypography.detail)
                                .accessibilityIdentifier("ai-session-tasks-error")
                            Button("重新读取") { start { await load(reset: true) } }
                                .disabled(loading)
                        }
                    }
                    Section {
                        Button { editor = EditorItem(task: nil, instruction: "") } label: {
                            Label("新建定时任务", systemImage: "plus")
                        }
                        .disabled(loading).accessibilityIdentifier("ai-session-tasks-create")
                        if loading { ProgressView("正在读取任务…") }
                        if loaded && tasks.isEmpty && error == nil {
                            Text("这个会话还没有定时任务").foregroundStyle(AppAppearance.secondary)
                                .accessibilityIdentifier("ai-session-tasks-empty")
                        }
                        ForEach(tasks) { task in
                            VStack(alignment: .leading, spacing: 8) {
                                Button { start { await open(task) } } label: {
                                    VStack(alignment: .leading, spacing: 5) {
                                        HStack {
                                            Text(task.title).font(AppTypography.detail.weight(.semibold))
                                            Spacer()
                                            Text(task.statusText).font(AppTypography.metadata)
                                                .foregroundStyle(AppAppearance.secondary)
                                        }
                                        Text(task.intervalText).font(AppTypography.metadata)
                                        Text("\(task.canEdit ? "下次执行" : "计划时间")：\(dateText(task.executeAtMs))")
                                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                                        if task.lastFinishedMs > 0 {
                                            Text("最近结束：\(dateText(task.lastFinishedMs)) · \(task.lastOutcome == "completed" ? "成功" : "失败")")
                                                .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                                        }
                                    }
                                }
                                .buttonStyle(.plain).disabled(loading)
                                .accessibilityIdentifier("ai-session-task-" + task.taskID)
                                if !task.error.isEmpty {
                                    Text(task.error + (task.errorTruncated ? "（错误摘要已截断）" : ""))
                                        .font(AppTypography.metadata).foregroundStyle(AppAppearance.danger)
                                }
                                if task.canEdit {
                                    // List 内两个按钮必须各自处理命中，取消不能被自动行操作带去详情。
                                    Button("取消任务", role: .destructive) { cancelTarget = task }
                                        .buttonStyle(.borderless)
                                        .foregroundStyle(AppAppearance.danger)
                                        .font(AppTypography.metadata).disabled(loading)
                                        .accessibilityIdentifier("ai-session-task-cancel-" + task.taskID)
                                }
                            }.padding(.vertical, 4)
                        }
                        if hasMore {
                            Button("继续读取") { start { await load(reset: false) } }.disabled(loading)
                        }
                    } header: { Text("当前会话") }
                      footer: { Text("最多展示 200 条任务记录，不会删除更早的历史。重复为固定间隔，不是日历或夏令时规则。运行中的任务请通过会话的停止操作处理。") }
                }
                .listRowBackground(AppAppearance.panel)
            }
            .scrollContentBackground(.hidden)
            .background(AppAppearance.groupedPage)
            .appNavigationTitle("定时任务")
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("关闭") { operation?.cancel(); dismiss() }
                        .accessibilityIdentifier("ai-session-tasks-close")
                }
                ToolbarItem(placement: .primaryAction) {
                    Button { start { await load(reset: true) } } label: { Image(systemName: "arrow.clockwise") }
                        .disabled(loading).accessibilityLabel("刷新任务")
                }
            }
            .task { await load(reset: true) }
            .onDisappear { operation?.cancel() }
            .onChange(of: model.sessionTaskOwner?.id) { value in
                if value != owner.id { operation?.cancel(); dismiss() }
            }
            .sheet(item: $editor) {value in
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
            Form {
                Group {
                    Section("任务内容") {
                        TextField("标题", text: $title).disabled(!editable || saving)
                            .accessibilityIdentifier("ai-task-title")
                        Text("\(title.utf8.count)/240 字节").font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        TextEditor(text: $instruction).font(AppTypography.detail).frame(minHeight: 150)
                            .disabled(!editable || saving).accessibilityIdentifier("ai-task-instruction")
                        Text("\(instruction.utf8.count)/16384 字节").font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                    }
                    Section("执行安排") {
                        DatePicker("首次／下次执行", selection: $date).disabled(!editable || saving)
                        Text("时区：\(TimeZone.current.identifier)").font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        Toggle("按固定间隔重复", isOn: $repeating).disabled(!editable || saving)
                            .accessibilityIdentifier("ai-task-repeating")
                        if repeating {
                            TextField("间隔（秒）", text: $seconds).keyboardType(.numberPad)
                                .disabled(!editable || saving).accessibilityIdentifier("ai-task-repeat-seconds")
                            Text("60–31622400 秒；例如 3600 为每小时，86400 为每 24 小时。")
                                .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                        }
                        Text("在所属设备应用运行、唤醒且在线时执行；按会话执行时的模型与权限运行，可能消耗模型额度。固定间隔不随日历或夏令时改变。")
                            .font(AppTypography.metadata).foregroundStyle(AppAppearance.secondary)
                    }
                    if !editable { Text("已开始或结束的任务仅供查看，不会修改或中断当前轮次。") }
                    if let error { Text(error).foregroundStyle(AppAppearance.danger).accessibilityIdentifier("ai-task-editor-error") }
                    if saving { ProgressView("正在保存…") }
                }
                .listRowBackground(AppAppearance.panel)
            }
            .scrollContentBackground(.hidden)
            .background(AppAppearance.groupedPage)
            .appNavigationTitle(task == nil ? "新建定时任务" : "任务详情")
            .interactiveDismissDisabled(saving)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) {
                    Button("返回") { operation?.cancel(); dismiss() }.disabled(saving)
                }
                if editable {
                    ToolbarItem(placement: .confirmationAction) {
                        Button(task == nil ? "创建" : "保存") { operation = Task { await save() } }
                            .disabled(saving).accessibilityIdentifier("ai-task-save")
                    }
                }
            }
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
