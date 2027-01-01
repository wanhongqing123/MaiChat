# 腾讯撤回的 Mac 回归及 iOS 视频补全

2027-01-01 北京时间。桌面产品提交 af036bb807c3c46f3236582eefb5449ad3b9ea06，desktop 树 f2a890104c8dcf9376897c6006978a3dafd86843，已包含 84f38e79d 的引用更新。Windows 和 Android 记录见 [腾讯撤回](2027-01-01-tencent-im-recall.md)。

## macOS Cocoa

使用 macOS 27.2 arm64，Qt 6.12 Release。复用 mac-local-history-20261209/build，独立 HOME、CFFIXED_USER_HOME 和 TMPDIR。连接器使用同源 host_codex_connector_test 替身。下列 Qt 计数含初始化和清理。

- 模拟已发送的好友消息，右键选择撤回。回执前必须保留原文，成功后消息气泡及左侧摘要显示“消息已撤回”，重复回调不增加行。tencentRecallOnlyAfterAcknowledgement 在 100%、150%、225% 的 Cocoa 窗口各 3/3。核看三组菜单和结果截图，撤回在转发下方，文字、图标及分隔线无重叠。截图保存在 .cache/ios-recall-0101/qt/shots。
- tim_sdk_remote_im_client_test 57/57，含 recallResolvesTheOriginalSdkObjectAndRejectsOldLogins。核对原对象、群聊、失败、切换登录后过期的查询和回调。local_message_database_test 43/43，含 recallReplacesAllElementsInOnlyOneRoom，检查数据库重开、多元素、相似编号、引用和跨会话隔离。remote_im_application_test 88/88。
- 主窗口引用和上下文菜单 10/10，来源与连接器引用 7/7。消息行 Cocoa 69 通过，跳过隔离剪贴板和 Windows 专属截图。隔离剪贴板另以 offscreen 验证通过。
- 15:02:44 构建目录 MaiChat.app 主程序 SHA-256 为 ef46ca9320030dab7bb70b64d18d7fa136d9b9b5c2ea63d0d48ba31ce5d0e1a2。腾讯和 MaiIM 配置分别以 PID 73520、73554 运行 --smoke，退出码均为 0。现有依赖的最低系统版本和字体回退警告仍在。使用本地数据库与 SDK 测试替身，未用真实账号收发或撤回。

## iOS

- 用测试账号标识生成一条视频，落库后撤回并重开数据库。构造新的 MasterChatState，按原 ID 补送视频、封面及配文。原 168160d61 的内存撤回集合在重载后为空，旧实现会重新赋值视频和配文。testReopenedRecallRejectsLateVideoAndCaption 修复前 4 条断言失败。现在只有同一发送者、同一条收到的私聊视频才能补全附件。重测保留原 ID、原位置、撤回正文，无附件及配文。正常渐进视频的封面补全也通过。
- 腾讯菜单复用私聊和群聊资格判断，检查原发送时间。负数和 120.001 秒均不显示，0 和 120 秒均可显示。弹窗打开后若已过期，点击时重新校验并提示。MaiIM 保持原有服务端判断。两种会话边界测试修复前共 4 条断言失败，修复后与视频、历史等合计 22 项定向 XCTest 全部通过。测试方式见 [菜单及持久化](2027-01-01-ios-im-recall-menu.md)。
- 15:04:22 真机目标 Release 7.1.4（406）构建、推送预检和代码签名校验通过。主程序 SHA-256 为 c7f3744bf2bfe8826fd1eb2dc1253922c26bba9ddc7b3d1654f15d50e6553bc8。只构建并保留在既有 DerivedData 中，未安装、未发布、未改 v7.1.27 标签。已移除测试程序副本和临时签名配置。
