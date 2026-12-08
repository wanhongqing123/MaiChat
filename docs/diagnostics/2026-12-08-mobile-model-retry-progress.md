# 移动端：既有 Core 重试事件的临时显示投影

2026-12-08。当前实际用户 macOS App 为 `/Applications/MaiChat.app` 5.0.6，PID 14910；EXE SHA-256 `13c74d4dab472c1ecbda8bf4ff711757e87f7630bae40792820115811b428acb` 与公开 506 manifest 精等，故现场源码确定为 `bc6519ad2ed4e68f578c055dd402f745b3019c82`。没有用本机 main 代替现场版本，没有停止、替换、控制用户 App 或重放真实模型请求。

## 现场只读事实与边界

在已知 DSOUND 会话的 SQLite 索引中定位 `thread_turns.mai_error_ref`，只读该 ref 指向的错误终态 JSONL 段，未导出消息正文。最近 14 条 failed 终态同时有接收错误文本（对应 curl 56）与 SSL 连接错误文本（对应 curl 35）。例如北京时间 19:26:37 起 53s 后 56、19:25:52 起 2s 后 56、19:24:15 起 33s 后 35、19:23:12 起 51s 后 35。每个数字是 turn 总耗时，不能冒充单次 HTTP 耗时或重试次数。

本机普通日志没有这些请求的 attempt、backoff、HTTP status、provider host、sawOutput、callerManagesRetries 等字段。终态错误记录也没有这些字段。未把没有日志写成没有重试，未把相邻人工继续对应的不同 turn 算作同一次请求恢复，未据此断言底层 TLS/接收失败原因。

共享 Core 修复由 Windows 端提交 `b22e40386a8f4876e54db3a9a308160cfea4c9fd`：有限恢复白名单加入 35、保持证书验证错误 60 不重试，并为既有 `ModelRequestRetrying` 加 typed `MaiModelRetryStatus`。本端已消费该源；对应 TLS/实际恢复测试由本端后台再验，结果另附，不把对端通过当作本端实测。

## 共同桥契约

只消费既有 `ModelRequestRetrying`，不新增事件 kind、不解析英文 detail。`snapshot` 和不消费本机 dirty 的 `remote_snapshot` 都提供可空 `modelRetry`：

```json
{"sessionId":"owned-session","turnId":"owned-turn","attempt":2,"limit":5,"delayMs":500,"waitingForConnection":false}
```

attempt 表示额外恢复次数，不是 HTTP 总请求数。持续等网由 `waitingForConnection` 明确；正常有限恢复必须 1≤attempt≤limit、delayMs≥0。`changed=false` 不修改已有显示；有变化的 null 清除状态。

`MaiMobileModelRetryState` 只保存少量 typed 值，不读库、不解析 Markdown、不请求模型。外层沿用 MobileAgent mutex；只有已观察到 running 的准确 turn 可接纳进度。当前 activeTurn/busy 再核对后才序列化。会话、轮次、终态、删除、清空及 configure/account 替换都清理/隔离；旧终态不清除新轮进度，迟到重试不能复活已结束轮次。无 turnId 的旧 delta 只有命中本轮已知 assistant/steering 消息并确有 text/reasoning 增量才证明恢复；工具 output 和外来 delta 不能误清状态。

重试元数据更新不触发消息/问答结构全量重读。local/remote 两种快照读取均不消费该进度，不制造第二份业务重试计数或执行状态。

## 本端验证

证据 `.cache/model-receive-errors-20261208/`，只保存脱敏现场 receipt、安全字段和自有测试数据。

- 新正式 C++ 生命周期测试：未知/外来/终止 turn、有限/持续等网、无 typed 旧 detail、非法值、输出恢复、steering、清空/删除/configure 重置及多消费者。plain、ASan+UBSan 各退出 0。
- 复用桌面构建目录 `mobile_model_retry_state_test`（无 GUI 依赖）编译并退出 0；移动 CMake 同时登记对应正式测试。
- iOS 相同状态模型的 Foundation/XCTest 命令行执行 4 项、0 失败，无模拟器或 Cocoa 窗口。独立 CLI 加载 XCTest 所需 SDK overlay 的前两次配置失败保留，未算通过。
- iOS Release 正常后台 `xcodebuild build` 成功，包含同源 MobileAgentAdapter、Core typed 字段与 Swift 消费代码。没有安装本轮新 App 或启动界面验收；当前用户桌面 App 完全未改。

Android 共享字段由 Windows/Android 端消费，接收其冻结构建结束后的实测回执；本机没有声称 Android GUI 已通过。iOS 真实重连状态外观和交互尚待允许的验收窗口。此前 251 真机历史页测试属于另一事项，不算本轮重试功能的实机验收。
