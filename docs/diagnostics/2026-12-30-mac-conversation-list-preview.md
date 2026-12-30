# Mac 会话列表 Markdown 摘要与 Shell 展开复验

2026-12-30 北京时间 18:03 至 18:09，macOS 27.2 arm64，Qt 6.12.0 Release。复用 .cache/mac-local-history-20261209/build。对照 f3364e38b，列表补丁 7c0ab657b。

## 复现与定位

在消息页左侧查看工作站、普通联系人和群聊最后一条消息。用粗体、行内代码和长链接组合的合成消息，预期摘要显示可见文字，保留链接之后的正文，原消息不变。附件占位和真实文件名不能作为 Markdown 解析。

- 18:03 核对正在运行的 /Applications/MaiChat.app 为 7.1.23，进程于 13:49 启动。v7.1.23 的 StudioSessions 对普通文字和步骤文字直接截取原文。d335cccf0 于 14:38 才将工作站摘要接入 MarkdownDocument::preview。截图所示工作站列表在主线用例中已能正常显示，文件名与配文需要分开处理。
- 在实际 MainWindow 里注入隔离的工作站历史，检查列表、辅助功能描述、好友页工作站会话摘要和原始消息。240 字符链接目标未挤掉正文，摘要为“完成 abc123 记录 已同步”。普通 IM 的附件配文和群聊对照断言仍然失败，前者跳过了解析，后者直接使用 latest.text。
- 列表文字和真实配文统一走 MarkdownDocument::preview，沿用解析缓存和字素截断，复用通知的附件占位判断，保留群附件文件名和待激活提示。仅改变列表展示，没有改聊天正文、存储、未读计数和排序。

## 验证

- Cocoa 对照测试 26 通过、2 失败，修复后 28/28。查看修改前后截图，群聊摘要从包含星号和链接目标变为纯文本，工作站摘要保留链接后的正文。群聊正文原样保留。
- main_window_layout_test 定向扩大回归 Cocoa、offscreen 各 36/36，覆盖工作站历史、输入、目录、附件、分隔条和 Shell。message_notification_test 12/12，markdown_document_test 40/40。统计含初始化清理，无跳过。
- 在 fd33d52da 对应桌面树 99d93dd4ce904f90a705d13cad8699523b994319 和列表修复后分别运行 remoteImShellDisclosureKeepsViewport。Cocoa 单独执行每轮 4/4，历史与贴底共 12 次开合、120 次绘制采样。检查 6 张起始、展开和收起截图，命令行纵坐标分别保持 186 和 447，组标题无偏移。
- 构建目录 bin/MaiChat.app 主程序 SHA-256 为 790e15c5c0b9689563882623a7b8efddd34e32778c530a47c9bce4882eb34f9e，main_window_layout_test 为 df9d6b2db58040b79a63afb72edde877b599d42dce1ddfac659fdd585ccd5b9b。MaiIM 和腾讯 IM 隔离启动 --smoke 均退出 0。链接器仍提示部分本机依赖的最低系统版本高于 14.4。未在 Windows 上运行本次列表补丁，未使用真实聊天、未覆盖运行中的程序、未发布。
