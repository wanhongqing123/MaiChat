# MaiChat 统一 IM 接口评审稿

2026-12-26 · 仅讨论架构，尚未改造客户端或线上服务

## 建议先确定的边界

**一套业务接口、一个选路决策、两个传输适配器。** 用户在聊天、创作中心、连接器里继续使用原来的会话列表、消息卡片和输入框。界面只知道给哪个会话发什么、当前处于什么状态。一次发送只能交给一个适配器，收到失败或超时也不切换通道。

1. 普通好友及群聊首期仍由腾讯承载。现有 MaiIM 1.0.0 只实现 Studio 投递，缺少跨账号房间、群成员、漫游历史和已读同步。后续迁移这些能力时，上层调用保持不变。
2. 工作站按这次扫码协商结果路由。旧工作站允许腾讯，新版 MaiStudio 只用 MaiIM。同一账号的两台工作站可以走不同通道。不要在账号上设置一个全局开关。
3. 同账号创作中心和连接器的远端 Session 已有目录、增量同步和执行收据。复用同一消息展示和状态语义，保留原有 SessionSync 通信。不能因为名称类似，把 SessionSync、Studio 邮箱和普通 IM 当成同一套历史服务。
4. 共同层放在 MaiChat 仓库。路由校验、能力判定、消息标识和状态转换用同一份 C++17 实现。Qt、Swift、Java 提供本地语言调用习惯，平台 SDK、网络、持久化沿用现有实现。MaiStudio 继续直接链接 MaiIM 静态库，既不引入腾讯，也无需依赖 MaiChat 界面。

## 现有调用图

下图实线均为已有调用。Mac 源码基线为 `dbdbe68c6`。Android 补充采用 Windows 协作者盘点的 `dd77d6ba5`，其中有 `c26c1b269` 的 StudioChannel，本机基线不含这项改动。Windows 该提交没有 Qt Studio，旧版 Qt 另取 `b9b140576` 对照。MaiStudio 是同机 `refactor/3.0` 的开发工作区，含尚未提交的改动。

```text
普通消息
  Qt  MainWindow → RemoteIMApplication → RemoteIMClient
      → MacRemoteIMClient / WindowsRemoteIMClient → TimSdkRemoteIMClient → TIM
  iOS ChatView → RemoteIMAppState → RemoteIMClient → TencentIMClient → V2TIM
  Android MainActivity → RemoteIMSessionController → TencentIMClient → imsdk-plus
                                     ↳ RemoteIMIngress → AndroidIMIngressWriter

Studio
  Qt  共用输入区 → StudioSessions.sendToDevice ┬→ client_.sendStudio → TIM
                                             └→ StudioMaiIM.cpp → MaiIM::Client
  iOS StudioViews → StudioInbox → RemoteIMAppState ┬→ client.sendStudio[File] → V2TIM
                                                  └→ MaiChatAuthClient.StudioSDK → C ABI
  Android StudioChannel → Transport.send → TencentIMClient.sendStudio → V2TIM
  MaiStudio mailbox → maiim.ts → maiimNative.ts → Node-API → C ABI
  C ABI / C++ → MaiIM.cpp → 请求描述 → 宿主网络 → 账号服务、私有 OSS
  宿主网络 → ticket + 响应 → 同一个 MaiIM 实例 → 监听 / 完成回调

其他会话
  创作中心、连接器远端会话 → 平台 SessionSyncCoordinator → MaiSessionReplica
  好友消息绑定本地 Agent → MaiSessionIMRouter → 已有会话执行入口
```

### 可以直接复用的部分

- [桌面 RemoteIMClient](../../MaiChat/desktop/src/im/RemoteIMClient.h) 已提供消息、好友和群接口，工厂按操作系统装配。当前 [StudioMaiIM.cpp](../../MaiChat/desktop/src/app/StudioMaiIM.cpp) 另行做名录判断、轮询、附件和 ACK。[StudioSessions.cpp](../../MaiChat/desktop/src/app/StudioSessions.cpp) 已有会话持久化和请求关联。
- [Swift RemoteIMClient](../../MaiChat/ios/MaiChat/MaiChat/IM/RemoteIMClient.swift) 与桌面同名，类型和生命周期各自定义。[RemoteIMAppState](../../MaiChat/ios/MaiChat/MaiChat/IM/RemoteIMAppState.swift) 里有两处发送分支和多处收件来源校验。[StudioInbox](../../MaiChat/ios/MaiChat/MaiChat/IM/StudioInbox.swift) 管理草稿、会话和收件持久化。保留它与普通聊天的 IMIngressPersistenceFence。
- Android 的 `RemoteIMSessionController` 直接持有腾讯实现，UI、群创建及诊断仍引用其中的状态或回调。保留原接收入库流程和 StudioChannel。现有 `AndroidMaiIM.java` 服务于 SessionSync，原 JNI 会话绑定也不能替代本次 SDK 绑定。
- [MaiConversationProtocol](../../MaiChat/Conversation/MaiConversationProtocol.h) 已有消息段、引用和展示状态。继续由既有投影生成展示模型。不要把 SDK 对象、HTTP ticket 或授权令牌塞进消息卡片。
- [MaiIM.h](../../MaiChat/MaiIM/MaiIM.h) 和 [MaiIM.cpp](../../MaiChat/MaiIM/MaiIM.cpp) 负责工作站地址校验、请求关联、附件步骤、投递过滤和 ACK。宿主负责网络、文件、凭据与生命周期。现有 [Session 路由](../../MaiChat/SessionIM/MaiSessionIMRouter.h) 管理绑定和执行准入，已有 [同步副本](../../MaiChat/SessionSync/MaiSessionReplica.h) 管理设备目录与历史窗口。
- [扫码授权](../../services/auth/studio.js) 管理 request、扫码、approve、claim 和独立安装授权。[邮箱服务](../../services/auth/studio-maiim.js) 管理名录、投递、按接收者确认、附件签发。服务端始终校验账号、设备、目标与有效期，客户端能力检查只负责提前反馈。

## 目标调用图

```text
原界面 → 原会话控制器、StudioInbox / StudioSessions、既有本地历史
           ↓ create / send / history / markRead       ↑ 消息、进度、状态
        统一 IM 门面（C++ / Swift / Java 同一语义，分平台薄绑定）
           ↓ 授权快照 + 会话地址 + 能力
        共享 C++ 决策 → 固定路由与 clientID → 分派一次
           ├→ 腾讯适配器 → 原 TIM / V2TIM 客户端
           └→ MaiIM 适配器 → 共享 MaiIM C++ SDK ← Node-API ← MaiStudio TS
                                 ↓ 请求描述       ↑ 完成通知
                             宿主 HTTP / 文件 I/O
                              ├→ 账号服务与设备邮箱
                              └→ OSS 原件直传
两种适配器 → 标准收件事件 → 现有唯一入库入口 → 提交成功 → 按能力确认
                                      └→ 更新原会话及未读
```

门面是消息业务的依赖边界，保留现有 RemoteIMClient 调用点作为迁移入口。好友、群管理、在线状态和诊断按能力拆成独立接口，避免 MaiIM 实现大量空方法。登录材料由装配层注入，移出通用消息接口。Qt 使用 C++ 回调，iOS 用 Swift async/await 和监听订阅，Android 用 Java 回调和 JNI。Swift、JNI 使用 C ABI 管理句柄和结果内存，不复制 C++ 状态机。腾讯专用枚举和 SDK 对象到适配器为止。共享策略与腾讯依赖均不进入 MaiStudio 的分发包。

## 通用契约提案

下列名称描述目标接口，沿用腾讯常见的先创建、再发送、通过监听收件的习惯。并非所有方法都已在 MaiIM SDK 实现。

| 操作 | 参数与返回 | 行为 |
| --- | --- | --- |
| `getCapabilities` | 会话地址 → 功能集合、大小限制、历史来源 | 对业务、授权、当前适配器能力取交集。未登录或目标不可用返回原因 |
| `createTextMessage` / `createCustomMessage` | 文本或有版本的业务数据，选填引用 → 草稿 | 分配稳定 clientID，无网络副作用。普通消息不能伪装成 Studio 控制帧 |
| `createImageMessage` / `createFileMessage` | 本地资源引用、名称、大小、配文和顺序 → 草稿 | 原件留在宿主，统一层只持引用。图片本地预览不等服务器确认 |
| `sendMessage` | 会话地址、草稿、进度、成功、失败 → 操作句柄 | 先校验并保存一条待发记录，再调用一个适配器。每次尝试只回调一个终态。成功返回 clientID、可选远端 ID 和服务时间 |
| `addAdvancedMsgListener` / `removeAdvancedMsgListener` | 账号作用域、监听器 → 订阅句柄 | `onRecvNewMessage` 只报首次落库，后续用 `onMessageUpdated`。历史合并不触发新消息提示 |
| `downloadFile` | 消息引用、宿主目标、进度 → 已验收的本地资源 | 临时文件、校验、原子提交。失败保留原行和重试入口 |
| `getHistoryMessageList` | 会话、来源、游标、方向、条数 → 消息页、下一游标、是否结束 | 区分本地和服务端来源。游标原样交回同一适配器，无法补齐时标记缺口 |
| `markRead` | 会话、读到的位置 → 本地或跨端确认范围 | 与传输 ACK 分离。只支持本地已读时不能报告全端已读 |

**标识的使用**

- 账号作用域为稳定主账号 ID 加当前登录代次。代次只用来隔离异步回调，重登时不要把它拼进永久会话键。注销、换号、撤销授权后，旧请求不得写入新账号。
- 会话键是主账号加带类型的地址。单聊取对方稳定 ID，群聊取群 ID，Studio 取安装 ID 和 session ID。安装重名、切换前台、显示昵称变化都不改变目标。接收端从授权名录核验发送者。只有目标路由涉及的字段发生变化时才需要重新确认。
- `clientID` 用于本地气泡和重试，`remoteID` 是实际传输标识。Studio 另保留业务帧 `frame.id`、响应关联 `replyTo`、投递 `deliveryID` 和对象 `file_id`。HTTP `ticket` 只在本实例内结算一次。不能用一次任务的 `replyTo` 把多条进度、结果和附件误删。
- 路由是每次投递的内部快照，含当前账号、授权安装、通道和会话。普通消息只查普通会话，Studio 只认授权名录中的精确地址。未知设备先刷新一次。刷新后仍不匹配则拒绝，不落入好友窗口或当前项目。

## 用同一套接口走两条消息

### 一条文字

1. 用户在会话 S 输入“请检查文档”。创建文本草稿 M，发送时生成一条本地气泡，状态为发送中。普通好友 A 和工作站 D 的会话 S 使用相同操作，实际只选其中一个目标。
2. 普通单聊由腾讯适配器创建文本元素，SDK 成功后用回执中的远端 ID 和时间更新 M。对方实时收到或重连后补到相同消息时按会话和远端 ID 合并。群聊通过群能力判断后指定群 ID。
3. Studio 业务编码器创建 `maistudio.session` v1 的 `input`，从 `owner/inbox` 发往 `D/S`，帧 ID 重试不变。老设备用腾讯自定义元素，新设备经 C++ `CreateCustomMessage → SendMessage → POST send`。两种路径只执行一种。服务端接收成功后气泡显示已发送，任务仍在等待接收。
4. 新工作站轮询取件，按授权、设备和会话核验，持久化去重记录并可靠入队后再 ACK。旧端使用原 SDK 收件。工作站依次发出关联原请求的 `receipt`、零到多条 `progress` 和 `result` 或 `error`。手机将状态更新到原请求。迟到的进度不能把已完成任务改回运行中。普通聊天不出现执行状态。

### 一张带配文的图片，文件同理

1. 本地选择图片，保存可继续读取的引用，立即显示缩略图和配文。校验类型、字节数、名称和目标能力。若不支持一条消息同时承载图片与配文，明确拒绝并保留草稿，不隐式拆成两条。
2. 普通腾讯聊天沿用原图片或文件元素和下载回调。旧 Studio 为保留原图，继续用腾讯文件元素加 v2 云端元数据。新版将 v1 帧和 `{kind,name,size}` 分开交给 `CreateFileMessage`。手机发 `input`，工作站返回原件用 `attachment`。
3. MaiIM 经 `POST upload` 取得对象 ID、短期 URL 和请求头，宿主按指定头 PUT 原件，不携带账号凭据，不跟随重定向。上传完成后 SDK 用原帧、附件和对象 ID 提交 `send`。服务端校验对象归属和长度，接受后返回投递 ID。进度达到 100% 仅表示字节传完。
4. 对端先验地址和元数据，再以投递对象请求 `download`，直连 OSS 下载、核对长度，按类型验证并提交到原会话。**先保存附件和消息，再 ACK**。当前 SDK 成功 ACK 后会移除下载依赖的已投递记录。下载失败不确认，重投只恢复原行。旧腾讯路径保留既有按需下载语义。
5. 若对象上传已成功但 `send` 超时，必须保留原帧和原对象 ID。现有 SDK 重新执行附件发送会再申请对象，可能因相同帧 ID 配不同对象而冲突。首版应先补交原提交或查询结果，未实现前标为结果未知，禁止自动重发附件或跨通道重发。


## 后台现状与收敛方案

**MaiIM 在仓库里已有两条自研通信链路。** 一条是同账号设备间的原生 Session 和连接器通信，另一条是独立授权的 MaiStudio 工作站通信。两边都叫 MaiIM，前者由 SessionSync 共享核心驱动，后者用新分发的 MaiIM SDK 1.0.0。两者的收件人、凭据、确认单位和保留期限均不同。

### 服务端调用图（本地代码基线）

```text
普通好友 / 群
  MaiChat → 账号服务（登录、账号及 IM 身份） → 端上腾讯 SDK ⇄ 腾讯 IM
  消息正文不经过工作站邮箱或 Session 同步服务

同账号的创作中心和连接器
  观察端 / 所属端 → 账号服务 server.js → 登录信息、可选 maiim_nodes
  两端 SessionSync C++ ⇄ QUIC / TCP+TLS / WSS ⇄ session-sync-server.js
                                               ├→ 账号服务 /v1/auth/me
                                               └→ session-sync-service.js
                                                    ├→ 目录、在线订阅、room.live
                                                    ├→ maiim-session.js 输入和控制
                                                    ├→ maiim-actions.js 操作和结果
                                                    └→ maiim-mailbox.js 每设备待收
                                                         ↓
                                                session-sync-store.js / SQLite
  所属端 → 本地 Agent / 连接器 → 模型供应商
  附件 → /v1/session-attachments → 签发 → 客户端 ⇄ OSS

独立授权工作站
  手机扫码 + 工作站 → server.js → service.js → studio.js
  主账号登录或安装令牌 → /v1/auth/studio/maiim/* → studio-maiim.js
                                                  ├→ studio_devices / studio_mail
                                                  ├→ studio_ack / studio_files
                                                  └→ 私有对象签发 → 客户端 ⇄ OSS
  兼容旧工作站 → 腾讯 C2C 自定义消息或文件元素
```

### 一次远端 Session 输入和返回

1. **上线与绑定**　[连接入口](../../services/auth/session-sync-server.js) 通过账号服务确认账号、设备槽和登录会话。客户端用 `presence` 登记安装、目录和能力。登录令牌刷新不等于换登录。会话地址包含所属槽位、所属登录、session ID 和代次，重建同名会话不能继承旧输入。QUIC、TCP+TLS 和 WSS 是同一服务的线路选择，不能把一次未决写入再发到腾讯。
2. **查看端发起**　[桌面协调器](../../MaiChat/desktop/src/agent/DesktopSessionSyncCoordinator.cpp) 依据目标能力调用 `session.submit` 提交原生输入，停止、审批、回答走 `session.control`。工作区、工具详情、Agent 命令和连接器命令按能力走 `session.invoke`。旧目标沿用原先协商的旧路径。每次用户操作有稳定 `request_id`，与每次网络请求的 `id` 分开。
3. **所属端执行**　[输入收据](../../services/auth/maiim-session.js) 校验目标在线、所属登录、会话代次和幂等性。服务的 `accepted` 只表示接纳。宿主持久入队后用 `session.commit` 交回正式用户消息 ID，失联用 `session.query` 查收据。[结构化操作](../../services/auth/maiim-actions.js) 对应 `session.resolve` 和 `session.lookup`。连接器仍需校验共享权限和原任务。未知结果时只查询，不自动重复命令。模型继续由所属设备直连。
4. **回传与补收**　所属端发布 `room.live`。在线观察者收增量，服务在同一事务中为符合条件的接收安装写入 [maiim_pending](../../services/auth/maiim-mailbox.js)。只存已结束的 user、assistant 消息及明确删除标记，不把实时片段、未决审批或命令当成离线消息执行。已有内容更新时分配新 receipt，旧 ACK 无权删除新版本。
5. **断线重连**　[MaiSessionReplica](../../MaiChat/SessionSync/MaiSessionReplica.h) 协商 `maiim_version`、`maiim_sync`、`maiim_local`、`maiim_resume`、`maiim_mailbox` 和 `maiim_all_rooms`。服务确认全房间能力后，按账号、槽位、安装标识登记收件人，无需先打开具体会话。查看端重连后看目录 `pending_mail`，用 `room.follow` 分页接收，写入 [本地时间线](../../MaiChat/SessionSync/MaiSessionTimeline.h) 后以 `received` 确认对应版本。宿主恢复游标与信箱确认分开。未协商成功或对等预览模式只能按已有能力订阅，不能承诺离线新增会话全部补齐。
6. **附件**　原生输入协商 `maiim_parts` 后可带引用及最多十个有序 `attachment_id`。由 [账号服务](../../services/auth/service.js) 以 session 模式复用 [云盘服务](../../services/auth/cloud-drive-service.js) 签发，宿主按会话权限读取。普通文件和音视频可走已有大文件流程。不得将这些 ID 当作 Studio 的 `file_id`，也不能把本机路径当成下载地址。

### 四类数据的寿命和确认范围

| 数据 | 谁可以取件 | 当前保留和恢复 | 确认代表什么 |
| --- | --- | --- | --- |
| 普通腾讯单聊、群聊 | 账号或群成员 | 本机历史加腾讯配置允许的漫游范围，具体以应用配置为准 | SDK 发送回执、已读各自独立 |
| 原生 Session 输入 | 指定所属登录、会话及代次 | 普通输入 10 分钟，带附件输入 2 小时，去重收据保留 30 天。目标离线时不能承诺入队 | 服务接纳、宿主持久入队、最终输出分开 |
| Session 和连接器已完成消息 | 已登记的其他安装或订阅者 | 每安装独立待收，最长 7 天。失效代次及登记前历史无追溯保证 | 本机落库后按消息版本确认，查看后才改未读 |
| Studio 工作站投递 | 主账号按登录分别确认，工作站按安装确认 | 受两端授权及最多 1 小时限制。每次 poll 至多 32 条。不是通用历史查询接口 | 投递 ID 的 ACK 与业务 receipt、进度和最终结果分开 |

**“登录过后离线也收得到”要区分三种故障。** 第一种是安装已登记，宿主在该端离线期间仍上报了消息，现有七天信箱可以补收。第二种是宿主本身未连上中继，服务端从未收到该条数据，应检查所属端恢复与增量发布。第三种是新安装、登录槽换绑、会话代次变化或已超期，属于历史恢复问题。仅靠增加轮询无法补齐后两种情况。先检查协商返回、目标安装登记、宿主发布、待收页和本地提交五个节点，再决定是否需要扩展存储。

### 后台目标

```text
统一消息和会话能力
    ├→ 腾讯适配器 → 普通好友、群、旧 Studio
    └→ 自研适配器
          ├→ SessionSync 现有模块 → Session 服务 → 所属端执行、每安装补收
          └→ MaiIM SDK 工作站模块 → Studio 服务 → 授权安装投递
             两模块复用账号作用域、幂等和投递状态定义、附件 I/O 及测试样例
```

优先统一消息契约，保留已有服务进程和数据库。两个自研模块可在同一 SDK 下提供可选构建目标，MaiStudio 只链接工作站模块。会话目录、工具详情和操作权限继续属于 Session，通用 SDK 不解析业务命令。后续如果需要 Studio 也具备七天补收，应先定义安装重新授权后能否访问旧记录、端侧已读位置和附件过期策略。直接延长授权或复用 Session 表会改变隔离范围。

新服务若要承载普通好友和群聊，另需稳定房间 ID、房间序号、成员关系与撤权、历史分页、删除标记、设备增量游标和账号读位置。沿用[已有普通消息协议讨论](maiim-message-contract-20261217.md)。投递队列一经确认即可清理，不能拿它充当永久历史库。

## 错误和状态统一

发送进度使用阶段、已处理字节数、总字节数。没有细粒度进度的适配器只报告阶段，不合成百分比。发送请求在本地排队、上传、提交后进入已接纳、明确失败或结果未知。接收确认、跨端已读和业务执行各自独立，缺少证据的状态保持未知。所有回调携带会话、clientID、尝试编号和登录代次，过期回调不能覆盖新尝试。

| 统一结果 | 当前证据 | 动作 |
| --- | --- | --- |
| Unsupported | 目标无群、历史、已读、组合消息等能力 | 发送前拒绝，保留草稿，两条通道都不调用 |
| InvalidArgument / TooLarge | 参数无效或超限 | 指明可修正项。Studio v1 正文最多 8000 UTF-8 字节，帧最多 10000 字节，旧端附件元数据最多 1000 字节，单附件最多 20 MiB |
| AuthExpired / Forbidden | 授权到期、401 或无权访问的 403 | 账号按既有流程刷新，工作站按需重新扫码，拒绝访问不自动重试 |
| StaleRoute / Offline | 名录过期、未知来源、宿主不在线、会话代次变化 | 刷新并重新核验，先处理同批合法消息，未知来源不 ACK，不改发其他设备 |
| Conflict / UpgradeRequired | 同 ID 异内容、对象校验失败、协商返回 studio_maiim_required | 结合操作和服务错误码分类。不能把所有 409 都视为重复成功 |
| Throttled / Unavailable | 配额、429、暂时不可用或 503 | 仅安全的读取或可确认幂等请求退避重试 |
| DeliveryUnknown | 提交后超时、连接中断或结果丢失 | 保留原请求和目标，优先查询。不可证明幂等时不自动再发 |
| InvalidPayload / StorageFailure | 地址错配、大小错误、格式异常或落盘失败 | 禁止流入普通聊天。保留可恢复项，必要时隔离损坏记录 |

以上为目标映射。当前 MaiIM SDK 把部分非 2xx 响应归为 transport，Qt 还会合并错误文案。迁移时须保留操作阶段、HTTP 状态和稳定业务错误码，腾讯错误在适配器内归类。日志只记录脱敏分类、计数和耗时。不要记录凭据、正文、本机路径或签名 URL。

## 分阶段验证和回退

| 阶段 | 交付与通过条件 | 回退方式 |
| --- | --- | --- |
| 0 评审 | 固定会话地址、能力矩阵、状态机和下方用例。对齐各端源码基线 | 仅文档，无运行影响 |
| 1 普通消息 | Qt、Swift、Java 在原客户端前接入门面，先用腾讯适配器跑原聊天、群、媒体、历史、未读。UI 不再引用腾讯类型 | 切回原入口，复用同一存储 |
| 2 Studio | 同一组样例跑旧腾讯和新 MaiIM。收拢 Qt 与 Swift 的发送分支，Android 加 JNI，保留旧握手。MaiStudio 只测 MaiIM | 停止新调度，排空或查询在途操作。已授权安装坚持原通道，未升级端明确提示 |
| 3 远端 Session | 复用原 SessionSync，映射目录、消息和回执，保留 Session 操作接口。验收全房间登记和离线新会话 | 回退入口，保持原代次、收件队列和已确认游标 |
| 4 可选的服务升级 | 另行评审工作站跨授权补收、普通 IM 自研房间、历史和已读。先升级服务，再协商启用 | 关闭新增能力，保留已接纳请求的查询及旧读路径 |

**统一测试样例**使用模拟账号与固定的消息标识，各端比对最终事件、入库行数、实际发送次数和目标地址。支持的通道必须恰好提交一次，不支持或越权时为零。故障注入下允许同一路由幂等重试，但收件业务只执行一次。

| 用例 | 预期 |
| --- | --- |
| T1 单聊文字、Studio 输入和结果 | 一个本地气泡，远端回显合并，receipt 不结束任务，迟到进度不回退状态 |
| T2 原图、文件、配文、大小边界 | 原件内容相同，保留顺序。超限或能力不足时无网络提交，不拆消息 |
| T3 上传后断网、下载中断、磁盘写满 | 不重复申请已提交的对象。下载或写入失败不提前确认，恢复后只出现一行 |
| T4 发送响应丢失、ACK 丢失、进程重启、重复投递超过 512 条 | 持久化记录保证不重复执行。不能只依赖 MaiIM 实例的最近 512 个 ACK |
| T5 未知设备混入合法页、同名安装、换号、撤权、过期 | 合法消息正常处理。无跨账号、跨通道、跨会话漏投或误投 |
| T6 查看端离线期间创建原生和连接器会话 | 协商成功后无需预先打开，重连补收，旧 ACK 不删新版。超过期限显示恢复范围 |
| T7 新工作站配旧手机、群聊或历史能力缺失 | 明确升级或不支持，另一适配器调用次数为零 |
| T8 同账号多端独立确认、历史重叠、控制重放 | 甲确认不吞乙待收，历史不重复计未读或执行工具，旧登录回调隔离 |

**本轮证据**　北京时间 2026-12-26 17:36，Mac 本地在 `services/auth` 运行以下六组现有测试，43 项通过，0 失败，0 跳过。覆盖服务重启、版本 ACK、离线创建原生和连接器会话、Studio 授权和附件等已有行为。未运行拟议的全平台适配器矩阵，也未核对线上开关或真实账号。

```sh
node --test maiim-actions.test.js maiim-session.test.js maiim-mailbox.test.js maiim-live.test.js studio.test.js session-attachments.test.js
```

## 本次请评审的两个选择

1. **接口统一到哪里**　建议普通聊天、Studio、远端 Session 共用创建、发送、监听、查询和状态语义。Session 专属的模型选择、审批、停止和连接器控制保留类型化业务接口，不包装成聊天文本。既有页面不变。
2. **离线补收到哪里**　建议首期先对齐已登记安装的补收行为和缺口提示，保留现有授权边界。若要求 Studio 跨重新扫码后也能补齐七天消息，应把跨授权可见性、撤权、附件寿命和历史读位置列为单独的服务端改造，不能用更长的登录令牌替代。

参考 [腾讯 IM 功能介绍](https://cloud.tencent.com/document/product/269/1499) 和 [登录与消息配置](https://cloud.tencent.com/document/product/269/38656)。它们区分多端登录、漫游消息和已读能力，不能据此推断本项目生产环境已开启哪些选项。
