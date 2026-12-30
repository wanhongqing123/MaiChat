# FC1 工作站文件卡片验收记录

2026-12-30 凌晨（北京时间），Windows 11 x64，基线 `origin/main` 为 `957351781e15196a607ac4fb9778066c1de3cfb6`。本次实现为 `16baa120085d26ce251b491eedff29ec92aa00fe`。

## 复现与预期

1. 同账号授权后，分别从手机输入和桌面发起一次多文件修改。对同名不同目录的文件各发一个 FC1 progress，桌面使用 desktop-UUID。每个文件应独立收起，桌面只读记录不生成输入、任务或回执。
2. 点击标题行展开修改、新增、删除及重命名。修改展示增删计数、行号、上下文和红删绿增，长行横滚。新增和删除展示原文，保留字面量 +++ 和 @@。改名显示前后路径。拒绝和失败不显示成功计数。
3. 展开其中一个文件后追加消息、刷新历史。展开状态应保持。详情未归档时重新展开重试，换授权或响应五元组不匹配时不得使用旧正文。旧 remote-im-diff-*.html 跟随普通 HTML 附件预览和完整性检查。
4. 合并公共层后，需用真实工作站验证上述收发、详情响应、历史回放及断线重连。

## 定位和处理

原有工具按相邻步骤分组，详情读取依赖本地输入和命令字段。桌面发布的步骤没有对应输入，旧 HTML 预览还按文件名创建专用界面。Qt 和 Android 现在把已发布文件单独投影，按授权查询 device/grant/session/turn/item，区分 content 与 command/output。路径仅作文本展示。文件详情在展开时读取，归档由源端负责。没有 file 的旧工具保留原有路径。

## 验证和边界

- Windows MSVC Release，Qt 6.12.0，产品版本 7.1.21。复用 r311 构建，核对提交、Qt 补丁及 Codex 固定版本。main_window_layout_test 在 100% 和 150% 各通过 8 项，覆盖文件卡片、只读正文、会话、历史和路由。file_preview_dialog_test 通过 20 项。以上包含 Qt 初始化和清理。截图检查通过。
- 运行库检查覆盖 38 个二进制文件和 504 个 PE 导入项。打包目录和 ZIP 解压目录的 134 个文件逐一比对一致，核对 46 个连接器文件。限系统 PATH 运行两次 `--smoke`，进程 48528 和 47084 均从各自目录加载 WebRTC 并返回 0。未替换现装程序。
- 本地验收用 `MaiChat-win64-v7.1.21-20261230-16baa1200.zip`，SHA-256 为 `465c1016329a7e0a54fe52d7ec887ac3295c392423315f5acea08556e943e4e4`。主程序 SHA-256 为 `3df4733b5e5d01b4a5786347e9b692eba9ca7e8fd071dc9a29a0db7fe4811303`。构建记录和截图在本机 `.cache/fc1-1230/` 的 verification.json、run3 和 mobile 目录中。
- Android 使用 JBR 17 运行离线 `:app:testDebugUnitTest --tests "*Studio*" --tests "*RemoteIMGitDiffDisplayPolicyTest"`。Windows 上缩短临时目录后 SQLite 可恢复详情。JUnit/Robolectric 通过 46 项，未启用 MAICHAT_STUDIO_LOOPBACK，跳过 1 项本地模拟名册测试。覆盖按需读取、缓存恢复、非法路径及回包、历史更新、独立展开和附件完整性。未运行模拟器，未安装或验证 Android 真机。
- 本次未改服务端和公共 C++。基线中的 mai_studio_command_card 仍只接受命令并拒绝 desktop- 前缀。Qt 文件卡片测试直接输入约定的工具卡数据。真实 FC1 链路需合入 mac-maichat 的 mai_studio_merge 输出 item.file 及详情校验输出 item.content、item.truncated，允许查询已发布的桌面文件。未验 macOS 和跨端端到端。

## 补充验收 · 按动作区分文件变更和文件发送

2026-12-30 01:44 至 01:51（北京时间），沿用原分工和基线。补充实现提交 `6b47f45e049f9cd0f900328563c8cd3325948a3c`。

- 复现时先向授权会话投递 Login.swift 的 FC1 步骤，然后发送同名文件，另发仓库已有的 Existing.cpp、旧 HTML 报告。附件说明中包含变更卡片 JSON，重送相同的消息 ID，最后从历史恢复。预期只出现一张变更卡片和三份普通附件。重送相同消息不重复展示，展开状态不变。
- 修复前，Qt 两档缩放均复现桌面回合附件等待不存在的输入、历史中只有图片。Android 同名发送后只有一行，恢复三次编辑及两份附件只显示三行。手机发起的会话在历史与实时记录各有一个动作时也会漏行。
- 客户端只把结构化 fileChange 步骤展示为文件变更。桌面发布的附件按独立消息处理，允许在同一个 desktop-UUID 下发送。历史恢复同时接收普通文件和图片。Android 在合并显示时按回合和步骤 ID 保留变更，按附件消息 ID 保留发送。原有授权、文件元数据和完整性检查继续生效。
- Windows 11 x64，Qt 6.12.0。100% 和 150% 各通过 10 项，文件预览通过 20 项，含初始化及清理。studioAttachmentsStaySeparateFromChanges 从约定格式的缓存卡片起步，投递附件走客户端接收、下载和重投流程。Android 离线测试通过 48 项，跳过原有的 1 项名册测试。公共层、跨端在线和实机验收边界同上。
- 更新后的本地验收包 `MaiChat-win64-v7.1.21-20261230-6b47f45e0.zip`，SHA-256 为 `3c9227123b4e1417e2bbc67ea3dab8df3bf5bf54bbe9c99638e032775c2d3da3`。主程序 SHA-256 为 `ae6e067c0b18a6f613f277aef5abcc0b6fc94121071ea6f7a3a882e6e04291d0`。打包目录和解压目录的 134 个文件一致，验证了 46 个连接器文件。系统 PATH 下两次启动的进程 8932 和 38788 均加载各自的 WebRTC 并返回 0。复测记录位于本机 `.cache/fc1-1230/run6` 和 `verification2.json`。

## 实包历史回放（公共层合入前）

2026-12-30 01:52 至 02:01（北京时间）。客户端提交 `6b47f45e0`，回放测试提交 `e648c53a7`。客户端和本机合并候选 `79e33ebc5` 使用的公共层仍与 `origin/main` 的 `957351781` 相同。本轮只补充测试和记录。

1. 用测试账号从本地 WSS 留存一页包含新增、输入、修改、改名和删除的历史。将环境变量 `MAICHAT_FC1_HISTORY` 指向归档 JSON 的绝对路径。样本来自 Windows 候选实包的 Codex 操作，SHA-256 为 `f3629880cf3a3f66cea66f3d511d8d18fa04c957cb8b0e5cc7bd26c043962644`。样本及账号字段不进仓库。
2. Android 运行 `:app:testDebugUnitTest --tests "*StudioChannelTest.replayFileChangeHistory"`。测试用本地有效授权回放原始页面，检查 1 条输入和 4 条独立步骤、顺序和正文，逐张点击标题并验证其他卡片未收起。JBR 17、Robolectric API 34 通过，详情补查与发送都是 0 次。含此次回放的 Studio 和旧附件筛选用例共通过 49 项，另跳过 1 项名册测试。未装机。
3. Windows 11 Qt 6.12.0 MSVC Release 运行 `main_window_layout_test studioFileArchive`。presentation 用归档字段按已约定的工具卡结构渲染，四张卡片均可展开。history 用相同页面经 StudioSessions 和公共解析器处理，期望 5 行，实得 1 行，仅有输入。两项可分别执行。截图已核对，位于本机 `.cache/fc1-1230/mobile/file-history.png` 和 `.cache/fc1-1230/real1/fc1-presentation.png`。
4. 单独编译公共层调用 mai_studio_merge，四条原始工具步骤全部被拒绝。只在内存中移除各自的 parts[0].file，四条均被接受。MaiConversationWire.cpp 的 decode 尚未读取该字段，project 与原消息不相等时拒绝解析。另需公共层在 mai_studio_command_card 中支持文件正文及已发布的桌面回合。客户端保持原授权校验，没有过滤字段或使用备用解析器。合入公共层后用同一份原始页面复测 history，要求 5 行、详情匹配且可展开。

## 合入公共层后复测

2026-12-30 02:02 起（北京时间），本机候选版本 `233754420eb07d9e621db78b69d193e2ec33e8fa` 已同步 Mac 的 `a9ddfb7d3`。上节的 Qt 历史解析问题在该候选版中已解决。仅测试目标使用本客户端的 `e648c53a7` 和 `01dd61fb8` 回放用例，产品源码与候选版一致。

- 在 Windows 11 上重跑未修改的测试账号归档。Qt 完整历史路径返回 5 行，保留输入和新增、修改、改名、删除四张卡片，各行身份、文件摘要、正文和截断位匹配。四卡展开截图与展示层对照逐字节相同，见本机 `.cache/fc1-1230/real3/fc1-wire.png`。
- 在内存中仅移除第一份详情再回放。未展开时无请求，首次查询返回 404，重试命中真实详情，下一次读取命中缓存，总共只发起两次详情查询。独立调用公共层时四份原始详情均可读取，逐个改动 device、grant、session、turn、item 的 20 份错误回包均被拒绝。
- Qt 工作站回归在 100% 和 150% 下各通过 10 项，文件预览通过 20 项。对照与历史回放合计通过 4 项，包含初始化和清理。Android 产品源码与此前回放版本一致。原始样本来自真实工作站，读取响应由本地测试提供，未进行两台实机之间的在线收发或 macOS 验收。
- Windows 验收包 `MaiChat-win64-v7.1.21-20261230-233754420.zip` 的 SHA-256 为 `246cc0828e22c42217e9d4e9e69c9753f37931938cc7e2fdafbc1426253c771d`。主程序 SHA-256 为 `3b230a85889de4598d5b0c094fb099b8b45c1517aa5b2df86e43ff8c08912eab`。打包目录和解压目录的 134 个文件一致，核验 46 个连接器文件。进程 5592 和 55224 均从各自目录加载 WebRTC，限系统 PATH 启动检查返回 0。未安装或发布。
