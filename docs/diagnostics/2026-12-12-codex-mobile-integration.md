# Codex 移动接入与桌面出包：实施记录

起点：main `3bf180dbdf2bd923b86903a758d7f1323dba3b0d`，CodexAgent
`ef8e9266a6f3aa1a9aec98bea436a08d31b85531`。用户要求 Mac/Windows 协同出包，
并实际接入 iOS/Android。Mac 端负责 macOS/iOS，已向 house-maichat 同步 Windows/Android
及唯一桌面版本冻结的分工。记录中的未完成项不作为验收结果。

验收目标：在普通移动 App 创建 Codex 会话、选择宿主模型、发消息、停止、重开历史，
通过既有界面处理实时审批，实际完成已批准的 14 个 IM/云盘工具调用。供应商使用本地
fixture、IM 使用自有账号/替身；不能以接口头编译代替 App 链接或设备运行。
账号切换、取消、重复结果、晚回调及退后台须保留原来的寿命与权限边界。

共用部分拟收敛为不依赖 MaiAgent 实例的移动宿主工具环境，以及进程内 Codex C++
适配；平台只接普通账号凭据、工具宿主和界面通知。复用原会话展示 DTO/控件，
不复制 Rust 后端业务或新建 Agent 服务。原生 Core 仍保留自己的存储与调用身份。

初步实际观测：

- 已安装 Rust1.99.1 的 iOS arm64 标准库；`cargo check --target aarch64-apple-ios`
  对当前真实 Codex core/maichat-agent 完成 0，耗时 3m56s；尚未完成最终链接/App 运行。
- iOS 模拟器 Rust 标准库组件正在准备。物理 iPhone 当前 available/paired；网络连接
  不等于安装或启动已经完成，后续按独立命令回执核对。
- macOS 在本任务独立 staging 上运行原 package-macos.sh `--app-only` 预核，
  28 Mach-O 运行时闭包无缺失，整体 deep/strict 签名通过。这里仍是版本 5.0.9 的
  预核副本，不是新正式包，不覆盖既有发布资产，等待协调方的唯一新版本/冻结输入。
- 未动当前运行中的 Mac App、未启动 Mac GUI/smoke，也未发布 tag/资产。

本轮缓存 `.cache/mobile-codex-20261212/`；早期 iOS cross-check 日志位于
`.cache/codex-agent-module-20261212/mobile-codex-ios-check.log`。

## 共享移动接口检查点（尚非 App 验收）

Codex 子模块 `caf201ef3` 已推送 `maichat/agent`。它只扩展原 portable Runtime
的 routed credential resolver 重载，不改 Rust 执行语义、不加依赖。独立 C++ fixture
6 项控制通过（CTest 1 target/0 fail），包含 busy destroy 期间保留回调。

移动共享代码位于 `MaiChat/MobileAgentAdapter/`：

- `MaiMobileToolHost.h` 创建与账号绑定的普通工具环境，不先创建 MaiAgent。
  `maiMobileAgentAttachToolHost` 在 configure 前把同一环境接入原 MaiAgent；
  `maiMobileCodexCreate` 将它接入进程内 Codex。14 个 Codex 目录从同一 service 注入。
- V2 宿主回调多一个可信 invocation JSON；工具参数与它分离。回调期间复制其 `id`，
  在真正的平台队列派发前调用 `maiMobileToolInvocationCurrent`。取消、账号 revoke、
  原回调结束后返回 false；不能把 ID 保存成下次调用的权限。旧 handler 继续服务原宿主。
- `MaiMobileCodex.h`：Create 接收 App 自带已签名库绝对路径和原生 routed resolver。
  resolver 的 generation/binding/refresh/buffer 语义完全沿用原 ABI；不传密钥 JSON。
  Request 只表示排队成功；Poll 的私有 events 中 `display` 来自现有中性 C++ projector。
  不让 Swift/JNI 复制 Rust item 协议；原 history/live 正文投影后移除原 payload。
- Stop 先置真实调用取消旗标；工作者最多 8，待提交结果最多 64。结果 busy 重交原 envelope，
  不重执行工具。idle 用事件唤醒；退出先 revoke，再在后台重复 destroy，返回0才释放凭据 context。
  超预算明确失败，不能伪造空会话或声称已经发送。
- 原 Core 的模型、会话、审批、问题、工具字段分页命令不变；共享 ModelCatalog
  提供产品模型能力元数据，平台只补既有供应商 URL 和账号服务。

本机实际验证：iPhoneOS arm64 的 `maichat_mobile` 构建0；ticket 独立 ASan/UBSan
控制通过，包括 Stop、切号、结束重放、并发检查与原 cancel 指针销毁。iOS device/simulator
的真实 Rust release dylib 均已交叉链接0，但普通 App 链接、Swift 页面、模拟器和真机
体验仍在执行中，不能把以上结果借作 Android/iOS 已接通。JNI/Android 由 Windows 端
消费本检查点继续；iOS Swift WIP 暂不随这次共享接口提交。

桌面5.0.10已独立读回 release479330650 `draft=false`，发布时间
2026-12-12T09:55:48Z，7件均 uploaded；本检查点不重编/覆盖已发布资产，也不操作用户 App。

## iOS 4.0.4-259 实现与本机执行

操作：创作中心打开「新对话」菜单，选择「Codex 对话」，新建或重开原生会话，
输入文字并发送。顶部选择宿主模型／推理档位；同供应商在原会话更新，不同供应商的
菜单明确新建会话。停止、原生审批和多字段问题保留原 Backend 的实时身份；
工具字段按原始 cursor 延迟读取。普通 UI 入口不读取 Codex 登录文件或环境密钥。

`AICodexBackend` 是后台 actor，只管理 C ABI、账号目录与寿命；`AICodexConversationModel`
消费 C++ 中性投影。消息与工具卡复用 `ConversationMessageView`，滚动复用
`MessageScrollPositionReader`，分组复用原 `AICreatorMessageProjection` 策略和
`ConversationToolGroupHeader`。相同原始 turn 的连续工具可折叠，实时审批不藏入分组。
一次准备批次只重新准备改变的消息，不在无事件轮询时重排整个页面。

`AIMobileSharedToolEnvironment` 与账号绑定，两个 Backend 共用普通宿主。
原历史查询 registry 仍保留 legacy context 的保护；V2 调用先取得独立原生票据、
在主线程再次核对账号，再消费普通历史查询 lease，不争用 legacy 单槽。
发文字、附件和引用回复把普通 canDispatch 闸门传到实际发送入口；文字 Markdown
准备的 await 后复核。云下载在凭据续领后及后台实际派发前复核，并把取消传给现有
C++ transfer token。等待异步结果时每50ms观察真实调用取消，旧票据不能延长权限。
审批/问题按钮等待 `approval_queued`/`accepted` 原始回执，不把 C ABI 入队代称批准。

构建复用 `.cache/ios-current` 与
`.cache/opus55-20261122/device-derived`，C++ 复用原 mobile-agent 平台目录。
Rust1.99.1 offline/locked 实际链接 iOS device 与 simulator 的 release dylib；
不把 Rust SQLite 静态归档重复合入 App。库在 App Frameworks 内签名加载，
设备／模拟器分别使用原生平台，不改 minOS 或伪造兼容性。

已完成的本机结果（不是 Android 或真实账号线上工具验收）：

- 独立 C++ resolver fixture6控制通过；ticket 与实际原生录制投影两套
  ASan/UBSan 控制均通过，涵盖回调结束并发、重放、原始输入回执、历史 cursor、
  实时审批/问题和真实模型元数据。
- 普通 iOS App+UITest 完整构建通过。真实嵌入 Core 的 `CodexMobileUITests`8项
  在259上实际运行0，137.860s；涵盖6查询、3发送、5云盘、历史重开、审批前停止、
  附件已备／SDK未派发时停止。实际供应商工具目录14项，无广播等额外宿主工具。
- 查询使用自有持久化 SQLite 行，读取与搜索都匹配原 UUID；发送使用原 SDK 适配与
  自有 SDK 替身，附件副本在取消后移除且派发计数0。云盘用既有账号／OSS TLS fixture，
  上传明确先 accepted，再观察 ready 后读取；下载实际交付70字节 PNG。
- 已逐图查看原生答复、审批、联系人结果与5云盘工具页面；有任务录屏。
  随后补充连续工具折叠／展开的视觉控制，沿用 legacy 工具历史手势控制，
  其冻结输入最终结果另附，不把之前8/0借成新增分组控制通过。
- 设备 Release259实际 build0、整 App deep/strict签名0，沿用既有
  `VLFG56JT33`／原开发证书，未导出私钥。这里只是阶段候选；最终源码冻结重读与
  设备安装/启动独立记录，目前不把258原 PID 借为259验收。

保留的失败与原因：

1. 首次 XcodeGen 重建丢失原 CocoaPods 集成，改为保留原工程并窄加入源文件/构建阶段；
   原 workspace 与 pinned Pods 不更新依赖。SDK27.1对旧Pod minimum报错，统一以实际
   产品已有 iOS16最低版本构建；不改第三方来源。
2. 首次禁用签名复用到旧签名页，启动被 codesigning invalid-page 杀死；保留 ips、
   SpringBoard截图和原失败日志。正常 simulator ad-hoc 签名后真实启动通过。
3. 可稳定复现的产品 RED：新建 Core 线程尚无持久化历史行就发 history，成功回复旁
   残留 history_read_failed。新会话改读真实 live snapshot；resume仍读实际分页存储。
   原错误、加硬的「成功路径无错误提示」RED和后续GREEN均保留，没有吞读错。
4. 自有fixture的首次 group 开关缺失与 SDK namespace 为nil导致发送/查询对照失败；
   修正fixture身份、连接及1号SDK持久化行，未放松生产账号或查询断言。
5. 云盘首次错误期待下载额外审批，按原共享策略校正（只有上传需要）；再次自有输出
   文件碰撞因没有隔离重复运行目录，现每轮 UUID 子目录。原文件禁止覆盖规则不变。
6. 手动设置全工程 provisioning specifier 与既有 Xcode-managed profile不匹配；
   沿原本机有效缓存采用自动选择，未创建证书或申请新 profile。

本机资料位于 `.cache/mobile-codex-20261212/`。只清理本任务产生的重复测试结果副本，
记录逐文件SHA库存；失败日志、签名崩溃、精确历史RED、后续GREEN和最终原件保留。
本轮不操作运行中的 Mac App，不覆盖桌面5.0.10资产或 tag。Android继续由 Windows端
消费共享C ABI，不能把上述 iOS结果当作其ARM32/ARM64或App验收。

### 259 冻结输入回归

最终保持产品/构建文件SHA不变，完整重跑 `CodexMobileUITests`8项与原
`testCollapsedPrivateToolRunDoesNotTrapFurtherHistoryGestures`，9项/0失败。
新增控制确证5项连续云盘工具只形成一个默认折叠组，展开可见5原始工具，再收起不重执行；
实时审批仍单独可见且显示等待授权。展开时停止自动跟随，避免工具高度变化把刚点击的
组头滚出屏幕；原来失败的第二次折叠操作保留日志，最终同操作GREEN。
动作 binding包含选择代际；排队字段读取执行时再次核对，旧A→B→A动作不能借当前选择复活。
测试起止的18份相关产品/构建源码SHA一致，库存 `ios-source-freeze.json`。

磁盘一度不足1GiB，已核对 simulator Rust deps 的 birth17:32:17 与本任务首编日志
birth17:32:14，仅清理这个本任务新建目录的编译中间文件，逐文件SHA库存；
共6,963,939,529字节。最终dylib SHA前后精等，App／DMG／原件和关键RED/GREEN不动。
未来再次构建该Rust simulator依赖会离线重新生成。设备target与共享host缓存保留。

正式iOS提交与其后 Release重建、设备保数据安装/普通启动回执在下续记录。

### 实际设备交付回执

最终 iOS 产品提交 `8800c5873ac45dcc1e3362e9268d162921f536b1`，
其真实 SDK `caf201ef353e5af62e97dfcffb0ddc5e1f9a9415`。
按此冻结提交重建正常 Release0／deep+strict0，App EXE
`506f34a19c7153f7e6d5da2c5d241d3c9012a19fe672b435c375f1b5be463430`；
内嵌已签 Codex dylib
`9cc41ca2c5610740163460f0359a1b428d676da12fc464f74eceebcb71b77e04`。

原开发身份／bundle `com.kongshang.maichat` 保数据 install0，普通 launch0，
无测试参数。独立 apps 读回4.0.4-259，新 bundle容器84D6F99E…；
PID38040相隔3秒两次读取完全一致，executable URL与本次安装 bundle严格匹配。
未卸载、未清用户数据；没有读取真实聊天或操作当前Mac桌面App。
设备门禁只记安装、正常启动及身份稳定，14工具/审批/界面场景来自自有模拟器，
不冒称已在真实账号上完成全部工具体验。
首次 processes URL CONTAINS 过滤被 CoreDevice拒绝，原失败JSON/日志保留；
后续以真实launch返回的PID精确过滤，两次成功，不把最初过滤失败记作App崩溃。

云盘5项另取到最后下载回执后，仅在自有Simulator目录读取源/目标：均70字节，
SHA256同为 `4ff6ab670a58c14270e034e2090d9a432caa263a14e0a25785386b0c12f880b5`。
已逐图复核最终折叠组、等待授权卡及结果；录屏阶段抽帧检查也保留。
原始安装/启动/apps/process双读与候选清单在同任务缓存的 `ios-259-*`；
冻结9/0为155.991秒，起止产品/构建文件SHA无漂移。

Windows的新SDK `02eee6f1e` 随其 Android补丁/证据进入main，
随后与本iOS提交合并为 `db71867ca`；当前本机子模块已FF到该正式pin，普通CPP接口
相对caf逐字节无差异。本次已安装259仍保真实 buildCommit880/SDKcaf，
不因main/文档/pin推进重贴该二进制。另对新pin中受影响Rust包做iOS编译兼容核对，
其结果另记，不能把它代称259已运行新SDK或Android整App已交付。

新SDK02的普通C++目录与caf无差异；其中新增通用Unix no-follow改用既有
rustix FileType分类，Android ARM32精确10-word断言仍是平台限定。单独构建实际
`codex-exec-server` iOS arm64 release取得0，2m59，保offline/locked/min16，
不改259 App或其Rust最终库。首次附带 `-p pagable` 的包选择命令失败101，
原因是该包不在这次可选workspace目标，原日志保留；后续只核实际受影响包，
不把定点包0代称新SDK整Core/整App已验。

本轮三个本机自有fixture服务已保存最后的模型/OSS状态后停止，不碰用户IM、
桌面程序或手机259。iOS结果/截图/回执可供Windows消费；Android仍以其独立
JNI/工具/页面门禁为准，不能把此iOS完成记录扩写成Android已经交付。

交付后设备Rust deps也按birth17:05:03与首编日志17:05:00核齐，仅清本任务新建目录，
共9,318,846,421字节；首轮发现自有中断rustc/rmeta临时目录而在删除前停止，
重试递归逐文件SHA库存、拒绝符号链接后完成。两平台编译中间文件合计
16,282,785,950字节，最终各自dylib哈希前后不变，App/DMG/证据保留；
设备/模拟器未来Rust构建将离线重建依赖。清理后本机可用约13GiB。
