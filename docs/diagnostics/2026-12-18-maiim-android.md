# Android 双向接入 MaiIM Session

2026-12-18，北京时间。基线 `2be18ad51`，实现 `1019ee3fe`。验证使用 macOS 上的 Android API 34 ARM64 临时模拟器和本地 WSS 服务。

## 操作和预期

1. 在 Android 创作中心打开同账号 Mac 的会话，读到历史后发送文本。对端收到一次输入，手机收到正式消息和增量。批准一个请求并停止原轮次，两次都须有宿主执行回执。
2. 手机创建 Mac 会话，Mac 也能在空白手机上创建第一个会话。让 Mac 发送文字给 Android，首次提交接收回执时断开连接。重连后提交原回执，重复请求返回同一条正式消息，模型只执行一次。
3. 在手机会话连续触发两轮需要审批的工具请求。Mac 在第一轮拒绝审批，在第二轮停止指定轮次。手机两次均须清除对应审批，恢复空闲。
4. 切换会话、离线再上线，旧请求不能覆盖当前图片或草稿，重试按钮跟随在线状态变化。历史迟到时保持工具终态。

## 定位及修改

原 Android 已编入共享传输，但未声明新能力，业务仍走旧信箱。现复用共享 C++ 的二进制协商、目录心跳、最近页缓存、增量与操作恢复。Java 侧按目标能力发送输入、控制与操作，确认时核对发起登录、原目标和请求身份。新控制缺少能力时提示升级。普通输入和其他操作保留未升级设备的兼容路径。腾讯 IM 好友通道未改动。

原问题回答用轮次号核对收据，原问题号用例复现失败，改为核对问题号。变更到达时唤醒发布线程，消除空闲时至多一秒的轮询等待。未测公网时延。

扩展测试中基线与第一次改动后出现相同的 12 项抽屉用例失败。补齐模拟状态的账号代次，等待 Markdown 实际渲染并按带时间的正文计数。修复远端图片占位卡片重试范围、重复下载和重新上线后按钮未刷新。双向测试还复现过第二轮停止超时。隔离 Activity 的控制器未绑定进程内原生变更回调，测试期间绑定并在结束时恢复，模拟 Mac 等待正确的轮次出现后才发控制。

## 验证

- Android 项目使用 JDK 17，Gradle 离线参数 `-PmaichatLocalUiAuth=true -PmaichatIsolatedDebug=true -Pandroid.injected.build.abi=arm64-v8a` 构建 `:app:assembleDebug` 和 `:app:assembleDebugAndroidTest`。另单独编译 `:app:buildCMakeDebug[armeabi-v7a]` 通过。32 位未运行。
- 10:26 至 10:27，运行包 `com.kongshang.maichat.isolated`，记录到 PID 17889。构建 APK 与安装后的 base.apk SHA-256 同为 `7ea8e1a555233cfd7a6abe583f26db3e36d7eaec3ce61b93d17aa79f7d90d1c7`，APK v2 验签通过。
- 在 `services/auth` 运行 `MAIIM_ANDROID_FIXTURE=1 node session-sync-ui-fixture.js`，用 adb reverse 将模拟器 18189、18190、18191 映射到本机同端口。在隔离包上运行 `AndroidMaiIMInstrumentedTest`，每次启动全新服务，两轮通过，耗时 21.841 和 17.110 秒。核对了界面录屏和服务端投递次数、模型调用次数、原始消息 ID、控制回执。测试使用本地假账号、模拟 Mac 和测试模型，走真实控制器、JNI、应用内 Agent 与 WSS。
- 同一 APK 运行 `AIAssistantRemoteSessionSyncInstrumentedTest` 和 `MaiSessionSyncSocketInstrumentedTest` 中的 `reconnectWaitsForFreshDevicePresence`、`lifecycleReplyCompletesBeforeMailboxConsumerRuns`，三项通过。
- `:app:testDebugUnitTest` 选择 `*AndroidMaiIMTest`、`*AIAssistant*`、`*SessionSyncPayloadAssemblerTest`、`*MessageRow*`，351 项通过，无跳过。服务端 `node --test` 282 项通过。
- 有序附件、引用、问题回答、任务和部分操作仅验证了参数路由或回执契约。未进行真实设备间附件、真实好友、平板或四端公网验收。没有发布正式 APK、部署服务或替换用户设备上的程序。临时模拟器、测试工作区及录屏在验收结束后清理。
