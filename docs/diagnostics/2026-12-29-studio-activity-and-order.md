# 工作站执行状态和连续追问的显示顺序

2026-12-29，北京时间。Mac 运行现场为 7.1.16，另有 7.1.20。基线 38fb151f7，Qt 修复 81b4da62e。没有停止或覆盖用户现装。测试使用独立账号、工作目录和本地合成数据，未向真实工作站发消息。

## 复现与原因

1. 从通讯录或最近会话打开工作站，发送任务。收到回执和 running 后，应在最新消息下方显示执行阶段和任务总耗时，收到工具、等待确认和最终答复时更新或移除。修改前在 studioSessionsUseOrdinaryComposer 收到回执后找不到执行提示。StudioSessions 已保存状态，MainWindow 只从普通联系人取活动，而且消息未增加时没有刷新提示。
2. 为 12:18 的输入加入 12:24、12:25 的中间回复，另在 12:19、12:20、12:22 连续发送三次追问。按轮序回放时，预期第二行是 12:19 的追问。修改前 studioInterleavesTurnsByMessageTime 的第二行实际为 12:24 的中间回复。工作站把步骤紧跟在所属输入下，侧栏只取最后一轮。原始时间仍在。
3. ChatState 保存普通会话的联系人、选中的会话、消息索引、未读和发送状态。工作站另有安装和授权代次、会话目录、请求回执和分片归属。保留这些边界，把消息时间和同时间戳的稳定比较提取为共用 MessageOrder。输入、语音、附件、正文、工具和最终回复按消息时间排列，步骤在本轮按协议序号分配时间位置，迟到分片不超过终态。显示时不改持久化 ID 和原始时间。列表预览和正文共用投影。
4. 实时状态按房间及请求跟踪，转为 IM 的 RemoteIMActivitySignal，经现有 ConversationActivityLine 绘制。只发送未接收不启动。重复阶段不重计，切换阶段保留任务起点。失败、完成、归档和撤销清除提示，历史不复活执行状态。长答复等待分段和等待授权单独处理。

## 验证

- macOS 27.2 arm64，复用 Qt 6.12.0 Release 目录。主窗口修复前两个定点测试先后失败。修复后含原生 MaiIM listener 与跨端输入副本的定向回归离屏、Cocoa 各 21/21。普通 ChatState 20/20，创作中心 ConversationSourceView 51/51。计数含初始化、清理。工作区同时存在独立的 SDK 及服务诊断改动，未收入本次提交。本地应用构建通过隔离启动检查。核对了回执、工具、继续执行、连续追问及左侧预览截图。
- 创作中心 ConversationSourceView 已复用同一个计时组件。远端 Agent 面板按时间拆分步骤后交错展示。本地及连接器使用各自的事件顺序和同轮快照恢复规则。没有把工作站的排序强加给其他来源。
- Windows 协作者独立检出 81b4da62e，使用 Qt 6.12 和 MSVC x64 Release 编译主程序和主窗测试。核对 38 个二进制及 504 项导入和插件。100% 和 150% 各 5/5，含初始化、清理及 studioInterleavesTurnsByMessageTime、studioSessionsUseOrdinaryComposer、studioMaiIMUsesInstalledRouteAndAck。
- iOS 的 StudioInbox.Turn.publicReplies 在同轮内按步骤保序，StudioViews 将输入、文件和各条回复按日期合并，最近会话也比较各自时间。创作中心 questionDisplayTimeline 展开步骤后按时间排列。工作站与 IM 共用执行提示。独立收件箱脚本此前只编译帧和收件箱，无法链接新增的工作站日志声明。将同一套日志声明从 UIKit 通道文件移到收件箱，未更改日志格式或内容。scripts/test-studio-inbox.sh 重新通过。
- iOS 618bb8852。首次在 iOS 26.5 模拟器比较时，工作站的默认中文标题和普通 IM 英文标题的左起点不同，标题居中、消息和状态行位置一致。测试修正为比较标题中心，保留消息、状态行及键盘前后位置断言。复用 .cache/ios-current 构建后，testStudioProgressFollowsMessageLikeIM 与 testOwnerToolActivityClock 均通过，检查了录屏和截图。未连接 iOS 真机，也未使用生产账号。
- iOS 54d681afe。追加 testStudioFollowUpKeepsEarlierTaskVisible。模拟先发 A、收到 A 的 running、再发 B 及 A 的中间回复。此前正文顺序正确，但只取最后一条未完成输入判断活动，B 未获回执时隐藏了 A 的状态。首次测试在等待执行行处失败。修复后消息和活动都从同一份合并视图读取，在有明确活动的未完成任务中选择最新一项。重新构建，iOS 26.5 模拟器三项 UI 测试通过，截图中 B 在 A 的新回复前，时钟保留在回复下方。
- Android 协作者从 81b4da62e 构建并复现整轮显示、预览时间和活动行问题。代码 13cbdf776，验收 6431b456a，离线测试 64/64、API 29 x86_64 模拟器 5/5，未覆盖 ARM JNI 和真机。见 [Android 验收](2026-12-29-android-studio-follow-ups.md)。核对 22414 字节增量的 SHA-256、前置、提交和树，合并到 c9ffc868d。合并后 Android 树与交接提交一致，Qt、iOS、SDK 及服务树与合并前一致。

上述修复晚于公开的 v7.1.20，未改动原标签、GitHub Release、线上服务或用户安装。
