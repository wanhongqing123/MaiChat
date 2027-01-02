# 桌面连接器语音输入与 Google 操作权限

2027-01-03（北京时间），Windows 11 x64，Qt 6.12.0 / MSVC Release 7.1.29。问题基线 b8b175ff2，合入 c69d4c96a 后的代码提交 a4a630e68。复用现有构建缓存，重编受影响的桌面代码与测试，在隔离的 Windows 桌面上运行。

## 复现与预期

1. 打开普通 IM 和工作站对照，依次进入本机 Codex、Google Antigravity 和在线远端连接器的空闲会话。在输入框已有文字中间放置光标，点麦克风，录音后点「转文字」。应在光标处插入可编辑文字，由用户确认发送。按 Esc 或退出会话应取消，切换后旧识别结果不能进入新草稿。
2. 打开本机 Google 会话右上角的更多菜单。应能在保留工作模式的同时单独设置操作权限。先取消再确认 Turbo，核对原会话、草稿、历史、模型和工作模式，并核对另一会话未受影响。

改动前 MainWindowLayoutTest 的 connectorImageUsesImPreview、antigravitySetup 和 remoteDesktopAgentAndConnectorGroups 均找不到可见的 voiceInputButton。另一次单独验证中 antigravitySetup 找不到可见的权限选择器。普通聊天的 MainWindow 已绑定 DesktopVoiceInput，ConversationSourceView 和 RemoteAgentPanel 则只安排了命令和停止按钮。Google 只读取了运行时配置中的模式，启动参数固定。

## 实现与范围

- 由 MainWindow 给两种编辑器安装同一录音组件，复用 IM 的语音识别服务。连接器只接收用户发送的文本。录音期间屏蔽回车，取消、切换、离线或进入忙碌状态时使旧回调失效。保留 IM 发送语音消息能力。
- 本机 Google 在支持恢复会话时提供跟随 CLI、沙盒和 Turbo。按 [Google ACP 文档](https://antigravity.google/docs/ide/extensions/acp/) 使用启动参数。Turbo 需本机确认，生效期间该会话收到的远端任务也受影响。仅替换空闲会话的 CLI 工作进程，通过 session/load 恢复并过滤历史重放。失败时提示，断开后重新连接按 CLI 配置启动。未修改全局配置或开放远程提权。

## 验证记录

- 00:42 至 00:43 在 100% 和 150% 缩放下分别运行 agy_perm_test.exe（MainWindowLayoutTest 选定的 7 个用例）和 desktop_voice_input_test.exe（3 个用例）。两次均为 10 个业务用例通过，外加两套初始化和清理，零失败、零跳过。检查本地与远端输入框、录音栏和权限菜单截图。模拟 PCM 和识别回调覆盖转写插入、取消和跨会话迟到结果。
- 官方 Windows CLI 1.6.2 在隔离目录以 acp --process-per-session 启动，分别不附加参数、附加 --sandbox 或 --dangerously-skip-permissions，三次 initialize 均成功并声明支持 loadSession。权限切换、恢复与失败路径使用 ACP 测试进程。未登录真实 Google 账号执行工具，未测试真实跨设备链路、物理麦克风、线上语音识别或 macOS。
- windeployqt 后检查 38 个二进制和 505 个 PE 导入及 Qt 插件。完整 staging 与实际 ZIP 解压目录的 maichat.exe SHA-256 均为 CDF9AC4699888503309BBD8DCA7873B15CBDDCC5CCBC5C167F26A9FD47884A94。精简 PATH 下分别运行 --smoke（PID 21640、18524），均从各自目录加载 WebRTC，退出码 0，无缺 DLL 弹窗。未安装或替换在用版本。
- Windows 本机 .cache/agy31/connectorEvidence-a4a630e68 保存回归截图、测试结果及启动记录，供本次交付查验，后续同类验收覆盖后清理。临时 CLI、下载分片、验证包与隔离配置不入库。
