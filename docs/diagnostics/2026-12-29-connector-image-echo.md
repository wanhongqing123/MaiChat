# 连接器图片在回执后变成文字

2026-12-29 18:17–18:25 北京时间，Mac arm64，macOS 27.2，Qt 6.12。基线 0c4db068d，修复 a9347b2b6。

在连接器本机或远端会话发送纯图片或图文，观察发送预览、执行状态、回复和重开历史。预期同一消息保留图片和配文。现场两种入口在确认后均出现文字占位。

使用 run_connector_session_sync.cjs 的同账号回环，原实现通过模型输入 PNG 检查，随后 liveImage 断言失败。HostCodexSource 把图片拼进正文，resolve 在给模型组装数据后跳过了显示引用，连接器单独投递的回执又未经过创作中心的附件还原。原历史测试要求出现占位文字。

实时和历史共用图片投影，按会话缓存内联图片，拒绝从对话读取任意本机路径。远端与创作中心共用 rememberInput，按确认消息 ID 还原附件，更新已排队的消息。无原附件引用的跨端本机图片仍仅同步数量。已丢失引用的旧远端记录未回填。

复用 .cache/mac-local-history-20261209/build，开发 MaiChat.app 主程序 SHA-256 为 bc7444f9238559bf130da02b40f1babd7e7fe9fc1984151158c9d048ecb7db30，--smoke 返回 0。Cocoa connectorImageEcho 用两张同内容图片，查看回复后和重开历史截图，两个图片行均保留。WSS 同账号纯图、图文、图文与文件三组通过，逐项比较原编号、配文、完整回复。混发原断言误匹配 application/octet-stream，改为按字段比较。会话视图 6/6，连接器 9/9，远端面板 offscreen 5/5，含初始化和清理。

使用模拟宿主和本地服务，未连接真实 Windows 或付费模型。/Applications/MaiChat.app 仍为 7.1.21，PID 67687，未替换、发布或推送。
