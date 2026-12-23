# iOS 查看电脑 Codex 会话时的工具标题与状态

2026-12-23 12:19–12:32，北京时间。基线 `48f149e4e`，修复 `c61aaf378`。

## 复现和证据

在隔离 iPhone 14 Pro Max 模拟器打开 Windows CodexAgent 远程会话，展开相邻的命令与内置工具，随后在 Mac 连接器样本中展开单次命令。期望 Shell 类成员同名、状态准确、组展开不读取详情。旧版 testRemoteNativeToolRun 验证了组标题和边距但没有验证成员名称，查看原截图可见两行 exec_command。

- MaiCodexConversationProjection 将 CommandExecution 映射为 exec_command，桌面本机行显示 Shell。连接器 HostCodexSource 接收 commandExecution。iOS 原来只转换了后者，前者的内部名称直接进入 ToolRecordHeading。该标签本身无法证明使用了 MaiAgent 或实际多执行了命令。
- DesktopCodexSyncHost 原先把已完成、失败和取消以外的状态都编码为 running，包含等待授权和未知。桌面本机和发送端现共用六态映射，iOS 显示未知状态。无法从用户截图推断最后一项的实际进程状态。
- iOS 保留底层工具与片段 ID，只在电脑会话的展示投影里归并 Shell 别名。同一分类也用于单条命令和组计数。连接器非 Shell 项显示「工具调用」，内嵌会话保留「内置工具调用」。命令原文仍在主动展开成员后读取。

## 验证

- iOS 26.5 模拟器，Debug 应用与已安装的 MaiChat.debug.dylib 摘要相同。核对前后截图和操作录屏。远端原生工具组、连接器命令和设备操作、连接器目录分组共 3 项 UI 测试通过。两种远端命令均显示 Shell；保留 maichat_get_messages 真实名称和状态。展开组 0 次详情请求，展开成员按需读取。检查横竖屏、详情与关闭返回。工具分类、状态优先级、原始身份和分组 4 项核心测试通过。
- macOS Release 隔离启动 PID 38705，版本字段 7.1.9。三组桌面 CTest 通过；三组本机 WSS 夹具通过。未进行 Windows 原生与真实跨机联调，未读取用户会话或发送真实命令。使用合成工具记录，未复现用户原始会话的实际执行序列。
- iOS Release 7.1.4（311）编译与严格签名校验成功，主程序 SHA-256 为 `b6b951e0317c9319405e369ce45e245f85ac94dc1f2250cba206a7c233374aaa`。真机 unavailable，未安装。保留原有构建缓存，清理本次验收产生的临时日志和录屏。没有发布新版本。

## 13:40 真机更新

用户要求安装到 iOS 真机后，已配对的 iPhone 14 Pro Max 恢复可用。核对修复提交 `c61aaf378`、上述 311 产物摘要与签名，使用 devicectl 将原有 7.1.4（310）覆盖安装为 7.1.4（311），未卸载或清除应用数据。13:40:56 回读包版本并确认启动 5 秒后 MaiChat 进程 PID 73972 仍在运行。此次验证覆盖安装与启动，未操作真实远端会话。
