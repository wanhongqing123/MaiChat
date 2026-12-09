# Windows 桌面主模型凭据获取与恢复

## Root 最终补充回执

同一冻结输入的完整 `AgentControllerTest` 实际 83 passed / 0 failed / 0 skipped，
日志为 `.cache/core-stream-failure-20261208/auth-controller-full-native.txt`。
正常 `maichat` 目标编译、链接及部署检查退出 0，日志为
`auth-normal-main-build.log`，正式 PE/插件闭包校验 3 binaries / 116 imports。
这仍是消费者目录中冻结输入覆盖后的编译产物，没有安装、停止或重启现场 App，
没有真实供应商调用或现场闲置复测。独立只读复核确认终态 401 的 `QPointer`
守卫与 Panel 当前 session 的恢复标志修正，未发现新的确定性问题。

## 现场问题与验收边界

用户报告：MaiChat 长时间闲置后，在 DeepSeek 会话中输入并发送，显示
`The selected provider credential is unavailable.`；后续补充，同一窗口中有的
DeepSeek 会话正常，有的失败。现场 EXE 的版本、SHA256、对应源码提交和失败请求
时间尚未核定。本记录不把某个现有安装版本擅自视为截图版本，也不声称已复现或
修复该真实闲置场景。

本次可复现操作使用测试自有的本地账号 HTTP 服务、合成凭据、内存会话以及本地
供应商 HTTP 探针：先配置可用 DeepSeek 凭据，再制造临时刷新失败；延迟旧登录
代次的凭据回复；以及在所选凭据缺失时提交原始请求。预期分别为保留仍可用的
凭据、拒绝旧代次回复，以及在首次供应商传输前完成一次受取消约束的凭据获取。
403/会话撤销仍必须清除凭据；不能切换供应商，不能重放已发送请求、整轮或工具。

执行平台是 Windows 11 x64、MSVC 2022、Qt 6.12.0 release 测试构建。Root 在
2026-12-09 10:17—10:42（Asia/Shanghai）集中构建、运行并记录证据；本文作者仅
核对这些已有日志、消费者输入和源码。没有使用真实账号、正常聊天、剪贴板或
付费模型，没有启动、安装、替换、停止或截图用户正在运行的 MaiChat App。

## 已证实的调用链

- 精确报错归属补充：`1d8a8d4d` 之后，该英文有两个生产出口：Core 的
  `MaiRoutedModelClient.cpp:59`，以及宿主 `DesktopAccountModelClient.cpp:139`
  的发送前获取失败分支。两者都早于供应商 HTTP；后者可能是获取未成功或登录代次
  已失效，不能仅据同一句文字判定具体分支。截图运行版本尚未对齐，不把它唯一定位
  到当前任意一行，更不称为 DeepSeek/TLS 返回的“证书过期”。这里的 API Key、
  MaiChat 登录 session 和 TLS 证书是三个不同对象。
- `MaiAgent/Agent/MaiRoutedModelClient.cpp` 每次采样读取所选路由的凭据回调。
  凭据为空、过长或包含非法控制字符时，清除该路由的客户端缓存，并在供应商
  HTTP 前返回上述 `NotConfigured` 错误。该文字不能证明真实 API Key 已到期，
  也不是 curl 35/56 传输重试的证据。
- `DesktopAccountModelClient` 按持久会话型号选择供应商，读取 MainWindow 的
  进程内 `modelKeyState_`。配置查询原本就是纯缓存查询；本次保持这一边界。
- 修复前，`main.cpp` 的账号 Key 刷新完成回调不区分失败种类，直接调用
  `MainWindow::setAccountModelKeys`；后者同时把界面映射和共享工作线程映射替换
  成收到的值。网络/5xx、登录令牌刷新失败、403、格式错误都可能返回空映射，
  因而一次临时错误会擦掉先前正常的主模型凭据。
- 修复前，模型 Key 获取链没有把登录代次带过异步回复及刷新递归。仅判断当前
  userId 非空，不能拒绝 A→B→A 或同账号重新登录后到达的旧回复。
- 普通闲置的登录令牌计时器、前台 `/auth/me` 校验，不会主动刷新主聊天账号
  Key；`startModelCredentialMonitoring` 只续领 Ark/百炼临时凭据。主聊天 Key
  的生产入口是启动刷新、模型配置刷新信号，以及缺 Key 的显式模型选择。
  因此“闲置登录续期失败”本身不足以推出 DeepSeek 映射被清空。

## 三条实际失败基线

以下新增控制均先于对应生产修复运行。三个原生结果都是 2 passed / 1 failed /
0 skipped，包含 QtTest 初始化和清理项。证据根目录为
`.cache/core-stream-failure-20261208/`；同名前缀 JSON 保存命令、隔离 profile、
EXE SHA256 和结果文件路径。

| 原生证据文件 | 控制与实际失败 |
| --- | --- |
| `credential-preserve-red-native.txt` | `MainWindowLayoutTest::transientModelKeyFailurePreservesConfiguredSession`：临时失败后 `after.configured` 为 false，已可用的 DeepSeek 路由被清空。 |
| `credential-generation-red-native.txt` | `LoginDialogTest::rejectsModelKeysAfterSameAccountLoginGenerationChanges`：`keys.isEmpty()` 为 false，旧登录代次的延迟回复被接受。 |
| `credential-model-acquire-red-native.txt` | `AgentControllerTest::missingSelectedCredentialIsAcquiredBeforeFirstTransport`：返回确切的凭据不可用错误；本地供应商未收到请求。此阶段已声明宿主获取回调，但原 stream 尚未消费它。 |

三个基线 EXE 的 SHA256 依次为：

```text
f33d9f33bef6f2cd4aa39018d7aa2ef865e705457a666ea9c938bdc1835b52c7
29c230d8fe3bfc2468556ee8bf7573f0fef29b52aa71a12c119694ac71396010
6b3b964f414fb1d07c3bf748a1292dba17009fff60dd8bd5d11a0e258f6e4787
```

## 宿主实现

`DesktopAuthClient` 提供 Success、Denied、Transient、SessionInvalid、Malformed
类型化结果，按登录代次合并一次账号 Key 获取。每次递归和回复检查原始登录
代次，迟到回复不能发布到新的登录。Auth 只拥有进行中的请求和完成回调，不另建
一套长期供应商 Key 缓存。

MainWindow 继续共用现有 `modelKeyState_`：Success 权威替换完整映射（包括移除
已省略的供应商），Denied/SessionInvalid 清除，Transient/Malformed 保留已有
可用凭据。生产发布回调先检查 `authenticatedSessionIdentity` 和窗口 QPointer。
读取回调使用弱引用，避免“缓存持有 acquirer、acquirer 又持有缓存”的自引用。

`DesktopAccountModelClient::stream` 在这个请求首次进入 `routed_->stream` 前，
调用宿主获取入口。已有 Key 的快速路径也校验捕获的登录代次；仅所选供应商缺
Key 时才排队到 Auth 线程发起控制面请求。工作线程最多等 30 秒，每 40 ms 检查
独立取消、对象生命期和登录代次。发布先于唤醒；一个等待者取消不撤销其他等待者。
销毁和登录失效先使等待状态失效，避免 UI 线程等待模型线程、模型线程又等待 UI
回复。退出时立即撤销模型访问，但保留现有登录令牌刷新流程完成服务端退出撤销。

获取后仅把同一个、尚未发送的原始请求交给原路由一次。供应商已返回错误或部分
输出后不会在此处重试；不新增 Core 错误种类或重试权威，不切换模型/供应商，不
重新提交 prompt、steering ID、整轮或工具。没有新增依赖或独立进程。

## Panel 实际失败、探针与修正

第一轮 Panel 控制真正失败在 `entered.load()`：未进入模型线程的凭据等待。
`auth-panel-green-native.txt` 还包含把两个 MainWindow 槽位误传给 Panel target
产生的 `Function not found`；这些是测试路由错误，不计作产品失败，也没有隐藏。
两个槽位随后在正确的 `main_window_layout_test` 中通过。

单独的 `auth-panel-probe-native.txt` 保留相同 entered 断言，再次得到 2 passed /
1 failed / 0 skipped。仅输出自有夹具状态的探针为：

```text
send_enabled=1 editor_enabled=1 configured=0 recoverable=1
config_requests=1 user_messages=0 failures=0 busy=0 error=
```

源码给出决定性解释：`requestHistoryRead` 只在完成回调期间设置
`runtime_->historyRead`，回调返回时通过 qScopeGuard 清除。初版 onSend 错把这个
临时快照当作点击时仍可读取的状态，因而恢复判断为 false，只发出配置刷新信号。
这不是注入点击失败，也不靠延长超时解决。

最终只缓存当前会话的纯恢复能力标志及所属 sessionId；在有效的
`refreshModelConfiguration` 回调中投影，在 `setModelLabel` 和页面激活时清除。
onSend 检查同一 session 的标志，不在 UI 读数据库，也不延长整份历史快照生命期。
该标志不宣称当前已有凭据；原始发送只被 Core 受理一次，受理后由 Core 持有取消
和草稿交接状态，没有延迟 UI 回调重放草稿。

修后 `auth-panel-fixed-green-native.txt` 中原控制及旧的
`unconfiguredModelOpensConfigurationInsteadOfFailingTurn` 共 4 passed / 0 failed /
0 skipped。entered、Stop、仅一条用户消息、保留下一份草稿、所选模型不变等断言
均保留，没有跳过或放宽。

## 终态 401 完成回调的生命期

独立源码审查发现：重试后的 `model/api-keys` 仍返回 401 时，
`finishAccountModelKeys` 同步调用公开 completion，随后访问
`accountGeneration_` 并可能调用 `invalidateSession`。completion 可以同步
`reset(unique_ptr<Auth>)`，因此后续成员访问构成可由源码证明的 use-after-free。

先补 `terminalModelKeyUnauthorizedCompletionCanDestroyAuth`：本地端点返回两次
401，中间只成功刷新登录一次；公开完成回调销毁 Auth，验证 QPointer 为空、
完成仅一次、结果为 SessionInvalid，并继续处理排队清理。再在 finish 前建立
QPointer，回调返回后若对象已销毁立即返回。未改变其他终态处理。

`auth-terminal-lifetime-green-native.txt` 为 3 passed / 0 failed / 0 skipped。
本控制未使用 ASan；普通堆分配下旧实现可能暂未崩溃，不能声称该控制必然使旧
实现 RED，也不能把一次普通运行存活当作不存在 UAF 的证明。

## 已运行的回归

结果均来自 Root 的真实原生输出，数字包含 QtTest 初始化/清理，不累加成“独立
业务用例总数”。未列为全量的 target 只代表列出的焦点范围。

| 原生证据前缀 | 范围 | 结果 |
| --- | --- | --- |
| `auth-login-green` | 初始 Auth 焦点：代次、类型化错误、双等待者单飞与独立取消、销毁 500 ms 内唤醒、旧代次已有 Key 拒绝、自有短期访问令牌到期后的刷新 503、原账号 Key 与退出控制 | 10 / 0 / 0 |
| `auth-login-full` | 最终 `login_dialog_test` 全组，包含终态 401 控制 | 48 / 0 / 5 skipped |
| `auth-model-green` | 首次传输前获取、本地供应商 401 不重放、取消零供应商请求、原型号/新鲜 Key 路由、OpenAI 路由 | 7 / 0 / 0 |
| `auth-window-green` | 临时失败保留路由；既有内存 Key/不保存秘密控制，增加明确 Denied 清除 | 4 / 0 / 0 |
| `auth-window-legacy-regressions` | `delayedModelCredentialsApplyOnlyToTheRequestedSession`、`agentModelFailureRefreshesWithoutDialog`，位于正确的 MainWindow target | 4 / 0 / 0 |
| `auth-panel-fixed-green` | 原恢复/Stop/下一草稿控制与旧未配置控制 | 4 / 0 / 0 |
| `auth-terminal-lifetime-green` | completion 销毁 Auth 的终态 401 控制 | 3 / 0 / 0 |

Auth 全组的五项跳过是既有 live opt-in 未配置：生产健康检查、生产密码登录、
生产主模型 Key gate、生产二维码创建/取消、生产二维码对话框。它们保持未执行，
没有提供真实账号或模型凭据。测试名
`refreshesTemporaryModelCredentialsThroughLiveProviders` 使用此测试文件的本地
FakeQrServer，不是一次生产供应商访问。

GUI 测试通过 Windows 测试包装器使用自有 profile、隔离注册表和 offscreen
环境执行。日志中的缺少 fonts 目录及 offscreen 插件提示仍保留；它们不是上述
断言失败原因。这些测试不等于实际 App 的屏幕观感验收。

## 源码、构建与产物身份

复用 `E:/OpenSource/MaiChat/.cache/r311/build-msvc`，消费者源码位于
`.cache/r311/src`。元数据记录的 sourceHEAD 是
`afe1a73b009852ed7404783e32cde08ca0806b75`；实际输入还覆盖了本任务及同轮其他
工作区修改，不能声称该提交单独包含或唯一标识本次修复。

这是覆盖输入后复用已有构建目录的增量验证，不是干净 checkout 全量重建，
也不是 clean 安装包或 ZIP 验收。`auth-final-build.json` 记录五个测试 target 的
构建 exitCode=0；后续 `auth-lifetime-panel-probe-build.json` 和
`auth-panel-fix-build.json` 分别重建 Auth 控制与 Panel 修正，均 exitCode=0。
构建日志的 PE/Qt 依赖检查不能替代实际 App 安装、启动、运行进程或闲置验证。

输入覆盖记录分别为 `auth-final-inputs.json` 和
`auth-lifetime-panel-probe-inputs.json`。本文撰写时只读核对下列 14 个任务文件，
工作区与 `.cache/r311/src` 消费者 SHA256 均一致；这不是全仓文件或全部间接依赖
的哈希证明：

| 相对仓库路径 | 最终 SHA256 |
| --- | --- |
| `MaiChat/desktop/src/auth/DesktopAuthClient.h` | `0dd7369dcbf06291b6a51de0a6d540eac1e51116ca153a623442fc740c8bba6b` |
| `MaiChat/desktop/src/auth/DesktopAuthClient.cpp` | `8fdd0540252a4b0fe1826539c5237beb2e76732ac94c9814930052a07deeb3d7` |
| `MaiChat/desktop/src/agent/DesktopAccountModelClient.h` | `5f7b27fbf3f4387eb04faabace205dfe646fa2968ea63d2f18738335223de2de` |
| `MaiChat/desktop/src/agent/DesktopAccountModelClient.cpp` | `8b5fc22d82c0ba00db1ae8ba631261d818a8472fccb98c06cdfb5711b26359c6` |
| `MaiChat/desktop/src/agent/AgentController.h` | `7cd9b562da5adb32e9c8d82799c8232037f0ecd57f3d6c810d5aae4a0105bc57` |
| `MaiChat/desktop/src/agent/AgentController.cpp` | `534fc509124b7c88b02706112c7bbc183ea3c858dcd254299283cf6a0a0569b4` |
| `MaiChat/desktop/src/agent/AgentChatPanel.cpp` | `642abd68962323dbbd3bd67ac2fa11b76e03ffe9a809af46ce53d0ce4254bda2` |
| `MaiChat/desktop/src/ui/MainWindow.h` | `9055bbaa94a17d36a7db9e45892519419e709d0875a24c53c4e47a599f69eedb` |
| `MaiChat/desktop/src/ui/MainWindow.cpp` | `7ebdeb7d436bacc8ef3f7b03b551cbf25382ffce2095743ea1c4b755b9e69883` |
| `MaiChat/desktop/src/main.cpp` | `e9277c21f639458904398543806b7af2b714f79d6792736ec1118f979253c4f5` |
| `MaiChat/desktop/tests/LoginDialogTest.cpp` | `46c81bae39a871dd9b0aff82c6d581bdfad965180bd71b9c1299eae402beaf83` |
| `MaiChat/desktop/tests/AgentControllerTest.cpp` | `d597f6382231cbdb8017a8e18cbece83ae2e54b4cef51164ddc7ac8ef1c9ccc7` |
| `MaiChat/desktop/tests/MainWindowLayoutTest.cpp` | `3b9492c9d68cf017a262d08042ed59ba7efe5ce0ebe06cf4d00dd59b8ccc9128` |
| `MaiChat/desktop/tests/AgentPanelSessionTest.cpp` | `569577295be5b81ace600d29429b67dd241b274b8f0654bc38c1e5c7d1333703` |

最终运行产物的 SHA256：

| 测试 EXE | SHA256 |
| --- | --- |
| `login_dialog_test.exe`（最终全组与终态 401） | `a2fa1e7747df0a9e516f207c7c7099dd827aabf8a13ffcf62bff196ada9aa0d0` |
| `agent_controller_test.exe`（焦点） | `4baec717c7e78a4266f90ddbdbbc8ddf4d8c27857acaaf0ad5bb62ffd9620fae` |
| `main_window_layout_test.exe`（两组焦点） | `eafd0cd215f5d9b605676e13c323a1b4c5d2ed47e5483df9b25ab92d4593f9d1` |
| `agent_panel_session_test.exe`（修后控制） | `1b1f36cfacb37bf6cf33cf2d7e7aa86b8d1692a057833df1b61df8ab2650e8e5` |

这些是所运行测试进程的身份，不是现场 MaiChat EXE 的身份。无实际安装路径、
App 进程 PID、用户窗口或真实闲置操作的验收证据。

## 同窗口不同 DeepSeek 会话的只读核对

源码事实：本地创作中心的会话共享同一 MainWindow 的 `modelKeyState_`，按供应商
查询；每次 stream 都重新读取。会话持久化保存型号、思考强度等配置，没有每个
会话独立的 DeepSeek Key、凭据 TTL 或过期计时器。`deepseek-flash` 和
`deepseek-v4-pro` 都读取同一个 `deepseek` 条目。纯型号标签也不能代替实际持久
model/provider 身份。

下列是源码允许的条件推导，并非现场根因结论：

1. 请求 A 在 Key 可用时已取得自己的 `shared_ptr` 传输客户端；随后旧实现的
   临时刷新错误清空共享映射。A 的在途请求仍可能完成，请求 B 此后取 Key 则在
   HTTP 前失败。这解释了共享状态仍可能出现时间交错差异，不需要虚构会话私有
   Key。当前没有现场时序证据证明发生了这一交错。
2. `AgentChatPanel::refreshTurnFailureNotice` 按会话/turn 投影持久失败结果；
   新活动轮、成功或明确输入会按现有规则移除提示。某会话仍显示上一轮失败，
   另一会话有正常结果，不证明两者在同一时刻各发起了一次新请求。
3. 配置展示、页面代次和原始请求属于会话级状态；本次实际 Panel RED 就证明了
   “恢复能力已可查询，但 UI 入口没把原发送交给 Core”的差异。它与 Key 的 TTL
   是不同问题，亦不能直接套用为旧现场解释。

仍缺少：截图对应 EXE 的版本/路径/SHA256/源码清单；两个会话各自新请求的准确
时间、原始 model/provider、account-generation、turn 身份；是否为旧失败提示；
是否已到达供应商 HTTP；以及同期控制面刷新原因与类型化结果。后续若加定点证据
应只记录上述身份标签、布尔状态和状态码，不记录 Key、令牌、prompt 或聊天内容。
实际旧现场仍待这些证据及已授权的运行构建操作复核。
