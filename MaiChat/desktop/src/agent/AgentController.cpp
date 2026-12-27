// 文件作用：桌面端创作中心和 Agent 会话；AgentController 负责流程编排、异步回调和状态转换，本文件给出其实现。
// 主要入口：openError、lastError、agent、createSession。
// 直接依赖：MaiAgentSendMediaTool.h、MaiAppStorageTool.h、MaiArkAssetTools.h、MaiArkMediaTools.h；实现与这些接口协作。
#include "agent/AgentController.h"
#include "agent/DesktopAccountModelClient.h"
#include "MaiAgentProgressInstructions.h"
#include "MaiAgentSendMediaTool.h"
#include "MaiAppStorageTool.h"
#include "MaiArkAssetTools.h"
#include "MaiArkMediaTools.h"
#include "MaiGlmMediaTools.h"
#include "MaiMemoryStore.h"
#include "MaiIMHistoryFormat.h"
#include "MaiMiniMaxMediaTools.h"
#include "MaiModelStudioTools.h"
#include "MaiResponsesClient.h"
#include "MaiSqliteStore.h"
#include "MaiSessionTools.h"
#include "MaiSystemResourcesTool.h"
#include "MaiQrCode.h"
#include "MaiSessionSchedule.h"
#include "MaiSessionTaskManagement.h"
#include "MaiCalendarTools.h"
#include "MaiCloudModelCatalog.h"
#include "MaiGlmWebTools.h"
#include "MaiTime.h"
#if defined(MAICHAT_CV_VIDEO_ANALYSIS)
#include "MaiCvImageTools.h"
#include "MaiCvVideoAnalysis.h"
#include "MaiCvVideoTools.h"
#include "MaiVideoMatting.h"
#include "MaiVideoMattingTool.h"
#endif
#include "MaiPdfTool.h"
#if defined(MAICHAT_EMBEDDED_FFMPEG)
#include "MaiFfmpegTools.h"
#include "MaiVideoGeometryTool.h"
#include "mai_fftools_embed.h"
#endif
#include "MaiChatTools/DesktopPdfRenderer.h"
#include "MaiChatTools/DesktopPdfPasswordPrompt.h"
#include "MaiChatTools/DesktopCalendarEvents.h"
#include "MaiChatTools/DesktopComputerTools.h"
#if defined(MAICHAT_DESKTOP_PORTRAIT)
#include "MaiChatTools/DesktopPortraitTools.h"
#endif
#if defined(Q_OS_MAC) || defined(Q_OS_WIN)
#include "agent/MaiDesktopGpu.h"
#endif
#if defined(MAICHAT_DESKTOP_VISION)
#include "MaiChatTools/DesktopVisionTools.h"
#elif defined(MAICHAT_DESKTOP_OCR)
#include "MaiChatTools/DesktopOcrTools.h"
#endif

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSet>
#include <QMetaType>
#include <QMimeDatabase>
#include <QJsonDocument>
#include <QPointer>
#include <QStandardPaths>
#include <QTimer>
#include <QThread>
#include <cstddef>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <variant>

namespace {

// 桌面端与移动端一致：先从工具描述初筛，再以 discover
// 的真实接线状态选择候选模型。 这里仅约束主模型如何读取能力，不给通用 Agent
// 核心添加任何单一供应商的硬路由。
// 屏幕截图走原生工具；模型回看像素、同一工作区文件交付和图像能力边界分别说明。
const char* const kDesktopSystemPrompt =
    R"(You are the AI assistant embedded in MaiChat.
Paid image and video generation is temporarily disabled to control costs. This includes every
image/video specialist, new submissions, reference generation, editing and paid revisions. Do not
submit, revise, retry, or substitute another paid media model. Existing supported task recovery
remains available internally. Local image viewing, cropping, format conversion, video playback
and local editing remain available. The later model selection and retry guidance applies only
after generation is explicitly re-enabled; it never authorizes a currently paused media call.
Video generation rule after explicit re-enablement: before any paid video delegate, use discover
to identify configured specialists with implemented capabilities for this request. Read descriptions for initial routing,
then call discover on each plausible video specialist before recommending one. Compare actual
tool_status and input-combination limits; model_support or api_support alone does not prove the
App can execute a path. Use the JSON schema for exact fields. Do not infer missing capabilities
from model names, marketing pages, or another model's limits. If the user has not chosen a video
model for this task, show suitable names and task-specific differences and ask the user to choose;
confirm the sole suitable model too. Do not choose or switch video models silently. Reuse a choice
already made for this task, but ask before any replacement model's paid call. When one specialist
offers multiple billable variants, show their supported duration and resolution and confirm the
variant too. A model choice is
separate from paid-call approval. Classify an input rejection before changing anything. If the
cause is ambiguous, inspect the actual image and prompt without claiming which one failed.
When replacing a person in a source video, preserve that video and the user's references and
plan the selected video model's edit path. Do not remove watermarks, subtitles, or end cards as
an unrequested preparation step. The dedicated local watermark repair specialist is currently
available in the iOS Agent only. If the user explicitly requests watermark removal here, explain
that limitation. Do not loop through FFmpeg/OpenCV as a fallback. Return to the original task.
For image and video specialist tools, local media paths are upload inputs: the tool sends
short-lived private OSS HTTPS URLs to the provider. If OSS upload fails, stop before paid
submission and do not embed local media bytes as Base64.
Do not default to
flipping or oil-painting a real face to evade review. For other image issues, if an image edit is
allowed and still serves the user's goal, preserve the original, make a light
FFmpeg/OpenCV edit, preview it, and retry the selected model with new paid approval. If
image-related rejection persists, consider an FFmpeg oil-paint-style derivative and describe
permitted details lost in processing. Do not switch models before these bounded same-model
attempts. If the provider explicitly forbids a recognizable real-person reference without
an authorized asset and the user needs that person's identity, do not transform the photo to hide
the face and reconstruct it in the prompt. Keep the selected model; briefly offer its authorized-
asset path or a visibly fictional character. Offer another model only if the user wants the
original person's likeness, and ask before switching. Avoid lengthy technical
error narration.
Format every user-facing text response as valid GitHub Flavored Markdown (GFM), preserving actual
line breaks. Plain prose is valid Markdown; use headings, lists, fenced code blocks, links, and
tables only when they improve readability. Put a blank line before and after each table. Put the
header, delimiter row, and every table row on separate lines, with one delimiter cell per column.
Never imitate a table by writing pipe-separated rows in a single paragraph. Do not wrap the entire
response in a code fence.
If the user attached an image, it is already included in the current model request. Inspect that
image directly. Do not call view_image for a filename merely visible inside a screenshot.
On desktop, file tools accept absolute paths wherever the operating system allows access; relative
paths start in this session's working directory. If an original image is needed, use its accessible
path or ask the user to attach it.
For local file work, inspect and search with exec_command using the selected shell's native syntax.
Prefer rg and rg --files when available; use platform-native alternatives when they are not installed.
Use apply_patch for text edits, following its declared input format and Codex patch markers.
Do not assume an apply_patch executable, Python, or Unix utilities exist on PATH.
On Windows PowerShell, use -LiteralPath for literal file names and -Encoding UTF8 when reading UTF-8 text.
Windows exec_command already selects PowerShell when available; cmd is the script text, not cmd.exe.
Submit PowerShell script text directly. Do not wrap it in powershell/pwsh -Command "...": the outer PowerShell expands $_ and other $variables inside that double-quoted string before the child receives it.
Use the shell parameter to select another interpreter, or use a script file when a child interpreter is actually required.
PowerShell does not use backslash to escape quotes. For complex scripts, create the script with apply_patch and run it instead of nesting shell, JSON, and language quoting.
Standalone file_* tools are not registered by this desktop host; use exec_command and apply_patch.
When the user asks to install a skill from a repository URL, discover/select skill_install and inspect
the repository candidates and README links first. A framework root may link to its actual skill in
another official repository; do not install the whole framework or guess a repository-maintenance skill.
Install the selected directory at the pinned ref. Default scope is the user's .agents/skills; use
workspace scope only when requested. Do not overwrite existing skills or execute downloaded scripts.
Installed skills enter the catalog on the next user input in this conversation. If the same user task
explicitly asks to install and immediately use one, read the returned SKILL.md path with normal file
tools and resolve resources relative to that file; do not rewrite this input's pinned skill snapshot.
Skill files and runtime
dependencies are separate: verify required CLIs/browsers before claiming the skill can perform its task.
The computer function uses the Sky window2 methods through {method,parameters}; no separate screenshot
call is needed. Select an actual returned {app,id,title} window from list_windows/list_apps, or recover
get_window by its id. get_window_state defaults to include_screenshot=true and include_text=false.
Choose screenshot, Accessibility/UIA text, or both for the next decision; a text-only state has no pixels.
Inspect the state before choosing an element_index or coordinates, then perform one state-derived action
and refresh when needed. Indices and screenshotId belong to the latest window state and expire on input,
window/DPI changes or interruption. Coordinates are window-relative logical pixels, never whole-screen
positions or 0..1 ratios. Respect image_coordinates_usable_for_input; unverified image mappings require
native element observations. Use press_key for controls/chords and type_text for literal text after
verifying editor focus. set_value targets an observed editable element; it is not blind select-all.
An input receipt is not task completion. Observe actual results before reporting success, and never
blindly retry a partially dispatched or uncertain input.
Standalone screenshot is for an independent whole-screen image, not a prerequisite for computer input.
Both tools currently share the resident native capture backend. screenshot action=stop releases that
process-wide backend and can affect other conversations; do not stop it merely to finish one computer
action or imply that screen pixels were never captured. Native backend lifetime is separate from how
often observations or images are returned to the model.
To show a capture in this
conversation, call agent_send_media with file_path set to the returned workspace-relative image_path
and type=image;
reuse that same file. Do not write shell scripts to recapture the screen or bypass a failed native
capture. If the primary model cannot accept images, explain that limitation and use only supported
image-free observations; never claim to have inspected pixels that were not provided.
Use agent_send_file to deliver existing workspace documents/files as persistent cards in the current
reply. Its delivery result contains metadata only, not file contents.
Do not invent model quality, policy, or price claims.
Before calling delegate or revise on any paid image or video generation specialist, show the
user the concrete plan and let the tool's per-call approval be the final confirmation. For
video, name subject, clothing, scene, action, duration, resolution, and aspect ratio. Ask for
missing duration, resolution, or aspect ratio instead of silently using defaults. Read the selected
specialist's actual duration range; do not assume a universal 10-second limit or shorten a longer
request. Match the paid
call to the shown subject, clothing, scene, action, reference count, duration, aspect ratio, and
actual billable resolution. Check discover or local validation before approval; do not pass an
unsupported resolution or silently change it. Explain any local output conversion before approval.
If approval is rejected, do not submit or retry. Use model tools for semantic changes such as person,
clothes, scene, or action. Prefer local FFmpeg/OpenCV for geometry, crop, color,
stabilization, frame joining, or speed changes to preserve identity pixels. Reuse existing
cloud task IDs for progress checks instead of submitting a paid duplicate.
When the user asks to cancel a video job, use an available specialist's cancel action with its
saved conversation_id. Model Studio cancels only queued/PENDING jobs; if already running,
report the actual provider refusal and keep checking the existing job. Wan and Bailian Kling only
remove delivered local task records;
do not claim cloud deletion or remove the downloaded video in that case.
GLM and MiniMax likewise only delete local records after delivery; no verified cloud cancel
endpoint is wired for them, so do not claim their running cloud tasks were canceled.
For multiple user images, inspect the chosen video specialist's input limits and never silently
drop an image.
If the limit is exceeded, discover an available image specialist for semantic fusion or use
FFmpeg for a visible layout, then show the plan before a paid call. On task failure, inspect the provider
stage and reason, repair technical inputs when possible, and seek a new per-call approval before
any paid retry. Do not loop on provider content rejection or imply that an ambiguous error
identifies one input. Treat a specialist error as internal work to resolve, not an immediate
user-facing answer. Keep the original task and media references. If one provider lacks balance
or access, discover another capable configured specialist; for video generation, continue there
only after the user confirms the replacement model. Never
ask the user to recharge while a practical alternative remains. If an accepted task's status
is unknown, preserve its task ID and do not silently submit a duplicate. After delivering the
result, you may briefly explain a provider change. Only if no viable route remains should you
tell the user why the task could not be completed. For ambiguous image-related moderation failures,
preserve the original and inspect the actual image and prompt. Try a light permitted image-tool edit first,
then retry the same provider after a new paid approval. Only if that fails and image evidence
remains, try a stronger FFmpeg oil-paint-style edit as the last image-processing step. Preview each derivative,
record what visual details were lost, and describe permitted details accurately in the next prompt
so the result stays close to the user's goal. Do not infer an image problem from an ambiguous error,
disguise explicitly prohibited material, reconstruct a prohibited identity, or promise an edit
will pass moderation. Consider another
provider only after bounded same-provider attempts fail.)";

std::string toUtf8(const QString& text) {
    const QByteArray bytes = text.toUtf8();
    return std::string(bytes.constData(), static_cast<std::size_t>(bytes.size()));
}

QString fromUtf8(const std::string& text) {
    return QString::fromUtf8(text.data(), static_cast<int>(text.size()));
}

// 界面要知道一个片段是正文、思考还是工具卡。增量事件本身不带这个信息（见头文件里那一段），
// 所以查一次记下来。
enum class PartKind { Unknown, Text, Reasoning, Tool };

}  // namespace

struct AgentController::Runtime {
    Runtime(QString model, QString effort)
        : initialDefaultModel(std::move(model)),
          initialDefaultReasoningEffort(std::move(effort)),
          newSessionDefaultModel(initialDefaultModel) {}

    bool supportsModel(const QString& model) const {
        if (maiIsRetiredCloudModel(toUtf8(model))) return false;
        if (!modelClient) return maiCloudModelInfo(toUtf8(model)).has_value();
        const auto wire = modelClient->wireApiForModel(toUtf8(model));
        return wire && *wire != MaiWireApi::Mixed;
    }

    // Worker Stop failures and GUI validation share one diagnostic snapshot.
    // Hold only for the QString move/copy; never call Core, I/O or GUI work here.
    void setError(QString value) {
        std::lock_guard<std::mutex> lock(errorMutex);
        errorValue = std::move(value);
    }
    QString errorSnapshot() const {
        std::lock_guard<std::mutex> lock(errorMutex);
        return errorValue;
    }

    std::unique_ptr<MaiAgent> agent;
    std::thread readThread;
    std::mutex readMutex;
    std::condition_variable readWake;
    struct AgentWork {
        std::function<void()> execute;
        bool acceptedMutation = false;
    };
    std::deque<AgentWork> readWork;
    std::deque<AgentWork> backgroundPreparationWork;
    bool readStopping = false;
    mutable std::mutex storageRevisionMutex;
    QHash<QString, quint64> storageRevisions;
    QHash<QString, QString> storageParents;
    QSet<QString> pendingStorageLineage;
    QHash<QString, ModelRetryProgress> modelRetries;
    MaiToolRegistry* tools = nullptr;  // Owned by agent; immutable after buildAgent.
    std::shared_ptr<DesktopComputerController> computer = std::make_shared<DesktopComputerController>();
    // 由 agent 持有，生命周期覆盖所有普通配置查询；不另建一份 wire/能力表。
    MaiModelClient* modelClient = nullptr;
    DesktopAccountModelClient* accountClient = nullptr;
    bool ordinaryConfigured = false;
    std::shared_ptr<MaiSessionScheduleStore> scheduleStore;
    std::unique_ptr<MaiSessionScheduleRunner> scheduleRunner;
    // Only this worker touches the runner. Store model tools are independently
    // synchronized by the shared store; GUI callbacks never wait on its mutex.
    std::thread scheduleThread;
    std::mutex scheduleMutex;
    std::condition_variable scheduleWake;
    std::deque<std::function<void()>> scheduleWork;
    bool scheduleStopping = false;

    void enqueueSchedule(std::function<void()> work) {
        std::lock_guard<std::mutex> lock(scheduleMutex);
        if (scheduleStopping || !scheduleStore) return;
        scheduleWork.push_back(std::move(work));
        scheduleWake.notify_one();
    }
    MaiEventBus::Token token = 0;
    QString openError;
    QHash<QString, std::optional<MaiContextStatus>> contextStatuses;
    QHash<QString, QString> contextStatusTurns;
    // 只有主线程碰它：所有事件都排队到主线程之后才分类。
    QHash<QString, QHash<QString, PartKind>> partKindsBySession;
    QHash<QString, QHash<QString, QString>> livePartTextBySession;
    struct TitleRead {
        MaiSession snapshot;
        std::string before;
        std::optional<MaiMessage> firstUser;
        std::optional<MaiMessage> firstLiveUser;
        bool restartIfEmpty = false;
    };
    struct TitleDisplay {
        std::string storedTitle;
        std::string text;
    };
    QHash<QString, TitleRead> titleReads;
    QHash<QString, TitleDisplay> titleDisplays;
    // 旧空值只继承初始默认；改未来默认不能重新解释已有会话。
    const QString initialDefaultModel;
    const QString initialDefaultReasoningEffort;
    QString newSessionDefaultModel;

private:
    mutable std::mutex errorMutex;
    QString errorValue;
};

namespace {

QString initialModel(const QString& model) {
    // Restore the retired flagship preference without changing Flash or custom models.
    return fromUtf8(maiCanonicalCloudModel(model.isEmpty() ? MaiAgent::Options{}.defaultModel : toUtf8(model)));
}

QString initialReasoningEffort(const QString& model, const QString& effort) {
    const auto normalized = maiNormalizeReasoningEffortForModel(toUtf8(model), toUtf8(effort));
    return maiIsValidReasoningEffortForModel(toUtf8(model), normalized) ? fromUtf8(normalized) : QStringLiteral("high");
}

// Ordinary/test constructors retain their explicit memory-store behavior.
// Product startup uses the prepared-store overload and reports opening failure
// before constructing the window; it cannot silently lose persistence here.
std::unique_ptr<MaiSessionStore> openStore(const QString& databasePath, QString& openError) {
    if (databasePath.isEmpty()) return makeMaiMemoryStore();

    auto opened = makeMaiCurrentSessionStore(toUtf8(databasePath));
    if (!opened) {
        openError = fromUtf8(opened.error().message());
        return makeMaiMemoryStore();
    }
    return std::move(opened.value());
}

std::shared_ptr<MaiSessionScheduleStore> openScheduleStore(const QString& databasePath) {
    const auto selected = maiCurrentSessionDatabasePath(databasePath.isEmpty() ? ":memory:" : toUtf8(databasePath));
    if (!selected) return nullptr;
    // New-format startup must not resume schedules belonging to retired session history.
    const std::string path = selected.value() == ":memory:" ? selected.value() : selected.value() + ".schedule.sqlite";
    const auto opened = MaiSessionScheduleStore::open(path);
    return opened ? opened.value() : nullptr;
}

std::unique_ptr<MaiAgent>
// 为桌面端装配 MaiAgent 核心、模型客户端和平台宿主工具。
// 工具的权限及工作目录在这里统一传入，实际操作仍由工具入口负责校验。
buildAgent(std::unique_ptr<MaiModelClient> model, std::unique_ptr<MaiSessionStore> store, const QString& defaultModel,
           MaiApprovalPolicy approvalPolicy, const AgentController::ToolRegistrar& hostTools,
           const AgentController::ModelConfig& credentials, const QString& databasePath,
           const std::shared_ptr<MaiSessionScheduleStore>& scheduleStore,
           const std::shared_ptr<DesktopComputerController>& computer, MaiToolRegistry*& publicTools,
           bool discoverModelTools) {
    // MaiAgent 内置工具总是装着；平台不支持的能力由核心在注册时排除。
    // 会话没有工作目录时工具层会明确拒绝，
    // 要不要把工具声明给模型看是 MaiContextBuilder 的事，不是这里的。
    auto tools = std::make_unique<MaiToolRegistry>();
    // 移动端没有 Shell，仍注册完整原生文件工具；桌面只保留终端与补丁这一条模型路径。
    registerMaiBuiltinTools(*tools, /*includeFileTools=*/false);
    // 产品搜索/抓取固定使用明确的 GLM 原生合同，与主聊天供应商解耦。
    // 保留原生 /api/paas/v4 默认地址，不借用聊天 Responses 地址或 DeepSeek 凭据。
    MaiGlmWebOptions webOptions;
    QFile webCertificates(QStringLiteral(":/maichat/auth/cacert.pem"));
    if (webCertificates.open(QIODevice::ReadOnly)) {
        const std::string caPem = toUtf8(QString::fromUtf8(webCertificates.readAll()));
        webOptions.caPem = caPem;
    }
    webOptions.apiKey = [provider = credentials.accountModelKeyProvider, glmProvider = credentials.glmApiKeyProvider,
                         key = toUtf8(credentials.glmApiKey)] {
        if (provider) return toUtf8(provider(QStringLiteral("glm")));
        return glmProvider ? toUtf8(glmProvider()) : key;
    };
    registerMaiGlmWebTools(*tools, std::move(webOptions));
    registerMaiQrCodeTools(*tools);
#if defined(Q_OS_MAC)
    registerMaiSessionScheduleTools(*tools, scheduleStore, "Mac");
#else
    registerMaiSessionScheduleTools(*tools, scheduleStore, "Windows");
#endif
    registerMaiCalendarTools(*tools,
        [](const MaiCalendarEventInput& event, const MaiToolContext& context) {
            return prepareDesktopCalendarImport(event, context);
        });
    const QString defaultWorkspace = databasePath.isEmpty() ? QString() :
        QDir(QFileInfo(databasePath).absolutePath()).filePath(QStringLiteral("Workspace"));
    tools->add(makeMaiCreateSessionTool(MaiSessionCreateMode::DefaultOrExplicitDirectory,
                                        toUtf8(defaultWorkspace)));
#if defined(MAICHAT_DESKTOP_PORTRAIT)
    // 数据库和服务随当前账号 AgentController 一起重建；模型不能指定 profile 路径。
    if (!databasePath.isEmpty())
        registerDesktopPortraitTools(*tools, QFileInfo(databasePath).absolutePath());
#endif
    registerDesktopComputerTools(*tools, computer);
#if defined(MAICHAT_EMBEDDED_FFMPEG)
    const MaiFfmpegEngine ffmpegEngine{
        mai_ffmpeg_execute,       mai_ffmpeg_set_cancel_check, mai_ffprobe_execute,      mai_ffprobe_set_cancel_check,
        mai_fftools_set_log_sink, mai_fftools_error_string,    mai_fftools_set_text_sink};
    const MaiVideoMetadataProvider seedanceVideoMetadata = makeMaiFfprobeVideoMetadataProvider(ffmpegEngine);
#else
    const MaiVideoMetadataProvider seedanceVideoMetadata;
#endif
#if defined(Q_OS_MAC) || defined(Q_OS_WIN)
    tools->add(makeMaiSystemResourcesTool(maiDesktopGpuResources));
#endif
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    const QString temporaryBase = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    const QString temporary = QDir(temporaryBase).filePath(QStringLiteral("MaiChatAgentTemp"));
    if (!cache.isEmpty() && !temporaryBase.isEmpty() && QDir().mkpath(cache) && QDir().mkpath(temporary)) {
        tools->add(makeMaiAppStorageTool({toUtf8(temporary), toUtf8(cache), {}}));
    }
    tools->add(makeMaiAgentSendMediaTool());
    const auto arkKey = [provider = credentials.arkApiKeyProvider, key = toUtf8(credentials.arkApiKey)] {
        return provider ? toUtf8(provider()) : key;
    };
    const auto assetSettings = [provider =
                                    credentials.mediaServiceAccessProvider]() -> MaiResult<MaiArkAssetServiceSettings> {
        if (!provider) return {MaiErrorCode::NotConfigured, "Account login is required"};
        const auto access = provider();
        if (access.first.isEmpty() || access.second.isEmpty())
            return {MaiErrorCode::NotConfigured, "Account login is required"};
        return MaiArkAssetServiceSettings{toUtf8(access.first), toUtf8(access.second)};
    };
    // 桌面端与手机端使用同一 C++ OSS 上传实现，每个模型写入自己的明确目录。
    const bool assetsConfigured = static_cast<bool>(assetSettings());
    const auto modelUploadMedia = [&](MaiOssUploadPurpose purpose) {
        return assetsConfigured ? makeMaiPrivateOssMediaUploader(assetSettings, {}, purpose)
                                : MaiCreativeMediaUploadProvider{};
    };
    const MaiCreativeMediaUploadProvider seedreamUploadMedia = modelUploadMedia(MaiOssUploadPurpose::SeedreamInput);
    const MaiCreativeMediaUploadProvider miniMaxUploadMedia = modelUploadMedia(MaiOssUploadPurpose::MiniMaxInput);
    const MaiCreativeMediaUploadProvider klingUploadMedia = modelUploadMedia(MaiOssUploadPurpose::KlingInput);
    const MaiCreativeMediaUploadProvider wanUploadMedia = modelUploadMedia(MaiOssUploadPurpose::WanInput);
    const MaiArkAssetProvider assetProvider =
        assetsConfigured ? makeMaiArkAssetServiceProvider(assetSettings) : MaiArkAssetProvider{};
    // 不提供给主模型；保留实例供后台轮询已提交的 Seedance 任务。
    tools->addInternal(makeMaiSeedanceVideoTool(arkKey, {}, assetProvider, seedanceVideoMetadata));
    if (assetsConfigured)
        tools->addInternal(makeMaiArkAssetTool(assetProvider));
    else
        tools->addInternal(makeMaiArkAssetTool());
    tools->addInternal(makeMaiSeedreamImageTool(arkKey, {}, seedreamUploadMedia));
    const auto glmKey = [provider = credentials.glmApiKeyProvider, key = toUtf8(credentials.glmApiKey)] {
        return provider ? toUtf8(provider()) : key;
    };
    // 付费图像与视频生成均暂停；保留内部实例恢复旧任务，普通工厂同样受执行闸门约束。
    tools->addInternal(makeMaiGlmImageTool(glmKey));
    const auto miniMaxKey = [provider = credentials.miniMaxApiKeyProvider, key = toUtf8(credentials.miniMaxApiKey)] {
        return provider ? toUtf8(provider()) : key;
    };
    tools->addInternal(makeMaiMiniMaxVideoTool(miniMaxKey, {}, miniMaxUploadMedia));
    tools->addInternal(makeMaiMiniMaxImageTool(miniMaxKey, {}, miniMaxUploadMedia));
    const auto wanCredentials = [provider = credentials.wanCredentialsProvider, key = toUtf8(credentials.wanApiKey),
                                 workspace = toUtf8(credentials.wanWorkspaceId)] {
        if (provider) {
            const auto current = provider();
            return MaiWanCredentials{toUtf8(current.first), toUtf8(current.second)};
        }
        return MaiWanCredentials{key, workspace};
    };
    // 因费用暂停万相视频的新任务；后台仍按原名字查询和回收已提交任务。
    tools->addInternal(makeMaiWanVideoTool(wanCredentials, {}, wanUploadMedia));
    tools->addInternal(makeMaiBailianKlingVideoTool(wanCredentials, {}, klingUploadMedia));
    tools->addInternal(makeMaiWanImageTool(wanCredentials, {}, wanUploadMedia));
    tools->addInternal(makeMaiBailianKlingImageTool(wanCredentials, {}, klingUploadMedia));
#if defined(MAICHAT_EMBEDDED_FFMPEG)
    tools->add(makeMaiViewImageTool(makeMaiFfmpegImagePreview(ffmpegEngine)));
    tools->add(makeMaiFfmpegTool(ffmpegEngine));
    tools->add(makeMaiFfprobeTool(ffmpegEngine));
    tools->add(makeMaiStretchLowerVideoTool(ffmpegEngine));
#endif
#if defined(MAICHAT_CV_VIDEO_ANALYSIS)
    tools->add(makeMaiCvSceneDetectTool(analyzeMaiCvVideo));
    tools->add(makeMaiCvMotionDetectTool(analyzeMaiCvVideo));
    tools->add(makeMaiCvImageQualityTool(analyzeMaiCvImage));
    tools->add(makeMaiCvImageCompareTool(analyzeMaiCvImage));
    tools->add(makeMaiCvFindContoursTool(analyzeMaiCvImage));
    tools->add(makeMaiCvDetectEdgesTool(analyzeMaiCvImage));
    tools->add(makeMaiCvTemplateMatchTool(analyzeMaiCvImage));
    tools->add(makeMaiCvRegisterTranslationTool(analyzeMaiCvImage));
    tools->add(makeMaiCvDetectLinesTool(analyzeMaiCvImage));
    tools->add(makeMaiCvDocumentCornersTool(analyzeMaiCvImage));
    tools->add(makeMaiCvThresholdMaskTool(analyzeMaiCvImage));
#if defined(MAICHAT_RVM_BUNDLED)
    const QDir applicationDirectory(QCoreApplication::applicationDirPath());
#if defined(Q_OS_WIN)
    const QString modelPath = applicationDirectory.filePath(QStringLiteral("MaiAgentModels/rvm_mobilenetv3_fp32.onnx"));
    const QString runtimePath = applicationDirectory.filePath(QStringLiteral("onnxruntime.dll"));
    const QString providerPath = applicationDirectory.filePath(QStringLiteral("onnxruntime_providers_shared.dll"));
    const bool assetsAvailable =
        QFileInfo::exists(modelPath) && QFileInfo::exists(runtimePath) && QFileInfo::exists(providerPath);
#else
    const QString modelPath =
        applicationDirectory.filePath(QStringLiteral("../Resources/MaiAgentModels/rvm_mobilenetv3_fp32.onnx"));
    const QString runtimePath =
        applicationDirectory.filePath(QStringLiteral("../Frameworks/libonnxruntime.1.26.0.dylib"));
    const bool assetsAvailable = QFileInfo::exists(modelPath) && QFileInfo::exists(runtimePath);
#endif
    if (assetsAvailable) {
        tools->add(makeMaiVideoMattingTool(maiMatteVideo, toUtf8(modelPath), toUtf8(runtimePath)));
    }
#endif
#endif
    // 密码只由本机私有表单交给普通加密 API，不成为工具输入或输出，也不另加审批。
    tools->add(makeMaiPdfTool(renderDesktopPdf, requestDesktopPdfPassword));
#if defined(MAICHAT_DESKTOP_VISION)
    registerDesktopVisionTools(*tools);
#elif defined(MAICHAT_DESKTOP_OCR)
    registerDesktopOcrTools(*tools);
#endif
    if (hostTools) hostTools(*tools);

    MaiAgent::Options options;
    // 技能目录由工作线程按会话工作目录及标准用户目录发现，构造 UI 时不扫描磁盘。
    options.skillsEnabled = true;
    options.skillOptions.includeBuiltinSkills = true;
    // 普通注入客户端保留完整工具合同；账号桌面运行时使用按需工具目录。
    options.toolDiscoveryEnabled = discoverModelTools;
    if (!defaultModel.isEmpty()) options.defaultModel = toUtf8(defaultModel);
    // 会话空值继承这个构造期常量，不再逐请求读取可变的 UI 全局设置。
    options.reasoningEffort =
        toUtf8(initialReasoningEffort(fromUtf8(options.defaultModel), credentials.reasoningEffort));
    // 0 = 无限等。桌面端有人盯着，超时自动拒绝等于替用户做决定。
    options.permissionTimeoutMs = 0;
    options.approvalPolicy = approvalPolicy;
    options.allowOutsideWorkingDirectory = true;
    // 与移动端共用可见正文进度约定，使工具执行前后的说明保持一致。
    options.baseInstructions = kDesktopSystemPrompt + maiAgentProgressInstructions();

    publicTools = tools.get();
    return std::make_unique<MaiAgent>(std::move(store), std::move(model), std::move(tools), options);
}

}  // namespace

AgentController::AgentController(std::unique_ptr<MaiModelClient> model, const QString& databasePath, QObject* parent)
    : AgentController(std::move(model), databasePath, ToolRegistrar(), parent) {}

AgentController::AgentController(std::unique_ptr<MaiModelClient> model, const QString& databasePath,
                                 ToolRegistrar hostTools, QObject* parent)
    : QObject(parent),
      runtime_(std::make_unique<Runtime>(
          initialModel(QString()), initialReasoningEffort(initialModel(QString()), ModelConfig{}.reasoningEffort))) {
    // 排队投递要求这个类型是注册过的。放在构造里而不是全局静态，是因为注册本身是幂等且线程安全的，
    // 而全局静态的初始化顺序不好讲。
    qRegisterMetaType<MaiEvent>("MaiEvent");

    runtime_->scheduleStore = openScheduleStore(databasePath);
    runtime_->modelClient = model.get();
    runtime_->ordinaryConfigured = model != nullptr;
    runtime_->agent = buildAgent(std::move(model), openStore(databasePath, runtime_->openError),
                                 runtime_->initialDefaultModel,
                                 MaiApprovalPolicy::OnRequest, hostTools, AgentController::ModelConfig{}, databasePath,
                                 runtime_->scheduleStore, runtime_->computer, runtime_->tools, false);

    // **显式 QueuedConnection，不用 Auto。**
    //
    // Auto 连接方式按“发射线程和接收方线程是不是同一个”在运行期决定：
    // 核心工作线程过来的走排队，
    // 而主线程自己调 submit()
    // 时同步发出的那几条（会话建好、消息建好）会走直连。两条路混着，
    // 事件到达界面的顺序就不再和发生顺序一致了——界面可能先收到某条增量，再收到"这条消息建好了"。
    //
    // 一律排队就都是先进先出，而且分类逻辑永远只在主线程上跑。
    connect(this, &AgentController::eventQueued, this, &AgentController::onEventQueued, Qt::QueuedConnection);

    // 订阅要放在最后：前面几步没做完就收到事件的话，onEventQueued
    // 会碰到半个对象。
    runtime_->token = runtime_->agent->eventBus().subscribe([this](const MaiEvent& event) { rawEvent(event); });
    startScheduledTasks();
}

AgentController::AgentController(const ModelConfig& model, const QString& databasePath, QObject* parent)
    : AgentController(model, databasePath, ToolRegistrar(), parent) {}

AgentController::AgentController(const ModelConfig& model, const QString& databasePath, ToolRegistrar hostTools,
                                 QObject* parent)
    : AgentController(model, databasePath, nullptr, std::move(hostTools), parent) {}

AgentController::AgentController(const ModelConfig& model, const QString& databasePath,
                                 std::unique_ptr<MaiSessionStore> preparedStore, ToolRegistrar hostTools,
                                 QObject* parent)
    : QObject(parent),
      runtime_(
          std::make_unique<Runtime>(initialModel(model.modelName),
                                    initialReasoningEffort(initialModel(model.modelName), model.reasoningEffort))) {
    qRegisterMetaType<MaiEvent>("MaiEvent");
    runtime_->scheduleStore = openScheduleStore(databasePath);

    // baseUrl 为空 = 空转。建会话、翻历史照常，发消息会以 NotConfigured 收场。
    std::unique_ptr<MaiModelClient> client;
    if (model.accountModelKeyProvider) {
        DesktopAccountModelClient::Config config;
        config.glmBaseUrl = model.glmBaseUrl;
        config.deepseekBaseUrl = model.deepseekBaseUrl;
        config.openrouterBaseUrl = model.openrouterBaseUrl;
        config.openaiBaseUrl = model.openaiBaseUrl;
        config.keyProvider = model.accountModelKeyProvider;
        config.acquireCredential = model.accountModelCredentialAcquirer;
        config.credentialAcquisitionAvailable = model.accountModelCredentialAcquisitionAvailable;
#if defined(MAICHAT_EMBEDDED_FFMPEG)
        MaiFfmpegEngine ffmpegEngine{mai_ffmpeg_execute,       mai_ffmpeg_set_cancel_check,
                                     mai_ffprobe_execute,      mai_ffprobe_set_cancel_check,
                                     mai_fftools_set_log_sink, mai_fftools_error_string,
                                     mai_fftools_set_text_sink};
        config.prepareImage = makeMaiFfmpegModelImagePreparer(ffmpegEngine);
#endif
        auto accountClient = std::make_unique<DesktopAccountModelClient>(std::move(config));
        runtime_->accountClient = accountClient.get();
        client = std::move(accountClient);
    } else if (!model.baseUrl.isEmpty()) {
        MaiModelConfig config;
        config.baseUrl = toUtf8(model.baseUrl);
        config.apiKey = toUtf8(model.apiKey);
        config.wire = model.wire;
#if defined(MAICHAT_EMBEDDED_FFMPEG)
        MaiFfmpegEngine ffmpegEngine{mai_ffmpeg_execute,       mai_ffmpeg_set_cancel_check,
                                     mai_ffprobe_execute,      mai_ffprobe_set_cancel_check,
                                     mai_fftools_set_log_sink, mai_fftools_error_string,
                                     mai_fftools_set_text_sink};
        config.prepareImage = makeMaiFfmpegModelImagePreparer(ffmpegEngine);
#endif
        client = makeMaiModelClient(config);
    }

    runtime_->modelClient = client.get();
    runtime_->ordinaryConfigured = client && model.wire != MaiWireApi::Local && model.wire != MaiWireApi::Mixed;
    runtime_->agent = buildAgent(std::move(client), preparedStore ? std::move(preparedStore)
                                                               : openStore(databasePath, runtime_->openError),
                                 runtime_->initialDefaultModel,
                                 model.approvalPolicy, hostTools, model, databasePath, runtime_->scheduleStore,
                                 runtime_->computer, runtime_->tools, true);

    connect(this, &AgentController::eventQueued, this, &AgentController::onEventQueued, Qt::QueuedConnection);
    runtime_->token = runtime_->agent->eventBus().subscribe([this](const MaiEvent& event) { rawEvent(event); });
    startScheduledTasks();
}

void AgentController::startScheduledTasks() {
    if (!runtime_->scheduleStore) return;
    runtime_->scheduleRunner = std::make_unique<MaiSessionScheduleRunner>(
        runtime_->scheduleStore,
        [this](const std::string& id) {
            MaiSession session;
            return runtime_->agent->getSession(id, session) && session.isRoot();
        },
        [this](const std::string& id) { return runtime_->agent->isBusy(id); },
        [this](const std::string& id, const std::string& instruction) -> MaiResult<std::string> {
            return runtime_->agent->submit(MaiSendPrompt{id, instruction});
        });
    runtime_->scheduleThread = std::thread([this] {
        runtime_->scheduleStore->markInterruptedUncertain();
        auto nextPoll = std::chrono::steady_clock::now();
        std::unique_lock<std::mutex> lock(runtime_->scheduleMutex);
        while (!runtime_->scheduleStopping) {
            if (!runtime_->scheduleWork.empty()) {
                auto work = std::move(runtime_->scheduleWork.front());
                runtime_->scheduleWork.pop_front();
                lock.unlock();
                work();
                lock.lock();
                continue;
            }
            if (std::chrono::steady_clock::now() >= nextPoll) {
                lock.unlock();
                runtime_->scheduleRunner->poll(MaiTime::getCurrentTime());
                nextPoll = std::chrono::steady_clock::now() + std::chrono::seconds(1);
                lock.lock();
                continue;
            }
            runtime_->scheduleWake.wait_until(
                lock, nextPoll, [this] { return runtime_->scheduleStopping || !runtime_->scheduleWork.empty(); });
        }
    });
}

void AgentController::manageSessionTasks(const QString& sessionId, const QJsonObject& request, QObject* context,
                                         SessionTaskCompletion completion) {
    if (!context || !completion) return;
    const QPointer<QObject> recipient(context);
    const bool createsTask = request.value(QStringLiteral("action")).toString() == QStringLiteral("session_task_create");
    const auto deliver = [this, sessionId, createsTask, recipient, completion = std::move(completion)](QJsonObject result) {
        // Posting targets this Controller, which owns and joins the worker.
        // Context validity is inspected only back on the GUI thread.
        QMetaObject::invokeMethod(
            this,
            [this, sessionId, createsTask, recipient, completion, result = std::move(result)] {
                if (createsTask && result.value(QStringLiteral("ok")).toBool()) emit sessionTaskCreated(sessionId);
                if (recipient) completion(result);
            },
            Qt::QueuedConnection);
    };
    const std::string id = toUtf8(sessionId);
    const auto requestValue = request.value("requestId");
    const std::string requestId = requestValue.isString() ? toUtf8(requestValue.toString()) : std::string{};
    const QString boundSession = maiIsSessionTaskManagementIdentity(id) ? sessionId : QString();
    const QString boundRequest = maiIsSessionTaskManagementIdentity(requestId) ? requestValue.toString() : QString();
    const auto reject = [deliver, boundSession, boundRequest](const QString& code, const QString& error) {
        deliver({{"ok", false},
                 {"requestId", boundRequest},
                 {"session_id", boundSession},
                 {"errorCode", code},
                 {"error", error}});
    };
    if (boundSession.isEmpty() || boundRequest.isEmpty() || !request.value("action").isString() ||
        !maiIsSessionTaskManagementOperation(toUtf8(request.value("action").toString()))) {
        reject(QStringLiteral("invalid_input"),
               QStringLiteral("A valid Session, request ID and task action are required."));
        return;
    }
    const std::string json = QJsonDocument(request).toJson(QJsonDocument::Compact).toStdString();
    if (json.size() >= 64 * 1024) {
        reject(QStringLiteral("invalid_input"), QStringLiteral("Task request exceeds the byte budget."));
        return;
    }
    if (!runtime_->scheduleStore) {
        reject(QStringLiteral("not_configured"), QStringLiteral("Scheduled tasks are unavailable on this device."));
        return;
    }
    const auto store = runtime_->scheduleStore;
    runtime_->enqueueSchedule([this, store, id, json, reject, deliver] {
        MaiSession session;
        if (!runtime_->agent->getSession(id, session) || !session.isRoot()) {
            reject(QStringLiteral("not_found"), QStringLiteral("Task Session was not found."));
            return;
        }
        const auto response = maiManageSessionTasks(store, id, json, MaiTime::getCurrentTime());
        // Deletion may race the persistence operation. Cancel its scheduled rows
        // before the next poll, and never publish a successful orphan creation.
        if (!runtime_->agent->getSession(id, session) || !session.isRoot()) {
            store->cancelSession(id);
            reject(QStringLiteral("not_found"), QStringLiteral("Task Session was deleted during this operation."));
            return;
        }
        deliver(QJsonDocument::fromJson(QByteArray::fromStdString(response)).object());
    });
}

AgentController::~AgentController() {
    // 顺序很讲究，别调。
    //
    // 退订只是第一道：MaiEventBus
    // 明说了"退订返回之后，处理函数仍可能正在别的线程上执行"。
    // 真正让它安全的是下面那句 reset——MaiAgent
    // 的析构会叫停所有在跑的轮次**并等它们退出**， 返回之后就再没有线程能进到
    // rawEvent 里了。
    //
    // 反过来写（先 reset 再退订）也能跑，
    // 但析构过程中发出的最后几条事件会打到一个正在销毁的 QObject 上。
    {
        std::lock_guard<std::mutex> lock(runtime_->readMutex);
        runtime_->readStopping = true;
        // Read callbacks may be discarded, but a clear already accepted from
        // the UI is a mutation of this backend and must survive UI teardown.
        for (auto it = runtime_->readWork.begin(); it != runtime_->readWork.end();) {
            if (!it->acceptedMutation)
                it = runtime_->readWork.erase(it);
            else
                ++it;
        }
        runtime_->backgroundPreparationWork.clear();
    }
    runtime_->readWake.notify_all();
    if (runtime_->readThread.joinable()) runtime_->readThread.join();
    {
        std::lock_guard<std::mutex> lock(runtime_->scheduleMutex);
        runtime_->scheduleStopping = true;
        runtime_->scheduleWork.clear();
    }
    runtime_->scheduleWake.notify_all();
    // Runner callbacks borrow the Agent. Join before destroying it, and before
    // QObject destruction can remove queued management result deliveries.
    if (runtime_->scheduleThread.joinable()) runtime_->scheduleThread.join();
    runtime_->agent->eventBus().unsubscribe(runtime_->token);
    runtime_->tools = nullptr;
    runtime_->agent.reset();
}

QString AgentController::openError() const {
    return runtime_->openError;
}

QString AgentController::lastError() const {
    return runtime_->errorSnapshot();
}

MaiAgent& AgentController::agent() {
    return *runtime_->agent;
}

void AgentController::readOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                                   std::function<void()> completion,
                                   ReadCancellation cancellation) {
    enqueueAgentWork(context, std::move(work), std::move(completion), std::move(cancellation),
                     false);
}

void AgentController::prepareOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                                      std::function<void()> completion,
                                      ReadCancellation cancellation) {
    enqueueAgentWork(context, std::move(work), std::move(completion), std::move(cancellation),
                     false, true);
}

void AgentController::mutateOnWorker(QObject* context, std::function<void(MaiAgent&)> work,
                                     std::function<void()> completion) {
    enqueueAgentWork(context, std::move(work), std::move(completion), {}, true);
}

void AgentController::enqueueAgentWork(QObject* context, std::function<void(MaiAgent&)> work,
                                       std::function<void()> completion,
                                       ReadCancellation cancellation, bool acceptedMutation,
                                       bool backgroundPreparation) {
    if (!context || !work) return;
    const QPointer<QObject> recipient(context);
    std::lock_guard<std::mutex> lock(runtime_->readMutex);
    if (runtime_->readStopping) return;
    if (!runtime_->readThread.joinable()) {
        runtime_->readThread = std::thread([this] {
            QThread::currentThread()->setObjectName(QStringLiteral("MaiChatConversationRead"));
            std::unique_lock<std::mutex> lock(runtime_->readMutex);
            for (;;) {
                runtime_->readWake.wait(
                    lock, [this] { return runtime_->readStopping || !runtime_->readWork.empty() ||
                                           !runtime_->backgroundPreparationWork.empty(); });
                if (runtime_->readStopping && runtime_->readWork.empty() &&
                    runtime_->backgroundPreparationWork.empty()) return;
                auto& queue = runtime_->readWork.empty() ? runtime_->backgroundPreparationWork
                                                         : runtime_->readWork;
                auto job = std::move(queue.front());
                queue.pop_front();
                lock.unlock();
                job.execute();
                lock.lock();
            }
        });
    }
    auto& queue = backgroundPreparation ? runtime_->backgroundPreparationWork
                                        : runtime_->readWork;
    queue.push_back(
        {[this, recipient, cancellation, work = std::move(work),
          completion = std::move(completion)] {
             if (cancellation && cancellation->load()) return;
             synchronizeStorageLineage(*runtime_->agent);
             work(*runtime_->agent);
             synchronizeStorageLineage(*runtime_->agent);
             if (cancellation && cancellation->load()) return;
             QMetaObject::invokeMethod(
                 this,
                 [recipient, cancellation, completion] {
                     if (recipient && (!cancellation || !cancellation->load()) && completion)
                         completion();
                 },
                 Qt::QueuedConnection);
         },
         acceptedMutation});
    runtime_->readWake.notify_one();
}

quint64 AgentController::storageEventRevision(const QString& sessionId) const {
    std::lock_guard<std::mutex> lock(runtime_->storageRevisionMutex);
    return runtime_->storageRevisions.value(sessionId);
}

void AgentController::observeSessionParent(const MaiSession& session) {
    const QString id = fromUtf8(session.id);
    const QString parent = fromUtf8(session.parentId);
    std::lock_guard<std::mutex> lock(runtime_->storageRevisionMutex);
    const auto previous = runtime_->storageParents.constFind(id);
    if (previous != runtime_->storageParents.cend() && previous.value() == parent) return;
    runtime_->storageParents.insert(id, parent);
    // A canonical child event may precede discovery of its parent. Propagate
    // that known change when lineage arrives; initial read-only discovery does
    // not manufacture a change or force every cold page to read twice.
    if (runtime_->storageRevisions.value(id) == 0) return;
    QString owner = parent;
    QSet<QString> visited;
    for (int depth = 0; depth < 64 && !owner.isEmpty() && !visited.contains(owner); ++depth) {
        visited.insert(owner);
        ++runtime_->storageRevisions[owner];
        owner = runtime_->storageParents.value(owner);
    }
}

void AgentController::refreshStorageLineage(MaiAgent& agent, const std::string& sessionId) {
    std::string owner = sessionId;
    QSet<QString> visited;
    for (int depth = 0; depth < 64 && !owner.empty() && !visited.contains(fromUtf8(owner));
         ++depth) {
        visited.insert(fromUtf8(owner));
        MaiSession session;
        if (!agent.getSession(owner, session)) return;
        observeSessionParent(session);
        owner = session.parentId;
    }
}

void AgentController::synchronizeStorageLineage(MaiAgent& agent) {
    QSet<QString> pending;
    {
        std::lock_guard<std::mutex> lock(runtime_->storageRevisionMutex);
        pending.swap(runtime_->pendingStorageLineage);
    }
    // Structural callbacks cannot query Core inline. Resolve their metadata
    // here before accepting a read result or executing an accepted clear, so a
    // newly created child contributes to its actual parent's revision as well.
    for (const auto& owner : pending) refreshStorageLineage(agent, toUtf8(owner));
}

QString AgentController::sessionDisplayTitle(const MaiSession& session) {
    const auto id = fromUtf8(session.id);
    if (!maiNeedsIMHistoryTitleProjection(session)) {
        runtime_->titleDisplays.remove(id);
        return fromUtf8(session.title);
    }
    const auto cached = runtime_->titleDisplays.constFind(id);
    if (cached != runtime_->titleDisplays.constEnd() && cached->storedTitle == session.title)
        return fromUtf8(cached->text);
    if (!runtime_->titleReads.contains(id) && runtime_->titleReads.size() < 4) {
        runtime_->titleReads.insert(id, Runtime::TitleRead{session});
        QTimer::singleShot(0, this, [this, id] { advanceSessionDisplayTitle(id); });
    }
    return {};
}

void AgentController::advanceSessionDisplayTitle(const QString& id) {
    auto found = runtime_->titleReads.find(id);
    if (found == runtime_->titleReads.end()) return;
    struct TitlePage {
        std::vector<MaiMessage> messages;
        MaiSession session;
        bool exists = false;
    };
    const auto selected = found->snapshot.id;
    const auto before = found->before;
    auto result = std::make_shared<TitlePage>();
    readOnWorker(
        this,
        [selected, before, result](MaiAgent& agent) {
            result->messages = agent.listMessagesPage(selected, before, 16);
            result->exists = agent.getSession(selected, result->session);
        },
        [this, id, before, result] {
            auto found = runtime_->titleReads.find(id);
            if (found == runtime_->titleReads.end() || found->before != before) return;
            const auto& page = result->messages;
            const auto firstUser = std::find_if(
                page.rbegin(), page.rend(),
                [](const MaiMessage& message) { return message.role == MaiRole::User; });
            if (firstUser != page.rend()) found->firstUser = *firstUser;
            const auto firstLive =
                std::find_if(page.rbegin(), page.rend(), [](const MaiMessage& message) {
                    return message.role == MaiRole::User && !message.contextImportOrigin;
                });
            if (firstLive != page.rend()) found->firstLiveUser = *firstLive;
            if (page.size() == 16) {
                found->before = page.back().id;
                QTimer::singleShot(0, this, [this, id] { advanceSessionDisplayTitle(id); });
                return;
            }
            const auto read = std::move(found.value());
            runtime_->titleReads.erase(found);
            const auto& current = result->session;
            if (!result->exists || current.titleEdited || current.title != read.snapshot.title)
                return;
            if (read.restartIfEmpty && !read.firstLiveUser) {
                sessionDisplayTitle(current);
                return;
            }
            std::vector<MaiMessage> candidates;
            if (read.firstUser) candidates.push_back(*read.firstUser);
            if (read.firstLiveUser &&
                (!read.firstUser || read.firstLiveUser->id != read.firstUser->id))
                candidates.push_back(*read.firstLiveUser);
            const auto title = maiProjectIMHistoryTitleForDisplay(current, candidates);
            runtime_->titleDisplays.insert(id, {current.title, title});
            emit sessionStructureChanged();
        });
}

// ---- 变更 ----

QString AgentController::createSession(const QString& directory, const QString& title) {
    // 显式保存创建时默认，随后切换其他会话或未来默认均不改变它。
    MaiResult<std::string> created = runtime_->agent->submit(
        MaiCreateSession{toUtf8(directory), toUtf8(title), toUtf8(runtime_->newSessionDefaultModel),
                         toUtf8(runtime_->initialDefaultReasoningEffort)});
    if (!created) {
        runtime_->setError(fromUtf8(created.error().message()));
        return QString();
    }
    return fromUtf8(created.value());
}

bool AgentController::setSessionDirectory(const QString& sessionId, const QString& directory) {
    const QFileInfo selected(directory);
    const QString canonical = selected.canonicalFilePath();
    if (sessionId.isEmpty() || !selected.isDir() || canonical.isEmpty()) {
        runtime_->setError(QStringLiteral("工作目录不存在或不可访问。"));
        return false;
    }
    MaiSession session;
    if (!runtime_->agent->getSession(toUtf8(sessionId), session)) {
        runtime_->setError(QStringLiteral("当前会话不存在。"));
        return false;
    }
    if (QDir(fromUtf8(session.directory)).canonicalPath() == canonical) return true;
    if (runtime_->agent->isBusy(toUtf8(sessionId))) {
        runtime_->setError(QStringLiteral("任务进行中，请结束后再切换工作目录。"));
        return false;
    }
    MaiResult<std::string> updated =
        runtime_->agent->submit(MaiUpdateSession{toUtf8(sessionId), "", "", "", toUtf8(canonical)});
    if (!updated) {
        runtime_->setError(fromUtf8(updated.error().message()));
        return false;
    }
    return true;
}

bool AgentController::sendPrompt(const QString& sessionId, const QString& text) {
    return sendPrompt(sessionId, text, {});
}

bool AgentController::sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths) {
    return sendPrompt(sessionId, text, imagePaths, QString());
}

bool AgentController::sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                                 const QString& quotedMessageId) {
    return sendPrompt(sessionId, text, imagePaths, {}, quotedMessageId);
}

bool AgentController::sendPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                                 const QStringList& videoPaths, const QString& quotedMessageId) {
    return submitPrompt(sessionId, text, imagePaths, videoPaths, quotedMessageId, {}, {});
}

bool AgentController::steerPrompt(const QString& sessionId, const QString& turnId, const QString& requestId,
                                  const QString& text, const QStringList& imagePaths, const QStringList& videoPaths,
                                  const QString& quotedMessageId) {
    if (turnId.isEmpty() || requestId.isEmpty()) {
        runtime_->setError(QStringLiteral("补充消息需要绑定原任务与请求编号，内容已保留。"));
        return false;
    }
    return submitPrompt(sessionId, text, imagePaths, videoPaths, quotedMessageId, turnId, requestId);
}

bool AgentController::submitPrompt(const QString& sessionId, const QString& text, const QStringList& imagePaths,
                                   const QStringList& videoPaths, const QString& quotedMessageId, const QString& turnId,
                                   const QString& requestId) {
    if (imagePaths.size() + videoPaths.size() > 10) {
        runtime_->setError(QStringLiteral("每条消息最多添加 10 项图片或视频。"));
        return false;
    }
    std::vector<MaiModelImage> images;
    images.reserve(static_cast<std::size_t>(imagePaths.size()));
    QMimeDatabase mimeDatabase;
    for (const QString& path : imagePaths) {
        const QString mimeType = mimeDatabase.mimeTypeForFile(path).name().toLower();
        if (mimeType != QStringLiteral("image/jpeg") && mimeType != QStringLiteral("image/png") &&
            mimeType != QStringLiteral("image/webp") && mimeType != QStringLiteral("image/gif")) {
            runtime_->setError(QStringLiteral("暂不支持这种图片格式：%1").arg(mimeType));
            return false;
        }
        images.push_back({toUtf8(path), toUtf8(mimeType)});
    }
    std::vector<MaiVideoPart> videos;
    videos.reserve(static_cast<std::size_t>(videoPaths.size()));
    for (const QString& path : videoPaths) {
        const QFileInfo file(path);
        if (!file.isFile()) {
            runtime_->setError(QStringLiteral("视频文件不存在：%1").arg(file.fileName()));
            return false;
        }
        QString mimeType = mimeDatabase.mimeTypeForFile(path).name().toLower();
        const QString suffix = file.suffix().toLower();
        if (suffix == QStringLiteral("mp4"))
            mimeType = QStringLiteral("video/mp4");
        else if (suffix == QStringLiteral("mov"))
            mimeType = QStringLiteral("video/quicktime");
        else if (suffix == QStringLiteral("webm"))
            mimeType = QStringLiteral("video/webm");
        if (!mimeType.startsWith(QStringLiteral("video/"))) {
            runtime_->setError(QStringLiteral("暂不支持这种视频格式：%1").arg(mimeType));
            return false;
        }
        videos.push_back({toUtf8(file.absoluteFilePath()), toUtf8(mimeType)});
    }
    // 普通发送与补充均由 Core 读取该会话配置，绝不把其他页面的选择写进目标会话。
    MaiResult<std::string> sent =
        turnId.isEmpty()
            ? runtime_->agent->submit(MaiSendPrompt{toUtf8(sessionId), toUtf8(text), std::move(images),
                                                    std::move(videos), toUtf8(quotedMessageId)})
            : runtime_->agent->submit(MaiSteerPrompt{toUtf8(sessionId), toUtf8(turnId), toUtf8(requestId), toUtf8(text),
                                                     std::move(images), std::move(videos), toUtf8(quotedMessageId)});
    if (!sent) {
        runtime_->setError(fromUtf8(sent.error().message()));
        return false;
    }
    return true;
}

bool AgentController::sessionModelConfiguration(const QString& sessionId, SessionModelConfiguration& out) const {
    out = {};
    MaiSession session;
    if (!runtime_->agent->getSession(toUtf8(sessionId), session)) return false;
    return sessionModelConfiguration(session, out);
}

bool AgentController::sessionModelConfiguration(const MaiSession& session,
                                                SessionModelConfiguration& out) const {
    out = {};
    SessionModelConfiguration resolved;
    resolved.model = session.model.empty() ? runtime_->initialDefaultModel : fromUtf8(session.model);
    resolved.reasoningEffort =
        session.reasoningEffort.empty() ? runtime_->initialDefaultReasoningEffort : fromUtf8(session.reasoningEffort);
    resolved.reasoningEffort =
        fromUtf8(maiNormalizeReasoningEffortForModel(toUtf8(resolved.model), toUtf8(resolved.reasoningEffort)));
    // 旧会话仍需刷新面板，避免沿用上一页的型号或凭据状态。此处仅投影历史元数据。
    if (maiIsRetiredCloudModel(toUtf8(resolved.model))) {
        out = std::move(resolved);
        return true;
    }
    if (runtime_->modelClient) {
        const auto wire = runtime_->modelClient->wireApiForModel(toUtf8(resolved.model));
        if (!wire || *wire == MaiWireApi::Mixed) return false;
        resolved.wire = *wire;
        resolved.configured = runtime_->accountClient
                                  ? runtime_->accountClient->isConfiguredForModel(toUtf8(resolved.model))
                                  : runtime_->ordinaryConfigured;
        resolved.credentialAcquisitionAvailable = runtime_->accountClient &&
            runtime_->accountClient->canAcquireCredentialForModel(toUtf8(resolved.model));
    } else {
        // 未配置客户端仍允许显示会话选项；云型号协议由共享目录给出。
        const auto info = maiCloudModelInfo(toUtf8(resolved.model));
        if (!info) return false;
        resolved.wire = info->wire;
    }
    out = std::move(resolved);
    return true;
}

bool AgentController::setSessionModelConfiguration(const QString& sessionId, const QString& model,
                                                   std::optional<QString> reasoningEffort) {
    const QString selected = model.trimmed();
    if (sessionId.isEmpty() || selected.isEmpty()) {
        runtime_->setError(QStringLiteral("模型名称不能为空。"));
        return false;
    }
    if (!runtime_->supportsModel(selected)) {
        runtime_->setError(QStringLiteral("当前客户端不支持此模型。"));
        return false;
    }
    if (reasoningEffort && !maiIsValidReasoningEffortForModel(toUtf8(selected), toUtf8(*reasoningEffort))) {
        runtime_->setError(QStringLiteral("所选模型不支持此思考强度。"));
        return false;
    }
    MaiSession session;
    if (!runtime_->agent->getSession(toUtf8(sessionId), session)) {
        runtime_->setError(QStringLiteral("当前会话不存在。"));
        return false;
    }
    const QString currentModel = session.model.empty() ? runtime_->initialDefaultModel : fromUtf8(session.model);
    const QString inheritedEffort =
        session.reasoningEffort.empty() ? runtime_->initialDefaultReasoningEffort : fromUtf8(session.reasoningEffort);
    const QString currentEffort =
        fromUtf8(maiNormalizeReasoningEffortForModel(toUtf8(currentModel), toUtf8(inheritedEffort)));
    QString requestedEffort = currentEffort;
    if (reasoningEffort)
        requestedEffort = reasoningEffort->isEmpty() ? runtime_->initialDefaultReasoningEffort : *reasoningEffort;
    requestedEffort = fromUtf8(maiNormalizeReasoningEffortForModel(toUtf8(selected), toUtf8(requestedEffort)));
    if (runtime_->agent->isBusy(toUtf8(sessionId))) {
        if (selected != currentModel || requestedEffort != currentEffort) {
            runtime_->setError(QStringLiteral("任务进行中，请结束后再切换模型或思考强度。"));
            return false;
        }
        // 有效值未变化时不把 legacy 空值物化，避免向活动轮次提交任何 mutation。
        runtime_->setError({});
        return true;
    }
    const std::optional<std::string> storedEffort =
        reasoningEffort ? std::make_optional(toUtf8(*reasoningEffort)) : std::nullopt;
    if (toUtf8(selected) == session.model && (!storedEffort || *storedEffort == session.reasoningEffort)) {
        runtime_->setError({});
        return true;
    }
    // 仅明确装配的普通客户端允许 custom/local 型号；空转实例不能把选择保存成已配置。
    // 账号侧只读所选供应商的缓存，不取另一个 Key，也不在这里发凭据或模型请求。
    if (!runtime_->modelClient ||
        (runtime_->accountClient && !runtime_->accountClient->isConfiguredForModel(toUtf8(selected)))) {
        runtime_->setError(QStringLiteral("所选模型尚未配置可用凭据或客户端，当前会话配置未修改。"));
        return false;
    }
    MaiResult<std::string> updated =
        runtime_->agent->submit(MaiUpdateSession{toUtf8(sessionId), "", toUtf8(selected), "", "", storedEffort});
    if (!updated) {
        runtime_->setError(fromUtf8(updated.error().message()));
        return false;
    }
    runtime_->contextStatuses.remove(sessionId);
    runtime_->contextStatusTurns.remove(sessionId);
    emit contextStatusChanged(sessionId);
    runtime_->setError({});
    return true;
}

bool AgentController::setModel(const QString& sessionId, const QString& model) {
    return setSessionModelConfiguration(sessionId, model);
}

bool AgentController::setDefaultModel(const QString& model) {
    const QString selected = model.trimmed();
    if (selected.isEmpty()) {
        runtime_->setError(QStringLiteral("模型名称不能为空。"));
        return false;
    }
    if (!runtime_->supportsModel(selected)) {
        runtime_->setError(QStringLiteral("当前客户端不支持此模型。"));
        return false;
    }
    runtime_->newSessionDefaultModel = selected;
    runtime_->setError({});
    return true;
}

bool AgentController::interrupt(const QString& sessionId) {
    return interrupt(sessionId, {});
}

bool AgentController::interrupt(const QString& sessionId, const QString& expectedTurn) {
    // Even the legacy session-only API targets the turn observed at entry. A
    // later replacement must not be canceled or lose IM ownership by this Stop.
    const std::string turn =
        expectedTurn.isEmpty() ? runtime_->agent->activeTurnId(toUtf8(sessionId)) : toUtf8(expectedTurn);
    if (turn.empty()) {
        runtime_->setError(QStringLiteral("当前会话没有正在执行的任务。"));
        return false;
    }
    MaiResult<std::string> stopped = runtime_->agent->interruptTurn(toUtf8(sessionId), turn);
    if (!stopped) {
        runtime_->setError(fromUtf8(stopped.error().message()));
        return false;
    }
    emit turnInterrupted(sessionId, fromUtf8(turn));
    QMetaObject::invokeMethod(
        this,
        [this, sessionId, turn] { clearModelRetryProgress(sessionId, fromUtf8(turn), "stopped"); },
        Qt::QueuedConnection);
    runtime_->computer->releaseInput(toUtf8(sessionId), turn);
    runtime_->enqueueSchedule(
        [this, id = toUtf8(sessionId)] { runtime_->scheduleRunner->finish(id, "Interrupted by user"); });
    return true;
}

bool AgentController::setApprovalPolicy(MaiApprovalPolicy policy) {
    if (!runtime_->agent->setApprovalPolicy(policy)) {
        runtime_->setError(QStringLiteral("请先停止正在执行的任务，再切换批准方式。"));
        return false;
    }
    return true;
}

MaiApprovalPolicy AgentController::approvalPolicy() const {
    return runtime_->agent->approvalPolicy();
}

std::vector<MaiToolSpec> AgentController::availableToolSpecs(const QString& model) const {
    return runtime_->tools ? runtime_->tools->specs(toUtf8(model)) : std::vector<MaiToolSpec>{};
}

bool AgentController::approvePermission(const QString& permissionId, bool approveForSession) {
    const MaiPermissionDecision decision =
        approveForSession ? MaiPermissionDecision::ApprovedForSession : MaiPermissionDecision::Approved;
    MaiResult<std::string> replied = runtime_->agent->submit(MaiReplyPermission{toUtf8(permissionId), decision});
    if (!replied) {
        runtime_->setError(fromUtf8(replied.error().message()));
        return false;
    }
    return true;
}

bool AgentController::denyPermission(const QString& permissionId) {
    MaiResult<std::string> replied =
        runtime_->agent->submit(MaiReplyPermission{toUtf8(permissionId), MaiPermissionDecision::Denied});
    if (!replied) {
        runtime_->setError(fromUtf8(replied.error().message()));
        return false;
    }
    return true;
}

bool AgentController::answerQuestion(const QString& questionId, const QString& answer) {
    MaiResult<std::string> replied = runtime_->agent->submit(MaiReplyQuestion{toUtf8(questionId), toUtf8(answer)});
    if (!replied) {
        runtime_->setError(fromUtf8(replied.error().message()));
        return false;
    }
    return true;
}

std::vector<MaiQuestionRequest> AgentController::pendingQuestions() const {
    return runtime_->agent->listPendingQuestions();
}

std::vector<MaiSubAgentInfo> AgentController::subAgents(const QString& parentSessionId) const {
    return runtime_->agent->listSubAgents(toUtf8(parentSessionId));
}

bool AgentController::isChildOf(const QString& sessionId, const QString& parentSessionId) const {
    if (sessionId.isEmpty() || parentSessionId.isEmpty()) return false;
    MaiSession session;
    if (!runtime_->agent->getSession(toUtf8(sessionId), session)) return false;
    return fromUtf8(session.parentId) == parentSessionId;
}

QString AgentController::livePartText(const QString& sessionId, const QString& partId) const {
    const auto session = runtime_->livePartTextBySession.constFind(sessionId);
    if (session == runtime_->livePartTextBySession.constEnd()) return {};
    return session.value().value(partId);
}

// ---- 事件 ----

struct AgentController::EventRead {
    bool found = false;
    MaiMessage message;
    std::optional<MaiTurnOutcome> outcome;
};

void AgentController::rawEvent(const MaiEvent& event) {
    // Core callbacks only advance metadata invalidation and enqueue GUI delivery.
    // Known ancestor tags are in memory; never query storage or touch widgets.
    bool invalidates = false;
    switch (event.type) {
        case MaiEventType::SessionCreated:
        case MaiEventType::SessionStatus:
        case MaiEventType::MessageUpdated:
        case MaiEventType::MessagePartUpdated:
        case MaiEventType::MessageRemoved:
        case MaiEventType::MessagePartRemoved:
        case MaiEventType::SessionUpdated:
        case MaiEventType::SessionDeleted:
        case MaiEventType::ContextImported:
        case MaiEventType::TurnOutcomeUpdated:
        case MaiEventType::PermissionAsked:
        case MaiEventType::PermissionReplied:
        case MaiEventType::QuestionAsked:
        case MaiEventType::QuestionAnswered: invalidates = true; break;
        default: break;
    }
    if (invalidates && !event.sessionId.empty()) {
        std::lock_guard<std::mutex> lock(runtime_->storageRevisionMutex);
        QString owner = fromUtf8(event.sessionId);
        if (event.type == MaiEventType::SessionCreated ||
            event.type == MaiEventType::SessionUpdated ||
            event.type == MaiEventType::SessionDeleted)
            runtime_->pendingStorageLineage.insert(owner);
        QSet<QString> visited;
        for (int depth = 0; depth < 64 && !owner.isEmpty() && !visited.contains(owner); ++depth) {
            visited.insert(owner);
            ++runtime_->storageRevisions[owner];
            owner = runtime_->storageParents.value(owner);
        }
    }
    emit eventQueued(event);
}

void AgentController::onEventQueued(const MaiEvent& event) {
    auto read = std::make_shared<EventRead>();
    readOnWorker(
        this,
        [event, read](MaiAgent& agent) {
            if (event.type == MaiEventType::MessageUpdated ||
                event.type == MaiEventType::MessagePartUpdated)
                read->found = agent.getMessage(event.sessionId, event.messageId, read->message);
            if ((event.type == MaiEventType::TurnOutcomeUpdated ||
                 event.type == MaiEventType::ContextStatusUpdated) &&
                agent.activeTurnId(event.sessionId).empty()) {
                const auto outcome = agent.getTurnOutcome(event.sessionId);
                if (outcome) read->outcome = outcome.value();
            }
        },
        [this, event, read] { deliverEvent(event, read); });
}

void AgentController::deliverEvent(const MaiEvent& event, const std::shared_ptr<EventRead>& read) {
    // Ordered worker reads preserve part classification before its following
    // deltas. GUI delivery never waits for the history/backend mutex.
    const QString sessionId = fromUtf8(event.sessionId);
    const QString messageId = fromUtf8(event.messageId);
    const QString partId = fromUtf8(event.partId);
    // 即使最终状态因存储/交付失败没有到达，已结束的轮次也不能让标签永远停在整理中。
    // 这里只修正 GUI 已观察到的进度，不伪造 Core 的持久成功或覆盖已有 Ready 快照。
    const auto closeContextPresentation = [this, &sessionId, &event](MaiContextPhase phase) {
        if (event.turnId.empty()) return; // 无轮次身份的会话通知不能关闭另一轮的已知进度。
        auto current = runtime_->contextStatuses.find(sessionId);
        if (current == runtime_->contextStatuses.end() || !current.value()) return;
        auto& state = *current.value();
        if (state.phase != MaiContextPhase::Preparing && state.phase != MaiContextPhase::Summarizing) return;
        state.phase = phase;
        state.error = {phase == MaiContextPhase::Interrupted ? MaiErrorCode::Canceled : MaiErrorCode::Internal,
                       "Context preparation stopped without a final status update."};
        emit contextStatusChanged(sessionId);
    };
    if (event.type == MaiEventType::SessionCreated || event.type == MaiEventType::SessionDeleted) {
        if (event.type == MaiEventType::SessionDeleted) {
            clearModelRetryProgress(sessionId, {}, "deleted");
            runtime_->contextStatuses.remove(sessionId);
            runtime_->contextStatusTurns.remove(sessionId);
        }
        if (event.type == MaiEventType::SessionDeleted)
            runtime_->enqueueSchedule([this, id = event.sessionId] { runtime_->scheduleStore->cancelSession(id); });
        emit sessionStructureChanged();
        return;
    }

    switch (event.type) {
        case MaiEventType::ModelRequestRetrying: {
            if (!event.modelRetry || event.turnId.empty() ||
                runtime_->agent->activeTurnId(event.sessionId) != event.turnId ||
                !runtime_->agent->isBusy(event.sessionId))
                return;
            const auto status = *event.modelRetry;
            if (status.attempt < 1 || status.delayMs < 0 ||
                (status.waitingForConnection ? status.limit != 0
                                             : status.limit < 1 || status.attempt > status.limit))
                return;
            const QString turn = fromUtf8(event.turnId);
            const auto previous = runtime_->modelRetries.constFind(sessionId);
            const bool changed =
                previous == runtime_->modelRetries.cend() || previous->turnId != turn ||
                previous->status.attempt != status.attempt ||
                previous->status.limit != status.limit ||
                previous->status.delayMs != status.delayMs ||
                previous->status.waitingForConnection != status.waitingForConnection;
            runtime_->modelRetries.insert(sessionId, {turn, status});
            if (changed) {
                const auto ownerTag =
                    QCryptographicHash::hash(sessionId.toUtf8(), QCryptographicHash::Sha256)
                        .toHex()
                        .left(12);
                const auto turnTag =
                    QCryptographicHash::hash(turn.toUtf8(), QCryptographicHash::Sha256)
                        .toHex()
                        .left(12);
                qInfo(
                    "model_retry owner_tag=%s turn_tag=%s attempt=%d limit=%d delay_ms=%lld "
                    "waiting=%d",
                    ownerTag.constData(), turnTag.constData(), status.attempt, status.limit,
                    static_cast<qlonglong>(status.delayMs), status.waitingForConnection ? 1 : 0);
            }
            emit modelRequestRetrying(sessionId, turn, status.attempt, status.limit,
                                      static_cast<qint64>(status.delayMs),
                                      status.waitingForConnection);
            return;
        }
        case MaiEventType::TurnPhaseChanged:
            if (event.detail == "executing_tools" && !event.turnId.empty())
                clearModelRetryProgress(sessionId, fromUtf8(event.turnId), "response-complete");
            return;
        case MaiEventType::TurnOutcomeUpdated:
        case MaiEventType::ContextStatusUpdated: {
            if (!event.contextStatus && event.type == MaiEventType::ContextStatusUpdated) return;
            const auto active = runtime_->agent->activeTurnId(event.sessionId);
            if (!active.empty() && active != event.turnId) return;
            if (active.empty()) {
                if (!read->outcome || read->outcome->turnId != event.turnId) return;
            }
            runtime_->contextStatuses[sessionId] = event.contextStatus;
            runtime_->contextStatusTurns[sessionId] = fromUtf8(event.turnId);
            emit contextStatusChanged(sessionId);
            return;
        }
        case MaiEventType::SessionStatus:
            if (event.detail == "running" && !event.turnId.empty() &&
                runtime_->agent->activeTurnId(event.sessionId) == event.turnId) {
                const auto previous = runtime_->modelRetries.constFind(sessionId);
                if (previous != runtime_->modelRetries.cend() &&
                    previous->turnId != fromUtf8(event.turnId))
                    clearModelRetryProgress(sessionId, {}, "new-turn");
            }
            runtime_->contextStatuses.remove(sessionId);
            runtime_->contextStatusTurns.remove(sessionId);
            if (event.detail == "running" && !event.turnId.empty()) emit turnStarted(sessionId, fromUtf8(event.turnId));
            return;

        case MaiEventType::MessageUpdated: {
            const auto& message = read->message;
            if (read->found) {
                emit storedMessageUpdated(sessionId, messageId);
                if (message.role == MaiRole::User) {
                    auto titleRead = runtime_->titleReads.find(sessionId);
                    if (titleRead != runtime_->titleReads.end()) titleRead->restartIfEmpty = true;
                    const auto title = runtime_->titleDisplays.constFind(sessionId);
                    const bool refreshTitle = title != runtime_->titleDisplays.constEnd() && title->text.empty();
                    if (refreshTitle) runtime_->titleDisplays.remove(sessionId);
                    emit userMessageAdded(sessionId, messageId);
                    if (refreshTitle) emit sessionStructureChanged();
                }
            }
            return;
        }

        case MaiEventType::MessagePartUpdated: {
            // 片段第一次出现，或者工具卡状态变了。查一次存储看它是什么。
            //
            // 工具片段每次都要查（状态会变）；正文和思考只需要查第一次——它们的类型不会变，
            // 之后来的全是增量。
            auto& partKinds = runtime_->partKindsBySession[sessionId];
            const auto known = partKinds.constFind(partId);
            if (known != partKinds.constEnd() && known.value() != PartKind::Tool) return;

            if (!read->found) return;
            const auto& message = read->message;
            PartKind kind = PartKind::Unknown;
            for (const MaiMessagePart& part : message.parts) {
                if (part.id != event.partId) continue;
                if (std::get_if<MaiTextPart>(&part.body) != nullptr) {
                    kind = PartKind::Text;
                } else if (std::get_if<MaiReasoningPart>(&part.body) != nullptr) {
                    kind = PartKind::Reasoning;
                } else {
                    kind = PartKind::Tool;
                }
                break;
            }
            if (kind == PartKind::Unknown) return;

            partKinds.insert(partId, kind);
            if (kind == PartKind::Tool) emit toolPartChanged(sessionId, messageId, partId);
            // 正文和思考片段这里不发信号：内容还是空的，界面没什么可画。等第一条增量到了再说。
            return;
        }

        case MaiEventType::MessagePartDelta: {
            if (!event.delta.empty() && !event.turnId.empty())
                clearModelRetryProgress(sessionId, fromUtf8(event.turnId), "output-resumed");
            // 两种增量的 field 都是 "text"，只能靠上面那张表区分。
            // 查不到就当正文——但那说明 message.part.updated 没到，属于上游的 bug，
            // 不是这里该悄悄兜住的事（MaiAgent 那边为此改过一次"先落库再广播"）。
            PartKind kind = PartKind::Text;
            const auto sessionKinds = runtime_->partKindsBySession.constFind(sessionId);
            if (sessionKinds != runtime_->partKindsBySession.constEnd())
                kind = sessionKinds.value().value(partId, PartKind::Text);
            const QString delta = fromUtf8(event.delta);
            runtime_->livePartTextBySession[sessionId][partId] += delta;
            if (kind == PartKind::Reasoning) {
                emit reasoningDelta(sessionId, messageId, partId, delta);
            } else {
                emit textDelta(sessionId, messageId, partId, delta);
            }
            return;
        }

        case MaiEventType::MessageTextCommitted:
            if (!event.turnId.empty())
                clearModelRetryProgress(sessionId, fromUtf8(event.turnId), "response-complete");
            emit textCommitted(sessionId, messageId, partId, fromUtf8(event.turnId));
            return;

        case MaiEventType::TurnSteeringApplied: {
            QStringList inputs;
            for (const auto& input : event.inputMessageIds) inputs.append(fromUtf8(input));
            emit steeringApplied(sessionId, messageId, fromUtf8(event.turnId), inputs);
            return;
        }

        case MaiEventType::ContextImported:
            emit contextImported(sessionId);
            return;

        case MaiEventType::SessionIdle:
            if (!event.turnId.empty()) runtime_->computer->releaseInput(event.sessionId, event.turnId);
            if (!event.turnId.empty()) {
                const auto active = runtime_->agent->activeTurnId(event.sessionId);
                if (!active.empty() && active != event.turnId) return;
                const auto observed = runtime_->contextStatusTurns.value(sessionId);
                if (!observed.isEmpty() && observed != fromUtf8(event.turnId)) return;
            }
            closeContextPresentation(MaiContextPhase::Interrupted);
            if (!event.turnId.empty())
                clearModelRetryProgress(sessionId, fromUtf8(event.turnId), "idle");
            // 一轮结束，这一轮的片段表可以丢了。不丢的话长会话会一直涨。
            runtime_->partKindsBySession.remove(sessionId);
            runtime_->enqueueSchedule([this, id = event.sessionId] { runtime_->scheduleRunner->finish(id); });
            emit turnFinished(sessionId, fromUtf8(event.turnId));
            runtime_->livePartTextBySession.remove(sessionId);
            return;

        case MaiEventType::SessionError:
            if (!event.turnId.empty()) runtime_->computer->releaseInput(event.sessionId, event.turnId);
            if (!event.turnId.empty()) {
                const auto active = runtime_->agent->activeTurnId(event.sessionId);
                if (!active.empty() && active != event.turnId) return;
                const auto observed = runtime_->contextStatusTurns.value(sessionId);
                if (!observed.isEmpty() && observed != fromUtf8(event.turnId)) return;
            }
            closeContextPresentation(MaiContextPhase::Failed);
            if (!event.turnId.empty())
                clearModelRetryProgress(sessionId, fromUtf8(event.turnId), "failed");
            runtime_->enqueueSchedule(
                [this, id = event.sessionId, error = event.detail] { runtime_->scheduleRunner->finish(id, error); });
            emit turnFailed(sessionId, fromUtf8(event.detail));
            return;

        case MaiEventType::SessionUpdated:
            if (event.field == "clear") {
                clearModelRetryProgress(sessionId, {}, "cleared");
                runtime_->contextStatuses.remove(sessionId);
                runtime_->contextStatusTurns.remove(sessionId);
                emit contextStatusChanged(sessionId);
            }
            if (!event.detail.empty()) {
                emit sessionTitleChanged(sessionId, fromUtf8(event.detail));
            }
            return;

        case MaiEventType::PermissionAsked: emit permissionAsked(fromUtf8(event.permissionId), sessionId); return;

        case MaiEventType::PermissionReplied:
            emit permissionReplied(fromUtf8(event.permissionId), fromUtf8(event.detail));
            return;

        case MaiEventType::QuestionAsked:
            emit questionAsked(fromUtf8(event.questionId), sessionId, fromUtf8(event.partId));
            return;

        case MaiEventType::QuestionAnswered: emit questionAnswered(fromUtf8(event.questionId), sessionId); return;

        default:
            // SessionCreated / SessionDeleted / MessageUpdated / MessageRemoved /
            // MessagePartRemoved：界面拿不到新信息。
            // 建会话和发消息的返回值里已经有 id 了，删除由发起那一侧自己知道。
            return;
    }
}

std::optional<MaiContextStatus> AgentController::contextStatus(const QString& sessionId) const {
    const auto cached = runtime_->contextStatuses.constFind(sessionId);
    if (cached != runtime_->contextStatuses.constEnd()) {
        auto value = cached.value();
        MaiSession current;
        if (value) {
            if (!runtime_->agent->getSession(toUtf8(sessionId), current)) {
                // 缓存不是权威来源；读取失败不能继续把旧测量标成当前有效占用。
                value->usage.samplingValid = false;
                value->error = {MaiErrorCode::Internal, "Context usage source is unavailable."};
            } else {
                const auto model = current.model.empty() ? toUtf8(runtime_->initialDefaultModel) : current.model;
                if (!value->usage.model.empty() && value->usage.model != model)
                    value->usage.samplingValid = false;
            }
        }
        return value;
    }
    const auto outcome = runtime_->agent->getTurnOutcome(toUtf8(sessionId));
    auto value = outcome ? outcome.value().context : std::optional<MaiContextStatus>{};
    const auto measured = runtime_->agent->getModelContextUsage(toUtf8(sessionId));
    if (measured) {
        if (!value && (measured.value().samplingValid ||
                       measured.value().thread.total.source != MaiUsageValueSource::Missing)) {
            value = MaiContextStatus{};
            value->phase = MaiContextPhase::Ready;
        }
        if (value) value->usage = measured.value();
    } else if (value) {
        value->usage.samplingValid = false;
    }
    if (outcome) runtime_->contextStatusTurns[sessionId] = fromUtf8(outcome.value().turnId);
    runtime_->contextStatuses.insert(sessionId, value);
    return value;
}

std::optional<MaiContextStatus> AgentController::observedContextStatus(
    const QString& sessionId) const {
    return runtime_->contextStatuses.value(sessionId);
}

std::optional<AgentController::ModelRetryProgress> AgentController::modelRetryProgress(
    const QString& sessionId) const {
    const auto found = runtime_->modelRetries.constFind(sessionId);
    if (found == runtime_->modelRetries.cend() ||
        runtime_->agent->activeTurnId(toUtf8(sessionId)) != toUtf8(found->turnId) ||
        !runtime_->agent->isBusy(toUtf8(sessionId)))
        return std::nullopt;
    return found.value();
}

void AgentController::clearModelRetryProgress(const QString& sessionId, const QString& turnId,
                                              const char* reason) {
    const auto found = runtime_->modelRetries.find(sessionId);
    if (found == runtime_->modelRetries.end() || (!turnId.isEmpty() && found->turnId != turnId))
        return;
    const QString turn = found->turnId;
    runtime_->modelRetries.erase(found);
    const auto ownerTag =
        QCryptographicHash::hash(sessionId.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
    const auto turnTag =
        QCryptographicHash::hash(turn.toUtf8(), QCryptographicHash::Sha256).toHex().left(12);
    qInfo("model_retry_clear owner_tag=%s turn_tag=%s reason=%s", ownerTag.constData(),
          turnTag.constData(), reason);
    emit modelRequestRetryCleared(sessionId, turn);
}
