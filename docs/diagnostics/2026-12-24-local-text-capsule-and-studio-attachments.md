# 本地时光胶囊与 Studio 文件回环

2026-12-24 北京时间，macOS 27.2 arm64，基线 `a3d1d5f9e`。Studio 附件 `dead2a10b`，时光胶囊 `5e0704a94`。本地开发验证，不发布。

## 本地文字恢复

1. 进入创作中心或本机连接器的会话。准备一问一答、流式更新与工具事件，清空当前对话。iPhone 重启 App 后回到原会话。预期正文区域已经清空。
2. 打开右上角「…」中的「时光胶囊」。最近 3000 条本机会话文本按新到旧显示，多选后按时间顺序追加至已有草稿。用户确认发送前不调用模型。完整删除会话与清空上下文是不同操作。
3. 本机独立文件 `MaiChatTextCapsule.sqlite` 使用账号、后端、会话和消息 ID 作为唯一键。手机在账号工作区下随本地消息快照、增量和历史页写入，桌面从本机 CodexAgent 投影和 host-codex 来源事件写入。历史补录不覆盖同 ID 的实时文本。只存用户和助手文字以及排序、归属字段，不读好友 IM、远端会话或工具结果。与原生存储分开提交，异常退出前尚未交付的更新无法保证恢复。旧版已清除且从未写入胶囊的内容无法追溯。
4. iOS 26.5 模拟器 Debug，7.1.4（302）。第一次回环没有设置测试工作区的发件账号，模拟服务未收到请求。指定隔离账号后，清空操作删掉了原库记录，时光胶囊仍有两行，但界面仍合并旧的 updatedRootMessages。清空时一并失效分页、问答和增量投影。重启后第一次多选只选中了一行，给整行设置点击区域，复测两行均选中。01:26 的 `AIAssistantUITests/testLocalTextCapsuleAfterClear` 通过（23.729 秒，PID 56247、56315）。检查截图和输入框，临时回环服务仅接到一次初始 POST。构建目录 .cache/ios-current 与模拟器安装的 MaiChat.debug.dylib 摘要相同，SHA-256 为 `e14948e980ff16023480b5ef5645f6809eb7d54e9f1a0a13b524913c6b689385169b7d54e559147fa2`。重跑时给测试进程的 MAICHAT_CAPSULE_TEST_PORT 指定独立本机端口，使用返回 Capsule Answer 的 Responses 回环（output_text.delta 和 completed），不需要真实模型。
5. Qt 6.12.0 Release 使用 .cache/mac-local-history-20261209/build。补齐现有 mai_sqlite 链接依赖。首次测试等待 future 时提前执行了读取，绕过前面的删除。改由同一个串行任务队列执行写入、删除和基于 QPromise 的读取，保持提交顺序。Cocoa 的 localCapsuleSurvivesClear 按 codex 和 host-codex 两种身份验证清空后导入、旧历史不覆盖更新、去重、会话与账号隔离、排除工具/思考/附件、保留草稿及删除。检查两个弹窗截图。conversation_source_view_test、host_codex_connector_test、conversation_protocol_integration_test、desktop_codex_runtime_test、desktop_codex_host_tools_test 五组 CTest 通过。隔离连接器测试库验证了用户和助手两种来源。主程序 --smoke 报告 7.1.11，PID 54055，退出 0，SHA-256 为 `2ea9cd0e950ea68bd9f2031ca72a5a24755a3e395020902081f9bb37b1aedae3`。没有替换现用程序。原 GitHub 7.1.11 发布资产未改动。

## Studio 附件与 Swift 联调

在手机的 Studio 会话选择原图或文件，检查草稿名称与大小，发送后由同设备同会话回传。期望接收的多个附件与任务终态互不覆盖，允许无 replyTo 的主动分享。预览使用 Quick Look，保存使用系统文件导出器的复制模式。单份限制 1 至 20971520 字节，图片允许 PNG、JPEG、GIF、WebP。Studio 只发原生文件元素，cloudCustomData 使用 multi-ai-code v2，内嵌 maistudio.session v1，总计最多 1000 UTF-8 字节。普通 IM 的可选描述不影响未带字段的旧消息与原生发送限额。

- Swift 测试入口为 `MaiChat/ios/MaiChat/MaiChat/IM/StudioSessionFrame.swift` 内的 `StudioAttachment(kind:name:size:)`、`StudioFileEnvelope.input(device:session:text:attachment:).encoded()`、`StudioFileEnvelope.decode(_:)`。接收文件元素需额外校验真实 SDK 发件人、单一 C2C 文件元素、名称和长度，下载前先检查设备和会话。错误 Studio 路由不可落入好友历史。解码封装本身不代表发件人获信。
- 在 `MaiChat/ios/MaiChat` 下用 `swiftc -swift-version 6 MaiChat/IM/StudioSessionFrame.swift MaiChat/IM/StudioInbox.swift scripts/test-studio-inbox.swift -o <临时程序>` 编译运行通过。包含原图字节、中文、非法名称、尺寸边界、伪造图片、超长说明、重复帧、错误发送者与任务、同任务多个文件、终态后的附件、无关联分享和普通 v2 字段。与桌面仓库已有的 studio-phone-check.swift 共同编译，file 和 decode-file 两种模式的多行说明回环通过。
- iPhone 模拟器 `DesktopLoginUITests/testStudioLoopbackScanner` 使用本机隔离账号服务、模拟 SDK 收发和自有文件。01:12 的用例通过（37.418 秒，PID 35922、35965），检查了确认页、文本和文件回传截图、两组预览与保存按钮，并触发预览。未在真实相册、系统文件提供商、真实腾讯 IM、真机或 Windows 环境验收。没有向线上发送附件或聊天内容。
