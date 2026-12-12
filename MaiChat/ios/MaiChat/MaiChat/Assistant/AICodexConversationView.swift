import MaiChatCore
import SwiftUI
import UIKit

// Backend-specific rows only. Creator owns navigation, scrolling, menus,
// the composer and tab bar for both engines. Keep live authority in the source.
struct AICodexConversationRows: View {
    @ObservedObject var model: AICodexConversationModel
    @Binding var followsLatest: Bool
    let historyAnchors: MessageHistoryAnchors
    @Environment(\.presentConversationMenu) private var presentMenu
    @State private var toolStates: [String: ConversationToolCardState] = [:]
    @State private var expandedGroups: Set<String> = []
    @State private var questionAnswers: [String: [String: String]] = [:]

    var body: some View {
        ForEach(model.fragments) { fragment in
            if let group = fragment.group, group.firstID == fragment.id {
                ConversationToolGroupHeader(id: group.id, title: group.summary,
                    expanded: expandedGroups.contains(group.id)) {
                    // A deliberate disclosure gesture owns its position;
                    // automatic tail following must not move its header.
                    followsLatest = false
                    if expandedGroups.contains(group.id) { expandedGroups.remove(group.id) }
                    else { expandedGroups.insert(group.id) }
                }.id(group.id).background(MessageHistoryRowMarker(anchors: historyAnchors, keys: [fragment.id]))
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
    }
    private func actions(_ fragment: AICreatorDisplayFragment) -> ConversationMessageActions {
        let selected = model.selected, generation = model.presentationBinding
        var actions = ConversationMessageActions(bindingID: "codex:" + selected + ":" + generation.uuidString,
            isCurrent: { model.selected == selected && model.presentationBinding == generation && !selected.isEmpty })
        actions.copyAll = { UIPasteboard.general.string = fragment.value.originalText }
        actions.copyRaw = actions.copyAll
        let menu = actions
        actions.showMenu = { frame in
            guard menu.isCurrent() else { return }
            presentMenu?(ConversationMenuRequest(value: fragment.value, actions: menu, frame: frame))
        }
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
