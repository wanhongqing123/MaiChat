// 文件作用：分发 Agent 事件并管理订阅者生命周期。
// 对外类型：MaiEventType、MaiEvent、MaiEventBus；线程、失败和生命周期以类型附近注释为准。
#pragma once
#include "MaiTurnContext.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "MaiTime.h"
#include "MaiContextStatus.h"

// ── 事件类型 ────────────────────────────────────────────────────
// 已有枚举值的顺序是原生宿主接口的一部分；新增事件只追加，不能挪动旧值。
// 流式增量供本地显示，完整正文及补充消费凭据则提供独立的已持久化边界。
enum class MaiEventType {
    SessionCreated,
    SessionUpdated,
    SessionDeleted,
    SessionIdle,
    SessionError,
    // detail=running 携带本轮准确 turnId；已登记活动轮次，尚未启动模型工作线程。
    SessionStatus,
    MessageUpdated,
    MessageRemoved,
    MessagePartUpdated,
    MessagePartDelta,
    MessagePartRemoved,
    PermissionAsked,
    PermissionReplied,
    // 模型中途问了用户一句，正等着回答。
    QuestionAsked,
    QuestionAnswered,
    // 外部上下文快照已原子发布。不是新用户输入/assistant 回执，不触发自动执行。
    ContextImported,
    // 一次完整成功的模型响应已落库；每个非空正文 part 一次，可能仍在同轮执行工具。
    MessageTextCommitted,
    // 补充已在安全点消费，新 assistant 已落库；先于其 MessageUpdated 广播。
    TurnSteeringApplied,
    // 同一轮次内的模型采样正在恢复，不代表新轮次开始、完成或失败。
    // detail 为宿主进度文案，不可回灌模型或当作助手正文提交。
    ModelRequestRetrying,
    // 同一 turn 的执行阶段；不表示新一轮启动或终止，detail 是稳定阶段名。
    TurnPhaseChanged,
    // 原始轮次的结果已持久化；turnId/messageId 均为初始 assistant ID。
    // 事件是查询通知，不把完成时间或正文存在误认为成功；详情从 getTurnOutcome 读取。
    TurnOutcomeUpdated,
    ContextStatusUpdated,
};

// 转成 "message.part.delta" 这类线上字符串。
const char* maiEventTypeToString(MaiEventType type);

// 同一次模型采样的实际恢复决定；仅供宿主展示，不是新轮次、工具重放或终态。
// attempt从1开始；limit是额外有限恢复上限，持续等网时为0。
// 等网资格必须读取waitingForConnection，不能从limit或英文detail推断。
struct MaiModelRetryStatus {
    int attempt = 0;
    int limit = 0;
    long delayMs = 0;
    bool waitingForConnection = false;
};

// 事件载荷。刻意做成扁平结构而不是一个 JSON 对象：流式期间每秒几十条，
// 走 JSON DOM 等于每条一堆堆分配。
struct MaiEvent {
    std::string id;  // evt_...
    MaiEventType type = MaiEventType::SessionStatus;
    std::string sessionId;
    std::string messageId;
    std::string partId;

    // MessagePartDelta 用：field 说明增量打在哪个字段上（"text" 等），delta 是这次追加的内容。
    // **只带增量，不带全量**——全量重推是 CPU 杀手。
    std::string field;
    std::string delta;

    // PermissionAsked / PermissionReplied 用。
    //
    // 单独一个字段而不是塞进 detail：权限事件同时要带"是哪一次请求"和"裁决是什么"两样东西，
    // 两样都往 detail 里挤，解析方就得约定分隔符——那种约定没人会去读，
    // 只会在某天出现带分隔符的内容时静默出错。
    //
    // 请求的工具名和参数不放在这里：它们已经在 partId 指向的那个 MaiToolPart 上了，
    // 重复一份就会有两个真相。
    std::string permissionId;

    // QuestionAsked / QuestionAnswered 用。和 permissionId 分开而不是共用一个
    // "requestId"：两种请求的回答方式完全不同（一个是枚举一个是文字），
    // 共用字段的话订阅方得先看 type 才知道这个 id 能拿去调哪个接口。
    std::string questionId;

    // 其它事件的附带信息（错误文本、标题、权限裁决等）。
    std::string detail;
    MaiMillis time = 0;

    // 提交凭据、running 状态及 Runner 的 MessagePartUpdated/SessionError 使用最初 activeTurnId；
    // assistant 分段变化不改变此身份。片段更新只证明该 ID 已落库，不能把
    // 尚未提交的正文、推理或工具参数当作可交付正文。
    // MessageTextCommitted 的 messageId/partId 指向完整正文，不代表轮次已经结束，
    // 也不把失败/取消的半截响应、推理或工具输出当作已提交正文。
    std::string turnId;
    // 仅 TurnSteeringApplied 使用，按实际消费顺序列出 user ID；messageId 是新 assistant。
    // 发布前用户状态及新 assistant 均已持久化。事件可早于提交线程返回，不提供历史重放。
    std::vector<std::string> inputMessageIds;
    // 只包含容量和阶段的宿主快照，不包含用户内容。异步 UI 不必再按“最新”读串轮次。
    std::optional<MaiContextStatus> contextStatus;
    // 仅ModelRequestRetrying携带，准确绑定sessionId/turnId；其它事件缺省为空。
    // 普通域值不含正文、凭据或JSON；detail仍保留既有控制台兼容文案。
    std::optional<MaiModelRetryStatus> modelRetry;
};

// ── 事件总线 ────────────────────────────────────────────────────
// 这是个观察者接口，**不是**任何一种网络协议。界面直接订阅就行：控制台、Qt、移动端、
// 嵌入式都是进程内订阅，不经过 HTTP。
//
// （曾经有过一个适配器把它翻译成 SSE 喂 Electron 界面，那层已经删了。
// 这个接口当时也一个字没改——它本来就不该知道下游是什么。）
//
// 线程契约：处理函数**在 publish 的那个线程上同步调用**，流式期间那就是网络读线程。
// 处理函数里不要做慢活，否则会拖慢模型读取；需要慢处理自己塞队列（控制台的渲染线程就是这么做的，
// 见 cli/MaiConsoleMain.cpp）。
class MaiEventBus {
public:
    using Handler = std::function<void(const MaiEvent&)>;
    using Token = std::uint64_t;

    MaiEventBus();
    ~MaiEventBus();
    MaiEventBus(const MaiEventBus&) = delete;
    MaiEventBus& operator=(const MaiEventBus&) = delete;

    // 订阅。返回的 token 拿来退订，**别丢掉**——丢了就退不掉了。
    //
    // 可以从任意线程调用，也可以在处理函数里面调（发布时用的是订阅表的快照，不会边遍历边改）。
    //
    // 新订阅者**看不到之前的事件**，这里没有回放。
    // 界面重连之后要自己去拉一次当前状态（listMessages / listPendingPermissions），
    // 否则断线那段时间发生的事就永远看不见了。
    Token subscribe(Handler handler);

    // 退订。token 不存在就什么也不做，不算错——重复退订、或者对着已经销毁的总线退订，都会走到这里。
    //
    // 注意：**退订返回之后，处理函数仍可能正在别的线程上执行**。处理函数捕获的东西要么活得够久，
    // 要么用 shared_ptr 保住。
    void unsubscribe(Token token);

    // 发布。**同步**调用所有处理函数，全部返回后这个函数才返回。
    //
    // 处理函数跑在**调用 publish 的这个线程**上，流式期间那是网络读线程。
    // 里面不许做慢活——有守卫盯着，违反了当场终止并打印原因（见 MaiBlockingCheck.h）。
    //
    // 处理函数里再 publish 是可以的（不持锁调用），但要自己小心别写成无限递归。
    //
    // 某个处理函数抛异常的话会一路往上抛，后面的处理函数收不到这条事件。所以处理函数不要抛。
    void publish(const MaiEvent& event);

    // 当前订阅者个数。给测试和诊断用，不要拿它做逻辑判断——读到的那一刻别的线程可能正在订阅或退订。
    std::size_t subscriberCount() const;

private:
    // pimpl。实现体叫 SubscriberTable 而不是 Implementation：后者任何一个 pimpl 类都能叫，
    // 等于没说。这个名字说的是它装什么——订阅表：处理函数、读写锁、下一个 token。
    //
    // 前向声明必须跟着写 struct（实现体内部全公开），否则 MSVC 报 C4099。
    struct SubscriberTable;
    std::unique_ptr<SubscriberTable> mSubscribers;
};
