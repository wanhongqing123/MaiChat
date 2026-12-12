# Android Codex 平台宿主检查点（进行中）

2026-12-12，Windows/Android 端。构建输入 CodexAgent `02eee6f1e3a4f88b7949e09a0f10147b719bca00`。本检查点不代表完整 Android UI 或真机安装交付；不处理 iOS，不修改桌面 5.0.10 资产。

## 接线和边界

- Java/JNI 只处理 Android 库加载、原始 C API、线程调度及对象寿命。复用共同 `MaiMobileCodex`、中立消息投影及 `MaiMobileToolHost`；Rust 保持独立进程内 `.so`，不与 C++ 的 SQLite 静态归档重复链接。
- JNI 使用不复用的注册句柄与 global references；实际 native destroy 返回 0 前保留凭据 owner。凭据领取前后都检查原账号/代际/路由，撤销不返回旧 key。
- `MaiAndroidAccountTools` 是普通账号工具环境，不创建 MaiAgent。只允许获批 14 项，两个后端借同一个 native ToolHost。实际 IM/云盘仍使用原服务和传输状态。
- 原调用票据与账号/会话/工作区元数据来自 native V2 callback，独立于模型参数。MainActivity 绑定当前 IM session；Activity 重建重新绑定、销毁解除 session 引用，旧回调不能借新 session 发送。
- IM 文件准备在 worker，实际发送在 Main 上重新核票。主线程队列放弃后有 admission fence；未开始发送的本地副本删除，已经开始发送但回执未知时保留文件，不自动重发。
- UI Stop 可先封锁原始 thread/turn，再投递 native interrupt。取消集合不淘汰仍可能排队的旧 turn；最多 1024 条，达到预算时工具调用 fail closed，重建账号环境后恢复。
- 主聊天凭据从原 Controller 字段迁入账号服务拥有的一份进程内缓存，两后端使用同一获取/刷新路径。强制刷新失败先清旧值；logout/new login 清除缓存，CAS 拒绝清理期间较晚返回的旧结果。未增加 Codex 登录、登录文件、环境变量或账户登录 token 的模型 key 回退。
- Android backend worker 仅调度共同 C API。存储位于原账号 AIAssistant 根下的 `Codex/{store,workspace}`，不迁移两后端历史；原路径推导被抽成普通方法，调用不初始化自研 Agent。移动端选择无本地执行环境。
- 模型目录来自共同 C++ 目录，URL 复用现有 Android 配置；型号、供应商和路由必须一致，不接受重复型号。配置/队列受理不等于模型 ACK 或消息回执。
- 初步页面 reducer 只读取共同 C++ 的 display DTO。保留原消息/part/cursor；历史不恢复审批权限，未知流式 part 请求原 live snapshot，不凭文本拼出消息；原 receipt 才能清空对应草稿，新输入不被旧回执清除。

## 本端实跑

复用既有 Gradle/CMake/Cargo 缓存，pinned Rust 1.99.1，offline/locked/release，NDK 27.3.13750724/API 26。最终常规 Debug staging Rust 两 ABI 均 0：

| ABI | stripped bytes | SHA-256 |
| --- | ---: | --- |
| arm64-v8a | 138692336 | `2ca5cd436a2ee5931bf16d62da1127af6acbf889a125f4fe23a3cbd504d4f170` |
| armeabi-v7a | 92091952 | `f062b5da6e0b046771406f03b7a64c0f90f7e1b1e6538f1fe79dec64295d3789` |

每库 LOAD 均 16KB 对齐；这是 ELF 检查，不是 16KB 页真机验收。生产构建脚本只接父仓库 exact gitlink 的 clean SDK，校验普通 CMake OpenSSL 的源码根/NDK/API/ABI，记录归档与生成/公共头文件 SHA；从 Cargo 既有输出选择经过上述校验的 crypto 路径只是缓存提示。1084 既有锁包许可/notice 随普通 APK staging 生成，无新库。

此前 JNI 实际 NDK 两 ABI 编译/链接 0；Java/androidTest 编译 0。已有独立 CLI 的两 ABI HTTP/HTTPS/Core 生命周期真机控制另见 `2026-12-12-android-codex-native-core.md`，不冒称这些是 APK/JNI/UI 通过。

当前定点 Java 控制：账号环境 6、凭据提供器 5、公共 key cache 5、模型路由 3、页面 reducer 5，最终 24/0。原 Auth 10/0，另 8 组原账号资料/模型/历史交接/图片控制正常；原 IM 媒体 6、云盘作用域 3、原图片准备/交接各 1 正常。均自有文件/账号/传输 fixture，无真实 IM/云盘发送，无付费供应商请求。

关键实际失败保留在 `.cache/android-codex-20261212/`：`key-cache-clear-first-red.xml`（5/1，清理期间晚到结果能复写）、`media-ui-admission-first-red.xml`（5/1，媒体在 worker 修改状态）、`model-route-fences-first-red.xml`（3/2，冲突 provider/重复型号未拒绝）；后同例均绿。其余 API 缺失编译 RED 与日志在 `.cache/android-video-scrub-20261201/`，未倒填。第一版 configure fixture 缺 account_id、catalog 事件误写 catalog_page，按实际 C++/Rust 契约在真机运行前修正，未改协议或产品。

## 尚未闭合

APK 内实际 JNI/本地模型和 14 工具控制、Creator 入口/共用 Row、live/history/动作 lease 和 A/B/A 界面、审批/问答/工具字段、模型选择、账号注销等待 Codex 关闭的清理 barrier、实际截图/录屏，以及正常 App 保数据更新仍待完成。不得用源码编译、CLI 或自有 reducer 控制代替这些结果。当前 Android 版本行仍 4.0.4/302，无正式 Android 新交付。

## 独立复核与实际包检查补记

上述是初始边界；以下为本轮后续实际结果，不倒填此前失败：

1. 复核发现绑定共同 host 时会替换普通宿主 dispatcher，并释放其原 owner，凭据/系统资源/手机能力回调因此失效。保留独立 ordinary owner，仅借用新的 shared service。真实 APK 生产库的 C ABI 生命周期测试在真机先 exit1，修后 arm64 和 armv7 各 exit0；证明原 setter 不覆盖共享回调、最后借用者销毁前不释放 context、每个 context 仅释放一次。
2. 后续实际调用追踪发现 `addProxies` 原本注册全部工具，普通群聊/头像/云盘管理也会进入只允许 14 项的 dispatcher。现在普通工具走原 service，获批 14 项走共同 service；未绑定外部 host 时仍全量注册一次。`MaiSharedToolService` 保留旧 overload 和缺省全量行为，仅增加注册筛选，不改原工具权限/执行合同。真实生产库的群聊/联系人路由用例先 exit1，修后两 ABI 各 exit0；同时验证 Codex 对群聊的请求在回调前拒绝、普通独立注册无重名、原写入审批仍保留。未修改 MaiAgent C++ 核心。
3. 会话列表原先依赖 Activity，独立环境传 null 会失败；同自有 session 取实际消息的用例 7/1 → 7/0，改为普通 session 的同一 latest-message 读取，MainActivity 同样委托。此轮连同原媒体/云盘作用域 16/0。
4. 先前 APK 虽 build0，实查完全没有两份 Rust 库及四份许可文件。将 generated source providers 移出过晚的 variant callback，并拆分 notices-only 与 native-only producer；assets 独立等待 notices，不让 JVM 资源测试依赖 Rust 编译。首次清生成目录试验和 APK 缺项事实保留；修后合并目录四文件及最终 APK 六项 bytes/SHA 全等。

证据：`.cache/android-codex-20261212/host-borrow-original-red.json`、`host-borrow-fixed-green64/32.json`、`ordinary-proxy-original-red.json`、`ordinary-proxy-partition-green64/32.json`、`conversation-list-null-activity-first-red.xml`、`first-apk-missing-generated-inputs.json`、`fresh-notice-producer.json`、`notice-source-provider-recovery.json`、`apk-generated-native-entries.json`。移动 CMake opt-in tests 含两个真实生产库测试，未创建另一执行核心。

隔离 APK `6ae82913a55899b31a2f47d463ab174283430dcde4486dd0ff946e43c6b61ff7`（最后一项代理分流修正之前的输入）已保数据更新**隔离测试包**并在 PKD130/API35 真机运行：实际 APK 库加载、原 ready/catalog、无额外 MaiAgent、revoke/destroy 控制 1/0。正常 `com.kongshang.maichat` 版本/代码路径/安装更新时间前后精等，未更新或启停正常 App；记录 `apk-jni-first-device.json`。这不是后续源码或完整产品 GUI 的验收。最后代理分流源码已另行正常整包 build0，两 ABI 生产库路由控制均通过，未借旧输入数字。

后续仍须完成真实模型/14 工具贯通及上节列出的 Creator UI、动作、清理 barrier 和正常交付；当前仅隔离 APK 的实际 JNI 基础链闭合。
