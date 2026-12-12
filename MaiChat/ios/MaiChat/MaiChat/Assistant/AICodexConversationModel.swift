import Foundation
import MaiChatCore
import SwiftUI

@MainActor final class AICodexConversationModel: ObservableObject {
    static let shared = AICodexConversationModel()
    struct Session: Identifiable { let id: String; var title: String; var busy = false }
    struct Choice: Identifiable { let id: String; let provider: String; let efforts: [String] }
    @Published private(set) var sessions: [Session] = []
    @Published private(set) var selected = ""
    @Published private(set) var fragments: [AICreatorDisplayFragment] = []
    @Published private(set) var ready = false
    @Published private(set) var busy = false
    @Published private(set) var sending = false
    @Published private(set) var creating = false
    @Published var error: String?
    @Published var draft = ""
    @Published private(set) var model = ""
    @Published private(set) var effort = ""
    @Published private(set) var choices: [Choice] = []
    @Published private(set) var questions: [[String: Any]] = []
    @Published private(set) var hasMore = false
    @Published private(set) var loadingHistory = false
    private let backend = AICodexBackend()
    private var owner = "", cursor = ""
    private(set) var workspace = ""
    @Published private(set) var attachments: [String: [AIImportedFile]] = [:]
    private var emptyThreads: Set<String> = []
    private var opening = false
    var canConfigure: Bool { ready && !busy && !creating && !sending }
    var modelTitle: String {
        var settings = AIModelSettings()
        settings.selectModel(model)
        return settings.displayName
    }
    func resetForAccountChange() async {
        await open(owner: "")
    }
    func current(owner: String) -> Bool { !owner.isEmpty && owner == self.owner }
    func stage(_ files: [AIImportedFile], binding: UUID) -> Int {
        guard selectionRevision == binding, !selected.isEmpty, ready else { return 0 }
        let accepted = Array(files.prefix(max(0, 10 - (attachments[selected]?.count ?? 0))))
        attachments[selected, default: []].append(contentsOf: accepted)
        return accepted.count
    }
    func remove(_ file: AIImportedFile) {
        guard !sending else { return }
        attachments[selected]?.removeAll { $0 == file }
    }
    private var selectionRevision = UUID()
    var presentationBinding: UUID { selectionRevision }
    private var createRequest: String?
    private var createEffort: String?
    private var createRoute: String?
    private struct PreparedMessage: Sendable {
        let message: AIMessage
        let fields: [String: [String: FieldPage]]
        let permissions: [String: ConversationMessagePresentation.Permission]
        let fragments: [AICreatorDisplayFragment]
    }
    private var prepared: [String: PreparedMessage] = [:]
    private var olderRequests: Set<String> = []
    private var pendingReopen: String?
    private var replacementHistory: Set<String> = []
    private var pollTask: Task<Void, Never>?
    private var generation = UUID(), preparation = UUID()
    private var messages: [AIMessage] = []
    private var approvals: [String: [String: Any]] = [:]
    private var partTurns: [String: String] = [:]
    private var drafts: [String: String] = [:]
    private var loaded: Set<String> = []
    private var pendingSend: (id: String, thread: String, text: String, files: [AIImportedFile])?
    private struct PendingAction {
        let thread: String, expected: String
        let continuation: CheckedContinuation<Bool, Never>
    }
    private var pendingActions: [String: PendingAction] = [:]
    private func finishAction(_ id: String, accepted: Bool) {
        pendingActions.removeValue(forKey: id)?.continuation.resume(returning: accepted)
    }
    private func revokeActions() {
        let actions = pendingActions.values; pendingActions = [:]
        for action in actions { action.continuation.resume(returning: false) }
    }
    private func admitted(_ name: String, fields: [String: Any], expected: String) async -> Bool {
        guard pendingActions.count < 16 else { return false }
        let id = UUID().uuidString, thread = selected, epoch = generation
        return await withTaskCancellationHandler {
            await withCheckedContinuation { continuation in
                pendingActions[id] = PendingAction(thread: thread, expected: expected, continuation: continuation)
                Task {
                    guard generation == epoch, !Task.isCancelled,
                          await command(name, fields: fields, thread: thread, requestID: id) else {
                        finishAction(id, accepted: false); return
                    }
                    try? await Task.sleep(for: .seconds(15))
                    if pendingActions[id] != nil {
                        error = "尚未收到原始请求的确认，请先等待同步，勿重复提交。"
                        finishAction(id, accepted: false)
                    }
                }
            }
        } onCancel: { Task { @MainActor in self.finishAction(id, accepted: false) } }
    }
    private var pendingDetails: [String: (part: String, field: String)] = [:]
    private struct FieldPage: Sendable, Equatable {
        var text = "", cursor = "", error: String?
        var loaded = false, loading = false, more = false, truncated = false
    }
    private var details: [String: [String: FieldPage]] = [:]

    func open(owner: String) async {
        if self.owner != owner {
            generation = UUID(); selectionRevision = UUID(); preparation = UUID()
            sessions = []; messages = []; selected = ""; draft = ""; drafts = [:]
            fragments = []; questions = []; approvals = [:]; attachments = [:]; emptyThreads = []
            workspace = ""; ready = false; opening = false
        }
        guard !owner.isEmpty else {
            revokeActions()
            generation = UUID(); preparation = UUID(); pollTask?.cancel(); pollTask = nil; await backend.close()
            self.owner = ""; ready = false; selected = ""; sessions = []; messages = []; fragments = []
            approvals = [:]; questions = []; draft = ""; drafts = [:]; prepared = [:]
            error = "请先登录 MaiChat 账号"; return
        }
        if self.owner == owner, pollTask != nil || opening { return }
        let recovering = self.owner == owner
        if recovering { drafts[selected] = draft; pendingReopen = selected.isEmpty ? nil : selected }
        else { drafts = [:]; pendingReopen = nil }
        revokeActions()
        generation = UUID(); preparation = UUID(); let epoch = generation
        pollTask?.cancel(); pollTask = nil
        opening = true; self.owner = owner
        defer { if generation == epoch { opening = false } }
        await backend.close()
        guard generation == epoch else { return }
        selected = ""; sessions = []; messages = []; fragments = []
        ready = false; busy = false; sending = false; creating = false; createRequest = nil; approvals = [:]; questions = []
        prepared = [:]; olderRequests = []
        loaded = []; pendingSend = nil; pendingDetails = [:]; details = [:]; error = nil
        do {
            let environment = try AIMobileSharedToolEnvironmentRegistry.shared.environment(owner: owner)
            let routes = try routesData()
            try await backend.open(environment: environment, routes: routes)
            workspace = await backend.workspace
            guard generation == epoch else { return }
            pollTask = Task { [weak self] in
                while !Task.isCancelled {
                    guard let self, self.generation == epoch else { return }
                    do {
                        let data = try await self.backend.poll()
                        guard self.generation == epoch, !Task.isCancelled else { return }
                        self.consume(data)
                    }
                    catch {
                        if self.generation == epoch {
                            self.error = error.localizedDescription; self.ready = false; self.pollTask = nil; self.revokeActions()
                            await self.backend.close()
                        }
                        return
                    }
                    try? await Task.sleep(for: .milliseconds(100))
                }
            }
        } catch { self.error = error.localizedDescription }
    }

    private func routesData() throws -> Data {
        guard let response = maiMobileCodexModelCatalog() else { throw AIBackendError(message: "模型目录不可用") }
        defer { maiMobileCodexFree(response) }
        let object = try JSONSerialization.jsonObject(with: Data(String(cString: response).utf8)) as? [String: Any] ?? [:]
        let models = object["models"] as? [[String: Any]] ?? []
        let urls = ["glm": AIModelSettings.glmResponsesUrl, "deepseek": AIModelSettings.deepSeekUrl,
                    "openai": AIModelSettings.openAiUrl, "openrouter": AIModelSettings.openRouterUrl]
        var routes: [[String: Any]] = models.compactMap { entry in
            guard let provider = entry["provider"] as? String, let url = urls[provider] else { return nil }
            var model = entry; model.removeValue(forKey: "provider"); model["base_url"] = url; model["wire_api"] = "responses"
            return ["credential_binding": provider, "model": model]
        }
        choices = models.compactMap { m in
            guard let id = m["id"] as? String else { return nil }
            return Choice(id: id, provider: m["provider"] as? String ?? "", efforts: m["reasoning_efforts"] as? [String] ?? [])
        }
        #if DEBUG && targetEnvironment(simulator)
        if ProcessInfo.processInfo.arguments.contains("--owned-codex-mobile-ui-test"),
           let port = Int(ProcessInfo.processInfo.environment["MAICHAT_CODEX_TEST_PORT"] ?? ""),
           (1024...65535).contains(port) {
            routes = routes.filter { ($0["model"] as? [String: Any])?["id"] as? String == "gpt-6.1-sol" }.map {
                var route = $0, model = route["model"] as? [String: Any] ?? [:]
                model["base_url"] = "http://127.0.0.1:\(port)/v1"; route["model"] = model; return route
            }
            choices = choices.filter { $0.id == "gpt-6.1-sol" }
        }
        #endif
        model = choices.first?.id ?? ""
        return try JSONSerialization.data(withJSONObject: routes)
    }

    @discardableResult func command(_ name: String, fields: [String: Any] = [:], thread: String? = nil,
                                   requestID: String = UUID().uuidString) async -> Bool {
        let epoch = generation
        var value = fields; value["command"] = name; value["request_id"] = requestID
        if let thread { value["thread_id"] = thread }
        do {
            let data = try JSONSerialization.data(withJSONObject: value)
            _ = try await backend.request(data)
            return generation == epoch
        } catch { if generation == epoch { self.error = error.localizedDescription }; return false }
    }
    func create(modelRoute: String? = nil, initialEffort: String? = nil) async {
        guard ready, !creating else { return }
        creating = true; let id = UUID().uuidString; createRequest = id
        createEffort = initialEffort ?? effort; createRoute = modelRoute ?? model
        if !(await command("start", fields: ["model_route": modelRoute ?? model], requestID: id)) {
            if createRequest == id { createRequest = nil; creating = false }
        }
    }
    func select(_ id: String) async {
        guard id != selected else { return }
        drafts[selected] = draft; draft = drafts[id] ?? ""; selected = id; selectionRevision = UUID()
        prepared = [:]; olderRequests = []
        messages = []; fragments = []; approvals = [:]; questions = []; partTurns = [:]; details = [:]
        busy = sessions.first(where: { $0.id == id })?.busy ?? false
        cursor = ""; hasMore = false; loadingHistory = true; preparation = UUID()
        if loaded.contains(id) { await refresh(id, includesHistory: !emptyThreads.contains(id)) }
        else { _ = await command("resume", thread: id) }
    }
    private func refresh(_ id: String, includesHistory: Bool = true) async {
        // A new Core thread has no committed history row until its first input.
        // Its original live snapshot is the empty authoritative initial page.
        // Real resumes still read the actual paginated store and expose failures.
        if includesHistory {
            let request = UUID().uuidString; replacementHistory.insert(request)
            _ = await command("history", fields: ["limit": 50], thread: id, requestID: request)
        }
        _ = await command("live_snapshot", thread: id)
        _ = await command("pending_approvals", thread: id)
        _ = await command("pending_questions", thread: id)
        _ = await command("model_configuration", thread: id)
    }
    func older() async {
        guard hasMore, olderRequests.isEmpty else { return }
        let id = UUID().uuidString; olderRequests.insert(id); loadingHistory = true
        if !(await command("history", fields: ["limit": 50, "cursor": cursor], thread: selected, requestID: id)) {
            olderRequests.remove(id); loadingHistory = false
        }
    }
    func reloadLatest() async { guard !selected.isEmpty else { return }; loadingHistory = true; await refresh(selected) }
    func send(binding: UUID) async {
        guard binding == selectionRevision, ready, !selected.isEmpty, !sending, !creating else { return }
        let files = attachments[selected] ?? []
        guard !draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty || !files.isEmpty else { return }
        let pending = (id: UUID().uuidString, thread: selected, text: draft, files: files)
        // Native Send accepts text. Pass imported workspace references to the
        // approved file/IM tools. Do not claim raw media was sent to the model.
        let references = files.map { "工作区附件：" + $0.relativePath }
        let text = ([draft] + references).filter { !$0.isEmpty }.joined(separator: "\n")
        sending = true; pendingSend = pending
        if !(await command("send", fields: ["text": text], thread: pending.thread, requestID: pending.id)) {
            if pendingSend?.id == pending.id { sending = false; pendingSend = nil }
        }
        // Only an original Core receipt clears this draft. A queued C ABI call
        // is not evidence of submission; failed/unknown input is never resent.
    }
    func stop() async { _ = await command("interrupt", thread: selected) }
    func requiresNewConversation(_ id: String) -> Bool {
        !selected.isEmpty && choices.first(where: { $0.id == id })?.provider != choices.first(where: { $0.id == model })?.provider
    }
    func selectModel(_ id: String, effort: String) async {
        if selected.isEmpty { model = id; self.effort = effort; return }
        if requiresNewConversation(id) { await create(modelRoute: id, initialEffort: effort); return }
        _ = await command("select_model", fields: ["model_route": id, "effort": effort.isEmpty ? NSNull() : effort], thread: selected)
    }
    func approve(_ id: String, choice: String) async -> Bool {
        guard approvals[id] != nil else { return false }
        return await admitted("decide_approval", fields: ["approval_id": id, "choice_key": choice], expected: "approval_queued")
    }
    func answer(_ id: String, values: [[String]]) async -> Bool {
        guard questions.contains(where: { $0["id"] as? String == id }) else { return false }
        return await admitted("answer_question", fields: ["question_id": id, "answers": values], expected: "accepted")
    }
    func loadDetail(_ fragment: AICreatorDisplayFragment, field: String, binding: UUID) async {
        guard presentationBinding == binding, let turn = partTurns[fragment.id] else { return }
        var state = details[fragment.id]?[field] ?? FieldPage()
        guard !state.loading, !state.loaded || state.more else { return }
        let id = UUID().uuidString; pendingDetails[id] = (fragment.id, field)
        state.loading = true; state.error = nil; details[fragment.id, default: [:]][field] = state
        prepare()
        var fields: [String: Any] = ["turn_id": turn, "item_id": fragment.id,
            "field": field == "workingDirectory" ? "working_directory" : field, "max_bytes": 16384]
        if !state.cursor.isEmpty { fields["cursor"] = state.cursor }
        if !(await command("tool_field", fields: fields, thread: selected, requestID: id)) {
            pendingDetails[id] = nil; state.loading = false
            details[fragment.id, default: [:]][field] = state; prepare()
        }
    }

    private func consume(_ data: Data) {
        guard let batch = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else { return }
        if batch["ok"] as? Bool == false {
            error = "Codex 事件需要重新同步，请退出此页后重新进入。"
            ready = false; pollTask?.cancel(); pollTask = nil; revokeActions()
            Task { await backend.close() }; return
        }
        let events = batch["events"] as? [[String: Any]] ?? []
        guard !events.isEmpty else { return }
        for event in events {
            let kind = event["kind"] as? String ?? "", thread = event["thread_id"] as? String ?? ""
            let request = event["request_id"] as? String ?? ""
            if let action = pendingActions[request], action.thread == thread {
                if action.expected == kind { finishAction(request, accepted: true) }
                else if kind == "error" || kind == "adapter_error" { finishAction(request, accepted: false) }
            }
            if kind == "ready" {
                ready = true
                let reopen = pendingReopen; pendingReopen = nil
                let epoch = generation
                Task {
                    guard generation == epoch else { return }
                    await command("catalog")
                    if let reopen { await select(reopen) }
                }
            }
            if kind == "catalog", let payload = event["payload"] as? [String: Any] {
                for row in payload["items"] as? [[String: Any]] ?? [] {
                    guard let id = row["id"] as? String else { continue }
                    if !sessions.contains(where: { $0.id == id }) { sessions.append(.init(id: id, title: row["title"] as? String ?? "Codex 对话")) }
                }
            }
            if kind == "session_started" {
                let fresh = createRequest == request
                let initialEffort = fresh ? createEffort : nil
                let initialModel = createRoute ?? model
                if fresh { createEffort = nil; createRoute = nil; emptyThreads.insert(thread) }
                loaded.insert(thread)
                if !sessions.contains(where: { $0.id == thread }) { sessions.insert(.init(id: thread, title: "Codex 对话"), at: 0) }
                if createRequest == request || selected.isEmpty {
                    drafts[selected] = draft; selected = thread; draft = drafts[thread] ?? ""
                    selectionRevision = UUID(); preparation = UUID(); loadingHistory = true
                    messages = []; fragments = []; approvals = [:]; questions = []; prepared = [:]
                    partTurns = [:]; details = [:]; pendingDetails = [:]; cursor = ""; hasMore = false
                    createRequest = nil; creating = false
                }
                let epoch = generation
                if selected == thread {
                    Task {
                        guard generation == epoch else { return }
                        if let initialEffort, !initialEffort.isEmpty {
                            await command("select_model", fields: ["model_route": initialModel, "effort": initialEffort], thread: thread)
                        }
                        await refresh(thread, includesHistory: !fresh)
                    }
                }
            }
            if kind == "error" || kind == "adapter_error" {
                #if DEBUG && targetEnvironment(simulator)
                if ProcessInfo.processInfo.arguments.contains("--owned-codex-mobile-ui-test"),
                   let code = event["payload"] as? String,
                   code.range(of: "^[a-z_]{1,96}$", options: .regularExpression) != nil {
                    print("OWNED_CODEX_BACKEND_ERROR " + code)
                }
                #endif
                error = "Codex：" + (event["payload"] as? String ?? "请求失败")
                if pendingSend?.id == request { sending = false; pendingSend = nil }
                olderRequests.remove(request)
                if createRequest == request { createRequest = nil; creating = false }
                if thread == selected { loadingHistory = false }
            }
            for display in event["display"] as? [[String: Any]] ?? [] {
                if display["type"] as? String == "activity", let i = sessions.firstIndex(where: { $0.id == thread }) {
                    sessions[i].busy = display["busy"] as? Bool ?? false
                }
                if display["type"] as? String == "receipt" { apply(display); continue }
                guard thread == selected else { continue }
                apply(display)
            }
        }
        prepare()
    }
    private func decodeMessage(_ value: Any?) -> AIMessage? {
        guard let value, JSONSerialization.isValidJSONObject(value),
              let bytes = try? JSONSerialization.data(withJSONObject: value) else { return nil }
        if let dict = value as? [String: Any] {
            for part in dict["parts"] as? [[String: Any]] ?? [] {
                if let id = part["id"] as? String { partTurns[id] = part["turnId"] as? String ?? dict["turnId"] as? String }
            }
        }
        return try? JSONDecoder().decode(AIMessage.self, from: bytes)
    }
    private func upsert(_ value: AIMessage) {
        if let i = messages.firstIndex(where: { $0.id == value.id }) {
            for part in value.parts {
                if let old = messages[i].parts.first(where: { $0.id == part.id }), old.toolDetailIdentity != part.toolDetailIdentity {
                    details[part.id] = nil
                }
            }
            messages[i] = value
        }
        else { messages.append(value) }
    }
    private func apply(_ event: [String: Any]) {
        let type = event["type"] as? String ?? ""
        switch type {
        case "message": if let m = decodeMessage(event["value"]) { upsert(m) }
        case "history", "live":
            loadingHistory = false
            let page = (event["messages"] as? [Any] ?? []).compactMap(decodeMessage)
            if type == "history" {
                if replacementHistory.remove(event["requestId"] as? String ?? "") != nil { messages = page }
                else {
                    let ids = Set(page.map(\.id)); messages.removeAll { ids.contains($0.id) }; messages.insert(contentsOf: page, at: 0)
                }
                if olderRequests.remove(event["requestId"] as? String ?? "") != nil, messages.count > 150 {
                    messages.removeLast(messages.count - 150)
                }
                cursor = event["cursor"] as? String ?? ""; hasMore = event["hasMore"] as? Bool ?? false
            } else {
                for m in page { upsert(m) }; busy = event["busy"] as? Bool ?? false
                let removed = Set(event["removed"] as? [String] ?? []); messages.removeAll { removed.contains($0.id) }
            }
        case "delta":
            if let id = event["messageId"] as? String, let i = messages.firstIndex(where: { $0.id == id }),
               let partID = event["partId"] as? String, let p = messages[i].parts.firstIndex(where: { $0.id == partID }) {
                let m = messages[i]; var parts = m.parts; parts[p].text = (parts[p].text ?? "") + (event["text"] as? String ?? "")
                messages[i] = AIMessage(id: m.id, role: m.role, created: m.created, completed: m.completed, active: true, parts: parts)
            }
        case "removed": messages.removeAll { $0.id == event["id"] as? String }
        case "activity": busy = event["busy"] as? Bool ?? false
        case "receipt":
            if let pending = pendingSend, pending.id == event["requestId"] as? String {
                emptyThreads.remove(pending.thread)
                if let index = sessions.firstIndex(where: { $0.id == pending.thread }),
                   sessions[index].title == "Codex 对话", !pending.text.isEmpty {
                    sessions[index].title = String(pending.text.prefix(48))
                }
                attachments[pending.thread]?.removeAll { pending.files.contains($0) }
                if pending.thread == selected, draft == pending.text { draft = "" }
                if drafts[pending.thread] == pending.text { drafts[pending.thread] = "" }
                pendingSend = nil; sending = false
            }
        case "approval": if let id = event["id"] as? String { approvals[id] = event }
        case "approval_removed": if let id = event["id"] as? String { approvals[id] = nil }
        case "question":
            questions.removeAll { $0["id"] as? String == event["id"] as? String }; questions.append(event)
        case "question_removed": questions.removeAll { $0["id"] as? String == event["id"] as? String }
        case "tool_page":
            if let id = event["requestId"] as? String, let request = pendingDetails.removeValue(forKey: id) {
                var state = details[request.part]?[request.field] ?? FieldPage()
                state.text += event["text"] as? String ?? ""
                if state.text.utf8.count > 65536 {
                    state.text = String(state.text.suffix(16384)); state.truncated = true
                }
                state.loaded = true; state.loading = false; state.cursor = event["cursor"] as? String ?? ""
                state.more = event["hasMore"] as? Bool ?? false
                details[request.part, default: [:]][request.field] = state
            }
        case "model": model = event["model"] as? String ?? model; effort = event["effort"] as? String ?? ""
        case "failure":
            // A native request error has already supplied its concrete reason.
            // Do not replace it with the projection's generic failure label.
            if event["code"] as? String != "codex_request_failed" || error == nil {
                error = event["message"] as? String ?? "Codex 请求失败"
            }
            if let id = event["requestId"] as? String, let request = pendingDetails.removeValue(forKey: id) {
                var state = details[request.part]?[request.field] ?? FieldPage()
                state.loading = false; state.error = error
                details[request.part, default: [:]][request.field] = state
            }
        default: break
        }
    }
    private func prepare() {
        // The authoritative history stays in Core. Bound only this display page;
        // preparing Markdown/media never creates widgets or performs main I/O.
        if messages.count > 150 { messages.removeFirst(messages.count - 150) }
        let token = UUID(); preparation = token
        let source = messages, root = workspace, fields = details
        var preparedPermissions: [String: ConversationMessagePresentation.Permission] = [:]
        for approval in approvals.values {
            guard let part = approval["partId"] as? String, let id = approval["id"] as? String else { continue }
            let choices = (approval["choices"] as? [[String: String]] ?? []).map {
                ConversationMessagePresentation.Permission.Choice(id: $0["key"] ?? "", title: $0["title"] ?? "",
                    kind: $0["kind"] == "approve" ? .approve : ($0["kind"] == "remember" ? .remember : .reject))
            }
            preparedPermissions[part] = .init(targetID: id, choices: choices, title: approval["title"] as? String ?? "审批",
                summary: approval["summary"] as? String ?? "")
        }
        let permissions = preparedPermissions, previous = prepared, scopes = partTurns
        Task {
            let result = await Task.detached(priority: .userInitiated) {
                var cache: [String: PreparedMessage] = [:]
                var values = source.flatMap { message -> [AICreatorDisplayFragment] in
                    let ids = Set(message.parts.map(\.id))
                    let messageFields = fields.filter { ids.contains($0.key) }
                    let messagePermissions = permissions.filter { ids.contains($0.key) }
                    if let old = previous[message.id], old.message == message,
                       old.fields == messageFields, old.permissions == messagePermissions {
                        cache[message.id] = old; return old.fragments
                    }
                    var m = message
                    var parts = m.parts
                    for i in parts.indices {
                        if let values = fields[parts[i].id] { parts[i].input = values["input"]?.text; parts[i].output = values["output"]?.text; parts[i].error = values["error"]?.text }
                    }
                    m = AIMessage(id: m.id, role: m.role, created: m.created, completed: m.completed, active: m.active, parts: parts)
                    let fragments = AICreatorMessageProjection.prepare(m, workspace: root, downloaded: [:]).map { original in
                        var f = original
                        if m.created <= 0 { f.value.timestamp = nil }
                        f.value.permission = permissions[f.id]
                        if case .tool(var tool) = f.value.content {
                            if f.value.permission != nil {
                                tool.pending = true; tool.running = false; tool.status = "等待授权"
                            }
                            for (field, state) in messageFields[f.id] ?? [:] {
                                guard let kind = ConversationMessagePresentation.Tool.FieldKind(rawValue: field) else { continue }
                                tool.fields[kind] = .init(text: state.text, loading: state.loading,
                                    hasMore: state.more, loaded: state.loaded, error: state.error,
                                    retainedFromOffset: state.truncated ? 1 : 0)
                            }
                            f.value.content = .tool(tool)
                        }
                        return f
                    }
                    cache[message.id] = PreparedMessage(message: message, fields: messageFields,
                        permissions: messagePermissions, fragments: fragments)
                    return fragments
                }
                AICreatorMessageProjection.groupConsecutiveTools(&values, scopes: scopes)
                return (values, cache)
            }.value
            guard preparation == token else { return }; fragments = result.0; prepared = result.1
        }
    }
}
