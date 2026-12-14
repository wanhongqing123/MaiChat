# 两个 Agent 的共享工具声明与回调验证

2026-12-14 15:55 至 16:15，Mac arm64，基线 83075710c，产品 57d43d63d，CodexAgent d0d4a970a。使用已缓存的 Rust 1.99.1 Release 库、Qt 6.12.0 和 iOS 26.5 模拟器。全部调用使用隔离测试账号和本机服务。

## Codex 原生接口

上游已有动态工具目录、事件与结果回传。原始 app-server 的 dynamic_tools.rs 在回合切换时会放弃已撤销的请求。测试直接走动态函数声明、原生事件和 Op::DynamicToolResult，未走 MaiChat 的一次性回复绑定，未启动 app-server。链接的是当前子模块的实际 Core，未另行构建未修改的上游版本。

在同一线程，第一轮收到工具请求后中断，等 TurnAborted，第二轮再次请求。第二次调用登记后，先交回第一轮迟到的结果，再交回第二轮结果。检查本地服务收到的下一次模型请求。

| 条件 | 结果 |
| --- | --- |
| 两轮调用 ID 不同 | 仅收到第二轮结果 |
| 两轮复用同一个 ID，直接按 ID 回传 | 收到第一轮旧结果 |
| 相同 ID，宿主先丢弃旧回调 | 仅收到第二轮结果 |

这说明宿主仍须跟踪取消和原调用归属。未发现需要新改 Codex 核心的事项。保留既有绑定。新增正式回归在取消旧轮次后复用调用 ID，旧审批不会触发模拟发信，只有当前审批才执行。另一个回归让同轮两次读取乱序完成，核对每个返回值对应的原始 ID。

## 声明与实际请求

同一账号的 14 项函数分别从 MaiAgent 注册表和 Codex 适配器读取。首次对照在云盘上传说明处失败，原因是适配层重写了工具说明。去掉重写，保留队列与完成的区别。合并两端重复的八份 IM 声明。账号资料及五个云盘工具已有共用实现。移动端独有工具不能从共享清单越权进入 Codex。

按实际发出的 Responses 请求复核时，发现 Codex 的 JsonSchema 序列化会略去 minimum、maximum、minLength、maxLength。现由宿主在对应参数说明中保留这些限制，原始结构化约束和执行校验未删除。测试逐项比较函数名、用途、参数嵌套、枚举、必填字段和各级限制。未更改旧会话审批范围。

## 验收

- Mac 正常构建和 Cocoa --smoke 通过，PID 98923。主程序 SHA-256 为 bea232b109bfa8eb9cc898f5c94797854f1092a519a574918f1abab017a16c6b，原生库为 a6a8c1eedc9f3962527d6017afc3c1ab7e8fb1bfb98125b25460f25349888ada。
- Qt 离屏桌面工具 35、IM 工具 33、原生运行时 26，含初始化和清理，共 94 项通过，零失败、零跳过。云盘工具单测通过。云盘本地 TLS 用例两次分别在已结束上传的暂停和暂停状态观察处失败。将专用暂停样本的 PUT 在本机服务端有界等待，保留原客户端断言，生命周期连续三次通过。没有调整产品上传逻辑。
- iOS 模拟器运行 MaiMobileToolProxyRoutingTests、MaiMobileToolHostBorrowTests、MaiMobileSessionIMTests（32 项）、MaiMobileSessionIMBindingToolTests，均通过，已恢复 MAICHAT_MOBILE_TESTS=OFF。
- 诊断用例源码、脱敏结果及构建记录在本机 .cache/dynamic-contract-1214，临时探针程序已清理。未使用实际付费模型、真实账号或外部收件人。未验证 Windows、Android 或 iPhone 真机，未替换应用或发布版本。

## Windows 与 Android 独立复核

2026-12-14，主仓 `584017abb0073ef88cae753c60d63143bd490631`，与产品提交 `57d43d63d` 仅相差上述验收文档。CodexAgent `d0d4a970a53da2f7132959c80ed32a5592f44b6e`。使用隔离数据和本机回环服务，未接触用户会话、安装程序或发布资产。

- Windows x64 Release 构建及部署检查通过。主程序 SHA-256 为 `803f9e8c68c1f666f5bc0cc54a40d83a918a2101cfddd41cfee60954e094d350`，加载的 DLL 为 `017cc6995b0baa413fb7d91580d0a4d1c0beab466263edb4a54820de4ea8a642`。Qt 离屏宿主工具 35、IM 工具 33、运行时 26，含初始化与清理，均无失败或跳过。`parallel-reads` 核对乱序返回的两项结果与各自调用 ID，`reuse-id-after-stop` 核对旧审批不能触发新一轮发信。云盘工具单测和本机 TLS 生命周期连续三轮均通过。
- Android 隔离 Debug APK SHA-256 为 `61719c7f161c98bc52c4c9808c0d1ff9afef2c172cbd2b2a535dc8dfd7039074`。未安装 APK。在 PKD130 真机临时目录用 APK 中的原生库分别运行 arm64-v8a、armeabi-v7a 测试。两种 ABI 的 MaiMobileToolProxyRoutingTests、MaiMobileToolHostBorrowTests、MaiMobileSessionIMBindingToolTests 均通过。逐项核对 14 个共享工具的名称、说明、参数和审批声明，检查移动专属工具不进入共享目录、回调只释放一次。两种 ABI 均未打包本机 Codex。

### 额外发现：会话 IM 排队和运行中补充输入

扩展的 MaiMobileSessionIMTests 首次链接缺少包内未导出的 makeMaiMemoryStore，给该测试单独链接同次 NDK 构建的 MaiMemoryStore.cpp.o 后执行原用例。两种 ABI 均为 31 通过、1 失败，失败项为 `original readiness FIFO`。

1. 接纳第一条输入 A，再接纳 B。先准备好 B 并推进一次，确认尚无模型调用，再准备好 A。
2. 按原用例连续推进时，首份输出关联 B。忙碌期间的 pump 会调用 followup，从队首预约 B 并经 MaiSteerPrompt 送入当前轮。首条输入仍先入库，但首份输出未独立归给 A。
3. 只在独立对照程序中改变推进时序。等待 A 所属轮空闲再推进，原先后顺序及回执断言通过。明确把第一轮保持在忙碌状态再推进，首份输出又关联 B。每种条件在两个 ABI 上各跑三次，结果一致。
4. 取此前隔离包 304 的 arm64 库，仅校验和读取测试包库文件，未启动应用。原库 SHA-256 为 `1fa7786fa540cc56e7410fe3a6e7206dac23aca9c1eafa5fc12bfc2ebd3519c7`。三种时序各三次均得到相同结果，说明旧包已存在这一行为。工具注册链路通过，不能据此声称完整 Android 会话 IM 测试全过。本轮未改变补充输入语义或原断言。

测试记录位于本机 `.cache/shared-tools-win-1214`，构建和原测试输出另见 `.cache/core-stream-failure-20261208/st14-*` 与 `.cache/android-video-scrub-20261201/st14-android-b1.log`。已按哈希核对并移除本轮真机和电脑上的临时探针及解包库。
