// 文件作用：桌面端创作中心和 Agent 会话；AgentController 负责流程编排、异步回调和状态转换，本文件给出其声明。
// 类型关系：AgentController final : public QObject；审阅时可据此追踪父类、接口或回调契约。
// 对外边界：本文件给出 AgentController 的类型和函数声明；参数、返回值和对象生命周期以此为准。
// 直接依赖：MaiAgent.h；实现与这些接口协作。
#pragma once

#include <QObject>
#include <QJsonObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <functional>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "MaiAgent.h"

// MaiAgent 的事件是普通 C++ 回调，不是 Qt 信号，而且**不在主线程上触发**。
// 把它排队搬到 Qt 的事件循环里，是这个类存在的全部理由。
//
// ---- 为什么不能让界面直接订阅事件总线 ----
//
// MaiEventBus 的处理函数在 publish 的那个线程上同步调用，
// 流式期间那是网络读线程（见 MaiEventBus.h 的线程契约）。在那里碰 QWidget
// 是未定义行为；
// 而且那条契约还规定处理函数里不许做慢活——查一次数据库、刷一次界面都算，会直接拖慢模型吐字。
//
// 所以核心回调只更新轻量失效序列并把事件原样 emit 出去。
// 跨线程的信号是**排队**投递的（接收方在主线程，Qt 自动选 QueuedConnection），
// 投递符合该快速回调契约。查库交给同进程串行 worker；排版和控件更新留在主线程。
//
// ---- 正文和思考过程为什么要分两个信号 ----
//
// 两种增量在协议上**长得一模一样**（field 都是 "text"），
// 唯一的区别是 partId 指向的片段是 MaiTextPart 还是 MaiReasoningPart。
// 要分清就得拿 partId 去查存储——这份只读快照由 worker 点取所属消息，
// 再按事件顺序回主线程维护 partId -> 类型小表，后续增量直接查该表。
//
// 这件事必须做对：思考过程是模型的草稿，当成正文显示出来的话，
// 用户看到的是一段语无伦次的自言自语接着真答案。MaiAgent
// 那边踩过一次，有回归用例盯着。
//
// ---- 用法 ----
//
//   auto* agent = new AgentController(config, dbPath, this);
//   connect(agent, &AgentController::textDelta, this, &ChatView::appendText);
//   connect(agent, &AgentController::permissionAsked, this,
//   &ChatView::showApprovalCard); const QString sid =
//   agent->createSession(QDir::currentPath()); agent->sendPrompt(sid, "你好");
//   // 立刻返回，回答从信号里来
class AgentController final : public QObject {
    Q_OBJECT

public:
    using ToolRegistrar = std::function<void(MaiToolRegistry&)>;

    struct ModelConfig {
        // 不带末尾斜杠，也不带具体路径。例如：
        //   https://open.bigmodel.cn/api/v1   GLM Responses
        //   http://127.0.0.1:11434/v1         自有端点
        QString baseUrl;
        QString apiKey;
        // 即使主模型选 DeepSeek，媒体专用模型仍使用 GLM 凭据。
        QString glmApiKey;
        QString deepseekApiKey;
        QString arkApiKey;
        QString miniMaxApiKey;
        // 每次请求读取当前账号 Key；配置查询也只读此缓存。宿主须保证线程安全且不触网。
        std::function<QString(const QString&)> accountModelKeyProvider;
        std::function<bool(const QString&, const std::atomic<bool>&)> accountModelCredentialAcquirer;
        std::function<bool()> accountModelCredentialAcquisitionAvailable;
        std::function<QString()> glmApiKeyProvider;
        std::function<QString()> miniMaxApiKeyProvider;
        QString glmBaseUrl;
        QString deepseekBaseUrl;
        QString openrouterBaseUrl;
        QString openaiBaseUrl = QStringLiteral("https://api.openai.com/v1");
        QString wanApiKey;
        QString wanWorkspaceId;
        // 短期 Ark/百炼凭据由账号会话提供；工具执行时实时读取，不捕获构造时的旧密钥。
        std::function<QString()> arkApiKeyProvider;
        std::function<QPair<QString, QString>()> wanCredentialsProvider;
        std::function<QPair<QString, QString>()> mediaServiceAccessProvider;
        QString modelName = QStringLiteral("deepseek-flash");
        QString reasoningEffort = QStringLiteral("high");
        MaiWireApi wire = MaiWireApi::Responses;
        MaiApprovalPolicy approvalPolicy = MaiApprovalPolicy::OnRequest;
    };

    // 当前会话的有效配置；旧空字段只继承构造时的固定默认值。
    // configured 仅查询宿主已缓存的凭据/客户端，不发网络请求。
    struct SessionModelConfiguration {
        QString model;
        QString reasoningEffort;
        MaiWireApi wire = MaiWireApi::Responses;
        bool configured = false;
        // The selected route can acquire credentials before sending. This does
        // not claim a cached key is presently configured or perform any I/O.
        bool credentialAcquisitionAvailable = false;
    };

    // databasePath 为空表示纯内存：进程退出后会话和消息都不留。
    //
    // model.baseUrl 为空表示空转——建会话、翻历史照常，发消息会以"没有配置模型"
    // 收场。 界面还没配好模型时是这个状态。
    AgentController(const ModelConfig& model, const QString& databasePath, QObject* parent = nullptr);
    AgentController(const ModelConfig& model, const QString& databasePath, ToolRegistrar hostTools,
                    QObject* parent = nullptr);
    // Product startup transfers the backend prepared on its opening worker.
    // It is used directly by MaiAgent; this overload never opens a second store.
    AgentController(const ModelConfig& model, const QString& databasePath,
                    std::unique_ptr<MaiSessionStore> preparedStore, ToolRegistrar hostTools,
                    QObject* parent = nullptr);

    // 自己塞一个模型实现进来。给测试用，也给以后接别的供应商留的口子。
    AgentController(std::unique_ptr<MaiModelClient> model, const QString& databasePath, QObject* parent = nullptr);
    AgentController(std::unique_ptr<MaiModelClient> model, const QString& databasePath, ToolRegistrar hostTools,
                    QObject* parent = nullptr);

    ~AgentController() override;

    // 打开数据库失败时非空，此时这个对象仍然可用（退化成纯内存）。
    QString openError() const;

    // 底层核心。
    // 普通核心 API；调用者自行遵守其线程契约。GUI 历史与事件所属消息读取
    // 使用 readOnWorker，在同一权威 backend 上查询，再回主线程投影。
    MaiAgent& agent();
    // GUI caller. Bounded storage work uses the existing Agent/backend on one
    // owned serial worker; work must capture values, never GUI objects. Delivery
    // runs on the GUI thread while context is alive and cancellation is false.
    // Canceling discards queued/results, but cannot interrupt a backend read.
    // Controller joins this worker before destroying its unique Agent.
    using ReadCancellation = std::shared_ptr<std::atomic<bool>>;
    // Same worker/backend, admitted only when ordinary reads and accepted
    // mutations are drained. A running read cannot be preempted; callers bound
    // each job and queue length. Shutdown discards queued preparation jobs.
    void prepareOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                         std::function<void()> completion, ReadCancellation cancellation = {});
    void readOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                      std::function<void()> completion, ReadCancellation cancellation = {});
    // An accepted mutation uses that same Agent/worker even if its UI context
    // disappears. Only delivery is scoped to context; shutdown drains accepted
    // writes before destroying the backend. Callers retain Core authorization.
    void mutateOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                        std::function<void()> completion);
    // Canonical invalidation for one owner and its known descendants, never a
    // global message counter. These metadata-only queries are thread-safe.
    quint64 storageEventRevision(const QString& sessionId) const;
    // Worker caller supplies an authoritative metadata snapshot. This records
    // dependency lineage only, not another session/message store.
    void observeSessionParent(const MaiSession& session);
    // GUI-only read-only title projection. Legacy imported titles are checked
    // in bounded worker pages; manual and other titles do no history
    // read. A completed projection emits sessionStructureChanged, never writes
    // Core data and never keeps a background raw Agent pointer alive. Pending
    // checks use the existing new-conversation placeholder.
    QString sessionDisplayTitle(const MaiSession& session);

    // ---- 变更 ----都是立刻返回的。失败时返回空串 / false，错误文本从
    // lastError() 取。

    QString createSession(const QString& directory, const QString& title = QString());
    bool setSessionDirectory(const QString& sessionId, const QString& directory);
    bool sendPrompt(const QString& sessionId, const QString& text);
    bool sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths);
    bool sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                    const QString& quotedMessageId);
    bool sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                    const QStringList& videoPaths, const QString& quotedMessageId);
    // 补充明确绑定的活动轮次。requestId 在重试中保持不变，由核心去重；
    // 目标轮已结束/停止时返回 false，绝不自动转成新一轮发送。
    bool steerPrompt(const QString& sessionId, const QString& turnId, const QString& requestId, const QString& text,
                     const QStringList& imagePaths = {}, const QStringList& videoPaths = {},
                     const QString& quotedMessageId = QString());
    // 失败返回 false 并重置 out；const 查询不改 lastError()。
    bool sessionModelConfiguration(const QString& sessionId, SessionModelConfiguration& out) const;
    // Derive labels from this one read result without acquiring storage again.
    bool sessionModelConfiguration(const MaiSession& session, SessionModelConfiguration& out) const;
    // nullopt 保留强度；显式空串恢复继承。型号与强度同一次提交，拒绝时不部分写入。
    // busy 仅拒绝有效配置的实际变化；同值重投影不会打断活动任务。
    // 无写入的同值操作不要求凭据；实际写入须有客户端及所选供应商缓存凭据。
    bool setSessionModelConfiguration(const QString& sessionId, const QString& model,
                                      std::optional<QString> reasoningEffort = std::nullopt);
    bool setModel(const QString& sessionId, const QString& model);
    // 只影响后续 createSession，绝不改已有会话或旧空值的解析结果。
    bool setDefaultModel(const QString& model);
    using SessionTaskCompletion = std::function<void(const QJsonObject&)>;
    // GUI caller; persistence and scheduler work share an owned serial worker.
    // Completion returns on the GUI thread only while context is alive. The
    // request uses action/requestId and never supplies a second target Session.
    void manageSessionTasks(const QString& sessionId, const QJsonObject& request, QObject* context,
                            SessionTaskCompletion completion);
    bool interrupt(const QString& sessionId);
    // Reject stale owner-turn controls; empty expectedTurn preserves the ordinary API.
    bool interrupt(const QString& sessionId, const QString& expectedTurn);
    bool setApprovalPolicy(MaiApprovalPolicy policy);
    MaiApprovalPolicy approvalPolicy() const;
    // Actual public registry declarations, filtered as dispatch is for a model.
    // Empty model returns the public directory; no discovery, credentials or execution.
    std::vector<MaiToolSpec> availableToolSpecs(const QString& model = QString()) const;

    // approveForSession = true 表示"这个会话里这个工具以后别再问"。
    bool approvePermission(const QString& permissionId, bool approveForSession = false);
    bool denyPermission(const QString& permissionId);

    // 回答模型中途问的那句话。
    //
    // **一定要接。** 不接的话 question 工具会一直等下去：用户看到的是「卡住了」，
    // 而那一轮其实好好地停在闸门上。宁可不给模型这个工具，也不要给一个没人应答的。
    bool answerQuestion(const QString& questionId, const QString& answer);

    // 还在等回答的提问。界面重开后靠它把输入框摆回去。
    std::vector<MaiQuestionRequest> pendingQuestions() const;

    // 这个会话起过哪些子 Agent，含已经收掉的。界面靠它把子任务摆出来。
    std::vector<MaiSubAgentInfo> subAgents(const QString& parentSessionId) const;

    // 这个会话是不是那个会话的孩子。事件是按会话来的，面板拿它分辨
    // 「这条是子任务在动」还是「这条不关我事」。
    bool isChildOf(const QString& sessionId, const QString& parentSessionId) const;

    // 存储层按批次为活动流做检查点。切换视图时保留已收到的增量，
    // 使尚未落盘的最新文字仍显示在所属会话中。
    QString livePartText(const QString& sessionId, const QString& partId) const;

    // Returns a value snapshot shared by GUI validation and worker Stop errors.
    // Copying this diagnostic is thread-safe; it does not make other GUI APIs so.
    QString lastError() const;
    // GUI 线程读取最近请求的容量/整理快照；实时事件走缓存，冷会话从持久轮次恢复一次。
    std::optional<MaiContextStatus> contextStatus(const QString& sessionId) const;
    // Already delivered live measurement only; never opens or validates storage.
    std::optional<MaiContextStatus> observedContextStatus(const QString& sessionId) const;
    struct ModelRetryProgress {
        QString turnId;
        MaiModelRetryStatus status;
    };
    // GUI-only transient presentation for the exact still-active turn. This
    // never reads storage, schedules a retry or becomes conversation history.
    std::optional<ModelRetryProgress> modelRetryProgress(const QString& sessionId) const;

signals:
    // Structured Core recovery progress, delivered on this Controller's GUI
    // thread. detail is CLI wording and is never a numeric authority here.
    void modelRequestRetrying(const QString& sessionId, const QString& turnId, int attempt,
                              int limit, qint64 delayMs, bool waitingForConnection);
    void modelRequestRetryCleared(const QString& sessionId, const QString& turnId);
    void contextStatusChanged(const QString& sessionId);
    // A management client can add the first task while the owner page is already visible.
    void sessionTaskCreated(const QString& sessionId);
    // Core 已受理并登记活动轮次；所有输入入口统一通知，不依赖首 token 或本地发送按钮。
    // GUI 消费时还须核对 activeTurnId，过期的开始事件不能恢复已结束/被替换的等待状态。
    void turnStarted(const QString& sessionId, const QString& turnId);
    // 已切到 Qt 宿主线程的持久化消息更新，包含 assistant 最终完成及 user 落库。
    // 同步宿主据此点取原消息 ID，不暴露内部 Core 事件桥。
    void storedMessageUpdated(const QString& sessionId, const QString& messageId);
    // 本地或远端入口落库了一条用户消息。界面按消息 ID 呈现，同一条只画一次。
    void userMessageAdded(const QString& sessionId, const QString& messageId);

    // 模型说给用户听的话，一次一小段。**不带全量**，界面自己往后追加。
    void textDelta(const QString& sessionId, const QString& messageId, const QString& partId, const QString& delta);
    // 一次模型响应的公开正文已经落库；不等于整个活动轮次结束，也不包含推理或工具原始输出。
    void textCommitted(const QString& sessionId, const QString& messageId, const QString& partId,
                       const QString& turnId);
    // Core 在同一稳定 turn 中消费了准确补充输入并建立新 assistant 段。
    void steeringApplied(const QString& sessionId, const QString& assistantMessageId, const QString& turnId,
                         const QStringList& inputMessageIds);

    // 模型的思考过程。界面通常折叠显示，或者干脆不显示——但**至少要让用户知道它在想**：
    // 真实的推理模型思考期能有十几秒，这段时间里一个正文字符都不会来，屏幕上没反应和卡死分不开。
    void reasoningDelta(const QString& sessionId, const QString& messageId, const QString& partId,
                        const QString& delta);

    // 工具状态或原生媒体片段已落库。保留原信号名；接收方按实际 MaiMessagePart.body 分派，
    // 不能把截图等 MaiImagePart 当成工具正文丢弃。事件只带 id，再点取所属消息与准确 part。
    void toolPartChanged(const QString& sessionId, const QString& messageId, const QString& partId);

    // 有一次工具调用在等用户点头。详情同样去查：agent().listPendingPermissions()。
    void permissionAsked(const QString& permissionId, const QString& sessionId);

    // partId 指向那次 question 工具调用，界面据此知道把输入框摆在哪条下面。
    void questionAsked(const QString& questionId, const QString& sessionId, const QString& partId);
    void questionAnswered(const QString& questionId, const QString& sessionId);
    // 裁决落地了。**包括不是本界面发起的那次**——多端同时开着时这是唯一的同步手段。
    void permissionReplied(const QString& permissionId, const QString& decision);

    // 保留核心的终态轮次 ID。提问或审批先刷新时，当前运行轮次可能已清空。
    void turnFinished(const QString& sessionId, const QString& turnId);
    // Only a successful exact-turn Stop emits this signal. Receivers may connect
    // directly across threads solely to revoke thread-safe ownership markers.
    void turnInterrupted(const QString& sessionId, const QString& turnId);
    // 这一轮出错了。**用户主动中断不会走这里**——那不是故障。
    void turnFailed(const QString& sessionId, const QString& message);
    // 会话标题变了（第一轮结束后会用用户那句话自动填上）。
    void sessionTitleChanged(const QString& sessionId, const QString& title);
    void sessionStructureChanged();
    // Imported quoted context is a store refresh, never a live user/turn receipt.
    void contextImported(const QString& sessionId);

private:
    void enqueueAgentWork(QObject* context, std::function<void(MaiAgent&)> work,
                          std::function<void()> completion, ReadCancellation cancellation,
                          bool acceptedMutation, bool backgroundPreparation = false);
    void refreshStorageLineage(MaiAgent& agent, const std::string& sessionId);
    void synchronizeStorageLineage(MaiAgent& agent);
    void clearModelRetryProgress(const QString& sessionId, const QString& turnId,
                                 const char* reason);
    struct EventRead;
    void deliverEvent(const MaiEvent& event, const std::shared_ptr<EventRead>& read);
    void advanceSessionDisplayTitle(const QString& sessionId);
    bool submitPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                      const QStringList& videoPaths, const QString& quotedMessageId, const QString& turnId,
                      const QString& requestId);
    // 事件从核心的线程过来，经这个信号排队到主线程。私有：界面不该直接连它，
    // 它带的是未经分类的原始事件。
    void rawEvent(const MaiEvent& event);
    void startScheduledTasks();
    Q_SIGNAL void eventQueued(const MaiEvent& event);
    Q_SLOT void onEventQueued(const MaiEvent& event);

    struct Runtime;
    std::unique_ptr<Runtime> runtime_;
};

// 跨线程排队投递必须知道怎么拷贝这个类型。少了这一行，
// 连接会在运行期报 "Cannot queue arguments of type
// MaiEvent"，事件静默丢掉——表现是界面完全不动， 而没有任何报错。
Q_DECLARE_METATYPE(MaiEvent)
