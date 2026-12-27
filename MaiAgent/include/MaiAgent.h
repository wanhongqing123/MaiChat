// 文件作用：组织 Agent 的公开操作、事件流和会话执行入口。
// 对外类型：MaiCreateSession、MaiUpdateSession、MaiDeleteSession、MaiClearMessages；线程、失败和生命周期以类型附近注释为准。
#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "MaiError.h"
#include "MaiContextImport.h"
#include "MaiEventBus.h"
#include "MaiMessage.h"
#include "MaiModelClient.h"
#include "MaiModelToolCatalog.h"
#include "MaiConversationHistory.h"
#include "MaiContextCheckpointRead.h"
#include "MaiPermission.h"
#include "MaiQuestion.h"
#include "MaiSubAgent.h"
#include "MaiSession.h"
#include "MaiSessionStore.h"
#include "MaiSkillManager.h"
#include "MaiTool.h"
#include "MaiToolDetail.h"
#include "MaiToolOutput.h"

// ── 能提交给核心的操作 ──────────────────────────────────────────
// 形状抄 codex（它的 core 对外就 submit(Op) / next_event() 两个方法）。
// 做成一个封闭的 variant 而不是一堆方法，是为了让"核心能做什么"可枚举：
// 加能力时编译器会强制每个 visit 都处理到，不会有人忘了改某个分支。
struct MaiCreateSession {
    std::string directory;
    std::string title;
    std::string model;
    // 空串继承宿主默认；显式值按所选型号校验，OpenAI 五档，其余保留 low/high/max。
    // 追加末尾保留原三字段聚合初始化。
    std::string reasoningEffort;
};

struct MaiUpdateSession {
    std::string sessionId;
    // 空表示不改；非空须通过 maiValidateSessionTitle，并持久标记为显式名称。
    // 即使用户名称恰好等于占位标题，自动命名也不会再覆盖它。
    std::string title;
    std::string model;
    std::string agent;
    // 移动端更新后，应用沙箱的绝对路径可能改变。调用方传入当前工作目录时，
    // 必须同步修正持久化会话，否则历史图片仍会从旧容器路径读取。
    std::string directory;
    // nullopt 不显式设置；有值但空串恢复继承；非空按目标型号校验。
    // 仅切换型号时，原 medium/xhigh 在不支持它们的型号下原子归一到 high。
    // 与 model/title 等同一次校验和写入；非法值不产生部分更新。
    // 修改 model/effort 时目标活动轮次返回 Busy，改名/修正目录保持原语义。
    // 追加末尾保留原五字段聚合初始化。
    std::optional<std::string> reasoningEffort;
};

struct MaiDeleteSession {
    std::string sessionId;
};

// 清掉这个会话的聊天记录，**会话本身留着**。
//
// 为什么不用"删了再建一个"顶替：
//
//   1. 会换 id。界面上只有一个固定的 AI 助手会话，换 id 意味着它要重新去认。
//   2. **会把"本会话都允许"那份授权记录一起丢掉**（MaiDeleteSession 里明确清了它）。
//      用户点"清空重来"想丢的是聊天记录，不是他刚给过的授权——而这件事他感觉不到，
//      只会发现它又开始一个一个问了。
//
// 正在跑的时候不让清（返回 Busy）：那一轮的 assistant 消息还在往库里写，
// 清了它下一次 putMessage 又会把消息塞回来，最后剩一条来历不明的半截记录。
// 界面应该先 MaiInterrupt，再清。
struct MaiClearMessages {
    std::string sessionId;
};

// 发一轮消息。**立刻返回**，真正的输出全部走事件流。
struct MaiSendPrompt {
    std::string sessionId;
    std::string text;
    std::vector<MaiModelImage> images;
    std::vector<MaiVideoPart> videos;
    std::string quotedMessageId;
    // 可选的受理前置条件：精确匹配 MaiSession.directory 的原始值，不是规范化路径。
    // 非空时在 Runtime 锁内重新读取、核对后才保存首条用户消息；失配拒绝且不留启动占位。
    // 空值保持普通本地调用的既有语义。绑定宿主在准备/授权之后仍须提供此原始快照。
    // 此字段仅用于直接提交；持久化 MaiEnqueuePrompt 不支持非空目录 guard。
    std::string expectedDirectory = {};

    MaiSendPrompt(std::string sessionId, std::string text);
    MaiSendPrompt(std::string sessionId, std::string text, std::vector<MaiModelImage> images);
    MaiSendPrompt(std::string sessionId, std::string text, std::vector<MaiModelImage> images,
                  std::vector<MaiVideoPart> videos);
    MaiSendPrompt(std::string sessionId, std::string text, std::vector<MaiModelImage> images,
                  std::vector<MaiVideoPart> videos, std::string quotedMessageId);
};

// 补充指定的正在运行轮次，不中断模型传输或当前工具，也不另起一轮。
// turnId 必须是该轮最初的 assistant ID（activeTurnId），后续 assistant 分段不改变它。
// requestId 是调用方生成的 1..128 字节 ASCII 标识，同一次提交重试必须复用。
// 成功返回已落库的 user 消息 ID；当前工具结束后即暂停尚未执行的同批调用，
// 补齐“未执行”回执后把消息带入下次模型请求，由模型决定后续工具。
// 同 sessionId + turnId + requestId 的相同内容重试返回原 ID；改内容返回 InvalidInput。
// 最近 128 份接收凭据在本 Agent 生命周期内保留，活动轮自身另保留全部凭据。
// 每轮至多接受 64 条补充，文本至多 64 KiB，图片/视频各至多 10 项。
// 尚未在安全点消费的显式补充组至多含 10 张图片；超额返回 Busy 且不创建消息/接收凭据。
// 调用方保留原输入及 requestId，待当前组消费后可对同一活动轮次重试；文字仍可正常接收。
// 空输入、失配的 turnId 返回 InvalidInput；idle 返回 NotFound；停止中返回 Canceled；
// 已封闭输入的收尾阶段返回 Busy。拒绝时宿主须保留草稿，不得自动回退成 MaiSendPrompt。
// 停止或模型失败后，已接受消息仍保留历史，但不会为它们自动再启动模型请求。
struct MaiSteerPrompt {
    std::string sessionId;
    std::string turnId;
    std::string requestId;
    std::string text;
    std::vector<MaiModelImage> images = {};
    std::vector<MaiVideoPart> videos = {};
    std::string quotedMessageId = {};
    // 可选的同锁目录 CAS，与 MaiSendPrompt 相同；属于 requestId 的幂等内容。
    // 已接受的完全相同请求仍返回原接收凭据；失配拒绝不创建消息或占用 requestId。
    std::string expectedDirectory = {};
};

// 接收会话输入而不要求调用方观察 busy/turnId。先持久化用户消息，再返回 user ID；
// 活动轮在当前工具结束后消费，尚未执行的同批调用交给模型结合新输入重新判断。
// 正在运行的工具或模型流不被强制中断；收尾时收到的输入由下一轮按序消费。
// requestId 是调用方稳定的 1..128 ASCII 标识；同会话同编号同内容重试返回原 ID，
// 改内容报 InvalidInput。正文/媒体边界与 MaiSteerPrompt 相同，最多保留 256 条未消费输入。
// 停止暂停排队执行但保留内容；下一次 enqueue/重试恢复。退出不自动重放模型请求，
// 尚未消费的输入持久保留，下一次该会话 enqueue 时恢复。成功只代表接收，不代表完成。
// 删除会话或清空历史会同时结束该批接收凭据；调用方不得重送已明确清除的旧输入。
struct MaiEnqueuePrompt {
    MaiSendPrompt prompt;
    std::string requestId;
};

// 中断正在跑的那一轮。
struct MaiInterrupt {
    std::string sessionId;
};

// 对一次工具调用的授权请求作出裁决。
//
// 做成操作而不是直接调闸门，是为了让它和别的变更走同一条路：一样的错误码、一样的返回形状，
// 调用方不用为它单开一套处理。
struct MaiReplyPermission {
    std::string permissionId;
    MaiPermissionDecision decision = MaiPermissionDecision::Denied;
    // 自动绑定控制可要求真实 pending 请求所属会话目录在受理时仍精确匹配。
    // 非空时 Runtime 锁内检查后才唤醒 Gate；错误目录不消费请求。空值保留本地 UI 语义。
    std::string expectedDirectory = {};
};

// 回答模型中途问的那句话。
//
// 和裁决授权分开而不是共用一个「回复请求」：一个的答案是枚举、另一个是自由文字，
// 合成一个操作的话调用方得先判断类型才知道该填哪个字段。
struct MaiReplyQuestion {
    std::string questionId;
    std::string answer;
    // 与权限回答相同的可选目录 CAS；按 qst 的真实所属会话核对，不信外部 session ID。
    std::string expectedDirectory = {};
};

using MaiOperation = std::variant<MaiCreateSession, MaiUpdateSession, MaiDeleteSession,
                                  MaiClearMessages, MaiSendPrompt, MaiSteerPrompt, MaiEnqueuePrompt,
                                  MaiInterrupt, MaiReplyPermission, MaiReplyQuestion>;

// ── 核心的门面 ──────────────────────────────────────────────────
//
// 它只做四件事：接收操作、转发查询、持有依赖、暴露事件流。
// **跑一轮对话的逻辑不在这里**——那在 MaiTurnRunner，上下文组装在 MaiContextBuilder，
// 给会话起名在 MaiSessionTitler。
//
// Qt 桌面、iOS / Android、命令行都只认这一个类。
// 这里不出现任何 HTTP 或 JSON 的概念——这是"库是边界"的落点。
//
// 这条边界已经受过一次检验：给 Electron 界面用的那层 REST + SSE 适配器整个删掉时，
// 这个文件一行都没改。
//
// ── 怎么用 ──────────────────────────────────────────────────────
//
//   auto store = makeMaiMemoryStore();               // 或 makeMaiSqliteStore(path)
//   MaiModelConfig config;
//   config.baseUrl = "https://open.bigmodel.cn/api/paas/v4";
//   config.apiKey  = apiKey;
//   auto tools = std::make_unique<MaiToolRegistry>();
//   registerMaiBuiltinTools(*tools);
//
//   MaiAgent agent(std::move(store), makeMaiModelClient(config), std::move(tools));
//
//   // 先订阅，再发消息——否则会漏掉最前面的事件
//   agent.eventBus().subscribe([](const MaiEvent& event) { /* 刷界面 */ });
//
//   const std::string sessionId = agent.submit(MaiCreateSession{workdir, "", ""}).value();
//   agent.submit(MaiSendPrompt{sessionId, "你好"});   // 立刻返回，不等模型
//
// ── submit 是异步的 ─────────────────────────────────────────────
//
// **这是用这个类最容易搞错的地方。** MaiSendPrompt 提交之后立刻返回，
// 返回的只是"新建的 assistant 消息 id"，不是回答。
// 真正的输出全部通过事件流出来——模型每吐一点就是一条 MessagePartDelta。
//
// 同步等模型答完会让界面卡几十秒，所以这一层不提供那种接口。测试里要等结果用 waitIdle()。
//
// ── 线程 ────────────────────────────────────────────────────────
//
// **所有公开方法都可以从任意线程调用**，内部自己加锁。
//
// 每一轮对话跑在**自己的工作线程**上（一轮一个），所以：
//   - 多个会话真的并行，一个卡在等授权不影响别的；
//   - 跑着的时候照样可以查询（listMessages 等）；
//   - 事件处理函数在**发布事件的那个线程**上同步跑，流式期间那是网络
//     读线程——里面不要做慢活，有守卫盯着（见 MaiBlockingCheck.h）。
//
// ── 析构 ────────────────────────────────────────────────────────
//
// 析构会把所有在跑的轮次叫停并**等它们退出**，所以析构可能阻塞若干秒（要等 HTTP 传输真的断掉）。
// 不这么做的话工作线程会去访问已经销毁的 store 和 emitter。
//
// 推论：**事件订阅者必须活得比 MaiAgent 久**，否则析构过程中最后几条事件会调到悬空的处理函数上。
class MaiAgent final : public MaiSubAgentHost {
public:
    struct Options {
        // 会话没指定模型时用这个。会话上配了就用会话的（MaiUpdateSession）。
        std::string defaultModel = "glm-5.4";
        // 会话 effort 为空时的宿主默认。空串保留供应商默认；显式值按当前轮次型号校验。
        std::string reasoningEffort;
        // 可选宿主默认提供器，仅在轮次开始且会话没有显式值时调用一次。
        // 本轮（包括工具跟进/压缩）固定该快照，不随其他会话或 UI 选择变化。
        // 回调在 Agent 工作线程同步调用，须线程安全且活到 Agent 析构。
        std::function<std::string()> reasoningEffortProvider;
        // 默认不按工具迭代次数或重复结果结束任务。正值仅供显式指定预算的宿主使用，
        // 每次普通模型请求消耗一次预算，耗尽后只请求收尾正文。非正值表示不限次数。
        int maxToolIterations = 0;
        // 每个会话同时只跑一轮。第二条来了直接拒绝而不是排队——排队会让用户以为消息丢了，
        // 界面上看不出区别。
        bool rejectWhenBusy = true;
        // 等用户授权的超时。0 = 无限等，理由见 MaiPermissionGate::Options。
        MaiMillis permissionTimeoutMs = 0;
        MaiApprovalPolicy approvalPolicy = MaiApprovalPolicy::OnRequest;
        // 相对路径仍以各会话目录为基准。留空时该目录就是文件访问边界；
        // 移动宿主可以扩大到自身 App 容器。
        std::string fileAccessRoot;
        // 桌面宿主可以把路径访问交给操作系统权限控制。
        // 无论该设置如何，修改操作仍单独经过审批策略。
        bool allowOutsideWorkingDirectory = false;
        std::function<MaiResult<std::string>(const std::string&, const std::string&)> decodeText;
        // 模型的基础指令。和 Codex 的 base_instructions 一样独立于消息历史，空表示不注入。
        std::string baseInstructions;

        // 子 Agent 最多能套多少层。根会话是 0，所以 2 表示「孙子辈就到头了」。
        //
        // **必须有上限。** 不封的话模型能把自己 fork 到爆：每一层都觉得
        // 「这活该交出去」，而每一层都在烧钱。codex 也是这么卡的。
        int maxSubAgentDepth = 2;
        // 一棵会话树里同时开着的子 Agent 上限。收掉的不算。
        int maxOpenSubAgents = 8;
        // 仅显式只读工具可并发；审批、交互和写操作保持独占，1 可关闭并行。
        int maxParallelTools = 4;
        // 库默认关闭；产品宿主显式开启后自动注册一个 skill_read。
        // 首个工作线程轮次固定该会话的技能目录元数据，并复用到后续轮次。
        // 工作区始终取该轮 MaiSession.directory；空 homeDirectory 在工作线程查询原生主目录。
        // 标准存储跨重启保留已发送目录；不支持会话上下文的自定义后端只保证本 Agent 生命周期。
        // 同一工作区新增技能需新会话发现；切换目录使用新作用域，基础提示词保持固定。
        // 显式选择的正文按用户输入固定为普通上下文，不执行脚本或改变审批策略。
        bool skillsEnabled = false;
        MaiSkillManagerOptions skillOptions;
        // 库默认保留全部公开声明；PC 宿主显式开启有界自举与 tool_search 延迟加载。
        // 会话首次固定声明后仅追加所选 Schema，旧历史无快照时保留旧完整前缀。
        // 只控制模型声明暴露，工具执行仍逐次核对公开性、型号和原权限规则。
        bool toolDiscoveryEnabled = false;
    };

    // 三个依赖**都被接管所有权**，活到 MaiAgent 析构为止。
    //
    // store 不能为空。model 可以为空：那样发消息会以 NotConfigured 收场，但建会话、
    // 查历史这些照常（M1 的空转骨架就是这个配置）。tools 可以为空：那是纯对话模式，
    // 模型收不到任何工具声明。
    MaiAgent(std::unique_ptr<MaiSessionStore> store, std::unique_ptr<MaiModelClient> model,
             std::unique_ptr<MaiToolRegistry> tools = nullptr);
    MaiAgent(std::unique_ptr<MaiSessionStore> store, std::unique_ptr<MaiModelClient> model,
             std::unique_ptr<MaiToolRegistry> tools, Options options);
    ~MaiAgent();
    MaiAgent(const MaiAgent&) = delete;
    MaiAgent& operator=(const MaiAgent&) = delete;

    // ── 查询 ────────────────────────────────────────────────────
    // 纯读，直接问存储，不经过操作队列。轮次跑着的时候也能查，
    // 查到的是**那一刻已经落库的内容**（流式期间 assistant 消息会随着每次工具调用逐步变长）。

    // 按 updated 倒序——界面左侧列表直接用这个顺序。
    std::vector<MaiSession> listSessions() const;
    // 会话不存在返回 false，out 不动。
    bool getSession(const std::string& id, MaiSession& out) const;
    // Original-backend worker only. Optional opaque cache freshness, with the
    // store's authority/source/error contract; never replaces owner/permission
    // checks or a use-time revalidation. Unknown backends return nullopt.
    MaiResult<std::optional<MaiSessionReadStamp>> readStoreStamp(
        const std::vector<std::string>& sessionIds) const;
    // 按生成顺序。会话不存在时返回空 vector，和"会话存在但没有消息"分不开——要分清先用 getSession。
    std::vector<MaiMessage> listMessages(const std::string& sessionId) const;

    // 与 tool_search 复用同一目录核心；同步执行可阻塞存储，应在普通工作线程调用。
    // 目录按会话当前型号隔离；选择只在下一次模型请求生效，不授予工具执行权限。
    // 关闭发现返回 NotSupported；会话不存在/参数无效/持久化失败保留明确错误。
    MaiResult<MaiToolCatalogPage> searchTools(const std::string& sessionId,
                                               const MaiToolCatalogQuery& query);

    // 读取某条真实用户输入已经固定的技能上下文，不重新发现目录或读取技能文件。
    // 空字符串是已准备且无选择的有效快照；未准备/不属于此会话返回 NotFound。
    // 可跨线程查询；持久后端可能阻塞，应在普通工作线程调用。结果归调用方。
    MaiResult<std::string> getSkillInputContext(const std::string& sessionId,
                                                const std::string& messageId) const;

    // 查询核心持久化的一轮事实，可与执行并发。turnId 非空时精确读取该会话的原始
    // assistant；空值读取最近一轮。旧消息没有记录返回 NotSupported，不猜成功。
    // 会话/指定消息不存在返回 NotFound；存储失败返回其错误。轮内分段 ID 不能替代
    // 初始 turnId；查询不启动任务、不改变授权、不加载所有消息正文。
    MaiResult<MaiTurnOutcome> getTurnOutcome(const std::string& sessionId,
                                             const std::string& turnId = {}) const;
    // 读取同一权威计量事实，不启动轮次/模型；可与执行并发，在普通工作线程同步调用。
    // 结果按会话当前型号/供应商核对，来源未知或窗口改变时保留累计但作废占用。
    // 会话不存在/源失败保留明确错误；不加载消息正文，不依赖 UI/JSON。
    MaiResult<MaiModelContextUsage> getModelContextUsage(const std::string& sessionId) const;
    MaiResult<MaiTurnOutcome> subAgentOutcome(const std::string& parentSessionId,
                                              const std::string& childSessionId) const override;
    MaiResult<std::string> subAgentReportForTurn(const std::string& parentSessionId,
                                                 const std::string& childSessionId,
                                                 const std::string& turnId) const override;

    // 不执行模型的外部引用上下文。begin/append 可与活动轮次并发，暂存不可见；
    // commit 要求该 Session 没有活动或启动轮次，Busy 可在轮次结束后重试。
    // seq 从 0 连续递增，同批完整相同重试幂等；每批和单条上限见 MaiContextImport.h。
    // 成功 commit 原子替换同 sourceKey 快照，仅发布 ContextImported，不产生发送回执。
    // 同步存储调用，宿主必须在普通工作线程分页调用，不能从事件或 UI 回调调用。
    MaiResult<MaiContextImportProgress> beginContextImport(const MaiContextImportSpec& spec);
    MaiResult<MaiContextImportProgress> appendContextImport(
        const std::string& importId, std::uint64_t sequence,
        const std::vector<MaiContextImportRecord>& records);
    MaiResult<MaiContextImportProgress> commitContextImport(const std::string& importId);
    MaiError abortContextImport(const std::string& importId);
    // 与上面的普通导入方法共用同一实现；可复制能力给既有后台任务，避免捕获裸门面。
    MaiContextImportWorker contextImportWorker() const;
    MaiResult<MaiContextImportPurgeResult> purgeContextImports(const std::string& sessionId,
                                                               std::size_t maxMessages);
    // 按新到旧读取一个会话的一页已落库消息。空 beforeId 从最新开始，非空游标
    // 不包含自身；limit 为 0 或会话不存在时返回空列表。纯读，可与运行中的轮次
    // 并发调用；返回值归调用方持有。只用于界面分页，不改变模型轮次读取完整历史。
    std::vector<MaiMessage> listMessagesPage(const std::string& sessionId,
                                             const std::string& beforeId, std::size_t limit) const;
    // 仅供消息界面使用。与普通分页保持相同的原始消息 ID、顺序和游标，
    // 不返回思考与模型续接片段。后台线程同步调用，可与会话执行并发。
    // 结果归调用方持有。空页和错误沿用 listMessagesPage 约定。
    std::vector<MaiMessage> listDisplayMessagesPage(const std::string& sessionId,
                                                    const std::string& beforeId,
                                                    std::size_t limit) const;
    // 精确读取所属会话的一条已落库消息。纯读、可与活动轮次并发；
    // 不存在、归属不符或读取失败返回 false 且 out 不动，成功结果由调用方持有。
    // 不改变模型上下文，也不生成操作、事件或新的模型请求。
    bool getMessage(const std::string& sessionId, const std::string& messageId,
                    MaiMessage& out) const;
    // 普通原史回查，和 session_history 模型工具复用同一实现。仅查询传入的已授权会话，
    // 精确消息/片段/字段读取和字面检索均返回原文来源及分页偏移，不调用模型或读用户媒体。
    // 失败返回 NotFound/InvalidInput；可与活动轮次并发。宿主负责其会话授权边界。
    MaiResult<MaiConversationHistoryPage> readHistory(
        const std::string& sessionId, const MaiConversationHistoryQuery& query) const;
    // 同会话压缩存档的只读入口。返回持久检查点，不冒称最后一次实际模型请求；
    // 首屏带真实摘要编号和覆盖边界，后续分页须绑定该编号，变化时显式 Busy。
    // 不调用模型、不改原文，不扩大会话权限；宿主在工作线程分页读取。
    MaiResult<MaiContextCheckpointPage> readContextCheckpoint(
        const std::string& sessionId, const MaiContextCheckpointReadQuery& query) const;
    // 版本绑定的工具详情分页，复用普通只读入口；只取已落库的单条消息快照，不执行原工具。
    // Busy表示详情版本变化，须首屏重读；其余身份、预算与UTF-8边界见MaiToolDetail.h。
    MaiResult<MaiToolDetailPage> readToolDetail(const std::string& sessionId,
                                                const MaiToolDetailQuery& query) const;
    // 普通输出补读，和 tool_output_read 共用存储实现。宿主负责 sessionId 授权；
    // 输出 ID 不赋予跨会话访问能力。同步只读、可与活动轮次并发，不调用模型或原工具。
    // 不可用/已淘汰返回 NotFound，未接入的自定义后端返回 NotSupported。
    MaiResult<MaiToolOutputPage> readToolOutput(const std::string& sessionId,
                                                const MaiToolOutputQuery& query) const;
    // 这个会话现在有没有一轮在跑。注意这是**那一瞬间**的答案，
    // 拿它去做"没跑就发消息"的判断是有竞态的——直接 submit，忙的话会返回 Busy，那个判断在锁里做。
    bool isBusy(const std::string& sessionId) const;
    // 正在运行轮次的稳定 ID；idle 返回空。捕获后仍须在 MaiSteerPrompt 中回传核对，
    // 不能先查 isBusy 再把补充消息投给此后恰好开始的另一轮。
    std::string activeTurnId(const std::string& sessionId) const;
    bool setApprovalPolicy(MaiApprovalPolicy policy);
    MaiApprovalPolicy approvalPolicy() const;

    // 现在有哪些工具调用在等授权。
    //
    // 界面重连之后必须能补上这一份：SSE 断开的那个窗口期里发出的 permission.asked 是看不到的，
    // 没有这个查询，那一轮会一直挂着，而界面上什么都没显示。
    std::vector<MaiPermissionRequest> listPendingPermissions() const;

    // 还在等回答的提问。界面刷新后靠它重新摆出输入框——
    // 没有这个，断线重连窗口期里发出的提问就永远看不见了，那一轮会一直挂着。
    std::vector<MaiQuestionRequest> listPendingQuestions() const;

    // ── 子 Agent（MaiSubAgentHost）──────────────────────────────
    //
    // 这几个是给 spawn_agent 那组工具用的，不是给界面用的。界面要看子 Agent
    // 的话走 listSessions()，那里已经把非根会话滤掉了。
    MaiResult<std::string> spawnSubAgent(const std::string& parentSessionId,
                                         const std::string& taskName,
                                         const std::string& prompt) override;
    MaiError sendToSubAgent(const std::string& parentSessionId, const std::string& childSessionId,
                            const std::string& prompt) override;
    bool waitForSubAgent(const std::string& parentSessionId, const std::string& childSessionId,
                         MaiMillis timeoutMs, const std::atomic<bool>& cancel) override;
    std::vector<MaiSubAgentInfo> listSubAgents(const std::string& parentSessionId) override;
    MaiError closeSubAgent(const std::string& parentSessionId,
                           const std::string& childSessionId) override;
    std::string subAgentReport(const std::string& childSessionId) override;

    // ── 变更 ────────────────────────────────────────────────────

    // 提交一个操作。**立刻返回**，见上面"submit 是异步的"。
    //
    // 成功时返回受影响的对象 id：建会话返回 ses_...，
    // 发消息返回新建的 assistant 消息 id（msg_...），裁决授权返回 per_...。
    //
    // 失败时带错误码，调用方据此分支：NotFound（会话不存在）、Busy（这个会话已经有一轮在跑）、
    // InvalidInput（空 prompt 等）。界面据此决定是弹错误、还是提示"先等这一轮跑完"。
    MaiResult<std::string> submit(const MaiOperation& operation);

    // 和 submit(MaiSendPrompt) 共用一次提交，成功时同时返回本轮 ID 和落库的用户消息 ID。
    // 只在调用期间写 userMessageId，失败时清空。宿主不能按相邻消息或相同正文猜测回执。
    // 后台轮次仍由原核心执行；返回不代表模型生成已经结束。
    MaiResult<std::string> submitPrompt(const MaiSendPrompt& prompt, std::string& userMessageId);

    // 中断指定活动轮次。非空 expectedTurnId 必须等于该会话最初的 assistant ID；
    // 查找、比较、设置取消及唤醒审批/提问在同一 Runtime 锁内完成，避免旧 Stop 误取消新轮。
    // 空 expectedTurnId 保留 MaiInterrupt 的“中断当前轮”语义；两入口共用同一实现。
    // 会话无活动轮次或轮次已变化返回 NotFound，不改其他轮次的取消/审批/提问状态。
    // 线程安全、同步受理后返回 sessionId；不等待模型、工具或网络工作线程退出。
    // 与普通操作相同，调用方须保证 MaiAgent 生命周期覆盖本次调用；不改公开 C ABI。
    MaiResult<std::string> interruptTurn(const std::string& sessionId,
                                         const std::string& expectedTurnId);

    // 等所有在跑的轮次结束。给测试和优雅退出用。
    void waitIdle();

    MaiEventBus& eventBus();
    const MaiEventBus& eventBus() const;

private:
    MaiResult<std::string> submitOperation(const MaiOperation& operation,
                                           std::string* userMessageId);
    void pollSpecialistTasks();
    void forwardSpecialistReply(const MaiSpecialistTask& task);
    // pimpl。实现体叫 Runtime 而不是 Implementation：后者任何一个 pimpl 类都能叫，等于没说。
    // 这个名字说的是它装什么——运行时状态：依赖、事件管线、正在跑的轮次。
    //
    // 前向声明必须跟着写 struct（实现体内部全公开），否则 MSVC 报 C4099。
    struct Runtime;
    std::shared_ptr<Runtime> mRuntime;
    friend class MaiContextImportWorker;
};
