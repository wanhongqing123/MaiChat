// 文件作用：定义 Agent 工具接口、参数和执行结果。
// 对外类型：MaiToolContext、MaiToolImage、MaiToolResult、MaiTool；线程、失败和生命周期以类型附近注释为准。
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "MaiError.h"
#include "MaiToolExecution.h"
#include "MaiModelClient.h"
#include "MaiPathGuard.h"
#include "MaiQuestion.h"
#include "MaiSubAgent.h"
#include "MaiSpecialist.h"
#include "MaiSpecialistTask.h"

class MaiAgent;
class MaiSessionStore;

// 工具执行时能看到的环境。
//
// 每次调用现场构造，工具实现**不要持有它**——里面的 cancel 指针指向那一轮对话的取消标志，
// 轮次结束后就悬空了。
struct MaiToolContext {
    std::string sessionId;
    // 当前会话实际选中的模型名。宿主工具可据此拒绝模型不支持的媒体或平台能力。
    std::string model;

    // 文件类工具的相对路径基准，UTF-8 绝对路径。实际访问边界由宿主配置：默认
    // 限在这里，移动端可扩大到 App 容器，桌面端可交给操作系统文件权限决定。
    // 工具一律走 resolvePath()，不能自行拼路径或做字符串前缀判断。
    //
    // 会话没设工作目录时这里是空的，
    // 文件类工具要明确拒绝而不是退回到当前目录——那会让模型读到进程的工作目录。
    std::string root;

    // 留空表示仍以 root 为访问边界。移动宿主可以传 App 容器根目录；
    // 桌面宿主可以不额外设置工具层路径边界。
    std::string fileAccessRoot;
    bool allowOutsideWorkingDirectory = false;

    // 旧文本编码的可选平台解码器，结果必须是 UTF-8。
    // 核心检测到非 UTF-8 文件字节时，移动宿主使用系统字符集库完成解码。
    std::function<MaiResult<std::string>(const std::string&, const std::string&)> decodeText;

    // 相对路径仍以 root 为起点；上面的访问策略约束绝对目标和离开 root 的路径。
    // 返回空串表示禁止访问，调用方不能自行回退到未校验的原路径。
    std::string resolvePath(const std::string& candidate) const;

    // 这一次工具调用对应的消息和片段。question 工具要把它们带进提问里，
    // 界面才知道是哪一次调用在等回答。
    std::string messageId;
    std::string partId;
    // 当前批次复用 context；宿主在每次调用前更新此 ID，不能沿用上一个工具身份。
    std::string callId;

    // 子 Agent 的宿主。**可能为空**：宿主没接子 Agent 时就是空的，
    // 那组工具据此明说「这儿起不了」，而不是失败得莫名其妙。
    MaiSubAgentHost* subAgents = nullptr;

    // 当前 Agent 的会话门面；由一轮对话的宿主提供，不由工具持有。
    // 直接执行工具的测试或未接会话宿主时可为空；这种情况下管理工具必须拒绝操作。
    MaiAgent* sessionAgent = nullptr;

    // 保存及读取当前会话工具输出的宿主存储。可能为空；工具不能持有该指针。
    // 宿主保证存储活到本次 execute 返回，输出读取仍必须核对 sessionId。
    MaiSessionStore* toolOutputStore = nullptr;

    // 当前 Agent 的专用模型修订记录。直接工具测试或未接持久化的宿主中可能为空；
    // 此时工具不能声称自己记得此前的编辑。
    MaiSpecialistTaskStore* specialistTasks = nullptr;

    // 中途问用户的闸门。**可能为空**：宿主没接问答时就是空的，
    // question 工具据此明说「这里问不了」，而不是干等到超时。
    MaiQuestionGate* questions = nullptr;
    // 提问登记好之后拿它广播出去。空的话界面看不见这次提问，等于没问。
    MaiQuestionGate::Announce announceQuestion;
    // question 工具在等待线程消费到实际回答后同步调用一次，使各宿主收起同一个提问。
    // 可为空；用户提交空回答也会调用，取消或超时不调用。回调不能保留 request 的引用。
    std::function<void(const MaiQuestionRequest&)> questionAnswered;

    // 指向这一轮的取消标志。**可能为空**，用 isCanceled() 别直接解引用。
    //
    // 跑得久的工具（遍历大目录、搜大仓库）要在循环里定期查它，否则用户按了停还要等它跑完。
    const std::atomic<bool>* cancel = nullptr;

    // 本轮最初的 assistant ID；后续工具循环和 assistant 分段保持同一身份。
    // 宿主用它隔离跨调用资源，防止旧轮次的清理释放替代轮次的输入。
    // 追加在既有数据字段后，保留旧聚合初始化的字段顺序。
    std::string turnId;

    bool isCanceled() const;
};

// 工具产生的图片附件。工具负责创建文件并保证路径在后续模型请求期间仍可读；agent 只把路径和
// MIME 类型随 assistant 消息落库，线格式层随后读取并编码。绝对路径必须来自宿主工具创建或授权的
// 文件，不能把模型参数未经校验地抄进来。
struct MaiToolImage {
    std::string path;
    std::string mimeType;
};

// 一次工具执行的结果。
//
// **失败也是正常结果，不是异常。** 工具失败了要把原因告诉模型，
// 它才能换个做法——直接让整轮对话挂掉反而更糟。所以这里没有抛异常的路径。
class MaiToolResult {
public:
    // output 会原样进上下文喂给模型，所以：写给模型看，不是写给人看。
    // 长了要自己截断并把 truncated 置位。
    static MaiToolResult success(std::string output, bool truncated = false);

    // 图片会在同一批工具的全部文本结果之后，按原顺序作为多模态观察回灌给模型。
    static MaiToolResult successWithImages(std::string output, std::vector<MaiToolImage> images);

    // message 同样是给模型看的，要写成**它能据此改正**的话。比如"路径超出工作目录，
    // 只能访问工作目录内的文件"比"权限不足"有用。truncated 如实标记失败时保留的部分输出。
    static MaiToolResult failure(MaiErrorCode code, std::string message, bool truncated = false);

    const std::string& output() const;
    const std::vector<MaiToolImage>& images() const;
    const MaiError& error() const;

    // 原始输出保持原文；可信执行事实单独保存。无值兼容既有工具和历史消息。
    const std::optional<MaiToolExecution>& execution() const;
    // 复制事实并返回自身，支持在 success/failure 工厂结果上链式附加。
    // 调用方不能把模型或原始输出中的自述字段直接当作此处事实。
    MaiToolResult& withExecution(MaiToolExecution execution);

    // 输出被截断过。**一定要如实置位**：
    // 不置的话模型会把"看到的就是全部"当真——grep 只回了前 200 行，它会以为总共就 200 处匹配，
    // 然后基于这个错误前提往下做。
    bool isTruncated() const;
    bool hasError() const;

private:
    std::string mOutput;
    std::vector<MaiToolImage> mImages;
    MaiError mError;
    bool mTruncated = false;
    std::optional<MaiToolExecution> mExecution;
};

// 默认独占。只有实现明确保证只读、可重入、无需交互/审批时才可选择并行。
// 该声明不授予路径、付费或系统访问权限；准入仍逐次核对，未知工具保持独占。
// 并行实现须响应 context.cancel；执行器会等所有已启动调用返回，不能强杀进程内线程。
enum class MaiToolExecutionMode { Exclusive, ParallelReadOnly };

// 一个工具。
//
// 参数以 JSON 原文传入，由工具自己解析——核心不认识任何具体工具的参数结构，加新工具不用动核心。
class MaiTool {
public:
    virtual ~MaiTool() = default;

    // 工具名。模型按这个名字调，所以**不能改**——改了等于换了个工具，
    // 而历史里存着的旧调用记录会对不上。
    virtual std::string name() const = 0;
    virtual MaiToolExecutionMode executionMode() const;

    // 给模型看的简短用途和必要使用边界；参数形状由 schema 提供，长教程按需读取指南。
    // 默认 specForModel 复用它；模型专用覆盖和会话目录快照决定本次实际发送的文本。
    // 仅已加载的声明随请求发送，旧会话冻结的说明不会因 getter 文案更新而被改写。
    virtual std::string description() const = 0;

    // 给模型看的 JSON Schema 原文。
    virtual std::string parametersSchema() const = 0;

    // 带模型的工具返回当前能力快照，普通工具返回空值。该值包含本机接线状态和
    // 账号配置状态，不表示供应商已经完成付费实盘验证。
    // 主模型直接收到的是当前已加载 spec 的说明和 schema；只有调用工具的 discover
    // 后，才会通过工具结果读取这里的完整能力条目，不能把静态说明当实时配置验证。
    // 必须在工作线程查询：密钥提供器可能跨越 iOS/Android/桌面宿主边界；
    // 本方法绝不能发网络请求，也不能在结果中包含密钥或用户媒体字节。
    virtual std::optional<MaiSpecialistInfo> specialistInfo() const;

    // 这一次调用是否需要会话工作目录。默认 true，保持已有工具的路径守卫；
    // 只有不访问文件的独立清理动作才能显式返回 false，例如停止常驻屏幕采集。
    // 无效参数应返回 true。查询可跨会话并发执行，不得产生副作用；返回 false
    // 不绕过权限、取消、模型能力或 execute() 的参数校验，也不赋予任何文件访问能力。
    virtual bool requiresWorkingDirectory(const std::string& argumentsJson) const;

    // 这一次调用需要用户点头吗。
    //
    // **参数是要看的，不能只看工具名。** shell 最能说明问题：`git status` 和 `rm -rf /`
    // 是同一个工具。只按工具名判的话只有两种结果——要么每次都弹框（用户很快被训练成
    // 条件反射点「允许」，闸门就废了），要么永不弹（等于没有闸门）。
    //
    // read / glob / grep 这类只读的一律返回 false；文件创建、写入、删除和编辑返回 true；
    // shell 自己看命令决定。
    //
    // 默认 false。**加会改东西的新工具时别忘了覆盖它**——忘了的后果是模型可以不经用户同意改文件，
    // 而且没有任何报错。
    //
    // argumentsJson 是模型给的原文，**可能不是合法 JSON**。解析不出来时要返回 true：
    // 这一层的兜底方向永远是「不放行」，看不懂的东西不能当成安全的。
    virtual bool requiresApproval(const std::string& argumentsJson) const;

    // 在请求批准/帮我批准模式下，这一类调用每次都要确认，不能记入会话授权。
    // 完全访问会跳过普通逐次确认；强制确认和付费确认不受该策略影响。
    //
    // 默认 false。返回 true 的工具也应让 requiresApproval() 返回 true，便于宿主在工具清单和
    // 审计界面里保持一致；核心会优先按本方法处理。
    virtual bool requiresPerCallApproval(const std::string& argumentsJson) const;

    // 不论权限策略如何，都要求用户对本次调用单独确认，不能沿用会话授权。
    // 默认 false；对外发送消息等必须每次确认的工具须覆盖此方法。
    // 付费任务仍单独声明 requiresPaidApproval，避免误显示计费提示。
    virtual bool requiresMandatoryApproval(const std::string& argumentsJson) const;

    // 这次调用会向供应商提交可能扣费的任务。完全访问模式也必须逐次确认。
    // 仅标记计费类提交（含限时免费），不要把取消、删除、发送消息等混进来。
    // 默认 false；无效参数由 execute() 拒绝，不会因此产生费用。
    virtual bool requiresPaidApproval(const std::string& argumentsJson) const;

    // 用户选「这个会话以后都允许」时，记住的是哪一类调用。
    //
    // 默认就是工具名；会修改文件的工具会覆盖 approvalKeys，按目标路径收窄。
    // **shell 必须收窄**：给 `rm a` 点一次「以后都允许」，不该连 `rm b` 一起放行。
    // 它按完整命令返回键；文件工具则按目标文件返回键。
    //
    // 返回值只当键用，不给人看；它会被原样存进会话白名单。
    virtual std::string approvalKey(const std::string& argumentsJson) const;

    // 修改文件的工具对每个目标文件返回一个规范化权限键。
    // 对文件 A 的授权不能静默放行文件 B；多文件补丁须分别记录每个获批目标。
    virtual std::vector<std::string> approvalKeys(const std::string& argumentsJson,
                                                  const MaiToolContext& context) const;

    // 真正干活。
    //
    // 线程：独占工具在轮次工作线程调用；显式 ParallelReadOnly 工具可在有界工作线程调用。
    // 并行工作线程只产生结果，消息/事件合并仍由轮次线程按调用顺序完成。
    //
    // 同一个工具实例**可能被多个会话并发调用**（注册表是共享的），所以实现要么无状态，
    // 要么自己加锁。现有的内置工具都是无状态的。
    //
    // argumentsJson 是模型给的原文，**可能不是合法 JSON**（尤其被截断时），
    // 解析失败要返回 InvalidInput，不能崩。
    //
    // 跑得久的实现要定期查 context.isCanceled()，否则用户按了停还得等。
    virtual MaiToolResult execute(const std::string& argumentsJson,
                                  const MaiToolContext& context) = 0;

    // 每轮退出后由核心在线程上调用一次，覆盖正常、失败和取消，不依赖宿主界面事件。
    // 默认无操作；有跨调用资源的实现只清理 sessionId/turnId 对应的所有权，旧轮次
    // 不得影响同会话的新轮次。与 execute 一样可能跨会话并发，清理须幂等且自行同步。
    // 不保留参数引用、MaiToolContext 或取消指针；无需模型参数、工作目录或再次批准。
    // 返回错误表示资源清理失败；注册表继续其余工具，并由轮次发布明确失败事件。
    virtual MaiError onTurnFinished(const std::string& sessionId, const std::string& turnId);
    // 真正删除会话或停止 Agent 时清理跨轮次资源；不在普通 finishTurn 调用。
    // 与 execute 可并发，须幂等且不保留参数引用；默认无操作。
    virtual MaiError onSessionClosed(const std::string& sessionId);
    virtual MaiError onAgentShutdown();

    // 当前实际主模型是否支持该工具的结果契约，默认 true。
    // 注册表用同一查询过滤模型声明与按名调用；工具仍须在直接 execute 时执行相同能力检查。
    // 这里只描述接收工具结果所需的模型能力，不替代参数、权限、路径或宿主接线检查。
    // model 为空时保留宿主的完整目录，不表示某个实际模型已经支持全部结果类型。
    // 查询可跨会话并发调用，不得读取文件、加载模型、访问网络或改变工具状态。
    virtual bool isAvailableForModel(const std::string& model) const;

    // 按实际主模型提供同一工具的精确声明。默认复用原 description/parametersSchema；
    // 供应商路由工具可返回各自查询长度/参数，避免通用声明暗示另一供应商能力。
    // 纯查询，不取凭据、不发网络；注册表先用 isAvailableForModel 检查可用性。
    virtual MaiToolSpec specForModel(const std::string& model) const;
};

// 公开发现只需要名称和描述，不创建参数 Schema 或读取技能正文。
struct MaiToolMetadata {
    std::string name;
    std::string description;
};

// 工具注册表。
class MaiToolRegistry {
public:
    void add(std::unique_ptr<MaiTool> tool);
    // 后台仍需读取历史任务时可内部注册；不会进入模型工具清单，也不能由模型调用。
    void addInternal(std::unique_ptr<MaiTool> tool);
    // 内部任务恢复使用，可读取内部工具。
    MaiTool* find(const std::string& name) const;
    // 模型调用只允许公开且支持实际主模型的工具；隐藏或不支持的历史名字也不能执行。
    // model 为空时只检查公开性，供未选定模型的宿主查询完整目录。
    MaiTool* findForModel(const std::string& name, const std::string& model = {}) const;
    bool isEmpty() const;

    // 给实际主模型的工具清单，与 findForModel 使用相同能力门禁。
    // model 为空时返回全部公开工具；正式模型请求必须传当前会话的实际模型名。
    std::vector<MaiToolSpec> specs(const std::string& model = {}) const;
    // 与 specs/findForModel 共用公开性及型号门禁；不调用 specForModel/parametersSchema。
    // 注册完成后可并发读取，结果归调用方持有，不包含内部工具。
    std::vector<MaiToolMetadata> metadata(const std::string& model = {}) const;
    // 在工作线程汇总带模型工具的能力快照。它可能读取宿主中的密钥配置状态，
    // 但不得把密钥值放进返回结果；该清单目前不会自动拼入主模型请求。
    std::vector<MaiSpecialistInfo> specialists() const;

    // 对全部公开与内部工具执行幂等资源清理，不受当前模型可用性过滤。
    // 单个回调返回错误或抛异常不跳过其余工具；返回首个错误，异常转为 Internal。
    // 注册完成后可由多个轮次并发调用，调用期间不得修改注册表。
    MaiError finishTurn(const std::string& sessionId, const std::string& turnId) const;
    // 不因一个清理器失败而跳过其余工具；异常转成错误，析构调用方不得抛出。
    MaiError closeSession(const std::string& sessionId) const;
    MaiError shutdown() const;

private:
    std::vector<std::unique_ptr<MaiTool>> mTools;
    std::unordered_set<std::string> mInternalNames;
};

// 把所有内置工具装进清单。
//
// **工厂声明在各自的头里**（MaiEditTool.h、MaiExecCommandTool.h 之类），不在这儿。
// 都堆在这个头上的话，它会变成个杂货铺：改一个工具要动所有人都包含的文件，
// 而且看不出哪个声明属于哪个实现。
//
// shell 只在跑得了外部进程的平台上注册，见 MaiProcess.h。
// includeFileTools=false 供桌面宿主只暴露终端和补丁路径；不删除共享文件实现。
// 默认 true 保持普通库/CLI 合同，移动宿主仍可独立注册完整原生文件工具组。
// apply_patch 不受此开关影响。
void registerMaiBuiltinTools(MaiToolRegistry& registry, bool includeFileTools = true);
