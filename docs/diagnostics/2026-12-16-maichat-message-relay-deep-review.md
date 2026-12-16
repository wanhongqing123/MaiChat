# MaiChat 自建消息转发服务深度调研

**场景**　手机在弱网下操控另一台设备的 Agent，会话能跟上，指令能确认，掉线后知道哪些已执行。

2026 年 12 月 16 日 · 代码基线 `1381195ca` · 四端客户端、两台现有服务器 · 仅调研与隔离验证

## 丢包后最需要保住哪条消息

以手机点停止为例，最坏情况有三种。在服务端，停止可能排在正在处理的历史请求后面。在转发到电脑的途中，它可能被同方向上一段丢失的历史挡住。也可能根本没有历史流量，丢掉的就是停止本身。三者在手机上都像“点了没反应”。

| 现象 | 本次隔离实测 | 对策 |
|---|---|---|
| 服务端同连接排队 | 给历史操作增加 250 ms 等待，后续命令收件回执中位耗时达 254.38 ms | 让控制与历史独立调度 |
| 历史缺包，后发的指令本身未丢 | 模拟 160 ms RTT 下，单流 262.68 ms，分流 83.52 ms | 分开有序交付范围 |
| 只有一条模拟停止，连续丢掉转发后的 3 个包 | 同一 RTT 下，双流也要 2,150.47 ms | 专门测尾包恢复、受限冗余与切网续传 |

三行计时终点不同，不能相加。第一行测现有服务的应用层，后两行测回环 QUIC 数据到达。未复现用户公网链路，不能断定实际慢在其中哪一段。

## 给决策者的一页

**先解决三个问题，再决定最后一段网络用什么协议。** 让停止和审批不排在历史查询后面。让正在生成的长回复少传重复字节。让客户端知道自己缺了哪次更新、哪条指令还没被电脑确认。三项均可保留现有客户端逐步验证。

| 需要决定的事 | 优先选择 | 决定性原因 |
|---|---|---|
| 现有服务是否值得保留 | 保留 Session Sync 的账号授权、会话归属、历史与去重 | 已经有设备信箱和业务回执。换成通用 IM 后还要重建这些约束 |
| 想找一个可自建、真正能用 UDP 转发、可分优先级的开源服务 | 首先验证 Zenoh 路由器 | 有明确的优先级到 QUIC 流的映射。只要不同业务分级，就有机制隔离同方向缺包 |
| 想找完整的开源 IM 服务器 | 优先审查 WuKongIM，另看 OpenIM、ejabberd | 分别有和 AI 消息相关的事件同步、序号补拉、成熟的流恢复与归档机制。仍须逐项核对传输方式 |
| 更倾向 MQTT | 先审 RMQTT 的会话持久化，拿 EMQX 多流做对照 | 写着支持 QUIC 不等于同一连接上有多个独立通道，集群许可和断线保留能力也不同 |
| 自己写接入层 | 多流 QUIC、KCP 独立通道、GameNetworkingSockets 对比 | 比较的单位应是加密认证后的一条可追踪命令。不能把不加密的 UDP 小包与完整业务回执比较 |
| 只有两台服务器 | 一个权威写入点，另一个做可撤回的新接入点 | 两节点不等于可容忍任意单机故障。一开始就双写两份独立数据库会引入数据分歧 |
| 一对一和群聊 | 腾讯云 IM 保留现有好友聊天职责 | Agent 控制、历史和工具状态用自己的协议，可独立扩展 |

**两个容易混淆的目标。** 想尽快自建 UDP 消息路由器，先看 Zenoh。想让现有 MaiChat 在差网络下可用，第一步是用现有服务消除重复传输和串行排队。可以并行评估两条路线，暂不指定最终库。

建议阅读顺序　[现场实验](#evidence) · [成熟系统](#systems) · [可部署的服务器](#servers) · [弱网证据](#weak) · [消息规则](#contract) · [两机扩容](#scale) · [选型实测](#test)

<a id="evidence"></a>

## 1　直接测 MaiChat 的转发路径

本节是本机实验。Mac arm64、Node 22.19.0、项目原有服务代码、临时内存数据库、同一测试账号下的模拟 Mac 和 iPhone。WebSocket 使用回环明文 WS，剔除公网和 TLS 干扰。没有用真实用户数据、线上服务器、真实模型或付费调用。结果可以说明应用层行为，不能用来估算生产延迟和吞吐。

### 1.1　没有丢包，命令也会等历史

同一连接先发 `history`，不等结果立即发 `send`。只在测试进程给历史处理函数注入异步等待，另一个连接同时发送一条事件。每档预热一轮，再做 10 轮。计时从发出请求到收到服务器收件响应。

| 仅给历史处理增加的等待 | 同连接后续命令中位数 | 同连接范围 | 另一连接同时发送事件的中位数 |
|---|---:|---:|---:|
| 0 ms | 0.46 ms | 0.38–0.96 ms | 0.48 ms |
| 250 ms | 254.38 ms | 253.20–256.15 ms | 1.36 ms |

另一组不带旁路对照的重复结果为 0.34 ms 和 254.12 ms。另一连接的事件与命令工作量有差异，只用来排除整个进程被同步睡眠占满。

[服务端每连接的处理函数](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/services/auth/session-sync-server.js#L147-L237)将收到的请求接到同一个 Promise 链。异步等待也会挡住该连接的下一项。即使明天改成 UDP，接收后再并回此队列仍会重现。

**处理顺序建议。** 认证更新、登录代次变化和目录分片提交应保留必要顺序。历史查询允许有限并发，实时命令独立调度。同一轮的输入及有因果关系的操作按序处理。同步数据库长查询仍会占用 Node 事件循环，仅拆 Promise 链不能消除这种等待。

### 1.2　同一条 64 KiB 回复，在弱网上可以有完全不同的成本

模拟一条助手回复从空增长到 65,536 个 ASCII 字节。每次提交同一个消息 ID 的累计正文。只统计真实服务收发的 UTF-8 JSON 消息体，含相应信封、分片、Base64，不含 TCP、TLS、WS 帧头、目录、控制消息与 ACK。收件端只有一台，实验结束后查历史，四组均为一条完全相同的最终正文。

| 累计快照发布次数 | 所属设备发给服务器 | 服务器发给手机 | 收件分片数 |
|---:|---:|---:|---:|
| 1 | 65,753 B | 88,820 B | 3 |
| 4 | 164,720 B | 223,121 B | 9 |
| 16 | 560,596 B | 759,979 B | 32 |
| 64 | 2,144,116 B | 2,906,694 B | 122 |

64 次与 1 次相比，手机收件字节约为 **32.7 倍**。把这些字节单独放到净速率 256 kbps 的下行，理想占线时间分别约 90.8 秒和 2.8 秒。计算采用字节数乘 8 再除以 256,000。流式生成和接收可以重叠，所以这个数字不是用户实测等待时间。只发最后一次会丧失流式体验，不能直接作为产品方案。

原因是 [iOS 发送端](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/MaiChat/ios/MaiChat/MaiChat/Assistant/AIAssistantModel.swift#L3258-L3284)用摘要跳过相同消息，发生变化则发送该消息的当前版本。[服务端](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/services/auth/session-sync-service.js#L302-L355)更新同一行历史，再将变更消息连同必要状态切成 24 KiB 块投递。这里模拟的是发布频率上升时的压力，不能据此声称真实客户端每条都发 64 次。此前手机本地事务日志的写入放大属另一条路径。

**更合适的做法**是首段立即推送，正文使用带基准版本的追加或片段替换。接收方缺少基准时仅补该条快照。传输积压时合并尚未发送的中间显示版本，终态保留完整可恢复的版本。不要把每个 token 都做成持久消息。

### 1.3　限额保护了服务端，也可能让手机停在旧内容

在服务层直接调用 1,005 次合法发布，每次更新同一条短文本，手机仍通过 WS 收取但暂不确认。为隔离信箱上限，发布端使用服务方法，未测试公网入口的每分钟帧数限制。编号写在测试正文里，不是现有协议提供的事件游标。

- 第 1,000 个未确认信封填满信箱。手机最新正文为第 1,000 版，服务器历史查询已经是第 1,005 版。
- 手机随后确认 32 个信封，完成同连接目录请求并再观察 100 ms，未见后五版自动补入。对照实现可见，超额的发布通知当时就没有进入该收件箱。后续读历史能取得最新版本。
- [直接发送与发布走不同路径](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/services/auth/session-sync-service.js#L637-L663)。直接发送遇到满信箱会返回 429，不能把上述结果理解为所有第 1,001 条消息都会静默丢失。

**最容易漏掉的是最后一次更新。** 如果第 1,005 版恰好是任务完成，之后再也没有新消息，只等下一条来发现序号跳跃是无效的。应在上线、恢复前台、连接重建以及适当的在线检查中携带服务器最新版本。信箱恢复容量后主动发出需要重新同步的标记。该标记也需要有可查询的持久依据。

### 1.4　用户按了一次发送，断线后到底能不能重试

用回环 WS 和真实信箱逻辑，模拟收件后不确认就断开、相同登录代次重连，以及重试与标识冲突。观察到以下结果。

| 场景 | 现有服务表现 | 应用应该如何解释 |
|---|---|---|
| 同信封 ID、相同内容再发 | 200，duplicate 为真 | 复用之前的服务器收件记录，不能推断电脑执行成功 |
| 同信封 ID、不同内容再发 | 409 | 拒绝错误复用 |
| 所属端已经断开，新发命令 | 409 | 给用户保留输入并明确未受理 |
| 电脑取到 command 后断开，未 ACK | 同代次重连后未重投该命令 | 结果可能未知。需查所属端的业务收据，不可自动再执行一次 |
| 手机收到 event 后断开，未 ACK | 重连后补到 1 次 | 按事件版本去重，落地后确认 |
| 该 event 已 ACK 再断开 | 重连后为 0 次 | 已确认的信封不应反复展示 |

[现有信箱读取逻辑](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/services/auth/session-sync-service.js#L128-L210)在读出时设置 delivered_at。要特别测“已读出、网络写失败”和“电脑已落库、确认回程断了”两个切点。上表模拟到客户端收件为止，没声称执行了真实 Agent 操作。[现有协议](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/services/auth/README.md#L306-L352)已区分信封 ID、业务 requestId、目标 turnId。应沿用这些语义。

### 1.5　两台接入机的第一个障碍

在同一台电脑启动两个独立服务实例，使用不同的回环监听端口，客户端各连一个实例。复用上一轮的同账号验证。

| 模式 | 发送状态 | 500 ms 内接收 | 接收端再上报在线状态后 |
|---|---:|---:|---:|
| 同一服务实例 | 200 | 1 | 累计 1 |
| 两实例，共用同一个进程内数据库对象 | 200 | 0 | 累计 1 |
| 两实例，各有独立内存库 | 409 | 0 | 累计 0 |

共库实验隔离出了进程内通知问题。连接、订阅和唤醒回调分别保存在服务实例中。实际两台云主机不能共享一个内存对象。这也不是建议跨主机挂载 [SQLite WAL 文件](https://sqlite.org/wal.html)。

<a id="systems"></a>

## 2　过去几十年，成熟系统分别解决了什么

从 [1984 年 RDP](https://www.rfc-editor.org/info/rfc908/)对可靠消息和顺序选项的讨论，到 [1993 年 IRC](https://www.rfc-editor.org/rfc/rfc1459.html)的多服务器转发、[1999 年 MQTT](https://mqtt.org/faq/)的受限网络发布订阅、[2000 年 SCTP](https://www.rfc-editor.org/info/rfc2960/)的多流、[2004 年 XMPP](https://www.rfc-editor.org/info/rfc3920/)的在线状态和寻址，消息系统一直在分开处理链路、投递与状态。早期规范只用于追溯来源，不作为今天的实施版本。

### 可以借用的生产设计

| 系统和证据 | 最值得借用的机制 | 对 MaiChat 的具体启发 |
|---|---|---|
| [微信 Mars](https://github.com/Tencent/mars) 与[连接监控代码](https://github.com/Tencent/mars/blob/master/mars/stn/src/longlink_connect_monitor.cc) | 把移动网络探测、长连接健康和网络变化纳入客户端 | 手机切网就重新检查链路，不要只等固定心跳。Mars 是客户端基础组件，不能当作微信服务端部署 |
| [腾讯云 IM 的公开实践](https://cloud.tencent.com/document/product/269/86463) | 综合 RTT、丢包、吞吐和主动探测，按网络质量选择路径，保留其他接入方式 | 分开衡量接入点选择、网络传输和服务端转发。厂商的高丢包宣传没有给出本项目可复现的完整测试条件，不拿来定 SLA |
| [钉钉 DTIM 架构分享](https://developer.aliyun.com/article/996323) | 平时主动推送，积压过多时重新获取最新状态并更新同步位置 | 进度落后上百版时跳到最新可恢复版本。未经确认的指令与审批不能跟着跳过 |
| [Meta Messenger 与 Iris](https://engineering.fb.com/2014/10/09/production-engineering/building-mobile-first-infrastructure-for-messenger/) | 首次快照、后续增量，减少重复读取与编码开销 | 先消除整条消息反复传输，再测编码压缩收益。历史文章描述当时的架构 |
| [Telegram 更新协议](https://core.telegram.org/api/updates)及[服务消息](https://core.telegram.org/mtproto/service_messages) | 检查更新序列，发现缺口向服务取差异，传输确认可批量处理 | 消息 ID 用于定位，变更序号用于判断漏了什么。消息编辑保留 ID 也必须能被发现 |
| [Slack 实时消息](https://slack.engineering/real-time-messaging/) | 管理连接的网关与按频道分配的服务分离，用一致性哈希确定频道归属 | 同一会话在一个地方确定顺序，手机和电脑可以接入不同机器 |
| [Discord Gateway](https://docs.discord.com/developers/events/gateway) | 保存会话信息和事件序号，重连时请求 Resume，不能恢复则重新建立会话 | 区分短断线、恢复窗口过期和账号重新登录。该公开资料描述开发者网关 |
| [Matrix 同步 API](https://spec.matrix.org/v1.19/client-server-api/) | 增量同步令牌、受限时间线和显式历史补洞 | 返回最新可见区域，同时告诉客户端哪里不连续，避免把缺页误判为历史结束 |
| [Mosh 的状态同步](https://mosh.org/mosh-paper.pdf) | 网络恢复后快速收敛到最新终端状态 | 正在输入、进度、在线提示可以只保留新版。用户指令和工具执行结果不能按屏幕帧丢弃 |

### XMPP 的四个独立问题

[XEP-0198](https://xmpp.org/extensions/xep-0198.html)解决连接恢复和对端处理确认。[XEP-0184](https://xmpp.org/extensions/xep-0184.html)描述客户端送达回执。[XEP-0313](https://xmpp.org/extensions/xep-0313.html)提供归档查询。[XEP-0359](https://xmpp.org/extensions/xep-0359.html)定义稳定消息标识。四种机制各自独立。手机收到“服务器已接收”后仍然要等电脑的持久化回执。收到“电脑已接收”后，也可能因权限等待而尚未执行。

[RSocket 的 RESUME](https://rsocket.io/about/protocol/)提供另一个参考。恢复时双方要能对齐各自保留的帧位置。若服务器只有从 500 开始的记录，而手机只确认到 410，就要明确告诉手机不能从旧位置续传。

<a id="servers"></a>

## 3　可以自己部署的服务器，按职责筛选

区分三种证据。源码能确认某条路径怎样处理消息。文档可以确认项目公开承诺的功能。没有在同一环境跑过的性能只能提出假设。下列候选均未安装到产品，主分支特性也不自动代表某个稳定发行版。

### 3.1　真正值得做 UDP 接入验证的服务器

**Eclipse Zenoh router　优先做转发对照。** [部署说明](https://zenoh.io/docs/getting-started/deployment/)允许客户端接路由器，路由器之间可显式组网。[QUIC 文档](https://zenoh.io/docs/manual/quic/)明确从 1.9 起按优先级分配流，多流默认协商。混合可靠性另行开启。可以先让控制、实时正文、历史使用三个不同优先级的可靠流，只让可丢的状态用数据报。重点检查双方实际协商结果。若所有业务用同一优先级，不同主题仍可能排到同一条流。[Advanced Pub/Sub](https://zenoh.io/blog/2025-10-20-zenoh-imoogi/)可缓存样本并做恢复，仍需独立保留业务收据并处理缓存过期。该项目有[公开许可](https://github.com/eclipse-zenoh/zenoh/blob/main/LICENSE)。

**RMQTT　适合验证原生 MQTT 接入、会话保留和路由。** [MIT 项目](https://github.com/rmqtt/rmqtt)有 QUIC 监听、会话持久化、Raft 集群等功能。核对版本 `407d3c04` 的[服务端](https://github.com/rmqtt/rmqtt/blob/407d3c04fc56645d42aef6c6a857c06fba8c0f14/rmqtt/src/server.rs#L416-L457)与[示范客户端](https://github.com/rmqtt/rmqtt/blob/407d3c04fc56645d42aef6c6a857c06fba8c0f14/rmqtt/examples/simple_quic_client/src/main.rs#L42-L57)，这条路径以一条双向流承载 MQTT 处理。不能把它算作已经验证的按业务多流隔离。[会话存储插件](https://github.com/rmqtt/rmqtt/blob/407d3c04fc56645d42aef6c6a857c06fba8c0f14/docs/en_US/store-session.md)可恢复未过期会话及离线、在途消息。[集群文档](https://github.com/rmqtt/rmqtt/blob/407d3c04fc56645d42aef6c6a857c06fba8c0f14/docs/en_US/cluster-raft.md)说明主题树和订阅关系复制。应另外验证某台宕机后未确认正文能否在另一台读到。

**EMQX + NanoSDK　作为多流 MQTT 参照。** [发布订阅和多流设计](https://docs.emqx.com/en/emqx/latest/develop/mqtt-over-quic/features-mqtt-over-quic.html)有单流与多流两种模式。须对照[明确限制](https://docs.emqx.com/en/emqx/latest/develop/mqtt-over-quic/introduction.html)验证重连后重订阅、异常关闭数据流时 QoS 状态的处置。[NanoSDK](https://github.com/emqx/NanoSDK)是开源客户端。按[厂商许可说明](https://www.emqx.com/en/content/license-faq)，EMQX 5.9 起采用 BSL 1.1，生产多节点集群需商业许可。不能作为无条件免费开源双机方案。[NanoMQ QUIC 桥接](https://nanomq.io/docs/en/latest/quic/quic-doc.html)解决的是边缘节点到云 Broker 的路径，不能仅凭桥接功能推断手机客户端到边缘也走了 QUIC。

**RobustMQ　观察候选。** 查阅 `fd192f9b` 的 [QUIC 接入代码](https://github.com/robustmq/robustmq/blob/fd192f9b3f6d43be4b1b2f520bb3e67be5c2b26f/src/common/network-server/src/quic/acceptor.rs#L64-L103)，该连接接收一个双向流后交给 MQTT 读取流程。项目自己的 [README](https://github.com/robustmq/robustmq/blob/fd192f9b3f6d43be4b1b2f520bb3e67be5c2b26f/README.md)对生产成熟度有明确保留。先验证互操作、订阅恢复和异常退出，不承担首批线上控制消息。

**MQTT-SN 网关、CoAP 与 MoQ　有不同的最佳场景。** [MQTT-SN](https://mqtt.org/mqtt-specification/)和 [Paho 网关](https://github.com/eclipse-paho/paho.mqtt-sn.embedded-c)面向受限设备，可在短报文场景研究网关和休眠客户端。[CoAP](https://www.rfc-editor.org/rfc/rfc7252.html)的可确认报文有重试和退避，仍缺多设备会话归档及操作收据。[MoQ](https://datatracker.ietf.org/doc/draft-ietf-moq-transport/)和 [moq-relay](https://github.com/moq-dev/moq/blob/main/doc/bin/relay/index.md)擅长实时发布订阅、优先级与近期缓存。可用来研究进度分发，不能直接作为审批和指令的持久信箱。

### 3.2　若想拿现成 IM 或推送服务改造

| 服务器 | 能复用的部分 | 上线前要回答的问题 |
|---|---|---|
| [WuKongIM](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/README_CN.md) | Apache 2.0。频道顺序、多设备、离线同步、流式消息和内置存储。与 Agent 场景最相近的完整 IM 候选 | 公布的 WKProto 走 TCP、WS、WSS。不能单靠换成它解决 UDP 诉求。核对稳定版功能及原有 MaiChat 身份映射 |
| [OpenIM](https://github.com/openimsdk/open-im-server/blob/a101d85ec16cc21bec60005169725adc1ae5649a/README.md) | Apache 2.0。网关、会话、消息和客户端 SDK，具备查询最新序号和按序号拉消息的接口 | 引入完整用户、群组和 RPC 系统会与现有账号及好友功能重叠。先评估仅复用同步设计 |
| [ejabberd](https://docs.ejabberd.im/admin/configuration/modules/) / [Prosody](https://prosody.im/doc/modules/mod_smacks) | 实现 XMPP 生态的会话恢复，适合作为成熟可靠性参照 | 恢复窗口、归档、离线通知和业务操作去重各自验收。常用连接仍走 TCP |
| [Centrifugo](https://centrifugal.dev/docs/server/history_and_recovery) | 每个频道用 epoch 标识本代数据，用 offset 定位进度。历史不足时明确通知客户端重新同步 | [WebTransport 文档](https://centrifugal.dev/docs/transports/webtransport)所述为实验性单双向流方案。适合做 WSS 恢复对照，不能据此承诺分流 |
| [GoIM](https://github.com/Terry-Mao/goim) | Comet、Logic、Job 分工，可参考接入、业务、广播拆分 | 项目列出 TCP、WebSocket、HTTP 和 Kafka 推送。需要另配持久会话与客户端同步 |
| [Socket.IO](https://socket.io/docs/v4/delivery-guarantees/) | 连接重建和事件处理接口，适合快速量化短时恢复收益 | 默认到达语义至多一次。[连接状态恢复](https://socket.io/docs/v4/connection-state-recovery/)有窗口和适配器边界，失败后仍需补数据 |
| [Mosquitto](https://mosquitto.org/man/mosquitto-conf-5.html) / [VerneMQ](https://docs.vernemq.com/vernemq-clustering/netsplits) | 用成熟 MQTT 实现验证持久会话、在途窗口和离线队列 | 必测同一客户端同时在两个节点登录、网络分区后旧连接未及时失效的问题 |
| [HiveMQ CE](https://github.com/hivemq/hivemq-community-edition) | 可作为 MQTT 5 对照，验证客户端对会话过期、重订阅、QoS 的依赖 | 社区版能力要与商业版分别核查。[MQTT 5](https://docs.oasis-open.org/mqtt/mqtt/v5.0/mqtt-v5.0.html)的 QoS 2 不覆盖电脑上的外部命令、模型计费等副作用 |

两个值得直接读的源码例子。WuKongIM 的[消息内事件同步](https://github.com/WuKongIM/WuKongIM/blob/f6923152912d93a690ef4d26206463fbec9c6da3/internal/usecase/message/event_sync.go#L18-L79)独立携带消息标识和事件游标，并对投影结果做分页。OpenIM 的[网关分派](https://github.com/openimsdk/open-im-server/blob/a101d85ec16cc21bec60005169725adc1ae5649a/internal/msggateway/client.go#L184-L207)区分取最新序号和按序号取消息。前者适合持续修改的一条回复，后者适合发现缺失的多条消息。两者解决的问题不同。

### 3.3　服务器之间的消息基础设施

这些产品不能直接替代手机到接入机的弱网传输。只有引入多个独立接入实例时，才值得为其中一个增加运维成本。

| 方案 | 适合做什么 | 关键边界 |
|---|---|---|
| [NATS Core 与 JetStream](https://docs.nats.io/concepts/jetstream) | Core 做在线通知，JetStream 做有持久化和确认的消费 | Core 通知可能漏。JetStream 可重投，消费者仍需幂等 |
| [Redis Pub/Sub](https://redis.io/docs/latest/manual/pubsub/) 与 [Streams](https://redis.io/docs/latest/commands/xautoclaim/) | 前者做唤醒，后者可管理待确认和转移消费权 | 同一消费组不能天然让所有在线设备都各收一份。还需要设备路由 |
| [RabbitMQ](https://www.rabbitmq.com/docs/confirms) | 清晰拆分发布者确认和消费者确认，可做后台可靠队列 | [Quorum Queue](https://www.rabbitmq.com/docs/quorum-queues)需要多数派。不能把发布成功解释成用户任务完成 |
| [Kafka](https://kafka.apache.org/41/design/design/) / [Pulsar](https://pulsar.apache.org/docs/4.0.x/concepts-architecture-overview/) | 大规模持久事件、分区顺序和多个后台消费方 | 对当前两台机器，尚无数据证明值得引入独立日志集群或 BookKeeper 等配套 |
| [NSQ](https://nsq.io/overview/design.html) / [Aeron](https://github.com/aeron-io/aeron) | 前者适合异步工作分发，后者提供可靠 UDP、组播和归档等构件 | 都要自行补设备授权、移动端恢复、多会话历史与副作用控制。不能仅按消息吞吐选型 |

<a id="weak"></a>

## 4　丢一包为什么有时等几十毫秒，有时等好几秒

[同一 TCP 连接的一个方向](https://www.rfc-editor.org/rfc/rfc9293.html)是有序字节流。字节 1 到 100 已到，101 到 200 缺失，即使 201 到 300 是完整停止命令且早已到内核，应用也取不到后段。连续发包时，后续 ACK 可帮助[快速重传](https://www.rfc-editor.org/rfc/rfc5681.html)。最后一个包丢了，后面没数据，可能要等[尾包探测](https://www.rfc-editor.org/rfc/rfc8985.html)或[超时退避](https://www.rfc-editor.org/rfc/rfc6298.html)。实际触发方式取决于两端系统。不能推定每一次丢包固定等一秒。

**把下面三种事分开看。** 前面的历史丢了，后面的短消息本身没丢，可以靠分流绕过。短消息自己丢了，需要探测、重传或适当冗余。物理链路已经塞满或断开时，还要管发送队列、换路或恢复会话。UDP 没有自动解决后两项。

### 4.1　转发实验 A，丢的是前面的历史数据

[上一轮实验](https://github.com/wanhongqing123/MaiChat/blob/1381195ca/docs/diagnostics/2026-12-16-maichat-session-weak-network-review.md)用两个回环客户端和一个转发监听端，复用仓库 OpenSSL 3.5.9。仅模拟转发端与接收端之间的时延。握手完成后，先发约 900 字节的历史片段，再发同方向短消息。每格 5 次，单位毫秒，取中位数。

| 模拟该段 RTT | 无丢包，单流 / 双流 | 丢一枚历史包，单流 / 双流 |
|---|---:|---:|
| 70 ms | 37.80 / 37.86 | 116.83 / 37.89 |
| 160 ms | 84.09 / 83.31 | 262.68 / 83.52 |

单流和双流都使用 QUIC。双流丢包组 10 次均先交付实时数据，之后补齐历史。它验证了独立接收顺序的作用。若不同流的数据恰好放进同一个丢失包，或共享的拥塞窗口用尽，另一条流仍可能受影响。

### 4.2　转发实验 B，丢的是停止指令自身

新加 80 次回环样本。握手和两个流注册完成后等待链路安静，再从发送端只发一条带轮次和请求标记的模拟停止消息。转发器从写出该消息起丢弃接下来 N 枚发往接收端的 UDP 数据报。密文包不按内容挑选。对照组可靠流只发送一次。实验组在同一连接另一条可靠流固定晚 25 ms 再发送相同内容。既没有第二条物理线路，也没有执行任何实际命令。

| 模拟该段 RTT | 连丢报文数 | 单份到达中位数 | 加副本后首份到达中位数 |
|---|---:|---:|---:|
| 70 ms | 0 | 37.16 ms | 37.65 ms |
| 70 ms | 1 | 245.71 ms | 62.95 ms |
| 70 ms | 2 | 516.04 ms | 270.89 ms |
| 70 ms | 3 | 1,045.57 ms | 535.99 ms |
| 160 ms | 0 | 82.44 ms | 82.59 ms |
| 160 ms | 1 | 535.17 ms | 107.72 ms |
| 160 ms | 2 | 1,049.38 ms | 537.42 ms |
| 160 ms | 3 | 2,150.47 ms | 1,074.37 ms |

计时从发送端写入到接收端读齐第一份，未计回执、服务端鉴权、数据库、模型或工具执行。8 个条件各 5 次，两种策略合计 80 次。单份和副本分别跑，各条件的进程并行运行。先后副本均核对最终字节，业务去重不在该实验中。

**如何读这个结果。** 在 160 ms 档，单独关键包连丢 3 枚时，即使已经分流也能等到 2.15 秒。[QUIC 同样有超时探测与退避](https://www.rfc-editor.org/rfc/rfc9002.html#section-6.2)。多发一份会消耗一个丢包名额，还可能令协议更早得到反馈，所以按包数丢弃的模型偏向多发包的一方。若无线链路黑洞持续 500 ms，两个副本都可能消失。不能把 25 ms 当作推荐参数，也不能推算线上收益。生产测试必须增加按时间丢包、同等总带宽、峰值竞争和电量对照。

**副本的安全边界。** 只在经过权限校验、相同业务 ID、绑定目标轮次、所属端能原子去重的模拟操作上评估。收到第二份不应再次触发任务。审批、删除、付款及启动付费模型不得无条件复制，不能把早期数据重放当成业务级恢复。

### 4.3　各种传输机制的强项与代价

| 候选 | 连续输出中丢包 | 空闲后单个命令丢失 | 拥塞和切网 |
|---|---|---|---|
| 原 WSS | 同向有序流内等待缺口 | 取决于系统 TCP 尾包恢复 | 易穿过代理，换 IP 通常要重连 |
| WSS 实时 + 独立历史连接 | 隔离两条连接的缺包。按现有协议不能直接开两条同身份 WSS | 仍由 TCP 恢复 | 共享无线带宽，仍须限速和重新同步 |
| 可靠多流 QUIC | 不同流可以独立交付 | 孤包仍可能等超时，本轮实测有秒级情况 | 共享拥塞控制。迁移取决于具体实现和接入路由 |
| [KCP](https://github.com/skywind3000/kcp) | 后续 ACK 可驱动快速重传，单会话内部仍按序 | 缺少后续包时仍要等计时器。调短会增加误重传 | 双会话需统一限速，另配安全、换网绑定和恢复 |
| [KCP + FEC](https://github.com/xtaci/kcp-go) | 一组内收到足够数据与校验片时可本地恢复 | 稀疏命令可能等不到分组填满 | 10 份数据加 2 份等大冗余约多 20% 字节。连续丢失超预算仍靠重传 |
| [GameNetworkingSockets](https://github.com/ValveSoftware/GameNetworkingSockets) | 独立消息通道支持严格优先级与权重 | 可靠消息仍要确认和重传 | 对拥塞下调度有价值，另需自建账号、离线和重连协议 |
| [ENet](https://github.com/lsalzman/enet/blob/master/docs/design.dox) | 多通道独立排序 | 同通道缺口仍要等 | 轻量，需设计安全会话、恢复和速率策略 |
| [WebRTC DataChannel](https://www.rfc-editor.org/rfc/rfc8831.html) | 支持无序和部分可靠，需检查大消息能否交错发送 | 正式命令仍需可靠传递或业务补偿 | ICE、TURN 可应对不同网络，但中心转发要承担其信令成本 |
| [SRT](https://github.com/Haivision/srt/blob/master/docs/API/API.md) | 适合连续媒体的重传与缓冲 | 直播过期包策略不适合操作指令 | 更适合媒体场景，文件模式仍要补完整业务语义 |

### 4.4　公开测量为什么不能混排

- [Turnage 可靠流对照](https://paytonturnage.com/writing/latency-of-reliable-streams/)采用 400 字节、每秒 60 包，10% 出站丢包且有相关性。KCP Turbo 与 ENet 平均往返约 41 和 139 ms。正常链路下二者约 37 和 26 ms，次序反过来。它没有测 QUIC，也无法回答一条孤立停止命令的 P99。
- [Sensors 的 MQTT 实验](https://www.mdpi.com/1424-8220/22/10/3694)在树莓派等实际设备上模拟不同无线条件。5% 丢包时，作者报告 Wi-Fi 条件下延迟下降约 25.5%，蜂窝条件下约 4.5%。场景差异比一个笼统的快慢排名更有参考价值。
- [EMQX 厂商测试](https://www.emqx.com/en/blog/mqtt-over-quic)测的是每秒 2 万条 QoS 1 消息、10% 丢包、20% 乱序等条件。持续流量和低频停止不是同一负载。
- [真实末端接入网研究](https://repository.londonmet.ac.uk/11791/)在竞争上传时测到 HTTP/3 的高分位延迟和超时问题。研究对象是 HTTP，不能替代消息系统实测，但足以提醒我们加入图片上传占满带宽的场景。
- [OpenSSL 3.5 文档](https://docs.openssl.org/3.5/man7/ossl-guide-quic-introduction/)与仓库实现均提示主动迁移能力受限。[ngtcp2 的迁移接口](https://nghttp2.org/ngtcp2/ngtcp2_conn_initiate_migration.html)和[阿里 XQUIC](https://github.com/alibaba/xquic)的多路径能力可另测。不能把协议规范中的能力算成手机已经实现。若 UDP 不可用，需要 [TCP 回退](https://www.rfc-editor.org/rfc/rfc9308.html)，不能在两种链路上各执行一次命令。

<a id="contract"></a>

## 5　适合 Agent 会话的具体消息规则

下面是候选设计，不是线上现状。客户端仍由所属设备调用模型和工具。服务器负责展示消息、路由、回执及恢复，不代理供应商请求、原始模型流或附件字节。

### 5.1　按能否丢弃分类，避免一条总队列

| 类别 | 传输与排队 | 重连与过期 |
|---|---|---|
| 停止、审批、撤销 | 单独的高优先级可靠通道，预留入队额度。要求明确的目标操作、会话、设备登录代次和轮次 | 先查询原操作，旧审批及已结束轮次直接失效。停止不得误停之后的新任务 |
| 普通输入和补充 | 保留业务 requestId、内容摘要和所属端确认。普通输入按所属端接收顺序，补充绑定原轮次 | 未知状态先核对，再用相同业务 ID 做有条件重试。新信封不能导致新的业务动作 |
| 正式回复、工具结果、错误、终态 | 同一会话由所属端确定顺序，持久化后发布，终态能按 ID 读取 | 客户端确认已应用的位置。缺口按版本补齐，不能用后续进度覆盖终态 |
| 回复增长与工具进度 | 可以合并未发送的中间显示版本。增量必须有基准版本，丢失后能拉快照 | 消息内容裁剪、替换和删除必须有版本。仅独立、可过期的提示适合不可靠数据报 |
| 历史、长输出、目录 | 独立低优先级通道，分页、取消过时读取、限制并发，给实时消息预留带宽 | 先显示当前可见页和必要任务状态，随后慢慢补齐。附件仍走有授权的 HTTPS |

两条流之间没有天然的业务全序。用户刚发请求 R 就点了停止，而 R 还没有生成 turnId，此时只能取消指定待处理请求 R，或等待确认后再针对 R 的轮次操作。严禁把它转成“停止当前任意任务”。

### 5.2　让用户知道消息走到了哪里

| 手机展示 | 所需事实 | 发生断线时 |
|---|---|---|
| 待发送 | 已在手机本地持久化 | 保留正文和附件引用 |
| 服务端已接收 | 服务端已记录请求或命中相同收据 | 不能显示电脑已执行 |
| 电脑已接收 | 所属端返回已落库的用户消息 ID | 重连后可按相同业务请求核对 |
| 执行中 / 等待审批 | 所属设备返回真实任务状态和轮次 | 过久没有状态显示连接待确认，不让动画代替真实状态 |
| 已完成 / 已停止 / 失败 | 所属端终态已持久化 | 重连应优先取终态和最终回复 |
| 结果待确认 | 送达或执行回执不确定 | 不自动把同一付费任务当作新任务再启动 |

仅靠传输 ACK 不能证明外部副作用恰好执行一次。若工作进程在外部操作成功、本地记录结果之前崩溃，必须依赖外部幂等键、查询结果或人工核实。服务端单方面重复投递无法消除这个窗口。

### 5.3　一个断线恢复例子

手机已应用会话第 102 次变更。断线期间，电脑对同一条助手回复修改三次，最后一次变更是 105。三次的消息 ID 可以完全相同。

1. 回到前台时，手机提交会话代次和最后连续应用的变更序号 102，同时列出待确认的业务 ID。
2. 服务端返回最新序号 105。还保留差异就补 103 至 105。若都是同一条回复的可替换进度，可以用明确覆盖到 105 的最新快照替代。不可合并的指令和回执仍逐条核对。
3. 若历史窗口过期、会话已清空或所属设备换号，明确返回重建或失效指示。新快照要带一致的截止位置，再续接其后的实时事件，避免查询期间漏掉变更。
4. 手机按消息版本覆盖并本地提交后，再推进已应用游标。若先收到 105 而缺 103、104，不能直接把连续确认推进到 105。
5. 服务器按会话保留最新版本和有限更新窗口。长时间离线只恢复当前页、未决审批和最后状态，不强制把几百 MB 本机执行日志搬到手机。

现有历史是按 message_id 分页。它适合向上翻旧消息，但不能单独发现同一个 ID 被更新。需要另外记录会话的变更位置。后台通知只作唤醒提示，前台恢复必须自行核对。[Apple 后台更新](https://developer.apple.com/documentation/usernotifications/pushing-background-updates-to-your-app)与 [Android Doze](https://developer.android.com/training/monitoring-device-state/doze-standby)都限制后台持续通信。

<a id="scale"></a>

## 6　两台服务器怎么用，怎样继续扩容

**优先测试客户端到接入机这段弱网。** 不必为了使用 UDP 把稳定内网的服务间调用也全部替换。实验先固定同一区域、同一后端和相同负载，只换接入方式，再测两地域之间的额外延迟。两台机器的地域、私网互通、带宽套餐、负载仍需后续授权核对。

    iPhone / Android / Mac / Windows
             │
             ├── 现有入口 A，WSS 兼容与回退
             └── 试验入口 B，认证后的 UDP 接入
                       │
             一个会话顺序来源与收据存储
                       │
             当前所属设备连接 → Agent 执行

**第一阶段**　A 维持唯一正式写入点。B 只接隔离账号，复用 A 的登录、权限和业务处理规则。A、B 之间走经认证的内部通道。B 不保留第二份自行提交的会话数据库。若选择 Zenoh，可先让路由器在受控网络内转发，客户端身份与可订阅范围必须由网关授予，不能由客户端指定账号主题。

**第二阶段**　把在线设备与连接归属分开。设备身份沿用云账号、设备槽、登录代次，再为每次连接附加递增的接入代次。新连接生效后，旧连接的关闭事件不得把新连接标离线。现有服务端按身份保存单个 WebSocket，新连接会替换旧连接，因此不能直接再开一个同身份 WSS 当作第二条通道。

**第三阶段**　正式消息和待通知记录在一次持久事务中提交，后台通知目标设备所在网关。网关收到通知后按游标取消息，通知漏掉也能重新同步。节点故障时客户端换入口、重鉴权、恢复游标。扩容先把新连接分到新节点，旧节点停止收新连接并等待存量迁出。不要让全量连接在同一秒重连。

**可用性边界**　B 故障时可以回 A。若 A 仍是唯一写入点，A 故障时 B 只能明确告知待发送，不得虚报已持久化。需要在任一机器失效后继续可靠写入时，应单独设计第三个独立投票故障域或经验证的托管高可用存储。[两投票副本失去一个即失去多数](https://docs.nats.io/learn/clustering/replication-and-r3)。连接负载均衡也不能迁移服务器内存，使用[阿里云 NLB](https://www.alibabacloud.com/help/en/slb/network-load-balancer/user-guide/create-and-manage-a-server-group)需实测 QUIC ID 路由与目标实现的兼容性。

**容量先算带宽和积压。** 热会话每秒发布字节数乘以在线接收设备数才接近扇出成本。上述 64 次样本若有三个同等接收者，单条回复仅收件方向就约 8.72 MB，尚未计入协议开销。每个连接积压 1 MiB、同时 1,000 个慢连接，单这一项约需 0.98 GiB，尚未计对象和 TLS 开销。这是压力估算，当前 1 MiB 检查值不是实际预分配。应实测队列最老消息年龄、出口带宽、每个活跃会话有效字节、写入耗时和内存，再决定加机器还是削减重复数据。

<a id="test"></a>

## 7　下一轮只验证能改变决策的问题

建议按下列顺序开展，尚未部署。新第三方实现先单独审查许可、版本和四端可构建性，得到确认后再接入。

1. **原版与优化版 WSS。** 固定传输，分别移除历史串行等待、拆分实时队列、合并重复快照，逐项记录改善。保留原版作对照。此步骤用于剥离应用开销，不限制最终采用 UDP。
2. **自建 UDP 服务器对照。** 相同业务帧、相同鉴权与持久化条件，比较 Zenoh 按优先级分流、原生多流 QUIC、KCP 独立通道。若主要问题是拥塞调度，再加入 GameNetworkingSockets。若希望完整替代 IM，另行测试 WuKongIM 的事件同步，不与纯传输库混排。
3. **分别注入故障。** 先在设备到接入机、再在接入机到接收设备的两个方向注入。RTT 40、120、250 ms，随机丢包 0%、1%、3%、5%、10%，连续丢 1、3、5 包，时间黑洞 100、500、2,000 ms，断网 10、30、90 秒。另测乱序、256 kbps 窄带、上传竞争、UDP 被禁、Wi-Fi 与蜂窝双向切换和手机挂起。固定带宽预算，同条件交替测试，不能给冗余方案更多带宽。
4. **业务负载。** 空闲 30 秒后只点一次停止，流式回复中发送输入，补历史时审批，长命令输出同屏，主机接收后立即崩溃，重复提交、清空后迟到、换号、两个连接争用同一身份。用可计数的无副作用执行器，保持真实持久化与权限路径。
5. **分别报告时间和正确性。** 发送至服务器确认、发送至电脑落库、停止至电脑确认、停止至手机显示终态、重连至手机追平。由同一端单调时钟统计往返，跨主机单向时间须校时并说明误差。每个关键条件建议至少 1,000 次，报告中位数、P95、P99、超时比例、流量和电量。不能删除超时样本再宣布延迟降低。
6. **决策建议。** 已确认的正式消息漏收、重复执行、错账号和旧轮次误操作均为否决项。优先选择在同等带宽下能改善弱网尾延迟、正常网络没有明显退步、UDP 受限时可恢复的方案。没有同场数据之前，不用“抗 30% 丢包”等营销口径排序。

### 复核清单

- 服务基线可在项目 services/auth 下运行 `node --test session-sync-websocket.test.js session-sync.test.js`。本轮引用的基线结果为 27 项通过。1.1 至 1.5 是另做的回环诊断，不属于这 27 项。
- 排队复现使用 createServer 与 createSessionSyncService，授权回调只返回两条合成身份。两个客户端完成 presence 后，在调用业务处理前仅对 history 加异步等待，再同时发 history、同连接 send、另一连接反向 event。计时截至对应请求的 response。
- 流量复现每组新建内存库，最终正文为 65,536 个 ASCII 字符。第 i 次发布前 i/N 的累计内容，最后一次设置完成标记。统计 publish 请求和 inbox 帧的 Buffer 字节数，最后核对 history。
- 积压复现接收端不发 ACK，发布端通过真实 service.handle 顺序写入同一消息的 1,005 个不同版本。比较信箱最后正文和 history，确认前 32 个信封再观察有无新帧。
- QUIC 两组为本机隔离的传输实验，不接入服务产品。实验 A 共 40 次，实验 B 共 80 次。未把其他项目外部数据与该实验合并，未在公网或真实手机上做跨协议弱网竞赛。
