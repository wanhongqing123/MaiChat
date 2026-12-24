# MaiStudio 好友的名称

2026-12-24 15:49–15:55，北京时间。实现 `24bd63904`，基线 `2fc9554ec`。打开好友列表，查看同一账号授权的多台电脑，点进各自的会话列表。原来两处将 MaiStudio 写死为前缀。现读取扫码主账号昵称，去掉两端空白，未设置则与 MaiStudio 侧栏一致使用公开账号 ID。只替换前缀，保留设备名、同名消歧与平台图标。设备 IM 身份和会话的存储键不包含昵称。

主账号可在 MaiChat「我的 → 个人资料 → 昵称」修改，仍由原账号服务同步到腾讯 IM。未新增每台设备独立昵称、接口或协议。界面样例注入本机测试昵称，未修改实际用户资料。

- macOS 27.2 arm64，Qt 6.12.0 本机开发构建，复用原 Release 缓存，关闭 OpenCV 和人像。7.1.11 --smoke 退出 0，PID 7701，SHA-256 `86eb645f325ddee14b401b5170b5a88eb4ca3c03db05811c4d99e1022a75a05a`。主窗 24 项通过，覆盖替换昵称、空白昵称回退、两种平台的编号、目录、草稿与消息恢复。离屏 100%、150%、200% 以及两组 IM CTest 通过。
- iOS 26.5 模拟器，Swift 收件箱验证改名、空白回退、同名与编号，DesktopLoginUITests/testStudioLoopbackScanner 验证四台电脑的好友名称、会话页和重启路径。最后一轮 82.658 秒通过，PID 7673、7717、7935。安装副本和构建的 MaiChat.debug.dylib SHA-256 均为 `8b3a979e52d283cdfc192feaddddcf4278d6950e42a034a165cced0dda4bab8b`。
- 截图留在本机 .cache/studio-nickname-1224/screens 供核对。未验证 Windows、iPhone 真机和线上账号资料同步，未发布。
