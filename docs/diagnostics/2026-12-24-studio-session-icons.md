# MaiStudio 工作站会话图标

北京时间 2026-12-24 17:25–17:30。基线 `450f3087c`，本地实现 `c224a63a4`。

## 复现与约定

好友列表点选一台已授权、在线的电脑，打开会话列表，再刷新、改名和切到另一台电脑。旧版 Qt 所有会话共用终端符号，iPhone 只有标题。预期每行显示与 MaiStudio 一致的彩色机器人，改名或调序后颜色不变，原来的设备头像、未读计数、草稿和点击行为不变。

核对相邻仓库 electron/studio/mailbox.ts，list 遍历该账号、安装下的 threads，按会话逐条回复并发送 end。范围是该工作站当前 MaiStudio 账号的目录，未过滤到当前项目。离线不能保证取回最新目录。会话图标使用 src/studio/index.tsx 的 Avatar 规则，按原始会话 ID 选择六种配色之一。颜色可重复，不能当作路由依据。Qt 与 SwiftUI 共用 MaiChat/Presentation/MaiStudioSessionIcon.h，无需新增腾讯消息字段。保留原有列表排序。

## 验证

- 用 6 个样例 ID 和 1000 个测试 UUID 对比桌面端规则与共享代码，前景和背景颜色均一致。
- macOS 27.2 arm64，Qt 6.12.0，复用关闭 OpenCV 与人像组件的本机开发构建。首次新增测试传入常量列表项导致 Qt 类型错误，修正后主窗 24 项通过。六个图标底色不同，刷新并重命名后按会话比较渲染图相同。离屏 100%、150%、200% 以及两组 IM CTest 通过。7.1.11 隔离 --smoke PID 34185，退出 0，主程序 SHA-256 为 `6451f6baa9131b88b4e276924e397ff056b46c6b21723e3295df18ec825fed01`。
- iOS 26.5 模拟器 Debug，DesktopLoginUITests/testStudioLoopbackScanner 80.131 秒通过，PID 33852、33909、34203。核对六个会话、双设备切换、重启恢复和文件预览。安装副本与本地 MaiChat.debug.dylib SHA-256 均为 `8a587516e9d7d9d6954484488e1e5cef4daefa5a2e4b0e287b137f8cc676a113`。
- 已检查并回传 Mac 与 iPhone 模拟器的会话列表截图。保留本机 .cache/studio-session-icon-1224/screens 供复核。使用模拟设备和消息，未做真实腾讯、Windows 或 iPhone 真机验收，未发布。
