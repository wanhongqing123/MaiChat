# MaiChat 自建消息转发服务的弱网选型

2026 年 12 月 16 日 · 调研基线 930185399 · iOS、Android、macOS、Windows

**建议先保留三个可比较的方向。** 现有 WSS 把历史读取从实时连接分离，作为低成本对照。UDP 方向优先对比多流 QUIC 和 KCP 的独立可靠通道。若希望直接使用开源消息路由器，优先验证 Zenoh。腾讯云 IM 继续用于普通好友聊天。

本轮做了源码核查、资料调研和本机隔离实验。没有接入新依赖、修改客户端协议、部署服务或访问线上机器。其他方案尚未在同一弱网条件下实测，不能据此排出总冠军。

## 一、用户实际会感到的卡顿

**在手机上翻看历史时，新回复很久才出现。** 如果补历史和新消息都从服务器发往手机，前面的缺包会挡住同一有序通道中的后续数据。可以把历史、实时消息放到独立通道。若同时挤满了无线带宽，仍要给实时消息留出发送机会。

**点了停止，电脑好久没停。** 手机收历史是下行，发停止是上行。TCP 两个方向独立，单靠下行丢包无法断定上行也在排队。应分别测手机发出、服务器接收、所属设备收到、执行停止、手机收到结果。大批历史数据与停止指令恰好都发往同一设备时，分流才直接针对这段阻塞。[TCP 有序字节流](https://www.rfc-editor.org/rfc/rfc9293.html)和 [WebSocket 帧规则](https://www.rfc-editor.org/rfc/rfc6455.html)说明了传输约束。

**手机坐电梯或切换 Wi-Fi 后看似在线，消息没有动静。** 前者需要检测失联并补发，后者在新旧路径可用、双方实现支持时可以尝试连接迁移。完全断网期间没有协议能交付。手机后台还受 [iOS 挂起机制](https://developer.apple.com/documentation/uikit/preparing-your-ui-to-run-in-the-background) 和 [Android Doze](https://developer.android.com/training/monitoring-device-state/doze-standby) 限制。必须在回到前台后核对未确认消息。

**项目里已经能看到的等待点。** 四端共用 MaiSessionSyncSocket。客户端打开握手超时配置为 10 秒，部分断线重试间隔为 2 秒。服务端每 25 秒检查心跳，上一次未收到 pong 时在下一次检查关闭连接，单靠该机制发现黑洞可能需要约 25 至 50 秒。iOS 的普通同步请求另有 15 秒超时。这些计时相互重叠，不能直接相加。服务端每条连接的请求串行处理，历史响应上限 1 MiB，发送缓冲超过 1 MiB 时会关闭慢连接。传输换成 UDP 后若继续共用一个应用队列，仍会有排队问题。

源码可对照 [共用客户端](https://github.com/wanhongqing123/MaiChat/blob/930185399/MaiChat/SessionSync/MaiSessionSyncSocket.cpp)、[同步服务](https://github.com/wanhongqing123/MaiChat/blob/930185399/services/auth/session-sync-server.js) 和 [iOS 会话处理](https://github.com/wanhongqing123/MaiChat/blob/930185399/MaiChat/ios/MaiChat/MaiChat/Assistant/AIAssistantModel.swift)。这些是配置和可能的瓶颈，尚无现网逐段耗时证明哪个因素占主导。

## 二、各方案弱网对照

下表是基于公开机制的判断。比较时默认要求正式消息可靠、经认证且可追踪，不用丢弃重要消息换取更低延迟。

| 候选 | 随机丢包、高 RTT | 连续丢包、拥堵 | 换网与部署代价 |
|---|---|---|---|
| 现有单连接 WSS | TCP 可靠重传。同方向缺口会挡住后续消息 | 重传退避、发送积压和大页串行都可能拖慢指令 | 兼容现有代理和网络。换 IP 一般重连 |
| WSS 实时连接 + 独立 HTTPS 历史 | 两条独立连接隔离历史丢包，实时通道自身丢包仍需重传 | 需要限制历史分页、并发和发送缓冲，两路仍共享物理带宽 | 最小改动的对照。保留一个实时连接，避免第二条同身份 WSS 顶掉第一条 |
| 多流 QUIC | [独立可靠流](https://www.rfc-editor.org/rfc/rfc9000.html#section-2)避免其他流必须等待缺失字节。同一流仍有序 | 共享拥塞窗口，丢失同一包中的多个流数据也会一起受影响。孤立小包可能要等[探测超时](https://www.rfc-editor.org/rfc/rfc9002.html#section-6.2) | 可选择支持路径迁移的实现。需保留 UDP 受限时的 WSS 回退 |
| [KCP](https://github.com/skywind3000/kcp) | 持续发包时可利用后续 ACK 快速重传。孤立指令缺少后继 ACK，仍可能等超时 | 单会话按序交付。独立 KCP 会话可拆开实时与历史，但需协调发送速率、计时与公平性 | 核心提供 ARQ。还需做加密身份认证、防重放、换网重新绑定、服务端路由和限流 |
| [KCP 加前向纠错](https://github.com/xtaci/kcp-go) | 有足够分片时，丢包可在本地恢复，避免一次往返 | 突发丢包超过冗余预算仍要重传。上行饱和时冗余会加重拥塞 | 属于具体实现的扩展。客户端和服务端要匹配，四端原生接入成本需单独算 |
| [Valve GameNetworkingSockets](https://github.com/ValveSoftware/GameNetworkingSockets) | 可靠消息可重传，多个独立通道可隔离丢包 | 有[严格优先级和带宽权重](https://github.com/ValveSoftware/GameNetworkingSockets/blob/master/include/steam/isteamnetworkingsockets.h)，适合急件和后台同步并存。持续高优先级可能饿死历史 | 自建转发仍要补身份、重连与离线存储。移动端集成与换网需实测 |
| [ENet](https://github.com/lsalzman/enet/blob/master/docs/design.dox) | 独立通道分别排序，可混用可靠和非可靠消息 | 同通道仍可能等待重传，不能用非可靠模式发送必须执行的操作 | 轻量，需另配安全会话、断线恢复和服务端管理 |
| [WebRTC DataChannel](https://www.rfc-editor.org/rfc/rfc8831.html) | 支持多通道、有序或无序、完全或部分可靠 | 大消息要核实 SCTP 消息交错支持。通道仍共享拥塞控制 | 支持 ICE 和 [TURN TCP/TLS 回退](https://www.rfc-editor.org/rfc/rfc8835.html)。只做中心转发时信令与运维成本较高 |
| [SRT](https://github.com/Haivision/srt/blob/master/docs/API/API.md) | 重传与缓冲适合连续音视频 | 直播模式的时延预算和过期丢弃不适合命令。文件模式仍需独立设计消息回执 | 更适合后续媒体链路，不列入本轮 Agent 指令首测 |

**两个容易误判的点**

- KCP 原始实现没有内置 FEC。[源码](https://github.com/skywind3000/kcp/blob/master/ikcp.c)按连续序号从接收缓冲移入交付队列。快速重传、更新间隔和拥塞控制都是参数。若每 10 份数据配 2 份等长校验，额外负载约为原始数据的 20%，忽略协议头和补齐。一组内累计丢失不超过两份且收到足够分片才有恢复机会。长时间空闲后的第一条停止指令未必凑得出一组。
- QUIC 的协议能力和库的实现能力要分开。此次使用的 [OpenSSL 3.5](https://docs.openssl.org/3.5/man7/ossl-guide-quic-introduction/) 不能验证主动迁移，仓库中 quic_channel.c 也明确发送禁用主动迁移参数。[ngtcp2](https://nghttp2.org/ngtcp2/ngtcp2_conn_initiate_migration.html) 有主动迁移接口，当前工程只在 Apple 平台为 HTTP/3 接入该依赖。[阿里 XQUIC](https://github.com/alibaba/xquic) 列出了四端平台和多路径扩展，可列为专项候选。是否能在实际手机切网、休眠、NAT 变更时恢复，必须分别验收。[RFC 9308](https://www.rfc-editor.org/rfc/rfc9308.html) 也提示 UDP 不可用时需要回退路径。

## 三、能否直接采用开源消息转发服务

**Zenoh 是值得优先验证的现成路由器。** 它支持[路由器组网](https://zenoh.io/docs/getting-started/deployment/)以及[多流 QUIC 和混合可靠性](https://zenoh.io/docs/manual/quic/)。1.9 起支持混合可靠性，默认关闭。要验证业务消息实际映射到哪些流，以及分片、拥塞和慢订阅者的行为。不能假定每个主题对应独立流。保留 MaiChat 自己的设备授权、离线信箱、会话顺序与执行回执。

**MQTT over QUIC 适合作为消息中间件对照。** [EMQX 的多流模式](https://docs.emqx.com/en/emqx/latest/develop/mqtt-over-quic/introduction.html)公开列出了断线重订阅及异常关闭时 QoS 状态保留限制。[许可说明](https://www.emqx.com/en/content/license-faq)指出 5.9 起采用 BSL 1.1，多节点生产集群需要商业许可。按当前两台服务器、倾向开源的条件，不列为首选。

NATS 可以作为节点间通知候选。[Core NATS](https://docs.nats.io/learn/core-nats/publish-subscribe) 的即时通知可能漏收，必须以已持久化记录为准。[JetStream 两副本](https://docs.nats.io/learn/topologies/jetstream-in-a-cluster)失去一台后没有多数派，不能把两台机器等同于可容忍任一台失效的写入集群。

## 四、证据及局限

### 已完成的本机实验

Mac arm64，仓库已有 OpenSSL 3.5.9，两个独立 QUIC 客户端经同一个回环 UDP 监听端转发合成小消息。握手、证书校验和流建立已完成。仅在转发端与接收端之间双向各增加固定时延，发送端到转发端为本地回环。先发约 900 字节的历史片段，再约 4 ms 后从发送端发出包含 prompt、stop 标记的一小段数据。故障组定向丢掉一枚承载历史的下行数据包。每格 5 次，共 40 次，交替单流与双流测试顺序。

| 模拟链路往返时延 | 历史丢包 | 单条 QUIC 流 | 两条 QUIC 流 |
|---|---|---:|---:|
| 70 ms | 无 | 37.80 ms | 37.86 ms |
| 70 ms | 1 包 | 116.83 ms | 37.89 ms |
| 160 ms | 无 | 84.09 ms | 83.31 ms |
| 160 ms | 1 包 | 262.68 ms | 83.52 ms |

表中是发送端写出短消息到接收应用读齐短消息的中位耗时，不含模型和命令执行。丢包时双流组 10 次全部先读到短消息，之后补齐历史。单流组必须等历史补齐。各组都核对了字节内容。未丢包时两种方式接近。

**这个对照只能证明分流有条件地有效。** 未实测 WSS 对 QUIC、KCP、ENet 和其他实现的同场差异。没有模拟随机丢包率、无线切换、限速、拥塞、后台、掉线恢复或公网多用户。小样本不能估算 P99。没有使用真实账号或接入生产服务。

### 可参考的外部证据

- [Turnage 的可复现实验](https://paytonturnage.com/writing/latency-of-reliable-streams/)每秒发送 60 个 400 字节数据包，链路约 1.05 Mbps。基本无丢包时 ENet 和 KCP Turbo 的平均往返分别约 26 和 37 ms。出站丢包 10%、相关度 25% 时分别约 139 和 41 ms。它支持把 KCP 纳入高丢包首测，不能预测低频指令的尾延迟，也没有测试 QUIC。
- [AMQP over QUIC 研究](https://link.springer.com/article/10.1016/j.jksuci.2023.02.018)的无线网络模拟在有损条件下观察到收益，测试中每条消息单独建连。MaiChat 复用长连接，不能照搬握手收益。
- [真实接入网排队研究](https://repository.londonmet.ac.uk/11791/)发现在竞争上传下，HTTP/3 可能出现更长的尾延迟和超时。该研究比较 HTTP/3 与 HTTP/2，支持把上传挤占纳入实测，不足以推断哪种消息协议一定更快。

## 五、两台服务器的落地边界

第一阶段建议 A 继续维护会话、身份和离线记录，B 作为可选的隔离实验入口。测试设备通过新入口到同一个业务服务，现有客户端保持原入口。若跨地域，必须把 B 到 A 增加的往返和费用计入结果。先用同一台机器测试不同协议，再测跨机，避免把网络线路差异算作协议收益。

本地另用现有 WS 服务做了两个独立服务实例的对照。同实例在 500 ms 观察窗内收到消息。两个实例共用同一内存数据库时，发送返回成功但另一端没有立即收到，重新上报在线状态后才收到。各用独立数据库时发送状态为 409。该实验复现的是进程内通知隔离，不是两台阿里云主机的网络实测。

后续扩容应让网关只持有本机连接，业务层统一确认登录代次和当前连接归属，落库后通知目标网关，丢通知可按游标补取。不能把 [SQLite WAL](https://sqlite.org/wal.html) 文件挂到两台服务器共同写入。若使用[阿里云 NLB 的 QUIC ID 哈希](https://www.alibabacloud.com/help/en/slb/network-load-balancer/user-guide/create-and-manage-a-server-group)，官方提示其兼容性依赖协议版本，需要先验证。连接迁移也不会把一台故障服务器的内存状态搬到另一台。

## 六、下一轮公平测试的验收建议

1. 同一业务负载、相同加密和确认要求下，对比原版 WSS、历史分离版 WSS、多流 QUIC、双通道 KCP，KCP 的 FEC 开关分开统计。候选库版本、拥塞控制、时间间隔、窗口、发包节奏和冗余量全部记录。
2. 分开模拟随机丢包 0%、1%、3%、5%、10%，连续丢 3、5、10 包，RTT 40、120、250 ms，加入乱序、抖动、256 kbps 窄带、上传饱和，另测断网 2、10、30 秒、禁止 UDP、Wi-Fi 切蜂窝和手机前后台。每种故障分别放到两个方向。
3. 测空闲 30 秒后的首条指令、连续回复时点停止、拉取大页历史并收到新回复、多个会话并发。区分对端收到、真正执行、发送者看到确认。记录 P50、P95、P99、超时率、恢复时长、总字节和电量。每个关键条件建议至少 1000 次并公布样本数，失败不能从统计里消失。
4. 正式消息、审批、停止必须可靠，携带稳定请求 ID 和目标轮次。连接切换后先核对状态，过期的指令不能执行在新一轮。只让可被新值替换的进度提示采用尽力而为通道。TCP 和 UDP 都保留去重、重试边界及断线补取。
5. 建议以弱网下指令确认 P95 相比优化后的 WSS 下降至少 30% 作为引入新协议的讨论门槛，同时要求正常网络无明显倒退，故障用例中没有已确认消息丢失、重复执行或错会话投递。若收益只来自分流，优先采用更简单的分流方案。
