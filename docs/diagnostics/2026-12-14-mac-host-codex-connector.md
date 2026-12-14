# 桌面连接器接入本机 Codex

2026-12-14，Mac arm64，macOS 27.2，Qt 6.12.0，Codex CLI 0.172.0。桌面产品提交 `ba4ee6990be6dd4decf9a6cfbf5b6bd214d39d50`。本次只接 Win/Mac，按最后的要求暂缓手机消息同步。已发布的 v5.0.13 指向更早的 `24f349d31`，不包含本次功能。

## 复现与使用

1. 打开左侧导航的插头图标，位置在创作中心与好友之间。首次进入只显示连接设置。确认 CLI 路径，找不到时手动选择本机 Codex 可执行文件，Windows 使用原生 codex.exe。
2. 选「启动本机 Codex」并连接。使用本机已有的 Codex 环境，可从列表继续历史会话，或点「新建对话」选择目录。首次使用需要在官方 CLI 完成登录。请求可能使用该 Codex 账号的额度。
3. 选「连接已运行的 Codex 后台」时使用本地控制套接字，可留空使用 CLI 默认路径。要求安装的 CLI 支持 app-server proxy 且同一后台已运行。只有连到同一服务实例，才可接续那里正在运行的任务。独立启动的其他终端或 Codex App 未必共享控制套接字。
4. 发消息，核对用户输入回执、流式正文和结束状态。在运行中追加文字或停止，核对轮次不串线。切换到其他导航再返回；退出账号后应销毁连接页面，旧审批不得用于下一次连接。

## 设计依据与边界

参考 [Happy CLI](https://github.com/slopus/happy/blob/main/packages/happy-cli/README.md) 的本机工具接入方式，使用 [Codex App Server 协议](https://developers.openai.com/codex/app-server/) 的原生线程及双向事件。桌面独立静态库 maichat_host_connector 依赖 QtCore、既有 websocketpp 编解码器和 MaiConversationProtocol。HostCodexSource 以 host-codex 为 backendId，交给 ConversationSourceView 显示。未修改两套进程内 Agent 核心，未接入 MaiChat 的密钥服务、IM 绑定、云端中转或会话同步。

启动模式由用户点击后通过受控参数调用外部已安装的 codex app-server --stdio。连接已有后台时仅调用 codex app-server proxy，WebSocket 握手和帧都在进程管道内传输，不向局域网开监听。MaiChat 不解析宿主登录文件、不写宿主全局配置。宿主自行使用其环境、账号和配置。模型和思考强度来自 model/list，选择作用于后续 turn/start。首版每个连接一次操作一个会话，此限制已在下文的多会话版本中解除。工具展示限于类型与状态，未传递原始输出。命令和文件变更仅提供单次审批，交互提问按实时请求 ID 返回，未支持的请求不会自动同意。

## 观察与验证

- 直接向 proxy 写逐行 JSON 时初始化超时。切换为本地 WebSocket 握手及帧后，两个独立客户端连入同一隔离后台，第二个在首个客户端等待模型回复时恢复原线程，读到在途状态、收到文字增量和完成通知，随后读回历史。启动模式通过标准输入输出连接时仍使用逐行 JSON。
- 本机安装的 CLI 在新线程首次输入前没有已落盘的轮次。直接请求历史会报错。现在对该初始空页直接返回空集合，第一轮开始后走原生分页。两种模式均验证输入归属、增量和终态；未读取用户已有会话，未调用线上模型。
- 独立夹具测试覆盖无效路径、目录、恢复、历史游标、过期代际、一次性审批及重复回调、结构化提问、追加输入、停止及重连。主窗口通过真实导航点击、选择会话、发送、导航切换及账号退出检查。首轮截图暴露夹具错误地重复使用游标，修正后加了断言。现有会话视图 22 项、窗口与 IM 定点回归 15 项通过，均含初始化和清理。
- 21:25 从已有 mac-local-history-20261209 构建目录运行 Release 版 MaiChat.app 的 --smoke，PID 90380，退出 0，主程序 SHA-256 为 `7567678b0dfcf33cd8b095c1557568bc77e1deb3f9a462f04bc5892297705d36`。隔离验收日志和导航、审批截图在 .cache/host-connector-1214。未替换用户应用，未发包。

## 回归入口

在 MaiChat/desktop 执行以下检查，BUILD 指桌面构建目录，CODEX 指已安装的官方 CLI 绝对路径。两次 Python 运行分别使用临时 HOME、CODEX_HOME 和回环 Responses 服务。第二次还需本地套接字支持。

```sh
"$BUILD/bin/host_codex_connector_test" missingProgram independentHostRoundTrip
python3 tests/run_host_codex_loopback.py "$BUILD/bin/host_codex_connector_test" "$CODEX"
python3 tests/run_host_codex_loopback.py "$BUILD/bin/host_codex_connector_test" "$CODEX" --attach
QT_QPA_PLATFORM=offscreen MAICHAT_CONNECTOR_TEST_FIXTURE="$BUILD/bin/host_codex_connector_test" \
  "$BUILD/bin/main_window_layout_test" connectorHasIndependentDesktopEntry
```

## 独立审批区回归

[Windows 首次验证记录](2026-12-14-windows-host-codex-connector.md)和 Mac 截图均显示独立审批按钮下沿被滚动条遮挡。用 1160×820 窗口打开连接器，选择隔离夹具的历史会话，发送一条文字并等待测试审批。旧逻辑以整个会话宽度减固定值设置审批行宽。空白 Markdown 行和说明框使内容高于可视区，出现垂直滚动条后实际宽度进一步减少，又触发了水平滚动条。Mac 初始实测内容 823×296，可视区 821×272，两个方向的滚动范围分别为 2 和 24。

提交 `64d2c8cba` 按审批区实际可视宽度和布局边距计算行宽，保留长说明文本内部滚动，去掉独立审批的空白正文。测试增加了按钮矩形完整可见、中心命中及水平滚动范围断言。Mac 默认比例下内容和可视区均为 829×197，应用缩放 150% 均为 974×287。另测 QT_SCALE_FACTOR=1.5。三个场景均无横向或纵向溢出，允许与拒绝按钮均通过命中检查。

21:29 最终构建再次运行 --smoke，PID 97519，退出 0，主程序 SHA-256 为 `c1d315fd3f2d76a8344db5ffc195da68e602d0faeb0246a7808d4ca8c34edc2c`。导航回归 17 项、会话视图 22 项、主窗口选例 15 项及连接器隔离夹具 4 项通过。消息行 66 项通过，跳过一项仅适用 Windows 的本机文件链接渲染取证。各组均含初始化清理，不重复累计。21:30 两种官方 CLI 回环复测通过。Windows 结果按该端记录独立计数。

## 已登录宿主机的单轮验收

2026-12-14 22:19:21 至 22:19:34，Mac arm64，主仓 `48092cf2c`，本机 Codex CLI 0.172.0。经用户授权，通过系统默认 Codex 环境的既有登录完成一次真实请求。未传入开发工具的 CODEX_HOME 或模型凭据。未修改产品代码、安装程序或发布版本。

临时 Qt 测试程序链接已有 Release 构建中的 HostCodexPage、HostCodexSource、HostCodexTransport 和共享会话视图，以 offscreen 方式操作真实页面。测试程序 SHA-256 为 `e128ea993b0df764fd0eb3da44944bdc3e1da180f57b77815e5381b06d1b8e87`。选择启动本机 Codex，在临时空目录创建一条测试会话。只提交一次不需要工具的短问题，收到输入回执后编辑框清空，收到一次终态，助手正文与预期一致。断开后确认该连接的子进程退出。重新连接，按刚创建的线程 ID 从目录选中原会话，读回问题及答案，关闭连接并确认进程退出。仅保留这条新增的宿主测试历史，未打开其他会话。

本次实测限于 Mac 启动模式。已有后台的接入及 Windows 测试边界见上文。没有记录真实账号信息、密钥、既有会话目录内容或线程 ID。

## 多会话并行执行

2026-12-14 23:07 至 23:17，本机基线 `0395bfd42`，产品提交 `e361c64d8`，子仓仍为 `7477da95f`。连接器入口、宿主登录和移动端范围保持不变。

1. 用同一个连接打开 A，发出测试输入，令其等待审批，在编辑框再输入一份未发送的草稿。
2. 切换至 B，发送另一条输入。两条会话应各自保留进度与审批。刷新目录后，来回切换时草稿、消息及审批归属不变。
3. 只停止 B，确认 A 的审批仍在，回到 A 批准测试请求。检查侧栏 A 已完成、B 已停止，A 的草稿仍在。切到联系人再返回，最后退出账号。

旧版实际在第一步就禁用了列表，修改前的主窗口测试在 list->isEnabled() 处失败。原单一来源持有当前线程、轮次和票据，切换时会取消原订阅。现在 HostCodexConnection 复用一条传输连接，按 RPC ID 交还结果，按 threadId 分派实时事件。每条独立 HostCodexSource 继续校验轮次、界面代际与审批票据。切换页面保留活动视图，刷新目录会合并尚未出现在第一页的已打开会话。只在回收近期视图之外的空闲会话时取消订阅，正在执行、等待审批、尚未开始的新会话以及有草稿的页面均保留。后台执行指连接存续期间，未承诺退出程序后继续执行或自动恢复审批。

- Qt 独立夹具测试 5 项通过，含故意跨线程提交审批和停止、同名输入编号、不同回复及断开后旧来源失效。
- 主窗口以应用缩放 100% 和 150% 分别通过以上操作，检查了并行等待审批和一条停止、一条完成的截图。导航 17 项、窗口与 IM 选例 15 项、会话视图 22 项通过，计数含初始化、清理且有交叉。
- 真正安装的 Codex CLI 0.172.0 使用隔离 HOME 和本机模拟模型。启动、连接既有后台、同连接双线程三种模式分别通过。并发用例先让 A 的请求到达模型后阻塞，再在相同连接创建 B。B 完成且 A 仍在运行才允许 A 返回，两条回答分别核对，另连续复跑三次。未使用真实付费模型或个人会话。
- macOS 27.2 arm64，Qt 6.12.0 Release，23:16:26 从原构建目录执行 --smoke，PID 59635，退出 0。主程序 SHA-256 为 `0e577e1f38fbb9d4376898954c1c7c1362749b5d3b2fd156dc0ef85a51afdb80`。日志与截图在 .cache/parallel-connector-1214。未覆盖用户应用，未发包。

在 MaiChat/desktop 目录可用下列命令复跑并发验证，变量沿用上文。

```sh
"$BUILD/bin/host_codex_connector_test" parallelApprovalsAndStops
python3 tests/run_host_codex_loopback.py "$BUILD/bin/host_codex_connector_test" "$CODEX" --parallel
```

## Windows 临时目录释放与共用脚本回归

2026-12-14 23:24 至 23:26，Windows 端在并发版 `e361c64d8` 使用已安装 CLI 运行上述 --parallel 命令。QTest 已通过，Python 退出时删除临时 host 目录却收到 WinError 32。Windows 端独立试验中占用约 20.54 秒后释放。Mac 端用目录删除的模拟共享冲突复现，修改前脚本第一次清理即异常退出。

共用测试脚本提交 `6bde3ea05`。只对本轮创建的临时目录执行清理，遇到 WinError 32 后每半秒重试，最长 45 秒。无需等待即可正常删除时没有延迟。不重新执行连接、模型请求或测试程序。其他清理错误立即上报。

- 在 Mac 上使用模拟时钟，20.54 秒占用在第 21 秒清理完成，持续占用在第 45 秒抛错，错误码 5 立即抛错。子测试以 42 退出且目录短暂占用时，清理完成后仍报告原子测试失败。
- Mac arm64、Codex CLI 0.172.0、Qt 6.12.0，复用前述 Release 构建的 host_codex_connector_test，SHA-256 为 `cd73fa63d639fa047f747a14dfb7fe164e0d7950919a09a893c1647af496d3be`。启动、附加后台和双线程回环均通过。额外指定测试用临时根目录连续三次运行 --parallel，脚本均退出 0，未遗留会话目录，同级校验文件未变。
- 仅涉及测试脚本，未改连接器产品行为。模拟清理冲突、回环日志保留在 .cache/connector-cleanup-1214。Windows 原生复测以 Windows 端记录为准。
