# MaiIM 通信排障验收

2026-12-29，macOS arm64。起点 MaiChat 38fb151f7，MaiStudio e333eb6c6。现场 MaiStudio 7.1.1，MaiChat macOS 7.1.16。

## 操作和预期

1. 同一个桌面任务追加指令，先后生成短回复及分段长回复。正常路径应各自入队、写入历史，重放原帧应幂等。强制复用同一回复组发送不同最终帧，预期第二次 409，能区分序号冲突、原帧内容冲突及授权变化。
2. 注入连接中断、超时、503、无效响应、错误授权和丢失的确认。区分未发出、结果未知、明确拒绝、延后、重试和最终确认。区分历史写入、实时送达及 APNs 接收。
3. 用相同消息标识核对业务层、SDK、服务端，检查日志不含会话、令牌、原始标识、消息、路径或签名链接。断言日志故障不影响投递。

## 现场与依据

旧提示由 MaiStudio 在桌面最终回复遇到永久拒绝时写入。7.1.1 已包含连续最终回复使用独立分组的改动。旧提示本身没有保存拒绝状态，不能从历史现场反推一定是 409。用隔离数据复用了分组，服务端确实在同一序号看到不同最终帧，返回 409。原帧内容被修改也会得到 409，两者现在分别记录为 `history_sequence_conflict` 与 `history_id_conflict`。本次没有修改重试、授权或消息协议。

## 查一条回复

1. 从 MaiStudio 应用数据目录 `logs/delivery.jsonl` 和轮换文件 `delivery.jsonl.1` 找出报错时间附近的 `local_warning`。Mac 默认目录为 `~/Library/Application Support/MaiStudio/`。按 `frame` 查入队、尝试、返回状态、SDK 判定及重试。若没有入队记录，查 `final` 的 `group`、`expired`、`oversize`、`save_failed`。日志每个文件最多 2 MiB，同一事件循环批量落盘，异常退出可能丢失最后一批。磁盘恢复或积压丢行后查看 `dropped`。
2. Apple 统一日志按子系统 `life.ichat.maiim` 查询。分类 `delivery` 记录握手、重连、传输方式、耗时、投递、附件和确认。SDK 快照通过 `maiim_diagnostics()` 读取，按时间、角色、帧、票据序号一起排查。票据只在单个实例内有意义。成功的快速空轮询在服务端省略，SDK 也省略空闲轮询。状态 0 或超时没有证明服务端拒绝。
3. 消息服务标准错误输出按 `maiim.server` 过滤。原生工作站的 `request` 区分同一帧的每次尝试。检查排队时间 `queue_ms`、处理时间 `ms`、状态和原因。若同一请求出现 `history_saved` 和 `response_write_failed`，历史已经提交，但结果没有成功写回。若之后出现 `history_replay`，就是幂等重放。普通投递查轮询的 `frames` 与同位置的 `items`，再查 ACK 或 defer 的 `items` 和实际变更行数 `applied`。零行可能是重复确认、过期或不属于当前接收者。
4. 桌面公开回复只写历史。按 `group` 对照服务端 history 的 `items` 和 iOS 的 `workstation` 分类下的 `history_insert`。按 `notice` 对照 APNs 的 `items`。提供方接受推送无法证明设备已展示通知或用户已阅读。普通工作站邮件另查 `store_retry`、`store_failed`、`ack`、`defer`。
5. 各端仅对不透明操作标识生成相同的 64 位 FNV-1a 指纹，十六进制补齐 16 位。指纹有碰撞可能，仅供排障，不能用于鉴权、查找用户或业务去重。禁止为定位故障追加原始消息、密钥、账号、地址、附件及异常全文。保留期限由宿主和服务日志轮换决定。

## 验收边界

- 服务端在 services/auth 执行 node --test *.test.js，417 项通过。包含错误输出故障、确认重复、响应写回失败、模拟推送和敏感内容断言。
- Mac arm64，复用 `.cache/maiim-sdk/build/darwin-arm64`。CTest 6 项通过。新库与 SQLite 本地会话服务联调覆盖好友、单群聊、引用、附件、语音、重放、确认和历史。核对 38 条服务事件，无合成账号名或签名链接。
- MaiStudio 在 Electron 运行时执行 155 项测试，TypeScript 检查通过。用本次编译的静态库单独重链 Node-API 桥，重跑数据库、会话、SDK 和日志 37 项通过。验证永久拒绝触发提示，超时及重启重试保留帧指纹，包含注入的 409 和写日志异常。
- iPhone 14 Pro Max 模拟器 iOS 26.5，Debug，复用 `.cache/ios-current`，统一构建目标 iOS 16。工作站两项通知跳转测试通过。独立回环服务通过公开历史、重启及撤销和工作站 MaiIM 投递两项 UI 测试。实际读取模拟器统一日志，确认插入历史的 group 与服务端一致。
- 未发布、部署或替换运行中的应用。未在生产网、真实 APNs、Windows、Android 或 iOS 真机验收新增日志。现有版本不能补写历史事件。
