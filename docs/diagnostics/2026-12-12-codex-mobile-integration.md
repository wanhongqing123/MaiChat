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
