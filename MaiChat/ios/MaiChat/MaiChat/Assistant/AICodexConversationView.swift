import MaiChatCore
import SwiftUI
import UIKit

// Codex supplies another source to the same renderer; no TUI/app-server or
// separate message-card implementation is embedded in the mobile application.
struct AICodexConversationView: View {
    @EnvironmentObject private var appState: RemoteIMAppState
    @Environment(\.dismiss) private var dismiss
    @ObservedObject private var model = AICodexConversationModel.shared
    @State private var showsSessions = false
    @State private var toolStates: [String: ConversationToolCardState] = [:]
    @State private var followsLatest = true
    @State private var expandedGroups: Set<String> = []
    @StateObject private var historyAnchors = MessageHistoryAnchors()
    @State private var questionAnswers: [String: [String: String]] = [:]
    var body: some View {
        NavigationStack {
            VStack(spacing: 0) {
                ScrollViewReader { scroll in
                    ScrollView {
                        VStack(spacing: 12) {
                            if model.hasMore { Button("更早的消息") { Task { await model.older() } } }
                            if model.fragments.isEmpty {
                                Text(!model.ready ? "正在打开 Codex…" : model.loadingHistory ? "读取对话…" :
                                    model.selected.isEmpty ? "新建或选择一个 Codex 对话" : "暂无消息")
                                    .foregroundStyle(.secondary).padding()
                            }
                            ForEach(model.fragments) { fragment in
                                if let group = fragment.group, group.firstID == fragment.id {
                                    ConversationToolGroupHeader(id: group.id, title: group.summary,
                                        expanded: expandedGroups.contains(group.id)) {
                                        // A deliberate disclosure gesture owns its position;
                                        // automatic tail following must not move its header.
                                        followsLatest = false
                                        if expandedGroups.contains(group.id) { expandedGroups.remove(group.id) }
                                        else { expandedGroups.insert(group.id) }
                                    }.background(MessageHistoryRowMarker(anchors: historyAnchors, keys: [fragment.id]))
                                }
                                if fragment.group == nil || expandedGroups.contains(fragment.group!.id) {
                                    ConversationMessageView(value: fragment.value, actions: actions(fragment),
                                        toolState: Binding(get: { toolStates[fragment.id] ?? .init() }, set: { toolStates[fragment.id] = $0 }))
                                        .id(fragment.id)
                                        .background(MessageHistoryRowMarker(anchors: historyAnchors, keys: [fragment.id]))
                                }
                            }
                            ForEach(model.questions.indices, id: \.self) { index in
                                question(model.questions[index])
                            }
                            Color.clear.frame(height: 1).id("codex-latest")
                        }.padding(.horizontal, 16).padding(.vertical, 12)
                        .background(alignment: .bottom) {
                            MessageScrollPositionReader(
                                restoreInitialScrollableHistory: followsLatest && !model.fragments.isEmpty,
                                allowsBottomFollowing: followsLatest && !model.fragments.isEmpty,
                                userScrollAwayThreshold: 60, minimumOlderDragDistance: 24,
                                historyAnchors: historyAnchors,
                                historyScope: "codex:" + model.selected + model.presentationBinding.uuidString,
                                historyHead: model.fragments.first?.id ?? "", historyIsLoading: model.loadingHistory,
                                canLoadEarlier: model.hasMore && !model.loadingHistory,
                                onUserScroll: { followsLatest = false },
                                onUserReachedTop: { Task { await model.older() }; return model.hasMore }
                            ) { nearBottom in if nearBottom { followsLatest = true } }
                            .frame(height: 1)
                        }
                    }
                    .onChange(of: model.selected) { _ in followsLatest = true }
                    .overlay(alignment: .bottomTrailing) {
                        if !followsLatest {
                            Button("最新") { followsLatest = true; Task { await model.reloadLatest() } }
                                .padding(10).background(.regularMaterial, in: Capsule()).padding()
                        }
                    }
                    .accessibilityIdentifier("codex-conversation-messages")
                }
                if let error = model.error {
                    HStack { Text(error).font(.footnote).foregroundStyle(.red).accessibilityIdentifier("codex-error"); Spacer()
                        Button("关闭") { model.error = nil } }.padding(.horizontal)
                }
                Divider()
                HStack(alignment: .bottom) {
                    TextField("交给 Codex 做点什么…", text: $model.draft, axis: .vertical)
                        .lineLimit(1...6).accessibilityIdentifier("codex-composer")
                    if model.busy { Button { Task { await model.stop() } } label: { Image(systemName: "stop.fill") }.accessibilityLabel("停止") }
                    Button { Task { await model.send() } } label: { Image(systemName: "arrow.up.circle.fill").font(.title2) }
                        .disabled(!model.ready || model.selected.isEmpty || model.sending || model.draft.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                        .accessibilityLabel("发送").accessibilityIdentifier("codex-send")
                }.padding()
            }
            .background(AppAppearance.page)
            .navigationTitle("Codex")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .principal) {
                    VStack(spacing: 1) {
                        Text("Codex").font(.headline)
                        Text(model.model + (model.effort.isEmpty ? "" : " · " + model.effort))
                            .font(.caption2).foregroundStyle(.secondary).lineLimit(1)
                    }
                }
                ToolbarItem(placement: .navigationBarLeading) { Button("返回") { dismiss() } }
                ToolbarItemGroup(placement: .navigationBarTrailing) {
                    Menu {
                        ForEach(model.choices) { choice in
                            Menu(model.requiresNewConversation(choice.id) ? "新建 \(choice.id) 对话" : choice.id) {
                                Button("默认推理") { Task { await model.selectModel(choice.id, effort: "") } }
                                ForEach(choice.efforts, id: \.self) { effort in
                                    Button(effort) { Task { await model.selectModel(choice.id, effort: effort) } }
                                }
                            }
                        }
                    } label: { Image(systemName: "slider.horizontal.3") }.disabled(!model.ready || model.busy || model.creating)
                    Button { showsSessions = true } label: { Image(systemName: "list.bullet") }.accessibilityLabel("Codex 对话")
                    Button { Task { await model.create() } } label: { Image(systemName: "square.and.pencil") }
                        .disabled(!model.ready || model.creating).accessibilityLabel("新建 Codex 对话")
                }
            }
            .sheet(isPresented: $showsSessions) {
                NavigationStack {
                    List(model.sessions) { session in
                        Button { showsSessions = false; Task { await model.select(session.id) } } label: {
                            HStack { Text(session.title.isEmpty ? "Codex 对话" : session.title)
                                Spacer(); if session.busy { ProgressView() }
                                if session.id == model.selected { Image(systemName: "checkmark") } }
                        }.accessibilityIdentifier("codex-session-" + session.id)
                    }.navigationTitle("Codex 对话")
                        .toolbar { Button("完成") { showsSessions = false } }
                }
            }
        }
        .modifier(ConversationMessageMenuHost())
        .task(id: appState.maiChatAccountID) { await model.open(owner: appState.maiChatAccountID) }
        .onChange(of: model.selected) { _ in toolStates = [:]; questionAnswers = [:]; expandedGroups = [] }
    }
    private func actions(_ fragment: AICreatorDisplayFragment) -> ConversationMessageActions {
        let selected = model.selected, generation = model.presentationBinding
        var actions = ConversationMessageActions(bindingID: "codex:" + selected + ":" + generation.uuidString,
            isCurrent: { model.selected == selected && model.presentationBinding == generation && !selected.isEmpty })
        actions.copyAll = { UIPasteboard.general.string = fragment.value.originalText }
        actions.copyRaw = actions.copyAll
        actions.decidePermission = { id, choice in
            guard model.selected == selected, model.presentationBinding == generation else { return false }
            return await model.approve(id, choice: choice)
        }
        actions.loadTool = { Task {
            await model.loadDetail(fragment, field: "input", binding: generation)
            await model.loadDetail(fragment, field: "output", binding: generation)
        } }
        actions.loadToolField = { field in Task { await model.loadDetail(fragment, field: field.rawValue, binding: generation) } }
        return actions
    }
    @ViewBuilder private func question(_ question: [String: Any]) -> some View {
        if let id = question["id"] as? String, let fields = question["fields"] as? [[String: Any]] {
            VStack(alignment: .leading, spacing: 10) {
                ForEach(fields.indices, id: \.self) { index in
                    let field = fields[index], fieldID = field["id"] as? String ?? ""
                    Text(field["prompt"] as? String ?? "")
                    ForEach((field["options"] as? [[String: String]] ?? []).indices, id: \.self) { optionIndex in
                        let option = (field["options"] as? [[String: String]] ?? [])[optionIndex]
                        Button(option["label"] ?? "") { questionAnswers[id, default: [:]][fieldID] = option["label"] }
                    }
                    if field["allowOther"] as? Bool == true || (field["options"] as? [Any] ?? []).isEmpty {
                        if field["secret"] as? Bool == true { SecureField("回答", text: answerBinding(id, fieldID)) }
                        else { TextField("回答", text: answerBinding(id, fieldID)) }
                    }
                }
                Button("提交回答") {
                    let answers = fields.map { field in [questionAnswers[id]?[field["id"] as? String ?? ""] ?? ""] }
                    Task { _ = await model.answer(id, values: answers) }
                }.disabled(fields.contains { (questionAnswers[id]?[$0["id"] as? String ?? ""] ?? "").isEmpty })
            }.padding().background(AppAppearance.accentSoft, in: RoundedRectangle(cornerRadius: 12))
        }
    }
    private func answerBinding(_ id: String, _ field: String) -> Binding<String> {
        Binding(get: { questionAnswers[id]?[field] ?? "" }, set: { questionAnswers[id, default: [:]][field] = $0 })
    }
}
