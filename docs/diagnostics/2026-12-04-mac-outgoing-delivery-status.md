# Mac 消费成功回执修复的同源验收

2026-12-04，macOS 27.2 arm64、Qt 6.12 Cocoa。产品源 `a745e69feaa0da46a2fbcd7a858e98a4201a217a`，实际检出 `1963c4ad8`（仅增加 Windows/Android 交付文档）。包含 bbd/a831/c420/f360 标题、媒体、代码复制及箭头祖先。

## 操作与预期

使用正常 MainWindow、RemoteIMApplication 和 ChatState 的自有 Fake IM 数据，分别发送文本/图片，延迟回执观察 Pending，再切换 Sent/Failed。恢复三种状态的文本/图片历史，失败再恢复成功，检查当前消息行及旧对象销毁。成功不得创建状态图标、隐藏占位或额外尾部宽度；失败保留原感叹号，附件日期正常显示。等待真实布局完成，再核对短文、长文和 Markdown 的尺寸及底距，不将最初窄宽度的临时 HFW 当作持续缺陷。

## 源码核对

只有 Failed 返回提示文本，只有非空状态才创建 QLabel；成功路径的 deliveryStatusLabel 指针为空，trailingWidth 不增加24px。附件自己的日期宽度独立保留，业务审批勾选未改。没有修改 MarkdownMessageView 或产品高度逻辑，也没有覆盖 Mac/iOS 既有修改。

## 实际结果

复用 `.cache/remote-tool-cards-20261202/build`，Release、MAICHAT_LOCAL_PREVIEW=OFF、MAICHAT_USE_FAKE_CLIENT=OFF，正常 maichat 及 main_window_layout_test 构建通过。测试本身使用 Fake IM，不要求正常 App 采用 fake 构建。

Cocoa 进程 PID76055，定点 22 passed / 0 failed，退出0。槽为 `rendersSentMessageFromTopWithMetadata`、`outgoingDeliveryIndicatorsFollowStatusTransitions`、`restoredOutgoingDeliveryIndicators`、`outgoingTextBubbleDoesNotReserveUnusedLineWidth`、`markdownBubbleHasCompactBottomSpacing`、`restoredLongMessagesExpandAfterWindowIsShown`。含4种发送状态路径、6种历史首帧、失败对象销毁、文本自然宽、6类 Markdown 底距及长文恢复。

Mac 的稳定几何日志为正文178×26、气泡206×42，正文 HFW26+上下内边距16=42。实际查看稳定成功、发送失败和成功图片三张 Cocoa 全窗截图：成功图标及其空位消失，失败感叹号可见，附件日期保留。没有复现稳定后的额外高度，也没有套用 Windows 的195×26/223×42数值。

测试 EXE SHA256 `560be872af08afb2251c45ba639d02b5851a7d080df919e4a667b30694b0cb05`。正常产品登录窗口 `--smoke` PID76359、退出0；可执行文件182818232字节，SHA256 `a2716f91a3389ca6b3d312ac6e64801428db49010864e891e2e46e99301b2d0b`。未登录真实账号或发起模型请求。完整记录 `.cache/mac-delivery-status-20261204/verification.json`，日志 `native-status.log`、`normal-smoke.log`，图在 `images/`。

## 边界与收口

本记录是 Mac 本端实际验证，不以 Windows/Android 通过结果代替。构建保留既有 FFmpeg/libmp3lame 对象 deployment target 高于14.4的链接警告，不声明macOS14实机兼容性已验。

本轮没有替换用户运行中的 Mac App、没有修改公开5.0.4资产或创建draft。自有临时profile均随测试结束清理，既有构建和小证据保留。iOS c420 已有模拟器验证和签名设备包，真机覆盖安装仍等待 whq 明确授权，此次没有停止或替换其物理App。
