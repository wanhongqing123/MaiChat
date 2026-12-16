# 桌面连接器设备分组、远端图片草稿与 Windows 搜索工具

2026-12-16 上海时间 12:08 至 12:30。桌面基线 `2601b3462`，图片草稿 `faf2babdf`，连接器侧栏 `83bed1201`。本记录更新当天早先关于电脑图标、手动刷新和 Windows 搜索工具范围的说明。

## 复现与改动

1. 在创作中心切到同账号另一台电脑，粘贴两张图。旧版 RemoteAgentPanel 只在输入框下方拼出两个临时文件名并提供整批清除。隔离用例在旧版找不到缩略图。本机 ConversationSourceView 和远端现在共用 DraftAttachmentStrip，图片显示在编辑器上方，单独移除只改当前草稿引用。远端仍由已有上传队列管理文件，图片解码回调随预览控件失效。文件显示文件名。
2. 进入连接器，比较本机和另一台电脑的列表。旧版有两个独立滚动区和单独的电脑、刷新、新建按钮。当前复用创作中心 AgentSessionList，设备标题可折叠并显示数量，在线远端有加号。未连接时本机加号回到连接页。远端加号通过 Session Sync 发送指定登录设备的 host-codex 创建请求，使用对端默认工作目录。连接器不提供普通会话的编辑菜单。
3. 进入已连接页面或收到目录变更时自动读取。测试让第一页仅含其他客户端记录，返回页面时让第二页失败一次，确认保留上一次完整列表、审批和草稿，点击重试后恢复。手机请求新建时直接登记新房间，不抢当前编辑框，也不提前结束目录翻页。折叠组不撤销共享。

## 验收

- macOS 27.2 arm64、Qt 6.12，复用 `.cache/mac-local-history-20261209/build`。Qt offscreen 主窗口在 100% 与 150% 各跑一轮，检查本机和 Windows 设备组、首次新建请求目标、跨会话草稿、重试、缩略图及断开。另跑连接首页、原创作中心列表与分隔条选例。会话视图 28 项及远端附件、草稿和队列选例 7 项通过，数字含初始化及清理。两项旧附件测试原先仍找旧图像控件和 Markdown 下载链接，现验证共享消息行的 pending 状态、历史请求代次、失败后重试与原附件编号。
- 本机 CLI 查找与连接器测试通过。常规套件跳过的隔离 CLI 项另以 run_host_codex_loopback.py 分别验证直接启动、连接已有后台、并发。使用临时目录和回环服务。真实 Release 应用 --smoke 和包内动态库及 helper 的审批用例通过。新程序 SHA-256 为 `20268377fd82469e25a3fcac4bb9b97cb1cceb2e43b761e2971253b30aa5f753`。已安装 /Applications/MaiChat.app 仍为 PID 30352、摘要前缀 `8b3204a660be`，未替换或重启。
- 原始截图和日志在本机 `.cache/agent-rg-1216/`，before.png、run2-remote.png 与 check100.png.remote-draft.png、check150.png.remote-draft.png 用于复核。远端使用隔离设备数据，未跑线上上传、真实跨设备联调或 Windows 新侧栏实机。未发布。

## Windows 共用 ripgrep

内置模块 `f1b377f7c`，主仓库 `2601b3462`，多路径断言修订 `bb6d0f26c`。Windows 本地 Shell 子进程在策略过滤后的 PATH 前放应用目录下的 connector/codex-path，要求存在 rg.exe。官方连接器完整包不变，不复制 rg，不改父进程和系统环境。PowerShell 指定 Application 时可列出多个候选，所以按首项校验命令解析。

Windows 端隔离复跑 Rust 2 项通过。旧 DLL 触发 path order，新 DLL 和 helper 摘要前缀分别为 cd4c0297164b、bb6f2e21ea81。父 PATH 无 rg 和首位已有另一份 rg.exe 时，原生审批执行均首选随包版本，输出 ripgrep 16.0.0 (rev 669cb4c755)，父 PATH 前后一致。未登录、安装或发布。
