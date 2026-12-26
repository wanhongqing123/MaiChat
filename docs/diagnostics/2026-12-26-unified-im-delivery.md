# MaiIM 统一消息链路本地验收

北京时间 2026-12-26 18:17 起。初始提交 `845166c11`。开发和验证使用本地合成账号、临时 SQLite、回环 HTTP 和隔离 UI 测试，未修改线上服务、GitHub 或现装应用。

## 现场操作和原有偏差

1. 同账号 iOS 打开工作站的 S3，Mac 也查看 S3。手机发出输入，工作站回结果。预期两端同一条时间线，执行方只入队一次。旧代码按本机待发 ID 关联回复，另一台设备缺少原输入时直接丢弃回复。新增测试在旧实现中未收到本人输入副本。
2. 向同一工作站投递 33 条，令首 32 条未确认。原 poll 固定重复第一页，另一会话的第 33 条无法送达。重扫同一安装后旧输入仍被取回。新增的分页与重授权用例均先失败。
3. 附件已被接纳但发送端丢失响应。原流程重新申请 PUT。加入原请求校验后，服务返回既有收据，不发生第二次上传。仅上传完成、尚未提交时不推断已送达。
4. Windows 两个长路径下文件存在，缩略图却未加载。协作者缩短测试目录后同一包可显示，定位到 CreateFileW 路径处理。修复保留原文件名和存储键，先规范路径，按需添加 Windows 扩展前缀。

## 修改

- `9644d9303` 提取共享投递、分页、版本确认和推迟处理。每个登录独立确认投影，只有授权宿主收到执行输入。
- `1b6bc2ddd` 提供 MaiIM 1.1.0、ABI 1、同账号地址、授权代次和逐条推迟。原生 SessionSync 保留原目录、增量传输和本地时间线，复用 SDK 的地址校验。工作站仍使用 v1 帧。旧版握手与客户端地址保持兼容。
- `65c05dea9` 和 `82d765299` 收拢 Qt 与 iOS 发送入口和工作站收件。修正本地文件摘要被作为配文、附件按纯文本校验两个回归。拒绝把组合附件拆成两条发送。
- `85d029f78` 在模拟器测试里再建立独立 Mac 登录，向同一工作站发起输入，并核对手机收到输入和结果。
- `3bdf10340` 为最终服务端结构。账号进程核验登录和授权，消息进程用同一消息库承载 Session、连接器和 Studio 待收与确认。旧账号库迁移不再自动执行，离线工具只读源库。详见 services/auth/README.md。
- `4736b904c` 同步 Windows `1d4aaa584`。两个文件的修改前后 Git 对象摘要均匹配，补充异步加载后的像素断言。

## 可重复验证

- 在 services/auth 执行 `node --test *.test.js`，333 项通过，0 跳过。maiim-process.test.js 使用两个实际进程、独立内存库和临时端口。旧客户端 URL 指向消息进程后可收发，工作站凭据不能登录普通 Session。账号进程关闭后消息服务返回 503。maiim-delivery.test.js 重开临时 SQLite，验证稀疏确认、旧 ACK、新版本和收据迁移。
- 在仓库根目录运行 `python3 MaiChat/MaiIM/build-sdk.py --target darwin-arm64` 与 `python3 MaiChat/MaiIM/tests/test_release.py`。CTest 和 8 项打包测试通过。用安装后的头文件和静态库独立编译消费端，正确目标可发，旧代次拒绝。静态库最低版本 11.0，SHA-256 为 `3506ae716d6ce47926fe9557012ae690c39a8018c47690b5be49d0afd63269e4`。
- `python3 MaiChat/SessionSync/tests/run_routed_socket_test.py` 通过，包含 40 次本地选择、重开、登录隔离、旧地址拒绝、备用线路及不重放。
- Mac arm64，macOS 27.2。复用 .cache/mac-local-history-20261209/build。remote_im_application_test 86 项、tim_sdk_remote_im_client_test 53 项、message_image_loader_test 12 项、main_window_layout_test 的两项 Studio 选择测试通过。Qt 统计包含初始化和清理。Cocoa 模式复测两条通道。麦作 7.1.13 本地构建执行 --smoke 返回 0，主程序摘要 `35d0039b7df7f3f976e754fea733603f8ef0a2ac9c056c2528313b43057ea846`。链接器提示部分本机依赖高于应用部署目标 14.4，本次不交付安装包。
- iPhone 14 Pro Max 模拟器，iOS 26.5，Debug。复用 .cache/ios-current。DesktopLoginUITests 的 testStudioLoopbackScanner 和 testStudioMaiIMDelivery 通过。拆分服务后再跑新增的多端回环用例，查看录屏与最终界面，确认手机发送、工作站回传的文件与另一登录发起的输入和回复均在原会话。Swift 6 独立收件箱测试覆盖重复投影、迟到进度和切换授权后隔离。工作站由测试程序模拟，UI 联调用双内存库的 studio-local.js，独立进程边界由上述服务测试覆盖。
- MaiStudio 协作者报告 `8f7735f09` 与上述库在双 Electron 33.4.11 实例通过联调，另测 ACK 和下载 503、32 条延期、第 33 条先确认、重登和原收据重试。Windows 协作者在隔离 7.1.13 基线上验证 MSVC 静态库、两档缩放、长路径 270 和 298 字符，以及 staging 和 ZIP 启动。

## 范围

本轮不启用离线执行任务、重新授权后的旧输入或跨账号 Session 授权。普通真人聊天仍通过腾讯适配器。工作站与原生 Session 的历史可见性、期限和业务协议保持原有差异。未核对实际生产账号、OSS、集群账本、真实设备同网互通或线上迁移。正式切换需另行授权和预演。

## Android 最小合入与最终复测

19:03，协作者在本地 `dd77d6ba5` 上完成 `711da4a45`，报告隔离 Android API 29 模拟器 JNI 7 项通过。共同基线 `ab6f136f0` 上的最小补丁包含 `c26c1b269`、`e297d6bb1` 的必要 Studio 前置，压缩包 SHA-256 为 `21ccdaa9c58cd544cda143c3d23acd4913da8c05d4d86616dfe537c91162c543`。验证全部 35 个路径限定在 Android 源集后合入 `de44468b5`。另以 `ae02faf39` 修正三个既有测试仍直接构造 RemoteDesktopController 接口的问题，测试只装配未连接的 AndroidDesktopViewer。

Mac 上默认 JDK 的 jlink 失败，切到本机 Homebrew OpenJDK 17，使用 Gradle 7.5.1 离线构建。Debug、Release 和 Android 设备测试 Java 编译通过。两个 CMake 目录分别构建 maichat_maiim，产出 arm64-v8a 和 armeabi-v7a 的 libmaichat_maiim.so，验证为 64 位和 32 位 ARM。启用 MAICHAT_STUDIO_LOOPBACK 和隔离 studio-local 服务后，选择 Studio、UnifiedIM、RemoteIM、DesktopLogin、TencentIM、ChatState、AndroidIMIngress、ChatHistory 共 36 组 169 项，零失败、零跳过。合入版本未在实体 Android 设备安装。

MaiStudio 协作者于 18:56 对 `3bdf10340` 的回环入口复验双实例和故障用例通过。该回环服务在一个进程中使用两份独立内存库，授权边界另由双进程测试覆盖。Windows 长路径修复后，两份最小 PATH 启动也通过。保留正式 SDK 与既有构建缓存，本轮临时文件在验收后清理。
