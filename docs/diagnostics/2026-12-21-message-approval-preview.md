# 桌面发送审批的正文显示

2026-12-21 16:20 至 16:47，macOS arm64，源码基线 0cf38907b。操作为打开创作会话，让工具向模拟收件人发一条多行中文消息。审批前应看清接收方和完整原文，保留一次性同意和拒绝，正文不出现协议字段、转义换行或查看参数入口。

初始 ConversationMessageView 直接把描述交给纯文本框。接入真实 Codex 动态库的桌面测试还复现了本地化审批标题紧接工具名的情况。现在文本、回复和附件按已知字段生成纯文本预览，保留原始换行和路径。格式异常时阻止同意，其他类型的审批按原方式呈现。没有更改工具调用、审批目标或权限策略。

复用 mac-local-history-20261209 的 Qt Release 构建，隔离 HOME 和 TMPDIR，实际 offscreen 控件截图已复核。conversation_message_view_test 定向 9 项、conversation_source_view_test 定向 4 项、desktop_codex_host_tools_test 加载应用内 Codex 动态库的模拟发送 3 项通过，含初始化和清理。未向截图内的联系人发送消息，未替换运行中的应用。Windows 未在本机验证。
