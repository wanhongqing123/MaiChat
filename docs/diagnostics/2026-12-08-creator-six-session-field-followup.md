# Windows 六会话切换反馈：Mac 对照样本与待确认项

2026-12-08。用户 house-iphone 两次反馈 Windows 创作中心六会话来回切换仍卡，截图右侧为长指令和凭据不可用提示。本轮不执行截图内指令、不更改供应商凭据、不触发模型任务。

现有产品已有首批 6 行、分批填充与保留会话视图，并非尚未采用 IM 的分批方式。本轮只增加自有数据诊断行 `long-user-six`，不改 AgentChatPanel 或 MarkdownView 产品代码。需要先核对现场安装版本及完整操作，不能将早先不同压力样本的优化当作此反馈已修。

在 `AgentPanelSessionTest::sessionSwitchRetainsUnchangedRenderedMessages` 增加六会话、长用户指令 + 本地错误提示的样本；由合成文案组成，不含真实任务或凭据。Mac Cocoa 正常 Release 结果：读库 1.495ms，冷切换 54.058ms、首绘 98.339ms，回切 11.484ms、首绘 17.185ms，原视图 retained=1。对照 rich-five 数据读库 94.145ms、冷切换 131.852ms、回切 110.2ms，说明不同消息结构仍可能由存储/投影占主要时间。

阅读调用链发现 warm reconcile 仍会 getMessage(oldest) 与 listMessagesPage(latest40)，随后做指纹/投影比对；但该观测没有证明 Windows 现场瓶颈，不能据此绕过权威消息更新或增加第二套缓存状态。底层是 JSONL 正文 + SQLite 引用索引，不能误当 SQLite 直接存储全部正文。

证据 `.cache/desktop-history-links-20261208/agent_panel_session_test-final.log`，所选两数据行 + init/cleanup 4/0。Mac 内存 helper 返回 -1，不把它记成有效内存测量。已向 house-iphone 请求现场版本/包名，等待回应；Windows 原生 profiling、现场重复切换尚待所属端验证。本记录不宣称此卡顿问题已经修复。
