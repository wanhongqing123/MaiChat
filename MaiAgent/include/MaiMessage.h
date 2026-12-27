// 文件作用：定义消息、消息片段和工具结果的核心数据结构。
// 对外类型：MaiTextPart、MaiReasoningPart、MaiImagePart、MaiVideoPart；线程、失败和生命周期以类型附近注释为准。
#pragma once

#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "MaiTime.h"
#include "MaiToolExecution.h"
#include "MaiModelContinuationState.h"
#include "MaiTurnOutcome.h"

// 一次对话里的消息和它的组成片段。
//
// **纯数据，没有行为**：不知道自己怎么被存、怎么上网、怎么变成 JSON。
// 领域模型独立于一切基础设施——换存储（内存 <-> SQLite）、换模型供应商、
// 换界面（Electron -> Qt）都不该动这个文件。
//
// 这也是为什么这里没有任何 include 指向 MaiSessionStore 或 MaiModelClient：依赖方向是单向的，
// 它们认识 MaiMessage，MaiMessage 不认识它们。
//
// ── 一条 assistant 消息长什么样 ────────────────────────────────
// 模型答一轮可能夹着工具调用，所以一条消息是若干**片段**按顺序排列的：
//
//   [reasoning "先看看文件"] [tool read(a.txt) -> "..."] [text "这个文件有两行"]
//
// 界面就按这个顺序渲染。片段顺序 = 生成顺序，
// 落库靠 id 的字典序还原（见 MaiIdGenerator.h 对单调性的许诺）。

// 原生响应的宿主分界：空reasoning、无供应商状态、created==0。真实流片段有实际创建时间。
// 不携带可见正文/思考，不发给模型；ID须在响应开始前预留，保证持久化重放顺序。
struct MaiMessagePart;
bool maiIsResponseBoundaryPart(const MaiMessagePart& part);

// ── 消息片段 ────────────────────────────────────────────────────
//
// 用 std::variant 而不是继承 + 虚函数，理由有三个：
//   - 片段在流式期间高频读写，variant 是值语义、无堆分配、cache 友好；
//   - 穷尽 visit 时编译器会提醒漏掉的分支，加新片段类型不会悄悄漏处理；
//   - 纯数据结构体可以直接聚合初始化，写测试时不用造工厂。

// 模型说给用户听的话。界面上显示的正文就是它。
struct MaiTextPart {
    std::string text;
};

// 模型的思考过程（OpenAI 协议里的 reasoning_content）。
//
// 可见草稿和 wire 要求的原始续接状态分开。不能用显示文本伪造带签名的思考项；
// wire 是否重放文字或完整状态由原 provider/model 的实际契约决定。
//
// 界面上通常折叠显示，所以它和 MaiTextPart 必须是**两个片段**而不是拼在一起：混成一个的话，
// 界面没办法只折叠思考那一段。
struct MaiReasoningPart {
    // 所在part.created==0且text/continuation都为空时，是宿主原生响应边界（见下方谓词）；
    // 与真实流中可能产生的空思考分开，不能在opaque载体和它的工具投影中间切断。
    std::string text;
    // 每次成功响应独立保存，可为空文本。仅用于持久化和同来源模型续接，
    // UI/普通历史展示不输出它，也不能在上下文裁剪时截断或从同批工具中间切开。
    std::optional<MaiModelContinuationState> continuation;
};

// 一轮消息附带的图片。用户消息里的图片来自宿主文件选择器；assistant 消息里的图片来自
// 已获批准的宿主工具。path 可以是工作目录相对路径，也可以是这两类可信来源给出的绝对路径；
// 只有模型线格式层读取它，模型参数不能凭空创建这种片段。
struct MaiImagePart {
    std::string path;
    std::string mimeType;
};

// 用户消息附带的本地视频。宿主保存文件并保持相对路径稳定；
// 上下文构造器再把该路径交给模型。
struct MaiVideoPart {
    std::string path;
    std::string mimeType;
};

// 同一会话中对旧消息的引用，插入前须验证源消息 ID。
// 预览仅用于显示；上下文构造器按 ID 查原消息并提供真实媒体路径，
// 因而预览文本不会成为文件访问授权依据。
struct MaiQuotePart {
    std::string messageId;
    std::string preview;
};

// 一次工具调用走到哪一步了。
//
// 这几个值和 SQLite 里 parts.state 列的数字绑死（见 MaiSqliteStore.cpp），**不要改它们的顺序**，
// 库里已经存下的行不会跟着变。加新值往后追加。
enum class MaiToolState {
    // 等用户授权。会改东西的工具（write）在闸门那儿停下时就是这个状态，界面靠它显示"等待授权"。
    // 见 MaiPermission.h。
    Pending,
    Running,    // 正在执行
    Completed,  // 跑完了，output 有效
    Error,      // 失败了，error 和 output 都放着失败原因（要回灌给模型）
    Canceled,   // 用户取消或授权超时；保留原因，但界面不显示为执行失败
};

const char* maiToolStateToString(MaiToolState state);

// 一次工具调用。从"模型说要调"到"结果回来了"，全程是**同一个片段**在原地更新状态，
// 不是每一步新建一个——界面据此做增量刷新，新建的话工具卡会闪。
struct MaiToolPart {
    std::string tool;  // read / write / glob / grep ...
    // 模型给的 tool_call_id，回灌结果时要**原样带回**。对不上的话模型认不出这是哪次调用的结果，
    // 下一轮会把同样的工具再调一遍。
    std::string callId;
    // 参数的 JSON 原文。核心**不解析**它，原样交给工具实现去解——这样加新工具不用动核心的任何代码。
    std::string input;
    // 成功时的输出。会被塞进上下文喂给模型，
    // 所以有长度上限（见 MaiFileTools.cpp 里的 kMaxOutputBytes），截断时会明确告诉模型。
    std::string output;
    // 失败原因。**失败时 output 里放的是同一句话**——模型要知道失败了才能换个做法，
    // 而它只读 tool 消息的 content。
    std::string error;
    MaiToolState state = MaiToolState::Pending;
    // 宿主/工具提供的执行事实，与 output/error 的原始协议文本分开持久化。
    // 旧消息可无值；不能把没有事实解释成“未执行”或“可安全重试”。
    std::optional<MaiToolExecution> execution;
    // 0 为旧记录，模型正文保持原文；1 为新执行产物，可在首次发送前固定模型投影。
    // 版本只在创建工具片段时指定，不能在重建历史时追溯升级旧记录。
    unsigned int modelOutputVersion = 0;
};

using MaiMessagePartBody = std::variant<MaiTextPart, MaiReasoningPart, MaiImagePart, MaiToolPart,
                                        MaiVideoPart, MaiQuotePart>;

struct MaiMessagePart {
    // prt_...，**创建后永不改变**。
    //
    // 界面靠它做增量更新：message.part.delta 事件只带 partId 和这次新增的内容，
    // 界面找到对应的片段往后追加。id 变了就等于换了个片段，界面会当成新的渲染一遍。
    std::string id;
    MaiMessagePartBody body;
    MaiMillis created = 0;
    // 未成功确认的模型采样草稿。正文/推理仍可显示，但不得用于后续推理或摘要。
    // 新流在首次落库时即置 true，完整响应成功且持久化后清除；失败/取消保留。
    // 旧数据默认为 false；工具与用户附件不使用该位，不能据此推断工具是否执行。
    bool modelDraft = false;
};

// 原生响应的宿主分界：空reasoning、无供应商状态、created==0。真实流片段有实际创建时间。
// 不携带可见正文/思考，不发给模型；ID须在响应开始前预留，保证持久化重放顺序。
bool maiIsResponseBoundaryPart(const MaiMessagePart& part);

// ── 消息 ────────────────────────────────────────────────────────

// 只有两种角色。
//
// 没有 System：系统提示词是 MaiContextBuilder 在组装请求时**临时加**的，不属于对话历史，
// 也不该被存下来或显示给用户。没有 Tool：工具结果是 assistant 消息里的一个片段（MaiToolPart），
// 不是独立的一条消息——那是 OpenAI 线格式的事，翻译发生在 MaiResponsesClient。
enum class MaiRole {
    User,
    Assistant,
};

const char* maiRoleToString(MaiRole role);

// 由存储的已发布上下文导入账本恢复的只读来源事实。
// 仅说明这条消息来自哪个来源/来源记录；不改变正文、角色，也不是执行或文件访问授权。
// 普通 putMessage 的同名输入字段不建立此事实，宿主不得从正文形状自行补造。
struct MaiContextImportOrigin {
    std::string sourceKey;
    std::string sourceId;
};

struct MaiMessage {
    std::string id;  // msg_...
    MaiRole role = MaiRole::User;
    // 按生成顺序。界面直接照这个顺序渲染。
    std::vector<MaiMessagePart> parts;
    MaiMillis created = 0;
    // 这一轮结束的时间。**0 表示还在进行中**——流式期间 assistant 消息
    // 一直是 0，直到 MaiTurnRunner::finish 填上。
    MaiMillis completed = 0;

    // 仅用于用户输入的接收凭据和持久队列，不作为正文或模型协议内容。
    // requestId 在会话内唯一；pendingInput=true 时仍向界面展示，但不能提前进入模型上下文。
    std::string inputRequestId;
    bool pendingInput = false;

    // 仅标准存储的导入读取路径赋值；普通消息保持无值。追加在数据尾部，保留原聚合字段顺序。
    // 模型上下文仍使用原 role/parts；宿主可据此选择单独的显示投影，不能把导入资料升为真实回复。
    std::optional<MaiContextImportOrigin> contextImportOrigin;

    // 仅初始 assistant 持有整轮状态，分段 completed 不替代此终态。
    // 追加末尾保留旧聚合字段位置；无值表示旧数据/导入资料，没有可推断的执行结果。
    std::optional<MaiTurnOutcome> turnOutcome;
    // 直接提交的首条用户输入与核心 assistant 分段指向同一初始 assistant。
    // 历史或其他未指定轮次的数据可为空，不能按相邻位置猜归属。
    std::string turnId;

    bool isInProgress() const;

    // 把所有 MaiTextPart 拼起来。reasoning 和 tool 片段**不算**。
    //
    // 用在两个地方：给会话起标题（取用户第一句话），
    // 以及把历史组装成上下文时还原 assistant 说过的话。两处都只要"说出来的话"，
    // 不要草稿也不要工具输出。
    std::string text() const;
};
