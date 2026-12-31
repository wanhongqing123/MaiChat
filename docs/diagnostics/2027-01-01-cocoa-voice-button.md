# Cocoa 语音消息按钮复验

2027-01-01 北京时间 00:51:23 至 00:54:29，macOS 27.2 arm64，Qt 6.12.0 Release。接续 [Windows 验收](2027-01-01-desktop-voice-button.md)。代码 e0ffb10568585b916f5d650f2ce4ae41edd64bdf，检出 b4d34ff2248e5cb0629511da91de5f02f88bfa83。构建前后 MaiChat/desktop 树均为 f2c6924cd4875dac8cac32d4c2ac481befc37993。

## 操作与结果

复用 .cache/mac-local-history-20261209/build，以 Ninja 构建 conversation_message_view_test。运行 bin/conversation_message_view_test，SHA-256 为 ad4358e88b7065e02548c28913501567130a3644552ea16b74f8d60a9b80e509。使用独立的 HOME、CFFIXED_USER_HOME 和 TMPDIR，显式指定 -platform cocoa。用生成的静音 WAV，分别设置 QT_SCALE_FACTOR 为 1、1.5、2.25。每轮含以下五个用例及初始化、清理。

- voiceTimePrecedesBothBubbles 检查收发时间都在气泡左侧，清空后恢复位置正确。
- voiceStripFitsShortAndLongRecordings 检查窄列内 1 秒和 12 秒语音时长不被截断，切换语音时前一条停止。
- inlineVoiceOwnsTheExistingPlayback 点击时长播放，检查跳转、暂停、继续、重绑定、错误重试及离开时的播放器状态。
- warmMetadataDoesNotPauseManuallyResumedVoice 检查迟到的元数据不会暂停手动恢复的播放。
- lateAttachmentValuesKeepTheirRow:voice 检查语音附件迟到后保持消息行。

首次 100% 运行 6 项通过，1 项失败。ConversationMessageViewTest.cpp 第 1629 行，定位到 5.2 秒后等待 positionUs() 达到 5000000，QTest 报告 5000 ms 不足，5500 ms 内条件满足。未延长超时或改动代码。使用原二进制连续复验三轮，每轮三个倍率均为 7/7，零跳过。空闲约半分钟后另起进程只跑该用例，含初始化清理 3/3，用时 1287 ms。首次超时原因未能稳定复现。

逐档查看六张控件截图。收发时间和气泡垂直居中，图标、声波和时长无文字按钮边框，播放时声波已播部分变蓝，暂停后保留进度。三档静止、播放、暂停的整行像素尺寸各自一致，依次为 840×96、1260×144、1890×216。保留 .cache/voice-cocoa-20270101 的测试日志与原始截图供首轮时序问题复查。仅验证 Cocoa 控件与播放状态，未验真机收发或实际音质，未安装或发布。
