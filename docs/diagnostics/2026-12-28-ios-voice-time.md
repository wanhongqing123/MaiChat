# iOS 语音时间移到气泡外

2026-12-28 北京时间 19:38 起。基线 20f835128，代码和回归用例 3317a9aa3。

## 复现与预期

在工作站会话按住发语音，松开发送一秒语音，观察时间和声波。再对照收到的语音和不同时长的发出语音，点按播放、切换会话并返回。预期时间位于气泡外靠会话中间一侧，和气泡垂直居中，播放和暂停保持位置与触控范围。

iOS 26.5 模拟器用 MaiChat Debug 运行 `--ai-ui-test --im-voice-hold-ui-test --voice-bubble-widths`。旧版的 2 秒接收、4 秒及 7 秒发送都把时间画在灰色背景右下角。共用 ConversationMessageView 先用 MarkdownTrailingDate 在播放按钮旁按底部对齐追加时间，再给整行加了背景。

## 修复与回归

语音时间移到背景外，与气泡同级。发出在左，收到在右，复用原时间字符串和次要文字样式，去掉用于分隔正文的圆点。普通 IM、工作站和创作中心共用该渲染器。未修改语音文件、播放控制、消息数据或其他类型的时间排版。

模拟器运行 MaiChatUITests/AIAssistantUITests 下列三项，3/3 通过。使用本地合成录音和双向消息夹具，查看了测试录屏和截图。

- testVoiceBubbleWidths 验证收发方向、时间与按钮边缘分离、中线偏差不超过 1 pt、播放区域高度和时长宽度。
- testVoiceMessageHoldSlideAndDuration 验证滑动取消、1 秒语音发出、播放和转写草稿。
- testSharedAudioPausesAcrossOwnerAndResumesWithoutWarmReset 验证切换会话暂停、手动恢复和播放位置。

未做两个真实账号间的收发或其他平台实机测试。

19:41 已构建并校验签名的 iOS 7.1.4（373）Release 已由 374 替代，旧包已清理。主程序 SHA-256 为 5f92dd46404916310dcd9c875809ab6287cd90f1f4cd8c8d65a89095fc608df4。此次未覆盖手机上的 372，未验证 373 的真机运行。

## 最终要求与桌面复核

19:45 至 19:49，按后续明确要求，31044f4bb 将 iOS 和 Win/Mac Qt 收发时间都放在气泡左外侧并居中，取代上述初版方向。回看 373 录屏可见接收时间原在右侧，桌面旧版新增回归用例实测时间控件的父级为发送气泡。Qt 改用同行左侧独立标签，清除和恢复时间时重新计宽。保留消息方向、时长、播放和其他附件排版。

- 重新运行前述 iOS 三项，3/3 通过，已核对收发截图和录屏。
- macOS 27.2 arm64 Qt 6.12.0 的 conversation_message_view_test 共 69 通过，0 失败，跳过一项仅 Windows 的文件引用截图。查看了收发语音控件截图，清空、恢复时间均通过。重编的 bin/麦作.app 7.1.18 隔离 --smoke 退出 0。未覆盖现装，未在 Windows 上实测。
- services/auth 下 node --test studio.test.js 25/25 通过。Studio 语音通过 attachment 与 input 一起发送。其他同账号有效登录通过 sync_inputs 获取 projection 副本，核对目标授权，按同一附件下载并保存为己方消息。桌面副本时间取接收时刻。副本仅供展示，不执行。另核对 MaiStudio maistudio-v7.0.6 的 studio.ts 与 mailbox.ts，本机编辑并发起的任务仅通过 desktopText 同步完成的公开 AI 正文，不镜像编辑框输入。未读取线上用户数据。

iOS 7.1.4（374）Release 已签名并通过校验，保存在 .cache/voice-clock-1228/phone/signed374/MaiChat.app 供后续安装。主程序 SHA-256 为 8a5f46416b7f836a63031ada8f941f8a8ca7ad6167a6172e70e99857b3f629e0。未覆盖真机 372。
