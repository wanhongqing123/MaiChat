# Android 停用好友自动收发与 Windows 复核

2026-12-15 11:35–11:59，Windows 11 x64，MSVC 14.44、Qt 6.12.0，Android NDK 27.3.13750724。仅隔离夹具，无用户账号或发布操作。

## Android

Android 提交 `a1d4546f3193ef41c265b31e4b8ad80c4181519b`，已包含共用移动修复 `9c50b0f2d`。原实现启动时恢复绑定，通过 SDK 入站回调和后台轮询将好友消息交给 Agent，再由绑定专用通道发送回复。删除这条调用链、绑定工具的 Android 控制入口和会话历史导入任务，保留普通 IM 存储、查询、手动发送、Session Sync 和远端工具协议。未迁移或删除旧数据库及个人设置。

1. 在私聊打开加号，预期仅有相册、拍摄、文件、语音输入。修改前 4 项面板用例中 3 项失败。修改后在独立 API 29 x86_64 模拟器中用实际面板、图标及主题源码和临时测试 Activity 核验。截图显示单行四项，逐项点击均回传正确动作。
2. 在隔离偏好中放入旧好友记录，再通过模拟 SDK 收到文本和附件。验证旧设置不被改写、文本入库、元数据先写入再更新同一记录。首轮 SQLite 测试有两个临时路径过长的打开失败，缩短测试数据库名称后同一组通过。
3. 合并共用改动后，24 组 138 项通过。提交后扩大到 38 组 203 项，失败、错误及跳过均为 0，含历史和消息查询、私聊群聊、账号工具、远端工具事件、操作权限、会话同步。androidTest Java 编译与 externalNativeBuildDebug 通过。
4. 两个 ABI 的 libmaichat_agent.so 均无 maichat_session_im_binding、im_session_binding、旧绑定 JNI 和绑定工具工厂标识，普通 IM 发送、上传、消息查询和 MaiRemoteToolEvents 标识仍在。arm64-v8a 的 SHA-256 为 c7afe0db501e7261ea46aa5dd48c7148aeced227a64930c594384045a8e4eaf5，armeabi-v7a 为 c9333b89c3e06e6148e9a0a4fd3d2064d80fc0cc550f09484eae86f6b0766397。
5. 用 NDK 在上述模拟器执行 MaiRemoteToolEventsTest，10 个协议用例通过。另用原生注册表直接检查四个远端会话工具的三种审批声明均关闭，普通 IM 的文字、媒体、回复三项仍有逐次审批声明。独立探针未覆盖任务和云盘的原生执行，最初完整探针缺少对应 x86_64 摘要及媒体依赖。移动端原本不注册本机工作区切换，未按桌面数量推算移动覆盖。

当前无已连接的 Android 真机。模拟器组件测试、协议测试及两架构编译均不等同于 ARM 完整应用真机运行。

## Windows

复用 .cache/r311/build-msvc，设置连接器夹具、原生 DLL 和辅助程序的绝对路径，Qt offscreen、隔离数据与回环服务。以下 Qt 总数包含各自的初始化与清理。

- `b4b0f2987` 停用绑定前，宿主工具 59 项通过。assisted 与 full 各 24 项通过，覆盖当时的 18 个会话工具及越界对照。普通 IM 发送和上传审批用例通过。权限、核心、输入队列、定时任务和移动绑定工具对照进程均退出 0。
- `9c50b0f2d8be70ffb1f43cfcd921043fedb7440c` 停用后，正常构建通过，desktop_codex_host_tools_test 58 项通过。assisted 与 full 各 23 项通过，覆盖剩余 17 个会话工具及越界对照。未再注册好友绑定工具。desktop_session_im_binding_ui_test 的 oldBindingIsInertAndPreserved 通过。main_window_layout_test 的 chatTitleCentersInPaneWithRemoteActions 通过，检查了居中和长标题截图。宿主工具测试程序 SHA-256 为 20561c8bb631708b8a6bd305c796e719af760d2f6f3d89645b1b9a9d8122162d。

本机日志与截图位于 .cache/session-exempt-1215，Android Gradle 回执位于 .cache/android-video-scrub-20261201/exempt15-off-committed.json。
