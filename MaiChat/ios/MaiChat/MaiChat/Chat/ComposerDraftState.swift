// 文件作用：保存聊天输入草稿及其变更状态，避免页面切换时丢失尚未发送的内容。
// 按账号与联系人保存未发送文本、附件和引用目标。
// 切换会话只更换当前草稿视图，不清除其他联系人的输入。
import Combine
import Foundation
import MaiChatCore

// IM 和创作中心共用提示列表。IM 原样发文字，连接器由会话所属电脑解释命令。
struct RemoteIMSlashCommand: Identifiable {
    let command: String
    let label: String

    var id: String { command }
    var name: String { String(command.dropFirst()).trimmingCharacters(in: .whitespaces) }

    static func suggestions(for text: String) -> [Self] {
        let query = text.trimmingCharacters(in: .whitespaces).lowercased()
        guard query.hasPrefix("/") else { return [] }
        return remoteIMSlashCommands.filter { $0.command.hasPrefix(query) }
    }
}

let remoteIMSlashCommands: [RemoteIMSlashCommand] = [
    .init(command: "/status", label: "查看状态"),
    .init(command: "/plan", label: "切换 Plan"),
    .init(command: "/build", label: "切换 Build"),
    .init(command: "/models", label: "模型列表"),
    .init(command: "/model ", label: "模型/推理"),
    .init(command: "/goal ", label: "管理 Goal"),
    .init(command: "/btw ", label: "子任务"),
    .init(command: "/interrupt", label: "中断任务"),
    .init(command: "/compact", label: "压缩上下文"),
    .init(command: "/clear", label: "清空上下文"),
    .init(command: "/help", label: "命令帮助")
]

struct AIConnectorCommand {
    let name: String
    let argument: String
    let input: String

    // 只接受完整命令名。粘贴绝对路径或未知的斜杠文本仍按普通消息处理。
    init?(_ text: String) {
        let input = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard input.hasPrefix("/") else { return nil }
        let token = input.prefix { !$0.isWhitespace }
        let name = token.dropFirst().lowercased()
        guard remoteIMSlashCommands.contains(where: { $0.name == name }) else { return nil }
        self.input = input
        self.name = name
        argument = String(input.dropFirst(token.count)).trimmingCharacters(in: .whitespacesAndNewlines)
    }

    var requiresConfirmation: Bool { name == "clear" || (name == "goal" && argument == "clear") }

    var validationError: String? {
        if !argument.isEmpty && !["model", "goal", "btw"].contains(name) { return "此命令不接受参数" }
        if argument.utf8.count > 8192 || argument.contains("\0") { return "命令参数无效或过长" }
        if name == "btw" && argument.isEmpty { return "请在 /btw 后输入子问题" }
        return nil
    }
}

enum AIComposerSubmissionPolicy {
    static func submittedText(
        currentText: String,
        replacing range: NSRange,
        with replacementText: String
    ) -> String? {
        guard replacementText.last?.isNewline == true else { return nil }
        let current = currentText as NSString
        guard range.location <= current.length,
              range.length <= current.length - range.location
        else { return nil }
        var submitted = current.replacingCharacters(in: range, with: replacementText)
        while submitted.last?.isNewline == true { submitted.removeLast() }
        return submitted
    }
}

/// UITextView 持有实时编辑状态；周围 SwiftUI 控件只观察呈现变化。
/// 外部替换草稿时仍须使编辑器的旧状态失效。
@MainActor
final class RemoteIMDraftState: @preconcurrency ObservableObject {
    let objectWillChange = ObservableObjectPublisher()
    private var storedQuote: RemoteIMQuote?
    // Only the placeholder observes emptiness. UIKit still owns the live
    // edit, and the same draft setter handles sends, restores and dictation.
    final class Prompt: ObservableObject {
        @Published fileprivate(set) var visible = true
    }
    let prompt = Prompt()
    private var storedText = "" {
        didSet {
            if oldValue.isEmpty != storedText.isEmpty { prompt.visible = storedText.isEmpty }
        }
    }
    private var commandQuery: String?
    private var selectedConversation: String?
    private var draftsByConversation: [String: ConversationDraft] = [:]

    private struct ConversationDraft {
        let text: String
        let quote: RemoteIMQuote?
    }

    func selectConversation(ownerUserID: String, peerUserID: String) {
        let key = ownerUserID + "\u{0}" + peerUserID
        guard selectedConversation != key else { return }
        guard let previous = selectedConversation else {
            selectedConversation = key
            return
        }
        if storedText.isEmpty && storedQuote == nil {
            draftsByConversation.removeValue(forKey: previous)
        } else {
            draftsByConversation[previous] = ConversationDraft(text: storedText, quote: storedQuote)
        }
        selectedConversation = key
        let restored = draftsByConversation.removeValue(forKey: key)
        text = restored?.text ?? ""
        quote = restored?.quote
    }

    var text: String {
        get { storedText }
        set {
            guard newValue != storedText else { return }
            objectWillChange.send()
            storedText = newValue
            commandQuery = Self.query(in: newValue)
        }
    }

    var quote: RemoteIMQuote? {
        get { storedQuote }
        set {
            guard newValue != storedQuote else { return }
            objectWillChange.send()
            storedQuote = newValue
        }
    }

    func updateFromEditor(_ value: String) {
        guard value != storedText else { return }
        // Return-key availability and the long-press gesture
        // belong to UITextView. Only slash suggestions need surrounding UI.
        let next = Self.query(in: value)
        if next != commandQuery { objectWillChange.send() }
        storedText = value
        commandQuery = next
    }

    private static func query(in text: String) -> String? {
        let first = text.unicodeScalars.first { !CharacterSet.whitespaces.contains($0) }
        return first == "/" ? text.trimmingCharacters(in: .whitespaces) : nil
    }
}
