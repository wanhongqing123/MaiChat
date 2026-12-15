#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// 所有来源共用的会话边界，不依赖 Qt、IM SDK、Rust 或 Agent 存储结构。
// identity 是宿主核验过的实际来源；正文、显示名称和导入历史都不能创建该身份。
struct MaiConversationIdentity {
    std::string backendId;
    std::string accountId;
    std::string conversationId;
};

// Display catalog metadata only; replay and storage ownership stay with the backend.
struct MaiConversationSessionInfo {
    std::string id;
    std::string title;
    std::string model;
    std::int64_t updatedMillis = 0;  // Owner catalog time, never the last viewer read.
};

struct MaiConversationScope {
    MaiConversationIdentity identity;
    std::uint64_t generation = 0;
};

struct MaiConversationCapabilities {
    bool send = false;
    bool interrupt = false;
    bool history = false;
    bool approvals = false;
    bool questions = false;
    bool toolDetails = false;
    bool modelSelection = false;
    bool permissionSettings = false;
};

enum class MaiConversationRole { User, Assistant, System };
enum class MaiConversationDirection { Incoming, Outgoing };
enum class MaiConversationDelivery { Sending, Sent, Received, Failed };
enum class MaiConversationPartKind { Text, Reasoning, Tool, Image, Audio, Video, File };
enum class MaiConversationToolState { Pending, Running, Completed, Failed, Canceled, Unknown };

struct MaiConversationPart {
    std::string id;
    MaiConversationPartKind kind = MaiConversationPartKind::Text;
    std::string text;
    std::string toolName;
    MaiConversationToolState toolState = MaiConversationToolState::Unknown;
    // 媒体引用由来源适配器按当前权限解析；统一协议不向 UI 下发可直接访问的私有路径。
    std::string attachmentId;
    // Original execution facts only. Missing values must never imply success.
    std::optional<double> durationMillis;
    std::optional<int> exitCode;
    // Identifies a read-only snapshot without embedding its output.
    std::string detailRevision;
};

struct MaiConversationQuote {
    std::string messageId;
    std::string preview;
    std::string senderId;
};

struct MaiConversationMessage {
    std::string id;
    std::string turnId;
    MaiConversationRole role = MaiConversationRole::Assistant;
    MaiConversationDirection direction = MaiConversationDirection::Incoming;
    MaiConversationDelivery delivery = MaiConversationDelivery::Received;
    std::string senderId;
    std::string recipientId;
    std::int64_t createdMillis = 0;
    std::int64_t completedMillis = 0;
    std::vector<MaiConversationPart> parts;
    std::optional<MaiConversationQuote> quote;
    bool imported = false;
};

struct MaiConversationSend {
    std::string text;
    std::vector<std::string> attachmentIds;
    std::string quotedMessageId;
};
struct MaiConversationInterrupt {
    std::string turnId;
};
struct MaiConversationHistoryRead {
    std::string cursor;
    unsigned limit = 40;
};
// Session settings and replies to individual approval prompts are independent.
// A missing policy indicates an unrecognized or managed configuration.
enum class MaiConversationPermissionPolicy { Ask, Assisted, FullAccess };
struct MaiConversationPermissionSelect {
    MaiConversationPermissionPolicy policy = MaiConversationPermissionPolicy::Ask;
};
struct MaiConversationPermissionState {
    std::string requestId;
    std::optional<MaiConversationPermissionPolicy> policy;
};
struct MaiConversationPermissionDecision {
    std::string permissionId;
    std::string choiceKey;
};
struct MaiConversationQuestionAnswer {
    std::string questionId;
    std::vector<std::vector<std::string>> answers;
};
struct MaiConversationModelSelect {
    std::string modelId;
    // Missing selects the source's model default; empty explicitly inherits.
    std::optional<std::string> effort;
};
struct MaiConversationModelOption {
    std::string id;
    std::vector<std::string> efforts;
    std::string title;
    std::string providerTitle;
    std::int64_t contextWindow = 0;
};
struct MaiConversationModelState {
    std::string requestId;
    std::string modelId;
    std::string effort;
    std::vector<MaiConversationModelOption> choices;
};
enum class MaiConversationToolField { Input, Output, Error, WorkingDirectory };
struct MaiConversationToolRead {
    std::string messageId;
    std::string partId;
    MaiConversationToolField field = MaiConversationToolField::Output;
    std::string cursor;
    unsigned maxBytes = 8192;
    std::string turnId;  // Original owning turn; never inferred from a tool/call ID.
    // The owner relay combines the command and directory for the existing
    // three-field remote protocol. Local views read them independently.
    bool structuredInput = false;
};

using MaiConversationCommandBody =
    std::variant<MaiConversationSend, MaiConversationInterrupt, MaiConversationHistoryRead,
                 MaiConversationPermissionDecision, MaiConversationQuestionAnswer, MaiConversationToolRead,
                 MaiConversationModelSelect, MaiConversationPermissionSelect>;
struct MaiConversationCommand {
    MaiConversationScope scope;
    // 由调用方稳定提供，重试必须复用；受理不是执行成功或轮次完成。
    std::string requestId;
    MaiConversationCommandBody body;
};

struct MaiConversationTextDelta {
    std::string messageId;
    std::string partId;
    std::string text;
};
struct MaiConversationMessageRemoved {
    std::string messageId;
};
struct MaiConversationHistoryResult {
    std::string requestId;
    // 单页按会话先后顺序排列；nextCursor 是继续读取更旧内容的来源原始游标。
    std::vector<MaiConversationMessage> messages;
    std::string nextCursor;
    bool hasMore = false;
};
struct MaiConversationToolPage {
    std::string requestId;
    std::string messageId;
    std::string partId;
    MaiConversationToolField field = MaiConversationToolField::Output;
    std::string text;
    std::string nextCursor;
    bool hasMore = false;
    std::string revision;
    std::uint64_t totalBytes = 0;
};
enum class MaiConversationPermissionChoiceKind { Approve, Remember, Reject };
struct MaiConversationPermissionChoice {
    std::string key;
    std::string title;
    MaiConversationPermissionChoiceKind kind = MaiConversationPermissionChoiceKind::Reject;
};
struct MaiConversationApproval {
    std::string permissionId;
    std::string messageId;
    std::string partId;
    std::vector<MaiConversationPermissionChoice> choices;
    std::string title;
    std::string summary;
    std::string turnId;
};
struct MaiConversationApprovalRemoved {
    std::string permissionId;
};
struct MaiConversationQuestionOption {
    std::string label;
    std::string description;
};
struct MaiConversationQuestionField {
    std::string id;
    std::string header;
    std::string prompt;
    std::vector<MaiConversationQuestionOption> options;
    bool allowOther = false;
    bool secret = false;
};
struct MaiConversationQuestion {
    // 来源真实的实时回复标识；不能从历史记录或模型调用名称恢复。
    std::string questionId;
    std::string messageId;
    std::string partId;
    std::string turnId;
    std::vector<MaiConversationQuestionField> fields;
};
struct MaiConversationQuestionRemoved {
    std::string questionId;
};
struct MaiConversationActivity {
    std::string turnId;
    bool running = false;
    // Unix milliseconds for display only. Zero means no source clock.
    std::int64_t startedMillis = 0;
};
// Current-turn display baseline only. It never admits input, recreates a reply
// handle, replaces durable history, or reports a command's terminal success.
struct MaiConversationLiveSnapshot {
    std::string requestId;
    std::vector<MaiConversationMessage> messages;
    std::vector<std::string> removedMessageIds;
    MaiConversationActivity activity;
    bool historyReady = true;
};
// Admission identifies the receiving turn only. It cannot clear a draft or
// fabricate a persisted user item when that turn fails before recording input.
struct MaiConversationInputTurn {
    std::string requestId;
    std::string turnId;
};
struct MaiConversationInputReceipt {
    std::string requestId;
    std::string messageId;
};
enum class MaiConversationTurnState { Completed, Failed, Canceled };
// Only the most recent sampling describes context occupancy. An absent
// window or a missing measurement must not be presented as zero usage.
struct MaiConversationUsage {
    std::int64_t total = 0;
    std::int64_t window = 0;
    std::int64_t input = -1;
    std::int64_t cached = -1;
    std::int64_t output = -1;
    std::int64_t reasoning = -1;
    std::int64_t cumulative = -1;
    std::string summary, detail;
    int usedPercent = -1;
};
struct MaiConversationTurnOutcome {
    std::string turnId;
    MaiConversationTurnState state = MaiConversationTurnState::Failed;
    // Only allowlisted categories, never raw upstream messages, URLs or credentials.
    std::string failureCode;
};
struct MaiConversationFailure {
    std::string requestId;
    std::string code;
    std::string message;
};
using MaiConversationEventBody = std::variant<
    MaiConversationCapabilities, MaiConversationMessage, MaiConversationTextDelta, MaiConversationMessageRemoved,
    MaiConversationHistoryResult, MaiConversationToolPage, MaiConversationApproval, MaiConversationQuestion,
    MaiConversationQuestionRemoved, MaiConversationInputReceipt, MaiConversationTurnOutcome, MaiConversationFailure,
    MaiConversationActivity, MaiConversationLiveSnapshot, MaiConversationApprovalRemoved, MaiConversationModelState,
    MaiConversationPermissionState, MaiConversationInputTurn, MaiConversationUsage>;
struct MaiConversationEvent {
    MaiConversationScope scope;
    std::uint64_t sequence = 0;
    MaiConversationEventBody body;
};

// 来源适配器的普通入口。调用有界且不阻塞 UI；存储、网络和核心调用在来源工作线程。
// 每个已受理命令通过事件返回真实凭据或失败。权限/身份必须在执行时由来源再次核验。
// 事件回调可能来自工作线程，必须快速返回；宿主排队后用 binding 再核投递代际。
// close 注销当前观察；调用线程和同步边界由具体来源约定。关闭观察不取消 Agent 轮次。
// 处理函数可以使观察失效；来源在每次投递前复核代际，不能在回调返回后继续使用已销毁的对象。
class MaiConversationSource {
public:
    using EventHandler = std::function<void(MaiConversationEvent)>;
    virtual ~MaiConversationSource();
    virtual MaiConversationCapabilities capabilities() const = 0;
    virtual void open(const MaiConversationScope& scope, EventHandler handler) = 0;
    virtual void dispatch(MaiConversationCommand command) = 0;
    virtual void close() = 0;
};

// 只负责宿主投递边界，不保存聊天历史、不授予权限。只能在同一宿主/UI线程使用。
// activate 每次都创建新代际，A→B→A 也不能恢复旧回调；序号只在当前代际内比较。
class MaiConversationBinding {
public:
    MaiConversationScope activate(MaiConversationIdentity identity);
    void invalidate();
    bool accepts(const MaiConversationScope& scope) const;
    bool deliver(const MaiConversationEvent& event);

private:
    MaiConversationScope mScope;
    std::uint64_t mLastSequence = 0;
    bool mActive = false;
};
