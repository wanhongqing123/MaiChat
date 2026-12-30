# Windows 创作中心图文气泡

2026-12-30 15:45 至 15:58（北京时间），Windows 11 x64，MSVC Release，Qt 6.12.0。基线 `a60e457acc30fe13cd5dc58541ad808c09faa3aa`，修复 `9c5ce5abe2f7f5b60d2c349471c502fe7b543b7f`，桌面树 `49bf73146925f0c083d35d3ed37a80cae9657e03`。

## 复现和预期

创作中心同一次输入里添加一张横图和一句文字，按一次回车。对照普通 IM，预览、回执及重开会话均应显示一个右侧气泡，配文在上，时间紧跟配文。分两次发送时各自独立。

## 证据和修复

在隔离桌面用合成图片和模拟来源运行真实 Qt 消息控件。旧版一次提交只有一条命令，三个本机来源及远端预览的单图配文断言均得到两行。普通 IM 将完整的图文交给 ConversationMessageView，ConversationSourceView 的预览及历史按片段建行，RemoteAgentPanel 又在图片前单独输出文字。旧的多图测试也把配文算成独立行。

同一条发出消息内，ConversationImageGroup 将一段配文交给首张可显示图片。其余图片保留各自的预览及操作，只显示一次配文和时间。图片引用只接受来源已准备好的资源。图片未就绪时单独显示文字，补齐时使用原位置。补测曾复现晚到的图文跑到下一条消息之后，现以相同文字、相同时间、不同消息 ID 验证顺序。普通 IM 的附件占位判断由同一控件提供。没有修改传输、存储或相邻消息的分组。

## 验证范围

- Windows 原生 100%、150%、225% 三档，本机定向测试每档 10/10，远端每档 5/5。核看发送中、失败和成功的原生截图。测试覆盖发送中、失败、恢复草稿、成功、重开历史、单图无文字、两图带配文和远端先收到正文再收到回执。
- 八组完整回归的 Qt 统计为 264 通过，0 失败。来源视图 63，远端附件 15，协议 8，消息视图 69，创作中心共用行 21，宿主绑定 6，会话 32，工具详情 50。消息视图另一个原生文件引用截图用例在未设输出路径时跳过，单独设置路径运行 3/3。远端测试程序提示缺少五个操作图标资源，应用程序已核对包含对应资源名。
- Windows Release 部署检查通过，共 38 个二进制文件、504 项导入及 Qt 插件。ZIP 和解压目录逐文件核对，使用系统 PATH 对暂存和重新解压的程序分别执行启动冒烟。未安装、未发布，未读写真实会话，未调用实际模型。Mac 需在对应平台另验。
- 本次验证用临时 ZIP `MaiChat-win64-v7.1.23-20261230-9c5ce5abe.zip` 共 524225014 字节，SHA-256 `53392b0877293850ae04834be8f7976ab142a86f930528ea2dd4f6b3da2ede4b`。核对 137 个文件及 46 项连接器文件。maichat.exe 的 SHA-256 为 `47cbd5ef76c66557de5a594443814e2d29d4f7fbaf5287f3a53e31a7fe0d5591`，启动进程分别为 51920 和 46528，均从各自目录加载 WebRTC 并以 0 退出。验证后清理临时分发目录，保留统计与合成截图。

## macOS 复验

2026-12-30 15:59 至 16:02（北京时间），同步到 `f67805a0e`，复核包含 `9c5ce5abe`，desktop 树与 Windows 上述记录一致。macOS 27.2 arm64、Qt 6.12.0 Release，复用 `.cache/mac-local-history-20261209/build` 重新编译并从 bin 运行两个测试程序。

- Cocoa 和 offscreen 分别执行以下五项。conversation_source_view_test 中 imageEchoBeforeReceipt、captionedImagesKeepNewDraftAndScope 和 lateImageKeepsOriginalMessagePosition 每轮合计 10/10，remote_composer_attachment_test 中 outgoingImageUsesLocalPreviewUntilReceipt 和 imageRetryAndEarlyPushKeepOneMessage 每轮合计 5/5。含参数化样本、初始化和清理，均无跳过。
- 检查原生截图，MaiAgent、Codex 和 host-codex 的配文、时间与图片在同一个右侧气泡。Codex 发送中、失败和确认后三个阶段均未拆泡，失败标记在右侧，确认后保留下一条草稿。远端失败截图同泡且保留新草稿。多图配文只出现在首图、晚到图片保留原位置、独立消息不合并及提前推送后重试不重复由自动断言核对。
- 两个程序全量回归，Cocoa 分别通过 61 和 15，0 失败。前者两项剪贴板用例按代码要求仅在 offscreen 执行。offscreen 分别通过 63 和 15，包含上述两项，无失败或跳过。
- 远端测试程序同样报告 5 个 SVG 资源无法加载。核对 resources/resources.qrc 中对应别名与源文件均存在。测试截图不作为正式应用图标验收。链接器仍提示部分本机依赖的最低系统版本高于 14.4。使用合成图片及模拟来源，未连接真实服务、调用模型、安装、替换运行中应用或发布。
