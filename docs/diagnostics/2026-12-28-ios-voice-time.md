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

19:41 已构建并校验签名的 iOS 7.1.4（373）Release 保存在本机 .cache/voice-clock-1228/phone/signed373/MaiChat.app，供后续覆盖安装使用。主程序 SHA-256 为 5f92dd46404916310dcd9c875809ab6287cd90f1f4cd8c8d65a89095fc608df4。此次未覆盖手机上的 372，未验证 373 的真机运行。
