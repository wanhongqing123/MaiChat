# 自研 Session IM 可以参考哪些开源项目

2026 年 12 月 17 日 · [架构设计](maichat-session-im-20261216.md)的源码对照 · MaiChat 基线 `8f3e5b654`

**优先读 WuKongIM 的投递模块和 OpenIM 的客户端。** 前者适合解决接入节点怎样投递、跟踪确认，后者适合解决手机本地有多少消息、还缺哪一段。要把两端接好，再看 Centrifuge 的重连测试。若只读一组测试，先读 WuKongIM [旧投递失败不能撤销新投递](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/runtime/delivery/ack_tracker_test.go#L237-L255)。

这里把 Session 视为会话，不为它建立真人好友关系。下文是固定提交的源码审阅，链接可直接定位。没有在 MaiChat 中运行或集成这些项目，引用的上游测试仅用于说明测试场景。没有找到能证明其满足两端持续弱网、99% 短消息在 3 秒内收到对端落盘回执的同口径证据。

## 1. 回执发不回来，先看 WuKongIM

[MaiChat 的现行复现](../diagnostics/2026-12-16-session-im-architecture-review.md)中，A 会话 999 条待取更新使 B 的回执排到第 125 批。1,000 条时，B 的回执首次入队直接收到 429。要分别解决“取得太晚”和“根本进不去”。

| 开源实现 | 源码中的做法 | 对我们的启发 |
|---|---|---|
| WuKongIM [在线投递](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/runtime/delivery/runtime.go#L1353-L1439)与[确认测试](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/runtime/delivery/runtime_test.go#L352-L381) | 投递前绑定待确认项，按实际接收结果处理各次绑定。收到设备反馈后清理 | 发送给电脑前就记录待确认关系，避免回执到达时找不到原操作 |
| WuKongIM [绑定令牌](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/runtime/delivery/ack_tracker.go#L16-L46)与[重启测试](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/runtime/delivery/runtime_test.go#L431-L472) | 每次绑定有独立令牌，节点上的跟踪状态是临时的 | 同一个业务请求可有多次投递尝试。第 1 次的迟到失败只能清第 1 次，不能抹掉第 2 次已成功的结果。最终收据另行持久保存 |
| WuKongIM [节点间加权队列](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/pkg/transport/internal/sched/scheduler.go#L110-L123)与[队满检查](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/pkg/transport/internal/sched/scheduler.go#L174-L207) | 该调度器支持不同优先级，但入队先检查共享条数和字节上限 | 节点间调度可以参考。仅改权重仍可能无法入队。这个判断只针对该调度器，不能据此断言其整套 IM 也有相同故障 |
| Tokio [预留容量](https://github.com/tokio-rs/tokio/blob/c0187b1b035d88c25f42d1fc3e60011791ad8196/tokio/src/sync/mpsc/bounded.rs#L1257-L1271)与[消费许可](https://github.com/tokio-rs/tokio/blob/c0187b1b035d88c25f42d1fc3e60011791ad8196/tokio/src/sync/mpsc/bounded.rs#L1840-L1862) | 先占一个发送位置，随后凭许可提交 | 借用这个顺序。MaiChat 要在接纳命令的数据库事务中预留小型结果记录和字节额度，不能只用进程内许可 |

**推荐落地动作**。手机提交 R7 时，服务器先为 R7 预留可更新的结果记录。额度不足就明确拒绝本次新命令，不能等电脑执行后才拒收结果。电脑落盘后更新原记录，回执通知有独立容量。通知仍可能丢，手机可用 R7 查结果。大段输出和附件只放引用，不让一条结果突破预算。给确认过的记录设置清理期限，仍有重投可能时保留去重信息。

## 2. 会话像联系人一样打开，历史按需读取

| 参考项目 | 可以照着写的行为 | 回归用例 |
|---|---|---|
| OpenIM SDK [计算缺失区间](https://github.com/openimsdk/openim-sdk-core/blob/5c9670c7fe9a2d5993f5ef6964852d391470f40f/internal/interaction/msg_sync.go#L254-L277)和[推送发现断档](https://github.com/openimsdk/openim-sdk-core/blob/5c9670c7fe9a2d5993f5ef6964852d391470f40f/internal/interaction/msg_sync.go#L392-L426) | 比较每个会话本地已同步位置与远端最大位置，只取缺失区间 | 本机 100、远端 103，只补 101 至 103。位置相同时不重新取最近 8 条 |
| Matrix Rust SDK [从本地加载前一块](https://github.com/matrix-org/matrix-rust-sdk/blob/6345082309c7a2aba176c7d1c04e8a95a1ec6748/crates/matrix-sdk/src/event_cache/caches/room/pagination.rs#L163-L208) | 明确区分本地可读、存在缺口、已到开头 | 飞行模式上翻，有缓存就展示；缺页时显示待补，不能误报已到第一条 |
| Centrifuge [补拉与新推送合并](https://github.com/centrifugal/centrifuge/blob/836a220a01729a6afa8ce7e3d2d41273c357f7de/internal/recovery/helpers.go#L33-L81)和[代次变化测试](https://github.com/centrifugal/centrifuge/blob/836a220a01729a6afa8ce7e3d2d41273c357f7de/internal/recovery/sync_test.go#L385-L414) | 订阅过程中暂存实时推送，与补拉结果排序去重，核对缺口和代次 | 补到 12 时实时先收到 13 和重复的 12，只展示一次。重建会话后拒绝旧代数据 |
| WuKongIM [单条消息事件同步](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/usecase/message/event_sync.go#L82-L113)与[旧版目录预算测试](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/usecase/conversation/legacy_sync_budget_test.go#L10-L30) | 单条消息内的事件可有独立序号和快照，目录和最近消息合计有预算 | 工具进度更新旧行时，最新消息 ID 不变仍能恢复。首屏只拿目录，无需默认携带每个会话的正文 |

三个位置要分开保存。读到哪条决定未读数，本地缓存覆盖哪些页决定能否离线上翻，连续变更序号决定编辑与删除有没有漏。WuKongIM 示例中的单消息事件序号不能直接替代房间级变更序号。

## 3. “收到”到底是谁收到

- [Signal Server 的 WebSocket 投递](https://github.com/signalapp/Signal-Server/blob/cab0ce62dec141e03083ec76c47cdfc6056f432d/service/src/main/java/org/whispersystems/textsecuregcm/websocket/WebSocketConnection.java#L247-L295)在客户端成功响应后确认消息流，并视消息类型触发送达回执。对于 MaiChat，电脑必须在正式输入与收据提交后才能返回业务成功。服务器收到手机请求只能显示“已发出”。
- [SimpleX 的回执处理](https://github.com/simplex-chat/simplexmq/blob/ab2e289de9d02ca229c26c05df2660c3075819e6/src/Simplex/Messaging/Agent.hs#L4104-L4118)按连接和消息编号找回原消息，核对内容哈希并更新收据，处理重复成功。MaiChat 应把目标会话代次、动作与原轮次纳入内容校验，杜绝同一 R7 携带不同命令。哈希校验不能代替设备身份校验。
- [Tox 的消息回执](https://github.com/TokTok/c-toxcore/blob/53da08d9fca834c718f044484e83f8146aae0d04/toxcore/Messenger.c#L442-L469)通过检查对应网络包的接收情况触发回调。可借鉴包与消息的映射，不能将包已到达等同于应用已持久接收。

## 4. UDP 也能找到实际通信源码

**MobileIMSDK** 提供 [服务端重复包处理](https://github.com/JackJiang2011/MobileIMSDK/blob/4889a37a5908b01f0bb7f7c169ee1a8ddf340484/sdk_src/Server/MobileIMSDKServer_Open/src/net/x52im/mobileimsdk/server/processor/LogicProcessor.java#L51-L78)。重复消息仍回 ACK，跳过重复业务通知。它的 [Android UDP 发送参数](https://github.com/JackJiang2011/MobileIMSDK/blob/4889a37a5908b01f0bb7f7c169ee1a8ddf340484/sdk_src/UDP_Client/MobileIMSDK4a_udp_Open/app/src/main/java/net/x52im/mobileimsdk/android/core/QoS4SendDaemon.java#L31-L42)、[重试判断](https://github.com/JackJiang2011/MobileIMSDK/blob/4889a37a5908b01f0bb7f7c169ee1a8ddf340484/sdk_src/UDP_Client/MobileIMSDK4a_udp_Open/app/src/main/java/net/x52im/mobileimsdk/android/core/QoS4SendDaemon.java#L91-L116)和[下次扫描](https://github.com/JackJiang2011/MobileIMSDK/blob/4889a37a5908b01f0bb7f7c169ee1a8ddf340484/sdk_src/UDP_Client/MobileIMSDK4a_udp_Open/app/src/main/java/net/x52im/mobileimsdk/android/core/QoS4SendDaemon.java#L139-L155)说明这版代码每 5 秒扫描一次，发出不超过 3 秒时跳过重传。因此首包丢失而依赖这次重传的消息赶不上 3 秒。这个结论限于所链接的版本和路径。

**Valve GameNetworkingSockets** 的[多通道测试](https://github.com/ValveSoftware/GameNetworkingSockets/blob/27706bd740db333167f4c6b7f7bf7723479f8aaa/tests/test_connection.cpp#L977-L1065)把紧急消息单列，其余两类按 75 和 25 分带宽，还模拟约 1 MiB 后台积压。对应 MaiChat 的回执、普通输入、历史补页。该测试设置的是发送方向 2% 模拟丢包，与 60% 有很大差距。[接口说明](https://github.com/ValveSoftware/GameNetworkingSockets/blob/27706bd740db333167f4c6b7f7bf7723479f8aaa/include/steam/isteamnetworkingsockets.h#L465-L486)也提醒发送优先级并不决定跨通道的到达顺序。

**建议下一次验证**。用同一时间轨迹同时制造 A 的 1,000 条更新、后台 1 MiB 历史与 B 的短消息，分别观察接纳时还有没有返回位置、回执能否在第一批取到、手机是否在 3 秒内收到。再在电脑提交后立刻断开、让旧连接迟报失败、手机经第二台服务器恢复。期望只保留一个正式输入，同一个 R7 可查，旧连接不能撤销新记录。独立随机与按时间连续丢包分别报告。详细指标沿用[弱网实验](../diagnostics/2026-12-16-session-im-local-first-loss-target.md)。
