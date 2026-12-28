# Android 工具行与 Windows 工作站验收

2026-12-28 14:02 起，Windows x64。最初复现于 `dd2c03739`，同步 `a2ca73aec` 后提交 Android 改动 `2d3ba55bd`。Android 树为 `bc53587222cfae97a3c6075fe23ce64460d20949`，Qt 桌面树为 `89065503292b0bf62e5bf7b1d239f46e43af6ace`。

## 现场步骤和根因

- 用完整身份的单条 commandExecution 模拟已经完成的操作，只给 durationMs 53。依次检查普通 IM、创作中心、Codex 连接器与工作站。折叠应显示「Shell 执行 1 次 · 已完成」，点击摘要显示 Shell 和状态，再点开详情才能看到 53 毫秒。工具行下方不另起消息时间。
- 修复前五个定向用例失败。RemoteIMToolCard 将耗时作为缺失命令的输入，MessageRowView 为工具行挂上第二个时间子视图。工作站单条绕开 ToolRun，助手摘要直接拼上协议名。普通 IM 原有完整身份、任务和相邻消息边界保留，工作站仍由授权设备、会话、输入帧和连续步骤分组。拒绝、取消、失败、未知和运行中分别处理。
- 对进行中的会话只读展示。手动展开当前 MaiIM 工作站的单张命令卡时，按设备、授权、会话、输入和公开工具 ID 取详情。只有 64 位小写十六进制工具 ID 符合服务端约定。响应最大 32768 字节，等待上限 12 秒，核对归属和回显。收起、换卡、换号、切会话或换授权时丢弃迟到内容。无数据保留摘要，临时失败手动重试。截断命令不可选择复制。详情不入收件箱、草稿或历史。

## 运行结果与边界

- Windows 上用 JBR 17、Gradle 7.5.1 和项目构建缓存复验。Android 定向单测 70 类 526 项通过，失败、错误、跳过均为 0。启用仓库的本地扫码与授权名录模拟服务。覆盖拒绝和取消、非零退出码、原始输入保留、跨轮边界、回显错配、响应体上限、404、401/403/409、429 和 504。服务端独立运行 node --test studio-detail.test.js 通过 1 项。
- API 29 x86_64 只读模拟器无法安装 ARM 包。在临时 Gradle 配置中排除原生库，运行工作站对话框两项仪器测试和一项临时四入口视图对照，3 项通过。查看折叠、展开和元数据截图。用模拟回包验证刷新不重试、手动重试、截断与完整命令的选择权限、迟到和换授权。未连接生产服务，未在前台运行麦作的 PKD130 上替换应用或操作账号。
- Android 7.1.6 (312) 未签名 Release 验证包为 270686172 字节，SHA256 `5d259ba1e7d6bf6873a95e5528b5702c90c8497bb3bf3f9b55a6f437a854f5bd`。本机 Perl 缺少 Locale::Maketext::Simple，OpenSSL 原生重编未通过。复用既有 Release 原生库后重编 Android 代码，核对包中 39 个 .so 与上一份逐一相同，并检查 DEX 包含新路径和工具详情类。未签名、发布或做真机端到端验收。
- Windows MSVC Release、Qt 6.12.0 的 main_window_layout_test.exe，SHA256 `fa61058ac759d6645103c64be972a8ad0ef0ae1dd704bee8d690cf702cde467a`。设置 MAICHAT_TEST_STUDIO_AAC 指向合成 7s.m4a，隔离原生 Windows 桌面上运行 studioSessionsUseOrdinaryComposer、studioDirectoryFromServer、studioMaiIMUsesInstalledRouteAndAck。100% 和 150% 两轮各 3 项通过，含初始化和清理均为 5/5。检查工具折叠与展开截图，没有多余时间行。测试使用合成消息和本地服务，未运行用户安装版。
